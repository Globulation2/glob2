// SPDX-License-Identifier: GPL-3.0-or-later
#include "StoneHighlandsGenerator.h"
#include "FertilityField.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Grid.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Points.h"
#include "Resources.h"
#include "Rock.h"
#include "Settlements.h"
#include "Sketch.h"
#include "Topology.h"
#include "Unit.h"
#include "Walls.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <queue>
#include <string>
#include <utility>
#include <vector>
using namespace MapGeneration;

// Stone Highlands. A thin, warped divide gives us the valley graph. Reserve the passes and
// homes first, then grow mountains around them. Terrain and quarry deposits are independent.
namespace
{

// Enclosed pockets smaller than this become part of the ridge: too small to live in, and a pass
// into one would only lead to a dead end a few tiles deep.
constexpr int kPocketTiles = 40;
// A pass needs at least this many tiles of ridge shared by exactly its two valleys, and pass
// centres keep this far apart so two passes never merge into one wide gap.
constexpr int kMinimumBoundary = 3;
constexpr int kPassSpacing = 10;
// Ponds keep this far from any ridge or pass (falling back to the minimum in cramped valleys), so
// the ground along every ridgeline stays walkable and no pond can close a valley or a pass off.
constexpr int kPondClearance = 6;
constexpr int kPondMinimumClearance = 3;
// Valleys smaller than this get no pond; bigger ones get another pond per kPondArea tiles.
constexpr int kPondMinimumValley = 120;
constexpr int kPondArea = 1600;
constexpr int kPondSeparation = 16;
constexpr int kMinimumPond = 12;
// Keep ambient crops and fruit away from the paths along the mountains.
constexpr int kRidgeRoad = 3;
// Reserve a central court, then place the pond on the inward side of the swarm.
constexpr int kHomeRidge = 8;
constexpr int kHomePondReach = 11;
constexpr int kHomeStone = 4;
// Every colony starts with the same wheat and wood, 1:1, a few steps from the swarm: each patch
// takes the free tiles of the home valley nearest its anchor.
constexpr int kHomeKit = 32;
constexpr int kCompactKit = 20;
constexpr int kKitReach = 7;
constexpr int kKitSearch = 16;
// Ambient farmland stays this far from a swarm centre, so no colony is ringed in by it.
constexpr int kHomeClear = 12;
constexpr int kFarmlandPercent = 110; // ambient farmland tiles per 100 pond tiles
constexpr int kAlgaePercent = 12;     // of each pond's open water
constexpr int kFruitGrove = 6;
constexpr int kAreaPerColony = 1024;
constexpr int kFar = INT_MAX / 4;

// Chebyshev steps from every tile to the nearest source tile; kFar with no sources.
std::vector<int> chebyshevDistance(const Torus &t, const std::vector<unsigned char> &source)
{
	std::vector<int> distance = stepsFrom(t, source);
	for (int &d : distance)
		if (d < 0)
			d = kFar;
	return distance;
}

struct Pass
{
	int x, y;   // centre tile
	int lo, hi; // the cleared box is [x + lo, x + hi] by [y + lo, y + hi]
	int a, b;   // the valleys it joins
};

struct Home
{
	int valley, x, y; // swarm centre
};

// The terrain design: a pure function of the request, rebuilt by validateWorld.
struct Layout
{
	Torus t{1, 1};
	std::vector<unsigned char> ridge; // rock footprint
	std::vector<int> valley;          // valley id; -1 on ridge tiles
	int valleys = 0;
	int kit = kHomeKit;
	std::vector<Pass> passes;
	std::vector<unsigned char> passTile;   // inside a pass's cleared box
	std::vector<int> ridgeDistance;        // Chebyshev steps to the nearest ridge or pass tile
	std::vector<std::vector<int>> tilesOf; // each valley's tiles outside pass boxes
	std::vector<int> pole;                 // each valley's tile deepest inside it
	std::vector<Home> homes;
	std::vector<unsigned char> pond; // water vertices
	std::vector<unsigned char> quarry;
	std::vector<int> face;
	std::vector<int> owner;
	std::string failure;
};

// Up to three distinct valley ids, in ascending order, so a pair of valleys keys the same map entry
// whichever of the two a scan met first.
struct ValleyIds
{
	int id[3] = {-1, -1, -1};
	int count = 0;
	bool has(int v) const
	{
		return (count > 0 && id[0] == v) || (count > 1 && id[1] == v) || (count > 2 && id[2] == v);
	}
	// Insertion into the sorted prefix; the set holds at most three ids, so this is the whole sort
	// and the compiler can see every index stays inside the array.
	void add(int v)
	{
		int i = count++;
		for (; i > 0 && id[i - 1] > v; --i)
			id[i] = id[i - 1];
		id[i] = v;
	}
};

// The distinct valley ids within Chebyshev radius r of a tile, sorted, stopping at three: the
// callers only ask whether a tile sees two valleys or a junction of three or more.
ValleyIds nearbyValleys(const Layout &L, int x, int y, int r)
{
	ValleyIds ids;
	for (int dy = -r; dy <= r; ++dy)
		for (int dx = -r; dx <= r; ++dx)
		{
			const int v = L.valley[L.t.at(x + dx, y + dy)];
			if (v < 0 || ids.has(v))
				continue;
			if (ids.count == 3)
				return ids;
			ids.add(v);
		}
	return ids;
}

// Whether valleys a and b meet inside the window around (cx, cy), walking through non-ridge
// tiles.
bool joins(const Layout &L, int cx, int cy, int a, int b, int radius)
{
	const int side = 2 * radius + 1;
	std::vector<unsigned char> seen(size_t(side) * side, 0);
	std::vector<int> queue;
	for (int dy = -radius; dy <= radius; ++dy)
		for (int dx = -radius; dx <= radius; ++dx)
			if (L.valley[L.t.at(cx + dx, cy + dy)] == a)
			{
				const int local = (dy + radius) * side + dx + radius;
				seen[local] = 1;
				queue.push_back(local);
			}
	for (size_t head = 0; head < queue.size(); ++head)
	{
		const int lx = queue[head] % side, ly = queue[head] / side;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int nx = lx + dx, ny = ly + dy;
				if (nx < 0 || ny < 0 || nx >= side || ny >= side || seen[size_t(ny) * side + nx])
					continue;
				const int tile = L.t.at(cx + nx - radius, cy + ny - radius);
				if (L.ridge[tile])
					continue;
				if (L.valley[tile] == b)
					return true;
				seen[size_t(ny) * side + nx] = 1;
				queue.push_back(ny * side + nx);
			}
	}
	return false;
}

// Cuts a pass of the given width through the ridge between valleys a and b. Sites far along the
// ridge from any junction come first, so a pass sits in the middle of its ridgeline; each try is
// kept only if it really joins the two valleys.
bool carvePass(Layout &L, GenerationContext &context, int a, int b, std::vector<int> candidates,
			   const std::vector<int> &alongRidge, int width)
{
	const Torus &t = L.t;
	candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
									[&](int c)
									{
										if (!L.ridge[c])
											return true;
										for (const Pass &p : L.passes)
											if (t.chebyshev(t.remainderX(c), c / t.w, p.x, p.y) <
												kPassSpacing)
												return true;
										return false;
									}),
					 candidates.end());
	if (candidates.empty())
		return false;
	const auto score = [&](int c) { return alongRidge[c] < 0 ? kFar : alongRidge[c]; };
	std::stable_sort(candidates.begin(), candidates.end(),
					 [&](int p, int q) { return score(p) > score(q); });
	const std::int64_t best = score(candidates.front());
	size_t band = 0;
	while (band < candidates.size() && std::int64_t(score(candidates[band])) * 4 >= best * 3)
		++band;
	band = std::max<size_t>(1, band);
	const size_t first = context.bounded("highlands-passes", std::uint32_t(band));
	context.telemetry.measure("stone-highlands.pass.candidate-count", candidates.size(),
							  int(L.passes.size()));
	context.telemetry.measure("stone-highlands.pass.best-centrality", best, int(L.passes.size()));
	const int lo = -(width - 1) / 2, hi = width / 2;
	// Up to 12 tries, starting at a random point among the candidates within a quarter of the best
	// one's distance from the ridge's ends, so passes are central but not all at the exact middle.
	for (size_t k = 0; k < candidates.size() && k < 12; ++k)
	{
		const int c = candidates[k < band ? (first + k) % band : k];
		const int cx = t.remainderX(c), cy = c / t.w;
		std::vector<int> cleared;
		for (int dy = lo; dy <= hi; ++dy)
			for (int dx = lo; dx <= hi; ++dx)
			{
				const int i = t.at(cx + dx, cy + dy);
				if (L.ridge[i])
				{
					L.ridge[i] = 0;
					cleared.push_back(i);
				}
			}
		if (joins(L, cx, cy, a, b, width + 4))
		{
			L.passes.push_back({cx, cy, lo, hi, a, b});
			for (int dy = lo; dy <= hi; ++dy)
				for (int dx = lo; dx <= hi; ++dx)
					L.passTile[t.at(cx + dx, cy + dy)] = 1;
			return true;
		}
		for (int i : cleared)
			L.ridge[i] = 1;
	}
	return false;
}

