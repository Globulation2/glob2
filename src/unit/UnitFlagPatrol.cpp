// SPDX-License-Identifier: GPL-3.0-or-later
// Explorers at a flag on maps where air travel is routed around obstacles.
//
// Elsewhere they fly the tangent around the flag, and aim straight at it whenever they
// drift out of range. A routed flight back ends at the nearest tile in range instead and
// undoes the last tangent step, so the explorer rocks between two tiles. On these maps
// it therefore commits to one waypoint at a time, kept in the saved target fields,
// whether or not there are hazards near the flag.
//
// The coordinates of a patrol are relative to its flag, and its cells number the square
// around the patrol's disc.
#include "pathfind/AirHazardSearch.h"
#include "Building.h"
#include "Team.h"
#include "Unit.h"
#include "gradient/MapRouting.h"

#include <array>
#include <climits>
#include <cstdlib>
#include <utility>
#include <vector>

using namespace AirHazard;

namespace
{
// Flags may be authored with any range. Patrols scan their whole disc, so a larger
// flag is patrolled this far around its centre; a smaller one still needs a circle.
constexpr int MAX_RANGE = 32;
constexpr int MIN_RANGE = 2;
// A patrol needs room to fly: this many connected safe tiles, or for a small flag half
// its disc but no fewer than MIN_ROOM. Short of that it widens past the flag's range, by
// at most MAX_WIDENING tiles, so that a flag inside a hazard is watched from its shore.
constexpr int ROOM = 24;
constexpr int MIN_ROOM = 12;
constexpr int MAX_WIDENING = 16;
// Explorers within this many tiles of a patrol's edge head for its main ground.
constexpr int APPROACH = 16;
// The longest way round to look for before crossing a hazard: 160 clear tiles.
constexpr Uint32 MAX_DETOUR = 160 * GRADIENT_STEP;
// Explored values fall from EXPLORED_FRESH by one every 64 ticks. Below this, about
// 8000 ticks on, ground in the flag's range has faded: it is worth a detour, and a
// flight over the hazard when no safe tile overlooks it.
constexpr int FADED = 128;
// When all of a patrol was seen in the last 1300 ticks or so, circle it rather than
// sweep across.
constexpr int FRESH = 235;

// Sixteen bearings around a flag, scaled by 1024.
constexpr int BEARINGS = 16;
constexpr int bearing[BEARINGS][2] = {
	{1024, 0}, {946, 392}, {724, 724}, {392, 946}, {0, 1024}, {-392, 946}, {-724, 724}, {-946, 392},
	{-1024, 0}, {-946, -392}, {-724, -724}, {-392, -946}, {0, -1024}, {392, -946}, {724, -724}, {946, -392}};
int along(int component, int radius)
{
	const int scaled = component * radius;
	return (scaled + (scaled < 0 ? -512 : 512)) / 1024;
}

// Buffers of the simulation thread, reused to spare allocations. Nothing in them
// outlives the decision that filled them, and only one PatrolGround may be in use.
struct Scratch
{
	std::vector<int> stretches; // routedPatrolRadius
	std::vector<Uint32> islands, islandSize, islandStack; // PatrolGround
	Flood safePaths, crossing, around; // FlagPatrol
	std::vector<Uint16> overlooks; // FlagPatrol
};
thread_local Scratch scratch;

// The disc a patrol may use and the islands in it: connected stretches of ground,
// ignoring traffic. Ground is safe tiles, or any open tile when the hazard is everywhere.
class PatrolGround
{
public:
	const Map& map;
	const int fx, fy, radius;
	const size_t area; // The number of cells.
	bool shore = false; // Whether there is any safe tile.
	Uint32 mainIsland = 0; // The largest one; 0 is none.

