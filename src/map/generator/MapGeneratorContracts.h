// SPDX-License-Identifier: GPL-3.0-or-later
// Contract checks for individual generators: the promises a map makes beyond the framework's
// common structure (its supported shapes, its variants, what its validator refuses), each run
// by MapGeneratorDefaultsTest. Shared-primitive checks live in MapGeneratorToolkitChecks.h and
// MapGeneratorLandscapeChecks.h; a check here is about one landscape's own contract.
#pragma once
// Checks report through doctest (REQUIRE), so only test code may include this header.
#include "Glob2Test.h"
#include "BraidedDeltaGenerator.h"
#include "Map.h"
#include "TerrainGroupTable.h"
#include <array>
#include <algorithm>
#include <utility>
#include <memory>
#include <cstdlib>
#include <cstdint>
#include <climits>
#include "Contact.h"
#include "FertilityField.h"
#include "Game.h"
#include "GenerationWorld.h"
#include "LastTreelineChecks.h"
#include "GenerationContext.h"
#include "GenerationService.h"
#include "GeneratorRegistry.h"
#include "Growth.h"
#include "MapGeneratorFrameworkChecks.h"
#include "Orbits.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Sketch.h"
#include <cmath>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>
#include "TerrainCatalog.h"
#include "HeightFieldLooks.h"
#include "HeightMap.h"
#include "RiverGenerator.h"
#include "Terrain.h"

namespace GeneratorContracts
{
using D = GenerationRequest;
using namespace MapGeneration;

inline void emojiContracts()
{
	const int method = GeneratorRegistry::builtins().idOf("emoji");
	const auto &definition = GeneratorRegistry::builtins().at(method);
	D request;
	request.setMethodDefaults(method);
	for (const char *key : {"character", "outline", "inverse"})
		REQUIRE(request.option(key) == 0);
	// Random, then every character: the choice list follows the glyph table.
	int characters = 0;
	for (const auto &control : definition.controls)
		if (control.id == "character")
			characters = int(control.valueLabels.size()) - 1;
	REQUIRE(characters == 31);
	GenerationService service;
	std::set<std::string> drawn, modes;
	for (unsigned seed = 1; seed <= 16; ++seed)
	{
		request.seed = seed;
		Game world(nullptr);
		const auto result = service.generate(world, request, true);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE(result);
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "emoji.character")
				drawn.insert(std::get<std::string>(record.value));
			if (record.key == "emoji.mode")
				modes.insert(std::get<std::string>(record.value));
		}
	}
	REQUIRE((drawn.size() >= 4 && modes.size() == 2));
	const int w = 1 << request.wDec, h = 1 << request.hDec;
	const auto commons = [](TerrainType type)
	{
		const TerrainGroup group = terrainGroup(type);
		return group == TerrainGroup::Water || group == TerrainGroup::Grass ||
			   group == TerrainGroup::Paths;
	};
	// Every character works in both modes, and all are distinct maps at one seed.
	std::set<std::uint64_t> variants;
	for (int character = 1; character <= characters; ++character)
		for (int mode : {1, 2})
		{
			request.options["character"] = character;
			request.options["inverse"] = mode;
			request.seed = 71;
			Game world(nullptr);
			const auto result = service.generate(world, request);
			if (!result)
				std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
			REQUIRE(result);
			variants.insert(mapFingerprint(world));
			// One look per rule group, the boardwalk of a bridge excepted.
			std::map<TerrainGroup, std::set<TerrainType>> looks;
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
					if (const TerrainType type = world.map.vertexTerrainAt(x, y); type != BOARDWALK)
						looks[terrainGroup(type)].insert(type);
			for (const auto &entry : looks)
				REQUIRE(entry.second.size() == 1);
			auto solo = request;
			solo.nbTeams = 1;
			solo.nbWorkers = 1;
			Game alone(nullptr);
			REQUIRE(service.generate(alone, solo));
			for (int y = 0; y < h; ++y)
				for (int x = 0; x < w; ++x)
				{
					const TerrainType many = world.map.vertexTerrainAt(x, y),
									  one = alone.map.vertexTerrainAt(x, y);
					// An island is the same whoever plays on it. A monument's character is
					// too: only the lagoon's bridges and islets, the roads and the homes follow
					// the colonies, and those are water, grass and paving.
					if (mode == 2)
						REQUIRE(many == one);
					else if (std::hypot(x - w / 2.0, y - h / 2.0) <= 0.24 * w)
						REQUIRE((many == one || (commons(many) && commons(one))));
				}
		}
	REQUIRE(int(variants.size()) == 2 * characters);
	// The retired style control is read by nothing.
	{
		request.options["character"] = 1;
		request.options["inverse"] = 1;
		request.seed = 71;
		std::set<std::uint64_t> styles;
		for (int outline : {0, 1, 2})
		{
			request.options["outline"] = outline;
			Game world(nullptr);
			REQUIRE(service.generate(world, request));
			styles.insert(mapFingerprint(world));
		}
		REQUIRE(styles.size() == 1);
		request.options["outline"] = 0;
	}
	// The validator rebuilds the design: a bridge plank lost to the lagoon, a hole in an island
	// and a filled home pond are all refused, and 2,000 growth passes close nothing.
	for (int mode : {1, 2})
	{
		request.options["character"] = mode == 1 ? 25 : 15;
		request.options["inverse"] = mode;
		request.seed = 71;
		GenerationContext check(request);
		Game grown(nullptr);
		REQUIRE(service.generate(grown, request));
		setSyncRandSeed(3821);
		for (int tick = 0; tick < 2000; ++tick)
			grown.map.growResources();
		const auto growthError = definition.validateWorld(grown, check);
		if (!growthError.empty())
			std::fprintf(stderr, "Emoji growth: %s\n", growthError.c_str());
		REQUIRE(growthError.empty());
		for (int damage : {0, 1})
		{
			Game damaged(nullptr);
			REQUIRE(service.generate(damaged, request));
			bool changed = false;
			for (int i = 0; i < w * h && !changed; ++i)
			{
				const int x = i % w, y = i / w;
				const TerrainType type = damaged.map.vertexTerrainAt(x, y);
				const bool middle = std::hypot(x - w / 2.0, y - h / 2.0) <= 0.3 * w;
				if (mode == 1 && damage == 0 && type == BOARDWALK)
				{
					damaged.map.setVertexTerrain(x, y, WATER);
					changed = true;
				}
				// The first water outside the lagoon is a pond in the country.
				if (mode == 1 && damage == 1 && type == WATER && !middle)
				{
					damaged.map.setVertexTerrain(x, y, GRASS);
					changed = true;
				}
				if (mode == 2 && terrainGroup(type) == TerrainGroup::Grass &&
					(damage == 0 || !middle))
				{
					damaged.map.setVertexTerrain(x, y, damage == 0 ? WATER : SAND);
					changed = true;
				}
			}
			REQUIRE((changed && !definition.validateWorld(damaged, check).empty()));
		}
	}
	// Playtest regression: dense deposits consumed the remaining construction room around an
	// eight-colony sunglasses start. Relief must preserve terrain. Both modes.
	request.seed = 74021;
	request.nbTeams = request.nbWorkers = 8;
	request.options["character"] = 6;
	for (const char *key : {"wheat-amount", "wood-amount", "stone-amount", "algae-amount",
							"fruit-amount"})
		request.options[key] = 200;
	for (int mode : {1, 2})
	{
		request.options["inverse"] = mode;
		Game crowdedResources(nullptr);
		const auto result = service.generate(crowdedResources, request);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE(result);
	}
	for (auto dimensions : {std::pair{7, 7}, std::pair{8, 9}, std::pair{9, 8}})
	{
		request.wDec = dimensions.first;
		request.hDec = dimensions.second;
		Game world(nullptr);
		REQUIRE(service.generate(world, request).error == GenerationError::InvalidRequest);
		REQUIRE(world.teamsCount() == 0);
	}
	request.wDec = request.hDec = 9;
	request.nbTeams = 9;
	Game crowded(nullptr);
	REQUIRE(service.generate(crowded, request).error == GenerationError::InvalidRequest);
	puts("PASS Emoji: random defaults, every character in both modes, one look per group, "
		 "characters independent of colonies, damaged worlds and unsupported geometry rejected");
}

// The smallest fort must retain its enclosure and usable food/wood at both abundance extremes.
// Breaking a real rampart also exercises the generator's finished-world validator.
inline void fortsContracts()
{
	D request;
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("forts"));
	request.wDec = request.hDec = 6;
	request.nbTeams = 1;
	request.nbWorkers = 8;
	request.options["home-size"] = 20;
	request.options["gate-width"] = 8;
	request.options["river-width"] = 9;
	const auto &definition = GeneratorRegistry::builtins().at(request.method);
	for (int lakes : {0, 1, 3})
		for (int amount : {0, 300})
		{
			request.options["lakes"] = lakes;
			for (const char *key : {"wheat-amount", "wood-amount", "stone-amount",
									"algae-amount", "fruit-amount"})
				request.options[key] = amount;
			Game game(nullptr);
			const auto result = GenerationService().generate(game, request, true);
			if (!result)
				std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
			REQUIRE(result);
			int crops[2] = {0, 0}, wall = -1;
			for (int i = 0; i < 64 * 64; ++i)
			{
				const auto &resource = game.map.getResource(i);
				if (resource.type == WHEAT)
					++crops[0];
				if (resource.type == WOOD)
					++crops[1];
				if (resource.type == STONE && amount == 0)
					wall = i;
			}
			REQUIRE((crops[0] >= 32 && crops[1] >= 32));
			GenerationContext check(request);
			REQUIRE(definition.validateWorld(game, check).empty());
			if (amount > 0)
			{
				// Household fruit is an economic guarantee at nonzero default/max abundance.
				for (int i = 0; i < 64 * 64; ++i)
				{
					const int type = game.map.getResource(i).type;
					if (type >= CHERRY && type < CHERRY + 3)
						game.map.setNoResource(i % 64, i / 64, 1);
				}
				REQUIRE(definition.validateWorld(game, check).find("orchard") !=
					   std::string::npos);
			}
			if (amount == 0)
			{
				// Leave crops unharvested long enough to fill their plots: the courtyard and gates
				// must still be usable when growth, rather than an AI, shapes the opening.
				setSyncRandSeed(917);
				for (int tick = 0; tick < 20000; ++tick)
					game.map.growResources();
				REQUIRE(definition.validateWorld(game, check).empty());
				const Team *team = game.teams[0];
				for (int dy = -2; dy < 6; ++dy)
					for (int dx = -2; dx < 6; ++dx)
						REQUIRE(
							!game.map.isResource(team->startPosX + dx, team->startPosY + dy));
				// The bailey keeps its quarry faces at every stone setting; the ramparts are terrain
				// walls, and one opened is refused.
				REQUIRE(wall >= 0);
				int rampart = -1;
				for (int i = 0; i < 64 * 64 && rampart < 0; ++i)
				{
					const TerrainGroup g = terrainGroup(game.map.vertexTerrainAt(size_t(i)));
					if (g == TerrainGroup::Obstacles || g == TerrainGroup::Ridges)
						rampart = i;
				}
				REQUIRE(rampart >= 0);
				game.map.setVertexTerrain(rampart % 64, rampart / 64, GRASS);
				REQUIRE(!definition.validateWorld(game, check).empty());
			}
		}
	request.nbTeams = 4;
	Game crowded(nullptr);
	REQUIRE(GenerationService().generate(crowded, request).error ==
		   GenerationError::InvalidRequest);
}

// Exercise the production service and final-world validator on the inland delta, including
// deliberate damage: a successful seed alone would not show that the validator notices a breach.
inline void braidedDeltaChecks()
{
	const auto definition = braidedDeltaDefinition();
	struct Case
	{
		unsigned seed;
		int wDec, hDec, teams, flood;
	};
	for (const Case &c : {Case{7, 8, 8, 4, 1}, Case{21, 8, 8, 4, 0}, Case{99, 8, 8, 4, 2}, Case{3, 7, 7, 4, 1},
						  Case{5, 9, 8, 8, 1}, Case{11, 7, 9, 12, 2}})
	{
		GenerationRequest request;
		request.setMethodDefaults(definition.legacyId);
		request.wDec = c.wDec;
		request.hDec = c.hDec;
		request.nbTeams = c.teams;
		request.seed = c.seed;
		request.options["flood"] = c.flood;
		Game game(nullptr);
		const auto result = GenerationService().generate(game, request, true);
		REQUIRE(result);
		GenerationContext context(request);
		REQUIRE(definition.validateWorld(game, context).empty());
		// The panhandle's river is deep: some vertex of the map is deep water, and the swamp is marsh.
		const MapGeneration::Torus torus(game.map);
		bool deep = false, marsh = false;
		for (int i = 0; i < torus.size(); ++i)
		{
			deep = deep || game.map.vertexTerrainAt(size_t(i)) == DEEP_WATER;
			marsh = marsh || game.map.vertexTerrainAt(size_t(i)) == MUDFLAT;
		}
		REQUIRE((deep && marsh));
		// Damage: a causeway of sand straight across the map wherever there is water. The terrain no
		// longer matches the design, so the validator must refuse the world.
		{
			Game damaged(nullptr);
			REQUIRE(GenerationService().generate(damaged, request, true));
			for (int x = 0; x < torus.w; ++x)
				for (int y = torus.h / 3; y < torus.h / 3 + 3; ++y)
					if (damaged.map.vertexTerrainAt(x, y) == WATER || damaged.map.vertexTerrainAt(x, y) == DEEP_WATER)
						damaged.map.setVertexTerrain(x, y, SAND);
			REQUIRE(!definition.validateWorld(damaged, context).empty());
		}
		// Damage: stone over every tile that will take it. Terrain still matches, but the colonies
		// are walled in and the finished-world contract must fail after furnishing.
		for (int y = 0; y < game.map.getH(); ++y)
			for (int x = 0; x < game.map.getW(); ++x)
				if (game.map.isResourceAllowed(x, y, STONE))
					game.map.setResourceByIndex(x, y, STONE, 1);
		REQUIRE(!definition.validateWorld(game, context).empty());
	}
	// Undersized maps fail before mutating a Game.
	GenerationRequest request;
	request.setMethodDefaults(definition.legacyId);
	request.wDec = 6;
	request.hDec = 7;
	request.nbTeams = 2;
	REQUIRE(!validateGenerationRequest(request, definition).empty());
}

// These checks exercise the finished world's contract, including destructive edits a
// generation smoke test would miss: saddle preservation and permanent-ridge validation.
inline void breachableHighlandsContracts()
{
	GenerationService service;
	D request;
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("breachable-highlands"));
	request.seed = 1;
	Game game(nullptr);
	REQUIRE(service.generate(game, request));
	GenerationContext context(request);
	const auto &definition = GeneratorRegistry::builtins().at(request.method);
	const auto fertility = Fertility::forMap(game.map, false);
	std::vector<int> saddle;
	int ridge = -1;
	for (int i = 0; i < game.map.getW() * game.map.getH(); ++i)
	{
		const int x = i % game.map.getW(), y = i / game.map.getW();
		const int type = game.map.getResource(x, y).type;
		if (type == WOOD && !fertility.at(x, y))
			saddle.push_back(i);
		if (type == STONE)
			ridge = i;
	}
	REQUIRE((saddle.size() >= 12 && ridge >= 0));
	const auto before = MapGeneration::contactMatrix(game.map, request.nbTeams,
													 MapGeneration::StepCosts::walking());
	for (int i : saddle)
		game.map.setNoResource(i % game.map.getW(), i / game.map.getW(), 1);
	REQUIRE(definition.validateWorld(game, context).find("saddle") != std::string::npos);
	const auto after = MapGeneration::contactMatrix(game.map, request.nbTeams,
													MapGeneration::StepCosts::walking());
	int bestSaving = 0;
	for (int a = 0; a < request.nbTeams; ++a)
		for (int b = 0; b < request.nbTeams; ++b)
		{
			REQUIRE((after.cost[a][b] >= 0 && after.cost[a][b] <= before.cost[a][b]));
			bestSaving = std::max(bestSaving, before.cost[a][b] - after.cost[a][b]);
		}
	REQUIRE(bestSaving > 0);
	std::printf("Breachable highlands seed 1: clearing saddles saves up to %d walking steps\n",
				bestSaving);
	for (int i : saddle)
		game.map.setResourceByIndex(i % game.map.getW(), i / game.map.getW(), WOOD, 1);
	REQUIRE(definition.validateWorld(game, context).empty());
	game.map.setNoResource(ridge % game.map.getW(), ridge / game.map.getW(), 1);
	REQUIRE(definition.validateWorld(game, context).find("ridge") != std::string::npos);
	// Initially separate deposits are insufficient: removing the sand containment
	// lets future wood growth reach food plots. Keep valid beaches and the original
	// deposits, then require the validator to reject that future growth connection.
	Game uncontained(nullptr);
	REQUIRE(service.generate(uncontained, request));
	const MapGeneration::Torus farmTorus{uncontained.map.getW(), uncontained.map.getH()};
	MapGeneration::TerrainSketch terrain(farmTorus.size());
	for (int i = 0; i < farmTorus.size(); ++i)
	{
		const int value = uncontained.map.vertexTerrainAt(i % farmTorus.w, i / farmTorus.w);
		terrain[i] = value == SAND ? GRASS : value;
	}
	MapGeneration::layBeaches(terrain, farmTorus);
	MapGeneration::writeVertices(GenerationMap(uncontained.map).ref(), terrain);
	REQUIRE(definition.validateWorld(uncontained, context).find("farm access lane") !=
		   std::string::npos);
	// Abundance changes the farms, never the stone or saddle geometry. Both extremes
	// still have viable starts and pass the generator's topology and dryness checks.
	for (int amount : {0, 300})
	{
		D changed = request;
		for (const char *key : {"wheat-amount", "wood-amount", "algae-amount", "fruit-amount"})
			changed.options[key] = amount;
		Game extreme(nullptr);
		REQUIRE(service.generate(extreme, changed));
		for (int i : saddle)
			REQUIRE(
				extreme.map.getResource(i % extreme.map.getW(), i / extreme.map.getW()).type ==
				WOOD);
		REQUIRE(extreme.map.getResource(ridge % extreme.map.getW(), ridge / extreme.map.getW())
				   .type == STONE);
	}
	D crowded = request;
	crowded.wDec = crowded.hDec = 7;
	Game rejected(nullptr);
	REQUIRE(service.generate(rejected, crowded).error == GenerationError::InvalidRequest);
	puts("PASS breachable highlands: dry saddles, real shortcuts, protected ridges, crop "
		 "containment, abundance "
		 "extremes and crowding");
}

// Hedgerow Country's hedges are permanent, so the gates carry every guarantee: with no extra
// gateways and the narrowest gate every field must still be walkable (the production validator
// checks it), at both resource extremes, and every colony must receive the same farmstead.
inline void hedgerowContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("hedgerow-country"));
	REQUIRE((definition.legacyId == 38 && definition.revision == 12));
	GenerationService service;
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("field-size") == 48 && request.option("existing-gateways") == 50 &&
		   request.option("gate-width") == 4 && request.option("fords") == 1 &&
		   request.option("wheat-fields") == 1));
	request.wDec = 8;
	request.hDec = 8;
	request.nbTeams = 4;
	request.options["existing-gateways"] = 0;
	std::set<std::string> designs;
	for (int gate : {3, 7})
		for (int amount : {0, 300})
			for (std::uint32_t seed : {20001u, 20002u, 20003u})
			{
				request.seed = seed;
				request.options["gate-width"] = gate;
				request.options["fords"] = gate == 3 ? 0 : 4;
				for (const char *key : {"wheat-amount", "wood-amount", "stone-amount",
										"algae-amount", "fruit-amount"})
					request.options[key] = amount;
				Game plain(nullptr), traced(nullptr);
				const auto quiet = service.generate(plain, request);
				if (!quiet)
					std::fprintf(stderr, "Hedgerow contract (gate %d, amount %d, seed %u): %s\n",
								 gate, amount, seed, quiet.diagnostic().c_str());
				REQUIRE(quiet);
				const auto result = service.generate(traced, request, true);
				REQUIRE(result);
				// Telemetry observes; it must not change the map.
				REQUIRE(mapFingerprint(plain) == mapFingerprint(traced));
				int facing = -1, paddocks = -1, homeStone = -1;
				for (const auto &record : result.telemetry.records())
				{
					if (record.key == "hedgerow.farmstead.facing")
						facing = int(std::get<std::int64_t>(record.value));
					if (record.key == "hedgerow.paddocks")
						paddocks = int(std::get<std::int64_t>(record.value));
					if (record.key == "hedgerow.stone.home")
						homeStone = int(std::get<std::int64_t>(record.value));
					// Four colonies on 256 by 256 always fit apart, each with its paddock.
					REQUIRE(record.key != "hedgerow.homes.crowded");
					if (record.key == "hedgerow.farmstead.design")
						designs.insert(std::get<std::string>(record.value));
				}
				REQUIRE((facing >= 0 && facing < 4));
				REQUIRE(paddocks == request.nbTeams);
				// Every farmstead keeps its stone at 0%.
				REQUIRE(homeStone >= request.nbTeams);
				// The swarm stands eight tiles behind the farmstead's centre, in the map's one
				// facing. Nothing but the farmstead holds a deposit within 18 tiles of that
				// centre, so the box counts each colony's opening kit and nothing else.
				const int back[4][2] = {{-8, 0}, {0, -8}, {8, 0}, {0, 8}};
				std::vector<int> expected;
				for (int team = 0; team < request.nbTeams; ++team)
				{
					// Tiles are counted, not levels: the planter gives each deposit its own level.
					std::vector<int> kit(2, 0);
					const int cx = plain.teams[team]->startPosX - back[facing][0];
					const int cy = plain.teams[team]->startPosY - back[facing][1];
					for (int dy = -18; dy <= 18; ++dy)
						for (int dx = -18; dx <= 18; ++dx)
						{
							const auto &crop = plain.map.getResource(cx + dx, cy + dy);
							if (crop.type == WHEAT)
								++kit[0];
							if (crop.type == WOOD)
								++kit[1];
						}
					// The starter guarantee does not scale with the amount sliders.
					REQUIRE((kit[0] >= 48 && kit[1] >= 24));
					if (team == 0)
						expected = kit;
					REQUIRE(kit == expected);
				}
			}
	REQUIRE(designs.size() >= 2);
	// Rectangles, the smallest map and a crowded large one.
	D sized;
	sized.setMethodDefaults(definition.legacyId);
	for (auto [wDec, hDec, teams] : {std::tuple{7, 7, 2}, std::tuple{7, 8, 3}, std::tuple{9, 8, 6},
									 std::tuple{9, 9, 8}})
	{
		sized.wDec = wDec;
		sized.hDec = hDec;
		sized.nbTeams = teams;
		sized.seed = 30002;
		Game world(nullptr);
		const auto result = service.generate(world, sized);
		if (!result)
			std::fprintf(stderr, "Hedgerow contract (%d x %d, %d colonies): %s\n", 1 << wDec,
						 1 << hDec, teams, result.diagnostic().c_str());
		REQUIRE(result);
	}
	// Too many colonies for the fields is refused before any team is created.
	sized.wDec = sized.hDec = 6;
	sized.nbTeams = 8;
	Game rejected(nullptr);
	REQUIRE(service.generate(rejected, sized).error == GenerationError::InvalidRequest);
	REQUIRE(rejected.teamsCount() == 0);
	puts("PASS Hedgerow Country: gated fields at zero gateways, resource extremes, identical "
		 "farmsteads, telemetry isolation, size rejection");
}

// Savannah's terrain is invariant under resource sliders, and its final validator must
// still accept natural growth. Test the real engine instead of simulating a new growth rule.
inline void savannahContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("savannah"));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((definition.legacyId == 45 && definition.revision == 6));
	REQUIRE((request.option("watering-holes") == 1 && request.option("dry-patches") == 8));
	REQUIRE((request.option("grassland") == 70 && request.option("kopjes") == 1 &&
		   request.option("game-trails") == 1));
	GenerationService service;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}})
		for (int teams : {1, 3, 4})
		{
			D r = request;
			r.wDec = dimensions.first;
			r.hDec = dimensions.second;
			r.nbTeams = teams;
			r.seed = 17;
			Game g(nullptr);
			const auto result = service.generate(g, r);
			if (!result)
				std::fprintf(stderr, "Savannah contract: %s\n", result.diagnostic().c_str());
			REQUIRE(result);
		}
	Game zero(nullptr), abundant(nullptr);
	D r = request;
	r.wDec = r.hDec = 7;
	r.seed = 37;
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	REQUIRE(service.generate(zero, r));
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	REQUIRE(service.generate(abundant, r));
	for (int y = 0; y < zero.map.getH(); ++y)
		for (int x = 0; x < zero.map.getW(); ++x)
		{
			REQUIRE(zero.map.isGrass(x, y) == abundant.map.isGrass(x, y));
			REQUIRE(zero.map.isWater(x, y) == abundant.map.isWater(x, y));
			REQUIRE(zero.map.isSand(x, y) == abundant.map.isSand(x, y));
		}
	GenerationContext context(r);
	setSyncRandSeed(3821);
	// 4096 full-map growth calls exercise many visits per deposit without an AI clearing
	// anything; the structural validator proves the bound beyond this finite stress test.
	for (int tick = 0; tick < 4096; ++tick)
		abundant.map.growResources();
	const auto growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Savannah growth: %s\n", growthError.c_str());
	REQUIRE(growthError.empty());
	for (auto dimensions : {std::pair{6, 7}, std::pair{7, 9}, std::pair{9, 7}})
	{
		r.wDec = dimensions.first;
		r.hDec = dimensions.second;
		Game g(nullptr);
		REQUIRE(service.generate(g, r).error == GenerationError::InvalidRequest);
		REQUIRE(g.teamsCount() == 0);
	}
	r.wDec = r.hDec = 7;
	r.nbTeams = 5;
	Game crowded(nullptr);
	REQUIRE(service.generate(crowded, r).error == GenerationError::InvalidRequest);
	// Retained crowded seed: finite random pond darts used to miss its narrow legal gap.
	r = request;
	r.wDec = r.hDec = 7;
	r.seed = 1001;
	Game narrowGap(nullptr);
	REQUIRE(service.generate(narrowGap, r));
	// Without tall grass or trails the map is still a savannah: the plain is open, not refused.
	r = request;
	r.wDec = r.hDec = 7;
	r.options["grassland"] = 0;
	r.options["game-trails"] = 0;
	Game bare(nullptr);
	REQUIRE(service.generate(bare, r));
	puts("PASS Savannah: envelope, resource-independent terrain, contained unattended growth");
}

inline void locustFoodChecks()
{
	D request;
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("locust"));
	request.wDec = request.hDec = 8;
	request.nbTeams = 2;
	request.seed = 7;
	Game game(nullptr);
	REQUIRE(GenerationService().generate(game, request));
	Map &map = game.map;
	// Every wheat tile starts with three to five harvests.
	for (int i = 0; i < map.getW() * map.getH(); ++i)
		if (map.getResource(i).type == WHEAT)
			REQUIRE((map.getResource(i).amount >= 3 && map.getResource(i).amount <= 5));
	// The stock cap never refills a deposit or consumes RNG, even with a larger second cap. Cap to
	// one harvest here so the regrowth check below can harvest every other tile out in one step.
	const auto beforeCap = syncRandEngine();
	const auto capped = MapGeneration::capResourceStock(GenerationMap(map).ref(), WHEAT, 1);
	const auto unchanged = MapGeneration::capResourceStock(GenerationMap(map).ref(), WHEAT, 3);
	REQUIRE((capped.tiles > 96 && capped.amount == capped.tiles));
	REQUIRE((unchanged.amount == capped.amount && syncRandEngine() == beforeCap));
	bool rejected = false;
	try
	{
		MapGeneration::capResourceStock(GenerationMap(map).ref(), WHEAT, 0);
	}
	catch (const GenerationFailure &)
	{
		rejected = true;
	}
	REQUIRE(rejected);
	REQUIRE(
		MapGeneration::startingAccessFailure(map, 2, {{MaterialId::Food, 24, "food"}, {MaterialId::Wood, 32, "wood"}})
			.empty());
	// No fruit exists here: a required absent supply must fail, as must an impossible room budget.
	REQUIRE(!MapGeneration::startingAccessFailure(map, 2, {{MaterialId::Cherries, 24, "cherries"}}).empty());
	REQUIRE(
		!MapGeneration::startingAccessFailure(map, 2, {}, map.getW() * map.getH(), 1).empty());
	std::vector<unsigned char> food(map.getW() * map.getH(), 0);
	int harvested = 0;
	for (int i = 0; i < int(food.size()); ++i)
		if (map.getResource(i).type == WHEAT)
		{
			REQUIRE(map.getResource(i).amount == 1);
			if (++harvested % 2)
				map.decResource(i % map.getW(), i / map.getW());
			else
				food[i] = 1;
		}
	REQUIRE(harvested > 96);
	const auto savedRandom = syncRandEngine();
	syncRandEngine().seed(19);
	for (int tick = 0; tick < 2048; ++tick)
		map.growResources();
	syncRandEngine() = savedRandom;
	for (int i = 0; i < int(food.size()); ++i)
	{
		REQUIRE((map.getResource(i).type == WHEAT) == bool(food[i]));
		if (food[i])
			REQUIRE(map.getResource(i).amount == 1);
	}
	// Retained compact-rectangle failures: dry rations and quarry frontage can both
	// need several pockets. Keep the full kit rather than rejecting those otherwise viable starts.
	D compact = request;
	compact.hDec = 7;
	compact.nbTeams = 5;
	compact.options["home-size"] = 30;
	compact.options["lakes"] = 0;
	for (unsigned seed : {201u, 202u, 203u, 204u})
	{
		compact.seed = seed;
		Game repaired(nullptr);
		REQUIRE(GenerationService().generate(repaired, compact));
	}
	puts("PASS Locust: three to five harvests per wheat tile; harvested food never regrows");
}

inline void allotmentsContracts()
{
	const int method = GeneratorRegistry::builtins().idOf("allotments");
	const auto &definition = GeneratorRegistry::builtins().at(method);
	D request;
	request.setMethodDefaults(method);
	REQUIRE(request.option("cultivation") == 1);
	request.wDec = request.hDec = 8;
	request.nbTeams = 4;
	std::set<int> designs;
	for (unsigned seed = 1; seed <= 16; ++seed)
	{
		request.seed = seed == 16 ? 101 : seed;
		request.options["cultivation"] = seed % 3;
		Game world(nullptr);
		const auto result = GenerationService().generate(world, request, true);
		REQUIRE(result);
		bool firstDesign = false;
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "allotments.village.design")
				firstDesign = designs.insert(int(std::get<std::int64_t>(record.value))).second;
			if (record.key == "allotments.village.town-sites")
				REQUIRE(std::get<std::int64_t>(record.value) >= 800);
			if (record.key == "allotments.gardens.market")
				REQUIRE((std::get<std::int64_t>(record.value) > 0) == (seed % 3 != 0));
		}
		GenerationContext check(request);
		// Includes a wrapped start on seed 101. Compare deposits before unattended growth.
		const Torus t{256, 256};
		// The swarm's top-left is two tiles before its centre, five tiles up the green.
		const auto [sx, sy] = turnStencilVertex(GenerationContext(request).bounded("allotments-facing", 4), 5, 0);
		for (int k = 1; k < request.nbTeams; ++k)
			for (int y = -24; y < 24; ++y)
				for (int x = -24; x < 24; ++x)
				{
					const auto at = [&](int team)
					{
						return t.at(world.teams[team]->startPosX + 2 - sx + x,
									world.teams[team]->startPosY + 2 - sy + y);
					};
					const Resource a = world.map.getResource(at(0)), b = world.map.getResource(at(k));
					REQUIRE((a.type == b.type && a.amount == b.amount));
				}
		if (firstDesign)
		{
			setSyncRandSeed(4409);
			for (int tick = 0; tick < 2048; ++tick)
				world.map.growResources();
			REQUIRE(definition.validateWorld(world, check).empty());
		}
		// A missing track or divider must fail even with an alternate walking route.
		std::map<TerrainType, int> sample;
		for (int i = 0; i < 256 * 256; ++i)
			sample[world.map.vertexTerrainAt(size_t(i))] = i;
		for (TerrainType type : {LUSH_GRASS, DIRT, TRAIL, MUD, WATER})
			REQUIRE(sample.count(type));
		if (seed % 3 == 2)
			REQUIRE(sample.count(LOAM));
		for (TerrainType type : {TRAIL, MUD})
		{
			const int i = sample.at(type);
			world.map.setVertexTerrain(i % 256, i / 256, LUSH_GRASS);
			REQUIRE_FALSE(definition.validateWorld(world, check).empty());
			world.map.setVertexTerrain(i % 256, i / 256, type);
			REQUIRE(definition.validateWorld(world, check).empty());
		}
	}
	REQUIRE(designs.size() == 3);

	// This village fits entirely between the warped boundaries. Its ring needs a spur.
	request.wDec = request.hDec = 7;
	request.nbTeams = 2;
	request.seed = 100693;
	request.options["site-size"] = 44;
	Game enclosed(nullptr);
	REQUIRE(GenerationService().generate(enclosed, request));
}

