// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"
struct TwinShoresOptions
{
	/// The island's length as a percentage of the map along it; the rest is the sea at its ends.
	int islandLength;
	/// What marks the middle of an island: 0 narrows, 1 an inlet, 2 a ridge. Random resolves to
	/// one of them from the seed.
	int divide;
	int wheat, wood, stone, algae, fruit; // percentages of the default amounts
	explicit TwinShoresOptions(const GenerationRequest &r);
};
GeneratorDefinition twinShoresDefinition();