	PatrolGround(const Map& map, int fx, int fy, int radius)
		: map(map), fx(fx), fy(fy), radius(radius), area(size_t(2 * radius + 1) * (2 * radius + 1)), side(2 * radius + 1),
		  islands(scratch.islands), islandSize(scratch.islandSize)
	{
		for (int y = -radius; y <= radius && !shore; ++y)
			for (int x = -radius; x <= radius && !shore; ++x) shore = inside(x, y) && safe(map, fx + x, fy + y);
		islands.assign(area, 0);
		islandSize.assign(1, 0);
		for (int y = -radius; y <= radius; ++y)
			for (int x = -radius; x <= radius; ++x)
				if (!islands[cellOf(x, y)] && ground(x, y)) fillIsland(x, y);
	}
	bool inside(int x, int y) const { return x * x + y * y <= radius * radius; }
	bool open(int x, int y) const { return inside(x, y) && passable(map, fx + x, fy + y); }
	bool ground(int x, int y) const { return inside(x, y) && (shore ? safe(map, fx + x, fy + y) : passable(map, fx + x, fy + y)); }
	Uint32 cellOf(int x, int y) const { return Uint32((y + radius) * side + x + radius); }
	int xOf(Uint32 cell) const { return int(cell % side) - radius; }
	int yOf(Uint32 cell) const { return int(cell / side) - radius; }
	Uint32 indexOf(Uint32 cell) const { return Uint32(map.coordToIndex(fx + xOf(cell), fy + yOf(cell))); }
	Uint32 islandAt(Uint32 cell) const { return islands[cell]; } // 0 off the ground.
	Uint32 sizeOf(Uint32 island) const { return islandSize[island]; }

	// The tile of the main island nearest to (x, y) in a straight line. The flag's own
	// tile never counts: as a target it means that no waypoint is chosen yet.
	Uint32 nearestOnMainIsland(int x, int y) const
	{
		Uint32 choice = Flood::UNREACHED;
		int best = INT_MAX;
		for (Uint32 cell = 0; cell < area; ++cell)
		{
			const int dx = xOf(cell) - x, dy = yOf(cell) - y;
			if (dx * dx + dy * dy >= best || !mainIsland || islands[cell] != mainIsland || cell == cellOf(0, 0)) continue;
			best = dx * dx + dy * dy;
			choice = cell;
		}
		return choice;
	}

private:
	const int side;
	std::vector<Uint32>& islands; // The island of each cell.
	std::vector<Uint32>& islandSize;

	void fillIsland(int x, int y)
	{
		auto& stack = scratch.islandStack;
		const Uint32 id = Uint32(islandSize.size());
		islandSize.push_back(0);
		islands[cellOf(x, y)] = id;
		stack.assign(1, cellOf(x, y));
		while (!stack.empty())
		{
			const Uint32 cell = stack.back();
			stack.pop_back();
			++islandSize[id];
			for (const auto& step : tabClose)
			{
				const int nx = xOf(cell) + step[0], ny = yOf(cell) + step[1];
				if (!ground(nx, ny) || islands[cellOf(nx, ny)]) continue;
				islands[cellOf(nx, ny)] = id;
				stack.push_back(cellOf(nx, ny));
			}
		}
		if (islandSize[id] > islandSize[mainIsland]) mainIsland = id;
	}
};

// Where to enter a patrol from outside it, or UNREACHED if there is no way in.
Uint32 patrolEntrance(const PatrolGround& ground, Map& map, int posX, int posY)
{
	const Uint32 cell = ground.nearestOnMainIsland(wrappedDelta(posX - ground.fx, map.getW()), wrappedDelta(posY - ground.fy, map.getH()));
	int stepX, stepY;
	if (cell == Flood::UNREACHED
		|| !map.routing().pathfindAirPointToPoint(posX, posY, ground.fx + ground.xOf(cell), ground.fy + ground.yOf(cell), &stepX, &stepY))
		return Flood::UNREACHED;
	return cell;
}

// One decision of an explorer inside its patrol: where to go next, and how.
class FlagPatrol
{
public:
	struct Goal
	{
		Uint32 cell = Flood::UNREACHED;
		// The shared router takes the explorer off its island, and may leave the disc.
		// On the island, firstStep follows the path already searched.
		bool byRouter = false;
		explicit operator bool() const { return cell != Flood::UNREACHED; }
	};

	// (x, y) is the explorer's position, inside the disc.
	FlagPatrol(Unit& unit, const PatrolGround& ground, int x, int y);