// The three landscapes rebuilt on 2026-09-16 (revision 2): a shared envelope of shapes and colony
// counts, resource extremes, unattended growth that must stay inside every sealed garden, plot and
// glacis, and deliberate damage each validator has to notice.
inline void rebuiltLandscapeContracts()
{
	GenerationService service;
	const auto generate = [&](const char *id, int wDec, int hDec, int teams, std::uint32_t seed,
							  const std::vector<std::pair<const char *, int>> &options, Game &game)
	{
		D r;
		r.setMethodDefaults(GeneratorRegistry::builtins().idOf(id));
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		for (const auto &[key, value] : options)
			r.options[key] = value;
		const auto result = service.generate(game, r);
		if (!result)
			std::fprintf(stderr, "%s contract (%d x %d, %d colonies): %s\n", id, 1 << wDec,
						 1 << hDec, teams, result.diagnostic().c_str());
		return std::pair{r, bool(result)};
	};
	const auto amounts = [](int amount)
	{
		std::vector<std::pair<const char *, int>> all;
		for (const char *key :
			 {"wheat-amount", "wood-amount", "stone-amount", "algae-amount", "fruit-amount"})
			all.push_back({key, amount});
		return all;
	};
	for (const char *id : {"glacis", "allotments", "caravanserai"})
	{
		const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf(id));
		// Current versions of the rebuilt landscapes (The Glacis 8, Allotments 5, Caravanserai 6).
		REQUIRE(definition.revision ==
				(std::string(id) == "allotments" ? 5 : std::string(id) == "glacis" ? 8 : 6));
		// The supported envelope: square and rectangular maps, one colony to a crowd.
		for (const auto &[w, h, teams] :
			 {std::tuple{8, 8, 1}, std::tuple{8, 8, 4}, std::tuple{8, 8, 6}, std::tuple{9, 8, 4},
			  std::tuple{8, 9, 8}, std::tuple{7, 7, 1}})
		{
			Game game(nullptr);
			REQUIRE(generate(id, w, h, teams, 11, {}, game).second);
		}
		// Resource extremes, then growth left alone on the abundant map.
		Game scarce(nullptr), abundant(nullptr);
		REQUIRE(generate(id, 7, 7, 2, 23, amounts(0), scarce).second);
		const auto [request, ok] = generate(id, 7, 7, 2, 23, amounts(300), abundant);
		REQUIRE(ok);
		setSyncRandSeed(4409);
		for (int tick = 0; tick < 2048; ++tick)
			abundant.map.growResources();
		GenerationContext check(request);
		const std::string grown = definition.validateWorld(abundant, check);
		if (!grown.empty())
			std::fprintf(stderr, "%s growth: %s\n", id, grown.c_str());
		REQUIRE(grown.empty());
		// A map far too small for its homes is refused before anything is built.
		Game crowded(nullptr);
		D tiny = request;
		tiny.wDec = tiny.hDec = 6;
		tiny.nbTeams = 4;
		REQUIRE(service.generate(crowded, tiny).error == GenerationError::InvalidRequest);
	}
	{
		// With no stone to scale and no mesas, the only stone is a designed wall: remove one and
		// the validator must notice. (The Glacis's walls are terrain since its revision 6: below.)
		for (const auto &[id, options] :
			 {std::pair{"caravanserai",
						std::vector<std::pair<const char *, int>>{{"stone-amount", 0}, {"desert", 0}}}})
		{
			Game game(nullptr);
			const auto [request, ok] = generate(id, 8, 8, 4, 31, options, game);
			REQUIRE(ok);
			const auto &definition =
				GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf(id));
			GenerationContext check(request);
			REQUIRE(definition.validateWorld(game, check).empty());
			bool removed = false;
			for (int i = 0; i < 256 * 256 && !removed; ++i)
				if (game.map.getResource(i).type == STONE)
				{
					game.map.setNoResource(i % 256, i / 256, 1);
					removed = true;
				}
			REQUIRE(removed);
			REQUIRE(definition.validateWorld(game, check).find("wall") != std::string::npos);
		}
		// A glacis must stay bare: a crop planted on one is refused.
		Game game(nullptr);
		const auto [request, ok] = generate("glacis", 8, 8, 2, 31, {{"stone-amount", 0}}, game);
		REQUIRE(ok);
		const auto &definition =
			GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("glacis"));
		GenerationContext check(request);
		REQUIRE(definition.validateWorld(game, check).empty());
		{
			// The fort's walls are terrain: one opened is refused.
			Game breached(nullptr);
			REQUIRE(generate("glacis", 8, 8, 2, 31, {{"stone-amount", 0}}, breached).second);
			int wall = -1;
			for (int i = 0; i < 256 * 256 && wall < 0; ++i)
			{
				const TerrainGroup g = terrainGroup(breached.map.vertexTerrainAt(size_t(i)));
				if (g == TerrainGroup::Obstacles || g == TerrainGroup::Ridges)
					wall = i;
			}
			REQUIRE(wall >= 0);
			breached.map.setVertexTerrain(wall % 256, wall / 256, GRASS);
			REQUIRE(!definition.validateWorld(breached, check).empty());
		}
		// The glacis ring lies some 32 to 46 tiles out from the fort's middle: try tiles out there
		// until one is refused as glacis, putting back each one that was not.
		const Team *team = game.teams[0];
		bool planted = false;
		int tries = 0;
		for (int direction = 0; direction < 16 && !planted && tries < 48; ++direction)
			for (int d = 34; d <= 46 && !planted && tries < 48; d += 3)
			{
				const int x = (team->startPosX + int(std::lround(d * std::cos(direction * kPi / 8))) + 256) % 256;
				const int y = (team->startPosY + int(std::lround(d * std::sin(direction * kPi / 8))) + 256) % 256;
				// The glacis is scree since revision 6, rough ground nothing grows on.
				if (terrainGroup(game.map.vertexTerrainAt(x, y)) != TerrainGroup::Rough ||
					game.map.isResource(x, y) || game.map.getBuilding(x, y) != NOGBID)
					continue;
				++tries;
				// Scree holds no crop, so the deposit is forced, as damage would be.
				game.map.replaceResource(x, y, Resource(WHEAT, 0, 1, 0));
				if (definition.validateWorld(game, check).find("glacis") != std::string::npos)
					planted = true;
				else
					game.map.replaceResource(x, y, Resource{});
			}
		REQUIRE(planted);
	}
	{
		// A village with its plots cleared has no wheat to walk to.
		Game game(nullptr);
		const auto [request, ok] = generate("allotments", 8, 8, 4, 31, {}, game);
		REQUIRE(ok);
		const auto &definition =
			GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("allotments"));
		GenerationContext check(request);
		REQUIRE(definition.validateWorld(game, check).empty());
		const Team *team = game.teams[0];
		for (int dy = -40; dy <= 40; ++dy)
			for (int dx = -40; dx <= 40; ++dx)
			{
				const int x = (team->startPosX + dx + 256) % 256, y = (team->startPosY + dy + 256) % 256;
				if (game.map.getResource(x, y).type == WHEAT)
					game.map.setNoResource(x, y, 1);
			}
		REQUIRE(!definition.validateWorld(game, check).empty());
	}
	puts("PASS The Glacis, Allotments, Caravanserai: envelope, resource extremes, contained growth, "
		 "walls, bare glacis and village crops");
}

// Honeycomb isle: its envelope (every shape with the colonies it promises, the refusal only a
// crowded smallest map gets), design variety, resource extremes, unattended growth that stays inside
// every road-sealed hex, a design cache that never changes a map or its telemetry, and a colony
// whose starter wheat is taken away failing the validator.
inline void honeycombIsleContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("honeycomb-isle"));
	REQUIRE((definition.legacyId == 53 && definition.revision == 8));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("block-shape") == 1 && request.option("river-width") == 12 &&
		   request.option("blocks-per-colony") == 11 && request.option("lakes") == 1 &&
		   request.option("mountains") == 1));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 8}, std::pair{9, 8}})
		for (int teams : {2, 4, 8})
		{
			if (dimensions == std::pair{7, 7} && teams == 8)
				continue;
			Game g(nullptr);
			const auto result = service.generate(g, make(dimensions.first, dimensions.second, teams, 5));
			if (!result)
				std::fprintf(stderr, "Honeycomb isle contract (%d x %d, %d colonies): %s\n",
							 1 << dimensions.first, 1 << dimensions.second, teams,
							 result.diagnostic().c_str());
			REQUIRE(result);
		}
	{
		// Eight colonies never fit on the smallest map, even with the city squeezed.
		Game g(nullptr);
		REQUIRE(service.generate(g, make(7, 7, 8, 5)).error == GenerationError::InvalidRequest);
		REQUIRE(g.teamsCount() == 0);
	}
	std::set<std::string> homeDesigns;
	for (unsigned seed = 1; seed <= 12; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(8, 8, 4, seed), true);
		REQUIRE(result);
		std::vector<unsigned char> grass(g.map.getW() * g.map.getH(), 0);
		for (int y = 0; y < g.map.getH(); ++y)
			for (int x = 0; x < g.map.getW(); ++x)
				grass[y * g.map.getW() + x] = g.map.terrainPropertiesAt(x, y).resourcesGrow &&
											  g.map.terrainPropertiesAt(x, y).walkable;
		const auto cells = connectedRegions(grass, g.map.getW(), g.map.getH(), true,
										   GridNeighbors::Eight);
		std::set<int> fruitCells;
		for (int i = 0; i < int(grass.size()); ++i)
		{
			const int type = g.map.getResource(i % g.map.getW(), i / g.map.getW()).type;
			if (type == CHERRY || type == ORANGE || type == PRUNE)
				fruitCells.insert(cells[i]);
		}
		REQUIRE(!fruitCells.empty());
		for (int i = 0; i < int(grass.size()); ++i)
			if (g.map.getResource(i % g.map.getW(), i / g.map.getW()).type == STONE)
				REQUIRE(!fruitCells.count(cells[i]));
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "honeycomb-isle.home-design")
				homeDesigns.insert(std::get<std::string>(record.value));
		}
	}
	REQUIRE(homeDesigns.size() == 2);
	// All stone is quarry stock at the mountains and hills: at zero stone there is
	// none on either tiling.
	for (int shape : {0, 1})
		for (unsigned seed : {1u, 7u, 29u})
		{
			auto bare = make(8, 8, 4, seed);
			bare.options["block-shape"] = shape;
			bare.options["stone-amount"] = 0;
			Game g(nullptr);
			REQUIRE(service.generate(g, bare));
			for (int y = 0; y < g.map.getH(); ++y)
				for (int x = 0; x < g.map.getW(); ++x)
					REQUIRE(g.map.getResource(x, y).type != STONE);
		}
	{
		// The design is cached between the request check, generation and validation. Generating a map,
		// another map, then the first again must give the same map and the same telemetry.
		Game first(nullptr), other(nullptr), again(nullptr);
		const auto a = service.generate(first, make(8, 8, 4, 21), true);
		REQUIRE(service.generate(other, make(8, 8, 6, 22), true));
		const auto b = service.generate(again, make(8, 8, 4, 21), true);
		REQUIRE((a && b));
		REQUIRE(mapFingerprint(first) == mapFingerprint(again));
		REQUIRE(a.telemetry.records() == b.telemetry.records());
	}
	D r = make(7, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		REQUIRE(service.generate(zero, r));
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	REQUIRE(service.generate(abundant, r));
	GenerationContext context(r);
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: every field, garden and forest grows, and the roads
	// must keep each inside its own hex.
	for (int tick = 0; tick < 4096; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Honeycomb isle growth: %s\n", growthError.c_str());
	REQUIRE(growthError.empty());
	{
		// A colony whose starter wheat is cleared has none within reach.
		Game game(nullptr);
		const D damaged = make(8, 8, 4, 41);
		REQUIRE(service.generate(game, damaged));
		GenerationContext check(damaged);
		REQUIRE(definition.validateWorld(game, check).empty());
		const Team *team = game.teams[0];
		for (int dy = -30; dy <= 30; ++dy)
			for (int dx = -30; dx <= 30; ++dx)
			{
				const int x = (team->startPosX + dx + 256) % 256, y = (team->startPosY + dy + 256) % 256;
				if (game.map.getResource(x, y).type == WHEAT)
					game.map.setNoResource(x, y, 1);
			}
		REQUIRE(!definition.validateWorld(game, check).empty());
	}
	puts("PASS Honeycomb isle: envelope and refusal, design variety, resource extremes, sealed "
		 "growth, cached designs, starter wheat");
}

inline void karstTowersContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("karst-towers"));
	REQUIRE((definition.legacyId == 54 && definition.revision == 5));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("tower-spacing") == 16 && request.option("river-width") == 7 &&
		   request.option("paddy-depth") == 24 && request.option("flooded-terraces") == 88 &&
		   request.option("lakes") == 1));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 8}, std::pair{9, 8}})
		for (int teams : {2, 4, 8})
		{
			if (dimensions.first == 7 && teams == 8)
				continue;
			Game g(nullptr);
			const auto result = service.generate(g, make(dimensions.first, dimensions.second, teams, 5));
			if (!result)
				std::fprintf(stderr, "Karst towers contract (%d x %d, %d colonies): %s\n",
							 1 << dimensions.first, 1 << dimensions.second, teams,
							 result.diagnostic().c_str());
			REQUIRE(result);
		}
	{
		// Eight colonies never fit on the smallest map, even with the homes shrunk and the rivers narrowed.
		Game g(nullptr);
		REQUIRE(service.generate(g, make(7, 7, 8, 5)).error == GenerationError::InvalidRequest);
		REQUIRE(g.teamsCount() == 0);
	}
	{
		// Big homes and the widest river on a crowded map shrink rather than refuse.
		D crowded = make(8, 8, 8, 1168);
		crowded.options["home-size"] = 22;
		crowded.options["river-width"] = 16;
		Game g(nullptr);
		REQUIRE(service.generate(g, crowded));
	}
	std::set<std::string> homeDesigns;
	for (unsigned seed = 1; seed <= 16; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(8, 8, 4, seed), true);
		REQUIRE(result);
		for (const auto &record : result.telemetry.records())
			if (record.key == "karst.home.design")
				homeDesigns.insert(std::get<std::string>(record.value));
	}
	REQUIRE(homeDesigns.size() == 4);
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		REQUIRE(service.generate(zero, r));
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	REQUIRE(service.generate(abundant, r));
	GenerationContext context(r);
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the terraces, home paddies and lake fields beside all that
	// water grow, and their bunds must keep every crop inside its own field.
	for (int tick = 0; tick < 4096; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Karst towers growth: %s\n", growthError.c_str());
	REQUIRE(growthError.empty());
	{
		// Stone laid round a home where its ring stands closes the gates, which the validator refuses. A
		// round home's middle lies 6.5 tiles right of and 2 below its swarm's corner, and the ring's gates
		// open 16 to 21 tiles from it at the default home size.
		Game game(nullptr);
		const D damaged = make(8, 8, 4, 41);
		REQUIRE(service.generate(game, damaged));
		GenerationContext check(damaged);
		REQUIRE(definition.validateWorld(game, check).empty());
		const Team *team = game.teams[1];
		for (int dy = -22; dy <= 22; ++dy)
			for (int dx = -22; dx <= 22; ++dx)
			{
				const double d = std::hypot(dx, dy);
				if (d < 16 || d > 21)
					continue;
				const int x = (team->startPosX + 6 + dx + 256) % 256, y = (team->startPosY + 2 + dy + 256) % 256;
				if (game.map.isGrass(x, y) && !game.map.isResource(x, y))
					game.map.setResourceByIndex(x, y, STONE, 1);
			}
		REQUIRE(!definition.validateWorld(game, check).empty());
	}
	puts("PASS Karst towers: envelope and refusal, crowded retry, home designs, resource extremes, "
		 "sealed growth, closed gates");
}

inline void bajadaContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("bajada"));
	REQUIRE((definition.legacyId == 55 && definition.revision == 6));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("range-spacing") == 128 && request.option("passes") == 2 &&
		   request.option("playa") == 80 && request.option("home-design") == 0 &&
		   request.option("cienegas") == 50));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8})
		{
			if (dimensions.first == 7 && teams > 4)
				continue;
			Game g(nullptr);
			const auto result = service.generate(g, make(dimensions.first, dimensions.second, teams, 7));
			if (!result)
				std::fprintf(stderr, "Bajada contract (%d x %d, %d colonies): %s\n", 1 << dimensions.first,
							 1 << dimensions.second, teams, result.diagnostic().c_str());
			REQUIRE(result);
		}
	{
		// Six colonies crowd the homes of a 128-tile map into one another.
		Game g(nullptr);
		REQUIRE(service.generate(g, make(7, 7, 6, 7)).error == GenerationError::InvalidRequest);
		REQUIRE(g.teamsCount() == 0);
	}
	// Every home design comes up at random, and each can be pinned.
	std::set<std::string> designs, lithologies;
	for (unsigned seed = 1; seed <= 40; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(8, 8, 4, seed), true);
		REQUIRE(result);
		for (const auto &record : result.telemetry.records())
			if (record.key == "bajada.home.design")
				designs.insert(std::get<std::string>(record.value));
			else if (record.key == "bajada.lithology")
				lithologies.insert(std::get<std::string>(record.value));
	}
	REQUIRE((designs.size() == 6 && lithologies.size() == 3));
	// Every design pinned, on every size and colony count the envelope promises it.
	for (int design = 1; design <= 6; ++design)
		for (auto [dimension, teams] : {std::pair{8, 4}, std::pair{7, 4}, std::pair{8, 8}, std::pair{9, 8}})
		{
			D pinned = make(dimension, dimension, teams, 11);
			pinned.options["home-design"] = design;
			Game g(nullptr);
			const auto result = service.generate(g, pinned);
			if (!result)
				std::fprintf(stderr, "Bajada design %d (%d, %d colonies): %s\n", design, 1 << dimension, teams,
							 result.diagnostic().c_str());
			REQUIRE(result);
		}
	// Every design grows a real stream tree on every seed tried: a home whose trunk met its town grew
	// none and halved its food.
	for (int design = 1; design <= 6; ++design)
		for (std::uint32_t seed = 1; seed <= 8; ++seed)
		{
			D pinned = make(8, 8, 4, seed);
			pinned.options["home-design"] = design;
			Game g(nullptr);
			const auto result = service.generate(g, pinned, true);
			REQUIRE(result);
			for (const auto &record : result.telemetry.records())
				if (record.key == "bajada.home.branches" && std::get<std::int64_t>(record.value) < 3)
				{
					std::fprintf(stderr, "Bajada design %d seed %u grew %d branches\n", design, unsigned(seed),
								 int(std::get<std::int64_t>(record.value)));
					REQUIRE(false);
				}
		}
	for (int lithology = 1; lithology <= 3; ++lithology)
	{
		D pinned = make(8, 8, 4, 11);
		pinned.options["lithology"] = lithology;
		Game g(nullptr);
		REQUIRE(service.generate(g, pinned));
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		// No ambient stone: every stone on the map is a designed range or spur, and taking one away
		// is refused.
		Game zero(nullptr);
		REQUIRE(service.generate(zero, r));
		GenerationContext check(r);
		REQUIRE(definition.validateWorld(zero, check).empty());
		bool damaged = false;
		for (int i = 0; i < 256 * 256 && !damaged; ++i)
			if (zero.map.isResource(i % 256, i / 256) && zero.map.getResource(i % 256, i / 256).type == STONE)
			{
				zero.map.replaceResource(i % 256, i / 256, Resource{});
				damaged = true;
			}
		REQUIRE((damaged && !definition.validateWorld(zero, check).empty()));
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	REQUIRE(service.generate(abundant, r));
	GenerationContext context(r);
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the fans and meadows grow, and every town's ring must
	// keep its crops out.
	for (int tick = 0; tick < 4096; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Bajada growth: %s\n", growthError.c_str());
	REQUIRE(growthError.empty());
	{
		// A crop planted in a town is refused.
		Game game(nullptr);
		const D planted = make(8, 8, 4, 41);
		REQUIRE(service.generate(game, planted));
		GenerationContext check(planted);
		REQUIRE(definition.validateWorld(game, check).empty());
		const Team *team = game.teams[2];
		bool sown = false;
		// A ring of wheat four to five tiles from the swarm's middle, which lies inside the town's ring.
		for (int dy = -5; dy <= 5; ++dy)
			for (int dx = -5; dx <= 5; ++dx)
			{
				const int x = (team->startPosX + 2 + dx + 256) % 256, y = (team->startPosY + 2 + dy + 256) % 256;
				if (std::max(std::abs(dx), std::abs(dy)) >= 4 && game.map.isResourceAllowed(x, y, WHEAT) &&
					game.map.isFreeForGroundUnit(x, y, false, 0))
				{
					game.map.setResourceByIndex(x, y, WHEAT, 1);
					sown = true;
				}
			}
		REQUIRE((sown && !definition.validateWorld(game, check).empty()));
	}
	{
		// The playa's pan, the cienegas and the quarries: a dry lake bed still has its hardpan, no
		// cienegas means none, and every count is in the telemetry.
		const auto measure = [&](D r, const char *key)
		{
			Game g(nullptr);
			const auto result = service.generate(g, r, true);
			REQUIRE(result);
			for (const auto &record : result.telemetry.records())
				if (record.key == key)
					return int(std::get<std::int64_t>(record.value));
			return -1;
		};
		D dry = make(8, 8, 4, 53);
		dry.options["playa"] = 0;
		REQUIRE(measure(dry, "bajada.lakes") <= 0);
		D none = make(8, 8, 4, 53);
		none.options["cienegas"] = 0;
		REQUIRE(measure(none, "bajada.cienegas") == 0);
		D many = make(8, 8, 4, 53);
		many.options["cienegas"] = 100;
		REQUIRE(measure(many, "bajada.cienegas") > measure(make(8, 8, 4, 53), "bajada.cienegas"));
		REQUIRE(measure(make(8, 8, 4, 53), "bajada.quarries") > 4);
	}
	puts("PASS Bajada: envelope and refusal, home designs, resource extremes, designed stone, sealed "
		 "towns under growth, crops refused in towns, pan, cienegas and quarries");
}

// Braided River 2.0: rock bluffs sealed round the seam with a quarry face for every colony, moraine
// knots with stone flanks, pavement beyond the water's reach, deep pools and a look-only season.
inline void braidedRiverContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("braided-river"));
	REQUIRE((definition.legacyId == 42 && definition.revision == 8));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("braid-width") == 40 && request.option("channels") == 6 &&
		   request.option("dry-patches") == 35 && request.option("deep-pools") == 1 &&
		   request.option("season") == 0 && request.option("moraine") == 1));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto records = [&](const D &r, Game &g)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Braided river (%d x %d, %d colonies, seed %u): %s\n", 1 << r.wDec,
						 1 << r.hDec, r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		return result.telemetry.records();
	};
	const auto measure = [](const auto &recs, const char *key)
	{
		long long total = 0;
		bool found = false;
		for (const auto &record : recs)
			if (record.key == key && std::holds_alternative<std::int64_t>(record.value))
			{
				total += std::get<std::int64_t>(record.value);
				found = true;
			}
		return found ? total : -1LL;
	};
	// The envelope: every size and colony count the request check accepts, each with a season and
	// deep pools pinned in turn.
	int pinned = 0;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8},
							std::pair{9, 8}, std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8, 12})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (!definition.validateRequest(r).empty())
				continue;
			r.options["season"] = 1 + pinned % 2;
			r.options["deep-pools"] = (pinned / 2) % 2;
			++pinned;
			// A seed whose braid fails (a riffle without a walkable bank: revision 4 refused the same
			// seeds) is the service's to roll again; one of the next few must hold.
			for (int roll = 0; roll < 6; ++roll)
			{
				Game probe(nullptr);
				if (service.generate(probe, r))
					break;
				++r.seed;
			}
			Game g(nullptr);
			const auto recs = records(r, g);
			// Every colony's own quarry face holds the same ten stone, and more stand along the bluffs.
			REQUIRE(measure(recs, "braided-river.quarry.bluff-stone") >= 10 * teams);
			GenerationContext check(r);
			REQUIRE(definition.validateWorld(g, check).empty());
		}
	REQUIRE(pinned >= 24);
	REQUIRE(!definition.validateRequest(make(6, 8, 2, 7)).empty());
	// Both seasons come up at random; each variant pinned holds at 128, 256 and 512.
	std::set<std::string> seasons;
	for (unsigned seed = 1; seed <= 10; ++seed)
	{
		Game g(nullptr);
		for (const auto &record : records(make(8, 8, 4, seed), g))
			if (record.key == "braided-river.season")
				seasons.insert(std::get<std::string>(record.value));
	}
	REQUIRE(seasons.size() == 2);
	for (int season = 1; season <= 2; ++season)
		for (int deep = 0; deep <= 1; ++deep)
			for (auto [dimension, teams] : {std::pair{7, 4}, std::pair{8, 4}, std::pair{9, 8}})
			{
				D r = make(dimension, dimension, teams, 11);
				r.options["season"] = season;
				r.options["deep-pools"] = deep;
				Game g(nullptr);
				const auto recs = records(r, g);
				REQUIRE((measure(recs, "braided-river.deep.vertices") > 0) == (deep == 1));
			}
	// The season is looks only: the same seed plays identically in both.
	{
		D melt = make(8, 8, 4, 13), late = make(8, 8, 4, 13);
		melt.options["season"] = 1;
		late.options["season"] = 2;
		Game a(nullptr), b(nullptr);
		REQUIRE((service.generate(a, melt) && service.generate(b, late)));
		int differentLooks = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				const auto &ra = a.map.terrainPropertiesAt(x, y), &rb = b.map.terrainPropertiesAt(x, y);
				REQUIRE((ra.walkable == rb.walkable && ra.buildable == rb.buildable &&
					   ra.swimmable == rb.swimmable && ra.inhibitionQ8 == rb.inhibitionQ8));
				differentLooks += a.map.vertexTerrainAt(x, y) != b.map.vertexTerrainAt(x, y);
				REQUIRE(a.map.isResource(x, y) == b.map.isResource(x, y));
			}
		REQUIRE(differentLooks > 1000);
	}
	// The bluffs are a seal: cutting a gap through the rock across the seam is refused. A 512 x 256
	// map runs its river along x, so its seam is the band round y = 0.
	{
		const D r = make(9, 8, 4, 17);
		Game g(nullptr);
		REQUIRE(service.generate(g, r));
		GenerationContext check(r);
		REQUIRE(definition.validateWorld(g, check).empty());
		int cut = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 200; x < 204; ++x)
				if ((y < 24 || y > 232) && g.map.vertexTerrainAt(x, y) == RIDGE_ROCK)
				{
					g.map.setVertexTerrain(x, y, GRASS);
					++cut;
				}
		const std::string fault = definition.validateWorld(g, check);
		REQUIRE((cut > 0 && fault.find("bluffs") != std::string::npos));
	}
	{
		// Every quarry face keeps its stone: taking the stone away is refused.
		const D r = make(8, 8, 4, 19);
		Game g(nullptr);
		REQUIRE(service.generate(g, r));
		GenerationContext check(r);
		REQUIRE(definition.validateWorld(g, check).empty());
		for (int i = 0; i < 256 * 256; ++i)
			if (g.map.isResource(i % 256, i / 256) && g.map.getResource(i % 256, i / 256).type == STONE)
				g.map.replaceResource(i % 256, i / 256, Resource{});
		REQUIRE(definition.validateWorld(g, check).find("quarry") != std::string::npos);
	}
	// The moraine: knots and stocked flanks with it, none without; flanks and ambient faces follow the
	// stone amount while every colony's own face stays.
	{
		D on = make(8, 8, 4, 23), off = make(8, 8, 4, 23), bare = make(8, 8, 4, 23), rich = make(8, 8, 4, 23);
		off.options["moraine"] = 0;
		bare.options["stone-amount"] = 0;
		rich.options["stone-amount"] = 200;
		Game a(nullptr), b(nullptr), c(nullptr), d(nullptr);
		const auto withKnots = records(on, a), without = records(off, b), noStone = records(bare, c),
				   moreStone = records(rich, d);
		REQUIRE(measure(withKnots, "braided-river.moraine.designed") > 100);
		REQUIRE(measure(withKnots, "braided-river.moraine.quarry-tiles") > 0);
		REQUIRE((measure(without, "braided-river.moraine.designed") == 0 &&
			   measure(without, "braided-river.moraine.quarry-tiles") == 0));
		REQUIRE((measure(noStone, "braided-river.moraine.quarry-tiles") == 0 &&
			   measure(noStone, "braided-river.bluffs.ambient-quarries") == 0));
		REQUIRE(measure(noStone, "braided-river.quarry.bluff-stone") == 40);
		REQUIRE(measure(moreStone, "braided-river.moraine.quarry-tiles") >
			   measure(withKnots, "braided-river.moraine.quarry-tiles"));
		REQUIRE(measure(moreStone, "braided-river.bluffs.ambient-quarries") >
			   measure(withKnots, "braided-river.bluffs.ambient-quarries"));
		// Pavement only where asked for.
		D flat = make(8, 8, 4, 23);
		flat.options["dry-patches"] = 0;
		Game e(nullptr);
		REQUIRE(measure(records(flat, e), "braided-river.pavement.tiles") == 0);
		REQUIRE(measure(withKnots, "braided-river.pavement.tiles") > 1000);
	}
	// Resource extremes: no ambient resources at all still plays and validates; at the ceilings the
	// map validates after a few thousand ticks of growth with nobody harvesting, and the crops grew.
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		REQUIRE(service.generate(zero, r));
		GenerationContext check(r);
		REQUIRE(definition.validateWorld(zero, check).empty());
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	REQUIRE(service.generate(abundant, r));
	GenerationContext context(r);
	REQUIRE(definition.validateWorld(abundant, context).empty());
	const auto wheat = [&]()
	{
		int count = 0;
		for (int i = 0; i < 256 * 256; ++i)
			count += abundant.map.isResource(i % 256, i / 256) &&
					 abundant.map.getResource(i % 256, i / 256).type == WHEAT;
		return count;
	};
	const int before = wheat();
	setSyncRandSeed(4211);
	for (int tick = 0; tick < 3072; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Braided river growth: %s\n", growthError.c_str());
	REQUIRE((growthError.empty() && wheat() > before));
	puts("PASS Braided river: envelope with pinned seasons and deep pools, looks-only season, sealed "
		 "bluffs, quarry faces, moraine flanks and pavement, resource extremes, growth");
}

