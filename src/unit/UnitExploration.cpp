// SPDX-License-Identifier: GPL-3.0-or-later
// Exploring fliers on maps where air travel is routed around hazards.
//
// Ordinary exploration is memoryless: each step follows the explored map or the
// tangent around a flag. Routed steps back to a flag, and one-step detours beside a
// hazard, undo those steps, so the flier rocks between two tiles. Here it commits to
// a goal instead, kept in the saved target fields. Free exploration does so only when
// a hazard blocks it; flags on these maps are always patrolled this way.
#include "Building.h"
#include "Map.h"
#include "MapInternal.h"
#include "field/TerrainHazardCost.h"
#include "PowerOfTwo.h"
#include "gradient/MapRouting.h"
#include "Team.h"
#include "Unit.h"
#include "UnitTiming.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <utility>
#include <vector>

namespace
{
// Flags may be authored with any range. Patrols scan their whole disc, so a larger
// flag is patrolled this far around its centre; a smaller one still needs a circle.
constexpr int PATROL_MAX_RANGE = 32;
constexpr int PATROL_MIN_RANGE = 2;
// A patrol needs room to fly: this many connected safe tiles, or half the disc of a
// smaller flag. Short of that it widens past the flag's range, by at most this much,
// so that a flag inside a hazard is watched from its shore.
constexpr int PATROL_ROOM = 24;
constexpr int PATROL_MIN_ROOM = 12;
constexpr int PATROL_MAX_WIDENING = 16;
// Explorers this close to a patrol head for its safe ground instead of the nearest
// tile in range, and look this far for a way round before they cross: 160 tiles.
constexpr int PATROL_APPROACH = 16;
constexpr Uint32 PATROL_DETOUR = 1600;
// Ground in a flag's range that has faded this far is worth a detour, and a flight
// across the hazard when no safe tile overlooks it: about every 8000 ticks.
constexpr int PATROL_STALE = 128;
// When all of a patrol was seen this recently, circle it rather than sweep across.
constexpr int PATROL_FRESH = 235;
// Tiles this recently seen are not worth a trip (EXPLORED_FRESH decays every 64 ticks).
constexpr int EXPLORATION_GOAL_SEEN = 250;
// How much farther than faded ground to look for unseen ground: 20 tiles.
constexpr Uint32 EXPLORATION_SEARCH_MARGIN = 200;
// How far to look when the whole map is freshly seen: 32 tiles.
constexpr Uint32 EXPLORATION_IDLE_RADIUS = 320;
// The shortest trip worth making to freshly seen ground: 12 tiles.
constexpr Uint32 EXPLORATION_IDLE_TRIP = 120;
// The most tiles one search may visit: the whole of a 256x256 map.
constexpr int EXPLORATION_MAX_VISITS = 65536;

bool hurts(const Map& map, int x, int y) { return map.terrainPropertiesAt(x, y).airHealthQ8 < 0; }

bool passable(const Map& map, int x, int y)
{
	return map.terrainPropertiesAt(x, y).flyable && !map.resourceBlocksAir(map.coordToIndex(x, y));
}

bool safe(const Map& map, int x, int y) { return passable(map, x, y) && !hurts(map, x, y); }

int wrapped(int delta, int extent) { return int(powerOfTwoRemainder(unsigned(delta + extent / 2), unsigned(extent))) - extent / 2; }

// Bucketed Dijkstra scratch for the simulation thread; nothing survives a search.
// Step costs lie in [1,253], so 256 buckets never alias.
struct Flood
{
	static constexpr unsigned Buckets = 256;
	static constexpr Uint32 Unreached = ~0u;
	std::vector<Uint32> cost, from;
	std::array<std::vector<Uint32>, Buckets> buckets;

