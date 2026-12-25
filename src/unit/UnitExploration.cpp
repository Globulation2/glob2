// SPDX-License-Identifier: GPL-3.0-or-later
// Free exploration on maps where hazards, walls of unflyable terrain or resources
// constrain air travel. UnitFlagPatrol.cpp does the same for explorers at a flag.
//
// Ordinary exploration is memoryless: each step follows the explored map. One-step
// detours beside an obstacle undo those steps, so the flier rocks between two tiles.
// When an obstacle stops such a step, the flier commits to a goal instead, kept in the
// saved target fields.
#include "pathfind/AirHazardSearch.h"
#include "Team.h"
#include "Unit.h"
#include "UnitTiming.h"
#include "UnitUtils.h"

#include <cassert>

using namespace AirHazard;

namespace
{
// Explored values fall from EXPLORED_FRESH by one every 64 ticks. Below this, about
// 8000 ticks on, ground has faded and is worth a trip.
constexpr int FADED = 128;
// Ground seen within the last 320 ticks or so is never worth a trip.
constexpr int GOAL_SEEN = 250;
// Route costs, a clear tile being one GRADIENT_STEP. How much farther than faded ground
// to look for unseen ground:
constexpr Uint32 SEARCH_MARGIN = 20 * GRADIENT_STEP;
// how far to look when nothing on the map has faded:
constexpr Uint32 IDLE_RADIUS = 32 * GRADIENT_STEP;
// and the shortest trip worth making to ground that has not faded.
constexpr Uint32 IDLE_TRIP = 12 * GRADIENT_STEP;
// The most tiles one search may visit: the whole of a 256x256 map.
constexpr int MAX_VISITS = 65536;

thread_local Flood flood;
}

// Take the step free exploration chose, unless it enters terrain that hurts or stops
// fliers: then commit to a goal around it. With nowhere to go, take the nearest safe
// heading; leaving a hazard is always allowed. With no safe heading, random flight's
// terrain-safety search takes over.
void Unit::steerExplorerAroundAirHazards()
{
	const Map& map = *owner->map;
	if (!map.hasAirRoutingConstraints() || safe(map, posX + dx, posY + dy)) return;
	assert(!attachedBuilding); // patrolRoutedFlag steers explorers at a flag.
	if (chooseExplorationGoal()) return;
	const int preferred = directionFromDxDy(dx, dy);
	if (preferred == UNIT_DIRECTION_NONE) return;
	for (const int offset : {1, -1, 2, -2, 3, -3, 4})
	{
		const int candidate = (preferred + offset) & UNIT_DIRECTION_MASK;
		int cx, cy;
		dxDyFromDirection(candidate, &cx, &cy);
		if (hurts(map, posX + cx, posY + cy) || !map.isFreeForMovement(posX + cx, posY + cy, AIR_MOVEMENT_CLASS, owner->me)) continue;
		dx = cx;
		dy = cy;
		direction = candidate;
		return;
	}
	movement = MOV_RANDOM_FLY;
}

// Commit to a goal and travel by the shared air router.
void Unit::flyToWaypoint(int x, int y)
{
	targetX = x & owner->map->getMaskW();
	targetY = y & owner->map->getMaskH();
	setValidTarget(true);
	movement = MOV_FLYING_TARGET;
}

int Unit::flightStepTicks(int airSpeedQ8, bool diagonal) const
{
	const int speed = std::max(1, unitActionStepSpeed(unitTerrainMovementSpeed(performance[FLY], airSpeedQ8), FLY, diagonal, diagonal));
	return (UNIT_DELTA_QUANTUM + speed - 1) / speed;
}

// Whether the committed exploration goal still deserves the trip.
bool Unit::keepExplorationGoal() const
{
	return validTarget() && safe(*owner->map, targetX, targetY)
		&& owner->map->getExplored(targetX, targetY, owner->teamNumber) < GOAL_SEEN
		&& !locationIsInEnemyGuardTowerRange(targetX, targetY);
}