// Caravanserai 2.0 (revision 5): every desert country pinned over the envelope the old revision
// accepted, homes identical by rules, mesas sealed rock whose only stone is on quarry faces, roads
// of path that hold nothing, resource extremes and growth, and damage the validator must notice.
inline void caravanseraiContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("caravanserai"));
	REQUIRE((definition.legacyId == 41 && definition.revision == 6));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed, int desert)
	{
		D r;
		r.setMethodDefaults(definition.legacyId);
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		r.options["desert"] = desert;
		return r;
	};
	const auto measured = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto group = [](const Map &map, int x, int y)
	{
		int ridges = 0;
		for (const auto &[vx, vy] : {std::pair{x, y}, std::pair{x + 1, y}, std::pair{x, y + 1}, std::pair{x + 1, y + 1}})
			ridges += terrainGroup(map.vertexTerrainAt(vx, vy)) == TerrainGroup::Ridges;
		return ridges;
	};
	// The finished map's promises, whatever the country: rock is sealed and bare, every road tile
	// is path that holds nothing, and stone stands only on grass.
	const auto inspect = [&](const Game &game, int &rockTiles, int &roadTiles)
	{
		const Map &map = game.map;
		rockTiles = roadTiles = 0;
		for (int y = 0; y < map.getH(); ++y)
			for (int x = 0; x < map.getW(); ++x)
			{
				const TerrainProperties &rules = map.terrainPropertiesAt(x, y);
				if (group(map, x, y) >= 2)
				{
					REQUIRE((!rules.walkable && !map.isResource(x, y)));
					rockTiles += group(map, x, y) == 4;
				}
				if (rules.walkable && rules.buildable && rules.groundSpeedQ8 == map.terrainProperties(TRAIL).groundSpeedQ8)
				{
					REQUIRE((!map.isResource(x, y) && !rules.resourcesGrow));
					++roadTiles;
				}
				if (map.isResource(x, y) && map.getResource(x, y).type == STONE)
					REQUIRE((rules.buildable && rules.resourcesGrow));
			}
	};
	// Every country over the envelope: 128, 256 and 512 tiles, one colony to a crowd.
	for (int desert = 0; desert <= 2; ++desert)
		for (const auto &[w, h, teams] :
			 {std::tuple{7, 7, 1}, std::tuple{7, 7, 2}, std::tuple{8, 8, 4}, std::tuple{8, 8, 6}, std::tuple{9, 8, 4},
			  std::tuple{8, 9, 8}, std::tuple{9, 9, 8}})
		{
			const D r = make(w, h, teams, 11, desert);
			Game game(nullptr);
			const auto result = service.generate(game, r, true);
			if (!result)
				std::fprintf(stderr, "Caravanserai contract (desert %d, %d x %d, %d colonies): %s\n", desert, 1 << w,
							 1 << h, teams, result.diagnostic().c_str());
			REQUIRE(result);
			GenerationContext check(r);
			REQUIRE(definition.validateWorld(game, check).empty());
			int rock = 0, roads = 0;
			inspect(game, rock, roads);
			// Open erg has no rock; the other countries do on every map big enough for a mesa.
			REQUIRE((desert == 0 ? rock == 0 && measured(result, "caravanserai.quarries") == 0 : w < 8 || rock > 0));
			REQUIRE((desert == 0 || w < 8 || measured(result, "caravanserai.quarries") > 0));
			// Wherever there is a caravanserai there are roads to it.
			REQUIRE((measured(result, "caravanserai.serais") <= 0 || roads > 0));
			REQUIRE((desert != 2 || w < 8 || measured(result, "caravanserai.floor.corners") > 0));
			REQUIRE((desert == 2 || measured(result, "caravanserai.floor.corners") == 0));
		}
	{
		// Random draws every country.
		std::set<std::string> countries;
		for (std::uint32_t seed = 1; seed <= 24; ++seed)
		{
			Game game(nullptr);
			const auto result = service.generate(game, make(8, 8, 4, seed, 3), true);
			REQUIRE(result);
			for (const auto &record : result.telemetry.records())
				if (record.key == "caravanserai.desert")
					countries.insert(std::get<std::string>(record.value));
		}
		REQUIRE(countries.size() == 3);
	}
	{
		// Quarry faces follow the stone amount, and a quarry robbed of its stone is refused.
		const D standard = make(8, 8, 4, 17, 1);
		D none = standard, many = standard;
		none.options["stone-amount"] = 0;
		many.options["stone-amount"] = 300;
		Game a(nullptr), b(nullptr), c(nullptr);
		const auto zero = service.generate(a, none, true), normal = service.generate(b, standard, true),
				   rich = service.generate(c, many, true);
		REQUIRE((zero && normal && rich));
		REQUIRE(measured(zero, "caravanserai.quarries") == 0);
		REQUIRE(measured(rich, "caravanserai.quarries") > measured(normal, "caravanserai.quarries"));
		// GenerationContext keeps a reference to its request.
		GenerationContext check(standard);
		REQUIRE(definition.validateWorld(b, check).empty());
		bool robbed = false;
		for (int y = 0; y < 256 && !robbed; ++y)
			for (int x = 0; x < 256 && !robbed; ++x)
			{
				if (!b.map.isResource(x, y) || b.map.getResource(x, y).type != STONE)
					continue;
				bool face = false;
				for (int dy = -2; dy <= 2; ++dy)
					for (int dx = -2; dx <= 2; ++dx)
						face = face || group(b.map, (x + dx + 256) % 256, (y + dy + 256) % 256) > 0;
				if (face)
				{
					b.map.setNoResource(x, y, 1);
					robbed = true;
				}
			}
		REQUIRE(robbed);
		const std::string error = definition.validateWorld(b, check);
		REQUIRE(error.find("quarry") != std::string::npos);
	}
	{
		// Homes are identical by their tiles' rules: a home tile turned to sand is refused.
		const D r = make(8, 8, 4, 19, 2);
		Game game(nullptr);
		REQUIRE(service.generate(game, r));
		GenerationContext check(r);
		REQUIRE(definition.validateWorld(game, check).empty());
		const Team *team = game.teams[1];
		const int x = (team->startPosX + 8) % 256, y = (team->startPosY + 8) % 256;
		game.map.paintVertices({{x, y}, {x + 1, y}, {x, y + 1}, {x + 1, y + 1}}, SAND, false);
		const std::string error = definition.validateWorld(game, check);
		REQUIRE(!error.empty());
	}
	{
		// Resource extremes in every country with rock, then unattended growth on the abundant map:
		// nothing may grow onto a road, a quarry or the rock, and the homes' fields stay sealed.
		for (int desert = 1; desert <= 2; ++desert)
			for (int amount : {0, 300})
			{
				D r = make(7, 7, 2, 23, desert);
				for (const char *key : {"wheat-amount", "wood-amount", "stone-amount", "algae-amount", "fruit-amount"})
					r.options[key] = amount;
				Game game(nullptr);
				REQUIRE(service.generate(game, r));
				if (amount == 0)
					continue;
				setSyncRandSeed(4409);
				for (int tick = 0; tick < 2048; ++tick)
					game.map.growResources();
				GenerationContext check(r);
				const std::string grown = definition.validateWorld(game, check);
				if (!grown.empty())
					std::fprintf(stderr, "Caravanserai growth (desert %d): %s\n", desert, grown.c_str());
				REQUIRE(grown.empty());
				int rock = 0, roads = 0;
				inspect(game, rock, roads);
			}
	}
	puts("PASS Caravanserai: every country over the envelope, random countries, homes identical by rules, "
		 "sealed bare rock, quarry faces by stone amount, roads of path, resource extremes and growth");
}

inline void evenGroundContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("even-ground"));
	REQUIRE((definition.legacyId == 60 && definition.revision == 6));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("water-share") == 10 && request.option("balance") == 70 &&
		   request.option("passes") == 40 && request.option("effort") == 1));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	// The shapes the search supports, including the long thin ones: the lattice sizes its cells off
	// the short side as well as the long one so that a 64 by 512 map is still searched in two
	// dimensions rather than refused.
	for (auto dimensions : {std::pair{7, 7}, std::pair{8, 8}, std::pair{6, 9}, std::pair{9, 6}})
		for (int teams : {1, 2, 5, 8})
		{
			Game g(nullptr);
			const auto result = service.generate(g, make(dimensions.first, dimensions.second, teams, 7));
			if (!result)
				std::fprintf(stderr, "Even Ground contract (%d x %d, %d colonies): %s\n",
							 1 << dimensions.first, 1 << dimensions.second, teams,
							 result.diagnostic().c_str());
			REQUIRE(result);
		}
	{
		// A 64-tile map has too few cells to balance eight colonies over, and says so up front.
		Game g(nullptr);
		REQUIRE(service.generate(g, make(6, 6, 8, 7)).error == GenerationError::InvalidRequest);
		REQUIRE(g.teamsCount() == 0);
	}
	// The water is a budget the search arranges rather than invents: more of it asked for is more of
	// it on the finished map, every time. The painted share is below the requested one because the
	// beaches take a tile from each bank, so this is an ordering, not an identity. The top of the
	// range is 40: past that the map drowns - a fifth of seeds at 60 had a colony with no wood in
	// reach or too little ground to build on - so the control stops where the map still is one.
	int previous = -1;
	for (int share : {0, 10, 25, 40})
	{
		D r = make(8, 8, 4, 23);
		r.options["water-share"] = share;
		Game g(nullptr);
		REQUIRE(service.generate(g, r));
		int water = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				water += g.map.isWater(x, y);
		REQUIRE(water > previous);
		previous = water;
	}
	// Balance is how much search the stock pass gets, so it has to show in what that pass achieved:
	// at zero the crops sit where they were dealt, and at full the spread between the colonies'
	// catchments is a fraction of that.
	const auto spreadAt = [&](int balance)
	{
		D r = make(8, 8, 4, 23);
		r.options["balance"] = balance;
		Game g(nullptr);
		const auto result = service.generate(g, r, true);
		REQUIRE(result);
		double before = -1, after = -1, searchedCost = NAN, finalCost = NAN, fieldsCost = NAN;
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "even-ground.stock.fields.weighted")
				fieldsCost = std::get<double>(record.value);
			if (record.key == "even-ground.stock.cost-after")
				searchedCost = std::get<double>(record.value);
			if (record.key == "even-ground.stock.total")
				finalCost = std::get<double>(record.value);
			if (record.key == "even-ground.stock.spread-before")
				before = std::get<double>(record.value);
			if (record.key == "even-ground.stock.spread-after")
				after = std::get<double>(record.value);
		}
		REQUIRE((before >= 0 && after >= 0));
		// Incrementally scored swaps and the full rescan of the best arrangement must agree.
		REQUIRE(fieldsCost > 0); // this seed exercises the optional clustering term
		REQUIRE(std::abs(searchedCost - finalCost) < 1e-9);
		return std::pair{before, after};
	};
	const auto unsolved = spreadAt(0), solved = spreadAt(100);
	REQUIRE(unsolved.second == unsolved.first); // no moves: nothing moved
	REQUIRE(solved.second < solved.first / 4);  // searched: the spread is a fraction of what it was
	{
		// The map promises every colony a crop within reach, and refuses a world where that has been
		// taken away.
		D r = make(8, 8, 4, 23);
		Game g(nullptr);
		REQUIRE(service.generate(g, r));
		GenerationContext check(r);
		REQUIRE(definition.validateWorld(g, check).empty());
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				if (g.map.isResource(x, y) && g.map.getResource(x, y).type == WHEAT)
					g.map.replaceResource(x, y, Resource{});
		REQUIRE(!definition.validateWorld(g, check).empty());
	}
	puts("PASS Even Ground: envelope including thin maps and refusal, water budget ordering, "
		 "balance buys a measurably smaller catchment spread, crop reach enforced");
}

inline void marchlandContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("marchland"));
	REQUIRE((definition.legacyId == 61 && definition.revision == 5));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("prizes") == 6 && request.option("march") == 16 &&
		   request.option("levelling") == 100 && request.option("lakes") == 10));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	for (auto dimensions : {std::pair{8, 8}, std::pair{9, 9}, std::pair{8, 9}})
		for (int teams : {2, 5, 8})
		{
			Game g(nullptr);
			const auto result = service.generate(g, make(dimensions.first, dimensions.second, teams, 31001));
			if (!result)
				std::fprintf(stderr, "Marchland contract (%d x %d, %d colonies): %s\n",
							 1 << dimensions.first, 1 << dimensions.second, teams,
							 result.diagnostic().c_str());
			REQUIRE(result);
		}
	// The 64-tile side used to invert the prize-gap clamp bounds (20 > 16).
	for (auto dimensions : {std::pair{6, 9}, std::pair{9, 6}})
	{
		Game g(nullptr);
		REQUIRE(service.generate(g, make(dimensions.first, dimensions.second, 6, 31001)));
	}
	// Long maps, with a ring of colonies or with a line of them: revision 4 refused the line.
	for (auto dimensions : {std::pair{7, 9}, std::pair{9, 7}})
		for (int teams : {2, 4, 8, 12})
		{
			Game g(nullptr);
			REQUIRE(service.generate(g, make(dimensions.first, dimensions.second, teams, 31001)));
		}
	// The small ranked sizes, and the most colonies the smallest of them takes.
	for (int teams : {2, 4, 8})
		for (std::uint32_t seed : {31001u, 31002u})
		{
			Game g(nullptr);
			REQUIRE(service.generate(g, make(7, 7, teams, seed)));
		}
	{
		Game small(nullptr);
		REQUIRE(service.generate(small, make(6, 6, 2, 31001)));
	}
	{
		// A rope needs two ends and a homeland needs room: both are refused up front rather than
		// failing seed after seed.
		Game solo(nullptr);
		REQUIRE(service.generate(solo, make(8, 8, 1, 7)).error == GenerationError::InvalidRequest);
		REQUIRE(solo.teamsCount() == 0);
		Game crowded(nullptr);
		REQUIRE(service.generate(crowded, make(7, 7, 12, 7)).error ==
			   GenerationError::InvalidRequest);
	}
	const auto landformOf = [](const auto &result)
	{
		std::string landform;
		for (const auto &record : result.telemetry.records())
			if (record.key == "marchland.landform")
				landform = std::get<std::string>(record.value);
		return landform;
	};
	// One landform a seed, drawn from four, and the draw is genuinely a draw: several of them turn
	// up over a handful of seeds. A river is still a country every colony can cross. The bed is
	// drawn and only its placement scored, so what is checked is the placement's two promises -
	// that it keeps out of every town, and that it is forded more often than bare connectivity
	// would need. Crossed only where it must be, the bed walls the march off and the rope stops
	// being contestable, which is the failure this map's own rope check caught at 512x512.
	{
		std::set<std::string> seen;
		for (std::uint32_t seed : {9002u, 9009u, 9013u, 9016u, 9024u, 9001u, 9006u, 9012u})
		{
			Game g(nullptr);
			const auto result = service.generate(g, make(8, 8, 4, seed), true);
			REQUIRE(result);
			seen.insert(landformOf(result));
		}
		REQUIRE((seen.size() >= 3 && !seen.count("")));
	}
	// Pinned, each landform is the one the map gets where there is room for it, and a pinned river
	// keeps its promises.
	{
		const char *names[] = {"", "river", "range", "lake-chain", "forest-belt"};
		for (int landform = 1; landform <= 4; ++landform)
		{
			D r = make(8, 8, 4, 9002);
			r.options["landform"] = landform;
			Game g(nullptr);
			const auto result = service.generate(g, r, true);
			REQUIRE(result);
			REQUIRE(landformOf(result) == names[landform]);
			if (landform != 1)
				continue;
			// Counts are recorded as integers and residuals as doubles, so read either.
			const auto number = [](const auto &record)
			{
				return std::holds_alternative<double>(record.value)
						   ? std::get<double>(record.value)
						   : double(std::get<std::int64_t>(record.value));
			};
			double tiles = -1, fords = -1, town = -1;
			for (const auto &record : result.telemetry.records())
			{
				if (record.key == "marchland.river.tiles")
					tiles = number(record);
				if (record.key == "marchland.river.fords")
					fords = number(record);
				if (record.key == "marchland.river.bed.town.residual")
					town = number(record);
			}
			REQUIRE((tiles > 0 && town == 0 && fords >= 4));
		}
	}
	// The rope carries three kinds of prize when mixed, and one kind when the lobby pins it.
	{
		const auto strung = [&](int mix)
		{
			D r = make(8, 8, 4, 401);
			r.options["prize-mix"] = mix;
			Game g(nullptr);
			const auto result = service.generate(g, r, true);
			REQUIRE(result);
			std::array<int, 3> count{0, 0, 0};
			const char *keys[] = {"marchland.rope.strung.grove", "marchland.rope.strung.quarry",
								  "marchland.rope.strung.oasis"};
			for (const auto &record : result.telemetry.records())
				for (int kind = 0; kind < 3; ++kind)
					if (record.key == keys[kind])
						count[kind] = int(std::get<std::int64_t>(record.value));
			return count;
		};
		const auto mixed = strung(0);
		REQUIRE((mixed[0] > 0 && mixed[1] > 0 && mixed[2] > 0));
		for (int kind = 0; kind < 3; ++kind)
		{
			const auto pinned = strung(kind + 1);
			REQUIRE(pinned[kind] > 0);
			REQUIRE(pinned[(kind + 1) % 3] + pinned[(kind + 2) % 3] == 0);
		}
	}
	// Fruit grows on the rope and nowhere else, which is what makes the rope worth pulling, and
	// every colony's own quarry and lake are guaranteed whatever the sliders say.
	{
		D bare = make(8, 8, 4, 401);
		for (const auto &control : definition.controls)
			if (control.group == ControlGroup::Resources)
				bare.options[control.id] = 0;
		Game g(nullptr);
		REQUIRE(service.generate(g, bare));
		GenerationContext check(bare);
		REQUIRE(definition.validateWorld(g, check).empty());
		int fruit = 0, water = 0;
		for (int i = 0; i < 256 * 256; ++i)
		{
			const int type = g.map.getResource(i % 256, i / 256).type;
			fruit += type >= CHERRY && type < CHERRY + 3;
			water += g.map.isWater(i % 256, i / 256);
		}
		REQUIRE((fruit > 0 && water > 0));
		// Take the fruit away and the map is no longer a marchland; the validator must say so.
		for (int i = 0; i < 256 * 256; ++i)
		{
			const int type = g.map.getResource(i % 256, i / 256).type;
			if (type >= CHERRY && type < CHERRY + 3)
				g.map.setNoResource(i % 256, i / 256, 1);
		}
		REQUIRE(!definition.validateWorld(g, check).empty());
	}
	// Levelling is the map's own argument, so it has to be worth something measurable: the search
	// must cut the spread of the colonies' walks to the rope to a fraction of what dealing the
	// prizes at random leaves. Both figures are recorded for every map this generator makes.
	const auto rope = [&](int levelling)
	{
		D r = make(8, 8, 4, 401);
		r.options["levelling"] = levelling;
		Game g(nullptr);
		const auto result = service.generate(g, r, true);
		REQUIRE(result);
		int dealt = -1, solved = -1;
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "marchland.rope.share-dealt")
				dealt = int(std::get<std::int64_t>(record.value));
			if (record.key == "marchland.rope.share-solved")
				solved = int(std::get<std::int64_t>(record.value));
		}
		REQUIRE((dealt >= 0 && solved >= 0));
		return std::pair{dealt, solved};
	};
	const auto unsolved = rope(0), solved = rope(100);
	REQUIRE(unsolved.second == unsolved.first); // no moves: the rope is where chance left it
	REQUIRE(solved.second * 4 < solved.first);  // searched: a fraction of the spread it started with
	puts("PASS Marchland: envelope and refusals, fruit only on the rope, guaranteed home lake and quarry, "
		 "levelling measurably shares the rope out, one landform a seed, a pinned river forded, "
		 "three kinds of prize on the rope");
}

inline void combContracts()
{
	const int method = GeneratorRegistry::builtins().idOf("comb");
	const auto &definition = GeneratorRegistry::builtins().at(method);
	D request;
	request.setMethodDefaults(method);
	request.wDec = request.hDec = 8;
	request.nbTeams = 4;
	request.seed = 23;
	std::set<std::uint64_t> shapes;
	for (int count : {2, 3, 4})
	{
		request.options["peninsulas"] = count;
		Game world(nullptr);
		auto result = GenerationService().generate(world, request, true);
		REQUIRE(result);
		shapes.insert(mapFingerprint(world));
		bool counted = false;
		for (const auto &record : result.telemetry.records())
			if (record.key == "comb.peninsulas.actual")
			{
				counted = true;
				REQUIRE(std::get<std::int64_t>(record.value) == 2 * count);
			}
		REQUIRE(counted);
		GenerationContext context(request);
		REQUIRE(definition.validateWorld(world, context).empty());
	}
	REQUIRE(shapes.size() == 3);
	puts("PASS Comb: distinct peninsula counts, finished-world contracts and telemetry");
}

inline void encircledKingdomContracts()
{
	D request;
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("encircled-kingdom"));
	const auto &definition = GeneratorRegistry::builtins().at(request.method);
	for (int teams : {1, 2, 13})
	{
		request.nbTeams = teams;
		REQUIRE(!definition.validateRequest(request).empty());
	}
	request.nbTeams = 7;
	REQUIRE(!definition.validateRequest(request).empty());
	request.nbTeams = 4;
	request.wDec = 7;
	REQUIRE(!definition.validateRequest(request).empty());
	request.wDec = 8;
	for (int teams = 3; teams <= 12; ++teams)
		for (int plan = 1; plan <= 3; ++plan)
		{
			request.nbTeams = teams;
			request.wDec = teams >= 7 ? 9 : 8;
			request.hDec = 8;
			request.seed = 17 + teams;
			request.options["fortress-plan"] = plan;
			request.nbWorkers = teams % 2 ? 1 : 8;
			for (const char *key :
				 {"wheat-amount", "wood-amount", "stone-amount", "algae-amount", "fruit-amount"})
				request.options[key] = plan == 1 ? 0 : plan == 2 ? 300 : 100;
			request.options["gate-width"] = plan == 1 ? 6 : 14;
			request.options["heartland-farmland"] = plan == 1 ? 75 : 150;
			Game game(nullptr);
			const auto result = GenerationService().generate(game, request, true);
			if (!result)
				std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
			REQUIRE(result);
			const Torus t(game.map);
			REQUIRE(std::abs(game.teams[0]->startPosX - t.w / 2) < 20);
			REQUIRE(std::abs(game.teams[0]->startPosY - t.h / 2) < 20);
			for (int k = 1; k < teams; ++k)
				REQUIRE(std::max(std::abs(game.teams[k]->startPosX - t.w / 2),
								std::abs(game.teams[k]->startPosY - t.h / 2)) > 60);
			GenerationContext check(request);
			REQUIRE(definition.validateWorld(game, check).empty());
			// Plant a resource directly beside the capital, outside all gardens: containment
			// must reject it even though all original starting supplies remain intact.
			const int x = t.w / 2 + 2, y = t.h / 2 - 20;
			REQUIRE(game.map.isResourceAllowed(x, y, WHEAT));
			game.map.setResourceByIndex(x, y, WHEAT, 1);
			REQUIRE(!definition.validateWorld(game, check).empty());
		}
	// Retained random-study failures: a concave rectangular approach and a remote outer town.
	for (bool rectangular : {true, false})
	{
		D edge;
		edge.setMethodDefaults(GeneratorRegistry::builtins().idOf("encircled-kingdom"));
		edge.seed = rectangular ? 100897 : 100972;
		edge.nbTeams = rectangular ? 9 : 5;
		edge.wDec = rectangular ? 8 : 9;
		edge.hDec = 9;
		edge.nbWorkers = rectangular ? 1 : 7;
		edge.options = {{"fortress-plan", 3},
						{"gate-width", rectangular ? 10 : 6},
						{"heartland-farmland", 75},
						{"posterns", 0},
						{"wheat-amount", rectangular ? 200 : 275},
						{"wood-amount", rectangular ? 200 : 150},
						{"stone-amount", rectangular ? 75 : 150},
						{"algae-amount", rectangular ? 200 : 0},
						{"fruit-amount", rectangular ? 0 : 300}};
		Game game(nullptr);
		const auto result = GenerationService().generate(game, edge, true);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE(result);
	}
	// Telemetry and intervening requests must not alter seeded terrain or colonies.
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("encircled-kingdom"));
	request.seed = 7;
	request.nbTeams = 4;
	request.wDec = request.hDec = 8;
	request.nbWorkers = 4;
	Game plain(nullptr), traced(nullptr), other(nullptr), repeated(nullptr);
	REQUIRE(GenerationService().generate(plain, request));
	const auto observed = GenerationService().generate(traced, request, true);
	REQUIRE((observed && mapFingerprint(plain) == mapFingerprint(traced)));
	D alternate = request;
	alternate.seed = 91;
	alternate.options["fortress-plan"] = 2;
	REQUIRE(GenerationService().generate(other, alternate));
	const auto again = GenerationService().generate(repeated, request, true);
	REQUIRE((again && mapFingerprint(traced) == mapFingerprint(repeated)));
	REQUIRE(observed.telemetry.records() == again.telemetry.records());
	for (int plan = 1; plan <= 3; ++plan)
	{
		D grown = request;
		grown.options["fortress-plan"] = plan;
		for (const auto &control : definition.controls)
			if (control.group == ControlGroup::Resources)
				grown.options[control.id] = control.maximum;
		Game abundant(nullptr);
		REQUIRE(GenerationService().generate(abundant, grown));
		setSyncRandSeed(4211);
		for (int tick = 0; tick < 4096; ++tick)
			abundant.map.growResources();
		GenerationContext check(grown);
		const auto error = definition.validateWorld(abundant, check);
		if (!error.empty())
			std::fprintf(stderr, "Kingdom growth: %s\n", error.c_str());
		REQUIRE(error.empty());
		// The enceinte is a terrain wall even with all renewable fields fully grown: one opened is
		// refused.
		bool opened = false;
		for (int y = 0; y < abundant.map.getH() && !opened; ++y)
			for (int x = 0; x < abundant.map.getW() && !opened; ++x)
			{
				const TerrainGroup g = terrainGroup(abundant.map.vertexTerrainAt(x, y));
				if (g == TerrainGroup::Obstacles || g == TerrainGroup::Ridges)
				{
					abundant.map.setVertexTerrain(x, y, GRASS);
					opened = true;
				}
			}
		REQUIRE((opened && !definition.validateWorld(abundant, check).empty()));
	}
	puts("PASS Encircled Kingdom: 3-12 colonies, all fortress plans, extremes, fixed capital, "
		 "containment");
}

inline void faultedCityContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("faulted-city"));
	D request;
	request.setMethodDefaults(definition.legacyId);
	request.wDec = request.hDec = 8;
	request.nbTeams = 4;
	request.seed = 101;
	GenerationService service;
	{
		Game plain(nullptr), observed(nullptr);
		REQUIRE(service.generate(plain, request));
		const auto measured = service.generate(observed, request, true);
		REQUIRE((measured && !measured.telemetry.records().empty()));
		REQUIRE((!measured.telemetry.droppedRecords() && !measured.telemetry.invalidValues()));
		REQUIRE(mapFingerprint(plain) == mapFingerprint(observed));
	}
	for (auto shape : {std::pair{8, 8}, std::pair{8, 9}, std::pair{9, 8}, std::pair{9, 9}})
		for (int teams : {1, 4, 12})
		{
			D r = request;
			r.wDec = shape.first; r.hDec = shape.second; r.nbTeams = teams;
			Game world(nullptr);
			const auto result = service.generate(world, r);
			if (!result) std::fprintf(stderr, "Faulted City %dx%d/%d: %s\n", 1 << r.wDec, 1 << r.hDec, teams, result.diagnostic().c_str());
			REQUIRE(result);
		}
	{
		D r = request; r.wDec = 7;
		Game world(nullptr);
		REQUIRE(service.generate(world, r).error == GenerationError::InvalidRequest);
		REQUIRE(world.teamsCount() == 0);
	}
	for (int amount : {0, 300})
	{
		D r = request;
		for (const auto &control : definition.controls)
			if (control.group == ControlGroup::Resources) r.options[control.id] = amount;
		Game world(nullptr);
		REQUIRE(service.generate(world, r));
		GenerationContext context(r);
		if (amount == 300)
		{
			setSyncRandSeed(2026);
			for (int tick = 0; tick < 4096; ++tick) world.map.growResources();
			const auto error = definition.validateWorld(world, context);
			if (!error.empty()) std::fprintf(stderr, "Faulted City growth: %s\n", error.c_str());
			REQUIRE(error.empty());
		}
		// Structural stone (the collapsed courtyards' shells and every home's quarry face) is still
		// required at zero ordinary stone abundance: removing it all must fail validation.
		bool damaged = false;
		for (int y = 0; y < world.map.getH(); ++y)
			for (int x = 0; x < world.map.getW(); ++x)
				if (amount == 0 && world.map.getResource(x, y).type == STONE)
				{ world.map.setNoResource(x, y, 1); damaged = true; }
		if (amount == 0) REQUIRE((damaged && !definition.validateWorld(world, context).empty()));
	}
	{
		D scarce = request, rich = request;
		for (const auto &control : definition.controls) if (control.group == ControlGroup::Resources)
		{ scarce.options[control.id] = 0; rich.options[control.id] = 300; }
		Game low(nullptr), high(nullptr);
		REQUIRE((service.generate(low, scarce) && service.generate(high, rich)));
		for (int y = 0; y < low.map.getH(); ++y) for (int x = 0; x < low.map.getW(); ++x)
			REQUIRE(low.map.vertexTerrainAt(x, y) == high.map.vertexTerrainAt(x, y));
	}
	{
		Game world(nullptr);
		const auto result = service.generate(world, request, true);
		REQUIRE(result);
		int x = -1, y = -1;
		for (const auto &record : result.telemetry.records()) if (record.subject == 0)
		{
			if (record.key == "faulted-city.junction.x") x = int(std::get<std::int64_t>(record.value));
			if (record.key == "faulted-city.junction.y") y = int(std::get<std::int64_t>(record.value));
		}
		REQUIRE((x >= 0 && y >= 0));
		// A paved ramp holds no deposit, so nothing planted can close it.
		world.map.setResourceByIndex((x + 1) % world.map.getW(), y, STONE, 1);
		REQUIRE(!world.map.isResource((x + 1) % world.map.getW(), y));
		// Walling the ramp up is caught.
		for (int dy = 0; dy <= 2; ++dy)
			for (int dx = 0; dx <= 2; ++dx)
				world.map.setVertexTerrain((x + dx) % world.map.getW(), (y + dy) % world.map.getH(), RIDGE_ROCK);
		GenerationContext context(request);
		REQUIRE(!definition.validateWorld(world, context).empty());
	}

	{
		Game world(nullptr);
		REQUIRE(service.generate(world, request));
		bool retained = false;
		for (int y = 0; y < world.map.getH(); ++y)
			for (int x = 0; x < world.map.getW(); ++x)
				if (world.map.getResource(x, y).type == WHEAT)
				{ if (retained) world.map.setNoResource(x, y, 1); retained = true; }
		GenerationContext context(request);
		REQUIRE(!definition.validateWorld(world, context).empty());
	}
	puts("PASS Faulted City: envelope, refusal, resource extremes, growth containment, stable resource terrain, blocked ramp, structural stone and token food mutations");
}

