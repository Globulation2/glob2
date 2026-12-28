#include "ui/DiagnosticText.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/LibraryText.h"
#include "LandscapePickerScreen.h"
#include "GenerationContext.h"
#include "GenerationValidation.h"
#include "GeneratorRegistry.h"
#include "GlobalContainer.h"
#include <FormatableString.h>
#include <StringTable.h>
#include <Toolkit.h>
#include <algorithm>
#include <charconv>
#include <functional>
#include <map>
#include <string_view>

namespace fe = Glob2UI;
using fe::Element;
using fe::Presentation;

namespace
{
std::string tr(const std::string &s)
{
	return Toolkit::getStringTable()->getString("[" + s + "]");
}
// The grid of landscape cards, also described as one choice: inspection lists every
// landscape as an option, so an agent can `select` one by name, even scrolled out of
// view, instead of scrolling the grid to reach its card. Selecting does what tapping a
// card the first time does: it selects that landscape and reveals its card.
class LandscapeChoice final : public fe::Wrapper
{
	std::string label;
	std::vector<std::string> names;
	std::vector<bool> allowed;
	int current;
	std::function<void(int)> choose;

  public:
	LandscapeChoice(Element grid, std::string key, std::string label, std::vector<std::string> names,
					std::vector<bool> allowed, int current, std::function<void(int)> choose)
		: Wrapper(std::move(grid)), label(std::move(label)), names(std::move(names)),
		  allowed(std::move(allowed)), current(current), choose(std::move(choose))
	{
		this->key = std::move(key);
	}
	const char *name() const override { return "choice"; }
	std::string accessibleText() const override { return label; }
	fe::ControlValue controlValue() const override { return current; }
	std::vector<std::string> optionLabels() const override { return names; }
	std::vector<bool> optionsEnabled() const override { return allowed; }
	std::vector<fe::ActionKind> supportedActions() const override { return {fe::ActionKind::Select}; }
	bool perform(const fe::SemanticAction &action, fe::Host &) override
	{
		const auto *index = std::get_if<int>(&action.value);
		if (action.kind != fe::ActionKind::Select || !index || *index < 0 || *index >= int(names.size()) ||
			!allowed[std::size_t(*index)])
			return false;
		choose(*index);
		return true;
	}
};
// A tag's value half, capitalized, for a filter menu: "wide-open" -> "Wide open". Tags are plain
// catalog strings, not translation keys, so this dresses them up rather than looking them up in
// the string table.
std::string tagLabel(const std::string &value)
{
	std::string label = value;
	std::replace(label.begin(), label.end(), '-', ' ');
	if (!label.empty())
		label[0] = char(std::toupper(static_cast<unsigned char>(label[0])));
	return label;
}
// Every tag on any of `entries` is "category:value"; the filter row groups by category, reading
// the vocabulary straight from what these entries' own generators declared (each generator sets
// its GeneratorDefinition::tags itself, so there is no separate catalog to keep in sync here).
std::vector<std::string> categoriesOf(const std::vector<LandscapePickerScreen::Entry> &entries)
{
	std::vector<std::string> found;
	for (const auto &entry : entries)
		for (const auto &tag : entry.tags)
		{
			const auto category = tag.substr(0, tag.find(':'));
			if (std::find(found.begin(), found.end(), category) == found.end())
				found.push_back(category);
		}
	std::sort(found.begin(), found.end());
	return found;
}
const GeneratorControl &sharedControl(const std::string &id)
{
	const auto &controls = GenerationRequest::sharedControls();
	return *std::find_if(controls.begin(), controls.end(), [&](const GeneratorControl &c) { return c.id == id; });
}
} // namespace

std::vector<GenerationRequest> LandscapePickerScreen::requestsOf(const std::vector<Entry> &entries)
{
	std::vector<GenerationRequest> requests;
	for (const auto &entry : entries)
		requests.push_back(entry.request);
	return requests;
}