// Spread starts among roomy basins. Every colony, including an ally, needs its own basin.
bool chooseHomes(Layout &L, GenerationContext &context, int teams)
{
	const Torus &t = L.t;
	std::vector<int> site(L.valleys, -1), room(L.valleys, 0), rooms;
	for (int v = 0; v < L.valleys; ++v)
	{
		for (int i : L.tilesOf[v])
			if (L.ridgeDistance[i] >= kRidgeRoad)
				++room[v];
		const int pole = L.pole[v];
		if (pole < 0 || L.ridgeDistance[pole] < kHomeRidge)
			continue;
		// Prefer a consistent haul to the future quarry. The wall will grow one tile
		// inward and the face sits one more tile in front of it.
		const int depth = std::min(11, L.ridgeDistance[pole]);
		int bestKey = INT_MAX;
		for (int i : L.tilesOf[v])
		{
			if (L.ridgeDistance[i] < depth)
				continue;
			const int key = 256 * (L.ridgeDistance[i] - depth) +
							t.dist2(t.remainderX(i), i / t.w, t.remainderX(pole), pole / t.w);
			if (key < bestKey)
			{
				bestKey = key;
				site[v] = i;
			}
		}
		rooms.push_back(room[v]);
	}
	if (teams < 1 || int(rooms.size()) < teams)
	{
		L.failure = "Too few separate valleys.";
		return false;
	}
	// Colonies take the roomiest valleys, the 2 x colonies largest and none under half the median,
	// so no colony starts cramped while a roomier valley goes spare.
	std::vector<int> ranked = rooms;
	std::sort(ranked.begin(), ranked.end(), std::greater<int>());
	const int roomFloor =
		std::max(percentile(rooms, 50) / 2,
				 ranked[std::min(ranked.size(), size_t(2 * std::max(1, teams))) - 1]);
	context.telemetry.measure("stone-highlands.homes.room-floor", roomFloor);
	context.telemetry.measure("stone-highlands.homes.suitable-valleys", rooms.size());
	std::vector<int> primary;
	for (int v = 0; v < L.valleys; ++v)
		if (site[v] >= 0 && room[v] >= roomFloor)
			primary.push_back(v);
	std::vector<unsigned char> used(L.valleys, 0);
	const auto spread = [&](int x, int y)
	{
		int nearest = INT_MAX;
		for (const Home &h : L.homes)
			nearest = std::min(nearest, t.dist2(x, y, h.x, h.y));
		return nearest;
	};
	const auto take = [&](int tile)
	{
		used[L.valley[tile]] = 1;
		L.homes.push_back({L.valley[tile], t.remainderX(tile), tile / t.w});
	};
	if (teams > 0 && !primary.empty())
		take(site[primary[context.bounded("highlands-homes", std::uint32_t(primary.size()))]]);
	while (int(L.homes.size()) < teams)
	{
		int chosen = -1, chosenSpread = -1;
		for (int v : primary)
		{
			if (used[v])
				continue;
			const int s = spread(t.remainderX(site[v]), site[v] / t.w);
			if (s > chosenSpread || (s == chosenSpread && room[v] > room[L.valley[chosen]]))
			{
				chosen = site[v];
				chosenSpread = s;
			}
		}
		if (chosen < 0)
			for (int v = 0; v < L.valleys; ++v)
				if (!used[v] && site[v] >= 0 &&
					spread(t.remainderX(site[v]), site[v] / t.w) > chosenSpread)
				{
					chosen = site[v];
					chosenSpread = spread(t.remainderX(chosen), chosen / t.w);
				}
		if (chosen < 0)
		{
			L.failure = "Too few separate valleys.";
			return false;
		}
		take(chosen);
	}
	dealStarts(context, L.homes);
	for (size_t k = 0; k < L.homes.size(); ++k)
	{
		const Home &home = L.homes[k];
		context.telemetry.measure("stone-highlands.homes.valley", home.valley, int(k));
		context.telemetry.measure("stone-highlands.homes.valley-room", room[home.valley], int(k));
	}
	return true;
}

// Grows one pond from its seed (growWater), always taking the lowest point of the depth field next,
// so it fills its hollow the way water would. Distance from the seed counts as depth too, which
// keeps the outline round rather than following the noise lattice into points.
void growPond(Layout &L, const std::vector<int> &depth, const std::vector<int> &eligible,
			  int eligibleStamp, std::vector<int> &queued, int queuedStamp, int seed, int target)
{
	const int sx = L.t.remainderX(seed), sy = seed / L.t.w;
	const auto key = [&](int tile)
	{
		const double d = std::sqrt(double(L.t.dist2(sx, sy, L.t.remainderX(tile), tile / L.t.w)));
		// A tile of distance weighs 1500 of the noise's 0..65535, so the noise's full swing is
		// worth about 44 tiles: across a pond's few-tile radius the noise shapes the outline, and
		// distance only stops it running off along a trough.
		return depth[tile] + int(std::lround(d * 1500));
	};
	growWater(
		L.t, L.pond, seed, target, [&](int tile) { return eligible[tile] == eligibleStamp; }, key,
		queued, queuedStamp);
}

