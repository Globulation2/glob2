// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GeneratorControls.h"
#include "StartQuality.h"
#include <string>
#include <vector>
#include <functional>
#include <memory>
class GenerationWorld;
struct GenerationContext;
struct GeneratorDefinition
{
	const char *id;
	int legacyId;
	const char *nameKey;
	unsigned revision;
	bool editorOnly;
	std::vector<GeneratorControl> controls;
	std::function<bool(GenerationWorld &, GenerationContext &)> generate;
	bool hasStartingColonies = true;
	// Optional pure checks for relationships between controls and generator-specific topology.
	std::function<std::string(const GenerationRequest &)> validateRequest;
	std::function<std::string(const GenerationWorld &, const GenerationContext &)> validateWorld;
	// Catalog facets for browsing (the landscape picker's tag filters), each "category:value"
	// (e.g. "terrain:natural", "feature:river", "style:wide-open"): what a player scanning a
	// shelf of landscapes would use to narrow the list. Set by each generator's own
	// ...Definition() alongside its other registration fields (controls, revision, ...) rather
	// than in a separate lookup table, so tagging a generator stays colocated with the rest of
	// its registration and there is nothing extra to keep in sync when adding one. Required for
	// every non-editor-only generator (GeneratorRegistry's constructor checks it). Built-ins use
	// the vocabulary in GeneratorTags.h (docs/map-generators/tags.md), which a test enforces.
	std::vector<std::string> tags;
	// Keeps imported metadata and frozen module bytes alive, including during worker jobs.
	std::shared_ptr<const void> owner;
	std::string packageHash;
	unsigned apiVersion = 0;
	std::function<std::string(std::string_view, std::string_view)> translate;
	// Detached starting settlements can each receive the shared starting-worker count.
	// Their generator validator must also verify the workforce at each settlement.
	bool workersPerStartingSwarm = false;
};