	// patrolRoutedFlag takes the first of these four that has a goal.
	// The committed waypoint, while it still serves a purpose.
	Goal keepWaypoint(Uint32 cell) const;
	// Somewhere to see ground in the flag's range that has faded: the nearest safe tile
	// if there is one, or else a view worth its burn. Call before returnToLargerIsland,
	// which reads the same tally of faded ground.
	Goal viewFadedGround();
	// A way off a perch or out of the hazard.
	Goal returnToLargerIsland();
	// The next leg around ground that needs no closer look.
	Goal tour();
	// The step toward a goal on this island.
	Uint32 firstStep(Uint32 cell) const;

private:
	Unit& unit;
	const Map& map;
	const PatrolGround& ground;
	const int ux, uy;
	const Uint32 start;
	const bool grounded; // Not over the hazard.
	const Uint32 here; // The explorer's island; 0 over the hazard.
	const int vision;
	const int range; // The flag's own, within the disc.
	const Sint64 spare; // The health, in 1/256 points, to lose before leaving to heal.
	const Flood& safePaths; // Over this island; nothing is reached from over the hazard.
	const Flood& crossing; // Over the whole disc, once priceCrossing has run.
	bool crossingPriced = false;
	std::vector<Uint16>& overlooks; // How many faded tiles each cell would show.