void placePonds(Layout &L, GenerationContext &context, int spacing, int pondSize, int homeGap)
{
	const Torus &t = L.t;
	const int n = t.w * t.h;
	// The depth field's features are half a valley across (at least 8 tiles), so a pond fills one
	// hollow rather than several.
	const std::vector<int> depth =
		fractalNoise(t.w, t.h, std::max(8, spacing / 2), 2, context.stream("highlands-ponds"));
	L.pond.assign(n, 0);
	// Ground kept for every colony, and the home each valley's first pond is placed beside.
	std::vector<unsigned char> reserved(n, 0);
	std::vector<int> homeOf(L.valleys, -1);
	for (size_t k = 0; k < L.homes.size(); ++k)
	{
		const Home &h = L.homes[k];
		if (homeOf[h.valley] < 0)
			homeOf[h.valley] = int(k);
		for (int dy = -homeGap; dy <= homeGap; ++dy)
			for (int dx = -homeGap; dx <= homeGap; ++dx)
				if (dx * dx + dy * dy < homeGap * homeGap)
					reserved[t.at(h.x + dx, h.y + dy)] = 1;
		// And a five-wide way out, straight down to the band along the ridges, so however the ponds
		// grow around a home they can never close it in.
		int x = h.x, y = h.y;
		while (L.ridgeDistance[t.at(x, y)] > 2)
		{
			int nextX = x, nextY = y;
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
					if (L.ridgeDistance[t.at(x + dx, y + dy)] < L.ridgeDistance[t.at(nextX, nextY)])
					{
						nextX = x + dx;
						nextY = y + dy;
					}
			x = nextX;
			y = nextY;
			for (int dy = -2; dy <= 2; ++dy)
				for (int dx = -2; dx <= 2; ++dx)
					reserved[t.at(x + dx, y + dy)] = 1;
		}
	}
	std::vector<int> eligible(n, -1), queued(n, -1);
	int queuedStamp = 0;
	for (int v = 0; v < L.valleys; ++v)
	{
		const std::vector<int> &tiles = L.tilesOf[v];
		if (int(tiles.size()) < kPondMinimumValley)
			continue;
		std::vector<int> room;
		for (int clearance = kPondClearance;
			 clearance >= kPondMinimumClearance && int(room.size()) < kMinimumPond; --clearance)
		{
			room.clear();
			for (int i : tiles)
				if (L.ridgeDistance[i] >= clearance && !reserved[i])
					room.push_back(i);
		}
		// A small or elongated basin may lack a full beach. Reserve a compact
		// pool in its deepest hollow, keeping a walk around it and room for the swarm.
		if (int(room.size()) < kMinimumPond)
		{
			room.clear();
			for (int i : tiles)
			{
				if (L.ridgeDistance[i] < 2)
					continue;
				if (homeOf[v] >= 0)
				{
					const Home &h = L.homes[homeOf[v]];
					if (t.dist2(h.x, h.y, t.remainderX(i), i / t.w) < 36)
						continue;
				}
				room.push_back(i);
			}
		}
		for (int i : room)
			eligible[i] = v;
		// A colony's pond lies beside it, towards the middle of its valley.
		int targetX = -1, targetY = -1;
		if (homeOf[v] >= 0)
		{
			const Home &h = L.homes[homeOf[v]];
			const int ox = t.offsetX(h.x, t.remainderX(L.pole[v])),
					  oy = t.offsetY(h.y, L.pole[v] / t.w);
			const double length = std::sqrt(double(ox * ox + oy * oy));
			const double ux = length < 1 ? 0.0 : ox / length, uy = length < 1 ? 1.0 : oy / length;
			targetX = t.x(h.x + int(std::lround(ux * kHomePondReach)));
			targetY = t.y(h.y + int(std::lround(uy * kHomePondReach)));
		}
		const int area = int(tiles.size());
		const int target = std::max(kMinimumPond, area * pondSize / 100);
		const int count =
			std::max(1, std::min(1 + area / kPondArea, int(room.size()) / (2 * kMinimumPond)));
		const int each = std::max(kMinimumPond, target / count);
		std::vector<int> seeds;
		for (int k = 0; k < count; ++k)
		{
			const bool besideHome = k == 0 && targetX >= 0;
			const auto better = [&](int i, int current)
			{
				if (besideHome)
				{
					const int di = t.dist2(t.remainderX(i), i / t.w, targetX, targetY);
					const int dc = t.dist2(t.remainderX(current), current / t.w, targetX, targetY);
					if (di != dc)
						return di < dc;
				}
				return depth[i] < depth[current];
			};
			// A seed with room all round it, where there is one, so the pond has somewhere to grow.
			const auto interior = [&](int i, int radius)
			{
				for (int dy = -radius; dy <= radius; ++dy)
					for (int dx = -radius; dx <= radius; ++dx)
						if (eligible[t.at(t.remainderX(i) + dx, i / t.w + dy)] != v)
							return false;
				return true;
			};
			int seed = -1;
			for (int pass = 0; pass < 3 && seed < 0; ++pass)
				for (int i : room)
				{
					if (L.pond[i] || !interior(i, 2 - pass))
						continue;
					bool apart = true;
					for (int s : seeds)
						if (t.dist2(t.remainderX(i), i / t.w, t.remainderX(s), s / t.w) <
							kPondSeparation * kPondSeparation)
						{
							apart = false;
							break;
						}
					if (apart && (seed < 0 || better(i, seed)))
						seed = i;
				}
			if (seed < 0)
				break;
			// A disconnected fringe can win the depth comparison but hold
			// just one vertex. At least one full water tile must survive.
			if (k == 0 && !interior(seed, 1))
			{
				for (int i : tiles)
				{
					const int x = t.remainderX(i), y = i / t.w;
					if (L.ridgeDistance[i] < 3 ||
						(homeOf[v] >= 0 &&
						 t.dist2(x, y, L.homes[homeOf[v]].x, L.homes[homeOf[v]].y) < 49))
						continue;
					seed = i;
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
							eligible[t.at(x + dx, y + dy)] = v;
					break;
				}
			}
			seeds.push_back(seed);
			growPond(L, depth, eligible, v, queued, queuedStamp++, seed, each);
		}
	}
	// Fill any ground a pond has closed in: everything still walkable is reachable from the band
	// along the ridges, which no pond comes near.
	std::vector<unsigned char> open(n, 0), band(n, 0);
	for (int i = 0; i < n; ++i)
	{
		open[i] = !L.ridge[i] && !L.pond[i];
		band[i] = open[i] && L.ridgeDistance[i] <= 2;
	}
	const std::vector<int> reached = stepsFrom(t, band, open);
	for (int i = 0; i < n; ++i)
		if (open[i] && reached[i] < 0)
			L.pond[i] = 1;
}

void indexValleys(Layout &L)
{
	const Torus &t = L.t;
	const int n = t.size();
	std::vector<unsigned char> wall(n);
	for (int i = 0; i < n; ++i)
		wall[i] = L.ridge[i] || L.passTile[i];
	L.ridgeDistance = chebyshevDistance(t, wall);
	L.tilesOf.assign(L.valleys, {});
	L.pole.assign(L.valleys, -1);
	for (int i = 0; i < n; ++i)
	{
		const int v = L.valley[i];
		if (v < 0 || L.passTile[i])
			continue;
		L.tilesOf[v].push_back(i);
		if (L.pole[v] < 0 || L.ridgeDistance[i] > L.ridgeDistance[L.pole[v]])
			L.pole[v] = i;
	}
}