void LandscapePickerScreen::recomputeIncompatible()
{
	incompatible.assign(entries.size(), {});
	incompatibleText.assign(entries.size(), {});
	for (std::size_t i = 0; i < entries.size(); ++i)
	{
		const auto &entry = entries[i];
		if (entry.method < 0)
			continue;
		incompatible[i] = validateGenerationRequest(entry.request, entry.request.definition());
		Glob2UI::DiagnosticText presenter;
		incompatibleText[i] = presenter(incompatible[i]);
	}
	fixes.assign(entries.size(), std::nullopt);
	for (std::size_t i = 0; i < entries.size(); ++i)
		if (!incompatible[i].empty())
			fixes[i] = nearestFix(entries[i].request);
}

// The smallest step through the shared dropdowns that makes `request` valid: a different colony
// count, or a different square size. Steps are counted in dropdown positions; on a tie the colony
// count wins, since it leaves the other landscapes' maps the same size. Each candidate is an
// up-front validateGenerationRequest, so no worker time is spent.
std::optional<LandscapePickerScreen::SettingsFix> LandscapePickerScreen::nearestFix(const GenerationRequest &request) const
{
	const auto &teams = sharedControl("teams");
	const auto &width = sharedControl("width");
	const auto &height = sharedControl("height");
	const auto &definition = request.definition();
	std::optional<SettingsFix> best;
	double bestCost = 0;
	auto offer = [&](double cost, SettingsFix fix)
	{
		if (!best || cost < bestCost)
		{
			best = std::move(fix);
			bestCost = cost;
		}
	};
	const int teamsAt = teams.indexOf(teams.get(request));
	for (int v : teams.values())
	{
		const int steps = std::abs(teams.indexOf(v) - teamsAt);
		if (steps == 0 || (best && steps >= bestCost))
			continue;
		GenerationRequest candidate = request;
		teams.set(candidate, v);
		if (validateGenerationRequest(candidate, definition).empty())
			offer(steps, {{{teams.id, v}}, GAGCore::FormattableString(tr("Switch to %0 colonies")).arg(teams.displayValue(v))});
	}
	const int widthAt = width.indexOf(width.get(request));
	const int heightAt = height.indexOf(height.get(request));
	for (int v : width.values())
	{
		if (height.indexOf(v) < 0)
			continue;
		const int steps = std::max(std::abs(width.indexOf(v) - widthAt), std::abs(height.indexOf(v) - heightAt));
		if (steps == 0 || (best && steps + 0.5 >= bestCost))
			continue;
		GenerationRequest candidate = request;
		width.set(candidate, v);
		height.set(candidate, v);
		if (validateGenerationRequest(candidate, definition).empty())
			offer(steps + 0.5, {{{width.id, v}, {height.id, v}},
								GAGCore::FormattableString(tr("Switch to %0 x %1")).arg(width.displayValue(v)).arg(height.displayValue(v))});
	}
	return best;
}

void LandscapePickerScreen::setShared(const GeneratorControl &control, int value)
{
	setShared(std::vector<std::pair<std::string, int>>{{control.id, value}});
}

void LandscapePickerScreen::setShared(const std::vector<std::pair<std::string, int>> &changes)
{
	for (auto &entry : entries)
		for (const auto &[id, value] : changes)
			sharedControl(id).set(entry.request, value);
	recomputeIncompatible();
	previewer.restart(requestsOf(entries));
	rebuild();
}

void LandscapePickerScreen::setUnavailableShown(bool shown)
{
	showUnavailable = shown;
	invalidate();
}

void LandscapePickerScreen::applySettingsFix(int index)
{
	if (index < 0 || index >= int(entries.size()) || !fixes[std::size_t(index)])
		return;
	const auto changes = fixes[std::size_t(index)]->changes;
	setShared(changes);
	select(index);
}