	bool faded(int x, int y) const
	{
		return x * x + y * y <= range * range && map.getExplored(ground.fx + x, ground.fy + y, unit.owner->teamNumber) < FADED;
	}
	bool overlooksFaded(int x, int y) const;
	bool tallyFadedGround();
	Uint32 neighbour(Uint32 cell, int direction, bool overHazard) const;
	void priceCrossing();
	Sint64 burnTo(Uint32 cell) const;
	template <class Accept> Uint32 cheapest(const Flood& paths, Accept accept) const;
	template <class Accept> Uint32 wayRound(Accept accept) const;
	template <class Accept, class Afterwards> Uint32 leaveIsland(Accept accept, Afterwards afterwards);
	Uint32 circleRim(const std::array<Uint32, BEARINGS>& rim) const;
};

FlagPatrol::FlagPatrol(Unit& unit, const PatrolGround& ground, int x, int y)
	: unit(unit), map(ground.map), ground(ground), ux(x), uy(y), start(ground.cellOf(x, y)), grounded(ground.ground(x, y)),
	  here(ground.islandAt(start)), vision(unit.visionRadius()),
	  range(std::min(int(unit.attachedBuilding->unitStayRange), ground.radius)), spare(Sint64(unit.hp - unit.trigHP) * 256),
	  safePaths(scratch.safePaths), crossing(scratch.crossing), overlooks(scratch.overlooks)
{
	if (grounded)
		scratch.safePaths.run(ground.area, start, [&](Uint32 cell, int d) { return neighbour(cell, d, false); },
			[](Uint32) { return Uint32(GRADIENT_STEP); }, [](Uint32, Uint32) { return false; });
	else scratch.safePaths.clear(ground.area);
}

Uint32 FlagPatrol::neighbour(Uint32 cell, int direction, bool overHazard) const
{
	const int x = ground.xOf(cell) + tabClose[direction][0], y = ground.yOf(cell) + tabClose[direction][1];
	if (!(overHazard ? ground.open(x, y) : ground.ground(x, y))) return Flood::UNREACHED;
	// Traffic matters only for the step about to be taken.
	if (cell == start && !map.isFreeForAirUnit((ground.fx + x) & map.getMaskW(), (ground.fy + y) & map.getMaskH())) return Flood::UNREACHED;
	return ground.cellOf(x, y);
}

void FlagPatrol::priceCrossing()
{
	if (std::exchange(crossingPriced, true)) return;
	scratch.crossing.run(ground.area, start, [&](Uint32 cell, int d) { return neighbour(cell, d, true); },
		[&](Uint32 cell) { return waryCost(map, ground.indexOf(cell)); }, [](Uint32, Uint32) { return false; });
}

Sint64 FlagPatrol::burnTo(Uint32 cell) const
{
	return burnAlong(map, crossing, start, cell, [&](Uint32 at) { return ground.indexOf(at); },
		[&](const auto& terrain, bool diagonal) { return unit.flightStepTicks(terrain.airSpeedQ8, diagonal); });
}

bool FlagPatrol::overlooksFaded(int x, int y) const
{
	for (int dy = -vision; dy <= vision; ++dy)
		for (int dx = -vision; dx <= vision; ++dx)
			if (faded(x + dx, y + dy)) return true;
	return false;
}

FlagPatrol::Goal FlagPatrol::keepWaypoint(Uint32 cell) const
{
	if (safePaths.reached(cell)) return {cell};
	// Traffic may close the safe way for a moment; that is no reason to cross.
	if (grounded && ground.islandAt(cell) == here) return {};
	if (ground.ground(ground.xOf(cell), ground.yOf(cell)) || overlooksFaded(ground.xOf(cell), ground.yOf(cell))) return {cell, true};
	return {};
}

// Fill `overlooks`. False when nothing in range has faded.
bool FlagPatrol::tallyFadedGround()
{
	overlooks.assign(ground.area, 0);
	bool any = false;
	for (int y = -range; y <= range; ++y)
		for (int x = -range; x <= range; ++x)
		{
			if (!faded(x, y)) continue;
			const int top = std::max(-ground.radius, y - vision), bottom = std::min(ground.radius, y + vision);
			const int left = std::max(-ground.radius, x - vision), right = std::min(ground.radius, x + vision);
			if (!grounded && ground.mainIsland)
			{
				// Over the hazard, leave what the main island overlooks for later.
				bool later = false;
				for (int ny = top; ny <= bottom && !later; ++ny)
					for (int nx = left; nx <= right && !later; ++nx) later = ground.islandAt(ground.cellOf(nx, ny)) == ground.mainIsland;
				if (later) continue;
			}
			any = true;
			for (int ny = top; ny <= bottom; ++ny)
				for (int nx = left; nx <= right; ++nx) ++overlooks[ground.cellOf(nx, ny)];
		}
	return any;
}

// The accepted cell with the cheapest path to it; the first of equals.
template <class Accept> Uint32 FlagPatrol::cheapest(const Flood& paths, Accept accept) const
{
	Uint32 best = Flood::UNREACHED;
	for (Uint32 cell = 0; cell < ground.area; ++cell)
		if (cell != start && paths.reached(cell) && accept(cell) && (best == Flood::UNREACHED || paths.cost[cell] < paths.cost[best]))
			best = cell;
	return best;
}

// The accepted ground nearest by a route that never burns, inside the disc or out.
template <class Accept> Uint32 FlagPatrol::wayRound(Accept accept) const
{
	// Often only cells over the hazard would do, and no safe route leads there.
	bool any = false;
	for (Uint32 cell = 0; cell < ground.area && !any; ++cell) any = ground.islandAt(cell) && accept(cell);
	if (!any) return Flood::UNREACHED;
	Uint32 found = Flood::UNREACHED;
	scratch.around.run(size_t(map.getW()) * map.getH(), Uint32(map.coordToIndex(unit.posX, unit.posY)),
		[&](Uint32 index, int d) {
			const int x = columnOf(map, index) + tabClose[d][0], y = rowOf(map, index) + tabClose[d][1];
			return safe(map, x, y) ? Uint32(map.coordToIndex(x, y)) : Flood::UNREACHED;
		},
		[](Uint32) { return Uint32(GRADIENT_STEP); },
		[&](Uint32 index, Uint32 cost) {
			const int x = wrappedDelta(columnOf(map, index) - ground.fx, map.getW()), y = wrappedDelta(rowOf(map, index) - ground.fy, map.getH());
			if (ground.ground(x, y) && ground.cellOf(x, y) != start && accept(ground.cellOf(x, y))) found = ground.cellOf(x, y);
			return found != Flood::UNREACHED || cost > MAX_DETOUR;
		});
	return found;
}

// An accepted cell off this island: by a way round the hazard if there is one, or else
// across it, if the burn there and `afterwards(cell)` leaves the explorer fit for duty.
template <class Accept, class Afterwards> Uint32 FlagPatrol::leaveIsland(Accept accept, Afterwards afterwards)
{
	priceCrossing();
	const auto elsewhere = [&](Uint32 cell) { return accept(cell) && !(grounded && ground.islandAt(cell) == here); };
	const auto affordable = [&](Uint32 cell) { return !ground.shore || burnTo(cell) + afterwards(cell) < spare; };
	// The most faded ground shown for the price: one deeper look beats many dips.
	Uint32 across = Flood::UNREACHED;
	const auto betterValue = [&](Uint32 cell) {
		return across == Flood::UNREACHED
			|| Uint64(overlooks[cell]) * crossing.cost[across] > Uint64(overlooks[across]) * crossing.cost[cell];
	};
	for (Uint32 cell = 0; cell < ground.area; ++cell)
		if (cell != start && overlooks[cell] && crossing.reached(cell) && elsewhere(cell) && betterValue(cell) && affordable(cell))
			across = cell;
	if (across == Flood::UNREACHED)
	{
		across = cheapest(crossing, elsewhere);
		if (across != Flood::UNREACHED && !affordable(across)) across = Flood::UNREACHED;
	}
	if (!grounded || !ground.shore) return across;
	// Without a crossing to spare, the wide search could fail at every decision, so make
	// it one time in eight. Lockstep games must draw under exactly these conditions.
	if (across == Flood::UNREACHED && (unit.entityRandom.nextU32() & 7) != 0) return across;
	const Uint32 round = wayRound([&](Uint32 cell) { return accept(cell) && ground.islandAt(cell) != here; });
	return round != Flood::UNREACHED ? round : across;
}

FlagPatrol::Goal FlagPatrol::viewFadedGround()
{
	if (!tallyFadedGround()) return {};
	const auto shows = [&](Uint32 cell) { return overlooks[cell] != 0; };
	const Uint32 lookout = cheapest(safePaths, shows);
	if (lookout != Flood::UNREACHED) return {lookout};

	// Going back means to the main island: from anywhere else, that way counts too, or a
	// few hops would strand the explorer on a perch.
	priceCrossing();
	Sint64 home = 0;
	if (here != ground.mainIsland)
	{
		const Uint32 mainland = cheapest(crossing, [&](Uint32 cell) { return ground.islandAt(cell) == ground.mainIsland; });
		if (mainland != Flood::UNREACHED) home = burnTo(mainland);
	}
	const Uint32 view = leaveIsland(shows, [&](Uint32 cell) { return burnTo(cell) + home; });
	if (view == Flood::UNREACHED) return {};
	if (!grounded)
	{
		// Go on to the next view only if that beats returning to safe ground and coming
		// back for it.
		const Uint32 refuge = cheapest(crossing, [&](Uint32 cell) { return ground.islandAt(cell) != 0; });
		if (refuge != Flood::UNREACHED && burnTo(view) > burnTo(refuge) * 2) return {};
	}
	return {view, true};
}

FlagPatrol::Goal FlagPatrol::returnToLargerIsland()
{
	if (!ground.mainIsland || here == ground.mainIsland) return {};
	const Uint32 size = ground.sizeOf(here);
	if (grounded && (size >= Uint32(ROOM) || size * 2 >= ground.sizeOf(ground.mainIsland))) return {};
	const auto noReturn = [](Uint32) { return Sint64(0); };
	// From a perch, any clearly larger island is progress, and never leads back.
	if (grounded)
		return {leaveIsland([&](Uint32 cell) { return ground.sizeOf(ground.islandAt(cell)) > size * 2; }, noReturn), true};
	const Uint32 home = leaveIsland([&](Uint32 cell) { return ground.islandAt(cell) == ground.mainIsland; }, noReturn);
	if (home != Flood::UNREACHED) return {home, true};
	// Any safe ground will do when the best is out of reach.
	return {cheapest(crossing, [&](Uint32 cell) { return ground.islandAt(cell) != 0; }), true};
}

// Tour the outermost tile on each bearing, the longest unseen first. The explored map is
// the team's, so explorers sharing a flag spread around it.
FlagPatrol::Goal FlagPatrol::tour()
{
	// Walled in over the hazard, there is no safe ground to tour.
	if (!grounded) priceCrossing();
	const Flood& paths = grounded ? safePaths : crossing;
	Uint32 goal = Flood::UNREACHED;
	int goalSeen = INT_MAX;
	// Tiles already in view rank behind all others. Of equals, take the farthest out of
	// view or the nearest in view.
	const auto consider = [&](Uint32 cell) {
		if (cell == start) return;
		const int x = ground.xOf(cell), y = ground.yOf(cell);
		const bool visible = std::max(std::abs(x - ux), std::abs(y - uy)) <= vision;
		const int seen = visible ? EXPLORED_FRESH + 1 : map.getExplored(ground.fx + x, ground.fy + y, unit.owner->teamNumber);
		if (seen > goalSeen) return;
		if (seen == goalSeen && (visible ? paths.cost[cell] <= paths.cost[goal] : paths.cost[cell] >= paths.cost[goal])) return;
		goalSeen = seen;
		goal = cell;
	};
	const auto reachable = [&](int x, int y) { return ground.inside(x, y) && paths.reached(ground.cellOf(x, y)); };

	std::array<Uint32, BEARINGS> rim;
	rim.fill(Flood::UNREACHED);
	int open = 0;
	for (int b = 0; b < BEARINGS; ++b)
		for (int r = ground.radius; r > 0; --r)
		{
			const int x = along(bearing[b][0], r), y = along(bearing[b][1], r);
			if (!reachable(x, y)) continue;
			++open;
			rim[b] = ground.cellOf(x, y);
			consider(rim[b]);
			break;
		}
	// A narrow sector has little rim to follow, so visit its inner end as well.
	if (open < BEARINGS / 2)
		for (const auto& ray : bearing)
			for (int r = 0; r <= ground.radius; ++r)
			{
				const int x = along(ray[0], r), y = along(ray[1], r);
				if (!reachable(x, y)) continue;
				consider(ground.cellOf(x, y));
				break;
			}
	// Ground that no bearing crosses: its far end.
	if (goal == Flood::UNREACHED)
		for (Uint32 cell = 0; cell < ground.area; ++cell)
			if (paths.reached(cell)) consider(cell);
	if (goalSeen >= FRESH)
	{
		const Uint32 next = circleRim(rim);
		if (next != Flood::UNREACHED) goal = next;
	}
	return {goal};
}

// Everything is fresh, as around a small flag: follow the rim the way the explorer
// already travels, which its last step still tells, and turn back where a hazard cuts it.
Uint32 FlagPatrol::circleRim(const std::array<Uint32, BEARINGS>& rim) const
{
	const auto toward = [&](int b) { return bearing[b][0] * ux + bearing[b][1] * uy; };
	int nearest = 0;
	for (int b = 1; b < BEARINGS; ++b)
		if (toward(b) > toward(nearest)) nearest = b;
	const int sense = ux * unit.dy - uy * unit.dx > 0 ? 1 : -1;
	for (const int turn : {sense, -sense})
		for (const int ahead : {2, 3, 1, 4}) // An eighth of a turn looks best; settle for less or more.
		{
			const Uint32 cell = rim[(nearest + turn * ahead) & (BEARINGS - 1)];
			if (cell != Flood::UNREACHED && cell != start) return cell;
		}
	return Flood::UNREACHED;
}

Uint32 FlagPatrol::firstStep(Uint32 cell) const
{
	const Flood& paths = grounded ? safePaths : crossing;
	while (paths.from[cell] != start) cell = paths.from[cell];
	return cell;
}
}