Layout propose(const GenerationRequest &request, GenerationContext &context, int attempt)
{
	const StoneHighlandsOptions o(request);
	Layout L;
	L.t = {1 << request.wDec, 1 << request.hDec};
	const Torus &t = L.t;
	const int n = t.w * t.h;

	// Allow another basin on crowded maps. Even the smallest setting needs about
	// 18 tiles between sites for a pond, the swarm and room to expand.
	const int spacing = std::min(o.valleySize, int(std::sqrt(double(n) / (request.nbTeams + 1))));
	// Crowded maps need a little extra room for quarries and starter fields.
	const bool crowded = n / request.nbTeams <= 2 * kAreaPerColony;
	const int separation = crowded ? 1900 : 1800;
	// Reduce all kits together on crowded maps or when larger fields repeatedly
	// squeeze out building sites. Every colony still gets the same stock.
	if (crowded || attempt >= 8)
		L.kit = kCompactKit;
	const auto sites = spreadPoints(t, spacing, context, "highlands-sites",
									std::max(83, separation / spacing), 60);
	const auto label = nearestSiteLabels(t, sites, spacing, context, "highlands-warp", 150, 30);
	L.ridge = labelBorders(t, label);

	// Valleys are the walkable components left between the ridges; pockets too small to live in
	// are filled with stone.
	std::vector<unsigned char> open(n);
	for (int i = 0; i < n; ++i)
		open[i] = !L.ridge[i];
	const std::vector<unsigned char> roomy =
		dropSmallRegions(t, open, kPocketTiles, GridNeighbors::Eight);
	L.valley = connectedRegions(roomy, t.w, t.h, true, GridNeighbors::Eight);
	for (int i = 0; i < n; ++i)
	{
		L.ridge[i] = L.ridge[i] || !roomy[i];
		L.valleys = std::max(L.valleys, L.valley[i] + 1);
	}
	if (L.valleys < 2)
	{
		L.failure = "Not enough valleys to connect.";
		return L;
	}

	// Pass sites: ridge tiles with exactly two valleys close by, and no third one within reach of
	// the cleared box. Junction tiles touch three or more valleys; distance along the ridge from
	// the nearest junction ranks how central a site is on its ridgeline.
	const int reach = o.passWidth / 2 + 2;
	std::map<std::pair<int, int>, std::vector<int>> exclusive, anyPair;
	std::vector<unsigned char> junction(n, 0);
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
		{
			const int i = y * t.w + x;
			if (!L.ridge[i])
				continue;
			// Not near/far: both are legacy macros in Windows' windef.h that expand to nothing,
			// which turns `int near[3]` into a structured binding declaration and fails to compile
			// on mingw.
			const ValleyIds close = nearbyValleys(L, x, y, 2);
			if (close.count >= 3)
				junction[i] = 1;
			for (int p = 0; p < close.count; ++p)
				for (int q = p + 1; q < close.count; ++q)
					anyPair[{close.id[p], close.id[q]}].push_back(i);
			if (close.count == 2 && nearbyValleys(L, x, y, reach).count == 2)
				exclusive[{close.id[0], close.id[1]}].push_back(i);
		}
	const std::vector<int> alongRidge = stepsFrom(t, junction, L.ridge);

	context.telemetry.measure("stone-highlands.valleys.actual", L.valleys);
	// A random spanning tree of passes joins every valley; loopiness then opens that share of the
	// remaining shared ridgelines as well.
	L.passTile.assign(n, 0);
	DisjointSets sets(L.valleys);
	int groups = L.valleys;
	std::vector<std::pair<int, int>> edges, spare;
	for (const auto &e : exclusive)
		if (int(e.second.size()) >= kMinimumBoundary)
			edges.push_back(e.first);
	context.shuffle(edges.begin(), edges.end(), "highlands-passes");
	for (const auto &e : edges)
	{
		if (sets.find(e.first) == sets.find(e.second))
		{
			spare.push_back(e);
			continue;
		}
		if (carvePass(L, context, e.first, e.second, exclusive[e], alongRidge, o.passWidth))
		{
			sets.unite(e.first, e.second);
			--groups;
		}
	}
	if (groups > 1)
	{
		context.telemetry.fallback("stone-highlands.passes.junction-fallback",
								   "Exclusive boundaries did not connect every valley");
		context.telemetry.measure("stone-highlands.passes.groups-before-fallback", groups);
		// Some valley only meets its neighbours near a junction; allow a pass there.
		std::vector<std::pair<int, int>> fallback;
		for (const auto &e : anyPair)
			fallback.push_back(e.first);
		context.shuffle(fallback.begin(), fallback.end(), "highlands-passes");
		for (const auto &e : fallback)
			if (sets.find(e.first) != sets.find(e.second) &&
				carvePass(L, context, e.first, e.second, anyPair[e], alongRidge, o.passWidth))
			{
				sets.unite(e.first, e.second);
				--groups;
			}
	}
	if (groups > 1)
	{
		L.failure =
			"passes could not join every valley (" + std::to_string(groups) + " groups remain)";
		return L;
	}
	indexValleys(L);
	if (!chooseHomes(L, context, request.nbTeams))
		return L;

	// Root the tree at a home. The tree edges on paths to the other homes must each
	// belong to a cycle. Each extra crossing covers exactly the tree path between its
	// endpoints. Buy only useful crossings before applying the optional loopiness.
	RegionGraph tree(L.valleys);
	for (const Pass &p : L.passes)
	{
		tree[p.a].push_back(p.b);
		tree[p.b].push_back(p.a);
	}
	const int root = L.homes.front().valley;
	const auto depth = graphDistances(tree, {root});
	std::vector<int> parent(L.valleys, root);
	for (int v = 0; v < L.valleys; ++v)
		for (int u : tree[v])
			if (depth[u] < depth[v])
				parent[v] = u;
	std::vector<unsigned char> needed(L.valleys, 0);
	for (const Home &h : L.homes)
		for (int v = h.valley; v != root; v = parent[v])
			needed[v] = 1;
	if (L.homes.size() == 1 && tree[root].size() == 1)
		needed[tree[root].front()] = 1;
	std::vector<std::pair<int, int>> optional;
	for (auto edge : spare)
	{
		auto [a, b] = edge;
		std::vector<int> covered;
		while (a != b)
		{
			if (depth[a] < depth[b])
				std::swap(a, b);
			if (needed[a])
				covered.push_back(a);
			a = parent[a];
		}
		if (covered.empty())
			optional.push_back(edge);
		else if (carvePass(L, context, edge.first, edge.second, exclusive[edge], alongRidge,
						   o.passWidth))
			for (int v : covered)
				needed[v] = 0;
	}
	if (std::count(needed.begin(), needed.end(), 1) || tree[root].empty())
	{
		L.failure = "No alternate route between homes.";
		return L;
	}
	spare.swap(optional);
	// Rounded to the nearest pass: loopiness is the share of ridgelines left closed by the spanning
	// tree that get a pass too.
	const int extra = int((std::int64_t(spare.size()) * o.loopiness + 50) / 100);
	for (size_t k = 0, added = 0; k < spare.size() && int(added) < extra; ++k)
		if (carvePass(L, context, spare[k].first, spare[k].second, exclusive[spare[k]], alongRidge,
					  o.passWidth))
			++added;

	context.telemetry.measure("stone-highlands.passes.extra-requested", extra);
	context.telemetry.measure("stone-highlands.passes.actual", L.passes.size());
	// Keep the approaches open. Away from them a smooth relief field broadens the
	// spine into spurs, with less room consumed in cramped basins.
	const auto relief = fractalNoise(t.w, t.h, spacing, 3, context.stream("highlands-relief"));
	const auto divide = chebyshevDistance(t, L.ridge);
	const auto pass = chebyshevDistance(t, L.passTile);
	std::vector<unsigned char> centres(n, 0);
	for (const Home &h : L.homes)
		centres[t.at(h.x, h.y)] = 1;
	const auto home = chebyshevDistance(t, centres);
	const int shoulder = percentile(relief, 95 - o.ruggedness / 2);
	const int summit = percentile(relief, 100 - o.ruggedness / 4);
	for (int i = 0; i < n; ++i)
	{
		int width = 1;
		if (pass[i] > 3 && home[i] > 10 && spacing >= 24)
			width += (relief[i] > shoulder) + (relief[i] > summit) * (spacing / 12);
		if (!L.passTile[i] && divide[i] <= std::min(width, pass[i]))
		{
			L.ridge[i] = 1;
			L.valley[i] = -1;
		}
	}
	indexValleys(L);
	// On crowded shores try a wider building court before giving up on this setting.
	placePonds(L, context, spacing, o.pondSize, attempt >= 3 && spacing >= 28 ? 10 : 8);
	for (size_t k = 0; k < L.homes.size(); ++k)
		if (L.pond[t.at(L.homes[k].x, L.homes[k].y)])
			L.failure = "a pond covered the home of colony " + std::to_string(k);
	return L;
}

// A quarry sits just outside the rock wall. Keep all four corners grass, and leave
// room to walk behind the face. The closest four cells form the owned deposit.
bool quarries(Layout &L, GenerationContext &context, int amount)
{
	const auto &t = L.t;
	L.quarry.assign(t.size(), 0);
	L.face.resize(L.homes.size());
	L.owner.assign(t.size(), -1);
	const auto ridge = chebyshevDistance(t, L.ridge);
	const auto pass = chebyshevDistance(t, L.passTile);
	const auto pond = chebyshevDistance(t, L.pond);
	std::vector<int> team(L.valleys, -1);
	for (int k = 0; k < int(L.homes.size()); ++k)
		team[L.homes[k].valley] = k;
	for (int v = 0; v < L.valleys; ++v)
	{
		std::vector<int> rim;
		for (int i : L.tilesOf[v])
			if (ridge[i] == 1 && pass[i] > 4 && pond[i] >= 4)
				rim.push_back(i);
		const int k = team[v];
		if (k >= 0)
		{
			const Home &h = L.homes[k];
			auto cost = [&](int i)
			{
				const int dx = t.offsetX(h.x, t.remainderX(i)), dy = t.offsetY(h.y, i / t.w);
				const int length = std::max(std::abs(dx), std::abs(dy));
				int blocked = 0;
				for (int step = 1; step < length; ++step)
				{
					const int j = t.at(h.x + step * dx / length, h.y + step * dy / length);
					blocked += pond[j] <= 2 || L.ridge[j];
				}
				return 100 * blocked + 10 * std::abs(length - 9) +
					   std::min(std::abs(dx), std::abs(dy));
			};
			if (rim.size() < kHomeStone)
				return false;
			const int centre = *std::min_element(rim.begin(), rim.end(),
												 [&](int a, int b) { return cost(a) < cost(b); });
			L.face[k] = centre;
			auto distance = [&](int i)
			{ return t.dist2(t.remainderX(i), i / t.w, t.remainderX(centre), centre / t.w); };
			std::stable_sort(rim.begin(), rim.end(),
							 [&](int a, int b) { return distance(a) < distance(b); });
			for (int j = 0; j < kHomeStone; ++j)
			{
				L.quarry[rim[j]] = 1;
				L.owner[rim[j]] = k;
			}
			rim.erase(std::remove_if(rim.begin(), rim.end(),
									 [&](int i)
									 {
										 return t.chebyshev(h.x, h.y, t.remainderX(i), i / t.w) <=
													12 ||
												distance(i) <= 16;
									 }),
					  rim.end());
		}
		context.shuffle(rim.begin(), rim.end(), "highlands-quarries");
		const int extra = int(scaledCount((rim.size() + 7) / 14, amount));
		int added = 0;
		for (int anchor : rim)
		{
			if (added >= extra)
				break;
			for (int i : rim)
				if (!L.quarry[i] && added < extra &&
					t.chebyshev(t.remainderX(anchor), anchor / t.w, t.remainderX(i), i / t.w) <= 2)
				{
					L.quarry[i] = 1;
					++added;
				}
		}
	}
	return true;
}