bool LandscapePickerScreen::matchesFilters(int index, int skip) const
{
	const auto &tags = entries[index].tags;
	for (int c = 0; c < int(filterCategories.size()); ++c)
		if (c != skip && !filters[c].empty() &&
			std::find(tags.begin(), tags.end(), filterCategories[c] + ":" + filters[c]) ==
				tags.end())
			return false;
	return true;
}

void LandscapePickerScreen::rebuild()
{
	visible.clear();
	for (int i = 0; i < int(entries.size()); ++i)
		if (matchesFilters(i, -1))
			visible.push_back(i);
	std::stable_sort(visible.begin(), visible.end(),
					 [this](int a, int b) { return entries[a].name < entries[b].name; });
	// The landscapes these settings rule out leave the grid for the trailing group. The check is
	// up front (validateGenerationRequest), so a card never appears and then drops out.
	unavailable.clear();
	const auto ruledOut = std::stable_partition(visible.begin(), visible.end(),
												[this](int i) { return incompatible[std::size_t(i)].empty(); });
	unavailable.assign(ruledOut, visible.end());
	visible.erase(ruledOut, visible.end());
	// The current landscape is never hidden away: when these settings rule it out, the group
	// opens so its card (and the way back to a valid setting) is in view.
	if (std::find(unavailable.begin(), unavailable.end(), selected) != unavailable.end())
		showUnavailable = true;

	reveal = true;
	layoutReady = false;
	invalidate();
}

std::optional<std::uint32_t> LandscapePickerScreen::chosenSeed() const
{
	if (selected < 0 || selected >= int(tiles.size()))
		return {};
	const auto &preview = tiles[selected].preview;
	// A retained old image is not a result for the request now being generated.
	if (preview.state != LandscapePreviewer::State::Ready ||
		previewer.revision(selected) != tiles[selected].revision)
		return {};
	return preview.seed;
}

GenerationRequest LandscapePickerScreen::chosenRequest() const
{
	if (selected < 0 || selected >= int(entries.size()))
		return GenerationRequest();
	return previewer.request(std::size_t(selected));
}

void LandscapePickerScreen::randomizeParameters()
{
	std::vector<GenerationRequest> requests;
	for (std::size_t i = 0; i < entries.size(); ++i)
	{
		GenerationRequest request = entries[i].request;
		// Each landscape draws from its own stream; a draw the generator refuses up front is
		// redrawn inside randomizeControls, so what goes to the workers is at least a valid
		// request. Should no draw at all be accepted, the entry keeps its own parameters.
		request.randomizeControls(GenerationContext::deriveSeed(GenerationContext::randomSeed(),
																"random/" + std::to_string(i)));
		redraws[i] = kRandomDraws;
		requests.push_back(request);
	}
	previewer.restart(std::move(requests));
	invalidate();
}

void LandscapePickerScreen::resetParameters()
{
	// FEEDBACK 2026-09-14: "we will also need a 'reset to defaults' button beside the 'randomize
	// parameters'". Every landscape on its registered controls at the sheet's size, colony count
	// and workers; nothing to redraw, since the defaults are known to make maps.
	std::vector<GenerationRequest> requests;
	for (std::size_t i = 0; i < entries.size(); ++i)
	{
		const GenerationRequest &shown = entries[i].request;
		GenerationRequest request;
		request.setMethodDefaults(shown.method);
		request.wDec = shown.wDec;
		request.hDec = shown.hDec;
		request.nbTeams = shown.nbTeams;
		request.nbWorkers = shown.nbWorkers;
		request.terrainType = shown.terrainType;
		redraws[i] = 0;
		requests.push_back(request);
	}
	previewer.restart(std::move(requests));
	invalidate();
}