	// neighbour(cell, direction) returns the next cell or Unreached; enter(cell)
	// its cardinal cost; visit(cell, cost) sees cells by rising cost, true stops.
	template <class Neighbour, class Enter, class Visit>
	void run(size_t size, Uint32 start, Neighbour neighbour, Enter enter, Visit visit)
	{
		cost.assign(size, Unreached);
		from.resize(size); // Read only where cost is set.
		for (auto& bucket : buckets) bucket.clear();
		cost[start] = 0;
		buckets[0].push_back(start);
		size_t pending = 1;
		for (Uint32 current = 0; pending; ++current)
		{
			auto& bucket = buckets[current % Buckets];
			for (const Uint32 cell : bucket)
			{
				--pending;
				if (cost[cell] != current) continue;
				if (visit(cell, current)) return;
				for (int d = 0; d < UNIT_DIRECTION_COUNT; ++d)
				{
					const Uint32 next = neighbour(cell, d);
					if (next == Unreached) continue;
					const Uint32 cardinal = enter(next);
					const Uint32 total = current + ((d & 1) ? cardinal : cardinal * 14 / 10);
					if (total >= cost[next]) continue;
					cost[next] = total;
					from[next] = cell;
					buckets[total % Buckets].push_back(next);
					++pending;
				}
			}
			bucket.clear();
		}
	}
};
thread_local Flood flood, crossing, around;

// What a flier that would rather go round than burn pays to enter a tile.
Uint32 waryCost(const Map& map, Uint32 index)
{
	const auto& rule = map.cellRule(index);
	return gradient_kernel::waryRouteCost(rule.airCost, rule.airRouteCost);
}

// The health, in 1/256 points, a flier loses along a searched path to a cell.
// indexOf(cell) is the map index.
template <class IndexOf>
Sint64 burnAlong(const Map& map, const Flood& path, Uint32 start, Uint32 cell, int flySpeed, IndexOf indexOf)
{
	Sint64 burn = 0;
	for (; cell != start; cell = path.from[cell])
	{
		const auto& terrain = map.terrainPropertiesAt(indexOf(cell));
		if (terrain.airHealthQ8 >= 0) continue;
		const Uint32 before = indexOf(path.from[cell]), after = indexOf(cell);
		const bool diagonal = powerOfTwoRemainder(before, unsigned(map.getW())) != powerOfTwoRemainder(after, unsigned(map.getW()))
			&& before / map.getW() != after / map.getW();
		const int speed = std::max(1, unitActionStepSpeed(unitTerrainMovementSpeed(flySpeed, terrain.airSpeedQ8), FLY, diagonal, diagonal));
		burn -= Sint64(terrain.airHealthQ8) * ((UNIT_DELTA_QUANTUM + speed - 1) / speed);
	}
	return burn;
}
thread_local std::vector<Uint32> islands, islandSize, islandStack;
thread_local std::vector<Uint16> overlooks; // How many faded tiles each tile would show.
thread_local std::vector<int> stretches;

// Unit directions: 0 is the upper left corner, then clockwise; odd ones are cardinal.
constexpr int stepX[UNIT_DIRECTION_COUNT] = {-1, 0, 1, 1, 1, 0, -1, -1};
constexpr int stepY[UNIT_DIRECTION_COUNT] = {-1, -1, -1, 0, 1, 1, 1, 0};

// Sixteen bearings around a flag, scaled by 1024.
constexpr int bearing[16][2] = {
	{1024, 0}, {946, 392}, {724, 724}, {392, 946}, {0, 1024}, {-392, 946}, {-724, 724}, {-946, 392},
	{-1024, 0}, {-946, -392}, {-724, -724}, {-392, -946}, {0, -1024}, {392, -946}, {724, -724}, {946, -392}};
int along(int component, int radius)
{
	const int scaled = component * radius;
	return (scaled + (scaled < 0 ? -512 : 512)) / 1024;
}
}

