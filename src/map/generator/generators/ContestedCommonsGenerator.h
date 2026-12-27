// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "GeneratorDefinition.h"
struct ContestedCommonsOptions
{
	int homeSize, commonsSize, moatWidth, causewayWidth;
	int homeDesign; // 0 draws one
	bool causeways;
	int homeCrops;	// percent
	int centre;		// 0 draws one: quarry, lake, orchard, open ground
	int patchSize, waviness, openGround; // percent
	int quarries, orchards, ponds;		 // patches of each
	int pondSize, fertility, loops;		 // percent
	int coves, islets;					 // between two landings; to a colony
	bool lanes, ditches, cliffs, jaggedCoasts;
	int wheat, wood, stone, algae, fruit; // percentages of the default amounts
	explicit ContestedCommonsOptions(const GenerationRequest &r);
};
GeneratorDefinition contestedCommonsDefinition();
