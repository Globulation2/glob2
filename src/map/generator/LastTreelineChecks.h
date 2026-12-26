// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Checks report through doctest (REQUIRE), so only test code may include this header.
#include "Glob2Test.h"
#include "GenerationWorld.h"
#include "Map.h"
#include "MapGeneratorFrameworkChecks.h"
#include <vector>
#include <array>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include "GenerationService.h"
#include "GeneratorRegistry.h"
#include "Growth.h"
#include "Sketch.h"
#include <chrono>
#include <cstdio>
#include <ctime>

namespace LastTreelineChecks
{
inline GenerationRequest request(unsigned seed = 71)
{
	GenerationRequest r;
	r.setMethodDefaults(GeneratorRegistry::builtins().idOf("last-treeline"));
	r.wDec = r.hDec = 8;
	r.nbTeams = 4;
	r.seed = seed;
	return r;
}
inline void run()
{
	using namespace MapGeneration;
	GenerationService service;
	auto r = request();
	const auto &definition = GeneratorRegistry::builtins().at(r.method);
	for (int w : {7, 8, 9})
		for (int h : {7, 8, 9})
			for (int teams : {2, 3, 4, 6, 8, 12})
			{
				if (teams > (std::min(w, h) == 7 ? 4 : std::min(w, h) == 8 ? 8 : 12))
					continue;
				auto shape = r;
				shape.wDec = w;
				shape.hDec = h;
				shape.nbTeams = teams;
				shape.nbWorkers = 1 + (teams + w + h) % 8;
				Game game(nullptr);
				const auto result = service.generate(game, shape);
				if (!result)
					std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
				REQUIRE(result);
			}
	for (int teams : {1, 5, 9, 13})
	{
		auto bad = r;
		bad.nbTeams = teams;
		bad.wDec = bad.hDec = teams == 5 ? 7 : teams == 9 ? 8 : 9;
		REQUIRE(!definition.validateRequest(bad).empty());
	}
	for (int side : {6, 10})
	{
		auto bad = r;
		bad.nbTeams = 2;
		bad.wDec = side;
		REQUIRE(!definition.validateRequest(bad).empty());
	}
	Game plain(nullptr), traced(nullptr);
	REQUIRE(service.generate(plain, r));
	const auto trace = service.generate(traced, r, true);
	REQUIRE((trace && mapFingerprint(plain) == mapFingerprint(traced)));
	Game repeated(nullptr);
	const auto again = service.generate(repeated, r, true);
	REQUIRE((again && mapFingerprint(repeated) == mapFingerprint(traced)));
	REQUIRE(trace.telemetry.records().size() == again.telemetry.records().size());
	for (size_t k = 0; k < trace.telemetry.records().size(); ++k)
	{
		const auto &a = trace.telemetry.records()[k], &b = again.telemetry.records()[k];
		REQUIRE((a.key == b.key && a.value == b.value && a.subject == b.subject));
	}
	for (int amount : {0, 300})
		for (int depth : {12, 14, 16})
			for (int level : {0, 1, 2})
		{
			auto extreme = r;
			extreme.options["woodland-depth"] = depth;
			extreme.options["lake-level"] = level;
			for (const auto &control : definition.controls)
				if (control.group == ControlGroup::Resources)
					extreme.options[control.id] = amount;
			Game game(nullptr);
			const auto result = service.generate(game, extreme);
			if (!result)
				std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
			REQUIRE(result);
		}
	// The amount extremes on other seeds and on the tightest and the most crowded rings.
	for (unsigned seed : {2u, 5u, 71u, 100843u})
		for (int amount : {0, 300})
			for (const auto &shape : {std::array<int, 2>{7, 3}, std::array<int, 2>{7, 4},
									  std::array<int, 2>{8, 4}, std::array<int, 2>{8, 8}})
			{
				auto extreme = request(seed);
				extreme.wDec = extreme.hDec = shape[0];
				extreme.nbTeams = shape[1];
				for (const auto &control : definition.controls)
					if (control.group == ControlGroup::Resources)
						extreme.options[control.id] = amount;
				Game game(nullptr);
				const auto result = service.generate(game, extreme);
				if (!result)
					std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
				REQUIRE(result);
			}
	// Wood is the bounded crop, and its containment is visible terrain: even after long
	// unattended growth no tree stands outside the grass its grove began on. Wheat is free.
	// Finite starter trees must be unchanged without harvesters.
	const Torus t(plain.map);
	TerrainSketch terrain(t.size());
	for (int i = 0; i < t.size(); ++i)
		terrain[i] = plain.map.vertexTerrainAt(i % t.w, i / t.w);
	const auto fertility = cropGrowthField(terrain, t);
	std::vector<unsigned char> renewable(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
	{
		const int type = plain.map.getResource(i % t.w, i / t.w).type;
		renewable[i] = type == WOOD && fertility.at(i % t.w, i / t.w) > 0;
	}
	const auto envelope = floodFrom(t, renewable, pureTiles(plain.map, GRASS));
	// The envelope is the groves and nothing more: were one unsealed, the flood would take the
	// open country and every later containment check would pass for nothing.
	int enclosed = 0;
	for (int i = 0; i < t.size(); ++i)
		enclosed += envelope.steps[i] >= 0;
	REQUIRE((enclosed >= 4 * 40 && enclosed < 4 * 420));
	std::vector<int> finite;
	std::vector<int> finiteTypes(t.size(), NO_RES_TYPE);
	for (int i = 0; i < t.size(); ++i)
		if (plain.map.getResource(i % t.w, i / t.w).type == WOOD &&
			fertility.at(i % t.w, i / t.w) == 0)
		{
			finite.push_back(i);
			finiteTypes[i] = plain.map.getResource(i % t.w, i / t.w).type;
		}
	REQUIRE(std::count(finiteTypes.begin(), finiteTypes.end(), WOOD) >= 48 * 4);
	for (int tick = 0; tick < 2048; ++tick)
		plain.map.growResources();
	for (int i = 0; i < t.size(); ++i)
	{
		const int type = plain.map.getResource(i % t.w, i / t.w).type;
		if (type == WOOD)
			REQUIRE((envelope.steps[i] >= 0 ||
				   std::find(finite.begin(), finite.end(), i) != finite.end()));
		// And the free wheat has not come in.
		if (type == WHEAT)
			REQUIRE(envelope.steps[i] < 0);
	}
	for (int i : finite)
		REQUIRE(plain.map.getResource(i % t.w, i / t.w).type == finiteTypes[i]);
	GenerationContext context(r);
	REQUIRE(definition.validateWorld(plain, context).empty());
	// Fault injection: a watered tree outside the groves must be rejected.
	bool changed = false;
	for (int i = 0; i < t.size() && !changed; ++i)
		if (traced.map.getResource(i % t.w, i / t.w).type == WHEAT)
		{
			traced.map.setNoResource(i % t.w, i / t.w, 1);
			traced.map.setResourceByIndex(i % t.w, i / t.w, WOOD, 1);
			changed = true;
		}
	REQUIRE((changed && definition.validateWorld(traced, context) ==
						"Renewable wood was planted outside the shoreline groves."));
	// And wheat inside a grove: the seal keeps it out, so finding it there is a fault.
	{
		Game sown(nullptr);
		REQUIRE(service.generate(sown, r));
		bool swapped = false;
		for (int i = 0; i < t.size() && !swapped; ++i)
			if (sown.map.getResource(i % t.w, i / t.w).type == WOOD &&
				fertility.at(i % t.w, i / t.w) > 0)
			{
				sown.map.setNoResource(i % t.w, i / t.w, 1);
				sown.map.setResourceByIndex(i % t.w, i / t.w, WHEAT, 1);
				swapped = true;
			}
		REQUIRE((swapped && definition.validateWorld(sown, context) ==
							"Wheat was planted in a shoreline grove."));
	}
	Game cleared(nullptr), irrigated(nullptr);
	REQUIRE(service.generate(cleared, r));
	REQUIRE(service.generate(irrigated, r));
	for (int i = 0; i < t.size(); ++i)
		if (cleared.map.getResource(i % t.w, i / t.w).type == WOOD &&
			fertility.at(i % t.w, i / t.w) > 0)
			cleared.map.setNoResource(i % t.w, i / t.w, 1);
	REQUIRE(definition.validateWorld(cleared, context).rfind(
				"A shoreline grove has too few living trees", 0) == 0);
	// A grass bridge out of a grove breaks its seal, and must be refused as that.
	{
		Game bridged(nullptr);
		REQUIRE(service.generate(bridged, r));
		bool built = false;
		for (int i = 0; i < t.size() && !built; ++i)
		{
			if (envelope.steps[i] < 0)
				continue;
			const int x = i % t.w, y = i / t.w;
			if (envelope.steps[t.at(x + 1, y)] >= 0 || envelope.steps[t.at(x + 2, y)] >= 0)
				continue;
			for (int dy = 0; dy <= 1; ++dy)
				for (int dx = 1; dx <= 3; ++dx)
					bridged.map.setVertexTerrain(t.x(x + dx), t.y(y + dy), GRASS);
			built = true;
		}
		REQUIRE((built && definition.validateWorld(bridged, context) ==
						  "A shoreline grove is no longer sealed from open grass."));
	}
	int tx = -1, ty = -1, vx = 0, vy = 0;
	for (int tree : finite)
	{
		for (const auto &direction : kCardinalSteps)
		{
			bool outside = true;
			for (int sign : {-1, 1})
				for (int dy = -6; dy <= 6; ++dy)
					for (int dx = -6; dx <= 6; ++dx)
						outside &=
							envelope.steps[t.at(tree % t.w + sign * 7 * direction[0] + dx,
												tree / t.w + sign * 7 * direction[1] + dy)] < 0;
			if (outside)
			{
				tx = tree % t.w;
				ty = tree / t.w;
				vx = direction[0];
				vy = direction[1];
				break;
			}
		}
		if (tx >= 0)
			break;
	}
	REQUIRE(tx >= 0);
	// Include an explicit sand rim: layBeaches erodes an unbuffered tiny pool.
	{
		auto batch = irrigated.map.editTerrain();
		for (int dy = -3; dy <= 3; ++dy)
			for (int dx = -3; dx <= 3; ++dx)
			{
				irrigated.map.setVertexTerrain(t.x(tx + 7 * vx + dx), t.y(ty + 7 * vy + dy),
											   std::abs(dx) <= 2 && std::abs(dy) <= 2 ? WATER : SAND);
				irrigated.map.setVertexTerrain(t.x(tx - 7 * vx + dx), t.y(ty - 7 * vy + dy), GRASS);
			}
	}
	irrigated.map.layBeaches();
	for (int i = 0; i < t.size(); ++i)
		terrain[i] = irrigated.map.vertexTerrainAt(i % t.w, i / t.w);
	REQUIRE(cropGrowthField(terrain, t).at(tx, ty) > 0);
	REQUIRE(definition.validateWorld(irrigated, context) ==
		   "Renewable wood was planted outside the shoreline groves.");
	puts("PASS Last Treeline: shapes, colony counts, refusals, telemetry determinism, extremes, "
		 "dry wood, sealed groves, broken seals and free wheat");
}
inline void profile()
{
	GenerationService service;
	for (const char *id : {"last-treeline", "orchard-commons"})
		for (bool telemetry : {false, true})
		{
			auto r = request();
			r.setMethodDefaults(GeneratorRegistry::builtins().idOf(id));
			r.wDec = r.hDec = 9;
			r.nbTeams = 8;
			const auto start = std::chrono::steady_clock::now();
			const auto cpu = std::clock();
			for (int k = 0; k < 20; ++k)
			{
				r.seed = 71 + k;
				Game game(nullptr);
				const auto result = service.generate(game, r, telemetry);
				if (!result)
					std::fprintf(stderr, "%s\n", result.diagnostic().c_str());
				REQUIRE(result);
			}
			std::printf(
				"PROFILE %s telemetry=%d mean_seconds=%.6f cpu_seconds=%.6f\n", id, telemetry,
				std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() /
					20,
				double(std::clock() - cpu) / CLOCKS_PER_SEC / 20);
		}
}
} // namespace LastTreelineChecks