// The radius an explorer patrols around its flag, or 0 when the ordinary orbit applies.
// That orbit relies on direct flight aiming at the flag whenever it drifts out of range.
// Where air is routed instead, the route ends at the nearest tile in range, so every
// flag on such a map needs a patrol, hazards nearby or not.
int Unit::routedPatrolRadius() const
{
	const Map& map = *owner->map;
	if (!performance[FLY] || !attachedBuilding || !map.hasAirRoutingConstraints()) return 0;
	// Within half the map, no tile appears twice in the disc.
	const int limit = std::min(map.getW(), map.getH()) / 2 - 1;
	const int range = std::min(std::clamp(int(attachedBuilding->unitStayRange), PATROL_MIN_RANGE, PATROL_MAX_RANGE), limit);
	const int widest = std::min(range + PATROL_MAX_WIDENING, limit);
	const int fx = attachedBuilding->posX, fy = attachedBuilding->posY;
	// Grow the disc ring by ring, joining safe tiles into connected stretches: a parent
	// is a tile index, or the negated size at a stretch's root.
	const int side = 2 * widest + 1;
	const auto cellOf = [&](int x, int y) { return (y + widest) * side + x + widest; };
	stretches.assign(size_t(side) * side, 0);
	const auto rootOf = [&](int cell) {
		while (stretches[cell] > 0)
		{
			const int parent = stretches[cell] - 1;
			if (stretches[parent] > 0) stretches[cell] = stretches[parent];
			cell = parent;
		}
		return cell;
	};
	int disc = 0, room = 0;
	const auto addRing = [&](int r) {
		for (int y = -r; y <= r; ++y)
			for (int x = -r; x <= r; ++x)
			{
				const int distance = x * x + y * y;
				if (distance > r * r || (r > 0 && distance <= (r - 1) * (r - 1)))
				{
					// Skip the row's interior: it belongs to smaller rings.
					if (r > 0 && x < 0 && distance <= (r - 1) * (r - 1)) x = -x;
					continue;
				}
				++disc;
				if (!safe(map, fx + x, fy + y)) continue;
				int root = cellOf(x, y);
				stretches[root] = -1;
				for (int d = 0; d < UNIT_DIRECTION_COUNT; ++d)
				{
					const int nx = x + stepX[d], ny = y + stepY[d];
					if (std::abs(nx) > widest || std::abs(ny) > widest || !stretches[cellOf(nx, ny)]) continue;
					const int other = rootOf(cellOf(nx, ny));
					if (other == root) continue;
					stretches[other] += stretches[root];
					stretches[root] = other + 1;
					root = other;
				}
				room = std::max(room, -stretches[root]);
			}
	};
	for (int r = 0; r <= range; ++r)
	{
		addRing(r);
		if (room >= PATROL_ROOM) return range;
	}
	const int needed = std::clamp(disc / 2, PATROL_MIN_ROOM, PATROL_ROOM);
	int radius = range;
	while (room < needed && radius < widest) addRing(++radius);
	// Hazard everywhere: there is no shore to watch from, so patrol the range itself.
	return room > 0 ? radius : range;
}

namespace
{
// The tiles within a patrol's radius, relative to its flag, and the connected
// stretches of ground among them, ignoring traffic. Ground is safe tiles, or any
// open tile when the hazard is everywhere.
struct PatrolGround
{
	const Map& map;
	int fx, fy, radius, side;
	size_t area;
	bool shore = false;
	Uint32 main = 0; // The largest stretch; 0 is none.

	PatrolGround(const Map& map, int fx, int fy, int radius)
		: map(map), fx(fx), fy(fy), radius(radius), side(2 * radius + 1), area(size_t(side) * side)
	{
		for (int y = -radius; y <= radius && !shore; ++y)
			for (int x = -radius; x <= radius && !shore; ++x) shore = inside(x, y) && safe(map, fx + x, fy + y);
		islands.assign(area, 0);
		islandSize.assign(1, 0);
		for (int y = -radius; y <= radius; ++y)
			for (int x = -radius; x <= radius; ++x)
				if (!islands[cellOf(x, y)] && ground(x, y)) fill(x, y);
	}
	bool inside(int x, int y) const { return x * x + y * y <= radius * radius; }
	Uint32 cellOf(int x, int y) const { return Uint32((y + radius) * side + x + radius); }
	int xOf(Uint32 cell) const { return int(cell % side) - radius; }
	int yOf(Uint32 cell) const { return int(cell / side) - radius; }
	Uint32 indexOf(Uint32 cell) const { return Uint32(map.coordToIndex(fx + xOf(cell), fy + yOf(cell))); }
	bool ground(int x, int y) const
	{
		return inside(x, y) && (shore ? safe(map, fx + x, fy + y) : passable(map, fx + x, fy + y));
	}
	// The accepted tile nearest to (ux, uy) in a straight line.
	template <class Accept> Uint32 nearest(int ux, int uy, Accept accept) const
	{
		Uint32 choice = Flood::Unreached;
		int best = INT_MAX;
		for (Uint32 cell = 0; cell < area; ++cell)
		{
			const int x = xOf(cell) - ux, y = yOf(cell) - uy;
			if (x * x + y * y >= best || !accept(cell)) continue;
			best = x * x + y * y;
			choice = cell;
		}
		return choice;
	}

private:
	void fill(int x, int y)
	{
		const Uint32 id = Uint32(islandSize.size());
		islandSize.push_back(0);
		islands[cellOf(x, y)] = id;
		islandStack.assign(1, cellOf(x, y));
		while (!islandStack.empty())
		{
			const Uint32 cell = islandStack.back();
			islandStack.pop_back();
			++islandSize[id];
			for (int d = 0; d < UNIT_DIRECTION_COUNT; ++d)
			{
				const int nx = xOf(cell) + stepX[d], ny = yOf(cell) + stepY[d];
				if (!ground(nx, ny) || islands[cellOf(nx, ny)]) continue;
				islands[cellOf(nx, ny)] = id;
				islandStack.push_back(cellOf(nx, ny));
			}
		}
		if (islandSize[id] > islandSize[main]) main = id;
	}
};
}