void stampTerrain(GenerationMap &map, GenerationContext &context, const Layout &L)
{
	const StoneHighlandsOptions o(context.request);
	const Torus &t = L.t;
	const auto rock = rockVertices(t, L.ridge);
	const auto grass = tileCorners(t, L.quarry);
	const auto water = chebyshevDistance(t, L.pond);
	const auto deep = deepCore(t, L.pond, 3);
	const auto geology =
		fractalNoise(t.w, t.h, o.valleySize, 3, context.stream("highlands-geology"));
	const auto climate =
		fractalNoise(t.w, t.h, o.valleySize * 2, 3, context.stream("highlands-climate"));
	const int cliffs = percentile(geology, 46);
	const int dry = percentile(climate, (100 - o.moisture) / 2);
	const int wet = percentile(climate, 100 - o.moisture / 2);
	const int marsh = percentile(climate, 100 - o.moisture / 9);
	std::vector<unsigned char> centres(t.size(), 0), trail(t.size(), 0);
	for (const Home &h : L.homes)
		centres[t.at(h.x, h.y)] = 1;
	const auto home = distanceSquaredTo(t, centres);
	const auto banks = periodicNoise(t.w, t.h, 8, context.stream("highlands-banks"));
	const int beach = percentile(banks, 56);
	const auto talus =
		talusApron(t, rock, std::vector<unsigned char>(t.size(), 1), geology, 0,
				   1 + o.ruggedness / 40, percentile(geology, 85 - o.ruggedness / 2));
	// A fixed ordering makes successive settings add trails without rerolling earlier routes.
	auto routes = L.passes;
	context.shuffle(routes.begin(), routes.end(), "highlands-trails");
	routes.resize((routes.size() * o.trails + 50) / 100);
	for (const Pass &p : routes)
	{
		// Trace the route from one valley into the next, following the local
		// normal of the divide, without paving the entire pass box.
		int nx = 0, ny = 0;
		for (int y = -5; y <= 5; ++y)
			for (int x = -5; x <= 5; ++x)
			{
				const int v = L.valley[t.at(p.x + x, p.y + y)];
				const int sign = (v == p.a) - (v == p.b);
				nx += sign * x;
				ny += sign * y;
			}
		const int scale = std::max({1, std::abs(nx), std::abs(ny)});
		const int bend = geology[t.at(p.x, p.y)] < cliffs ? -1 : 1;
		for (int d = -5; d <= 5; ++d)
		{
			const int side = bend * d * std::abs(d) / 12;
			trail[t.at(p.x + (d * nx - side * ny) / scale, p.y + (d * ny + side * nx) / scale)] = 1;
		}
	}
	const auto path = tileCorners(t, trail);
	TerrainSketch terrain(t.size(), GRASS);
	for (int i = 0; i < t.size(); ++i)
	{
		if (rock[i])
			terrain[i] =
				geology[i] < cliffs ? RIDGE_ROCK : (climate[i] > wet ? GRANITE_TORS : CLIFFS);
		else if (grass[i])
			terrain[i] = GRASS;
		else if (L.pond[i])
			terrain[i] = deep[i] ? DEEP_WATER : WATER;
		else if (water[i] == 1 || (water[i] == 2 && banks[i] > beach))
			terrain[i] = SAND;
		else if (path[i] && home[i] > 36)
			terrain[i] = TRAIL;
		else if (home[i] <= (banks[i] > beach ? 81 : 64))
			terrain[i] = water[i] <= 8 ? SPRING_MEADOW : (climate[i] > wet ? LUSH_GRASS : GRASS);
		else if (talus[i])
			terrain[i] = SCREE;
		else if (climate[i] > marsh && water[i] <= 4)
			terrain[i] = MUD;
		else if (climate[i] > wet && water[i] <= 10)
			terrain[i] = geology[i] < cliffs ? MOSS : LOAM;
		else if (climate[i] < dry && water[i] > 6)
			terrain[i] = L.ridgeDistance[i] <= 2 ? SHALE : DRY_GRASS;
		else if (water[i] <= 5)
			terrain[i] = LUSH_GRASS;
	}
	context.telemetry.measure("stone-highlands.trail-vertices", countTiles(terrain, TRAIL));
	context.telemetry.measure("stone-highlands.scree-vertices", countTiles(terrain, SCREE));
	context.telemetry.measure("stone-highlands.wet-vertices", countTiles(terrain, LOAM) +
																  countTiles(terrain, MOSS) +
																  countTiles(terrain, MUD));
	writeVertices(map, terrain);
	for (int i = 0; i < t.size(); ++i)
		if (L.quarry[i])
		{
			map.setResourceByIndex(t.remainderX(i), i / t.w, STONE, 1);
			if (L.owner[i] >= 0)
				map.setResourceAmount(i, 2);
		}
}

// Every home gets equal-sized wheat and wood patches, a few
// steps from the swarm on either side of the way down to its pond.
bool furnishHome(GenerationMap &map, const Layout &L, int bootX, int bootY, int homeValley,
				 const std::vector<unsigned char> &reserved)
{
	const Torus &t = L.t;
	const int cx = bootX + 2, cy = bootY + 2;
	int ox = 0, oy = 1, nearest = INT_MAX;
	// The nearest pond within 24 tiles gives the direction down to the water; a colony's first pond
	// is centred about 11 tiles away (kHomePondReach), so one is always found.
	for (int dy = -24; dy <= 24; ++dy)
		for (int dx = -24; dx <= 24; ++dx)
			if (L.pond[t.at(cx + dx, cy + dy)] && dx * dx + dy * dy < nearest)
			{
				nearest = dx * dx + dy * dy;
				ox = dx;
				oy = dy;
			}
	const double length = std::max(1.0, std::sqrt(double(ox * ox + oy * oy)));
	const double ux = ox / length, uy = oy / length;
	// The wheat and wood patches are anchored 7 tiles out, 40 degrees to either side of the way
	// down to the pond: both near the water they regrow by, with the direct path from swarm to pond
	// open between them.
	const double cosine = std::cos(40.0 * 3.14159265358979 / 180.0);
	const double sine = std::sin(40.0 * 3.14159265358979 / 180.0);
	for (int side : {1, -1})
	{
		const double rx = ux * cosine - side * uy * sine, ry = side * ux * sine + uy * cosine;
		const int ax = cx + int(std::lround(rx * kKitReach)),
				  ay = cy + int(std::lround(ry * kKitReach));
		std::vector<std::pair<int, int>> tiles;
		for (int dy = -kKitSearch; dy <= kKitSearch; ++dy)
			for (int dx = -kKitSearch; dx <= kKitSearch; ++dx)
			{
				const int x = t.x(ax + dx), y = t.y(ay + dy), i = y * t.w + x;
				if (L.valley[i] != homeValley || reserved[i] || L.ridgeDistance[i] < 2)
					continue;
				if (!map.terrainSupportsResourceAtByIndex(x, y, side > 0 ? WHEAT : WOOD) ||
					map.isResource(x, y) || map.getBuilding(x, y) != NOGBID ||
					map.getGroundUnit(x, y) != NOGUID)
					continue;
				// Two clear tiles all round the swarm, where its workers stand and walk out.
				const int fx = t.offsetX(bootX, x), fy = t.offsetY(bootY, y);
				const int gapX = fx < 0 ? -fx : std::max(0, fx - 3),
						  gapY = fy < 0 ? -fy : std::max(0, fy - 3);
				if (std::max(gapX, gapY) <= 2 ||
					std::max(std::abs(fx - 2), std::abs(fy - 2)) > kHomeClear)
					continue;
				tiles.push_back({dx * dx + dy * dy, i});
			}
		std::sort(tiles.begin(), tiles.end());
		if (int(tiles.size()) < L.kit)
			return false;
		for (int k = 0; k < L.kit; ++k)
		{
			const int i = tiles[k].second;
			map.setResourceByIndex(t.remainderX(i), i / t.w, side > 0 ? WHEAT : WOOD, 1);
			// Equal initial stock as well as patch size. Alternate around the
			// normal mean of 2.5 units per tile.
			map.setResourceAmount(i, 2 + k % 2);
		}
	}
	return true;
}

void stampBox(const Torus &t, std::vector<unsigned char> &mask, int cx, int cy, int radius)
{
	for (int dy = -radius; dy <= radius; ++dy)
		for (int dx = -radius; dx <= radius; ++dx)
			mask[t.at(cx + dx, cy + dy)] = 1;
}