// The radius an explorer patrols around its flag, or 0 where the ordinary orbit applies.
int Unit::routedPatrolRadius() const
{
	const Map& map = *owner->map;
	if (!performance[FLY] || !attachedBuilding || !map.hasAirRoutingConstraints()) return 0;
	// Within half the map, no tile appears twice in the disc.
	const int limit = std::min(map.getW(), map.getH()) / 2 - 1;
	const int range = std::min(std::clamp(int(attachedBuilding->unitStayRange), MIN_RANGE, MAX_RANGE), limit);
	const int widest = std::min(range + MAX_WIDENING, limit);
	const int fx = attachedBuilding->posX, fy = attachedBuilding->posY;
	// Grow the disc ring by ring, joining safe tiles into connected stretches: an entry is
	// one more than its parent's cell, or the negated size at a stretch's root.
	const int side = 2 * widest + 1;
	const auto cellOf = [&](int x, int y) { return (y + widest) * side + x + widest; };
	auto& stretches = scratch.stretches;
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
	int disc = 0, room = 0; // Tiles so far, and the largest stretch among them.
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
				for (const auto& step : tabClose)
				{
					const int nx = x + step[0], ny = y + step[1];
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
		if (room >= ROOM) return range;
	}
	const int needed = std::clamp(disc / 2, MIN_ROOM, ROOM);
	int radius = range;
	while (room < needed && radius < widest) addRing(++radius);
	// Hazard everywhere: there is no shore to watch from, so patrol the range itself.
	return room > 0 ? radius : range;
}