// Head for the patrol's largest safe ground. The route to a flag otherwise ends at the
// nearest tile in range, which may lie over the hazard. False leaves that route in
// charge: from afar, or when the ground cannot be reached.
bool Unit::approachRoutedFlag(bool anyDistance)
{
	const int radius = routedPatrolRadius();
	if (!radius) return false;
	const Map& map = *owner->map;
	const int fx = attachedBuilding->posX, fy = attachedBuilding->posY;
	const bool chosen = validTarget() && (targetX != fx || targetY != fy)
		&& map.warpDistSquare(targetX, targetY, fx, fy) <= radius * radius && passable(map, targetX, targetY);
	if (!chosen)
	{
		// Only the first choice waits until the flag is near. Afterwards the way may lead
		// far around, and the other route would pull the explorer back.
		const int reach = radius + PATROL_APPROACH;
		if (!anyDistance && map.warpDistSquare(posX, posY, fx, fy) > reach * reach) return false;
		const PatrolGround patrol(map, fx, fy, radius);
		if (!patrol.main) return false;
		const Uint32 cell = patrol.nearest(wrapped(posX - fx, map.getW()), wrapped(posY - fy, map.getH()),
			[&](Uint32 at) { return islands[at] == patrol.main && patrol.indexOf(at) != Uint32(map.coordToIndex(fx, fy)); });
		int stepDx, stepDy;
		if (cell == Flood::Unreached
			|| !owner->map->routing().pathfindAirPointToPoint(posX, posY, fx + patrol.xOf(cell), fy + patrol.yOf(cell), &stepDx, &stepDy))
			return false;
		targetX = (fx + patrol.xOf(cell)) & map.getMaskW();
		targetY = (fy + patrol.yOf(cell)) & map.getMaskH();
	}
	setValidTarget(true);
	movement = MOV_FLYING_TARGET;
	return true;
}

