// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <string>
#include <vector>
// The catalog tag vocabulary for built-in generators (GeneratorDefinition::tags), described
// for players and authors in docs/map-generators/tags.md. Imported packages may use any
// "category:value"; built-ins are held to this table by the registry test so the landscape
// picker's filters stay a small, consistent set.
namespace GeneratorTags
{
struct Category
{
	const char *name;
	// How many values a playable generator carries: at least `minimum`, at most `maximum`.
	int minimum;
	int maximum;
	std::vector<const char *> values;
};
inline const std::vector<Category> &vocabulary()
{
	static const std::vector<Category> categories = {
		{"terrain", 1, 1, {"natural", "urban", "arena", "stronghold", "novelty"}},
		{"style", 1, 8, {"wide-open", "tight-building", "sprawling", "expansion", "siege", "fortified"}},
		{"water", 1, 1, {"scarce", "moderate", "abundant", "dominant"}},
		{"land", 1, 1, {"connected", "shared-islands", "separate-islands"}},
		{"access", 1, 4, {"open", "chokepoints", "swimming", "clearing"}},
		{"homes", 1, 1, {"open", "defined", "walled"}},
		{"center", 1, 1, {"none", "prize", "open-ground", "water", "barrier", "stronghold"}},
		{"fruit", 1, 2, {"none", "home", "scattered", "contested", "central"}},
		{"vegetation", 1, 1, {"barren", "sparse", "moderate", "lush"}},
		{"economy", 1, 3, {"balanced", "scarce-wheat", "rich-wheat", "scarce-wood", "rich-wood", "scarce-stone", "rich-stone"}},
		{"layout", 1, 1, {"organic", "radial", "grid", "banded", "recursive", "figurative"}},
		{"feature", 0, 32,
		 {"lakes", "river", "ocean", "canals", "moats", "fords", "swamp", "tidal", "oases", "islands",
		  "mountains", "cliffs", "canyons", "craters", "plains", "desert", "snow", "volcanic", "caves",
		  "chasms", "terraces", "forest", "orchard", "farmland", "hedges", "stone-walls", "roads",
		  "bridges", "causeways", "maze", "hexagons", "novelty-shapes"}},
		{"fairness", 0, 2, {"exact-symmetry", "repeated-wedge", "stamped-lattice", "solved-rope", "solved-catchment"}},
		{"special", 0, 1, {"editor-only"}},
	};
	return categories;
}
// Empty when `tags` is a valid set for a built-in generator, otherwise what is wrong with it.
// An editor-only generator needs no required category, but its tags must still be known.
inline std::string problem(const std::vector<std::string> &tags, bool editorOnly)
{
	std::vector<int> counts(vocabulary().size(), 0);
	for (std::size_t i = 0; i < tags.size(); ++i)
	{
		const auto &tag = tags[i];
		if (std::find(tags.begin(), tags.begin() + std::ptrdiff_t(i), tag) != tags.begin() + std::ptrdiff_t(i))
			return "duplicate tag " + tag;
		const auto colon = tag.find(':');
		bool known = false;
		for (std::size_t c = 0; c < vocabulary().size() && colon != std::string::npos; ++c)
		{
			const auto &category = vocabulary()[c];
			if (tag.compare(0, colon, category.name) != 0)
				continue;
			for (const char *value : category.values)
				known = known || tag.compare(colon + 1, std::string::npos, value) == 0;
			++counts[c];
		}
		if (!known)
			return "unknown tag " + tag;
	}
	for (std::size_t c = 0; c < vocabulary().size(); ++c)
	{
		const auto &category = vocabulary()[c];
		if (counts[c] > category.maximum)
			return std::string("too many ") + category.name + ": tags";
		if (!editorOnly && counts[c] < category.minimum)
			return std::string("missing a ") + category.name + ": tag";
	}
	for (const char *exclusive : {"fruit:none", "economy:balanced"})
		if (std::find(tags.begin(), tags.end(), exclusive) != tags.end())
		{
			const auto prefix = std::string(exclusive).substr(0, std::string(exclusive).find(':') + 1);
			if (std::count_if(tags.begin(), tags.end(), [&](const std::string &t) { return t.compare(0, prefix.size(), prefix) == 0; }) > 1)
				return std::string(exclusive) + " cannot be combined with another " + prefix + " tag";
		}
	return {};
}
} // namespace GeneratorTags