// Ambient farmland: the most fertile ground around each pond, in patches, split 2:1 between
// wheat and wood by an unrelated noise field so the two crops alternate around the shore.
void scatterFarmland(GenerationMap &map, GenerationContext &context, const Layout &L,
					 const std::vector<int> &pondDistance,
					 const std::vector<unsigned char> &keepClear, int wheatPercent, int woodPercent)
{
	const Torus &t = L.t;
	const int n = t.w * t.h;
	const Fertility::Field fertility = Fertility::forMap(map, false);
	// split (8-tile features) chooses wheat or wood, so the crops alternate in patches; patch
	// (16-tile features, cut at its 45th percentile) keeps 55% of the eligible ground, leaving
	// walkable gaps between fields. Farmland goes 2 to 9 steps from a pond: past its sand beach,
	// and near enough to regrow.
	const std::vector<int> split = periodicNoise(t.w, t.h, 8, context.stream("highlands-farmland"));
	const std::vector<int> patch =
		fractalNoise(t.w, t.h, 16, 2, context.stream("highlands-farmland"));
	const int patchLevel = percentile(patch, 45);
	std::vector<std::vector<int>> pool(L.valleys);
	std::vector<int> pondTiles(L.valleys, 0);
	for (int i = 0; i < n; ++i)
	{
		const int v = L.valley[i];
		if (v < 0)
			continue;
		if (L.pond[i])
		{
			++pondTiles[v];
			continue;
		}
		const int x = t.remainderX(i), y = i / t.w;
		if (keepClear[i] || L.ridgeDistance[i] < kRidgeRoad || pondDistance[i] < 2 ||
			pondDistance[i] > 9 || patch[i] < patchLevel || fertility.at(x, y) == 0)
			continue;
		if (!(map.terrainSupportsResourceAtByIndex(x, y, WHEAT) &&
			  map.terrainSupportsResourceAtByIndex(x, y, WOOD)) ||
			map.isResource(x, y) || map.getBuilding(x, y) != NOGBID ||
			map.getGroundUnit(x, y) != NOGUID)
			continue;
		pool[v].push_back(i);
	}
	for (int v = 0; v < L.valleys; ++v)
	{
		std::vector<int> &tiles = pool[v];
		// Farmland in proportion to the valley's pond water (110 tiles per 100), since water is
		// what it grows by, but never more than two thirds of the eligible ground, so a valley with
		// big ponds is not paved with fields.
		const int wanted = std::min(int(std::int64_t(pondTiles[v]) * kFarmlandPercent / 100),
									int(tiles.size()) * 2 / 3);
		// Two thirds wheat and the rest wood, each scaled by its amount; more than the default may
		// take every eligible tile, keeping the two crops' proportions.
		int wheat = int(scaledCount(wanted * 2 / 3, wheatPercent));
		int total = wheat + int(scaledCount(wanted - wanted * 2 / 3, woodPercent));
		if (total > int(tiles.size()))
		{
			wheat = int(std::int64_t(wheat) * tiles.size() / total);
			total = int(tiles.size());
		}
		if (total <= 0)
			continue;
		std::stable_sort(tiles.begin(), tiles.end(),
						 [&](int a, int b)
						 {
							 return fertility.at(t.remainderX(a), a / t.w) >
									fertility.at(t.remainderX(b), b / t.w);
						 });
		tiles.resize(total);
		std::stable_sort(tiles.begin(), tiles.end(),
						 [&](int a, int b) { return split[a] < split[b]; });
		for (int k = 0; k < total; ++k)
			map.setResourceByIndex(t.remainderX(tiles[k]), tiles[k] / t.w, k < wheat ? WHEAT : WOOD,
								   1);
	}
}

// Algae in the open water of every pond.
void seedAlgae(GenerationMap &map, GenerationContext &context, const Layout &L, int algaePercent)
{
	const Torus &t = L.t;
	const std::vector<int> noise = periodicNoise(t.w, t.h, 6, context.stream("highlands-algae"));
	std::vector<int> water, levels;
	for (int i = 0; i < t.w * t.h; ++i)
		if (L.pond[i] && map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, ALGA))
		{
			water.push_back(i);
			levels.push_back(noise[i]);
		}
	if (water.empty() || algaePercent <= 0)
		return;
	const int level = percentile(
		levels, int(std::min<std::int64_t>(100, scaledCount(kAlgaePercent, algaePercent))));
	for (int i : water)
		if (noise[i] <= level)
			map.setResourceByIndex(t.remainderX(i), i / t.w, ALGA, 1);
}

// Groves at 100% fruit; the amount control scales this count.
constexpr int kValleyFruit = 4;

// Fruit is rare: small groves beside the ponds of valleys no colony starts in, a prize for
// whoever holds the passes to them - or in any valley, colonies' own included, if asked.
void plantFruit(GenerationMap &map, GenerationContext &context, const Layout &L,
				const std::vector<int> &pondDistance, const std::vector<unsigned char> &keepClear,
				const std::vector<unsigned char> &homeValley, int fruit, bool inHomeValleys)
{
	if (fruit <= 0)
		return;
	const Torus &t = L.t;
	const int n = t.w * t.h;
	std::vector<std::vector<int>> pool(L.valleys);
	for (int i = 0; i < n; ++i)
	{
		const int v = L.valley[i], x = t.remainderX(i), y = i / t.w;
		if (v < 0 || keepClear[i] || L.pond[i] || L.ridgeDistance[i] < kRidgeRoad + 1 ||
			pondDistance[i] < 3 || pondDistance[i] > 8)
			continue;
		if (!(map.terrainSupportsResourceAtByIndex(x, y, CHERRY) &&
			  map.terrainSupportsResourceAtByIndex(x, y, ORANGE) &&
			  map.terrainSupportsResourceAtByIndex(x, y, PRUNE)) ||
			map.isResource(x, y) || map.getBuilding(x, y) != NOGBID ||
			map.getGroundUnit(x, y) != NOGUID)
			continue;
		pool[v].push_back(i);
	}
	std::vector<int> valleys;
	for (int v = 0; v < L.valleys; ++v)
		if (!pool[v].empty() && !homeValley[v])
			valleys.push_back(v);
	context.shuffle(valleys.begin(), valleys.end(), "highlands-fruit");
	// Reserve the first round for occupied valleys. Even a small map needs one
	// grove per eligible home when the switch is on and fruit is nonzero.
	int homes = 0;
	if (inHomeValleys)
		for (const Home &h : L.homes)
			if (!pool[h.valley].empty())
			{
				valleys.insert(valleys.begin() + homes, h.valley);
				++homes;
			}
	context.telemetry.measure("stone-highlands.fruit-homes", homes);
	if (valleys.empty())
		return;
	// Groves per 128x128 tiles (the default 4 gives 16 on a 256 map), each 6 trees within about 3
	// tiles of its anchor, 3 to 8 steps from a pond. Kinds are dealt in turn and, by default,
	// groves avoid home valleys: fruit lets an inn pull hungry enemy units across, so it is a prize
	// to take from a neutral valley, not something a colony starts next to.
	// Scale trees before rounding to whole groves. Share a small budget across
	// the homes so increasing fruit still matters on a crowded 64x64 map.
	const int trees =
		std::max({1, homes, int((std::int64_t(fruit) * n * kFruitGrove + 8192) / 16384)});
	const int groves = std::max(homes, (trees + kFruitGrove - 1) / kFruitGrove);
	const int firstType = int(context.bounded("highlands-fruit", 3));
	for (int g = 0; g < groves; ++g)
	{
		const std::vector<int> &tiles = pool[valleys[g % valleys.size()]];
		const int anchor = tiles[context.bounded("highlands-fruit", std::uint32_t(tiles.size()))];
		const int ax = t.remainderX(anchor), ay = anchor / t.w;
		std::vector<std::pair<int, int>> grove;
		for (int tile : tiles)
		{
			const int d = t.dist2(ax, ay, t.remainderX(tile), tile / t.w);
			if (d <= 8 && !map.isResource(t.remainderX(tile), tile / t.w))
				grove.push_back({d, tile});
		}
		std::sort(grove.begin(), grove.end());
		const int share = trees / groves + (g < trees % groves);
		for (int k = 0; k < share && k < int(grove.size()); ++k)
			map.setResourceByIndex(t.remainderX(grove[k].second), grove[k].second / t.w,
								   CHERRY + (firstType + g) % 3, 1);
	}
}