// On the way to a flag, head for its patrol's main island. The ordinary route ends at the
// nearest tile in range, which may lie over the hazard. False leaves that route in
// charge: from afar, or when the island cannot be reached.
bool Unit::approachRoutedFlag()
{
	const int radius = routedPatrolRadius();
	if (!radius) return false;
	Map& map = *owner->map;
	const int fx = attachedBuilding->posX, fy = attachedBuilding->posY;
	// The flag's own tile as target means that no waypoint is chosen yet. Only that first
	// choice waits until the flag is near: afterwards the way may lead far around, and the
	// ordinary route would pull the explorer back.
	if (validTarget() && (targetX != fx || targetY != fy)
		&& map.warpDistSquare(targetX, targetY, fx, fy) <= radius * radius && passable(map, targetX, targetY))
	{
		flyToWaypoint(targetX, targetY);
		return true;
	}
	const int reach = radius + APPROACH;
	if (map.warpDistSquare(posX, posY, fx, fy) > reach * reach) return false;
	const PatrolGround ground(map, fx, fy, radius);
	const Uint32 entrance = patrolEntrance(ground, map, posX, posY);
	if (entrance == Flood::UNREACHED) return false;
	flyToWaypoint(fx + ground.xOf(entrance), fy + ground.yOf(entrance));
	return true;
}