void LandscapePickerScreen::refresh()
{
	for (std::size_t i = 0; i < tiles.size(); ++i)
	{
		auto &tile = tiles[i];
		const unsigned revision = previewer.revision(i);
		if (revision == tile.revision)
			continue;
		invalidate();
		tile.preview = previewer.preview(i);
		tile.revision = tile.preview.revision;
		if (tile.widget)
			tile.widget->cancelDrag();
		// A random set of parameters the world refused (every seed failed) is drawn again while
		// draws remain: the sheet should show maps, not failures, and the user asked for variety.
		if (tile.preview.state == LandscapePreviewer::State::Failed && redraws[i] > 0)
		{
			--redraws[i];
			GenerationRequest request = entries[i].request;
			request.randomizeControls(GenerationContext::deriveSeed(GenerationContext::randomSeed(),
																	"redraw/" + std::to_string(i)));
			previewer.reroll(i, request);
			continue;
		}
		if (tile.preview.state == LandscapePreviewer::State::Ready)
		{
			if (!tile.widget)
			{
				previews.push_back(std::make_unique<MapPreview>());
				tile.widget = previews.back().get();
				tile.widget->setAnimateChanges(false);
			}
			// MapPreview retains CPU pixels and creates surfaces only on a visible paint.
			tile.widget->setMapThumbnail(tile.preview.thumbnail);
			tile.widget->starts = tile.preview.starts;
		}
		else if (tile.preview.state == LandscapePreviewer::State::Failed && tile.widget)
			tile.widget->setState(MapPreview::State::Failed);
	}
}

LandscapePickerScreen::LandscapePickerScreen(const std::string &title, std::vector<Entry> entries, int selected)
	: title(title), entries(std::move(entries)), tiles(this->entries.size()), redraws(this->entries.size(), 0),
	  filterCategories(categoriesOf(this->entries)), filters(filterCategories.size()),
	  selected(std::clamp(selected, 0, std::max(0, int(this->entries.size()) - 1))),
	  previewer(requestsOf(this->entries), 2, true)
{
	recomputeIncompatible();
	rebuild();
}

LandscapePickerScreen::~LandscapePickerScreen() = default;

void LandscapePickerScreen::select(int index)
{
	if (index < 0 || index >= int(entries.size()))
		return;
	selected = index;
	reveal = true;
	host().focus("landscape/" + std::to_string(index), false);
	invalidate();
}

void LandscapePickerScreen::confirm()
{
	if (chosenSeed().has_value())
		endExecute(selected);
}

void LandscapePickerScreen::onTimer(Uint32 tick)
{
	// A synchronous host must present the initial layout and leave time for input between
	// attempts. Native generation runs independently and never needs polling here.
	updatePreviewPriority();
	if (layoutReady && previewer.threadCount() == 0 && Sint32(tick - nextPreviewTick) >= 0 && !host().popupOpen())
	{
		previewer.poll(viewportSlots);
		nextPreviewTick = SDL_GetTicks() + 100;
	}
	refresh();
	if (reveal && selected >= 0)
	{
		reveal = false;
		host().scrollIntoView("landscape/" + std::to_string(selected));
	}
}

