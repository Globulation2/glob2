// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"
struct CentralQuarryOptions
{
	int lakeSize;   // the lake's radius in tiles (shrunk to fit a small map)
	int islandSize; // the island's radius, as a percentage of the lake's
	int quarrySize; // stone tiles on the pit's faces: the only stone on the map
	int sandBars;   // crossings from the shore to the pit, each with a gate in its wall
	int pit;        // 0 drawn per map, else 1 + the pit's design
	bool haulRoads; // paved roads from every colony to the pit
	int woodland;   // percentage of the country under woodland rather than open farmland
	int wheat, wood, algae, fruit; // percentages of the default amounts
	explicit CentralQuarryOptions(const GenerationRequest &r);
};
GeneratorDefinition centralQuarryDefinition();
