// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"
struct FreeCitiesOptions
{
	int radius, gates, width, pondSize, landmark;
	int wheat, wood, stone, fruit; // percentages of the default amounts
	explicit FreeCitiesOptions(const GenerationRequest &r);
};
GeneratorDefinition freeCitiesDefinition();
