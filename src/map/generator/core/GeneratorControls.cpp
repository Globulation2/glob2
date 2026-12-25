// SPDX-License-Identifier: GPL-3.0-or-later
#include "GeneratorControls.h"
#include "GenerationRequest.h"
#include "GeneratorRegistry.h"
#include "GenerationValidation.h"
#include "Team.h"
#include <algorithm>
#include <random>
#include <stdexcept>
GeneratorControl GeneratorControl::withSearchRange(int low, int high) const
{
	GeneratorControl c = *this;
	c.searchRange = std::pair{low, high};
	return c;
}
GeneratorControl GeneratorControl::withSearchValues(std::vector<int> values) const
{
	GeneratorControl c = *this;
	c.searchAllowedValues = std::move(values);
	return c;
}
GeneratorControl GeneratorControl::asRetired() const
{
	GeneratorControl c = *this;
	c.retired = true;
	return c;
}
std::vector<int> GeneratorControl::searchValues() const
{
	if (searchAllowedValues)
		return *searchAllowedValues;
	std::vector<int> result;
	if (searchRange)
		for (int v : values())
			if (v >= searchRange->first && v <= searchRange->second)
				result.push_back(v);
	return result;
}
bool GeneratorControl::validSearchDomain() const
{
	if (searchRange.has_value() == searchAllowedValues.has_value())
		return false;
	const auto legal = values();
	if (searchRange && (isToggle() || isChoice() || searchRange->first > searchRange->second ||
						!std::binary_search(legal.begin(), legal.end(), searchRange->first) ||
						!std::binary_search(legal.begin(), legal.end(), searchRange->second)))
		return false;
	const auto domain = searchValues();
	return !domain.empty() && std::is_sorted(domain.begin(), domain.end()) &&
		   std::adjacent_find(domain.begin(), domain.end()) == domain.end() &&
		   std::all_of(domain.begin(), domain.end(),
					   [&](int v) { return std::binary_search(legal.begin(), legal.end(), v); });
}
GeneratorControl GeneratorControl::toggle(std::string id, const char *label, bool on,
										  ControlGroup group)
{
	GeneratorControl c{std::move(id), label, 0, 1, 1, on ? 1 : 0, group};
	c.kind = GeneratorControl::Kind::Toggle;
	return c;
}
GeneratorControl GeneratorControl::percentage(std::string id, const char *label, int maximum)
{
	// Ambient layers need enough supply without crowding expansion ground. Generators with
	// structural or deliberately scarce layers override this envelope at registration.
	return GeneratorControl{std::move(id), label, 0, maximum, 25, 100, ControlGroup::Resources}
		.withSearchRange(75, std::min(150, maximum));
}
GeneratorControl GeneratorControl::choice(std::string id, const char *label,
										  std::vector<const char *> names, int defaultIndex,
										  ControlGroup group)
{
	const int last = int(names.size()) - 1;
	GeneratorControl c{std::move(id), label, 0, last, 1, defaultIndex, group};
	for (int i = 0; i <= last; ++i)
		c.allowedValues.push_back(i);
	c.valueLabels = std::move(names);
	return c;
}
const char *GeneratorControl::valueLabel(int value) const
{
	return value >= 0 && value < int(valueLabels.size()) ? valueLabels[value] : nullptr;
}
int GeneratorControl::normalize(int v) const
{
	if (!allowedValues.empty())
	{
		auto hi = std::lower_bound(allowedValues.begin(), allowedValues.end(), v);
		if (hi == allowedValues.begin())
			return *hi;
		if (hi == allowedValues.end())
			return allowedValues.back();
		return std::int64_t(v) - *(hi - 1) < std::int64_t(*hi) - v ? *(hi - 1) : *hi;
	}
	v = std::clamp(v, minimum, maximum);
	return int(std::min(std::int64_t(maximum),
						minimum + ((std::int64_t(v) - minimum + step / 2) / step) * step));
}
std::vector<int> GeneratorControl::values() const
{
	if (!allowedValues.empty())
		return allowedValues;
	std::vector<int> result;
	for (std::int64_t v = minimum; v <= maximum; v += step)
		result.push_back(int(v));
	return result;
}
int GeneratorControl::indexOf(int value) const
{
	const auto domain = values();
	return int(std::lower_bound(domain.begin(), domain.end(), normalize(value)) - domain.begin());
}
int GeneratorControl::valueAt(int index) const
{
	return values().at(index);
}
int GeneratorControl::displayValue(int value) const
{
	return powerOfTwo ? (1 << value) : value;
}
int GeneratorControl::get(const GenerationRequest &r) const
{
	if (id == "width")
		return r.wDec;
	if (id == "height")
		return r.hDec;
	if (id == "teams")
		return r.nbTeams;
	if (id == "workers")
		return r.nbWorkers;
	return r.option(id);
}
void GeneratorControl::set(GenerationRequest &r, int value) const
{
	int v = normalize(value);
	if (id == "width")
		r.wDec = v;
	else if (id == "height")
		r.hDec = v;
	else if (id == "teams")
		r.nbTeams = v;
	else if (id == "workers")
		r.nbWorkers = v;
	else
		r.options[id] = v;
}
GeneratorControl editorSizeControl(const GeneratorControl &shared)
{
	GeneratorControl c = shared;
	if (c.id == "width" || c.id == "height")
		c.minimum = EDITOR_MINIMUM_SIZE_SHIFT;
	return c;
}
const std::vector<GeneratorControl> &sharedGeneratorControls()
{
	static const std::vector<GeneratorControl> controls = {
		GeneratorControl{"width", "Width", 6, 9, 1, 8, ControlGroup::Shared, true}.withSearchRange(
			7, 9),
		GeneratorControl{"height", "Height", 6, 9, 1, 8, ControlGroup::Shared, true}
			.withSearchRange(7, 9),
		GeneratorControl{"teams", "Colonies", 1, TEAM_MAX_COUNT, 1, 4, ControlGroup::Shared}
			.withSearchRange(2, 8),
		GeneratorControl{"workers", "Starting workers", 1, 8, 1, 4, ControlGroup::Shared}
			.withSearchRange(3, 6)};
	return controls;
}
GenerationRequest::GenerationRequest()
{
	resourceAmounts.fill(7);
	for (const auto &c : sharedControls())
		c.set(*this, c.defaultValue);
	setMethodDefaults(eUNIFORM);
}
void GenerationRequest::setMethodDefaults(int id)
{
	setMethodDefaults(id, GeneratorRegistry::activeSnapshot());
}
void GenerationRequest::setMethodDefaults(int id, const GeneratorRegistry &registry)
{
	setMethodDefaults(id, &registry == &GeneratorRegistry::builtins()
							  ? GeneratorRegistry::builtinsSnapshot()
							  : std::make_shared<const GeneratorRegistry>(registry));
}
void GenerationRequest::setMethodDefaults(int id, std::shared_ptr<const GeneratorRegistry> snapshot)
{
	if (!snapshot)
		throw std::invalid_argument("Missing generator catalog");
	const auto &selected = snapshot->at(id);
	std::map<std::string, int> defaults;
	for (const auto &c : selected.controls)
		defaults.emplace(c.id, c.defaultValue);
	method = id;
	catalog = std::move(snapshot);
	options = std::move(defaults);
}
const std::vector<GeneratorControl> &GenerationRequest::controls(int id)
{
	return GeneratorRegistry::active().at(id).controls;
}
const char *GenerationRequest::methodName(int id)
{
	return GeneratorRegistry::active().at(id).nameKey;
}
bool GenerationRequest::randomizeControls(std::uint32_t seed, int attempts,
										  ParameterDomain sampling)
{
	// A stream of its own: this is lobby randomness, nothing the simulation ever sees.
	std::mt19937 rng(seed);
	const GeneratorDefinition &definition = this->definition();
	for (int attempt = 0; attempt < attempts; ++attempt)
	{
		GenerationRequest draft = *this;
		for (const auto &c : definition.controls)
		{
			if (c.retired)
				continue;
			const std::vector<int> domain =
				sampling == ParameterDomain::Search ? c.searchValues() : c.values();
			const std::uint32_t bound = std::uint32_t(domain.size());
			const std::uint32_t threshold = -bound % bound;
			std::uint32_t value;
			do
			{
				value = rng();
			} while (value < threshold);
			c.set(draft, domain[value % bound]);
		}
		if (validateGenerationRequest(draft, definition).empty())
		{
			*this = draft;
			return true;
		}
	}
	return false;
}
const GeneratorControl &GenerationRequest::control(int method, const std::string &id)
{
	for (const auto &c : controls(method))
		if (c.id == id)
			return c;
	for (const auto &c : sharedControls())
		if (c.id == id)
			return c;
	throw std::invalid_argument("Unknown generator control: " + id);
}
bool GenerationRequest::hasTerrainWeight() const
{
	return hasTerrainWeight(definition().controls);
}
bool GenerationRequest::hasTerrainWeight(const std::vector<Control> &definitions) const
{
	int total = 0;
	bool weighted = false;
	for (const auto &c : definitions)
		if (c.terrainWeight)
		{
			weighted = true;
			total += c.get(*this);
		}
	return !weighted || total > 0;
}
void GenerationHistory::select(GenerationRequest &current, int id)
{
	select(current, id, GeneratorRegistry::activeSnapshot());
}
void GenerationHistory::select(GenerationRequest &current, int id,
							   const GeneratorRegistry &registry)
{
	select(current, id,
		   &registry == &GeneratorRegistry::builtins()
			   ? GeneratorRegistry::builtinsSnapshot()
			   : std::make_shared<const GeneratorRegistry>(registry));
}
void GenerationHistory::select(GenerationRequest &current, int id,
							   std::shared_ptr<const GeneratorRegistry> registry)
{
	if (id == current.method)
		return;
	settings[current.method] = current;
	auto it = settings.find(id);
	GenerationRequest next;
	if (it != settings.end())
		next = it->second;
	else
		next.setMethodDefaults(id, std::move(registry));
	// carry the size as is: an editor map of 32 stays 32 when the landscape changes
	for (const auto &c : sharedGeneratorControls())
		editorSizeControl(c).set(next, c.get(current));
	next.terrainType = current.terrainType;
	next.seed = current.seed;
	current = next;
}

std::shared_ptr<const GeneratorRegistry> GenerationRequest::catalogSnapshot() const
{
	return catalog ? catalog : GeneratorRegistry::activeSnapshot();
}
const GeneratorDefinition &GenerationRequest::definition() const
{
	return (catalog ? *catalog : GeneratorRegistry::active()).at(method);
}
const GeneratorControl &GenerationRequest::control(const std::string &id) const
{
	for (const auto &c : sharedControls())
		if (c.id == id)
			return c;
	for (const auto &c : definition().controls)
		if (c.id == id)
			return c;
	throw std::invalid_argument("Unknown generator control: " + id);
}