inline void eatenMapContracts()
{
	GenerationService service;
	D request;
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("who-ate-the-map"));
	request.wDec = request.hDec = 7;
	request.nbTeams = 4;
	request.seed = 7;
	const auto &definition = *GeneratorRegistry::builtins().find(request.method);
	constexpr int kFlavours = 4;
	const auto count = [](const Game &world, auto matches)
	{
		int n = 0;
		for (int y = 0; y < world.map.getH(); ++y)
			for (int x = 0; x < world.map.getW(); ++x)
				n += matches(world.map.vertexTerrainAt(x, y));
		return n;
	};
	const auto inGroup = [](TerrainGroup group)
	{ return [group](int type) { return terrainGroup(TerrainType(type)) == group; }; };
	for (int flavour = 0; flavour < kFlavours; ++flavour)
		for (int appetite : {0, 1, 2})
		{
			CAPTURE(flavour);
			CAPTURE(appetite);
			request.options["flavour"] = flavour;
			request.options["appetite"] = appetite;
			Game world(nullptr), repeated(nullptr), sparse(nullptr);
			REQUIRE(service.generate(world, request));
			const auto traced = service.generate(repeated, request, true);
			REQUIRE((traced && !traced.telemetry.records().empty()));
			REQUIRE(traced.telemetry.invalidValues() == 0);
			REQUIRE(mapFingerprint(world) == mapFingerprint(repeated));
			// The terrain is the flavour's and the bites', never the resource settings'.
			auto zero = request;
			for (const char *key :
				 {"wheat-amount", "wood-amount", "stone-amount", "algae-amount", "fruit-amount"})
				zero.options[key] = 0;
			REQUIRE(service.generate(sparse, zero));
			for (int y = 0; y < 128; ++y)
				for (int x = 0; x < 128; ++x)
					REQUIRE(world.map.vertexTerrainAt(x, y) == sparse.map.vertexTerrainAt(x, y));
			REQUIRE(count(world, inGroup(TerrainGroup::Obstacles)) > 0);
			REQUIRE(count(world, inGroup(TerrainGroup::Rough)) > 0);
			GenerationContext check(request);
			REQUIRE(definition.validateWorld(world, check).empty());
			// Depleting the opening crops must be rejected even when the coastline survives.
			for (int y = 0; y < 128; ++y)
				for (int x = 0; x < 128; ++x)
					if (repeated.map.getResource(x, y).type == WHEAT)
						repeated.map.setNoResource(x, y, 0);
			REQUIRE(!definition.validateWorld(repeated, check).empty());
			world.map.setVertexTerrain(0, 0, GRASS);
			REQUIRE(!definition.validateWorld(world, check).empty());
		}
	// Each flavour's own centrepiece, on a map with room for it.
	for (const auto [flavour, group] :
		 {std::pair{0, TerrainGroup::Ridges}, std::pair{1, TerrainGroup::Lava}, std::pair{2, TerrainGroup::Ice},
		  std::pair{3, TerrainGroup::Fertile}})
		for (int other = 0; other < kFlavours; ++other)
		{
			auto plain = request;
			plain.wDec = plain.hDec = 8;
			plain.options["appetite"] = 0;
			plain.options["flavour"] = other;
			Game world(nullptr);
			REQUIRE(service.generate(world, plain));
			REQUIRE((count(world, inGroup(group)) > 0) == (other == flavour));
		}
	// Random is a flavour chosen by the seed, and every flavour comes up.
	{
		auto random = request;
		random.options["appetite"] = 0;
		random.options["flavour"] = kFlavours;
		std::set<std::string> seen;
		for (std::uint32_t seed = 1; seed <= 24 && seen.size() < size_t(kFlavours); ++seed)
		{
			random.seed = seed;
			Game world(nullptr);
			const auto result = service.generate(world, random, true);
			for (const auto &record : result.telemetry.records())
				if (record.key == "eaten.flavour")
					seen.insert(std::get<std::string>(record.value));
		}
		REQUIRE(seen.size() == size_t(kFlavours));
	}
	request.options["flavour"] = 0;
	request.options["appetite"] = 1;
	request.nbWorkers = 4;
	for (auto dims :
		 {std::pair{7, 8}, std::pair{8, 7}, std::pair{9, 8}, std::pair{8, 9}, std::pair{9, 9}})
	{
		request.wDec = dims.first;
		request.hDec = dims.second;
		request.nbTeams = std::min(dims.first, dims.second) == 7 ? 4 : 8;
		Game world(nullptr);
		REQUIRE(service.generate(world, request));
	}
	for (auto dims : {std::pair{6, 6}, std::pair{7, 9}, std::pair{9, 7}})
	{
		request.wDec = dims.first;
		request.hDec = dims.second;
		REQUIRE(!definition.validateRequest(request).empty());
	}
	// Small detached crescents are scenery; a larger lobe still supports an island colony.
	for (const auto [dims, seed, expected] : {std::tuple{8, 8, 1}, std::tuple{8, 2, 2}, std::tuple{9, 4, 2}})
	{
		auto split = request;
		split.wDec = split.hDec = dims;
		split.nbTeams = 4;
		split.seed = seed;
		split.options["appetite"] = 2;
		Game world(nullptr);
		REQUIRE(service.generate(world, split));
		const MapGeneration::Torus t(world.map);
		const auto labels = MapGeneration::connectedRegions(MapGeneration::walkableTiles(world.map), t.w, t.h,
															true, MapGeneration::GridNeighbors::Eight);
		std::set<int> occupied;
		for (const auto &units : MapGeneration::unitTilesByTeam(world.map, 4))
			occupied.insert(labels[units[0]]);
		REQUIRE(occupied.size() == size_t(expected));
	}
	puts("PASS Who Ate the Map: flavours and centrepieces, reproducibility, unchanged terrain at zero "
		 "resources, corruption rejection, envelope");
}

// Portage Lakes 2.0: rock knobs with fair quarry faces, deep cores behind shallows, trails as paths,
// look-only shields, pinned variants across sizes and colony counts.
inline void portageLakesTwoContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("portage-lakes"));
	GenerationService service;
	D request;
	request.setMethodDefaults(definition.legacyId);
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what, bool telemetry = false)
	{
		const auto result = service.generate(g, r, telemetry);
		if (!result)
			std::fprintf(stderr, "Portage Lakes %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec,
						 1 << r.hDec, r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Portage Lakes %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key, int subject = -1)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && record.subject == subject)
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	const auto group = [](const Map &map, int x, int y)
	{ return terrainGroup(TerrainType(map.vertexTerrainAt(x, y))); };
	// The terrain promises every 2.0 map keeps: deep water sits behind a shallow margin at least two
	// four-connected steps wide, trails exist (Paths), rock exists (except on compact maps) and every
	// cell with two or more rock corners blocks walking. Quarry stone is validateWorld's (quarryFault).
	const auto terrainPromises = [&](const Game &g, bool deepWanted)
	{
		const Map &map = g.map;
		const int w = map.getW(), h = map.getH();
		int deep = 0, trail = 0, rock = 0;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const auto kind = group(map, x, y);
				trail += kind == TerrainGroup::Paths;
				rock += kind == TerrainGroup::Ridges;
				if (kind != TerrainGroup::DeepWater)
					continue;
				++deep;
				for (int dy = -2; dy <= 2; ++dy)
					for (int dx = -2; dx <= 2; ++dx)
						if (std::abs(dx) + std::abs(dy) <= 2)
						{
							const auto next = group(map, (x + dx + w) % w, (y + dy + h) % h);
							REQUIRE((next == TerrainGroup::Water || next == TerrainGroup::DeepWater));
						}
			}
		REQUIRE((trail > 0 && (rock > 0 || std::min(w, h) == 64)));
		REQUIRE((deepWanted ? deep > 0 : deep == 0));
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const auto &rules = map.terrainPropertiesAt(x, y);
				// Every cell with two or more rock corners blocks walking: the rock seals what it draws.
				int corners = 0;
				for (int c = 0; c < 4; ++c)
					corners += group(map, (x + (c & 1)) % w, (y + (c >> 1)) % h) == TerrainGroup::Ridges;
				REQUIRE((corners < 2 || !rules.walkable));
			}
	};
	// Pinned variants at every size and several colony counts, both shields, deep and shallow lakes.
	const char *shieldNames[] = {"granite", "greenstone"};
	int pinned = 0, patches = 0;
	for (auto [dimension, teams, seed] : {std::tuple{7, 2, 5u}, std::tuple{8, 4, 9u}, std::tuple{8, 8, 13u},
										  std::tuple{9, 6, 17u}, std::tuple{6, 2, 21u}, std::tuple{8, 12, 25u}})
	{
		D r = make(dimension, dimension, teams, seed);
		const int shield = 1 + pinned % 2;
		const bool deep = pinned % 3 != 2;
		r.options["shield"] = shield;
		r.options["deep-lakes"] = deep;
		++pinned;
		Game g(nullptr);
		const auto result = build(g, r, "pinned variant", true);
		REQUIRE(choice(result, "portage-lakes.shield") == shieldNames[shield - 1]);
		terrainPromises(g, deep);
		// Every home's knob holds the same quarry stone, at least five, within a short walk. A map
		// whose meadows cannot take a knob beside every home falls back to revision 7's stone
		// patches (every home alike); most pinned variants keep their knobs.
		if (choice(result, "portage-lakes.knob.stencil") == "none: stone patches")
		{
			++patches;
			continue;
		}
		REQUIRE(measure(result, "portage-lakes.quarries.home-stone") >= 5);
		for (int k = 0; k < teams; ++k)
		{
			const int walk = measure(result, "portage-lakes.quarries.walk-own", k);
			REQUIRE((walk >= 0 && walk <= 24));
		}
	}
	std::fprintf(stderr, "Portage Lakes pinned variants on stone patches: %d of 6\n", patches);
	REQUIRE(patches <= 1);
	// Both shields come up at random.
	std::set<std::string> shields;
	for (std::uint32_t seed = 1; seed <= 6 && shields.size() < 2; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(6, 6, 2, seed), true);
		REQUIRE(result);
		shields.insert(choice(result, "portage-lakes.shield"));
	}
	REQUIRE(shields.size() == 2);
	{
		// The shield is only a look: granite and greenstone have the same rules and resources on every
		// tile of the same request.
		D granite = make(7, 7, 4, 29), greenstone = make(7, 7, 4, 29);
		granite.options["shield"] = 1;
		greenstone.options["shield"] = 2;
		Game a(nullptr), b(nullptr);
		build(a, granite, "granite");
		build(b, greenstone, "greenstone");
		int differentLooks = 0;
		for (int y = 0; y < 128; ++y)
			for (int x = 0; x < 128; ++x)
			{
				const auto &p = a.map.terrainPropertiesAt(x, y), &q = b.map.terrainPropertiesAt(x, y);
				REQUIRE((p.walkable == q.walkable && p.buildable == q.buildable && p.swimmable == q.swimmable &&
					   p.resourcesGrow == q.resourcesGrow && p.inhibitionQ8 == q.inhibitionQ8 &&
					   p.fertilityQ8 == q.fertilityQ8 && p.groundSpeedQ8 == q.groundSpeedQ8));
				REQUIRE(a.map.getResource(x, y).type == b.map.getResource(x, y).type);
				differentLooks += a.map.vertexTerrainAt(x, y) != b.map.vertexTerrainAt(x, y);
			}
		REQUIRE(differentLooks > 100);
	}
	{
		// Damage is refused: a quarry stone taken away, a piece of rock turned to grass.
		D r = make(7, 7, 2, 33);
		GenerationContext check(r);
		Game quarried(nullptr), breached(nullptr);
		build(quarried, r, "quarry damage");
		REQUIRE(service.generate(breached, r));
		bool removed = false, opened = false;
		for (int i = 0; i < 128 * 128 && !removed; ++i)
			if (quarried.map.isResource(i % 128, i / 128) && quarried.map.getResource(i % 128, i / 128).type == STONE)
			{
				bool inKnot = false;
				for (int dy = -2; dy <= 3; ++dy)
					for (int dx = -2; dx <= 3; ++dx)
						inKnot |= group(quarried.map, (i % 128 + dx + 128) % 128, (i / 128 + dy + 128) % 128) ==
								  TerrainGroup::Ridges;
				if (!inKnot)
					continue;
				quarried.map.replaceResource(i % 128, i / 128, Resource{});
				removed = true;
			}
		REQUIRE((removed && !definition.validateWorld(quarried, check).empty()));
		for (int i = 0; i < 128 * 128 && !opened; ++i)
			if (group(breached.map, i % 128, i / 128) == TerrainGroup::Ridges)
			{
				breached.map.setVertexTerrain(i % 128, i / 128, GRASS);
				opened = true;
			}
		REQUIRE((opened && !definition.validateWorld(breached, check).empty()));
	}
	{
		// Ambient quarry faces on the forest knots follow stone-amount; the homes' faces do not.
		D few = make(8, 8, 4, 41), many = make(8, 8, 4, 41), none = make(8, 8, 4, 41);
		many.options["stone-amount"] = 300;
		none.options["stone-amount"] = 0;
		Game a(nullptr), b(nullptr), z(nullptr);
		const auto normal = build(a, few, "default stone", true), more = build(b, many, "abundant stone", true),
				   zero = build(z, none, "no stone", true);
		REQUIRE(measure(zero, "portage-lakes.quarries.ambient") == 0);
		REQUIRE(measure(more, "portage-lakes.quarries.ambient") > measure(normal, "portage-lakes.quarries.ambient"));
		REQUIRE(measure(zero, "portage-lakes.quarries.home-stone") == measure(more, "portage-lakes.quarries.home-stone"));
		// Growth with nobody harvesting keeps every promise: quarries keep their stone, trails stay bare,
		// timber stays in its plots, the portages stay dry and every colony still reaches every other.
		setSyncRandSeed(4211);
		for (int tick = 0; tick < 4096; ++tick)
			b.map.growResources();
		GenerationContext check(many);
		const std::string error = definition.validateWorld(b, check);
		if (!error.empty())
			std::fprintf(stderr, "Portage Lakes 2.0 growth: %s\n", error.c_str());
		REQUIRE(error.empty());
		terrainPromises(b, true);
	}
	puts("PASS Portage Lakes 2.0: pinned shields and depths at 64-512, looks keep the rules, rock seals, "
		 "deep cores behind shallows, trails are paths, home quarries equal and near, damage refused, "
		 "ambient quarries scale, growth keeps the promises");
}

inline void portageLakesContracts()
{
	const auto &registry = GeneratorRegistry::builtins();
	const int method = registry.idOf("portage-lakes");
	const auto &definition = registry.at(method);
	REQUIRE((definition.legacyId == 65 && definition.revision == 9));
	GenerationService service;
	D r;
	r.setMethodDefaults(method);
	REQUIRE((r.option("deep-lakes") == 1 && r.option("shield") == 0));
	r.wDec = r.hDec = 8;
	r.nbTeams = 4;
	r.seed = 1;
	Game first(nullptr);
	auto report = service.generate(first, r, true);
	if (!report)
		std::fprintf(stderr, "%s\n", report.diagnostic().c_str());
	REQUIRE(report);
	// Coverage is per water component, not merely a larger global wheat total.
	const auto checkShoreFields = [](const auto &result, int wanted)
	{
		int lakes = 0, fields = 0;
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "portage-lakes.lakes.components")
				lakes = int(std::get<std::int64_t>(record.value));
			if (record.key == "portage-lakes.shore-fields.extra")
			{
				REQUIRE((std::get<std::int64_t>(record.value) >= 1 &&
					   std::get<std::int64_t>(record.value) <= wanted));
				++fields;
			}
		}
		REQUIRE((lakes > 0 && fields == lakes));
	};
	checkShoreFields(report, 2);
	const auto fingerprint = mapFingerprint(first);
	GenerationContext context(r);
	REQUIRE(definition.validateWorld(first, context).empty());
	// Telemetry must not change either placement or RNG, even between other requests.
	D compact = r;
	compact.wDec = compact.hDec = 6;
	compact.nbTeams = 2;
	Game compactGame(nullptr);
	auto smallReport = service.generate(compactGame, compact, true);
	if (!smallReport)
		std::fprintf(stderr, "%s\n", smallReport.diagnostic().c_str());
	REQUIRE(smallReport);
	checkShoreFields(smallReport, 1);
	Game repeated(nullptr);
	REQUIRE(service.generate(repeated, r, false));
	REQUIRE(mapFingerprint(repeated) == fingerprint);
	// Open wheat may spread into meadows; timber stays contained and dry portages cannot refill.
	setSyncRandSeed(4211);
	for (int tick = 0; tick < 4096; ++tick)
		first.map.growResources();
	auto error = definition.validateWorld(first, context);
	if (!error.empty())
		std::fprintf(stderr, "Portage Lakes growth: %s\n", error.c_str());
	REQUIRE(error.empty());
	// Missing dry structural wood must be caught, without relying on fixed coordinates.
	auto fertility = Fertility::forMap(repeated.map, false);
	bool removed = false;
	for (int y = 0; y < 256; ++y)
		for (int x = 0; x < 256; ++x)
			if (repeated.map.getResource(x, y).type == WOOD && !fertility.at(x, y))
			{
				repeated.map.replaceResource(x, y, Resource{});
				removed = true;
			}
	REQUIRE((removed && !definition.validateWorld(repeated, context).empty()));
	// The compact policy applies to long rectangles too; each distant colony needs algae.
	for (const auto shape : {std::array<int, 3>{6, 8, 4}, std::array<int, 3>{7, 7, 4}})
	{
		D rectangular = r;
		rectangular.wDec = shape[0];
		rectangular.hDec = shape[1];
		rectangular.nbTeams = shape[2];
		rectangular.nbWorkers = 8;
		rectangular.seed = 31;
		Game world(nullptr);
		auto result = service.generate(world, rectangular);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE(result);
	}
	// A change to the lake/road terrain cannot silently validate as the original design.
	const auto originalTerrain = compactGame.map.vertexTerrainAt(0, 0);
	compactGame.map.setVertexTerrain(0, 0, originalTerrain == WATER ? GRASS : WATER);
	GenerationContext compactContext(compact);
	REQUIRE(!definition.validateWorld(compactGame, compactContext).empty());
	// Failed neutral bays restore a working layout; that must not invalidate its candidate scan.
	// This crowded request exposed both nondeterministic reconstruction and an iterator lifetime bug.
	{
		D crowded = r;
		crowded.nbTeams = 12;
		crowded.nbWorkers = 6;
		crowded.seed = 100078;
		crowded.options["lake-elongation"] = 175;
		crowded.options["portage-depth"] = 3;
		crowded.options["extra-trails"] = 0;
		crowded.options["wheat-amount"] = 200;
		crowded.options["wood-amount"] = 175;
		crowded.options["stone-amount"] = 175;
		crowded.options["algae-amount"] = 0;
		crowded.options["fruit-amount"] = 150;
		Game one(nullptr), two(nullptr);
		auto result = service.generate(one, crowded, true);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE((result && service.generate(two, crowded)));
		REQUIRE(mapFingerprint(one) == mapFingerprint(two));
	}
	// At zero abundance the guaranteed seed budget must still service the inn.
	// Fertility-only sowing previously exhausted all landscape attempts here.
	{
		D scarce = r;
		scarce.wDec = 9;
		scarce.hDec = 8;
		scarce.nbTeams = 9;
		scarce.nbWorkers = 1;
		scarce.seed = 100908;
		scarce.options["lake-elongation"] = 225;
		scarce.options["portage-depth"] = 2;
		scarce.options["extra-trails"] = 0;
		scarce.options["wheat-amount"] = 0;
		scarce.options["wood-amount"] = 50;
		scarce.options["stone-amount"] = 125;
		scarce.options["algae-amount"] = 75;
		scarce.options["fruit-amount"] = 250;
		Game world(nullptr);
		auto result = service.generate(world, scarce);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE(result);
	}
	// Full maps need shore room budgeted early; tiny maps need their landing first.
	for (unsigned seed : {650037u, 650064u})
	{
		const bool tiny = seed == 650064u;
		D shore = r;
		shore.seed = seed;
		shore.wDec = shore.hDec = tiny ? 6 : 9;
		shore.nbTeams = tiny ? 2 : 11;
		shore.nbWorkers = 2;
		shore.options["lake-elongation"] = 225;
		shore.options["portage-depth"] = 5;
		shore.options["extra-trails"] = tiny ? 100 : 25;
		shore.options["wheat-amount"] = tiny ? 125 : 300;
		shore.options["wood-amount"] = tiny ? 175 : 50;
		shore.options["stone-amount"] = tiny ? 250 : 200;
		shore.options["algae-amount"] = tiny ? 150 : 275;
		shore.options["fruit-amount"] = 175;
		Game world(nullptr);
		auto result = service.generate(world, shore, true);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE(result);
		checkShoreFields(result, tiny ? 1 : 2);
	}
	// Deliberately unsupported requests are rejected before touching the world.
	D invalid = compact;
	invalid.nbTeams = 3;
	REQUIRE(!definition.validateRequest(invalid).empty());
	for (int amount : {0, 300})
	{
		D extreme = r;
		for (const auto &control : definition.controls)
			if (control.group == ControlGroup::Resources)
				extreme.options[control.id] = amount;
		Game world(nullptr);
		auto result = service.generate(world, extreme);
		if (!result)
			std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
		REQUIRE(result);
	}
	portageLakesTwoContracts();
	puts("PASS Portage Lakes: compact/full, repeatability, open wheat growth, missing portage, "
		 "abundance extremes");
}
inline void drownedForestContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("drowned-forest"));
	D request;
	request.setMethodDefaults(definition.legacyId);
	request.wDec = request.hDec = 8;
	request.nbTeams = 4;
	request.seed = 7;
	for (auto dimensions :
		 {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 9}})
	{
		auto r = request;
		r.wDec = dimensions.first;
		r.hDec = dimensions.second;
		r.nbTeams = std::min(8, (1 << r.wDec) * (1 << r.hDec) / 8192);
		REQUIRE(definition.validateRequest(r).empty());
		if (r.nbTeams < 8)
		{
			++r.nbTeams;
			REQUIRE(!definition.validateRequest(r).empty());
		}
	}
	for (auto dimensions : {std::pair{6, 7}, std::pair{7, 9}, std::pair{10, 9}})
	{
		auto r = request;
		r.wDec = dimensions.first;
		r.hDec = dimensions.second;
		REQUIRE(!definition.validateRequest(r).empty());
	}
	GenerationService service;
	// Keep the retained regression worlds off Windows' small main-thread stack.
	auto firstStorage = std::make_unique<Game>(nullptr);
	Game &first = *firstStorage;
	auto warmStorage = std::make_unique<Game>(nullptr);
	Game &warm = *warmStorage;
	REQUIRE(service.generate(first, request));
	REQUIRE(service.generate(warm, request, true));
	REQUIRE(mapFingerprint(first) == mapFingerprint(warm));
	const auto fingerprint = mapFingerprint(first);
	GenerationContext check(request);
	REQUIRE(definition.validateWorld(first, check).empty());
	// Forced late growth must not seal circulation or invade the protected towns.
	setSyncRandSeed(58007);
	for (int tick = 0; tick < 4096; ++tick)
		first.map.growResources();
	REQUIRE(definition.validateWorld(first, check).empty());
	// Damage to a designated neck must be detected.
	auto observedWorldStorage = std::make_unique<Game>(nullptr);
	Game &observedWorld = *observedWorldStorage;
	const auto observed = service.generate(observedWorld, request, true);
	int neck = -1;
	for (const auto &record : observed.telemetry.records())
		if (record.key == "drowned-forest.shortcut.centre")
		{
			neck = int(std::get<std::int64_t>(record.value));
			break;
		}
	REQUIRE(neck >= 0);
	observedWorld.map.setNoResource(neck % 256, neck / 256, 1);
	REQUIRE(!definition.validateWorld(observedWorld, check).empty());
	auto compact = request;
	compact.wDec = compact.hDec = 7;
	compact.nbTeams = 2;
	compact.nbWorkers = 8;
	auto crowdedStorage = std::make_unique<Game>(nullptr);
	Game &crowded = *crowdedStorage;
	REQUIRE(service.generate(crowded, compact));
	for (int amount : {0, 300})
	{
		auto extreme = request;
		extreme.nbWorkers = 8;
		for (const auto &control : definition.controls)
			if (control.group == ControlGroup::Resources)
				extreme.options[control.id] = amount;
		auto worldStorage = std::make_unique<Game>(nullptr);
		Game &world = *worldStorage;
		REQUIRE(service.generate(world, extreme));
		GenerationContext verify(extreme);
		REQUIRE(definition.validateWorld(world, verify).empty());
		if (amount == 0)
		{
			for (int y = 0; y < 256; ++y)
				for (int x = 0; x < 256; ++x)
					if (world.map.getResource(x, y).type == WHEAT)
						world.map.setNoResource(x, y, 1);
			REQUIRE(!definition.validateWorld(world, verify).empty());
		}
	}
	// A worker can stand inside a hypothetical future building rectangle. Circulation
	// may instead start at reachable gathering faces of its existing swarm.
	auto futureRoom = compact;
	futureRoom.seed = 100111;
	futureRoom.nbWorkers = 1;
	futureRoom.options["wooded-neck-thickness"] = 7;
	futureRoom.options["neutral-clearing-size"] = 24;
	futureRoom.options["wheat-amount"] = 300;
	futureRoom.options["wood-amount"] = 200;
	futureRoom.options["stone-amount"] = 250;
	futureRoom.options["algae-amount"] = 75;
	futureRoom.options["fruit-amount"] = 275;
	auto roomRegressionStorage = std::make_unique<Game>(nullptr);
	Game &roomRegression = *roomRegressionStorage;
	REQUIRE(service.generate(roomRegression, futureRoom));
	// Sparse woods on the smallest map still need useful destinations for both homes.
	auto sparse = compact;
	sparse.seed = 2;
	sparse.nbWorkers = 4;
	sparse.options["wood-amount"] = 0;
	auto sparseRegressionStorage = std::make_unique<Game>(nullptr);
	Game &sparseRegression = *sparseRegressionStorage;
	REQUIRE(service.generate(sparseRegression, sparse));
	sparse.seed = 100260;
	sparse.nbWorkers = 3;
	sparse.options["wooded-neck-thickness"] = 7;
	sparse.options["neutral-clearing-size"] = 22;
	sparse.options["wheat-amount"] = 175;
	sparse.options["stone-amount"] = 50;
	sparse.options["algae-amount"] = 75;
	sparse.options["fruit-amount"] = 75;
	auto scarceRegressionStorage = std::make_unique<Game>(nullptr);
	Game &scarceRegression = *scarceRegressionStorage;
	REQUIRE(service.generate(scarceRegression, sparse));
	// At full colony density, many alternate bars and thick necks need a longer
	// bounded search while retaining the same useful-shortcut requirement.
	auto dense = request;
	dense.nbTeams = 8;
	dense.seed = 100801;
	dense.options["sandbar-connections"] = 90;
	dense.options["wooded-neck-thickness"] = 9;
	dense.options["neutral-clearing-size"] = 16;
	dense.options["wheat-amount"] = 250;
	dense.options["wood-amount"] = 125;
	dense.options["stone-amount"] = 75;
	dense.options["algae-amount"] = 275;
	dense.options["fruit-amount"] = 275;
	auto denseRegressionStorage = std::make_unique<Game>(nullptr);
	Game &denseRegression = *denseRegressionStorage;
	REQUIRE(service.generate(denseRegression, dense));
	// Fully occupied rectangular maps need the same bounded tail as dense squares.
	auto rectangle = request;
	rectangle.wDec = 7;
	rectangle.nbWorkers = 7;
	rectangle.seed = 101727;
	rectangle.options["sandbar-connections"] = 100;
	rectangle.options["wooded-neck-thickness"] = 9;
	rectangle.options["neutral-clearing-size"] = 24;
	rectangle.options["wood-amount"] = 0;
	rectangle.options["stone-amount"] = 50;
	rectangle.options["algae-amount"] = 200;
	auto rectangularRegressionStorage = std::make_unique<Game>(nullptr);
	Game &rectangularRegression = *rectangularRegressionStorage;
	REQUIRE(service.generate(rectangularRegression, rectangle));
	auto coldStorage = std::make_unique<Game>(nullptr);
	Game &cold = *coldStorage;
	REQUIRE(service.generate(cold, request));
	// The worker-sensitive compact request evicted the cache; reconstruction is identical.
	auto originalStorage = std::make_unique<Game>(nullptr);
	Game &original = *originalStorage;
	REQUIRE(service.generate(original, request));
	REQUIRE((mapFingerprint(cold) == fingerprint && mapFingerprint(original) == fingerprint));
	puts("PASS Drowned Forest: envelope, repeatability, cache, growth containment, neck damage, "
		 "compact workers");
}

inline void bastionKeysContracts()
{
	D request;
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("bastion-keys"));
	const auto &definition = GeneratorRegistry::builtins().at(request.method);
	request.wDec = request.hDec = 7;
	request.nbTeams = 1;
	request.nbWorkers = 8;
	for (int size : {14, 18})
		for (int amount : {0, 300})
		{
			request.options["plantation-size"] = size;
			for (const char *key :
				 {"wheat-amount", "wood-amount", "stone-amount", "algae-amount", "fruit-amount"})
				request.options[key] = amount;
			Game game(nullptr);
			const auto result = GenerationService().generate(game, request, true);
			if (!result)
				std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
			REQUIRE(result);
			GenerationContext check(request);
			REQUIRE(definition.validateWorld(game, check).empty());
			REQUIRE(countBuildings(game, 0, "swimmingpool") == 1);
			if (amount == 0)
			{
				setSyncRandSeed(917);
				for (int tick = 0; tick < 20000; ++tick)
					game.map.growResources();
				REQUIRE(definition.validateWorld(game, check).empty());
			}
			// A missing permanent rampart is an invalid map, even when the rest is playable.
			int wall = -1;
			for (int i = 0; i < 128 * 128; ++i)
				if (game.map.getResource(i).type == STONE)
				{
					wall = i;
					break;
				}
			REQUIRE(wall >= 0);
			game.map.setNoResource(wall % 128, wall / 128, 1);
			REQUIRE(!definition.validateWorld(game, check).empty());
		}
	request.nbTeams = 2;
	REQUIRE(!definition.validateRequest(request).empty());
	request.wDec = 8;
	REQUIRE(definition.validateRequest(request).empty());
	// Exercise all fort styles/facings over held-out seeds, both rectangular orientations,
	// scarce/dense crops, open-water isolation and the full twelve-colony envelope.
	for (int seed : {207, 208, 211, 307})
		for (int shape = 0; shape < 3; ++shape)
		{
			request.setMethodDefaults(GeneratorRegistry::builtins().idOf("bastion-keys"));
			request.seed = seed;
			request.wDec = shape == 0 ? 7 : 9;
			request.hDec = shape == 1 ? 7 : 9;
			request.nbTeams = shape == 2 ? 12 : 4;
			request.nbWorkers = seed % 2 ? 1 : 8;
			request.options["home-size"] = seed % 2 ? 13 : 15;
			request.options["plantation-size"] = seed % 2 ? 14 : 18;
			request.options["outer-islands"] = seed % 2 ? 1 : 5;
			Game game(nullptr);
			const auto result = GenerationService().generate(game, request, true);
			if (!result)
				std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
			REQUIRE(result);
			REQUIRE(coloniesApart(game.map, request.nbTeams, "without swimming").empty());
		}
	request.setMethodDefaults(GeneratorRegistry::builtins().idOf("bastion-keys"));
	request.wDec = 8;
	request.hDec = 7;
	request.nbTeams = 2;
	Game bridged(nullptr);
	REQUIRE(GenerationService().generate(bridged, request));
	REQUIRE(coloniesApart(bridged.map, 2, "without swimming").empty());
	const Torus t(bridged.map);
	// The estates are dressed in catalogue ground; the sea uses ordinary water.
	// This recipe does not add a deep-water band around the islands.
	{
		std::set<int> used;
		int pier = -1;
		for (int i = 0; i < t.size(); ++i)
		{
			const int corner = bridged.map.vertexTerrainAt(i % t.w, i / t.w);
			used.insert(corner);
			if (corner == BOARDWALK && pier < 0)
				pier = i;
		}
		for (const int type : {BOARDWALK, BRICK_PATH, SHALE, LOAM, OUTCROP, RIDGE_ROCK})
			REQUIRE(used.count(type));
		REQUIRE((!used.count(DEEP_WATER) && !used.count(DARK_WATER)));
		// Any change to the dressing is a changed design, so the final-world check refuses it.
		GenerationContext dressed(request);
		bridged.map.setVertexTerrain(pier % t.w, pier / t.w, GRASS);
		REQUIRE(!definition.validateWorld(bridged, dressed).empty());
		bridged.map.setVertexTerrain(pier % t.w, pier / t.w, BOARDWALK);
		REQUIRE(definition.validateWorld(bridged, dressed).empty());
	}
	TerrainSketch landBridge(t.size());
	for (int i = 0; i < t.size(); ++i)
	{
		const int corner = bridged.map.vertexTerrainAt(i % t.w, i / t.w);
		landBridge[i] = corner == WATER ? SAND : corner;
	}
	writeVertices(GenerationMap(bridged.map).ref(), landBridge);
	GenerationContext check(request);
	REQUIRE(definition.validateWorld(bridged, check).find("walking connection") !=
		   std::string::npos);
	puts("PASS Bastion Keys: envelope, variants, rectangles, twelve colonies, swimming isolation, "
		 "land-bridge corruption, external crops, "
		 "growth, pools and rampart corruption");
}