bool build(GenerationWorld &game, GenerationContext &context, const Layout &L)
{
	context.stage = "highland layout";
	const StoneHighlandsOptions o(context.request);
	GenerationMap &map = game.map;
	const int teams = context.request.nbTeams;
	map.fillTerrain(GRASS);
	for (int i = 0; i < teams; ++i)
		game.addTeam();
	const Torus &t = L.t;
	const int n = t.w * t.h;

	context.stage = "highland terrain";
	stampTerrain(map, context, L);

	context.stage = "highland colonies";
	const std::vector<int> pondDistance = chebyshevDistance(t, L.pond);
	const auto valleyFloor = [&](int team)
	{
		const Home &h = L.homes[team];
		std::vector<unsigned char> home(n, 0);
		// The settlement's ground: the 21x21 square round the home that lies in its valley, off the
		// ring road, and 3 steps clear of ponds.
		for (int dy = -10; dy <= 10; ++dy)
			for (int dx = -10; dx <= 10; ++dx)
			{
				const int i = t.at(h.x + dx, h.y + dy);
				if (L.valley[i] == h.valley && !L.passTile[i] && L.ridgeDistance[i] >= kRidgeRoad &&
					pondDistance[i] >= 3)
					home[i] = 1;
			}
		return home;
	};
	// placeSettlement measures from the footprint's top-left tile; this centres the 4x4 swarm.
	const auto centre = [&](int team)
	{ return MapGeneratorPoint(L.homes[team].x - 2, L.homes[team].y - 2); };
	if (!settleColonies(game, context, "highlands-starts", valleyFloor, centre))
		return false;
	context.stage = "highland resources";
	auto reserved = dilate(t, L.passTile, 2);
	std::vector<unsigned char> keepClear(n, 0), homeValley(L.valleys, 0);
	for (const Pass &p : L.passes)
		stampBox(t, keepClear, p.x, p.y, p.hi + kRidgeRoad + 1);
	for (int team = 0; team < teams; ++team)
	{
		stampBox(t, keepClear, context.bootX[team] + 2, context.bootY[team] + 2, kHomeClear);
		homeValley[L.homes[team].valley] = 1;
		// Leave a lane through the two starter patches for the quarry workers.
		const int cx = context.bootX[team] + 2, cy = context.bootY[team] + 2;
		const int dx = t.offsetX(cx, t.remainderX(L.face[team])),
				  dy = t.offsetY(cy, L.face[team] / t.w);
		const int length = std::max(std::abs(dx), std::abs(dy));
		for (int j = 1; j < length; ++j)
			reserved[t.at(cx + dx * j / length, cy + dy * j / length)] = 1;
		if (!furnishHome(map, L, context.bootX[team], context.bootY[team], L.homes[team].valley,
						 reserved))
		{
			context.detail = "Too little room for the starting fields.";
			return false;
		}
	}
	scatterFarmland(map, context, L, pondDistance, keepClear, o.wheat, o.wood);
	seedAlgae(map, context, L, o.algae);
	if (o.homeValleyFruit && o.fruit)
	{
		// Let groves reach the pond bank, keeping the swarm, passes and quarry approach clear.
		keepClear = reserved;
		for (const Pass &p : L.passes)
			stampBox(t, keepClear, p.x, p.y, p.hi + kRidgeRoad + 1);
		for (int team = 0; team < teams; ++team)
			stampBox(t, keepClear, context.bootX[team] + 2, context.bootY[team] + 2, 7);
	}
	plantFruit(map, context, L, pondDistance, keepClear, homeValley,
			   int(scaledCount(kValleyFruit, o.fruit)), o.homeValleyFruit);
	return true;
}

std::string validateRequest(const GenerationRequest &r)
{
	const StoneHighlandsOptions o(r);
	const std::int64_t area = std::int64_t(1) << (r.wDec + r.hDec);
	if (area < 4 * std::int64_t(o.valleySize) * o.valleySize)
		return "These valleys are too big for the map; use a bigger map or smaller valleys.";
	if (area < std::int64_t(kAreaPerColony) * r.nbTeams)
		return "The highlands have too little room for this many colonies; use a bigger map or "
			   "fewer "
			   "colonies.";
	return "";
}

// Collapse the actual walkable ground outside the passes into components. Rejoining
// all but one box at a time is equivalent to flooding the whole map for each closure.
std::string checkRoutes(const Layout &L, const GenerationMap &map, const ColonyWalk &walk)
{
	const auto &t = L.t;
	auto open = walkableTiles(map);
	for (int i = 0; i < t.size(); ++i)
		if (L.passTile[i])
			open[i] = 0;
	const auto region = connectedRegions(open, t.w, t.h, true, GridNeighbors::Eight);
	if (labelComponents(region, L.valley).conflictTile >= 0)
		return "A ridge leaks between valleys outside a pass.";
	std::vector<std::vector<int>> contacts;
	std::vector<int> exits(L.valleys, 0);
	for (const Pass &p : L.passes)
	{
		++exits[p.a];
		++exits[p.b];
		auto &touch = contacts.emplace_back();
		for (int dy = p.lo - 1; dy <= p.hi + 1; ++dy)
			for (int dx = p.lo - 1; dx <= p.hi + 1; ++dx)
			{
				int id = region[t.at(p.x + dx, p.y + dy)];
				if (id >= 0 && std::find(touch.begin(), touch.end(), id) == touch.end())
					touch.push_back(id);
			}
		if (touch.empty())
			return "A pass is sealed.";
	}
	std::vector<int> starts;
	for (size_t k = 0; k < L.homes.size(); ++k)
	{
		const int v = L.homes[k].valley;
		if (exits[v] < 2 || walk.workers[k].empty())
			return "A colony lacks two exits.";
		const int i = walk.workers[k].front();
		if (region[i] < 0 || L.valley[i] != v)
			return "A colony lies outside its valley.";
		starts.push_back(region[i]);
	}
	const int count = *std::max_element(region.begin(), region.end()) + 1;
	for (size_t cut = 0; cut < contacts.size(); ++cut)
	{
		DisjointSets network(count);
		for (size_t j = 0; j < contacts.size(); ++j)
			if (j != cut)
				for (int r : contacts[j])
					network.unite(contacts[j].front(), r);
		for (int r : starts)
			if (!network.joined(starts.front(), r))
				return "A single pass isolates a colony.";
	}
	return "";
}

// Measure just the opening, before an expansion through a pass. Travel is in
// sixteenths of a grass step, using the speed of the actual mixed terrain.
std::string checkOpenings(const Layout &L, const GenerationMap &map, const ColonyWalk &walk)
{
	const auto &t = L.t;
	const auto fertility = Fertility::forMap(map, false);
	std::vector<int> cost(t.size(), kFar);
	int leastFarm = kFar, mostFarm = 0, leastSites = kFar, mostSites = 0;
	for (int k = 0; k < int(L.homes.size()); ++k)
	{
		const Home &h = L.homes[k];
		using Entry = std::pair<int, int>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
		for (int i : walk.workers[k])
		{
			cost[i] = 0;
			queue.emplace(0, i);
		}
		int wheat = kFar, wood = kFar, stone = kFar, farm = 0, sites = 0;
		while (!queue.empty())
		{
			const auto [d, i] = queue.top();
			queue.pop();
			if (cost[i] != d)
				continue;
			const int x = t.remainderX(i), y = i / t.w;
			if (t.chebyshev(x, y, h.x, h.y) <= 7)
			{
				farm += map.terrainSupportsResourceAtByIndex(x, y, WHEAT) && fertility.at(x, y) > 0;
				sites += map.isFreeForBuilding(t.x(x - 2), t.y(y - 2), 4, 4);
			}
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int j = t.at(x + dx, y + dy);
					if (L.valley[j] != h.valley || L.passTile[j])
						continue;
					const int type = map.getResource(j).type;
					if (type == WHEAT)
						wheat = std::min(wheat, d);
					if (type == WOOD)
						wood = std::min(wood, d);
					if (L.owner[j] == k)
						stone = std::min(stone, d);
					const auto &p = map.terrainPropertiesAt(j);
					if (!p.walkable || type != NO_RES_TYPE ||
						map.getBuilding(x + dx, y + dy) != NOGBID)
						continue;
					const int next = d + (4096 + p.groundSpeedQ8 / 2) / p.groundSpeedQ8;
					if (next <= 12 * 16 && next < cost[j])
					{
						cost[j] = next;
						queue.emplace(next, j);
					}
				}
		}
		if (stone > 11 * 16)
			return "A quarry is too far from its colony.";
		if (wheat > 5 * 16 || wood > 5 * 16)
			return "A starting field is too far from its colony.";
		leastFarm = std::min(leastFarm, farm);
		mostFarm = std::max(mostFarm, farm);
		leastSites = std::min(leastSites, sites);
		mostSites = std::max(mostSites, sites);
		if (sites < 16 || farm < 56)
			return "A colony lacks local farmland or building sites.";
	}
	if (mostFarm - leastFarm > 52 || mostSites - leastSites > 60)
		return "Uneven farmland or building space at the starting swarms.";
	return "";
}

