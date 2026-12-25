// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"
struct MarchlandOptions
{
	int prizes;    // how many prizes are strung through the march
	int march;     // how much of the country is commons instead of homeland: 8 (least) to 40 (most)
	int levelling; // how hard the search equalises the walk to each prize, 0 to 100
	int lakes;     // the share of the country under water, percent
	int landform;  // 0 drawn per seed, else 1 river, 2 range, 3 lake chain, 4 forest belt
	int prizeMix;  // 0 mixed, else every prize is 1 a grove, 2 a quarry, 3 an oasis
	int wheat, wood, stone, fruit; // percentages of the default amounts
	explicit MarchlandOptions(const GenerationRequest &r);
};
GeneratorDefinition marchlandDefinition();