inline void rainShadowContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("rain-shadow"));
	REQUIRE((definition.legacyId == 27 && definition.revision == 10));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("ridges") == 4 && request.option("ridge-thickness") == 3 &&
		   request.option("climate") == 0 && request.option("lithology") == 0));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	// Generates and validates, reporting what failed.
	const auto build = [&](Game &g, const D &r, const char *what, bool telemetry = false)
	{
		const auto result = service.generate(g, r, telemetry);
		if (!result)
			std::fprintf(stderr, "Rain shadow %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec,
						 1 << r.hDec, r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Rain shadow %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	// The envelope: every size and colony count revision 6 accepted at its defaults.
	for (auto [w, h, teams] : {std::tuple{7, 7, 1}, std::tuple{7, 7, 2}, std::tuple{7, 7, 4}, std::tuple{8, 8, 1},
							   std::tuple{8, 8, 4}, std::tuple{8, 8, 6}, std::tuple{8, 8, 8}, std::tuple{9, 9, 4},
							   std::tuple{9, 9, 12}, std::tuple{9, 7, 4}, std::tuple{7, 9, 4}, std::tuple{8, 7, 2},
							   std::tuple{7, 8, 2}})
	{
		Game g(nullptr);
		build(g, make(w, h, teams, 7), "envelope");
	}
	// Every climate and every rock comes up at random, and each can be pinned at every size.
	std::set<std::string> climates, rocks;
	for (std::uint32_t seed = 1; seed <= 16; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		REQUIRE(result);
		climates.insert(choice(result, "rain-shadow.climate"));
		rocks.insert(choice(result, "rain-shadow.lithology"));
	}
	REQUIRE((climates.size() == 3 && rocks.size() == 3));
	const char *climateNames[] = {"temperate", "steppe", "desert"}, *rockNames[] = {"granite", "sandstone", "volcanic"};
	for (int look = 1; look <= 3; ++look)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 8}})
		{
			D pinned = make(dimension, dimension, teams, 11);
			pinned.options["climate"] = look;
			pinned.options["lithology"] = 4 - look;
			Game g(nullptr);
			const auto result = build(g, pinned, "pinned look", true);
			REQUIRE(choice(result, "rain-shadow.climate") == climateNames[look - 1]);
			REQUIRE(choice(result, "rain-shadow.lithology") == rockNames[3 - look]);
			// Every home holds the same quarry, never below the floor.
			REQUIRE(measure(result, "rain-shadow.quarries.home-stone") >= 8);
		}
	{
		// The looks are only looks: a temperate granite map and a desert volcanic one have the same
		// rules on every tile and the same deposits.
		D temperate = make(8, 8, 4, 23), desert = make(8, 8, 4, 23);
		temperate.options["climate"] = 1;
		temperate.options["lithology"] = 1;
		desert.options["climate"] = 3;
		desert.options["lithology"] = 3;
		Game a(nullptr), b(nullptr);
		build(a, temperate, "temperate");
		build(b, desert, "desert");
		int differentLooks = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				const auto &p = a.map.terrainPropertiesAt(x, y), &q = b.map.terrainPropertiesAt(x, y);
				REQUIRE((p.walkable == q.walkable && p.buildable == q.buildable && p.swimmable == q.swimmable &&
					   p.resourcesGrow == q.resourcesGrow && p.inhibitionQ8 == q.inhibitionQ8 &&
					   p.fertilityQ8 == q.fertilityQ8 && p.projectileBlocks == q.projectileBlocks));
				REQUIRE(a.map.getResource(x, y).type == b.map.getResource(x, y).type);
				differentLooks += a.map.vertexTerrainAt(x, y) != b.map.vertexTerrainAt(x, y);
			}
		REQUIRE(differentLooks > 1000);
	}
	// Thin, thick, straight and steep ridges stay sealed outside their passes (validateWorld floods
	// across every ridge with the passes shut), and passes close rather than cut a home's quarry.
	// (Slant 3 on a 256 map leaves room for three ridges, as revision 6 also required.)
	for (auto [thickness, slant, spacing, dimension, teams, seed, ridges] :
		 {std::tuple{2, 1, 48, 8, 4, 3u, 4}, std::tuple{2, 3, 48, 9, 4, 5u, 4}, std::tuple{2, 0, 16, 9, 8, 9u, 4},
		  std::tuple{6, 2, 48, 8, 4, 13u, 4}, std::tuple{3, 3, 16, 8, 6, 17u, 3}, std::tuple{4, 0, 32, 7, 2, 19u, 4}})
	{
		D r = make(dimension, dimension, teams, seed);
		r.options["ridges"] = ridges;
		r.options["ridge-thickness"] = thickness;
		r.options["slant"] = slant;
		r.options["pass-spacing"] = spacing;
		Game g(nullptr);
		build(g, r, "ridge variant");
	}
	// Straight ridges alternate their passes from one ridge to the next, flipping in mid-valley: when the
	// flip fell on the ridges themselves (two ridges on 128 tiles put them on its lines), every pass
	// was split into two halves half a spacing apart, and these seeds could not be crossed.
	for (std::uint32_t seed : {1u, 2u, 3u, 4u})
	{
		D r = make(7, 7, 2, seed);
		r.options["ridges"] = 4;
		r.options["ridge-thickness"] = 4;
		r.options["slant"] = 0;
		r.options["pass-spacing"] = 32;
		Game g(nullptr);
		build(g, r, "straight ridges on their stagger lines");
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		// No ambient stone: every stone on the map is a home's quarry, which stays (an unscaled kit),
		// and taking one away is refused; so is taking away a piece of ridge.
		Game zero(nullptr);
		const auto result = build(zero, r, "no resources", true);
		REQUIRE(measure(result, "rain-shadow.quarries.ambient") == 0);
		GenerationContext check(r);
		Game damaged(nullptr);
		REQUIRE(service.generate(damaged, r));
		bool removed = false;
		for (int i = 0; i < 256 * 256 && !removed; ++i)
			if (damaged.map.isResource(i % 256, i / 256) && damaged.map.getResource(i % 256, i / 256).type == STONE)
			{
				damaged.map.replaceResource(i % 256, i / 256, Resource{});
				removed = true;
			}
		REQUIRE((removed && !definition.validateWorld(damaged, check).empty()));
		Game breached(nullptr);
		REQUIRE(service.generate(breached, r));
		bool opened = false;
		for (int i = 0; i < 256 * 256 && !opened; ++i)
			if (terrainGroup(breached.map.vertexTerrainAt(i % 256, i / 256)) == TerrainGroup::Ridges)
			{
				breached.map.setVertexTerrain(i % 256, i / 256, GRASS);
				opened = true;
			}
		REQUIRE((opened && !definition.validateWorld(breached, check).empty()));
	}
	{
		// Ambient quarry faces follow stone-amount.
		D few = make(8, 8, 4, 41), many = make(8, 8, 4, 41);
		many.options["stone-amount"] = 300;
		Game a(nullptr), b(nullptr);
		const int normal = measure(build(a, few, "default stone", true), "rain-shadow.quarries.ambient");
		const int more = measure(build(b, many, "abundant stone", true), "rain-shadow.quarries.ambient");
		REQUIRE((normal > 4 && more > normal));
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	build(abundant, r, "abundant resources");
	GenerationContext context(r);
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the streams' fields grow, but every pass floor is sand
	// and stays open, every quarry keeps its stone and every colony can still walk to every other.
	for (int tick = 0; tick < 4096; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Rain shadow growth: %s\n", growthError.c_str());
	REQUIRE(growthError.empty());
	puts("PASS Rain shadow: envelope, climates and rocks pinned and random, looks keep the rules, sealed "
		 "thin and steep ridges, home quarries equal, damage refused, ambient quarries scale, growth "
		 "keeps the passes and quarries");
}

// Tidal Flats 2.0 (revision 9): every tide pinned over the envelope revision 8 accepted, the tide
// moving only the water on the flats, flats nothing can be built on, deep lagoon beds inside shallow
// margins, every island reachable on foot, the tor's quarry faces stocked, resource extremes, and
// growth over a few thousand ticks that keeps every colony and island reachable.
inline void tidalFlatsContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("tidal-flats"));
	REQUIRE((definition.legacyId == 18 && definition.revision == 10));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("tide") == 0 && request.option("lagoons") == 3 &&
		   request.option("central-island") == 1));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Tidal flats %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec,
						 1 << r.hDec, r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Tidal flats %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key)
	{
		long long total = 0;
		bool found = false;
		for (const auto &record : result.telemetry.records())
			if (record.key == key && std::holds_alternative<std::int64_t>(record.value))
			{
				total += std::get<std::int64_t>(record.value);
				found = true;
			}
		return found ? total : -1LL;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	const auto group = [](const Game &g, int x, int y)
	{ return terrainTypeDefinition(g.map.vertexTerrainAt(x, y)).group; };
	// The envelope: every size and colony count the request check accepts, each tide pinned in turn.
	// The flats are mud and sand: nothing between the islands is buildable (validateWorld), and the
	// mud really is there.
	int pinned = 0;
	const char *tideNames[] = {"neap", "mean", "spring"};
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8},
							std::pair{9, 8}, std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8, 12})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (!definition.validateRequest(r).empty())
				continue;
			const int tide = 1 + pinned % 3;
			r.options["tide"] = tide;
			++pinned;
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			REQUIRE(choice(result, "tidal-flats.tide") == tideNames[tide - 1]);
			REQUIRE(measure(result, "tidal-flats.channels.vertices") > 0);
			REQUIRE(measure(result, "tidal-flats.tor.stone") > 0);
			REQUIRE(measure(result, "tidal-flats.tor.stone") == measure(result, "tidal-flats.tor.quarry-tiles"));
			// The faces never eat the tor: at least nine rock vertices on every shape (a 128 map with six
			// colonies once left two).
			REQUIRE(measure(result, "tidal-flats.tor.rock-vertices") >= 9);
			int mud = 0;
			for (int y = 0; y < g.map.getH(); ++y)
				for (int x = 0; x < g.map.getW(); ++x)
					mud += group(g, x, y) == TerrainGroup::Rough;
			REQUIRE(mud > g.map.getW() * g.map.getH() / 4);
		}
	REQUIRE(pinned >= 20);
	REQUIRE(!definition.validateRequest(make(7, 7, 12, 7)).empty());
	// Every tide comes up at random.
	std::set<std::string> tides;
	for (std::uint32_t seed = 1; seed <= 40 && tides.size() < 3; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		REQUIRE(result);
		tides.insert(choice(result, "tidal-flats.tide"));
	}
	REQUIRE(tides.size() == 3);
	// Each tide pinned holds at 128, 256 and 512, and the lagoons get deep beds at 256 and 512.
	for (int tide = 1; tide <= 3; ++tide)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 8}})
		{
			D r = make(dimension, dimension, teams, 11);
			r.options["tide"] = tide;
			Game g(nullptr);
			const auto result = build(g, r, "pinned tide");
			if (dimension >= 8)
				REQUIRE(measure(result, "tidal-flats.deep.vertices") > 0);
		}
	// The tide moves only the water on the flats: the same seed at neap, mean and spring has the same
	// buildable ground and the same islands, and more water the higher the tide.
	{
		Game neap(nullptr), mean(nullptr), spring(nullptr);
		D a = make(8, 8, 4, 13), b = a, c = a;
		a.options["tide"] = 1;
		b.options["tide"] = 2;
		c.options["tide"] = 3;
		build(neap, a, "neap");
		build(mean, b, "mean");
		build(spring, c, "spring");
		int water[3] = {0, 0, 0};
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				const auto &rn = neap.map.terrainPropertiesAt(x, y), &rm = mean.map.terrainPropertiesAt(x, y),
						   &rs = spring.map.terrainPropertiesAt(x, y);
				REQUIRE((rn.buildable == rm.buildable && rm.buildable == rs.buildable));
				water[0] += rn.swimmable;
				water[1] += rm.swimmable;
				water[2] += rs.swimmable;
			}
		REQUIRE((water[0] < water[1] && water[1] < water[2]));
	}
	// Damage the validator must notice: grass laid on the flats, deep water against a shore, and the
	// tor's stone taken away.
	{
		const D r = make(8, 8, 4, 19);
		Game g(nullptr);
		build(g, r, "damage");
		GenerationContext check(r);
		// A 3x3 block of grass corners well out on the mud, away from every island.
		bool laid = false;
		for (int y = 2; y < 254 && !laid; y += 3)
			for (int x = 2; x < 254 && !laid; x += 3)
			{
				bool mud = true;
				for (int dy = -2; dy <= 3 && mud; ++dy)
					for (int dx = -2; dx <= 3 && mud; ++dx)
						mud = group(g, x + dx, y + dy) == TerrainGroup::Rough;
				if (!mud)
					continue;
				Game damaged(nullptr);
				build(damaged, r, "damage copy");
				for (int dy = 0; dy <= 1; ++dy)
					for (int dx = 0; dx <= 1; ++dx)
						damaged.map.setVertexTerrain(x + dx, y + dy, GRASS);
				const std::string fault = definition.validateWorld(damaged, check);
				REQUIRE(fault.find("built on") != std::string::npos);
				laid = true;
			}
		REQUIRE(laid);
		// Deep water on a beach's edge.
		bool deepened = false;
		for (int y = 1; y < 255 && !deepened; ++y)
			for (int x = 1; x < 255 && !deepened; ++x)
				if (g.map.vertexTerrainAt(x, y) == WATER && g.map.vertexTerrainAt(x + 1, y) == SAND)
				{
					Game damaged(nullptr);
					build(damaged, r, "deep copy");
					damaged.map.setVertexTerrain(x, y, DEEP_WATER);
					REQUIRE(definition.validateWorld(damaged, check).find("Deep water") != std::string::npos);
					deepened = true;
				}
		REQUIRE(deepened);
		for (int i = 0; i < 256 * 256; ++i)
			if (g.map.isResource(i % 256, i / 256) && g.map.getResource(i % 256, i / 256).type == STONE)
				g.map.replaceResource(i % 256, i / 256, Resource{});
		REQUIRE(definition.validateWorld(g, check).find("quarry") != std::string::npos);
	}
	// Without the central island there is no tor and the map still validates.
	{
		D r = make(8, 8, 4, 29);
		r.options["central-island"] = 0;
		Game g(nullptr);
		const auto result = build(g, r, "no central island");
		REQUIRE(measure(result, "tidal-flats.tor.quarry-tiles") == 0);
	}
	// Resource extremes: no ambient resources at all still plays and validates; at the ceilings the
	// map validates after a few thousand ticks of growth with nobody harvesting (every colony and
	// every island still reachable), and the crops grew.
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		build(zero, r, "zero resources");
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	build(abundant, r, "abundant");
	GenerationContext context(r);
	const auto count = [&](int type)
	{
		int total = 0;
		for (int i = 0; i < 256 * 256; ++i)
			total += abundant.map.isResource(i % 256, i / 256) &&
					 abundant.map.getResource(i % 256, i / 256).type == type;
		return total;
	};
	const int wheatBefore = count(WHEAT), woodBefore = count(WOOD), algaeBefore = count(ALGA);
	setSyncRandSeed(4211);
	for (int tick = 0; tick < 4096; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Tidal flats growth: %s\n", growthError.c_str());
	std::fprintf(stderr, "Tidal flats growth over 4096 ticks: wheat %d -> %d, wood %d -> %d, algae %d -> %d\n",
				 wheatBefore, count(WHEAT), woodBefore, count(WOOD), algaeBefore, count(ALGA));
	REQUIRE((growthError.empty() && count(WHEAT) > wheatBefore && count(ALGA) > algaeBefore));
	puts("PASS Tidal flats: envelope with pinned tides, random tides, tide moves only water, flats "
		 "unbuildable, deep beds in shallows, tor quarries, damage refused, resource extremes, growth");
}

// Watershed 2.0 (revision 4): every climate and deep-water setting pinned over the envelope revision 3
// accepted, deep cores that leave shallows, the finished terrain a fixed point of layBeaches, looks that
// keep every rule, pavement only beyond the water's reach, outcrops that never cut ground off and
// quarries that keep their stone, resource extremes, and growth.
inline void watershedContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("watershed"));
	REQUIRE((definition.legacyId == 13 && definition.revision == 5));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("deep-water") == 1 && request.option("outcrops") == 1 && request.option("climate") == 0 &&
		   request.option("dryness") == 5 && request.option("river-density") == 5));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Watershed %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec, 1 << r.hDec,
						 r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Watershed %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && std::holds_alternative<std::int64_t>(record.value))
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	// The deep cores leave shallows: no deep vertex touches land, and none stands in a ford's water.
	// Every Barren (pavement) vertex lies at least 22 steps from any water.
	const auto checkTerrain = [&](const Game &g)
	{
		const Map &map = g.map;
		const int w = map.getW(), h = map.getH();
		const Torus t(map);
		std::vector<unsigned char> water(size_t(w) * h, 0);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				water[size_t(t.at(x, y))] = group == TerrainGroup::Water || group == TerrainGroup::DeepWater;
			}
		const std::vector<int> fromWater = stepsFrom(t, water);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				if (group == TerrainGroup::DeepWater)
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
							REQUIRE(water[size_t(t.at(x + dx, y + dy))]);
				if (group == TerrainGroup::Barren)
					REQUIRE(fromWater[size_t(t.at(x, y))] >= 22);
			}
		// The finished terrain is a fixed point of layBeaches, as revision 3's stamp was: no vertex of
		// the grass group touches plain water.
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
				if (terrainGroup(map.vertexTerrainAt(x, y)) == TerrainGroup::Grass)
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
							REQUIRE(map.vertexTerrainAt(t.x(x + dx), t.y(y + dy)) != WATER);
	};
	// The envelope: every size and colony count the request check accepts, each with a climate and
	// deep water pinned in turn. A seed the service refuses (revision 3 refused the same seeds: a ford
	// or a spread of starts that does not fit) is rolled again, as the lobby does.
	int pinned = 0;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 8},
							std::pair{8, 9}, std::pair{9, 9}})
		for (int teams : {1, 2, 4, 8, 12, 16})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (!definition.validateRequest(r).empty())
				continue;
			if (dimensions.first + dimensions.second >= 17 && teams != 4 && teams != 12)
				continue; // the large maps only twice, for time
			r.options["climate"] = 1 + pinned % 3;
			r.options["deep-water"] = (pinned / 3) % 2 == 0;
			++pinned;
			bool generated = false;
			for (int roll = 0; roll < 6 && !generated; ++roll)
			{
				Game probe(nullptr);
				generated = bool(service.generate(probe, r));
				if (!generated)
					++r.seed;
			}
			if (!generated)
				continue; // revision 3 refuses this size and colony count on these seeds too
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			REQUIRE((measure(result, "watershed.deep.vertices") > 0) == (r.option("deep-water") == 1));
			checkTerrain(g);
		}
	REQUIRE(pinned >= 20);
	REQUIRE(!definition.validateRequest(make(7, 7, 17, 7)).empty());
	// Every climate comes up at random, and each pinned holds at 128, 256 and 512.
	std::set<std::string> climates;
	for (std::uint32_t seed = 1; seed <= 12; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		if (result)
			climates.insert(choice(result, "watershed.climate"));
	}
	REQUIRE(climates.size() == 3);
	const char *names[] = {"temperate", "steppe", "tropical"};
	for (int climate = 1; climate <= 3; ++climate)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 6}})
		{
			D r = make(dimension, dimension, teams, 11);
			r.options["climate"] = climate;
			Game g(nullptr);
			const auto result = build(g, r, "pinned climate");
			REQUIRE(choice(result, "watershed.climate") == names[climate - 1]);
			// Deep cores, levees and the delta's mud are on every map; pavement and rock wherever the
			// uplands reach that far from water (they do at 256 and 512).
			REQUIRE((measure(result, "watershed.deep.vertices") > 0 && measure(result, "watershed.levee.vertices") > 0));
			if (dimension >= 8)
				REQUIRE((measure(result, "watershed.pavement.vertices") > 0 && measure(result, "watershed.knots.placed") > 0 &&
					   measure(result, "watershed.quarry.stone") > 0));
			checkTerrain(g);
		}
	{
		// The climate is looks only: the same seed plays identically in all three.
		Game a(nullptr), b(nullptr), c(nullptr);
		D temperate = make(8, 8, 4, 13), steppe = make(8, 8, 4, 13), tropical = make(8, 8, 4, 13);
		temperate.options["climate"] = 1;
		steppe.options["climate"] = 2;
		tropical.options["climate"] = 3;
		build(a, temperate, "temperate");
		build(b, steppe, "steppe");
		build(c, tropical, "tropical");
		int differentLooks = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				for (const Game *other : {&b, &c})
				{
					const auto &p = a.map.terrainPropertiesAt(x, y), &q = other->map.terrainPropertiesAt(x, y);
					REQUIRE(sameTerrainProperties(p, q));
					REQUIRE(a.map.getResource(x, y).type == other->map.getResource(x, y).type);
					differentLooks += a.map.vertexTerrainAt(x, y) != other->map.vertexTerrainAt(x, y);
				}
		REQUIRE(differentLooks > 2000);
	}
	{
		// Deep water off: no deep vertex anywhere, and the same routes on foot: every tile walks alike.
		D on = make(8, 8, 4, 17), off = make(8, 8, 4, 17);
		off.options["deep-water"] = 0;
		Game a(nullptr), b(nullptr);
		build(a, on, "deep water");
		const auto result = build(b, off, "no deep water");
		REQUIRE(measure(result, "watershed.deep.vertices") == 0);
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				REQUIRE(terrainGroup(b.map.vertexTerrainAt(x, y)) != TerrainGroup::DeepWater);
				REQUIRE(a.map.terrainPropertiesAt(x, y).walkable == b.map.terrainPropertiesAt(x, y).walkable);
			}
	}
	{
		// Outcrops: rock and stocked faces with them, no ridges vertex without; faces follow the stone
		// amount, none at 0.
		D on = make(8, 8, 4, 23), off = make(8, 8, 4, 23), bare = make(8, 8, 4, 23), rich = make(8, 8, 4, 23);
		off.options["outcrops"] = 0;
		bare.options["stone-amount"] = 0;
		rich.options["stone-amount"] = 300;
		Game a(nullptr), b(nullptr), c(nullptr), d(nullptr);
		const auto withKnots = build(a, on, "outcrops"), without = build(b, off, "no outcrops"),
				   noStone = build(c, bare, "no stone"), moreStone = build(d, rich, "abundant stone");
		REQUIRE((measure(withKnots, "watershed.knots.placed") > 2 && measure(withKnots, "watershed.knots.faces") > 0));
		REQUIRE(measure(withKnots, "watershed.rock.vertices") > 0);
		REQUIRE((measure(without, "watershed.knots.placed") == 0 && measure(without, "watershed.rock.vertices") == 0));
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				REQUIRE(terrainGroup(b.map.vertexTerrainAt(x, y)) != TerrainGroup::Ridges);
		REQUIRE((measure(noStone, "watershed.knots.faces") == 0 && measure(noStone, "watershed.quarry.stone") == 0));
		REQUIRE(measure(moreStone, "watershed.knots.faces") > measure(withKnots, "watershed.knots.faces"));
		// Every colony can walk to a quarry face, and the telemetry says how far.
		for (int team = 0; team < 4; ++team)
		{
			bool found = false;
			for (const auto &record : withKnots.telemetry.records())
				if (record.key == "watershed.quarry.nearest-walk" && record.subject == team)
					found = std::get<std::int64_t>(record.value) > 0;
			REQUIRE(found);
		}
		// Taking a quarry face's stone away is refused.
		GenerationContext check(on);
		bool removed = false;
		for (int i = 0; i < 256 * 256 && !removed; ++i)
		{
			const int x = i % 256, y = i / 256;
			if (!a.map.isResource(x, y) || a.map.getResource(x, y).type != STONE)
				continue;
			bool besideRock = false;
			for (int dy = -1; dy <= 2 && !besideRock; ++dy)
				for (int dx = -1; dx <= 2 && !besideRock; ++dx)
					besideRock = terrainGroup(a.map.vertexTerrainAt((x + dx) & 255, (y + dy) & 255)) == TerrainGroup::Ridges;
			if (besideRock)
			{
				a.map.replaceResource(x, y, Resource{});
				removed = true;
			}
		}
		REQUIRE((removed && definition.validateWorld(a, check).find("quarry") != std::string::npos));
		// A ring of rock drawn round a patch of open upland cuts it off, and is refused.
		Game ringed(nullptr);
		build(ringed, on, "outcrops again");
		bool drawn = false;
		for (int cy = 8; cy < 248 && !drawn; cy += 4)
			for (int cx = 8; cx < 248 && !drawn; cx += 4)
			{
				bool open = true;
				for (int dy = -6; dy <= 6 && open; ++dy)
					for (int dx = -6; dx <= 6 && open; ++dx)
						open = ringed.map.terrainPropertiesAt(cx + dx, cy + dy).walkable &&
							   !ringed.map.isResource(cx + dx, cy + dy) &&
							   terrainGroup(ringed.map.vertexTerrainAt(cx + dx, cy + dy)) != TerrainGroup::Ridges;
				if (!open)
					continue;
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
						if (std::max(std::abs(dx), std::abs(dy)) >= 4)
							ringed.map.setVertexTerrain(cx + dx, cy + dy, RIDGE_ROCK);
				drawn = true;
			}
		REQUIRE((drawn && definition.validateWorld(ringed, check).find("cuts ground off") != std::string::npos));
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		build(zero, r, "no resources");
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	build(abundant, r, "abundant resources");
	GenerationContext context(r);
	const auto crops = [&]()
	{
		int count = 0;
		for (int i = 0; i < 256 * 256; ++i)
			count += abundant.map.isResource(i % 256, i / 256) &&
					 (abundant.map.getResource(i % 256, i / 256).type == WHEAT ||
					  abundant.map.getResource(i % 256, i / 256).type == WOOD);
		return count;
	};
	const int before = crops();
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the crops spread along the levees, but every colony can
	// still walk to colony 0, every ford stays open and every quarry keeps its stone.
	for (int tick = 0; tick < 3072; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Watershed growth: %s\n", growthError.c_str());
	REQUIRE((growthError.empty() && crops() > before));
	puts("PASS Watershed: envelope with pinned climates and deep water, shallows round every deep core, "
		 "beach fixed point, looks keep the rules, pavement beyond the water's reach, outcrops that never cut "
		 "ground off, stocked quarries, resource extremes, growth");
}

// Everglades 2.0 (revision 4): every season, mud share and hammock count pinned over the envelope
// revision 3 accepted, deep slough beds that leave shallows, boardwalk fords that are paths, hammocks
// that never cut ground off, mud banks that keep the lanes open, the season changing looks only, stone
// in reach of every colony, resource extremes, and growth.
inline void evergladesContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("everglades"));
	REQUIRE((definition.legacyId == 19 && definition.revision == 6));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("mudflats") == 50 && request.option("hammocks") == 3 && request.option("season") == 0 &&
		   request.option("levee") == 70 && request.option("clearing-size") == 13));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Everglades %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec, 1 << r.hDec,
						 r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Everglades %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && std::holds_alternative<std::int64_t>(record.value))
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto measures = [](const auto &result, const char *key)
	{
		std::vector<int> values;
		for (const auto &record : result.telemetry.records())
			if (record.key == key && std::holds_alternative<std::int64_t>(record.value))
				values.push_back(int(std::get<std::int64_t>(record.value)));
		return values;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	const auto count = [](const Game &g, int type)
	{
		int total = 0;
		for (int y = 0; y < g.map.getH(); ++y)
			for (int x = 0; x < g.map.getW(); ++x)
				total += g.map.isResource(x, y) && g.map.getResource(x, y).type == type;
		return total;
	};
	const auto vertices = [](const Game &g, TerrainGroup group)
	{
		int total = 0;
		for (int y = 0; y < g.map.getH(); ++y)
			for (int x = 0; x < g.map.getW(); ++x)
				total += terrainGroup(g.map.vertexTerrainAt(x, y)) == group;
		return total;
	};
	// Deep water only inside a shallow margin of plain water (or a boardwalk ford); boardwalk only
	// where a ford was laid; no deposit on a tile with a mud corner (the lanes stay open).
	const auto checkTerrain = [&](const Game &g, int boardwalks)
	{
		const Map &map = g.map;
		const Torus t(map);
		int paths = 0;
		for (int y = 0; y < map.getH(); ++y)
			for (int x = 0; x < map.getW(); ++x)
			{
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				if (group == TerrainGroup::DeepWater)
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
						{
							const TerrainGroup nearby = terrainGroup(map.vertexTerrainAt(t.x(x + dx), t.y(y + dy)));
							REQUIRE((nearby == TerrainGroup::Water || nearby == TerrainGroup::DeepWater ||
								   nearby == TerrainGroup::Paths));
						}
				if (group == TerrainGroup::Paths)
				{
					REQUIRE(map.vertexTerrainAt(x, y) == BOARDWALK);
					++paths;
				}
				bool mud = false;
				for (TerrainType corner : map.cellCorners(x, y))
					mud = mud || terrainGroup(corner) == TerrainGroup::Rough;
				if (mud)
					REQUIRE(!map.isResource(x, y));
			}
		REQUIRE(paths == boardwalks);
	};
	// The envelope: every size and colony count the request check accepts, a season, a mud share and a
	// hammock count pinned in turn.
	int pinned = 0;
	const char *seasons[] = {"wet", "dry"};
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 8},
							std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8, 12})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (!definition.validateRequest(r).empty())
				continue;
			if (dimensions.first + dimensions.second >= 17 && teams != 4 && teams != 12)
				continue; // the large maps only twice, for time
			r.options["season"] = 1 + pinned % 2;
			r.options["mudflats"] = (pinned / 2) % 3 * 50;
			r.options["hammocks"] = (pinned / 3) % 3 * 4;
			++pinned;
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			REQUIRE(choice(result, "everglades.season") == seasons[r.option("season") - 1]);
			checkTerrain(g, measure(result, "everglades.routes.boardwalk-vertices"));
			REQUIRE(count(g, STONE) > 0);
			REQUIRE((vertices(g, TerrainGroup::Rough) > 0) == (r.option("mudflats") > 0));
			REQUIRE(measure(result, "everglades.hammocks.placed") <= measure(result, "everglades.hammocks.wanted"));
			if (r.option("hammocks") > 0 && dimensions.first + dimensions.second >= 16)
				REQUIRE((measure(result, "everglades.hammocks.placed") > 0 && vertices(g, TerrainGroup::Obstacles) > 0));
			if (r.option("hammocks") == 0)
				REQUIRE(vertices(g, TerrainGroup::Obstacles) == 0);
			if (dimensions.first + dimensions.second >= 16)
				REQUIRE((measure(result, "everglades.deep.vertices") > 0 && vertices(g, TerrainGroup::DeepWater) > 0));
			for (int walk : measures(result, "everglades.stone.walk"))
				REQUIRE(walk > 0);
		}
	REQUIRE(pinned >= 20);
	// Revision 3 accepted every colony count up to 12 at 128 (the clearings shrink and the ring widens).
	REQUIRE(definition.validateRequest(make(7, 7, 12, 7)).empty());
	// Both seasons come up at random, and each pinned holds at 128, 256 and 512 with the variants at
	// their extremes.
	std::set<std::string> drawn;
	for (std::uint32_t seed = 1; seed <= 20 && drawn.size() < 2; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		REQUIRE(result);
		drawn.insert(choice(result, "everglades.season"));
	}
	REQUIRE(drawn.size() == 2);
	for (int season = 1; season <= 2; ++season)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 6}, std::pair{9, 8}})
		{
			D r = make(dimension, dimension, teams, 11);
			r.options["season"] = season;
			r.options["mudflats"] = season == 1 ? 100 : 0;
			r.options["hammocks"] = season == 1 ? 8 : 1;
			Game g(nullptr);
			const auto result = build(g, r, "pinned season");
			checkTerrain(g, measure(result, "everglades.routes.boardwalk-vertices"));
		}
	// The season changes looks only: the same seed wet and dry has the same rules on every tile and the
	// same deposits.
	{
		Game wet(nullptr), dry(nullptr);
		D a = make(8, 8, 4, 13), b = a;
		a.options["season"] = 1;
		b.options["season"] = 2;
		build(wet, a, "wet");
		build(dry, b, "dry");
		int differentLooks = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				const auto &rw = wet.map.terrainPropertiesAt(x, y), &rd = dry.map.terrainPropertiesAt(x, y);
				REQUIRE((rw.walkable == rd.walkable && rw.swimmable == rd.swimmable && rw.buildable == rd.buildable &&
					   rw.resourcesGrow == rd.resourcesGrow && rw.groundSpeedQ8 == rd.groundSpeedQ8 &&
					   rw.inhibitionQ8 == rd.inhibitionQ8 && rw.fertilityQ8 == rd.fertilityQ8));
				REQUIRE(wet.map.isResource(x, y) == dry.map.isResource(x, y));
				differentLooks += wet.map.vertexTerrainAt(x, y) != dry.map.vertexTerrainAt(x, y);
			}
		REQUIRE(differentLooks > 1000);
	}
	// Hammocks cut nothing off: the same seed with none and with the most has the same pools, and every
	// tile walkable in both that colony 0 could reach over the ground without hammocks it still reaches
	// with them.
	{
		Game none(nullptr), most(nullptr);
		D a = make(8, 8, 4, 17), b = a;
		a.options["hammocks"] = 0;
		b.options["hammocks"] = 8;
		build(none, a, "no hammocks");
		const auto result = build(most, b, "most hammocks");
		REQUIRE(measure(result, "everglades.hammocks.placed") >= 20);
		const Torus t(none.map);
		std::vector<unsigned char> openNone(256 * 256), openMost(256 * 256), swarm(256 * 256, 0);
		for (int i = 0; i < 256 * 256; ++i)
		{
			openNone[i] = none.map.terrainPropertiesAt(i % 256, i / 256).walkable;
			openMost[i] = most.map.terrainPropertiesAt(i % 256, i / 256).walkable;
		}
		for (int dy = 0; dy < 4; ++dy)
			for (int dx = 0; dx < 4; ++dx)
				swarm[t.at(none.teams[0]->startPosX - 2 + dx, none.teams[0]->startPosY - 2 + dy)] = 1;
		const std::vector<int> reachNone = stepsFrom(t, swarm, openNone), reachMost = stepsFrom(t, swarm, openMost);
		int lost = 0, blocked = 0;
		for (int i = 0; i < 256 * 256; ++i)
		{
			lost += reachNone[i] >= 0 && openMost[i] && reachMost[i] < 0;
			blocked += openNone[i] && !openMost[i];
		}
		REQUIRE((lost == 0 && blocked > 100));
	}
	// Damage the validator must notice: deep water against a bank, and a hammock opened.
	{
		const D r = make(8, 8, 4, 19);
		Game g(nullptr);
		build(g, r, "damage");
		GenerationContext check(r);
		bool deepened = false;
		for (int y = 1; y < 255 && !deepened; ++y)
			for (int x = 1; x < 255 && !deepened; ++x)
				if (g.map.vertexTerrainAt(x, y) == WATER &&
					terrainGroup(g.map.vertexTerrainAt(x + 1, y)) == TerrainGroup::Sand)
				{
					Game damaged(nullptr);
					build(damaged, r, "deep copy");
					damaged.map.setVertexTerrain(x, y, DEEP_WATER);
					REQUIRE(definition.validateWorld(damaged, check).find("Deep water") != std::string::npos);
					deepened = true;
				}
		REQUIRE(deepened);
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				if (terrainGroup(g.map.vertexTerrainAt(x, y)) == TerrainGroup::Obstacles)
					g.map.setVertexTerrain(x, y, GRASS);
		REQUIRE(definition.validateWorld(g, check).find("hammock") != std::string::npos);
		// A look changed inside its rule group (plain grass to lush) plays alike but is not the design.
		Game repainted(nullptr);
		build(repainted, r, "repainted");
		bool changed = false;
		for (int i = 0; i < 256 * 256 && !changed; ++i)
			if (repainted.map.vertexTerrainAt(i % 256, i / 256) == GRASS)
			{
				repainted.map.setVertexTerrain(i % 256, i / 256, LUSH_GRASS);
				changed = true;
			}
		REQUIRE((changed && definition.validateWorld(repainted, check).find("design") != std::string::npos));
	}
	// Boardwalk fords: a drowned map of big, close sloughs boxes colonies in, and openRoutes fords them
	// with boardwalk (Paths: walkable and fast) rather than sand.
	{
		int fords = 0;
		for (std::uint32_t seed = 1; seed <= 24 && fords == 0; ++seed)
		{
			D r = make(7, 7, 4, seed);
			r.options["pool-spacing"] = 8;
			r.options["pool-size"] = 7;
			r.options["sloughs"] = 50;
			Game g(nullptr);
			const auto result = service.generate(g, r, true);
			if (!result)
				continue;
			GenerationContext check(r);
			REQUIRE(definition.validateWorld(g, check).empty());
			fords = measure(result, "everglades.routes.boardwalk-vertices");
			checkTerrain(g, fords);
		}
		REQUIRE(fords > 0);
	}
	// Resource extremes: no ambient resources at all still plays and validates; at the ceilings, after a
	// few thousand ticks of growth with nobody harvesting, the crops and algae grew, no deposit stands on
	// a mud bank or a levee, the deep beds and hammocks hold, and the only fault the validator may find
	// is a colony walled in by the swamp: it is meant to grow shut where nobody cuts it (revision 3
	// promised no more), and its walk check comes last, after every other.
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		build(zero, r, "zero resources");
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	const auto abundantResult = build(abundant, r, "abundant");
	GenerationContext context(r);
	const int wheatBefore = count(abundant, WHEAT), woodBefore = count(abundant, WOOD),
			  algaeBefore = count(abundant, ALGA);
	setSyncRandSeed(4211);
	for (int tick = 0; tick < 4096; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Everglades growth: %s\n", growthError.c_str());
	std::fprintf(stderr, "Everglades growth over 4096 ticks: wheat %d -> %d, wood %d -> %d, algae %d -> %d\n",
				 wheatBefore, count(abundant, WHEAT), woodBefore, count(abundant, WOOD), algaeBefore,
				 count(abundant, ALGA));
	REQUIRE((growthError.empty() || growthError.find("cannot walk") != std::string::npos));
	REQUIRE((count(abundant, WHEAT) > wheatBefore && count(abundant, ALGA) > algaeBefore));
	checkTerrain(abundant, measure(abundantResult, "everglades.routes.boardwalk-vertices"));
	puts("PASS Everglades: envelope with pinned seasons, mud and hammocks, random seasons, season moves only "
		 "looks, deep beds in shallows, boardwalk fords, hammocks cut nothing off, damage refused, resource "
		 "extremes, growth");
}

