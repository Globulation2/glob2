// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"
struct RiftCountryOptions
{
	int plateSize;    // tiles between neighbouring plate centres
	int glacierWidth; // tiles of ice across a glacier tongue
	int homeSize;     // radius of a home's garden
	int wheat, wood, stone, algae, fruit; // percentages of the default amounts
	explicit RiftCountryOptions(const GenerationRequest &r);
};
GeneratorDefinition riftCountryDefinition();