std::string checkWorld(const GenerationWorld &game, const GenerationContext &context,
					   const Layout &L)
{
	const GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int teams = context.request.nbTeams;
	if (auto error = quarryFault(map, t, L.quarry, L.owner, teams, kHomeStone); !error.empty())
		return error;
	const auto rock = rockVertices(t, L.ridge);
	std::vector<int> ponds(L.valleys, 0);
	for (int i = 0; i < t.size(); ++i)
	{
		const auto type = map.vertexTerrainAt(i);
		if (rock[i] && type != RIDGE_ROCK && type != CLIFFS && type != GRANITE_TORS)
			return "A mountain divide has lost its rock.";
		if (L.valley[i] >= 0 && L.pond[i] && map.terrainPropertiesAt(i).swimmable)
			++ponds[L.valley[i]];
	}
	for (int v = 0; v < L.valleys; ++v)
		if (int(L.tilesOf[v].size()) >= kPondMinimumValley && !ponds[v])
			return "A sizeable valley has no pond.";
	const auto walkable = [&](int x, int y)
	{
		return map.terrainPropertiesAt(x, y).walkable && !map.isResource(x, y) &&
			   map.getBuilding(x, y) == NOGBID;
	};
	for (size_t k = 0; k < L.passes.size(); ++k)
	{
		const Pass &p = L.passes[k];
		for (int dy = p.lo; dy <= p.hi; ++dy)
			for (int dx = p.lo; dx <= p.hi; ++dx)
				if (!walkable(t.x(p.x + dx), t.y(p.y + dy)))
					return "Pass " + std::to_string(k) + " at (" + std::to_string(p.x) + ", " +
						   std::to_string(p.y) + ") is blocked.";
	}
	const ColonyWalk walk = walkFromFirstColony(map, teams, "the highlands", "over the highlands");
	if (!walk.error.empty())
		return walk.error;
	const std::vector<int> &reached = walk.steps;
	// Each pass must be on the colonies' walkable network and lead straight through: walking out
	// of its box, without going far, reaches both valleys it joins.
	for (size_t k = 0; k < L.passes.size(); ++k)
	{
		const Pass &p = L.passes[k];
		const std::string where = "Pass " + std::to_string(k) + " at (" + std::to_string(p.x) +
								  ", " + std::to_string(p.y) + ")";
		if (reached[t.at(p.x, p.y)] < 0)
			return where + " cannot be reached on foot.";
		const int radius = p.hi + 4, side = 2 * radius + 1;
		std::vector<unsigned char> seen(size_t(side) * side, 0);
		std::vector<int> local;
		for (int dy = p.lo; dy <= p.hi; ++dy)
			for (int dx = p.lo; dx <= p.hi; ++dx)
			{
				seen[size_t(dy + radius) * side + dx + radius] = 1;
				local.push_back((dy + radius) * side + dx + radius);
			}
		bool sideA = false, sideB = false;
		for (size_t head = 0; head < local.size() && !(sideA && sideB); ++head)
		{
			const int lx = local[head] % side, ly = local[head] / side;
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int nx = lx + dx, ny = ly + dy;
					if (nx < 0 || ny < 0 || nx >= side || ny >= side ||
						seen[size_t(ny) * side + nx])
						continue;
					const int x = t.x(p.x + nx - radius), y = t.y(p.y + ny - radius);
					if (!walkable(x, y))
						continue;
					seen[size_t(ny) * side + nx] = 1;
					local.push_back(ny * side + nx);
					sideA |= L.valley[y * t.w + x] == p.a;
					sideB |= L.valley[y * t.w + x] == p.b;
				}
		}
		if (!sideA || !sideB)
			return where + " does not lead through to both of its valleys.";
	}
	if (auto fault = checkRoutes(L, map, walk); !fault.empty())
		return fault;
	return checkOpenings(L, map, walk);
}

constexpr int kAttempts = 24;
Layout candidate(GenerationContext &context, int attempt)
{
	Layout L = propose(context.request, context, attempt);
	if (L.failure.empty() && !quarries(L, context, StoneHighlandsOptions(context.request).stone))
		L.failure = "No accessible quarry face fits in a home valley.";
	return L;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	const auto &r = context.request;
	context.stage = "highland layout";
	for (int attempt = 0; attempt < kAttempts; ++attempt)
	{
		const Layout L = candidate(context, attempt);
		if (!L.failure.empty())
		{
			context.telemetry.choice("stone-highlands.rejected", L.failure, attempt);
			context.detail = L.failure;
			continue;
		}
		// Try the real settlement and planting pipeline without leaving rejected
		// buildings, workers or random draws in the destination world.
		GenerationScratchWorld trial;
		trial->map.setSize(r.wDec, r.hDec);
		trial->attachMap();
		trial->seedRandom(r.seed);
		GenerationContext probe(context);
		if (!build(*trial, probe, L))
		{
			context.telemetry.choice("stone-highlands.rejected", probe.detail, attempt);
			context.detail = probe.detail;
			continue;
		}
		context.detail = checkWorld(*trial, probe, L);
		if (!context.detail.empty())
		{
			context.telemetry.choice("stone-highlands.rejected", context.detail, attempt);
			continue;
		}
		context.telemetry.measure("stone-highlands.layout.selected", attempt);
		context.telemetry.measure("stone-highlands.field-tiles", L.kit);
		context.telemetry.measure("stone-highlands.quarry-tiles",
								  std::count(L.quarry.begin(), L.quarry.end(), 1));
		context.telemetry.measure("stone-highlands.rock-tiles",
								  std::count(L.ridge.begin(), L.ridge.end(), 1));
		return build(game, context, L);
	}
	context.detail += " Try a larger map or fewer colonies.";
	return false;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	for (int attempt = 0; attempt < kAttempts; ++attempt)
	{
		const Layout L = candidate(replay, attempt);
		if (!L.failure.empty())
			continue;
		bool matches = true;
		for (int i = 0; i < L.t.size() && matches; ++i)
			if (L.quarry[i])
				matches = game.map.getResource(L.t.remainderX(i), i / L.t.w).type == STONE;
		if (matches)
			return checkWorld(game, context, L);
	}
	return "The highlands do not match the requested landscape.";
}
} // namespace

StoneHighlandsOptions::StoneHighlandsOptions(const GenerationRequest &r)
	: valleySize(r.option("valley-size")), passWidth(r.option("pass-width")),
	  loopiness(r.option("loopiness")), pondSize(r.option("pond-size")),
	  ruggedness(r.option("mountain-ruggedness")), moisture(r.option("moisture")),
	  trails(r.option("trail-frequency")), homeValleyFruit(r.option("home-valley-fruit") != 0),
	  wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), algae(r.option("algae-amount")),
	  fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition stoneHighlandsDefinition()
{
	return {
		"stone-highlands",
		14,
		"Stone highlands",
		7,
		false,
		{// Average spacing between valley centres, in tiles.
		 GeneratorControl{"valley-size", "Valley size", 20, 44, 4, 32, ControlGroup::Layout}
			 .withSearchRange(28, 40),
		 GeneratorControl{"pass-width", "Pass width", 3, 5, 1, 4, ControlGroup::Layout}
			 .withSearchRange(4, 5),
		 // Share of the ridgelines left over after mandatory routes that get a pass as well.
		 GeneratorControl{"loopiness", "Loopiness", 0, 100, 5, 30, ControlGroup::Layout}
			 .withSearchRange(20, 60),
		 // Pond area as a percentage of each valley's area.
		 GeneratorControl{"pond-size", "Pond size", 4, 16, 2, 8, ControlGroup::Terrain}
			 .withSearchRange(6, 12),
		 GeneratorControl{"mountain-ruggedness", "Mountain ruggedness", 0, 100, 5, 50,
						  ControlGroup::Terrain}
			 .withSearchRange(20, 80),
		 GeneratorControl{"moisture", "Moisture", 0, 100, 5, 50, ControlGroup::Terrain}
			 .withSearchRange(20, 80),
		 GeneratorControl{"trail-frequency", "Trail frequency", 0, 100, 5, 35, ControlGroup::Layout}
			 .withSearchRange(20, 80),
		 // Fruit groves per 128x128 tiles of map.
		 // Groves per map at 100, as a percentage of kValleyFruit (a count of 0 to 12 until
		 // 2026-09-14, when every generator's amounts became percentages).
		 GeneratorControl::percentage("fruit-amount", "Fruit amount"),
		 // On, fruit groves may grow in the valleys colonies start in too.
		 GeneratorControl::toggle("home-valley-fruit", "Fruit in home valleys", false,
								  ControlGroup::Resources)
			 .withSearchValues({0, 1}),
		 // Wheat and wood scale the farmland around the ponds and algae the ponds' own; stone
		 // scales extra quarry faces. Every colony's
		 // starting kit stays as it is.
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount", 200),
		 GeneratorControl::percentage("algae-amount", "Algae amount")},
		generate,
		true,
		validateRequest,
		validateWorld,
		{"terrain:natural", "style:tight-building", "water:moderate", "land:connected",
		 "access:chokepoints", "homes:defined", "center:none", "fruit:scattered",
		 "vegetation:moderate", "economy:balanced", "layout:organic", "feature:lakes",
		 "feature:mountains", "feature:cliffs", "feature:roads"}};
}