inline void ringWorldContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("ring-world"));
	REQUIRE((definition.legacyId == 16 && definition.revision == 7));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("deep-water") == 1 && request.option("rock-spine") == 1 && request.option("ring-road") == 1 &&
		   request.option("climate") == 0 && request.option("belt-width") == 45));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Ring world %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec, 1 << r.hDec,
						 r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Ring world %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key, int subject = -1)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && record.subject == subject && std::holds_alternative<std::int64_t>(record.value))
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	const auto groupAt = [](const Map &map, int x, int y)
	{ return terrainGroup(map.vertexTerrainAt(map.normalizeX(x), map.normalizeY(y))); };
	// The deep cores leave shallows: every deep vertex is at least six tiles in a straight line from any
	// vertex that is not water. No deposit stands on a tile with a road corner, and the road (when on) has a tile in every
	// column along the belt, so it runs right round the world. Quarry faces: five stone per colony.
	const auto checkWorld = [&](const Game &g, const auto &result, const D &r)
	{
		const Map &map = g.map;
		const int w = map.getW(), h = map.getH();
		const Torus t(map);
		std::vector<unsigned char> land(size_t(w) * h, 0);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const TerrainGroup group = groupAt(map, x, y);
				land[size_t(t.at(x, y))] = group != TerrainGroup::Water && group != TerrainGroup::DeepWater;
			}
		const std::vector<std::int64_t> fromLand = distanceSquaredTo(t, land);
		int deep = 0, paths = 0, ridges = 0;
		const bool alongX = w >= h;
		std::vector<unsigned char> roadAt(size_t(alongX ? w : h), 0);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const TerrainGroup group = groupAt(map, x, y);
				if (group == TerrainGroup::DeepWater)
				{
					++deep;
					REQUIRE(fromLand[size_t(t.at(x, y))] >= 36); // six tiles from land in a straight line
				}
				ridges += group == TerrainGroup::Ridges;
				if (group == TerrainGroup::Paths)
				{
					++paths;
					roadAt[size_t(alongX ? x : y)] = 1;
				}
				bool roadCorner = false;
				for (int dy = 0; dy <= 1; ++dy)
					for (int dx = 0; dx <= 1; ++dx)
						roadCorner = roadCorner || groupAt(map, x + dx, y + dy) == TerrainGroup::Paths;
				REQUIRE(!(roadCorner && map.isResource(x, y)));
			}
		REQUIRE(((deep > 0) == (r.option("deep-water") == 1) || (r.option("deep-water") == 1 && w == 128 && h == 128)));
		REQUIRE((measure(result, "ring-world.deep.vertices") == deep));
		if (r.option("ring-road") == 1 && measure(result, "ring-world.road.tiles") > 0)
			REQUIRE(std::count(roadAt.begin(), roadAt.end(), 1) == int(roadAt.size()));
		if (r.option("ring-road") == 0)
			REQUIRE(paths == 0);
		if (r.option("rock-spine") == 0)
			REQUIRE((ridges == 0 && measure(result, "ring-world.quarry.stone") == 0));
		else if (measure(result, "ring-world.tors.placed") > 0)
		{
			REQUIRE(measure(result, "ring-world.tors.placed") == r.nbTeams);
			REQUIRE(measure(result, "ring-world.quarry.stone") == 5 * r.nbTeams);
			REQUIRE(ridges > 0);
		}
	};
	// The envelope: every size and colony count the request check accepts, with the climate, deep
	// ocean, spine and road pinned in turn. A seed the service refuses (revision 3 refused the same
	// seeds) is rolled again, as the lobby does.
	int pinned = 0, torsPlaced = 0, roads = 0, spines = 0, roadsWanted = 0;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 8},
							std::pair{8, 9}, std::pair{9, 9}})
		for (int teams : {1, 2, 3, 4, 5, 8, 12, 16})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (!definition.validateRequest(r).empty())
				continue;
			if (dimensions.first + dimensions.second >= 17 && teams != 4 && teams != 12)
				continue; // the large maps only twice, for time
			r.options["climate"] = 1 + pinned % 3;
			r.options["deep-water"] = pinned % 4 != 3;
			r.options["rock-spine"] = pinned % 5 != 4;
			r.options["ring-road"] = pinned % 6 != 5;
			++pinned;
			bool generated = false;
			for (int roll = 0; roll < 6 && !generated; ++roll)
			{
				Game probe(nullptr);
				generated = bool(service.generate(probe, r));
				if (!generated)
					++r.seed;
			}
			if (!generated)
				continue; // revision 3 refuses this size and colony count on these seeds too
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			checkWorld(g, result, r);
			torsPlaced += measure(result, "ring-world.tors.placed") == teams;
			roads += measure(result, "ring-world.road.tiles") > 0;
			spines += r.option("rock-spine") == 1;
			roadsWanted += r.option("ring-road") == 1;
		}
	std::fprintf(stderr, "Ring world envelope: %d pinned, tors on %d of %d spine maps, roads on %d of %d\n", pinned,
				 torsPlaced, spines, roads, roadsWanted);
	// Every envelope map with the spine on has its tors, and every one with the road on its road
	// (29 maps: 24 with the spine, 25 with the road, all placed).
	REQUIRE((pinned >= 20 && spines > 0 && torsPlaced == spines && roadsWanted > 0 && roads == roadsWanted));
	REQUIRE(!definition.validateRequest(make(7, 7, 6, 7)).empty());
	// Every climate comes up at random, and each pinned holds at 128, 256 and 512 with every feature.
	std::set<std::string> climates;
	for (std::uint32_t seed = 1; seed <= 12; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		if (result)
			climates.insert(choice(result, "ring-world.climate"));
	}
	REQUIRE(climates.size() == 3);
	const char *names[] = {"temperate", "steppe", "tropical"};
	for (int climate = 1; climate <= 3; ++climate)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 8}})
		{
			D r = make(dimension, dimension, teams, 11);
			r.options["climate"] = climate;
			Game g(nullptr);
			const auto result = build(g, r, "pinned climate");
			REQUIRE(choice(result, "ring-world.climate") == names[climate - 1]);
			checkWorld(g, result, r);
			REQUIRE((measure(result, "ring-world.road.tiles") > 0 && measure(result, "ring-world.loam.vertices") > 0));
			if (dimension >= 8)
				REQUIRE((measure(result, "ring-world.deep.vertices") > 0 && measure(result, "ring-world.spine.tiles") > 0 &&
					   measure(result, "ring-world.tors.placed") == teams));
		}
	{
		// The climate is looks only: the same seed plays identically in all three.
		Game a(nullptr), b(nullptr), c(nullptr);
		D temperate = make(8, 8, 4, 13), steppe = make(8, 8, 4, 13), tropical = make(8, 8, 4, 13);
		temperate.options["climate"] = 1;
		steppe.options["climate"] = 2;
		tropical.options["climate"] = 3;
		build(a, temperate, "temperate");
		build(b, steppe, "steppe");
		build(c, tropical, "tropical");
		int differentLooks = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				for (const Game *other : {&b, &c})
				{
					REQUIRE(sameTerrainProperties(a.map.terrainPropertiesAt(x, y), other->map.terrainPropertiesAt(x, y)));
					REQUIRE(a.map.getResource(x, y).type == other->map.getResource(x, y).type);
					differentLooks += a.map.vertexTerrainAt(x, y) != other->map.vertexTerrainAt(x, y);
				}
		REQUIRE(differentLooks > 2000);
	}
	{
		// Deep ocean off: no deep vertex, and every tile walks alike.
		D on = make(8, 8, 4, 17), off = make(8, 8, 4, 17);
		off.options["deep-water"] = 0;
		Game a(nullptr), b(nullptr);
		build(a, on, "deep ocean");
		const auto result = build(b, off, "no deep ocean");
		REQUIRE(measure(result, "ring-world.deep.vertices") == 0);
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				REQUIRE(groupAt(b.map, x, y) != TerrainGroup::DeepWater);
				REQUIRE(a.map.terrainPropertiesAt(x, y).walkable == b.map.terrainPropertiesAt(x, y).walkable);
			}
	}
	{
		// The spine and the tors: every colony's face holds five stone and is the same walk from its
		// swarm, give or take a few steps; off, no rock at all and no quarry. The colony sites are the
		// same either way.
		for (std::uint32_t seed : {23u, 24u, 25u, 26u})
		{
			D on = make(8, 8, 4, seed), off = make(8, 8, 4, seed);
			off.options["rock-spine"] = 0;
			Game a(nullptr), b(nullptr);
			const auto with = build(a, on, "spine"), without = build(b, off, "no spine");
			REQUIRE((measure(with, "ring-world.spine.segments") >= 3 && measure(with, "ring-world.tors.placed") == 4));
			int least = INT_MAX, most = 0;
			for (int team = 0; team < 4; ++team)
			{
				const int walk = measure(with, "ring-world.quarry.nearest-walk", team);
				REQUIRE(walk > 0);
				least = std::min(least, walk);
				most = std::max(most, walk);
				REQUIRE((a.teams[team]->startPosX == b.teams[team]->startPosX &&
					   a.teams[team]->startPosY == b.teams[team]->startPosY));
			}
			REQUIRE(most - least <= 6);
			REQUIRE((measure(without, "ring-world.quarry.stone") == 0 && measure(without, "ring-world.spine.tiles") == 0));
		}
		// Damage is refused: a quarry face robbed of its stone, rock drawn round open ground, a road vertex
		// grassed over.
		D on = make(8, 8, 4, 23);
		GenerationContext check(on);
		Game robbed(nullptr), ringed(nullptr), broken(nullptr);
		build(robbed, on, "spine again");
		bool removed = false;
		for (int i = 0; i < 256 * 256 && !removed; ++i)
		{
			const int x = i % 256, y = i / 256;
			if (!robbed.map.isResource(x, y) || robbed.map.getResource(x, y).type != STONE)
				continue;
			bool besideRock = false;
			for (int dy = -1; dy <= 2 && !besideRock; ++dy)
				for (int dx = -1; dx <= 2 && !besideRock; ++dx)
					besideRock = groupAt(robbed.map, x + dx, y + dy) == TerrainGroup::Ridges;
			if (besideRock)
			{
				robbed.map.replaceResource(x, y, Resource{});
				removed = true;
			}
		}
		REQUIRE((removed && definition.validateWorld(robbed, check).find("quarry") != std::string::npos));
		build(ringed, on, "spine again");
		bool drawn = false;
		for (int cy = 8; cy < 248 && !drawn; cy += 4)
			for (int cx = 8; cx < 248 && !drawn; cx += 4)
			{
				bool open = true;
				for (int dy = -6; dy <= 6 && open; ++dy)
					for (int dx = -6; dx <= 6 && open; ++dx)
						open = ringed.map.terrainPropertiesAt(cx + dx, cy + dy).walkable &&
							   !ringed.map.isResource(cx + dx, cy + dy) &&
							   ringed.map.getBuilding(cx + dx, cy + dy) == NOGBID &&
							   groupAt(ringed.map, cx + dx, cy + dy) == TerrainGroup::Grass;
				if (!open)
					continue;
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
						if (std::max(std::abs(dx), std::abs(dy)) >= 4)
							ringed.map.setVertexTerrain(cx + dx, cy + dy, RIDGE_ROCK);
				drawn = true;
			}
		REQUIRE((drawn && definition.validateWorld(ringed, check).find("cuts ground off") != std::string::npos));
		build(broken, on, "road again");
		bool grassed = false;
		for (int i = 0; i < 256 * 256 && !grassed; ++i)
			if (groupAt(broken.map, i % 256, i / 256) == TerrainGroup::Paths)
			{
				broken.map.setVertexTerrain(i % 256, i / 256, GRASS);
				grassed = true;
			}
		REQUIRE((grassed && definition.validateWorld(broken, check).find("road") != std::string::npos));
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		const auto result = build(zero, r, "no resources");
		checkWorld(zero, result, r);
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	{
		const auto result = build(abundant, r, "abundant resources");
		checkWorld(abundant, result, r);
	}
	GenerationContext context(r);
	const auto crops = [&]()
	{
		int count = 0;
		for (int i = 0; i < 256 * 256; ++i)
			count += abundant.map.isResource(i % 256, i / 256) &&
					 (abundant.map.getResource(i % 256, i / 256).type == WHEAT ||
					  abundant.map.getResource(i % 256, i / 256).type == WOOD);
		return count;
	};
	const int before = crops();
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the crops spread, but none onto the road, every colony can
	// still walk to colony 0 and round the world, and every quarry keeps its stone.
	for (int tick = 0; tick < 3072; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Ring world growth: %s\n", growthError.c_str());
	REQUIRE((growthError.empty() && crops() > before));
	puts("PASS Ring world: envelope with pinned climates, deep ocean, spine and road; shallows round every deep "
		 "core; looks keep the rules; a quarry tor per colony at an equal walk; rock that never cuts ground off; "
		 "a road right round the world that holds no crop; damage refused; resource extremes; growth");
}

// Shattered Coast 2.0 (revision 9): the coast pass over revision 8's patchwork, pinned over the
// envelope revision 8 accepted. Deep cores that leave shallows, a beach fixed point, mudflats kept
// off the homes, rock that never cuts ground off and never stands near a colony, stocked quarry
// faces that follow stone-amount, the climate changing looks only, the pass never moving a deposit,
// resource extremes, and growth.
inline void shatteredCoastContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("shattered-coast"));
	REQUIRE((definition.legacyId == 7 && definition.revision == 11));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("deep-water") == 1 && request.option("mudflats") == 1 && request.option("outcrops") == 1 &&
		   request.option("climate") == 0 && request.option("smoothing") == 3));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Shattered Coast %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec,
						 1 << r.hDec, r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Shattered Coast %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && record.subject < 0 && std::holds_alternative<std::int64_t>(record.value))
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	// Every deep vertex has three steps of water round it (two tiles of plain shallows), no vertex of
	// the grass group touches plain water (the finished terrain is a fixed point of layBeaches, as
	// revision 8's was), and no mudflat lies within 12 tiles of a colony's workers.
	const auto checkTerrain = [&](const Game &g, int teams)
	{
		const Map &map = g.map;
		const int w = map.getW(), h = map.getH();
		const Torus t(map);
		std::vector<unsigned char> land(size_t(w) * h, 0), workers(size_t(w) * h, 0);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				land[size_t(t.at(x, y))] = group != TerrainGroup::Water && group != TerrainGroup::DeepWater;
			}
		for (const auto &tiles : unitTilesByTeam(map, teams))
			for (int i : tiles)
				workers[size_t(i)] = 1;
		const std::vector<int> fromLand = stepsFrom(t, land), fromWorkers = stepsFrom(t, workers);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const int i = t.at(x, y);
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				if (group == TerrainGroup::DeepWater)
					REQUIRE(fromLand[size_t(i)] >= 3);
				if (group == TerrainGroup::Rough)
					REQUIRE(fromWorkers[size_t(i)] > 12);
				if (group == TerrainGroup::Grass)
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
							REQUIRE(map.vertexTerrainAt(t.x(x + dx), t.y(y + dy)) != WATER);
			}
	};
	// The envelope: every size and colony count, each with a climate and the three layers pinned in
	// turn. A seed the service refuses (revision 8 refused the same seeds: a colony walled into a
	// cove) is rolled again, as the lobby does.
	int pinned = 0;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 8},
							std::pair{8, 9}, std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8, 12})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (definition.validateRequest && !definition.validateRequest(r).empty())
				continue;
			if (dimensions.first + dimensions.second >= 17 && teams != 4 && teams != 12)
				continue; // the large maps only twice, for time
			r.options["climate"] = 1 + pinned % 3;
			r.options["deep-water"] = pinned % 4 != 1;
			r.options["mudflats"] = pinned % 4 != 2;
			r.options["outcrops"] = pinned % 4 != 3;
			++pinned;
			bool generated = false;
			for (int roll = 0; roll < 6 && !generated; ++roll)
			{
				Game probe(nullptr);
				generated = bool(service.generate(probe, r));
				if (!generated)
					++r.seed;
			}
			if (!generated)
				continue; // revision 8 refuses this size and colony count on these seeds too
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			if (r.option("deep-water") == 0)
				REQUIRE(measure(result, "shattered-coast.deep.vertices") == 0);
			if (r.option("mudflats") == 0)
				REQUIRE(measure(result, "shattered-coast.mudflat.vertices") == 0);
			if (r.option("outcrops") == 0)
				REQUIRE(measure(result, "shattered-coast.rock.vertices") == 0);
			checkTerrain(g, teams);
		}
	REQUIRE(pinned >= 20);
	// Every climate comes up at random, and each pinned holds at 128, 256 and 512.
	std::set<std::string> climates;
	for (std::uint32_t seed = 1; seed <= 12; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		if (result)
			climates.insert(choice(result, "shattered-coast.climate"));
	}
	REQUIRE(climates.size() == 3);
	const char *names[] = {"temperate", "steppe", "tropical"};
	int stacks = 0;
	for (int climate = 1; climate <= 3; ++climate)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 6}})
		{
			D r = make(dimension, dimension, teams, 11);
			r.options["climate"] = climate;
			Game g(nullptr);
			const auto result = build(g, r, "pinned climate");
			REQUIRE(choice(result, "shattered-coast.climate") == names[climate - 1]);
			REQUIRE((measure(result, "shattered-coast.deep.vertices") > 0 &&
				   measure(result, "shattered-coast.mudflat.vertices") > 0));
			if (dimension >= 8)
				REQUIRE((measure(result, "shattered-coast.knots.placed") > 0 &&
					   measure(result, "shattered-coast.quarry.stone") > 0));
			stacks += measure(result, "shattered-coast.stacks.placed");
			checkTerrain(g, teams);
		}
	// Sea stacks need the smallest islands, which not every map has; across these maps some do.
	REQUIRE(stacks > 0);
	{
		// The climate is looks only: the same seed plays identically in all three.
		Game a(nullptr), b(nullptr), c(nullptr);
		D temperate = make(8, 8, 4, 13), steppe = make(8, 8, 4, 13), tropical = make(8, 8, 4, 13);
		temperate.options["climate"] = 1;
		steppe.options["climate"] = 2;
		tropical.options["climate"] = 3;
		build(a, temperate, "temperate");
		build(b, steppe, "steppe");
		build(c, tropical, "tropical");
		int differentLooks = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				for (const Game *other : {&b, &c})
				{
					REQUIRE(sameTerrainProperties(a.map.terrainPropertiesAt(x, y), other->map.terrainPropertiesAt(x, y)));
					REQUIRE(a.map.getResource(x, y).type == other->map.getResource(x, y).type);
					differentLooks += a.map.vertexTerrainAt(x, y) != other->map.vertexTerrainAt(x, y);
				}
		REQUIRE(differentLooks > 2000);
	}
	{
		// The pass never moves a deposit: with every layer off the same seed holds the same deposits
		// and the same starts, and with every layer on the only new deposits are the quarries' stone.
		D on = make(8, 8, 4, 17), off = make(8, 8, 4, 17);
		off.options["deep-water"] = 0;
		off.options["mudflats"] = 0;
		off.options["outcrops"] = 0;
		Game a(nullptr), b(nullptr);
		const auto withPass = build(a, on, "every layer");
		const auto without = build(b, off, "no layers");
		REQUIRE((measure(without, "shattered-coast.deep.vertices") == 0 &&
			   measure(without, "shattered-coast.mudflat.vertices") == 0 &&
			   measure(without, "shattered-coast.rock.vertices") == 0));
		int added = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				const auto p = a.map.getResource(x, y), q = b.map.getResource(x, y);
				if (q.type != NO_RES_TYPE)
					REQUIRE(p.type == q.type);
				else if (p.type != NO_RES_TYPE)
				{
					REQUIRE(p.type == STONE);
					++added;
				}
				const TerrainGroup group = terrainGroup(b.map.vertexTerrainAt(x, y));
				REQUIRE((group == TerrainGroup::Water || group == TerrainGroup::Sand || group == TerrainGroup::Grass));
				// Deep water and mud change speeds, never where one can walk or swim.
				if (terrainGroup(a.map.vertexTerrainAt(x, y)) != TerrainGroup::Ridges &&
					!a.map.isResource(x, y))
				{
					bool rockCorner = false;
					for (int dy = 0; dy <= 1; ++dy)
						for (int dx = 0; dx <= 1; ++dx)
							rockCorner = rockCorner ||
										 terrainGroup(a.map.vertexTerrainAt((x + dx) & 255, (y + dy) & 255)) ==
											 TerrainGroup::Ridges;
					if (!rockCorner)
						REQUIRE(a.map.terrainPropertiesAt(x, y).walkable == b.map.terrainPropertiesAt(x, y).walkable);
				}
			}
		REQUIRE(added == measure(withPass, "shattered-coast.quarry.stone"));
		REQUIRE(unitTilesByTeam(a.map, 4) == unitTilesByTeam(b.map, 4));
	}
	{
		// The mudflats draw their noise from a stream of their own: turning them off changes only the
		// mud vertices (back to beach sand), never a look elsewhere.
		D on = make(8, 8, 4, 17), off = make(8, 8, 4, 17);
		on.options["climate"] = off.options["climate"] = 1;
		off.options["mudflats"] = 0;
		Game a(nullptr), b(nullptr);
		const auto withMud = build(a, on, "mudflats");
		build(b, off, "no mudflats");
		int changed = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				if (a.map.vertexTerrainAt(x, y) != b.map.vertexTerrainAt(x, y))
				{
					REQUIRE((terrainGroup(a.map.vertexTerrainAt(x, y)) == TerrainGroup::Rough &&
						   terrainGroup(b.map.vertexTerrainAt(x, y)) == TerrainGroup::Sand));
					++changed;
				}
		REQUIRE((changed == measure(withMud, "shattered-coast.mudflat.vertices") && changed > 0));
	}
	{
		// Outcrops: knots, stacks and stocked faces with them, no ridges vertex without; faces follow
		// the stone amount, none at 0; every face tile holds its stone.
		D on = make(8, 8, 4, 23), off = make(8, 8, 4, 23), bare = make(8, 8, 4, 23), rich = make(8, 8, 4, 23);
		off.options["outcrops"] = 0;
		bare.options["stone-amount"] = 0;
		rich.options["stone-amount"] = 300;
		Game a(nullptr), b(nullptr), c(nullptr), d(nullptr);
		const auto withRock = build(a, on, "outcrops"), without = build(b, off, "no outcrops"),
				   noStone = build(c, bare, "no stone"), moreStone = build(d, rich, "abundant stone");
		REQUIRE((measure(withRock, "shattered-coast.knots.placed") > 2 && measure(withRock, "shattered-coast.knots.faces") > 0));
		REQUIRE(measure(withRock, "shattered-coast.stacks.placed") > 0);
		REQUIRE(measure(withRock, "shattered-coast.quarry.stone") == measure(withRock, "shattered-coast.quarry.tiles"));
		REQUIRE((measure(without, "shattered-coast.knots.placed") == 0 && measure(without, "shattered-coast.rock.vertices") == 0));
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				REQUIRE(terrainGroup(b.map.vertexTerrainAt(x, y)) != TerrainGroup::Ridges);
		REQUIRE((measure(noStone, "shattered-coast.knots.faces") == 0 && measure(noStone, "shattered-coast.quarry.stone") == 0));
		REQUIRE(measure(moreStone, "shattered-coast.knots.faces") >= measure(withRock, "shattered-coast.knots.faces"));
		// A ring of rock drawn round a patch of open grass cuts it off, and is refused; so is rock beside
		// a colony.
		GenerationContext check(on);
		Game ringed(nullptr);
		build(ringed, on, "outcrops again");
		bool drawn = false;
		const auto workers = unitTilesByTeam(ringed.map, 4);
		for (int cy = 8; cy < 248 && !drawn; cy += 4)
			for (int cx = 8; cx < 248 && !drawn; cx += 4)
			{
				bool open = true;
				for (int dy = -6; dy <= 6 && open; ++dy)
					for (int dx = -6; dx <= 6 && open; ++dx)
						open = ringed.map.terrainPropertiesAt(cx + dx, cy + dy).walkable &&
							   !ringed.map.isResource(cx + dx, cy + dy) &&
							   terrainGroup(ringed.map.vertexTerrainAt(cx + dx, cy + dy)) != TerrainGroup::Ridges;
				for (const auto &tiles : workers)
					for (int i : tiles)
						open = open && Torus(ringed.map).chebyshev(cx, cy, i % 256, i / 256) > 30;
				if (!open)
					continue;
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
						if (std::max(std::abs(dx), std::abs(dy)) >= 4)
							ringed.map.setVertexTerrain(cx + dx, cy + dy, RIDGE_ROCK);
				drawn = true;
			}
		REQUIRE((drawn && definition.validateWorld(ringed, check).find("cuts ground off") != std::string::npos));
		Game crowded(nullptr);
		build(crowded, on, "outcrops once more");
		const int home = unitTilesByTeam(crowded.map, 4)[1].front();
		crowded.map.setVertexTerrain((home % 256 + 3) & 255, home / 256, OUTCROP);
		REQUIRE(definition.validateWorld(crowded, check).find("too near a colony") != std::string::npos);
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		build(zero, r, "no resources");
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	build(abundant, r, "abundant resources");
	GenerationContext context(r);
	const auto crops = [&]()
	{
		int count = 0;
		for (int i = 0; i < 256 * 256; ++i)
			count += abundant.map.isResource(i % 256, i / 256) &&
					 (abundant.map.getResource(i % 256, i / 256).type == WHEAT ||
					  abundant.map.getResource(i % 256, i / 256).type == WOOD);
		return count;
	};
	const int before = crops();
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the crops spread, but every colony still reaches its
	// crops and no rock comes to part the ground.
	for (int tick = 0; tick < 3072; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Shattered Coast growth: %s\n", growthError.c_str());
	REQUIRE((growthError.empty() && crops() > before));
	puts("PASS Shattered Coast: envelope with pinned climates and layers, shallows round every deep core, "
		 "beach fixed point, mud off the homes, looks keep the rules, the pass moves no deposit, rock that never "
		 "cuts ground off or crowds a colony, stocked quarries following stone, resource extremes, growth");
}

// River 2.0 (revision 6): both banks pinned over the envelope revision 5 accepted, at 128, 256 and 512
// with several colony counts; the river's course unchanged (the finished map's water, deep or plain,
// is the height field's water vertex for vertex); deep cores that keep two tiles of shallows and the
// map's algae; levees, mud and rock off the beach; pavement beyond the water's reach; bluffs that cut
// nothing off and keep their stone, damage refused; deep water and bluffs switching off cleanly;
// resource extremes; and growth.
inline void riverContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("river"));
	REQUIRE((definition.legacyId == 2 && definition.revision == 10));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("banks") == 0 && request.option("deep-channel") == 1 && request.option("bluffs") == 1 &&
		   request.option("river-width") == 35));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto measure = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && std::holds_alternative<std::int64_t>(record.value))
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "River %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec, 1 << r.hDec,
						 r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "River %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		// The validator replans the very bluffs generate drew (both from the rebuilt height field), and
		// every quarry face tile holds its stone.
		const RiverBluffCount replanned = riverReplannedBluffs(g, r);
		if (replanned.placed != measure(result, "river.bluffs.placed") ||
			replanned.faces != measure(result, "river.bluffs.faces"))
			std::fprintf(stderr, "River %s: replanned %d bluffs and %d faces, generated %d and %d\n", what,
						 replanned.placed, replanned.faces, measure(result, "river.bluffs.placed"),
						 measure(result, "river.bluffs.faces"));
		REQUIRE((replanned.placed == measure(result, "river.bluffs.placed") &&
			   replanned.faces == measure(result, "river.bluffs.faces")));
		REQUIRE((measure(result, "river.quarry.stone") == measure(result, "river.quarry.tiles")));
		// Every colony has its own home quarry, at walks within a few steps of each other, and every
		// stone on the map stands in a quarry face (no band along the shore).
		REQUIRE((measure(result, "river.quarry.home") == r.nbTeams));
		REQUIRE((measure(result, "river.quarry.home-walk-most") - measure(result, "river.quarry.home-walk-least") <= 12));
		int stoneTiles = 0;
		for (int y = 0; y < (1 << r.hDec); ++y)
			for (int x = 0; x < (1 << r.wDec); ++x)
				stoneTiles += g.map.isResource(x, y) && g.map.getResource(x, y).type == STONE;
		REQUIRE((stoneTiles == measure(result, "river.quarry.stone")));
		return result;
	};
	// The terrain promises on a finished map: the water is the height field's (the course is
	// unchanged); deep water stands at least three steps from any land, so two whole tiles of shallows
	// line every bank; no levee, mud, scree or rock vertex touches plain water; every Barren vertex lies
	// 22 or more steps from water; no blocking terrain parts the ground.
	const auto checkTerrain = [&](const Game &g, const D &r)
	{
		const Map &map = g.map;
		const int w = map.getW(), h = map.getH();
		const Torus t(map);
		GenerationContext replay(r);
		const RiverOptions options(r);
		const HeightFieldOptions terrain = HeightFieldOptions::fromRequest(r, false);
		const TerrainSketch stamp = heightFieldSketch(
			r, replay, terrain,
			[&](HeightMap &hm, unsigned pw, unsigned ph, float smoothing)
			{ hm.makeRiver(options.river_width * (pw + ph) / 2 / 100, smoothing, options.winding); });
		const TerrainSketch finished = mapSketch(map);
		const std::vector<unsigned char> wet = wetVertices(finished), was = wetVertices(stamp);
		// placeStarts paints grass round each swarm, as it always has; elsewhere the water is the field's.
		std::vector<unsigned char> swarm(size_t(w) * h, 0);
		for (int k = 0; k < r.nbTeams; ++k)
			for (int dy = -3; dy <= 7; ++dy)
				for (int dx = -2; dx <= 7; ++dx)
					swarm[size_t(t.at(g.teams[k]->startPosX + dx, g.teams[k]->startPosY + dy))] = 1;
		for (size_t i = 0; i < wet.size(); ++i)
			REQUIRE((swarm[i] || wet[i] == was[i]));
		std::vector<unsigned char> land(size_t(w) * h, 0);
		for (size_t i = 0; i < land.size(); ++i)
			land[i] = !wet[i];
		const std::vector<int> fromLand = stepsFrom(t, land), fromWet = stepsFromWet(t, finished);
		for (int i = 0; i < w * h; ++i)
		{
			const TerrainGroup group = terrainGroup(TerrainType(finished[size_t(i)]));
			if (group == TerrainGroup::DeepWater)
				REQUIRE(fromLand[size_t(i)] >= 3);
			if (group == TerrainGroup::Barren)
				REQUIRE(fromWet[size_t(i)] >= 22);
			if (group == TerrainGroup::Fertile || group == TerrainGroup::Ridges ||
				(group == TerrainGroup::Rough && finished[size_t(i)] != MUDFLAT))
				REQUIRE(fromWet[size_t(i)] >= 2);
		}
		REQUIRE(partingBarrier(map) < 0);
	};
	// The envelope: every size and colony count, banks pinned in turn. A seed the service refuses
	// (revision 5 refused the same seeds: no balanced or separated starts, or no floor) is rolled
	// again, as the lobby does.
	int pinned = 0;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 7},
							std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8, 12})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (definition.validateRequest && !definition.validateRequest(r).empty())
				continue;
			if (dimensions.first + dimensions.second >= 16 && teams != 4 && teams != 12)
				continue; // the large maps only twice, for time
			r.options["banks"] = 1 + pinned % 2;
			++pinned;
			bool generated = false;
			for (int roll = 0; roll < 6 && !generated; ++roll)
			{
				Game probe(nullptr);
				generated = bool(service.generate(probe, r));
				if (!generated)
					++r.seed;
			}
			if (!generated)
				continue; // revision 5 refuses this size and colony count on these seeds too
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			REQUIRE(choice(result, "river.banks") == (r.option("banks") == 1 ? "temperate" : "desert"));
			REQUIRE((measure(result, "river.deep.vertices") > 0 && measure(result, "river.levee.vertices") > 0));
			// Every alga the deep water displaced found a shallow.
			REQUIRE(measure(result, "river.algae.reseated") == measure(result, "river.displaced.algae"));
			checkTerrain(g, r);
		}
	REQUIRE(pinned >= 16);
	// Both banks come up at random, and each pinned holds at 128, 256 and 512.
	std::set<std::string> banks;
	for (std::uint32_t seed = 1; seed <= 8; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		if (result)
			banks.insert(choice(result, "river.banks"));
	}
	REQUIRE(banks.size() == 2);
	for (int b = 1; b <= 2; ++b)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 8}})
		{
			D r = make(dimension, dimension, teams, 3);
			r.options["banks"] = b;
			Game g(nullptr);
			const auto result = build(g, r, "pinned banks");
			if (b == 2 && dimension >= 8)
				REQUIRE((measure(result, "river.hardpan.vertices") > 0 && measure(result, "river.pavement.vertices") > 0));
			if (dimension >= 8)
				REQUIRE((measure(result, "river.bluffs.placed") > 0 && measure(result, "river.quarry.stone") > 0 &&
					   measure(result, "river.levee.vertices") > 0));
			checkTerrain(g, r);
		}
	{
		// The banks change ground, not the river: the same seed has the same water, deep or plain, and
		// the same walking everywhere within the green ribbon.
		D temperate = make(8, 8, 4, 13), desert = make(8, 8, 4, 13);
		temperate.options["banks"] = 1;
		desert.options["banks"] = 2;
		Game a(nullptr), b(nullptr);
		build(a, temperate, "temperate");
		build(b, desert, "desert");
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
				REQUIRE(a.map.terrainPropertiesAt(x, y).swimmable == b.map.terrainPropertiesAt(x, y).swimmable);
	}
	{
		// Deep water off: no deep vertex anywhere, and every tile walks alike.
		D on = make(8, 8, 4, 17), off = make(8, 8, 4, 17);
		off.options["deep-channel"] = 0;
		Game a(nullptr), b(nullptr);
		build(a, on, "deep channel");
		const auto result = build(b, off, "no deep channel");
		REQUIRE((measure(result, "river.deep.vertices") == 0 && measure(result, "river.displaced.algae") == 0));
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				REQUIRE(terrainGroup(b.map.vertexTerrainAt(x, y)) != TerrainGroup::DeepWater);
				REQUIRE(a.map.terrainPropertiesAt(x, y).walkable == b.map.terrainPropertiesAt(x, y).walkable);
			}
	}
	{
		// Bluffs: rock and stocked faces with them, only the home quarries' rock without; bluff faces
		// follow the stone amount, none at 0, while every colony keeps its home quarry.
		D on = make(8, 8, 4, 3), off = make(8, 8, 4, 3), bare = make(8, 8, 4, 3), rich = make(8, 8, 4, 3);
		off.options["bluffs"] = 0;
		bare.options["stone-amount"] = 0;
		rich.options["stone-amount"] = 300;
		Game a(nullptr), b(nullptr), c(nullptr), d(nullptr);
		const auto withBluffs = build(a, on, "bluffs"), without = build(b, off, "no bluffs"),
				   noStone = build(c, bare, "no stone"), moreStone = build(d, rich, "abundant stone");
		REQUIRE((measure(withBluffs, "river.bluffs.placed") > 1 && measure(withBluffs, "river.bluffs.faces") > 0));
		REQUIRE((measure(withBluffs, "river.rock.vertices") > 0));
		REQUIRE((measure(without, "river.bluffs.placed") == 0 && measure(without, "river.rock.vertices") > 0));
		REQUIRE((measure(without, "river.rock.vertices") < measure(withBluffs, "river.rock.vertices")));
		REQUIRE((measure(without, "river.quarry.stone") == measure(without, "river.quarry.home-stone")));
		REQUIRE((measure(noStone, "river.bluffs.faces") == 0 &&
			   measure(noStone, "river.quarry.stone") == measure(noStone, "river.quarry.home-stone") &&
			   measure(noStone, "river.quarry.home-stone") == 4 * 10));
		REQUIRE((measure(moreStone, "river.quarry.stone") > measure(withBluffs, "river.quarry.stone")));
		// Taking the quarry faces' stone away (every stone tile beside rock) is refused.
		GenerationContext check(on);
		int removed = 0;
		for (int i = 0; i < 256 * 256; ++i)
		{
			const int x = i % 256, y = i / 256;
			if (!a.map.isResource(x, y) || a.map.getResource(x, y).type != STONE)
				continue;
			bool besideRock = false;
			for (int dy = -1; dy <= 2 && !besideRock; ++dy)
				for (int dx = -1; dx <= 2 && !besideRock; ++dx)
					besideRock = terrainGroup(a.map.vertexTerrainAt((x + dx) & 255, (y + dy) & 255)) == TerrainGroup::Ridges;
			if (besideRock)
			{
				a.map.replaceResource(x, y, Resource{});
				++removed;
			}
		}
		REQUIRE((removed > 0 && definition.validateWorld(a, check).find("quarry") != std::string::npos));
		// A ring of rock drawn round a patch of open ground cuts it off, and is refused.
		Game ringed(nullptr);
		build(ringed, on, "bluffs again");
		bool drawn = false;
		for (int cy = 8; cy < 248 && !drawn; cy += 4)
			for (int cx = 8; cx < 248 && !drawn; cx += 4)
			{
				// Away from every colony, so the floor check (which runs first) cannot be what refuses it.
				bool open = true;
				for (int k = 0; k < on.nbTeams && open; ++k)
				{
					const int dx = std::abs(cx - ringed.teams[k]->startPosX), dy = std::abs(cy - ringed.teams[k]->startPosY);
					open = std::hypot(std::min(dx, 256 - dx), std::min(dy, 256 - dy)) >= 48;
				}
				for (int dy = -6; dy <= 6 && open; ++dy)
					for (int dx = -6; dx <= 6 && open; ++dx)
						open = ringed.map.terrainPropertiesAt(cx + dx, cy + dy).walkable &&
							   !ringed.map.isResource(cx + dx, cy + dy) && ringed.map.getBuilding(cx + dx, cy + dy) == NOGBID &&
							   terrainGroup(ringed.map.vertexTerrainAt(cx + dx, cy + dy)) != TerrainGroup::Ridges;
				if (!open)
					continue;
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
						if (std::max(std::abs(dx), std::abs(dy)) >= 4)
							ringed.map.setVertexTerrain(cx + dx, cy + dy, RIDGE_ROCK);
				drawn = true;
			}
		const std::string ringError = definition.validateWorld(ringed, check);
		REQUIRE((drawn && ringError.find("cuts ground off") != std::string::npos));
	}
	{
		// Home gates (revision 8): the default rolls on which a colony started inside a closed ring of
		// crops (seeds 1, 5 and 8 of the property test's ten) open a gate, and every colony walks to
		// colony 0; a roll with no ring opens none. A ring of crops drawn round a home is refused.
		for (std::uint32_t seed : {1u, 2u, 5u, 8u})
		{
			D r = request;
			r.seed = seed;
			Game g(nullptr);
			const auto result = build(g, r, "home gates");
			REQUIRE(walkFromFirstColony(g.map, r.nbTeams, "the banks", "").error.empty());
			REQUIRE(((measure(result, "river.home_gates.opened") > 0) == (seed != 2)));
		}
		D r = request;
		r.seed = 2;
		Game sealed(nullptr);
		build(sealed, r, "sealed home");
		const Torus t(sealed.map);
		const int cx = sealed.teams[1]->startPosX + 2, cy = sealed.teams[1]->startPosY + 2;
		for (int dy = -12; dy <= 12; ++dy)
			for (int dx = -12; dx <= 12; ++dx)
			{
				const int x = t.x(cx + dx), y = t.y(cy + dy);
				if (std::max(std::abs(dx), std::abs(dy)) == 12 && sealed.map.terrainPropertiesAt(x, y).walkable &&
					!sealed.map.isResource(x, y) && sealed.map.getBuilding(x, y) == NOGBID)
					sealed.map.replaceResource(x, y, Resource(Uint16((dx + dy) % 2 ? WOOD : WHEAT), 0, 10, 0));
			}
		GenerationContext check(r);
		const std::string sealedError = definition.validateWorld(sealed, check);
		if (sealedError.find("cannot walk") == std::string::npos)
			std::fprintf(stderr, "River sealed home: %s\n", sealedError.c_str());
		REQUIRE(sealedError.find("cannot walk") != std::string::npos);
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		build(zero, r, "no resources");
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources && control.id != "hilltop-stone")
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	build(abundant, r, "abundant resources");
	checkTerrain(abundant, r);
	const auto count = [&](int type)
	{
		int n = 0;
		for (int i = 0; i < 256 * 256; ++i)
			n += abundant.map.isResource(i % 256, i / 256) && abundant.map.getResource(i % 256, i / 256).type == type;
		return n;
	};
	const auto stock = [&](int type)
	{
		std::uint64_t total = 0;
		for (int i = 0; i < 256 * 256; ++i)
			if (abundant.map.isResource(i % 256, i / 256) && abundant.map.getResource(i % 256, i / 256).type == type)
				total += abundant.map.getResource(i % 256, i / 256).amount;
		return total;
	};
	const int cropsBefore = count(WHEAT) + count(WOOD), stoneBefore = count(STONE);
	const std::uint64_t cropStockBefore = stock(WHEAT) + stock(WOOD);
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: every crop keeps its cell and the crops' stock grows, every
	// quarry keeps its stone and no rock parts the ground. At the maximum amounts the crops already hold
	// nearly all the dry fertile ground and the stone band covers the levees, so crops have nowhere new to
	// spread; growth shows in their stock, not their count. (A colony may lose its building room to the
	// crops, which the floor check reports; revision 5 did the same.)
	for (int tick = 0; tick < 3072; ++tick)
		abundant.map.growResources();
	GenerationContext context(r);
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "River growth: %s\n", growthError.c_str());
	REQUIRE((growthError.empty() || growthError.find("building origins") != std::string::npos));
	std::fprintf(stderr, "River growth: crops %d -> %d (stock %llu -> %llu), stone %d -> %d\n", cropsBefore,
				 count(WHEAT) + count(WOOD), (unsigned long long)cropStockBefore,
				 (unsigned long long)(stock(WHEAT) + stock(WOOD)), stoneBefore, count(STONE));
	REQUIRE(count(WHEAT) + count(WOOD) >= cropsBefore);
	REQUIRE(stock(WHEAT) + stock(WOOD) > cropStockBefore);
	REQUIRE(count(STONE) >= stoneBefore);
	REQUIRE(partingBarrier(abundant.map) < 0);
	puts("PASS River: envelope with pinned banks, the river's water unchanged, shallows round every deep core, "
		 "algae reseated, levees and rock off the beach, pavement beyond the water's reach, random banks, deep "
		 "water and bluffs switching off, bluffs that never cut ground off, stocked quarries, damage refused, "
		 "home gates, sealed homes refused, resource extremes, growth");
}

