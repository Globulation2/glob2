// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Checks report through doctest (REQUIRE), so only test code may include this header.
#include "Glob2Test.h"
#include "GenerationWorld.h"
#include "Map.h"
#include "MapGeneratorContracts.h"
#include <algorithm>
#include <utility>
#include <vector>
#include <tuple>
#include <cstdint>
#include <map>
namespace GeneratorContracts
{
inline void hungryMarchesContracts()
{
	const auto &definition =
		GeneratorRegistry::builtins().at(GeneratorRegistry::builtins().idOf("hungry-marches"));
	D r;
	r.setMethodDefaults(definition.legacyId);
	r.wDec = r.hDec = 8;
	r.nbTeams = 4;
	r.seed = 101;
	GenerationService service;
	{
		Game plain(nullptr), observed(nullptr);
		REQUIRE(service.generate(plain, r));
		const auto result = service.generate(observed, r, true);
		REQUIRE((result && !result.telemetry.records().empty()));
		REQUIRE(mapFingerprint(plain) == mapFingerprint(observed));
		std::map<int, long long> reported, actual;
		int meadows = 0, boardwalk = 0;
		for (const auto &record : result.telemetry.records())
		{
			int type = -1;
			if (record.key == "hungry-marches.home.wheat" ||
				record.key == "hungry-marches.field.wheat")
				type = WHEAT;
			if (record.key == "hungry-marches.home.wood" ||
				record.key == "hungry-marches.home.copse" ||
				record.key == "hungry-marches.renewable-timber" ||
				record.key == "hungry-marches.dry-scrub")
				type = WOOD;
			if (record.key == "hungry-marches.home.stone" ||
				record.key == "hungry-marches.crag-stone")
				type = STONE;
			if (record.key == "hungry-marches.meadows")
				meadows = int(std::get<std::int64_t>(record.value));
			if (type >= 0)
				reported[type] += std::get<std::int64_t>(record.value);
		}
		for (int y = 0; y < observed.map.getH(); ++y)
			for (int x = 0; x < observed.map.getW(); ++x)
			{
				const int type = observed.map.getResource(x, y).type;
				if (type == WOOD || type == WHEAT || type == STONE)
					++actual[type];
				// The catalogue redraw: sand stands in for nothing, and fords are boardwalk.
				REQUIRE(observed.map.vertexTerrainAt(x, y) != SAND);
				boardwalk += observed.map.vertexTerrainAt(x, y) == BOARDWALK;
			}
		REQUIRE(meadows >= 2);
		REQUIRE(boardwalk > 0);
		for (int type : {WOOD, WHEAT, STONE})
			REQUIRE(reported[type] == actual[type]);
	}
	for (auto shape :
		 {std::pair{7, 7}, std::pair{7, 8}, std::pair{8, 7}, std::pair{8, 8}, std::pair{7, 9},
		  std::pair{9, 7}, std::pair{8, 9}, std::pair{9, 8}, std::pair{9, 9}})
		for (int teams : {2, 4, 12})
		{
			D request = r;
			request.wDec = shape.first;
			request.hDec = shape.second;
			request.nbTeams = teams;
			Game world(nullptr);
			const auto result = service.generate(world, request);
			if (std::min(shape.first, shape.second) == 7 && teams > 4)
				REQUIRE(result.error == GenerationError::InvalidRequest);
			else
			{
				if (!result)
					fprintf(stderr, "Hungry Marches %d/%d/%d: %s\n", shape.first, shape.second,
							teams, result.diagnostic().c_str());
				REQUIRE(result);
			}
		}
	// Largest crowded layouts must leave room for central shoreline detours.
	{
		auto request = r;
		request.wDec = request.hDec = 9;
		request.nbTeams = 12;
		request.seed = 106;
		Game world(nullptr);
		REQUIRE(service.generate(world, request));
	}
	for (int amount : {0, 200})
	{
		auto request = r;
		for (const auto &control : definition.controls)
			if (control.group == ControlGroup::Resources)
				request.options[control.id] = amount;
		Game world(nullptr);
		REQUIRE(service.generate(world, request));
		GenerationContext check(request);
		setSyncRandSeed(2026);
		for (int tick = 0; tick < 4096; ++tick)
			world.map.growResources();
		const auto error = definition.validateWorld(world, check);
		if (!error.empty())
			fprintf(stderr, "Hungry Marches growth: %s\n", error.c_str());
		REQUIRE(error.empty());
	}
	{
		Game world(nullptr);
		REQUIRE(service.generate(world, r));
		const auto fertility = Fertility::forMap(world.map, false);
		bool removed = false;
		for (int y = 0; y < world.map.getH() && !removed; ++y)
			for (int x = 0; x < world.map.getW() && !removed; ++x)
				if (world.map.getResource(x, y).type == WHEAT && !fertility.at(x, y))
				{
					world.map.setNoResource(x, y, 1);
					removed = true;
				}
		GenerationContext check(r);
		REQUIRE((removed && !definition.validateWorld(world, check).empty()));
	}
	{
		Game world(nullptr);
		REQUIRE(service.generate(world, r));
		const auto fertility = Fertility::forMap(world.map, false);
		for (int y = 0; y < world.map.getH(); ++y)
			for (int x = 0; x < world.map.getW(); ++x)
				if (world.map.getResource(x, y).type == WHEAT && fertility.at(x, y))
					world.map.setNoResource(x, y, 1);
		GenerationContext check(r);
		REQUIRE(!definition.validateWorld(world, check).empty());
	}
	// Outlying meadows are optional: none still makes a valid map, and the inner fen is unchanged.
	{
		auto request = r;
		request.options["outlying-meadows"] = 0;
		Game without(nullptr), with(nullptr);
		const auto bare = service.generate(without, request, true);
		REQUIRE(bare);
		for (const auto &record : bare.telemetry.records())
			if (record.key == "hungry-marches.meadows")
				REQUIRE(std::get<std::int64_t>(record.value) == 0);
		const auto full = service.generate(with, r, true);
		REQUIRE(full);
		REQUIRE(mapFingerprint(with) != mapFingerprint(without));
		// The fen itself is drawn the same with and without them: the same districts in the
		// same order, holding the same growing potential or slightly less.
		const auto fen = [](const GenerationTelemetry &telemetry)
		{
			std::vector<double> potential, kind;
			for (const auto &record : telemetry.records())
				if (record.key == "hungry-marches.field.growth-potential")
					potential.push_back(std::get<double>(record.value));
				else if (record.key == "hungry-marches.field.outlying")
					kind.push_back(double(std::get<std::int64_t>(record.value)));
			std::vector<double> inner;
			for (size_t k = 0; k < potential.size() && k < kind.size(); ++k)
				if (kind[k] == 0)
					inner.push_back(potential[k]);
			return inner;
		};
		const auto alone = fen(bare.telemetry), beside = fen(full.telemetry);
		REQUIRE((!alone.empty() && alone.size() == beside.size()));
		// A meadow's heath rim can hold back growth on a fen bank that faces it, a little.
		for (size_t k = 0; k < alone.size(); ++k)
			REQUIRE((beside[k] <= alone[k] && beside[k] >= alone[k] * .8));
	}
	puts("PASS Hungry Marches: supported shapes, refusal, telemetry identity, resource extremes, "
		 "late growth, finite-ration and shared-food corruption, catalogue terrain, meadows");
}
} // namespace GeneratorContracts