struct Unit::ExplorationSearch
{
	Uint32 best = Flood::UNREACHED; // The nearest unseen safe tile, or else the one seen longest ago.
	int seen = GOAL_SEEN; // Its explored value.
	Uint32 farthest = Flood::UNREACHED; // The last safe tile reached, worth a trip or not.
};

// Look for a goal, over the hazard too if mayCross. The paths stay in `flood`.
Unit::ExplorationSearch Unit::searchExplorationGoal(bool mayCross, bool anyFaded) const
{
	const Map& map = *owner->map;
	const Uint32 start = Uint32(map.coordToIndex(posX, posY));
	ExplorationSearch result;
	Uint32 bestCost = 0;
	int visited = 0;
	flood.run(size_t(map.getW()) * map.getH(), start,
		[&](Uint32 cell, int d) {
			const int x = columnOf(map, cell) + tabClose[d][0], y = rowOf(map, cell) + tabClose[d][1];
			return (mayCross ? passable(map, x, y) : safe(map, x, y)) ? Uint32(map.coordToIndex(x, y)) : Flood::UNREACHED;
		},
		[&](Uint32 cell) { return waryCost(map, cell); },
		[&](Uint32 cell, Uint32 cost) {
			// Something faded is close by: do not search the whole map for better.
			if (result.seen < FADED && cost > bestCost + SEARCH_MARGIN) return true;
			// With nothing faded anywhere, settle for a tile nearby.
			if ((!anyFaded && cost > IDLE_RADIUS) || ++visited > MAX_VISITS) return true;
			const int x = columnOf(map, cell), y = rowOf(map, cell);
			const int seen = map.getExplored(x, y, owner->teamNumber);
			if (cell == start || !safe(map, x, y)) return false;
			result.farthest = cell;
			// A short hop to ground seen moments ago would only look like pacing.
			if (!mayCross && seen >= FADED && cost < IDLE_TRIP) return false;
			if (seen >= result.seen || locationIsInEnemyGuardTowerRange(x, y)) return false;
			result.best = cell;
			result.seen = seen;
			bestCost = cost;
			return seen == 0;
		});
	return result;
}

// While ground reachable without burning has anything worth another look, the explorer
// stays on it. Otherwise it crosses the hazard, by the least harmful route, if that
// leaves it fit for duty. False when there is nowhere to go.
bool Unit::chooseExplorationGoal()
{
	const Map& map = *owner->map;
	const auto flyTo = [&](Uint32 cell) {
		flyToWaypoint(columnOf(map, cell), rowOf(map, cell));
		return true;
	};
	bool anyFaded = false;
	for (int y = 0; y < map.getH() && !anyFaded; ++y)
		for (int x = 0; x < map.getW() && !anyFaded; ++x)
			anyFaded = map.getExplored(x, y, owner->teamNumber) < FADED && safe(map, x, y);

	const auto here = searchExplorationGoal(false, anyFaded);
	if (here.seen < FADED) return flyTo(here.best);

	// Nothing on this side is worth another look. In a cramped pocket there is not even a
	// fair trip to make, and the explorer may leave it for ground that has not faded.
	const bool cramped = here.best == Flood::UNREACHED;
	const auto beyond = searchExplorationGoal(true, anyFaded);
	if (beyond.best != Flood::UNREACHED && (beyond.seen < FADED || cramped))
	{
		const Uint32 start = Uint32(map.coordToIndex(posX, posY));
		const Sint64 burn = burnAlong(map, flood, start, beyond.best, [](Uint32 cell) { return cell; },
			[&](const auto& terrain, bool diagonal) { return flightStepTicks(terrain.airSpeedQ8, diagonal); });
		if (burn < Sint64(hp - trigHP) * 256) return flyTo(beyond.best);
	}
	const Uint32 fallback = cramped ? here.farthest : here.best;
	if (fallback != Flood::UNREACHED) return flyTo(fallback);
	setValidTarget(false);
	return false;
}