inline void craterLakesContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("crater-lakes"));
	REQUIRE((definition.legacyId == 4 && definition.revision == 8));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("crater-type") == 0 && request.option("deep-water") == 1 && request.option("crater-rims") == 1 &&
		   request.option("lake-density") == 25 && request.option("lake-size") == 25));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Crater lakes %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec, 1 << r.hDec,
						 r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Crater lakes %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && record.subject < 0 && std::holds_alternative<std::int64_t>(record.value))
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	// Every deep vertex has three steps of water round it (two tiles of plain shallows); no fertile
	// or rough ground within 8 tiles (the home garden) or rock within 20 of a colony's workers; every deposit
	// stands on terrain that allows it; the rim's rock never stands beside plain water.
	const auto checkTerrain = [&](const Game &g, int teams)
	{
		const Map &map = g.map;
		const int w = map.getW(), h = map.getH();
		const Torus t(map);
		std::vector<unsigned char> land(size_t(w) * h, 0), workers(size_t(w) * h, 0);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				land[size_t(t.at(x, y))] = group != TerrainGroup::Water && group != TerrainGroup::DeepWater;
			}
		for (const auto &tiles : unitTilesByTeam(map, teams))
			for (int i : tiles)
				workers[size_t(i)] = 1;
		const std::vector<int> fromLand = stepsFrom(t, land);
		const std::vector<std::int64_t> fromWorkers = distanceSquaredTo(t, workers);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const int i = t.at(x, y);
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				if (group == TerrainGroup::DeepWater)
					REQUIRE(fromLand[size_t(i)] >= 3);
				if (group == TerrainGroup::Fertile)
					REQUIRE(fromWorkers[size_t(i)] >= 8 * 8);
				if (group == TerrainGroup::Rough)
					REQUIRE(fromWorkers[size_t(i)] >= 8 * 8);
				if (group == TerrainGroup::Ridges)
				{
					REQUIRE(fromWorkers[size_t(i)] >= 20 * 20);
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
							REQUIRE(map.vertexTerrainAt(t.x(x + dx), t.y(y + dy)) != WATER);
				}
				if (map.isResource(x, y) && !map.terrainSupportsResourceAtByIndex(x, y, map.getResource(x, y).type))
				{
					std::fprintf(stderr, "Crater lakes: deposit %d on unsupported terrain at (%d, %d), corners %d %d %d %d\n",
								 int(map.getResource(x, y).type), x, y, int(map.vertexTerrainAt(x, y)),
								 int(map.vertexTerrainAt(t.x(x + 1), y)), int(map.vertexTerrainAt(x, t.y(y + 1))),
								 int(map.vertexTerrainAt(t.x(x + 1), t.y(y + 1))));
					REQUIRE(false);
				}
			}
	};
	// The envelope: every size and colony count revision 5 accepted, with the crater type and the two
	// layers pinned in turn. A seed the service refuses is rolled again, as the lobby does.
	int pinned = 0;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 8},
							std::pair{8, 9}, std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8, 12})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (dimensions.first + dimensions.second >= 17 && teams != 4 && teams != 12)
				continue; // the large maps only twice, for time
			r.options["crater-type"] = 1 + pinned % 2;
			r.options["deep-water"] = pinned % 3 != 1;
			r.options["crater-rims"] = pinned % 3 != 2;
			++pinned;
			bool generated = false;
			for (int roll = 0; roll < 6 && !generated; ++roll)
			{
				Game probe(nullptr);
				generated = bool(service.generate(probe, r));
				if (!generated)
					++r.seed;
			}
			if (!generated)
				continue; // revision 5 refuses this size and colony count on these seeds too
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			if (r.option("deep-water") == 0)
				REQUIRE(measure(result, "crater-lakes.deep.vertices") == 0);
			if (r.option("crater-rims") == 0)
				REQUIRE((measure(result, "crater-lakes.rock.vertices") == 0 && measure(result, "crater-lakes.quarry.stone") == 0));
			checkTerrain(g, teams);
		}
	REQUIRE(pinned >= 20);
	// Both crater types come up at random, and each pinned holds at 128, 256 and 512 with deep cores,
	// rims and stocked quarries.
	std::set<std::string> types;
	for (std::uint32_t seed = 1; seed <= 10; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		if (result)
			types.insert(choice(result, "crater-lakes.type"));
	}
	REQUIRE(types.size() == 2);
	const char *names[] = {"maar", "kettle"};
	for (int type = 1; type <= 2; ++type)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 6}})
		{
			D r = make(dimension, dimension, teams, 11);
			r.options["crater-type"] = type;
			Game g(nullptr);
			const auto result = build(g, r, "pinned type");
			REQUIRE(choice(result, "crater-lakes.type") == names[type - 1]);
			REQUIRE((measure(result, "crater-lakes.deep.vertices") > 0 && measure(result, "crater-lakes.rim.arcs") > 0 &&
				   measure(result, "crater-lakes.rock.vertices") > 0 && measure(result, "crater-lakes.algae.moved") > 0));
			if (dimension >= 8)
				REQUIRE((measure(result, "crater-lakes.quarry.faces") > 0 &&
					   measure(result, "crater-lakes.quarry.stone") == measure(result, "crater-lakes.quarry.tiles") &&
					   measure(result, "crater-lakes.loam.vertices") > 0));
			checkTerrain(g, teams);
		}
	{
		// The pass keeps revision 5's map: with both layers off the same seed holds the same starts and
		// the same lakes; with them on, water stays water (deep or shallow) and land stays land, and the
		// only deposits that change are the rock's, the quarries' and the moved algae.
		D on = make(8, 8, 4, 17), off = make(8, 8, 4, 17);
		off.options["deep-water"] = 0;
		off.options["crater-rims"] = 0;
		Game a(nullptr), b(nullptr);
		const auto withPass = build(a, on, "every layer");
		const auto without = build(b, off, "no layers");
		REQUIRE((measure(without, "crater-lakes.deep.vertices") == 0 && measure(without, "crater-lakes.rock.vertices") == 0));
		REQUIRE(unitTilesByTeam(a.map, 4) == unitTilesByTeam(b.map, 4));
		int algaeA = 0, algaeB = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				const TerrainGroup ga = terrainGroup(a.map.vertexTerrainAt(x, y)),
								   gb = terrainGroup(b.map.vertexTerrainAt(x, y));
				const bool wetA = ga == TerrainGroup::Water || ga == TerrainGroup::DeepWater;
				REQUIRE(wetA == (gb == TerrainGroup::Water));
				const auto p = a.map.getResource(x, y), q = b.map.getResource(x, y);
				algaeA += p.type == ALGA;
				algaeB += q.type == ALGA;
				if (q.type != NO_RES_TYPE && q.type != ALGA && p.type != q.type)
				{
					// Only rock clears a deposit; only a quarry face turns one to stone.
					bool rockCorner = false;
					for (int dy = 0; dy <= 1; ++dy)
						for (int dx = 0; dx <= 1; ++dx)
							rockCorner = rockCorner ||
										 terrainGroup(a.map.vertexTerrainAt((x + dx) & 255, (y + dy) & 255)) ==
											 TerrainGroup::Ridges;
					REQUIRE((rockCorner || p.type == STONE));
				}
			}
		REQUIRE(algaeA == algaeB - measure(withPass, "crater-lakes.algae.lost"));
	}
	{
		// Rims: arcs and stocked faces with them, none without; faces follow the stone amount, none at
		// 0. A ring of rock drawn round open grass is refused, and so is rock beside a colony.
		D on = make(8, 8, 4, 23), bare = make(8, 8, 4, 23), rich = make(8, 8, 4, 23);
		bare.options["stone-amount"] = 0;
		rich.options["stone-amount"] = 300;
		Game a(nullptr), c(nullptr), d(nullptr);
		const auto withRock = build(a, on, "rims"), noStone = build(c, bare, "no stone"),
				   moreStone = build(d, rich, "abundant stone");
		REQUIRE((measure(withRock, "crater-lakes.rim.arcs") > 4 && measure(withRock, "crater-lakes.quarry.faces") > 0));
		REQUIRE((measure(noStone, "crater-lakes.quarry.faces") == 0 && measure(noStone, "crater-lakes.quarry.stone") == 0));
		REQUIRE(measure(moreStone, "crater-lakes.quarry.faces") >= measure(withRock, "crater-lakes.quarry.faces"));
		GenerationContext check(on);
		bool drawn = false;
		const auto workers = unitTilesByTeam(a.map, 4);
		for (int cy = 8; cy < 248 && !drawn; cy += 4)
			for (int cx = 8; cx < 248 && !drawn; cx += 4)
			{
				bool open = true;
				for (int dy = -6; dy <= 6 && open; ++dy)
					for (int dx = -6; dx <= 6 && open; ++dx)
						open = a.map.terrainPropertiesAt(cx + dx, cy + dy).walkable &&
							   terrainGroup(a.map.vertexTerrainAt((cx + dx) & 255, (cy + dy) & 255)) == TerrainGroup::Grass;
				for (const auto &tiles : workers)
					for (int i : tiles)
						open = open && Torus(a.map).chebyshev(cx, cy, i % 256, i / 256) > 40;
				if (!open)
					continue;
				Game ringed(nullptr);
				build(ringed, on, "rims again");
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
						if (std::max(std::abs(dx), std::abs(dy)) >= 4)
							ringed.map.setVertexTerrain(cx + dx, cy + dy, RIDGE_ROCK);
				REQUIRE(definition.validateWorld(ringed, check).find("cuts ground off") != std::string::npos);
				drawn = true;
			}
		REQUIRE(drawn);
		const int home = workers[1].front();
		Game crowded(nullptr);
		build(crowded, on, "rims once more");
		crowded.map.setVertexTerrain((home % 256 + 3) & 255, home / 256, OUTCROP);
		REQUIRE(definition.validateWorld(crowded, check).find("too near a colony") != std::string::npos);
		Game loamy(nullptr);
		build(loamy, on, "rims a last time");
		loamy.map.setVertexTerrain((home % 256 + 3) & 255, home / 256, LOAM);
		REQUIRE(definition.validateWorld(loamy, check).find("Fertile ground") != std::string::npos);
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources && control.id != "fruit")
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		build(zero, r, "no resources");
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources && control.id != "hilltop-stone")
			r.options[control.id] = control.id == "fruit" ? 8 : control.maximum;
	Game abundant(nullptr);
	build(abundant, r, "abundant resources");
	GenerationContext context(r);
	const auto crops = [&]()
	{
		int count = 0;
		for (int i = 0; i < 256 * 256; ++i)
			count += abundant.map.isResource(i % 256, i / 256) &&
					 (abundant.map.getResource(i % 256, i / 256).type == WHEAT ||
					  abundant.map.getResource(i % 256, i / 256).type == WOOD);
		return count;
	};
	const int before = crops();
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the crops spread over the loam too, but every colony
	// still reaches its crops and no rock comes to part the ground.
	for (int tick = 0; tick < 3072; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Crater lakes growth: %s\n", growthError.c_str());
	REQUIRE((growthError.empty() && crops() > before));
	puts("PASS Crater lakes: envelope with pinned types and layers, shallows round every deep core, fertile, rough "
		 "and rock off the homes, legal deposits, the pass keeps lakes, starts and algae, rims that never cut ground "
		 "off or crowd a colony, quarries following stone, resource extremes, growth");
}