// Cards nearest the viewport centre roll first; cards in view are the cooperative host's
// eligible set. Card bounds come from the laid-out tree, so grids and single columns share it.
void LandscapePickerScreen::updatePreviewPriority()
{
	host().layoutIfNeeded();
	auto *grid = host().find("landscape/grid");
	if (!grid)
		return;
	const fe::Rect viewport = grid->bounds;
	std::vector<std::pair<double, std::size_t>> distances;
	viewportSlots.clear();
	columns = 1;
	int firstY = -1;
	for (int i : visible)
	{
		auto *card = host().find("landscape/" + std::to_string(i));
		if (!card)
			continue;
		const fe::Rect box = card->bounds;
		if (firstY < 0)
			firstY = box.y;
		if (box.y == firstY)
		{
			int before = 0;
			for (int j : visible)
			{
				auto *other = host().find("landscape/" + std::to_string(j));
				if (other && other->bounds.y == firstY && other->bounds.x < box.x)
					++before;
			}
			columns = std::max(columns, before + 1);
		}
		const double dx = box.x + box.w / 2.0 - viewport.x - viewport.w / 2.0;
		const double dy = box.y + box.h / 2.0 - viewport.y - viewport.h / 2.0;
		distances.emplace_back(dx * dx + dy * dy, std::size_t(i));
		if (box.intersects(viewport))
			viewportSlots.push_back(std::size_t(i));
	}
	std::stable_sort(distances.begin(), distances.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
	std::vector<std::size_t> order;
	for (const auto &[distance, index] : distances)
		order.push_back(index);
	const int offset = grid->scrollOffset();
	if (!layoutReady || offset != priorityOffset)
		nextPreviewTick = SDL_GetTicks() + 100;
	if (!layoutReady || order != priorityOrder)
	{
		priorityOrder = std::move(order);
		previewer.prioritize(priorityOrder);
	}
	priorityOffset = offset;
	layoutReady = true;
}

void LandscapePickerScreen::onEvent(const SDL_Event &event)
{
	switch (event.type)
	{
	case SDL_EVENT_MOUSE_MOTION:
	case SDL_EVENT_MOUSE_WHEEL:
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_FINGER_DOWN:
	case SDL_EVENT_FINGER_MOTION:
		nextPreviewTick = SDL_GetTicks() + 150;
		break;
	default:
		break;
	}
	if ((event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) && (event.type == SDL_EVENT_WINDOW_FOCUS_LOST || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED))
	{
		layoutReady = false;
		for (auto &tile : tiles)
			if (tile.widget)
				tile.widget->cancelDrag();
	}
}

// Arrow keys move the selection through the visible grid while a card (or nothing) has focus.
bool LandscapePickerScreen::interceptEvent(const SDL_Event &event)
{
	if (event.type != SDL_EVENT_KEY_DOWN || host().popupOpen() || !host().editing().empty())
		return false;
	// Only a card or its preview image (or nothing) leaves the arrows to the grid.
	const auto &focused = host().focused();
	const bool onTile = focused.rfind("landscape/image/", 0) == 0 ||
						(focused.rfind("landscape/", 0) == 0 && focused.size() > 10 && std::isdigit(static_cast<unsigned char>(focused[10])));
	if (!focused.empty() && !onTile)
		return false;
	const auto key = event.key.key;
	const int step = key == SDLK_LEFT ? -1 : key == SDLK_RIGHT ? 1 : key == SDLK_UP ? -columns : key == SDLK_DOWN ? columns : 0;
	if (step != 0 && !visible.empty())
	{
		const auto at = std::find(visible.begin(), visible.end(), selected);
		const int pos = at == visible.end() ? 0 : int(at - visible.begin());
		select(visible[std::size_t(std::clamp(pos + step, 0, int(visible.size()) - 1))]);
		return true;
	}
	if (key == SDLK_RETURN || key == SDLK_KP_ENTER)
	{
		confirm();
		return true;
	}
	return false;
}

Element LandscapePickerScreen::tile(int i, const Presentation &p, bool compact)
{
	auto &entry = entries[std::size_t(i)];
	auto &tileState = tiles[std::size_t(i)];
	const bool enabled = incompatible[std::size_t(i)].empty();
	const bool current = i == selected;
	const int image = p.pt(compact ? 150 : 176);
	Element picture;
	std::string note;
	if (!enabled)
	{
		// The reason lives in the preview square itself: there is no map to preview for a
		// disabled landscape, so the square becomes the status message.
		fe::CardOptions box;
		box.color = theme().palette.disabled;
		box.shadow = false;
		box.padding = p.pt(12);
		// At least the preview's square, taller when the explanation needs it.
		picture = fe::constrained({image, image, image, fe::Constraints::Unbounded},
								  fe::card(fe::paragraph(incompatibleText[std::size_t(i)], {fe::FontRole::Support, true}), box));
	}
	else if (tileState.widget && tileState.widget->isThumbnailLoaded())
	{
		auto *widget = tileState.widget;
		widget->markerSize = compact ? 12 : 14;
		// Passive images let the card handle taps and the grid handle swipes.
		picture = fe::canvas("landscape/image/" + std::to_string(i), {image, image},
							 [widget](fe::Canvas &c, fe::Rect r, const fe::Frame &)
							 {
								 widget->setScreenRectangle(r.x, r.y, r.w, r.h);
								 if (auto *surface = c.surface()) // null on a recording canvas
									 widget->paint(surface);
							 });
		note = std::to_string(widget->getLastWidth()) + " x " + std::to_string(widget->getLastHeight()) + "  /  " +
			   std::to_string(widget->starts.size()) + " " + tr("colonies");
	}
	else
	{
		// Still rolling, or briefly Ready with no surface yet: never a blank square.
		fe::CardOptions box;
		box.color = theme().palette.placeholder;
		box.shadow = false;
		box.padding = 0;
		picture = fe::sized({image, image}, fe::card(fe::empty(), box));
		note = tileState.preview.state == LandscapePreviewer::State::Failed ? tr("Preview unavailable") : tr("Generating preview...");
	}
	if (tileState.preview.state == LandscapePreviewer::State::Ready && enabled)
		note = std::to_string(tileState.preview.width) + " x " + std::to_string(tileState.preview.height) + "  /  " +
			   std::to_string(tileState.preview.starts.size()) + " " + tr("colonies");
	fe::ButtonOptions options;
	options.selected = current;
	options.enabled = enabled;
	options.alignLeft = true;
	options.minHeight = 1;
	auto action = [this, i]
	{
		if (i == selected)
			confirm();
		else
			select(i);
	};
	std::vector<Element> lines{fe::center(picture), fe::label(entry.name)};
	if (!note.empty())
		lines.push_back(fe::caption(note));
	if (!enabled && fixes[std::size_t(i)])
		lines.push_back(fe::button("landscape/fix/" + std::to_string(i), fixes[std::size_t(i)]->label,
								   [this, i] { applySettingsFix(i); }));
	auto content = fe::padding(fe::Insets::all(p.pt(8)), fe::column(std::move(lines), {p.pt(4)}));
	options.accessibleLabel = entry.name;
	return fe::stack({fe::button("landscape/" + std::to_string(i), "", action, options), content});
}

Element LandscapePickerScreen::build(const Presentation &p)
{
	const bool compact = p.compact() || p.safe.w < p.pt(800);
	std::vector<Element> header;
	header.push_back(fe::paragraph(Glob2UI::libraryText("Each landscape is shown as a real map at the size and colony count below, which you can change here. "
								   "Use one to play the map shown."),
								   {fe::FontRole::Support}));
	// Tag filters, browsed like a catalog: a category narrows the list to entries
	// carrying its chosen value (AND across categories; "Any" leaves a category unfiltered).
	std::vector<Element> bar;
	for (int c = 0; c < int(filterCategories.size()); ++c)
	{
		// Faceted like a shopping catalog: an option is only offered if it leaves at least one
		// result once the OTHER active filters are applied too.
		int pool = 0;
		std::map<std::string, int> counts;
		const std::string prefix = filterCategories[std::size_t(c)] + ":";
		for (int i = 0; i < int(entries.size()); ++i)
			if (matchesFilters(i, c))
			{
				++pool;
				for (const auto &tag : entries[std::size_t(i)].tags)
					if (tag.compare(0, prefix.size(), prefix) == 0)
						++counts[tag.substr(prefix.size())];
			}
		if (!filters[std::size_t(c)].empty())
			counts.try_emplace(filters[std::size_t(c)], 0);
		std::vector<std::string> values;
		std::vector<std::string> options{"Any " + tagLabel(filterCategories[std::size_t(c)]) + " (" + std::to_string(pool) + ")"};
		for (const auto &[value, count] : counts)
		{
			values.push_back(value);
			options.push_back(tagLabel(value) + " (" + std::to_string(count) + ")");
		}
		const auto match = std::find(values.begin(), values.end(), filters[std::size_t(c)]);
		const int current = filters[std::size_t(c)].empty() || match == values.end() ? 0 : int(match - values.begin()) + 1;
		bar.push_back(fe::choice("landscape/filter/" + std::to_string(c), options, current,
								 [this, c, values](int index)
								 {
									 filters[std::size_t(c)] = index <= 0 ? std::string() : values[std::size_t(index - 1)];
									 rebuild();
								 }));
	}
	// Map size and colony count, editable right here: changing either reforms every entry's
	// request and rerolls every visible preview at once, so the whole grid updates together.
	for (const auto &id : {"width", "height", "teams"})
	{
		const auto found = std::find_if(GenerationRequest::sharedControls().begin(), GenerationRequest::sharedControls().end(),
										[&](const GeneratorControl &c) { return c.id == id; });
		const auto &control = *found;
		std::vector<std::string> options;
		for (int v : control.values())
			options.push_back(std::to_string(control.displayValue(v)));
		bar.push_back(fe::row({fe::caption(tr(control.label)),
							   fe::expanded(fe::choice("landscape/" + std::string(id), options, control.indexOf(control.get(entries.front().request)),
													   [this, control](int index) { setShared(control, control.valueAt(index)); }))},
							  {p.pt(4), fe::CrossAlign::Center}));
	}
	// Larger mobile text needs wider fields, rather than wrapping numeric choices.
	header.push_back(fe::wrap(std::move(bar), {p.pt(6), p.pt(140 * (p.touch ? p.textScale : 1))}));
	std::vector<Element> cards;
	for (int i : visible)
		cards.push_back(tile(i, p, compact));
	fe::WrapOptions grid;
	grid.minChildWidth = p.pt(compact ? 150 : 200);
	grid.gap = p.pt(12);
	// Narrow screens scroll the controls away with the grid instead of squeezing it, and so
	// does a catalog with more filter categories than a fixed header can hold at large text.
	const bool headerScrolls = compact || filterCategories.size() > 6;
	std::vector<Element> sections;
	if (headerScrolls)
		sections.push_back(fe::column(std::move(header), {p.pt(8)}));
	sections.push_back(fe::wrap(std::move(cards), grid));
	if (!unavailable.empty())
	{
		// One quiet row after the maps, so the grid stays all maps while nothing is hidden for
		// good: open, it shows each ruled-out landscape with its reason and a one-step fix.
		fe::ButtonOptions toggle;
		toggle.flat = true;
		toggle.alignLeft = true;
		const std::string label = showUnavailable ? tr("Hide landscapes that need different settings")
												  : std::string(GAGCore::FormattableString(tr("Show %0 more landscapes that need different settings"))
																	.arg(int(unavailable.size())));
		sections.push_back(fe::button("landscape/unavailable", label,
									  [this] { setUnavailableShown(!showUnavailable); }, toggle));
		if (showUnavailable)
		{
			std::vector<Element> ruledOut;
			for (int i : unavailable)
				ruledOut.push_back(tile(i, p, compact));
			// Pad to the main grid's column count so a short row keeps the grid's card width.
			while (int(ruledOut.size()) < columns)
				ruledOut.push_back(fe::empty());
			sections.push_back(fe::wrap(std::move(ruledOut), grid));
		}
	}
	Element gridElement = fe::scroll("landscape/grid", fe::column(std::move(sections), {p.pt(10)}));
	{
		// Every landscape by name, in the constructor's order; those filtered out or needing
		// other settings are listed but cannot be chosen.
		std::vector<std::string> names;
		std::vector<bool> allowed;
		for (std::size_t i = 0; i < entries.size(); ++i)
		{
			names.push_back(entries[i].name);
			allowed.push_back(incompatible[i].empty() &&
							  std::find(visible.begin(), visible.end(), int(i)) != visible.end());
		}
		gridElement = std::make_shared<LandscapeChoice>(gridElement, "landscape/choice", "Landscape",
														std::move(names), std::move(allowed), selected,
														[this](int index) { select(index); });
	}
	if (headerScrolls)
		header.clear();
	const bool valid = selected >= 0 && selected < int(entries.size());
	const std::string useLabel = tr("Use") + (valid && !compact ? " " + entries[std::size_t(selected)].name : "");
	// Why Use is unavailable, for inspection: it waits for the shown map of the selection.
	std::string useBlocked;
	if (!valid)
		useBlocked = "Choose a landscape first";
	else if (!chosenSeed().has_value())
		useBlocked = tiles[std::size_t(selected)].preview.state == LandscapePreviewer::State::Failed
						 ? "The selected landscape has no map to use (its preview failed); choose "
						   "another or Regenerate all"
						 : "The selected landscape's map is still generating; wait until landscape/use "
						   "is enabled (ui_wait {key: \"landscape/use\", enabled: true})";
	Element actionRow;
	if (compact)
	{
		// Narrow screens keep Back and Use reachable and fold the sheet-wide actions into a menu.
		fe::ChoiceOptions more;
		more.compactLabel = tr("More");
		auto menu = fe::choice("landscape/more", {tr("Regenerate all"), tr("Randomize parameters"), tr("Reset to defaults")}, -1,
							   [this](int index)
							   {
								   if (index == 0)
									   previewer.regenerate();
								   else if (index == 1)
									   randomizeParameters();
								   else
									   resetParameters();
							   },
							   more);
		actionRow =
			fe::row({fe::compactButton("landscape/back", tr("Back"), fe::UIIcon::Back,
									   [this] { endExecute(CANCEL); }, p,
									   {false, false, true, false, false, false, SDLK_ESCAPE}),
					 fe::expanded(menu),
					 fe::expanded(fe::button("landscape/use", useLabel, [this] { confirm(); },
											 {.primary = true, .enabled = valid && chosenSeed().has_value(),
											  .disabledReason = useBlocked}))},
					{p.pt(6), fe::CrossAlign::Stretch});
	}
	else
		actionRow = fe::actions({{"landscape/back", tr("Back"), [this] { endExecute(CANCEL); }, false, SDLK_ESCAPE},
								 {"landscape/regenerate", tr("Regenerate all"), [this] { previewer.regenerate(); }},
								 {"landscape/randomize", tr("Randomize parameters"), [this] { randomizeParameters(); }},
								 {"landscape/reset", tr("Reset to defaults"), [this] { resetParameters(); }},
								 {"landscape/use", useLabel, [this] { confirm(); }, true, SDLK_UNKNOWN, valid && chosenSeed().has_value(), {}, useBlocked}},
								p);
	auto body = compact ? fe::column({fe::expanded(gridElement)}) : fe::column({fe::column(std::move(header), {p.pt(8)}), fe::expanded(gridElement)}, {p.pt(10)});
	fe::CardOptions cardOptions;
	cardOptions.padding = p.pt(compact ? 10 : 16);
	return fe::center(fe::maxWidth(p.pt(1120), fe::card(fe::column({fe::heading(title), fe::expanded(body), fe::divider(), actionRow}, {p.pt(8)}), cardOptions)));
}

// Completion and visual settling are separate: a delivered thumbnail may still
// be crossfading. Failed/incompatible cards are terminal, explicitly labeled UI.
bool LandscapePickerScreen::presentationSettled() const
{
	if (busy())
		return false;
	for (int i : visible)
		if (incompatible[std::size_t(i)].empty() && tiles[std::size_t(i)].widget)
		{
			auto *widget = tiles[std::size_t(i)].widget;
			const bool shown = std::find(viewportSlots.begin(), viewportSlots.end(), std::size_t(i)) != viewportSlots.end();
			if (!shown)
				continue;
			if (widget->getState() != MapPreview::State::Failed && !widget->isPresentationSettled())
				return false;
		}
	return true;
}