// Patrol a flag where air travel is routed, one committed waypoint at a time:
//  1. see the ground in range that has faded, from the nearest safe tile, going round
//     outside the range if need be;
//  2. when that is impossible, cross the hazard by the least harmful route, provided
//     the trip and the way back leave the explorer fit to stay on duty;
//  3. go back to the largest safe ground around the flag, or off a perch to a larger one;
//  4. with everything fresh, tour that ground: the outermost tile on each bearing,
//     the longest unseen first. Explorers sharing a flag spread around it.
bool Unit::patrolRoutedFlag()
{
	const int radius = routedPatrolRadius();
	if (!radius) return false;
	const Map& map = *owner->map;
	const int fx = attachedBuilding->posX, fy = attachedBuilding->posY;
	const int ux = wrapped(posX - fx, map.getW()), uy = wrapped(posY - fy, map.getH());
	const PatrolGround patrol(map, fx, fy, radius);
	const size_t area = patrol.area;
	const Uint32 mainIsland = patrol.main;
	const bool shore = patrol.shore;
	const auto inside = [&](int x, int y) { return patrol.inside(x, y); };
	const auto ground = [&](int x, int y) { return patrol.ground(x, y); };
	const auto cellOf = [&](int x, int y) { return patrol.cellOf(x, y); };
	const auto xOf = [&](Uint32 cell) { return patrol.xOf(cell); };
	const auto yOf = [&](Uint32 cell) { return patrol.yOf(cell); };
	// Travel by the shared air router, which may leave the disc.
	const auto flyTo = [&](Uint32 cell) {
		targetX = (fx + xOf(cell)) & map.getMaskW();
		targetY = (fy + yOf(cell)) & map.getMaskH();
		setValidTarget(true);
		movement = MOV_FLYING_TARGET;
		return true;
	};
	const int goalX = wrapped(targetX - fx, map.getW()), goalY = wrapped(targetY - fy, map.getH());
	const bool held = validTarget() && inside(goalX, goalY) && !(goalX == ux && goalY == uy);
	if (!inside(ux, uy))
		return held ? flyTo(cellOf(goalX, goalY)) : approachRoutedFlag(true) || flyTo(cellOf(0, 0));

	const Uint32 start = cellOf(ux, uy);
	const bool grounded = ground(ux, uy);

	// Traffic matters only for the step about to be taken.
	const auto blocked = [&](Uint32 cell, int x, int y) {
		return cell == start && !map.isFreeForAirUnit((fx + x) & map.getMaskW(), (fy + y) & map.getMaskH());
	};
	const auto nowhere = [](Uint32, Uint32) { return false; };
	if (grounded)
		flood.run(area, start,
			[&](Uint32 cell, int d) {
				const int x = xOf(cell) + stepX[d], y = yOf(cell) + stepY[d];
				return ground(x, y) && !blocked(cell, x, y) ? cellOf(x, y) : Flood::Unreached;
			},
			[](Uint32) { return 10u; }, nowhere);
	else flood.cost.assign(area, Flood::Unreached);
	bool crossed = false;
	const auto priceCrossing = [&] {
		if (std::exchange(crossed, true)) return;
		crossing.run(area, start,
			[&](Uint32 cell, int d) {
				const int x = xOf(cell) + stepX[d], y = yOf(cell) + stepY[d];
				return inside(x, y) && passable(map, fx + x, fy + y) && !blocked(cell, x, y) ? cellOf(x, y) : Flood::Unreached;
			},
			[&](Uint32 cell) { return waryCost(map, patrol.indexOf(cell)); }, nowhere);
	};

	const auto burnTo = [&](Uint32 cell) {
		return burnAlong(map, crossing, start, cell, performance[FLY], [&](Uint32 at) { return patrol.indexOf(at); });
	};
	const Sint64 spare = Sint64(hp - trigHP) * 256;

	// Tiles overlooking faded ground in the flag's range.
	const int vision = hasCapability(UnitRuntimeTraits::LegacyPerformancePolicies) ? UNIT_VISION_RADIUS_FLY : configuredVisionRadius;
	const int range = std::min(int(attachedBuilding->unitStayRange), radius);
	const auto stale = [&](int x, int y) {
		return x * x + y * y <= range * range && map.getExplored(fx + x, fy + y, owner->teamNumber) < PATROL_STALE;
	};
	const auto overlooksStale = [&](int x, int y) {
		for (int dy = -vision; dy <= vision; ++dy)
			for (int dx = -vision; dx <= vision; ++dx)
				if (stale(x + dx, y + dy)) return true;
		return false;
	};

	Uint32 goal = Flood::Unreached;
	const Flood* path = &flood;
	if (held)
	{
		const Uint32 cell = cellOf(goalX, goalY);
		if (flood.cost[cell] != Flood::Unreached) goal = cell;
		// Traffic may close the safe way for a moment; that is no reason to cross.
		else if (!(grounded && islands[cell] == islands[start]) && (ground(goalX, goalY) || overlooksStale(goalX, goalY)))
			return flyTo(cell);
	}
	if (goal == Flood::Unreached)
	{
		overlooks.assign(area, 0);
		bool anyStale = false;
		for (int y = -range; y <= range; ++y)
			for (int x = -range; x <= range; ++x)
			{
				if (!stale(x, y)) continue;
				const int top = std::max(-radius, y - vision), bottom = std::min(radius, y + vision);
				const int left = std::max(-radius, x - vision), right = std::min(radius, x + vision);
				if (!grounded)
				{
					// Over the hazard, leave what the main ground overlooks for later.
					bool later = false;
					for (int ny = top; ny <= bottom && !later; ++ny)
						for (int nx = left; nx <= right && !later; ++nx) later = mainIsland && islands[cellOf(nx, ny)] == mainIsland;
					if (later) continue;
				}
				anyStale = true;
				for (int ny = top; ny <= bottom; ++ny)
					for (int nx = left; nx <= right; ++nx) ++overlooks[cellOf(nx, ny)];
			}
		const auto cheapest = [&](const Flood& field, auto accept) {
			Uint32 best = Flood::Unreached;
			for (Uint32 cell = 0; cell < area; ++cell)
				if (cell != start && field.cost[cell] != Flood::Unreached && accept(cell)
					&& (best == Flood::Unreached || field.cost[cell] < field.cost[best])) best = cell;
			return best;
		};
		// The accepted ground nearest by a route that never burns, inside the range or out.
		const auto wayRound = [&](auto accept) {
			const int w = map.getW();
			Uint32 found = Flood::Unreached;
			bool any = false;
			for (Uint32 cell = 0; cell < area && !any; ++cell) any = islands[cell] && accept(cell);
			if (!any) return found; // Only the hazard itself would do.
			around.run(size_t(w) * map.getH(), Uint32(map.coordToIndex(posX, posY)),
				[&](Uint32 cell, int d) {
					const int x = int(powerOfTwoRemainder(cell, unsigned(w))) + stepX[d], y = int(cell / w) + stepY[d];
					return safe(map, x, y) ? Uint32(map.coordToIndex(x, y)) : Flood::Unreached;
				},
				[](Uint32) { return 10u; },
				[&](Uint32 cell, Uint32 cost) {
					const int x = wrapped(int(powerOfTwoRemainder(cell, unsigned(w))) - fx, w), y = wrapped(int(cell / w) - fy, map.getH());
					if (ground(x, y) && cellOf(x, y) != start && accept(cellOf(x, y))) found = cellOf(x, y);
					return found != Flood::Unreached || cost > PATROL_DETOUR;
				});
			return found;
		};
		const Uint32 here = islands[start];
		// Go for accepted ground or viewpoints off this stretch: round the hazard if
		// possible, or across it if the burn, with `extra` for afterwards, is affordable.
		const auto venture = [&](auto accept, auto afterwards) {
			priceCrossing();
			const auto off = [&](Uint32 cell) { return accept(cell) && !(grounded && islands[cell] == here); };
			const auto affordable = [&](Uint32 cell) { return !shore || burnTo(cell) + afterwards(cell) < spare; };
			// The most faded ground shown for the price: one deeper look beats many dips.
			Uint32 across = Flood::Unreached;
			for (Uint32 cell = 0; cell < area; ++cell)
				if (cell != start && overlooks[cell] && crossing.cost[cell] != Flood::Unreached && off(cell)
					&& (across == Flood::Unreached || Uint64(overlooks[cell]) * crossing.cost[across] > Uint64(overlooks[across]) * crossing.cost[cell])
					&& affordable(cell))
					across = cell;
			if (across == Flood::Unreached)
			{
				across = cheapest(crossing, off);
				if (across != Flood::Unreached && !affordable(across)) across = Flood::Unreached;
			}
			// A search that may fail again and again is made only now and then.
			if (grounded && shore && (across != Flood::Unreached || (entityRandom.nextU32() & 7) == 0))
			{
				const Uint32 round = wayRound([&](Uint32 cell) { return accept(cell) && islands[cell] != here; });
				if (round != Flood::Unreached) return round;
			}
			return across;
		};
		if (anyStale)
		{
			goal = cheapest(flood, [&](Uint32 cell) { return overlooks[cell] != 0; });
			if (goal == Flood::Unreached)
			{
				// Back means to the largest safe ground: from anywhere else, that way counts
				// too, or a few hops would strand the explorer on a perch.
				Sint64 home = 0;
				if (here != mainIsland)
				{
					priceCrossing();
					const Uint32 mainland = cheapest(crossing, [&](Uint32 at) { return islands[at] == mainIsland; });
					if (mainland != Flood::Unreached) home = burnTo(mainland);
				}
				const Uint32 beyond = venture([&](Uint32 cell) { return overlooks[cell] != 0; }, [&](Uint32 cell) { return burnTo(cell) + home; });
				// Over the hazard, go on to the next view only if that beats returning to safe
				// ground and coming back for it.
				const Uint32 refuge = grounded ? start : cheapest(crossing, [&](Uint32 at) { return islands[at] != 0; });
				if (beyond != Flood::Unreached && (grounded || refuge == Flood::Unreached || burnTo(beyond) <= burnTo(refuge) * 2))
					return flyTo(beyond);
			}
		}
		if (goal == Flood::Unreached && mainIsland && here != mainIsland
			&& (!grounded || (islandSize[here] < Uint32(PATROL_ROOM) && islandSize[here] * 2 < islandSize[mainIsland])))
		{
			// From a perch, any clearly larger stretch is progress, and never leads back.
			Uint32 refuge = venture([&](Uint32 cell) {
				return grounded ? islandSize[islands[cell]] > islandSize[here] * 2 : islands[cell] == mainIsland;
			}, [](Uint32) { return Sint64(0); });
			// Over the hazard, any safe ground will do when the best is out of reach.
			if (refuge == Flood::Unreached && !grounded)
				refuge = cheapest(crossing, [&](Uint32 cell) { return islands[cell] != 0; });
			if (refuge != Flood::Unreached) return flyTo(refuge);
		}
	}
	if (goal == Flood::Unreached)
	{
		// Walled in over the hazard, there is no safe ground to tour.
		if (!grounded) priceCrossing();
		path = grounded ? &flood : &crossing;
		int bestSeen = INT_MAX;
		Uint32 bestCost = 0;
		const auto consider = [&](Uint32 cell) {
			const int x = xOf(cell), y = yOf(cell);
			const Uint32 cost = path->cost[cell];
			if (cell == start) return;
			const bool visible = std::max(std::abs(x - ux), std::abs(y - uy)) <= vision;
			const int seen = visible ? EXPLORED_FRESH + 1 : map.getExplored(fx + x, fy + y, owner->teamNumber);
			if (seen > bestSeen || (seen == bestSeen && (visible ? cost <= bestCost : cost >= bestCost))) return;
			bestSeen = seen;
			bestCost = cost;
			goal = cell;
		};
		const auto reachable = [&](int x, int y) { return inside(x, y) && path->cost[cellOf(x, y)] != Flood::Unreached; };
		std::array<Uint32, 16> rim;
		rim.fill(Flood::Unreached);
		int open = 0;
		for (int b = 0; b < 16; ++b)
			for (int r = radius; r > 0; --r)
			{
				const int x = along(bearing[b][0], r), y = along(bearing[b][1], r);
				if (!reachable(x, y)) continue;
				++open;
				rim[b] = cellOf(x, y);
				consider(rim[b]);
				break;
			}
		// A narrow sector has little rim to follow, so visit its inner end as well.
		if (open < 8)
			for (const auto& ray : bearing)
				for (int r = 0; r <= radius; ++r)
				{
					const int x = along(ray[0], r), y = along(ray[1], r);
					if (!reachable(x, y)) continue;
					consider(cellOf(x, y));
					break;
				}
		// Ground that no bearing crosses: its far end.
		if (goal == Flood::Unreached)
			for (Uint32 cell = 0; cell < area; ++cell)
				if (path->cost[cell] != Flood::Unreached) consider(cell);
		if (bestSeen >= PATROL_FRESH)
		{
			// Everything is fresh, as around a small flag: follow the rim the way the
			// explorer already travels, and turn back where a hazard cuts it.
			int here = 0;
			for (int b = 1; b < 16; ++b)
				if (bearing[b][0] * ux + bearing[b][1] * uy > bearing[here][0] * ux + bearing[here][1] * uy) here = b;
			const int sense = ux * dy - uy * dx > 0 ? 1 : -1;
			Uint32 next = Flood::Unreached;
			for (const int turn : {sense, -sense})
				for (const int step : {2, 3, 1, 4})
				{
					const Uint32 cell = rim[(here + turn * step) & 15];
					if (next == Flood::Unreached && cell != start) next = cell;
				}
			if (next != Flood::Unreached) goal = next;
		}
	}
	movement = MOV_GOING_DX_DY;
	dx = dy = 0;
	direction = UNIT_DIRECTION_NONE;
	setValidTarget(goal != Flood::Unreached);
	if (goal == Flood::Unreached) return true; // Hemmed in for now: hover.
	targetX = (fx + xOf(goal)) & map.getMaskW();
	targetY = (fy + yOf(goal)) & map.getMaskH();
	while (path->from[goal] != start) goal = path->from[goal];
	dx = xOf(goal) - ux;
	dy = yOf(goal) - uy;
	directionFromDxDy();
	return true;
}

