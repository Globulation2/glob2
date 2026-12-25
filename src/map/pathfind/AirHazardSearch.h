// SPDX-License-Identifier: GPL-3.0-or-later
// Searches over terrain that burns or stops fliers, for src/unit/UnitFlagPatrol.cpp and
// src/unit/UnitExploration.cpp only.
#pragma once

#include "Map.h"
#include "MapInternal.h"
#include "PowerOfTwo.h"
#include "field/EntrySteps.h"
#include "field/TerrainHazardCost.h"

#include <algorithm>
#include <iterator>
#include <vector>

namespace AirHazard
{
inline bool hurts(const Map& map, int x, int y) { return map.terrainPropertiesAt(x, y).airHealthQ8 < 0; }

// Whether the terrain and resources let a flier in, whatever it costs and whoever is there.
inline bool passable(const Map& map, int x, int y)
{
	return map.terrainPropertiesAt(x, y).flyable && !map.resourceBlocksAir(map.coordToIndex(x, y));
}

inline bool safe(const Map& map, int x, int y) { return passable(map, x, y) && !hurts(map, x, y); }

// The shortest way round a map of this extent; exactly half of it counts as negative.
inline int wrappedDelta(int delta, int extent)
{
	return int(powerOfTwoRemainder(unsigned(delta + extent / 2), unsigned(extent))) - extent / 2;
}

inline int columnOf(const Map& map, Uint32 index) { return int(powerOfTwoRemainder(index, unsigned(map.getW()))); }
inline int rowOf(const Map& map, Uint32 index) { return int(index / map.getW()); }

// What a flier that would rather go round than burn pays to enter a tile.
inline Uint32 waryCost(const Map& map, Uint32 index)
{
	const auto& rule = map.cellRule(index);
	return gradient_kernel::waryRouteCost(rule.airCost, rule.airRouteCost);
}

// A bucketed Dijkstra search and its result, reused to spare allocations. Step costs
// lie in [1,253], so 256 buckets never alias. MapTerrainSafety.cpp holds the same
// queue for its reverse search from many sources.
struct Flood
{
	static constexpr unsigned BUCKETS = 256;
	static constexpr Uint32 UNREACHED = ~0u;
	std::vector<Uint32> cost, from;
	std::vector<std::vector<Uint32>> buckets; // BUCKETS of them once a search has run.

	bool reached(Uint32 cell) const { return cost[cell] != UNREACHED; }

	// Leave every cell unreached, as a search from nowhere would.
	void clear(size_t size) { cost.assign(size, UNREACHED); }

	// neighbour(cell, direction) returns the next cell or UNREACHED; enter(cell) its
	// cardinal cost; stop(cell, cost) sees cells by rising cost and may end the search.
	template <class Neighbour, class Enter, class Stop>
	void run(size_t size, Uint32 start, Neighbour neighbour, Enter enter, Stop stop)
	{
		clear(size);
		from.resize(size); // Read only where cost is set.
		buckets.resize(BUCKETS);
		for (auto& bucket : buckets) bucket.clear();
		cost[start] = 0;
		buckets[0].push_back(start);
		size_t pending = 1;
		for (Uint32 current = 0; pending; ++current)
		{
			auto& bucket = buckets[current % BUCKETS];
			for (const Uint32 cell : bucket)
			{
				--pending;
				if (cost[cell] != current) continue;
				if (stop(cell, current)) return;
				for (int d = 0; d < int(std::size(tabClose)); ++d)
				{
					const Uint32 next = neighbour(cell, d);
					if (next == UNREACHED) continue;
					const auto steps = gradient_kernel::entrySteps(int(enter(next)));
					// Odd directions are cardinal: tabClose starts at the upper left corner.
					const Uint32 total = current + ((d & 1) ? steps.cardinal : steps.diagonal);
					if (total >= cost[next]) continue;
					cost[next] = total;
					from[next] = cell;
					buckets[total % BUCKETS].push_back(next);
					++pending;
				}
			}
			bucket.clear();
		}
	}
};
// Callers keep these thread_local, and Linux takes thread-local storage out of the stack
// of every thread, SDL_net's 64 KB address lookup threads included. Keep them small.
static_assert(sizeof(Flood) <= 128);

// The health, in 1/256 points, a flier loses along a searched path to a cell.
// indexOf(cell) is the map index; ticksIn(terrain, diagonal) the time a step onto it takes.
template <class IndexOf, class TicksIn>
Sint64 burnAlong(const Map& map, const Flood& path, Uint32 start, Uint32 cell, IndexOf indexOf, TicksIn ticksIn)
{
	Sint64 burn = 0;
	for (; cell != start; cell = path.from[cell])
	{
		const Uint32 before = indexOf(path.from[cell]), after = indexOf(cell);
		const auto& terrain = map.terrainPropertiesAt(after);
		if (terrain.airHealthQ8 >= 0) continue;
		const bool diagonal = columnOf(map, before) != columnOf(map, after) && rowOf(map, before) != rowOf(map, after);
		burn -= Sint64(terrain.airHealthQ8) * ticksIn(terrain, diagonal);
	}
	return burn;
}
}