// Choose the next step of a patrol. False where the ordinary orbit applies.
bool Unit::patrolRoutedFlag()
{
	const int radius = routedPatrolRadius();
	if (!radius) return false;
	Map& map = *owner->map;
	const int fx = attachedBuilding->posX, fy = attachedBuilding->posY;
	const PatrolGround ground(map, fx, fy, radius);
	const auto flyTo = [&](Uint32 cell) {
		flyToWaypoint(fx + ground.xOf(cell), fy + ground.yOf(cell));
		return true;
	};
	const int x = wrappedDelta(posX - fx, map.getW()), y = wrappedDelta(posY - fy, map.getH());
	const int waypointX = wrappedDelta(targetX - fx, map.getW()), waypointY = wrappedDelta(targetY - fy, map.getH());
	const bool held = validTarget() && ground.inside(waypointX, waypointY) && !(waypointX == x && waypointY == y);

	if (!ground.inside(x, y))
	{
		if (held) return flyTo(ground.cellOf(waypointX, waypointY));
		const Uint32 entrance = patrolEntrance(ground, map, posX, posY);
		return flyTo(entrance != Flood::UNREACHED ? entrance : ground.cellOf(0, 0));
	}

	FlagPatrol patrol(*this, ground, x, y);
	FlagPatrol::Goal goal;
	if (held) goal = patrol.keepWaypoint(ground.cellOf(waypointX, waypointY));
	if (!goal) goal = patrol.viewFadedGround();
	if (!goal) goal = patrol.returnToLargerIsland();
	if (!goal) goal = patrol.tour();
	if (goal && goal.byRouter) return flyTo(goal.cell);

	movement = MOV_GOING_DX_DY;
	dx = dy = 0;
	direction = UNIT_DIRECTION_NONE;
	setValidTarget(bool(goal));
	if (!goal) return true; // Hemmed in for now: hover.
	targetX = (fx + ground.xOf(goal.cell)) & map.getMaskW();
	targetY = (fy + ground.yOf(goal.cell)) & map.getMaskH();
	const Uint32 step = patrol.firstStep(goal.cell);
	dx = ground.xOf(step) - x;
	dy = ground.yOf(step) - y;
	directionFromDxDy();
	return true;
}