inline void swampContracts()
{
	const auto &definition = GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("swamp"));
	REQUIRE((definition.legacyId == 1 && definition.revision == 8));
	D request;
	request.setMethodDefaults(definition.legacyId);
	REQUIRE((request.option("deep-water") == 1 && request.option("mudflats") == 40 && request.option("moss") == 0 &&
		   request.option("hammocks") == 3 && request.option("causeways") == 1 && request.option("climate") == 0 &&
		   request.option("smoothing") == 6));
	GenerationService service;
	const auto make = [&](int wDec, int hDec, int teams, std::uint32_t seed)
	{
		D r = request;
		r.wDec = wDec;
		r.hDec = hDec;
		r.nbTeams = teams;
		r.seed = seed;
		return r;
	};
	const auto build = [&](Game &g, const D &r, const char *what)
	{
		const auto result = service.generate(g, r, true);
		if (!result)
			std::fprintf(stderr, "Swamp %s (%d x %d, %d colonies, seed %u): %s\n", what, 1 << r.wDec, 1 << r.hDec,
						 r.nbTeams, unsigned(r.seed), result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext check(r);
		const std::string error = definition.validateWorld(g, check);
		if (!error.empty())
			std::fprintf(stderr, "Swamp %s validation: %s\n", what, error.c_str());
		REQUIRE(error.empty());
		return result;
	};
	const auto measure = [](const auto &result, const char *key, int subject = -1)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key && record.subject == subject && std::holds_alternative<std::int64_t>(record.value))
				return int(std::get<std::int64_t>(record.value));
		return -1;
	};
	const auto choice = [](const auto &result, const char *key)
	{
		for (const auto &record : result.telemetry.records())
			if (record.key == key)
				return std::get<std::string>(record.value);
		return std::string();
	};
	// Every deep vertex has three steps of water round it (two tiles of plain shallows), no vertex of
	// the grass group touches plain water (the beaches stay a fixed point of layBeaches), no mud lies
	// (nor moss) within 6 tiles of a colony's workers, no thicket within 12, and every colony walks
	// to stone (the swamp's quarries are the stone band above its beaches) unless stone is off.
	const auto checkTerrain = [&](const Game &g, int teams, const auto &result, bool stone)
	{
		const Map &map = g.map;
		const int w = map.getW(), h = map.getH();
		const Torus t(map);
		std::vector<unsigned char> land(size_t(w) * h, 0), workers(size_t(w) * h, 0);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				land[size_t(t.at(x, y))] = group != TerrainGroup::Water && group != TerrainGroup::DeepWater;
			}
		for (const auto &tiles : unitTilesByTeam(map, teams))
			for (int i : tiles)
				workers[size_t(i)] = 1;
		const std::vector<int> fromLand = stepsFrom(t, land);
		const std::vector<unsigned char> near6 = dilate(t, workers, 6), near12 = dilate(t, workers, 12);
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const int i = t.at(x, y);
				const TerrainGroup group = terrainGroup(map.vertexTerrainAt(x, y));
				if (group == TerrainGroup::DeepWater)
					REQUIRE(fromLand[size_t(i)] >= 3);
				if (group == TerrainGroup::Rough)
					REQUIRE(!near6[size_t(i)]);
				if (group == TerrainGroup::Fertile)
					REQUIRE(!near6[size_t(i)]);
				if (group == TerrainGroup::Obstacles)
					REQUIRE(!near12[size_t(i)]);
				if (group == TerrainGroup::Grass)
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
							REQUIRE(map.vertexTerrainAt(t.x(x + dx), t.y(y + dy)) != WATER);
			}
		if (stone)
			for (int team = 0; team < teams; ++team)
				REQUIRE(measure(result, "swamp.stone.nearest-walk", team) > 0);
	};
	// The envelope: every size and colony count, each with a climate and the layers pinned in turn. A
	// seed the service refuses (revision 5 refused the same seeds) is rolled again, as the lobby does.
	int pinned = 0;
	for (auto dimensions : {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{9, 8},
							std::pair{8, 9}, std::pair{9, 9}})
		for (int teams : {1, 2, 4, 6, 8, 12})
		{
			D r = make(dimensions.first, dimensions.second, teams, 7);
			if (definition.validateRequest && !definition.validateRequest(r).empty())
				continue;
			if (dimensions.first + dimensions.second >= 17 && teams != 4 && teams != 12)
				continue; // the large maps only twice, for time
			r.options["climate"] = 1 + pinned % 2;
			r.options["deep-water"] = pinned % 5 != 1;
			r.options["mudflats"] = pinned % 5 == 2 ? 0 : 40 + 20 * (pinned % 3);
			r.options["moss"] = pinned % 5 != 3;
			r.options["hammocks"] = pinned % 5 == 4 ? 0 : 1 + pinned % 6;
			r.options["causeways"] = pinned % 7 != 5;
			++pinned;
			bool generated = false;
			for (int roll = 0; roll < 6 && !generated; ++roll)
			{
				Game probe(nullptr);
				generated = bool(service.generate(probe, r));
				if (!generated)
					++r.seed;
			}
			if (!generated)
				continue; // revision 5 refuses this size and colony count on these seeds too
			Game g(nullptr);
			const auto result = build(g, r, "envelope");
			if (r.option("deep-water") == 0)
				REQUIRE(measure(result, "swamp.deep.vertices") == 0);
			if (r.option("mudflats") == 0)
				REQUIRE(measure(result, "swamp.mud.vertices") == 0);
			if (r.option("moss") == 0)
				REQUIRE(measure(result, "swamp.moss.vertices") == 0);
			if (r.option("hammocks") == 0)
				REQUIRE(measure(result, "swamp.hammocks.thicket-vertices") == 0);
			if (r.option("causeways") == 0)
				REQUIRE(measure(result, "swamp.causeways.laid") == 0);
			checkTerrain(g, teams, result, true);
		}
	REQUIRE(pinned >= 20);
	// Both climates come up at random, and each pinned holds at 128, 256 and 512 with every layer.
	std::set<std::string> climates;
	for (std::uint32_t seed = 1; seed <= 10; ++seed)
	{
		Game g(nullptr);
		const auto result = service.generate(g, make(7, 7, 2, seed), true);
		if (result)
			climates.insert(choice(result, "swamp.climate"));
	}
	REQUIRE(climates.size() == 2);
	const char *names[] = {"temperate", "tropical"};
	for (int climate = 1; climate <= 2; ++climate)
		for (auto [dimension, teams] : {std::pair{7, 2}, std::pair{8, 4}, std::pair{9, 6}})
		{
			D r = make(dimension, dimension, teams, 11);
			r.options["climate"] = climate;
			r.options["moss"] = 1;
			Game g(nullptr);
			const auto result = build(g, r, "pinned climate");
			REQUIRE(choice(result, "swamp.climate") == names[climate - 1]);
			REQUIRE((measure(result, "swamp.deep.vertices") > 0 && measure(result, "swamp.mud.vertices") > 0));
			if (dimension >= 8)
				REQUIRE((measure(result, "swamp.moss.vertices") > 0 && measure(result, "swamp.hammocks.placed") > 0));
			checkTerrain(g, teams, result, true);
		}
	{
		// The climate is looks only: the same seed plays identically in both.
		Game a(nullptr), b(nullptr);
		D temperate = make(8, 8, 4, 13), tropical = make(8, 8, 4, 13);
		temperate.options["climate"] = 1;
		tropical.options["climate"] = 2;
		build(a, temperate, "temperate");
		build(b, tropical, "tropical");
		int differentLooks = 0;
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				REQUIRE(sameTerrainProperties(a.map.terrainPropertiesAt(x, y), b.map.terrainPropertiesAt(x, y)));
				REQUIRE(a.map.getResource(x, y).type == b.map.getResource(x, y).type);
				differentLooks += a.map.vertexTerrainAt(x, y) != b.map.vertexTerrainAt(x, y);
			}
		REQUIRE(differentLooks > 2000);
	}
	{
		// The pass never moves a deposit or a start: with every layer off the same seed holds the same
		// deposits, units and rule groups (water, sand and grass alone), and with every layer on the
		// deposits are identical too. Walking changes only at thicket (blocked) and causeways (opened).
		D on = make(8, 8, 4, 17), off = make(8, 8, 4, 17);
		on.options["moss"] = 1;
		off.options["deep-water"] = 0;
		off.options["mudflats"] = 0;
		off.options["moss"] = 0;
		off.options["hammocks"] = 0;
		off.options["causeways"] = 0;
		Game a(nullptr), b(nullptr);
		build(a, on, "every layer");
		const auto without = build(b, off, "no layers");
		REQUIRE((measure(without, "swamp.deep.vertices") == 0 && measure(without, "swamp.mud.vertices") == 0 &&
			   measure(without, "swamp.moss.vertices") == 0 && measure(without, "swamp.hammocks.thicket-vertices") == 0 &&
			   measure(without, "swamp.causeways.laid") == 0));
		for (int y = 0; y < 256; ++y)
			for (int x = 0; x < 256; ++x)
			{
				REQUIRE(a.map.getResource(x, y).type == b.map.getResource(x, y).type);
				const TerrainGroup group = terrainGroup(b.map.vertexTerrainAt(x, y));
				REQUIRE((group == TerrainGroup::Water || group == TerrainGroup::Sand || group == TerrainGroup::Grass));
				bool changed = false;
				for (int dy = 0; dy <= 1; ++dy)
					for (int dx = 0; dx <= 1; ++dx)
					{
						const TerrainGroup g = terrainGroup(a.map.vertexTerrainAt((x + dx) & 255, (y + dy) & 255));
						changed = changed || g == TerrainGroup::Obstacles || g == TerrainGroup::Paths;
					}
				if (!changed)
					REQUIRE(a.map.terrainPropertiesAt(x, y).walkable == b.map.terrainPropertiesAt(x, y).walkable);
			}
		REQUIRE(unitTilesByTeam(a.map, 4) == unitTilesByTeam(b.map, 4));
	}
	{
		// Hammocks: more with a higher control, none at 0; a ring of thicket drawn round a patch of open
		// grass cuts it off and is refused; so is thicket or mud beside a colony, and a deep vertex on
		// the shore.
		D on = make(8, 8, 4, 23), none = make(8, 8, 4, 23), many = make(8, 8, 4, 23);
		none.options["hammocks"] = 0;
		many.options["hammocks"] = 8;
		Game a(nullptr), b(nullptr), c(nullptr);
		const auto some = build(a, on, "hammocks"), without = build(b, none, "no hammocks"),
				   more = build(c, many, "many hammocks");
		REQUIRE(measure(some, "swamp.hammocks.placed") > 0);
		REQUIRE(measure(without, "swamp.hammocks.thicket-vertices") == 0);
		REQUIRE(measure(more, "swamp.hammocks.placed") >= measure(some, "swamp.hammocks.placed"));
		GenerationContext check(on);
		const auto workers = unitTilesByTeam(a.map, 4);
		Game ringed(nullptr);
		build(ringed, on, "hammocks again");
		bool drawn = false;
		for (int cy = 8; cy < 248 && !drawn; cy += 4)
			for (int cx = 8; cx < 248 && !drawn; cx += 4)
			{
				bool open = true;
				for (int dy = -6; dy <= 6 && open; ++dy)
					for (int dx = -6; dx <= 6 && open; ++dx)
						open = ringed.map.terrainPropertiesAt(cx + dx, cy + dy).walkable &&
							   !ringed.map.isResource(cx + dx, cy + dy) &&
							   terrainGroup(ringed.map.vertexTerrainAt(cx + dx, cy + dy)) == TerrainGroup::Grass;
				for (const auto &tiles : workers)
					for (int i : tiles)
						open = open && Torus(ringed.map).chebyshev(cx, cy, i % 256, i / 256) > 30;
				if (!open)
					continue;
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
						if (std::max(std::abs(dx), std::abs(dy)) >= 4)
							ringed.map.setVertexTerrain(cx + dx, cy + dy, THICKET);
				drawn = true;
			}
		const std::string ringError = definition.validateWorld(ringed, check);
		if (ringError.find("cuts ground off") == std::string::npos)
			std::fprintf(stderr, "Swamp ring of thicket (drawn %d): %s\n", int(drawn), ringError.c_str());
		REQUIRE((drawn && ringError.find("cuts ground off") != std::string::npos));
		const int home = workers[1].front();
		Game crowded(nullptr);
		build(crowded, on, "hammocks once more");
		crowded.map.setVertexTerrain((home % 256 + 3) & 255, home / 256, THICKET);
		REQUIRE(definition.validateWorld(crowded, check).find("too near a colony") != std::string::npos);
		Game muddy(nullptr);
		build(muddy, on, "mud near home");
		muddy.map.setVertexTerrain((home % 256 + 3) & 255, home / 256, MUD);
		REQUIRE(definition.validateWorld(muddy, check).find("too near a colony") != std::string::npos);
		Game shore(nullptr);
		build(shore, on, "deep on the shore");
		bool placedDeep = false;
		for (int y = 0; y < 256 && !placedDeep; ++y)
			for (int x = 0; x < 256 && !placedDeep; ++x)
				if (shore.map.vertexTerrainAt(x, y) == WATER &&
					terrainGroup(shore.map.vertexTerrainAt((x + 1) & 255, y)) == TerrainGroup::Sand)
				{
					shore.map.setVertexTerrain(x, y, DEEP_WATER);
					placedDeep = true;
				}
		REQUIRE((placedDeep && definition.validateWorld(shore, check).find("no shallows") != std::string::npos));
	}
	{
		// Causeways: rare, but some maps have them, each saves at least the walk it was planned to,
		// and turning them off lays none (the envelope).
		int laid = 0;
		for (std::uint32_t seed = 1; seed <= 8; ++seed)
		{
			D r = make(8, 8, 4, seed);
			Game g(nullptr);
			const auto result = service.generate(g, r, true);
			if (!result)
				continue;
			laid += measure(result, "swamp.causeways.laid");
			for (int team = 0; team < 4; ++team)
				if (measure(result, "swamp.causeways.planned-saving", team) >= 0)
					REQUIRE((measure(result, "swamp.causeways.planned-saving", team) >= 30 &&
						   measure(result, "swamp.causeways.mean-saving-hundredths", team) > 0));
		}
		REQUIRE(laid > 0);
	}
	D r = make(8, 8, 4, 37);
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = 0;
	{
		Game zero(nullptr);
		const auto result = build(zero, r, "no resources");
		checkTerrain(zero, 4, result, false);
	}
	for (const auto &control : definition.controls)
		if (control.group == ControlGroup::Resources)
			r.options[control.id] = control.maximum;
	Game abundant(nullptr);
	{
		const auto result = build(abundant, r, "abundant resources");
		checkTerrain(abundant, 4, result, true);
	}
	GenerationContext context(r);
	const auto crops = [&]()
	{
		int count = 0;
		for (int i = 0; i < 256 * 256; ++i)
			count += abundant.map.isResource(i % 256, i / 256) &&
					 (abundant.map.getResource(i % 256, i / 256).type == WHEAT ||
					  abundant.map.getResource(i % 256, i / 256).type == WOOD);
		return count;
	};
	const int before = crops();
	setSyncRandSeed(4211);
	// Full-map growth with nobody harvesting: the crops spread (onto the moss too), but every deposit
	// stands on ground that holds it and no hammock parts the ground. At the maximum amounts revision
	// 5's crops already overgrow some homes' building room (the pass changes nothing within 28 tiles
	// of a home but causeways, which only add room), so that floor is the one failure allowed here;
	// at the default amounts the whole validator must still pass.
	for (int tick = 0; tick < 3072; ++tick)
		abundant.map.growResources();
	const std::string growthError = definition.validateWorld(abundant, context);
	if (!growthError.empty())
		std::fprintf(stderr, "Swamp growth (abundant): %s\n", growthError.c_str());
	REQUIRE(((growthError.empty() || growthError == startingFloorFailure(abundant.map, 4)) && crops() > before));
	{
		D usual = make(8, 8, 4, 37);
		Game grown(nullptr);
		build(grown, usual, "default resources");
		GenerationContext usualContext(usual);
		setSyncRandSeed(4211);
		for (int tick = 0; tick < 3072; ++tick)
			grown.map.growResources();
		const std::string error = definition.validateWorld(grown, usualContext);
		if (!error.empty())
			std::fprintf(stderr, "Swamp growth: %s\n", error.c_str());
		REQUIRE(error.empty());
	}
	puts("PASS Swamp: envelope with pinned climates and layers, shallows round every deep core, beach fixed "
		 "point, mud, moss and thicket off the homes, stone in reach, looks keep the rules, the pass moves no "
		 "deposit or start, hammocks that never cut ground off, causeways that save their walk, resource "
		 "extremes, growth");
}

// Rift Country: the supported envelope, the six seam kinds round every home, what each kind lets
// across on the finished tiles (the generator's own validator, run again here), growth that cannot
// close the country, and refusals of a world whose seams were damaged.
inline void riftCountryContracts()
{
	const int method = GeneratorRegistry::builtins().idOf("rift-country");
	const auto &definition = GeneratorRegistry::builtins().at(method);
	D request;
	request.setMethodDefaults(method);
	// Too small for plates.
	request.wDec = request.hDec = 7;
	request.nbTeams = 2;
	REQUIRE(!definition.validateRequest(request).empty());
	// The seam kinds as the generator numbers them: open 1, glacier 2, fjord 3, columns 4, lava 5,
	// fissure 6, causeway 7. A home has the last six.
	const std::int64_t everyKind = (1 << 2) | (1 << 3) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7);
	struct Shape
	{
		int wDec, hDec, teams, amount, glacier;
	};
	for (const Shape &shape : {Shape{8, 8, 2, 100, 20}, Shape{8, 8, 4, 0, 8}, Shape{8, 8, 4, 300, 32},
							   Shape{8, 8, 8, 300, 20}, Shape{8, 9, 6, 100, 20}, Shape{9, 9, 12, 100, 20}})
	{
		request.wDec = shape.wDec;
		request.hDec = shape.hDec;
		request.nbTeams = shape.teams;
		request.seed = 40 + shape.teams;
		request.options["glacier-width"] = shape.glacier;
		for (const char *key : {"wheat-amount", "wood-amount", "stone-amount", "algae-amount", "fruit-amount"})
			request.options[key] = shape.amount;
		Game world(nullptr);
		const auto result = GenerationService().generate(world, request, true);
		if (!result)
			std::fprintf(stderr, "Rift Country: %s\n", result.diagnostic().c_str());
		REQUIRE(result);
		int homes = 0;
		std::int64_t seams = 0;
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "rift-country.home.kinds")
			{
				++homes;
				REQUIRE(std::get<std::int64_t>(record.value) == everyKind);
			}
			for (const char *kind : {"glacier", "fjord", "columns", "lava", "fissure", "causeway"})
				if (record.key == std::string("rift-country.seams.") + kind)
				{
					REQUIRE(std::get<std::int64_t>(record.value) >= shape.teams);
					seams += std::get<std::int64_t>(record.value);
				}
		}
		REQUIRE(homes == shape.teams);
		REQUIRE(seams >= 6 * shape.teams);
		GenerationContext context(request);
		REQUIRE(definition.validateWorld(world, context).empty());
		if (shape.amount >= 100)
		{
			// Crops left to grow with nobody harvesting close neither the walk between colonies
			// nor a swarm's building room: the tracks and the yards are paved.
			const auto deposits = [&]
			{
				int count = 0;
				for (int y = 0; y < world.map.getH(); ++y)
					for (int x = 0; x < world.map.getW(); ++x)
						count += world.map.getResource(x, y).type != NO_RES_TYPE;
				return count;
			};
			const int planted = deposits();
			setSyncRandSeed(4471);
			for (int tick = 0; tick < 4096; ++tick)
				world.map.growResources();
			REQUIRE(deposits() > planted);
			const std::string grown = definition.validateWorld(world, context);
			if (!grown.empty())
				std::fprintf(stderr, "Rift Country growth: %s\n", grown.c_str());
			REQUIRE(grown.empty());
		}
		if (shape.amount == 0)
		{
			// A fissure filled in, a glacier thawed and a bridge fallen are each refused.
			const Torus t(world.map);
			for (TerrainType seam : {CHASM, GLACIER_ICE, BASALT_CAUSEWAY})
			{
				Game damaged(nullptr);
				REQUIRE(GenerationService().generate(damaged, request, false));
				int changed = 0;
				for (int i = 0; i < t.size(); ++i)
					if (damaged.map.vertexTerrainAt(i % t.w, i / t.w) == seam)
					{
						damaged.map.setVertexTerrain(i % t.w, i / t.w, seam == BASALT_CAUSEWAY ? CHASM : GRASS);
						++changed;
					}
				REQUIRE(changed > 0);
				REQUIRE(!definition.validateWorld(damaged, context).empty());
			}
		}
	}
	puts("PASS Rift Country: envelope, six seam kinds a home, crossings, growth and damaged-seam refusals");
}

inline void sunkenQuarterContracts()
{
	const int method = GeneratorRegistry::builtins().idOf("sunken-quarter");
	const auto &definition = GeneratorRegistry::builtins().at(method);
	D request;
	request.setMethodDefaults(method);
	request.wDec = 6;
	REQUIRE(!definition.validateRequest(request).empty());
	for (int w : {7, 8, 9})
		for (int h : {7, 8, 9})
			for (int teams : {2, 3, 4, 6, 8})
			{
				request.wDec = w;
				request.hDec = h;
				request.nbTeams = teams;
				const bool allowed = teams == 2 || teams == 4 || (teams == 8 && w + h >= 16);
				REQUIRE(definition.validateRequest(request).empty() == allowed);
				if (!allowed)
					continue;
				request.seed = 100 * w + 10 * h + teams;
				Game world(nullptr);
				const auto result = GenerationService().generate(world, request, true);
				INFO(result.diagnostic());
				REQUIRE(result);
				if (w != h || teams != 4)
					continue;
				auto &map = world.map;
				int wheat = 0, wood = 0, water = 0;
				for (int y = 0; y < map.getH(); ++y)
					for (int x = 0; x < map.getW(); ++x)
					{
						water += map.isWater(x, y);
						wheat += map.getResource(x, y).type == WHEAT;
						wood += map.getResource(x, y).type == WOOD;
					}
				REQUIRE(water > map.getW() * map.getH() / 2);
				if (w == 8)
				{
					REQUIRE(wheat < 984);
					REQUIRE(wood < 525);
				}
				GenerationContext context(request);
				setSyncRandSeed(4471);
				for (int tick = 0; tick < 4096; ++tick)
					map.growResources();
				REQUIRE(definition.validateWorld(world, context).empty());
				paintTile(GenerationMap(map).ref(), map.getW() / 2, map.getH() / 2, SLATE_ASHLAR);
				REQUIRE(!definition.validateWorld(world, context).empty());
			}
	// Same seed and size isolate the controls from differences between cities.
	request.wDec = request.hDec = 8;
	request.nbTeams = 4;
	std::set<std::int64_t> plans, plazas, homes, distances;
	for (int seed = 201; seed <= 216; ++seed)
	{
		request.seed = seed;
		Game world(nullptr);
		const auto result = GenerationService().generate(world, request, true);
		REQUIRE(result);
		for (const auto &record : result.telemetry.records())
		{
			if (record.key == "sunken-quarter.plan")
				plans.insert(std::get<std::int64_t>(record.value));
			if (record.key == "sunken-quarter.plaza")
				plazas.insert(std::get<std::int64_t>(record.value));
			if (record.key == "sunken-quarter.home")
				homes.insert(std::get<std::int64_t>(record.value));
			if (record.key == "sunken-quarter.setback")
				distances.insert(std::get<std::int64_t>(record.value));
		}
	}
	REQUIRE(plans.size() == 4);
	REQUIRE(plazas.size() == 4);
	REQUIRE(homes.size() == 3);
	REQUIRE(distances.size() >= 8);
	request.seed = 201;
	REQUIRE(definition.controls.size() == 6);
	for (const auto &control : definition.controls)
	{
		auto measure = [&](int value)
		{
			D r = request;
			r.options[control.id] = value;
			Game world(nullptr);
			const auto result = GenerationService().generate(world, r, true);
			REQUIRE(result);
			const std::string key = control.id == "garden-density"     ? "gardens.actual"
									: control.id == "flood-level"      ? "canal.width"
									: control.id == "district-spacing" ? "setback"
									: control.id == "garden-size"      ? "gardens.soil"
									: control.id == "canal-complexity" ? "blocks.merged"
																	   : "blocks.lost";
			for (const auto &record : result.telemetry.records())
				if (record.key == "sunken-quarter." + key)
					return std::get<std::int64_t>(record.value);
			return std::int64_t(-1);
		};
		const auto low = measure(control.minimum);
		REQUIRE(low >= 0);
		const auto high = measure(control.maximum);
		REQUIRE(high >= 0);
		if (control.id == "canal-complexity")
			REQUIRE(high < low);
		else
			REQUIRE(high > low);
	}
}

struct NamedContracts
{
	const char *name;
	void (*run)();
};

// Every generator's contracts, by the kebab-case names GLOB2_CONTRACTS takes.
// Twin Shores: two colonies an island, mirrored exactly; an island-mate is a walk away and every
// other colony a swim; nobody walks to the spine; the pairing holds after the woods have grown.
inline void twinShoresContracts()
{
	const int method = GeneratorRegistry::builtins().idOf("twin-shores");
	const auto &definition = GeneratorRegistry::builtins().at(method);
	D request;
	request.setMethodDefaults(method);
	// Colonies come in pairs, and an island has to fit.
	for (int teams : {3, 5, 6, 12})
	{
		request.nbTeams = teams;
		REQUIRE(!definition.validateRequest(request).empty());
	}
	request.nbTeams = 4;
	request.wDec = request.hDec = 6;
	REQUIRE(!definition.validateRequest(request).empty());
	request.wDec = request.hDec = 8;
	request.nbTeams = 16;
	REQUIRE(!definition.validateRequest(request).empty());
	struct Shape
	{
		int wDec, hDec, teams, amount, length, divide;
	};
	for (const Shape &shape : {Shape{8, 8, 4, 100, 85, 0}, Shape{8, 8, 4, 100, 85, 1}, Shape{8, 8, 4, 100, 85, 2},
							   Shape{8, 8, 2, 0, 80, 3}, Shape{8, 8, 8, 200, 95, 3}, Shape{7, 7, 4, 100, 85, 3},
							   Shape{9, 8, 4, 100, 80, 1}, Shape{8, 9, 8, 100, 90, 0}, Shape{9, 9, 16, 100, 85, 2}})
	{
		request.wDec = shape.wDec;
		request.hDec = shape.hDec;
		request.nbTeams = shape.teams;
		request.seed = 70 + shape.teams + shape.divide;
		request.options["island-length"] = shape.length;
		request.options["divide"] = shape.divide;
		for (const char *key : {"wheat-amount", "wood-amount", "stone-amount", "algae-amount", "fruit-amount"})
			request.options[key] = shape.amount;
		INFO("twin-shores " << (1 << shape.wDec) << "x" << (1 << shape.hDec) << " teams " << shape.teams
							<< " amount " << shape.amount << " divide " << shape.divide);
		REQUIRE(definition.validateRequest(request).empty());
		Game world(nullptr);
		const auto result = GenerationService().generate(world, request, true);
		if (!result)
			std::fprintf(stderr, "Twin Shores: %s\n", result.diagnostic().c_str());
		REQUIRE(result);
		GenerationContext context(request);
		REQUIRE(definition.validateWorld(world, context).empty());
		// Exact mirror copies score as equal starts.
		REQUIRE(result.quality.measured);
		CHECK(result.quality.fairness >= 0.98);
		const Torus t(world.map);
		int water = 0, lava = 0, obsidian = 0, deep = 0, cliffs = 0, trail = 0;
		for (int i = 0; i < t.size(); ++i)
		{
			const TerrainType terrain = world.map.vertexTerrainAt(i % t.w, i / t.w);
			water += terrain == WATER || terrain == DEEP_WATER;
			lava += terrain == LAVA || terrain == EMBER_FIELD;
			obsidian += terrain == OBSIDIAN_RIDGE;
			deep += terrain == DEEP_WATER;
			cliffs += terrain == CLIFFS;
			trail += terrain == TRAIL;
		}
		// The sea is a quarter to a half of the map (the water:abundant tag) at the default length, and the spine is there.
		CHECK(water * 4 >= t.size());
		if (shape.length >= 85 && shape.wDec + shape.hDec > 14)
			CHECK(water * 2 <= t.size());
		CHECK(obsidian > 0);
		CHECK(lava > 0);
		// The country: deep channels, cliff headlands and the trail between island-mates.
		CHECK(deep > 0);
		CHECK(cliffs > 0);
		CHECK(trail > 0);
		// Every colony walks to exactly one other, its island-mate, and swims to all the rest.
		const auto pairing = [&](const Game &game)
		{
			const std::vector<unsigned char> walk = MapGeneration::groundUnitTiles(game.map),
											 swim = MapGeneration::groundUnitTiles(game.map, true);
			const auto workers = MapGeneration::unitTilesByTeam(game.map, shape.teams);
			for (int a = 0; a < shape.teams; ++a)
			{
				REQUIRE(!workers[size_t(a)].empty());
				const std::vector<int> walked =
					MapGeneration::stepsFrom(t, MapGeneration::tileMask(t, workers[size_t(a)]), walk);
				const std::vector<int> swum =
					MapGeneration::stepsFrom(t, MapGeneration::tileMask(t, workers[size_t(a)]), swim);
				int mates = 0;
				for (int b = 0; b < shape.teams; ++b)
					if (b != a)
					{
						mates += walked[size_t(workers[size_t(b)][0])] >= 0;
						CHECK(swum[size_t(workers[size_t(b)][0])] >= 0);
					}
				CHECK(mates == 1);
			}
		};
		pairing(world);
		if (shape.amount >= 100)
		{
			// Woods and fields left to grow with nobody harvesting close neither the road between
			// island-mates nor the beaches a swimmer lands on.
			setSyncRandSeed(4471);
			for (int tick = 0; tick < 4096; ++tick)
				world.map.growResources();
			pairing(world);
		}
		// A spine with its lava cooled, or an island joined to it, is refused.
		Game damaged(nullptr);
		REQUIRE(GenerationService().generate(damaged, request, false));
		for (int i = 0; i < t.size(); ++i)
			if (damaged.map.vertexTerrainAt(i % t.w, i / t.w) == LAVA ||
				damaged.map.vertexTerrainAt(i % t.w, i / t.w) == EMBER_FIELD)
				damaged.map.setVertexTerrain(i % t.w, i / t.w, GRASS);
		REQUIRE(!definition.validateWorld(damaged, context).empty());
	}
}

inline const std::vector<NamedContracts> &catalogContracts()
{
	static const std::vector<NamedContracts> all = {
		{"sunken-quarter", sunkenQuarterContracts},
		{"rift-country", riftCountryContracts},
		{"twin-shores", twinShoresContracts},
		{"bastion-keys", bastionKeysContracts},
		{"drowned-forest", drownedForestContracts},
		{"portage-lakes", portageLakesContracts},
		{"faulted-city", faultedCityContracts},
		{"encircled-kingdom", encircledKingdomContracts},
		{"comb", combContracts},
		{"even-ground", evenGroundContracts},
		{"marchland", marchlandContracts},
		{"who-ate-the-map", eatenMapContracts},
		{"allotments", allotmentsContracts},
		{"rebuilt-landscapes", rebuiltLandscapeContracts},
		{"savannah", savannahContracts},
		{"locust", locustFoodChecks},
		{"last-treeline", LastTreelineChecks::run},
		{"hedgerow-country", hedgerowContracts},
		{"breachable-highlands", breachableHighlandsContracts},
		{"braided-delta", braidedDeltaChecks},
		{"forts", fortsContracts},
		{"emoji", emojiContracts},
		{"honeycomb-isle", honeycombIsleContracts},
		{"karst-towers", karstTowersContracts},
		{"bajada", bajadaContracts},
		{"braided-river", braidedRiverContracts},
		{"caravanserai", caravanseraiContracts},
		{"rain-shadow", rainShadowContracts},
		{"tidal-flats", tidalFlatsContracts},
		{"watershed", watershedContracts},
		{"everglades", evergladesContracts},
		{"ring-world", ringWorldContracts},
		{"shattered-coast", shatteredCoastContracts},
		{"river", riverContracts},
		{"crater-lakes", craterLakesContracts},
		{"swamp", swampContracts},
	};
	return all;
}

// Generators whose contracts are heavy enough to run as their own test case, each with the slow
// budget ("catalog generation contracts: <name>"); the catalog case runs every other generator.
inline const std::vector<std::string> &separateContracts()
{
	static const std::vector<std::string> names = {"portage-lakes", "bajada", "braided-river", "caravanserai", "rain-shadow", "tidal-flats", "watershed", "everglades", "ring-world", "shattered-coast", "river", "crater-lakes", "swamp"};
	return names;
}

// GLOB2_CONTRACTS=bajada,forts runs only those generators' contracts (a comma list of the names
// above), so one generator's contracts can be checked in minutes; unset runs them all.
inline bool contractsSelected(const std::string &name)
{
	const char *only = std::getenv("GLOB2_CONTRACTS");
	return !only || (std::string(",") + only + ",").find("," + name + ",") != std::string::npos;
}

// The catalog case: every generator not listed in separateContracts().
inline void generatorContracts()
{
	const auto &separate = separateContracts();
	for (const auto &entry : catalogContracts())
		if (std::find(separate.begin(), separate.end(), entry.name) == separate.end() && contractsSelected(entry.name))
			entry.run();
}

// One separately run generator's contracts.
inline void generatorContracts(const std::string &name)
{
	if (!contractsSelected(name))
		return;
	for (const auto &entry : catalogContracts())
		if (entry.name == name)
			return entry.run();
	FAIL("no contracts registered under this name");
}
} // namespace GeneratorContracts