// Whether the committed exploration goal still deserves the trip.
bool Unit::keepExplorationGoal() const
{
	return validTarget() && safe(*owner->map, targetX, targetY)
		&& owner->map->getExplored(targetX, targetY, owner->teamNumber) < EXPLORATION_GOAL_SEEN
		&& !locationIsInEnemyGuardTowerRange(targetX, targetY);
}

// Terrain blocks free exploration: commit to the nearest unexplored safe tile, or
// failing that the one seen longest ago. While ground reachable without burning has
// anything worth another look, the explorer stays on it. Otherwise it crosses the
// hazard, by the least harmful route, if that leaves it fit.
bool Unit::chooseExplorationGoal()
{
	const Map& map = *owner->map;
	const int w = map.getW();
	const Uint32 start = Uint32(map.coordToIndex(posX, posY));
	// With nothing faded anywhere, settle for a tile nearby.
	const auto fadedTile = [&](int x, int y) { return map.getExplored(x, y, owner->teamNumber) < PATROL_STALE && safe(map, x, y); };
	bool anyFaded = false;
	for (int y = 0; y < map.getH() && !anyFaded; ++y)
		for (int x = 0; x < w && !anyFaded; ++x) anyFaded = fadedTile(x, y);
	Uint32 fallback = Flood::Unreached, farthest = Flood::Unreached;
	bool cramped = false;
	for (const bool crossing : {false, true})
	{
		int bestSeen = EXPLORATION_GOAL_SEEN, visited = 0;
		Uint32 best = Flood::Unreached, bestCost = 0;
		flood.run(size_t(w) * map.getH(), start,
			[&](Uint32 cell, int d) {
				const int x = int(powerOfTwoRemainder(cell, unsigned(w))) + stepX[d], y = int(cell / w) + stepY[d];
				return (crossing ? passable(map, x, y) : safe(map, x, y)) ? Uint32(map.coordToIndex(x, y)) : Flood::Unreached;
			},
			[&](Uint32 cell) { return waryCost(map, cell); },
			[&](Uint32 cell, Uint32 cost) {
				// Something faded is close by: do not search the whole map for better.
				if (bestSeen < PATROL_STALE && cost > bestCost + EXPLORATION_SEARCH_MARGIN) return true;
				if ((!anyFaded && cost > EXPLORATION_IDLE_RADIUS) || ++visited > EXPLORATION_MAX_VISITS) return true;
				const int x = int(powerOfTwoRemainder(cell, unsigned(w))), y = int(cell / w);
				const int seen = map.getExplored(x, y, owner->teamNumber);
				if (cell != start && safe(map, x, y)) farthest = cell;
				// A short hop to ground seen moments ago would only look like pacing.
				if (!crossing && seen >= PATROL_STALE && cost < EXPLORATION_IDLE_TRIP) return false;
				if (cell == start || seen >= bestSeen || !safe(map, x, y) || locationIsInEnemyGuardTowerRange(x, y)) return false;
				bestSeen = seen;
				best = cell;
				bestCost = cost;
				return seen == 0;
			});
		if (!crossing && bestSeen >= PATROL_STALE)
		{
			// Nothing here is worth another look. In a cramped pocket there is not even a
			// fair trip to make, and the explorer may leave it for ground seen recently.
			cramped = best == Flood::Unreached;
			fallback = cramped ? farthest : best;
			best = Flood::Unreached;
		}
		if (crossing && bestSeen >= PATROL_STALE && !cramped) best = Flood::Unreached;
		if (best != Flood::Unreached && crossing
			&& burnAlong(map, flood, start, best, performance[FLY], [](Uint32 cell) { return cell; }) >= Sint64(hp - trigHP) * 256)
			best = Flood::Unreached;
		if (crossing && best == Flood::Unreached) best = fallback;
		if (best == Flood::Unreached) continue;
		targetX = int(powerOfTwoRemainder(best, unsigned(w)));
		targetY = int(best / w);
		setValidTarget(true);
		movement = MOV_FLYING_TARGET;
		return true;
	}
	setValidTarget(false);
	return false;
}
