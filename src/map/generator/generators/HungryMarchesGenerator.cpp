// SPDX-License-Identifier: GPL-3.0-or-later
#include "HungryMarchesGenerator.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "DesignCache.h"
#include "Growth.h"
#include "Pipeline.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Planting.h"
#include "Resources.h"
#include "Roads.h"
#include "Rock.h"
#include "Sketch.h"
#include "Topology.h"
#include <algorithm>
#include <cmath>
#include <numeric>
using namespace MapGeneration;

// Dry towns live on a finite opening ration. All renewable food lies in shared
// floodplain districts: multiple outer fronts and a fragmented interior.
// Sand caps and crossings keep future crops off the approaches. No growth flags,
// free-form resource guarantees or emergency ponds may bypass that contract.
namespace
{
constexpr double pi = 3.14159265358979323846;
// Natural layouts allow unequal remote journeys while retaining two useful
// alternatives and a tighter near-home bound. This is a design allowance,
// not a guarantee of equal arrival times or win rates.
constexpr int maximumRivalGap = 40;
// Inner districts are a 96-step walk at most; outlying meadows are a longer haul by road.
// A far meadow's bound keeps the round trip inside what a fed unit can walk before it starves.
constexpr int innerWalk = 96, outlyingWalk = 160, farWalk = 190;
// Meadows are sited on the bare sketch to tighter bounds than the finished map is held to: home
// kits, copses and scrub then lengthen a walk without breaking the promise.
constexpr int sketchMargin = 25;
// Half a ford's width in tiles: wide enough that no crop crosses it after rasterization.
constexpr double fordHalfWidth = 1.2;
// The mean width of the muddy shore between open water and a crop bank, in district units.
constexpr double shoreMud = .30;
// The growth potential above which a district between two homes is trimmed by a wider shore.
constexpr double richestOuterDistrict = 26;
// The growth potential below which one is given a narrower shore instead.
constexpr double poorestOuterDistrict = 17;
struct Site
{
	int x, y;
	double angle;
};
struct Pool
{
	int x, y;
	double rx, ry, phase, angle;
	bool central;
	// Outlying meadows stand beyond the home ring; far ones lie out in the marches proper.
	bool outlying = false, far = false;
	// Seed-drawn character: where the fords cross (along the district's long axis, in its own
	// units; a ford at -9 does not exist), how far they lean, and how much is open water.
	double fordA = .38, fordB = -.40, tilt = 0, waterLength = .90, waterWidth = .19;
	// How wide its muddy shore is drawn, against the usual width: more for a district that
	// would otherwise be far richer than its neighbours.
	double shore = 1;
};
// A winding channel joining two meres, forded once where it shows between them (ford < 0: never).
struct Arm
{
	int from, to;
	double ford, length;
	// The meandering centreline, as offsets from the `from` district, and its bounding box.
	std::vector<std::pair<double, double>> line;
	double left = 0, right = 0, top = 0, bottom = 0;
};
struct Layout
{
	Torus t{1, 1};
	// `terrain` holds each vertex's rule (GRASS, WATER, DIRT, TRAIL, MUDFLAT, RIDGE_ROCK), which
	// every check reads; `looks` the artwork over it; `composed` what is written to the map.
	TerrainSketch terrain, looks, composed;
	std::vector<Site> sites;
	std::vector<Pool> pools;
	std::vector<Arm> arms;
	// field: the district whose crop bank a tile is; capOf: the district whose cap or ford it is.
	std::vector<int> field, capOf, component, grainCapacity;
	std::vector<long long> grainPotential;
	std::vector<unsigned char> roads, timber, rock;
	std::vector<int> scenery;
	Fertility::Field fertility;
	std::string failure;
};
std::string validateRequest(const GenerationRequest &r)
{
	if (const auto error = denseColonySizeFailure(r); !error.empty())
		return error;
	if (r.nbTeams < 2 || r.nbTeams > TEAM_MAX_COUNT)
		return "Invalid colony count.";
	if (r.wDec < 7 || r.hDec < 7 || r.wDec > 9 || r.hDec > 9)
		return "Too many colonies for this map; use a bigger map or fewer colonies.";
	if (r.nbTeams > ((1 << std::min(r.wDec, r.hDec)) == 128 ? 4 : TEAM_MAX_COUNT))
		return "This narrow floodplain needs fewer colonies or a wider map.";
	return {};
}
// How far, in tiles, a point of a district (in its own along/across units) lies from the
// centreline of its nearest ford. Fords lean and wobble, so the lean is taken out of the width.
double fordGap(const Pool &pool, double along, double across)
{
	const double lean = pool.tilt * across + .08 * std::sin(across * 5);
	const double slope = pool.tilt * pool.rx / pool.ry;
	return std::min(std::abs(along - pool.fordA - lean), std::abs(along - pool.fordB - lean)) *
		   pool.rx / std::sqrt(1 + slope * slope);
}
Layout designAfresh(const GenerationRequest &r, GenerationContext &c)
{
	Layout L;
	L.t = Torus(1 << r.wDec, 1 << r.hDec);
	const auto &t = L.t;
	const int n = t.size();
	L.failure = validateRequest(r);
	if (!L.failure.empty())
		return L;
	HungryMarchesOptions options(r);
	const bool compact = std::min(t.w, t.h) == 128;
	const double phase = c.bounded("hungry-marches.orientation", 10000) * 2 * pi / 10000;
	const double extra = std::max(0., (t.w + t.h - 512.) / 512.);
	// Leave room in the 96-step central harvest budget for shoreline detours.
	// The home ring is a seed-drawn ellipse rather than one circle on every map.
	const double ringScale = .95 + c.bounded("hungry-marches.ring", 12) * .01;
	const double ringSquash = (int(c.bounded("hungry-marches.ring", 13)) - 6) * .01;
	const double ring = (34. + r.nbTeams * 6. + extra * std::min(22., r.nbTeams * 2.)) * ringScale;
	const double rx = std::min({t.w * .34, 116., ring * (1 + ringSquash)});
	const double ry = std::min({t.h * .34, 116., ring * (1 - ringSquash)});
	const int cx = t.w / 2, cy = t.h / 2;
	const auto bent = [&](double x, double y)
	{
		return Site{int(x + (compact ? 4 : 12) * std::sin((y - cy) / 31. + phase)),
					int(y + (compact ? 3 : 9) * std::sin((x - cx) / 37. - phase)), 0};
	};
	for (int k = 0; k < r.nbTeams; ++k)
	{
		const double a = phase + 2 * pi * k / r.nbTeams;
		const double jitter = (int(c.bounded("hungry-marches.sites", 7)) - 3) * .01;
		auto site = bent(cx + rx * std::cos(a + jitter), cy + ry * std::sin(a + jitter));
		site.angle = a;
		L.sites.push_back(site);
	}
	const int count = r.nbTeams == 2 ? 4 : r.nbTeams;
	const double outerScale = .85 + (80 - options.concentration) * .008;
	const double innerScale = .85 + (options.concentration - 50) * .008;
	for (int k = 0; k < count; ++k)
	{
		const double a = phase + 2 * pi * (k + .5) / count;
		const double variation = .86 + c.bounded("hungry-marches.pool-size", 29) * .01;
		const double reach = .64 + .035 * std::sin(3 * a + phase);
		const auto point = bent(cx + rx * reach * std::cos(a), cy + ry * reach * std::sin(a));
		L.pools.push_back(
			{point.x, point.y,
			 std::max(17., std::min(23., std::min(rx, ry) * .64 * std::sin(pi / count) * .75)) *
				 variation * outerScale,
			 (compact ? 17. : 14.) / variation * outerScale,
			 c.bounded("hungry-marches.pool-shape", 10000) * 2 * pi / 10000, a + pi / 2, false});
	}
	const double centralBow = int(c.bounded("hungry-marches.central-bow", 29)) - 14;
	const int centralCount = compact || r.nbTeams <= 3
								 ? 1
								 : std::min(std::max(3, r.nbTeams / 2) + int(extra * 2),
											std::max(3, int(std::min(rx, ry) / 17.)));
	for (int k = 0; k < centralCount; ++k)
	{
		const double across = (k - (centralCount - 1) * .5) * 14.;
		// The interior chain bows by a seed-drawn amount: a line, a crescent either way.
		const double place = centralCount == 1 ? 0 : across / ((centralCount - 1) * .5 * 14.);
		const double along =
			centralCount == 1 ? 0 : 9 * std::sin(k * 2. + phase) + centralBow * (place * place - .5);
		// Aim each end into a gap between actual homes. A straight chain along
		// the home ring's phase points at one colony, especially with odd counts.
		const int pair = across < 0 ? r.nbTeams / 2 : 0;
		const auto &a = L.sites[pair], &b = L.sites[(pair + 1) % r.nbTeams];
		const double mx = (a.x + b.x) * .5, my = (a.y + b.y) * .5;
		const double axis = centralCount == 1 ? phase : std::atan2(my - cy, mx - cx);
		auto point = bent(cx + std::abs(across) * std::cos(axis) - along * std::sin(axis),
						  cy + std::abs(across) * std::sin(axis) + along * std::cos(axis));
		if (centralCount > 1)
		{
			const double dx = b.x - a.x, dy = b.y - a.y;
			const double correction =
				((point.x - mx) * dx + (point.y - my) * dy) / (dx * dx + dy * dy);
			const double taper = std::abs(across) / ((centralCount - 1) * .5 * 14.);
			point.x = int(point.x - correction * dx * taper);
			point.y = int(point.y - correction * dy * taper);
		}
		L.pools.push_back({point.x, point.y,
						   (r.nbTeams <= 3 ? 25.
							: compact      ? 24.
										   : 18.) *
							   innerScale,
						   (r.nbTeams <= 3 ? 20.
							: compact      ? 20.
										   : 14.) *
							   innerScale,
						   c.bounded("hungry-marches.pool-shape", 10000) * 2 * pi / 10000,
						   axis + pi / 2, true});
	}
	// Outer fields belong between actual neighbouring starts, including their
	// landscape bends. Sampling another independent ring can accidentally give
	// one colony a near-private field, particularly on rectangles and odd counts.
	if (r.nbTeams >= 3)
		for (int k = 0; k < count; ++k)
		{
			const auto &a = L.sites[k % r.nbTeams], &b = L.sites[(k + 1) % r.nbTeams];
			const double factor = r.nbTeams == 3   ? 1.0
								  : r.nbTeams == 4 ? .90
								  : r.nbTeams == 5 ? .80
												   : .70;
			const double mx = (a.x + b.x) * .5, my = (a.y + b.y) * .5;
			const double dx = b.x - a.x, dy = b.y - a.y;
			// Move inward along the pair's bisector, retaining equal geometric
			// access despite the landscape's bent and jittered home positions.
			const double projection = ((cx - mx) * dx + (cy - my) * dy) / (dx * dx + dy * dy);
			L.pools[k].x = int(mx + (1 - factor) * (cx - mx - projection * dx));
			L.pools[k].y = int(my + (1 - factor) * (cy - my - projection * dy));
			L.pools[k].angle = std::atan2(double(b.y - a.y), double(b.x - a.x)) + pi / 2;
		}
	// In a duel a ring gives each home its own side's farms. Put all pools
	// along the actual starts' perpendicular bisector instead; the finite
	// reserves remain at home and neither side gets a renewable back garden.
	if (r.nbTeams == 2)
	{
		const double mx = (L.sites[0].x + L.sites[1].x) * .5,
					 my = (L.sites[0].y + L.sites[1].y) * .5;
		const double angle =
			std::atan2(double(L.sites[1].y - L.sites[0].y), double(L.sites[1].x - L.sites[0].x));
		L.pools.clear();
		const int pairs = compact ? 1 : 1 + int(extra + .5);
		// The front bends: its middle leans toward one home and its ends toward the other.
		const double bend = compact ? 0 : int(c.bounded("hungry-marches.duel-bend", 11)) - 5;
		for (int pair = 0; pair < pairs; ++pair)
			for (int sign : {-1, 1})
			{
				const double across = sign * (35 + pair * 32);
				const double lean = bend * (1 - 2. * (pair + 1) / pairs);
				L.pools.push_back({int(mx - across * std::sin(angle) + lean * std::cos(angle)),
								   int(my + across * std::cos(angle) + lean * std::sin(angle)),
								   17 * outerScale, 18 * outerScale,
								   c.bounded("hungry-marches.duel-shores", 10000) * 2 * pi / 10000,
								   angle + pi / 2, false});
			}
		L.pools.push_back({int(mx + bend * std::cos(angle)), int(my + bend * std::sin(angle)),
						   14 * innerScale, 25 * innerScale,
						   c.bounded("hungry-marches.duel-shores", 10000) * 2 * pi / 10000,
						   angle + pi / 2, true});
	}
	// The fen's food is held near revision 3's: districts are drawn a little smaller, since
	// bare banks and boardwalk fords no longer hold growth back as beaches and sand fords did.
	// A duel's few districts are drawn larger and a compact map's crowded ones smaller for
	// the same reason, and the interior a little smaller than the districts between homes, so
	// the nearest food is not the part that shrank.
	for (auto &pool : L.pools)
	{
		const double shape = r.nbTeams == 2 ? (compact ? 1.04 : 1.02) : compact ? .76 : .90;
		const double size = shape * (pool.central ? (r.nbTeams <= 4 ? .86 : .92) : 1.03) *
							(.95 + c.bounded("hungry-marches.pool-size", 11) * .01);
		pool.rx *= size;
		pool.ry *= size;
		// An outer district is a promised harvest alternative: keep it big enough to be one,
		// with a floor that still lets central concentration move it.
		if (!pool.central)
		{
			pool.rx = std::max(pool.rx, 13.5 + (80 - options.concentration) * .1);
			pool.ry = std::max(pool.ry, 12. + (80 - options.concentration) * .05);
		}
	}
	// Outlying meadows: smaller shared wetlands beyond the home ring, each sited where two homes
	// are about equally far away in a straight line. Near ones are a worker's haul; far ones lie
	// out in the marches and want a forward inn. The walk is proved on the finished sketch
	// below, and a meadow that fails it is dropped rather than refused.
	const int innerPools = int(L.pools.size());
	const long long meadowBudget =
		std::min<long long>(r.nbTeams * 3, (long long)t.w * t.h / 16384);
	const int wantedMeadows =
		std::max(t.w, t.h) < 256 ? 0 : int(scaledCount(meadowBudget, options.meadows));
	if (wantedMeadows > 0)
	{
		const auto lure = periodicNoise(t.w, t.h, 48, c.stream("hungry-marches.meadow-sites"));
		// A third more are sited than asked for: some fail their walk below, and the spares
		// replace them. Spares left over are dropped, last sited first.
		const int soughtMeadows = wantedMeadows + (wantedMeadows + 2) / 3;
		struct Candidate
		{
			int score, x, y, homeA, homeB;
			bool far;
		};
		std::vector<int> dealt(L.sites.size(), 0);
		// Sites are sought to a tight tolerance first and a looser one if the map is still
		// short. Each meadow goes to the pair of homes that so far has least.
		for (int pass = 0; pass < 2 && int(L.pools.size()) - innerPools < soughtMeadows; ++pass)
		{
			std::vector<Candidate> candidates;
			for (int y = 0; y < t.h; y += 4)
				for (int x = 0; x < t.w; x += 4)
				{
					double nearest = 1e9, second = 1e9;
					int homeA = -1, homeB = -1;
					for (int k = 0; k < int(L.sites.size()); ++k)
					{
						const double d = std::sqrt(double(t.dist2(L.sites[k].x, L.sites[k].y, x, y)));
						if (d < nearest)
						{
							second = nearest;
							homeB = homeA;
							nearest = d;
							homeA = k;
						}
						else if (d < second)
						{
							second = d;
							homeB = k;
						}
					}
					const bool far = nearest > 92;
					if (nearest < 46 || nearest > 132 ||
						second - nearest > (far ? 14 : 10) * (pass ? 2.2 : 1.))
						continue;
					bool clear = true;
					for (int p = 0; p < int(L.pools.size()); ++p)
						if (std::sqrt(double(t.dist2(L.pools[p].x, L.pools[p].y, x, y))) <
							(p < innerPools ? std::max(L.pools[p].rx, L.pools[p].ry) * 1.1 + 28 : 46))
							clear = false;
					if (clear)
						candidates.push_back({lure[t.at(x, y)] / 64 -
												  int(std::abs(nearest - (far ? 112 : 64)) * 12) -
												  int((second - nearest) * 20) - (far ? 1200 : 0),
											  x, y, homeA, homeB, far});
				}
			std::stable_sort(candidates.begin(), candidates.end(),
							 [](const Candidate &a, const Candidate &b) { return a.score > b.score; });
			std::vector<unsigned char> used(candidates.size(), 0);
			while (int(L.pools.size()) - innerPools < soughtMeadows)
			{
				int pick = -1, need = 1 << 30;
				for (int k = 0; k < int(candidates.size()); ++k)
				{
					const auto &candidate = candidates[k];
					if (used[k])
						continue;
					bool apart = true;
					for (int p = innerPools; p < int(L.pools.size()); ++p)
						if (t.dist2(L.pools[p].x, L.pools[p].y, candidate.x, candidate.y) < 46 * 46)
							apart = false;
					if (!apart)
					{
						used[k] = 1;
						continue;
					}
					// The poorer of its two homes decides, then the pair's total, then the site.
					const int poorer = std::min(dealt[candidate.homeA], dealt[candidate.homeB]) * 64 +
									   dealt[candidate.homeA] + dealt[candidate.homeB];
					if (poorer < need)
					{
						need = poorer;
						pick = k;
					}
				}
				if (pick < 0)
					break;
				const auto candidate = candidates[pick];
				used[pick] = 1;
				++dealt[candidate.homeA];
				++dealt[candidate.homeB];
				// Meadows differ in size and shape as much as in place, never below a size
				// that holds a useful harvest.
				const double variation = .8 + c.bounded("hungry-marches.meadow-size", 41) * .01;
				const double size = (candidate.far ? 1.08 : .96) *
									(.9 + c.bounded("hungry-marches.meadow-size", 21) * .01);
				Pool meadow{candidate.x, candidate.y, std::max(11., 13. * variation * size),
							std::max(10., 11. / variation * size),
							c.bounded("hungry-marches.meadow-shape", 10000) * 2 * pi / 10000,
							c.bounded("hungry-marches.meadow-shape", 10000) * 2 * pi / 10000, false};
				meadow.outlying = true;
				meadow.far = candidate.far;
				L.pools.push_back(meadow);
			}
		}
	}
	c.telemetry.measure("hungry-marches.meadows-requested", wantedMeadows);
	// Every district draws its own character: where its fords cross, how they lean, and how
	// much of it is open water. An outer district has two fords and keeps renewable timber on
	// the bank beyond the second, which therefore never shares a component with grain. An
	// interior district is all grain and has one ford; a meadow draws either.
	for (auto &pool : L.pools)
	{
		pool.fordA = .30 + c.bounded("hungry-marches.fords", 17) * .01;
		pool.fordB = -(.32 + c.bounded("hungry-marches.fords", 17) * .01);
		pool.tilt = (int(c.bounded("hungry-marches.fords", 61)) - 30) * .01;
		const bool timbered = c.bounded("hungry-marches.fords", 2) == 0;
		if (pool.central || (pool.outlying && !timbered))
		{
			pool.fordA = (int(c.bounded("hungry-marches.fords", 41)) - 20) * .01;
			pool.fordB = -9;
		}
		pool.waterLength = .78 + c.bounded("hungry-marches.meres", 17) * .01;
		pool.waterWidth = .15 + c.bounded("hungry-marches.meres", 10) * .01;
	}
	// Winding channels join the inner meres into one fen: the interior ones chain together, and
	// most outer districts drain to their nearest interior one (the seed leaves some standing
	// alone). Each channel meanders by its own bends, scaled to its length. Meadows stand alone.
	{
		std::vector<int> centrals, outers;
		for (int p = 0; p < innerPools; ++p)
			(L.pools[p].central ? centrals : outers).push_back(p);
		for (size_t k = 1; k < centrals.size(); ++k)
			L.arms.push_back({centrals[k - 1], centrals[k], 0, 0, {}});
		for (int p : outers)
		{
			int nearest = -1;
			for (int q : centrals)
				if (nearest < 0 || t.dist2(L.pools[p].x, L.pools[p].y, L.pools[q].x, L.pools[q].y) <
									   t.dist2(L.pools[p].x, L.pools[p].y, L.pools[nearest].x,
											   L.pools[nearest].y))
					nearest = q;
			const bool drains = c.bounded("hungry-marches.arms", 100) < 72;
			if (nearest >= 0 && drains)
				L.arms.push_back({p, nearest, 0, 0, {}});
		}
		for (auto &arm : L.arms)
		{
			const auto &a = L.pools[arm.from], &b = L.pools[arm.to];
			const double bx = t.offsetX(a.x, b.x), by = t.offsetY(a.y, b.y);
			const double length = std::max(1., std::sqrt(bx * bx + by * by));
			// Ford the stretch that shows between the two meres; none when they already touch.
			const double from = std::max(a.rx, a.ry) * 1.1 / length;
			const double to = 1 - std::max(b.rx, b.ry) * 1.1 / length;
			const double place = .3 + c.bounded("hungry-marches.arm-fords", 41) * .01;
			arm.length = length;
			arm.ford = to - from < .08 ? -1 : from + (to - from) * place;
			const double swing = std::min(14., length * .17) *
								 (.6 + c.bounded("hungry-marches.arms", 41) * .01) *
								 (c.bounded("hungry-marches.arms", 2) ? 1 : -1);
			const double bends = 1 + c.bounded("hungry-marches.arms", 3) * .5;
			const double turn = c.bounded("hungry-marches.arms", 10000) * 2 * pi / 10000;
			const int pieces = std::max(8, int(length / 4));
			for (int k = 0; k <= pieces; ++k)
			{
				const double s = double(k) / pieces;
				const double aside =
					swing * std::sin(pi * s) * std::sin(2 * pi * bends * s + turn);
				arm.line.emplace_back(s * bx - aside * by / length, s * by + aside * bx / length);
			}
			arm.left = arm.right = arm.line[0].first;
			arm.top = arm.bottom = arm.line[0].second;
			for (const auto &point : arm.line)
			{
				arm.left = std::min(arm.left, point.first);
				arm.right = std::max(arm.right, point.first);
				arm.top = std::min(arm.top, point.second);
				arm.bottom = std::max(arm.bottom, point.second);
			}
		}
	}
	// The country is drawn from smooth fields of its own, so nothing reads as a stamp: a warp
	// that bends every shore and channel, a ripple that frays edges, crags and heath.
	L.scenery = periodicNoise(t.w, t.h, 18, c.stream("hungry-marches.scrub"));
	const auto dunes = periodicNoise(t.w, t.h, 38, c.stream("hungry-marches.dry-ground"));
	const auto warpX = fractalNoise(t.w, t.h, 32, 2, c.stream("hungry-marches.warp-x"));
	const auto warpY = fractalNoise(t.w, t.h, 32, 2, c.stream("hungry-marches.warp-y"));
	const auto ripple = fractalNoise(t.w, t.h, 12, 2, c.stream("hungry-marches.ripple"));
	const auto crags = fractalNoise(t.w, t.h, 44, 2, c.stream("hungry-marches.crags"));
	const auto wander = fractalNoise(t.w, t.h, 26, 3, c.stream("hungry-marches.roads"));
	const double warp = compact ? 4. : 7.;
	// The crag field is read through the same warp, nearly twice as strongly: its contours
	// would otherwise follow the lattice it was drawn on and stand as ruled bars.
	const auto crag = [&](int x, int y)
	{
		const int i = t.at(x, y);
		return crags[t.at(x + int((warpX[i] - 32768) / 32768. * 12), y + int((warpY[i] - 32768) / 32768. * 12))];
	};
	std::vector<unsigned char> rockTiles;
	const auto draw = [&]()
	{
		L.terrain.assign(n, GRASS);
		L.looks.assign(n, 0);
		L.field.assign(n, -1);
		L.capOf.assign(n, -1);
		L.roads.assign(n, 0);
		L.timber.assign(n, 0);
		rockTiles.assign(n, 0);
		std::vector<double> cosine, sine, bounds;
		for (const auto &pool : L.pools)
		{
			cosine.push_back(std::cos(pool.angle));
			sine.push_back(std::sin(pool.angle));
			// A relevant point has normalized radius <= 1.10 * 1.19, plus at most .20 bend and
			// the warp: twice the largest axis and the warp is conservative.
			bounds.push_back(2 * std::max(pool.rx, pool.ry) + warp);
		}
		for (int y = 0; y < t.h; ++y)
			for (int x = 0; x < t.w; ++x)
			{
				const int i = t.at(x, y);
				const double wx = (warpX[i] - 32768) / 32768. * warp,
							 wy = (warpY[i] - 32768) / 32768. * warp;
				const double fray = (ripple[i] - 32768) / 32768.;
				double best = 2.;
				int owner = -1;
				double u = 0, v = 0;
				bool crossingAny = false;
				for (int p = 0; p < int(L.pools.size()); ++p)
				{
					const auto &pool = L.pools[p];
					const double dx = t.offsetX(pool.x, x) + wx, dy = t.offsetY(pool.y, y) + wy;
					if (std::abs(dx) > bounds[p] || std::abs(dy) > bounds[p])
						continue;
					const double along = (dx * cosine[p] + dy * sine[p]) / pool.rx;
					const double across = (-dx * sine[p] + dy * cosine[p]) / pool.ry -
										  .20 * std::sin(along * 3 + pool.phase);
					const double shape = 1. + .13 * std::sin(along * 6 + pool.phase) +
										 .06 * std::cos(across * 5 - pool.phase);
					const double d = std::sqrt(along * along + across * across) / shape;
					// Preserve a neighbour's ford through overlapping shores where it is still
					// crossing that neighbour's own water and banks; nearest-district ownership
					// must not cut a route short. Beyond that it would only pave dry ground.
					if (d <= .85 && fordGap(pool, along, across) < fordHalfWidth)
						crossingAny = true;
					if (d < best)
					{
						best = d;
						owner = p;
						u = along;
						v = across;
					}
				}
				// The nearest channel, measured in the same bent space as the shores.
				double channel = 1e9, channelPlace = 0;
				bool channelFord = false;
				for (const auto &arm : L.arms)
				{
					const auto &a = L.pools[arm.from];
					const double px = t.offsetX(a.x, x) + wx, py = t.offsetY(a.y, y) + wy;
					if (px < arm.left - 12 || px > arm.right + 12 || py < arm.top - 12 ||
						py > arm.bottom + 12)
						continue;
					for (size_t k = 1; k < arm.line.size(); ++k)
					{
						const double ax = arm.line[k - 1].first, ay = arm.line[k - 1].second;
						const double bx = arm.line[k].first - ax, by = arm.line[k].second - ay;
						const double along = std::clamp(
							((px - ax) * bx + (py - ay) * by) / std::max(1e-9, bx * bx + by * by), 0., 1.);
						const double ex = px - ax - along * bx, ey = py - ay - along * by;
						const double d = std::sqrt(ex * ex + ey * ey);
						if (d < channel)
						{
							channel = d;
							channelPlace = (k - 1 + along) / (arm.line.size() - 1);
							channelFord =
								arm.ford >= 0 && std::abs(channelPlace - arm.ford) * arm.length < 2.;
						}
					}
				}
				// A channel swells in mid-course and narrows into the meres.
				const double channelWidth = 1.3 + 1.1 * std::sin(pi * channelPlace) + .5 * fray;
				double homeDistance = 1000;
				for (const auto &site : L.sites)
					homeDistance =
						std::min(homeDistance, std::sqrt(double(t.dist2(site.x, site.y, x, y))));
				const bool inside = owner >= 0 && best <= 1.10;
				const bool ford =
					inside && (fordGap(L.pools[owner], u, v) < fordHalfWidth || crossingAny);
				if (ford || (channelFord && channel < channelWidth + 2))
				{
					// Fords cut crops as well as water, and nothing grows on a boardwalk.
					L.terrain[i] = TRAIL;
					L.looks[i] = BOARDWALK;
					L.roads[i] = 1;
					L.capOf[i] = inside ? owner : -1;
					continue;
				}
				if (channel < channelWidth && homeDistance >= 24)
				{
					L.terrain[i] = WATER;
					continue;
				}
				if (!inside)
				{
					if (channel < channelWidth + 2.5 && fray > .08 && homeDistance >= 24)
					{
						// Reedy bars along the banks, in patches: slow going, nothing grows, and no
						// crop is held back.
						L.terrain[i] = MUDFLAT;
						L.roads[i] = 1;
					}
					else if (std::abs(crag(x, y) - 32768) < 1500 && dunes[i] > 27000 &&
							 L.scenery[i] > 20000 && best > 1.5 && channel > 10 && homeDistance > 34 &&
							 std::abs(crag(x + 1, y) - crag(x - 1, y)) +
									 std::abs(crag(x, y + 1) - crag(x, y - 1)) >
								 650)
					{
						// Ridges follow the contours of one smooth field where it slopes (a flat
						// would make a slab), broken by two others, so they wind and leave gaps.
						// They stand only in the outer country, clear of every inner harvest walk.
						const double ox = t.offsetX(cx, x) / (rx + 16), oy = t.offsetY(cy, y) / (ry + 16);
						rockTiles[i] = ox * ox + oy * oy > 1;
					}
					continue;
				}
				const auto &pool = L.pools[owner];
				const double open = u * u / pool.waterLength + v * v / pool.waterWidth;
				if (best > 1.)
				{
					// The cap that keeps crops on their own bank: barren, so it can be built on.
					L.terrain[i] = DIRT;
					L.roads[i] = 1;
					L.capOf[i] = owner;
				}
				else if (open < 1 + .22 * fray)
					L.terrain[i] = WATER;
				else if (open < 1 + .22 * fray + shoreMud * (compact ? 1.5 : 1.) * pool.shore * (1 + fray) &&
						 homeDistance >= 22 && !(u < pool.fordB - .05 && !pool.central))
				{
					// A muddy shore of uneven width, absent in places: the wettest ground is
					// marsh, not ploughland, which is what holds the fen's food near revision 3's
					// now that no beach or sand ford holds growth back. Timber banks keep their
					// shore: trees stand in the water's edge.
					L.terrain[i] = MUDFLAT;
					L.roads[i] = 1;
				}
				else if (homeDistance >= 22)
				{
					L.field[i] = owner;
					// A third bank, beyond the second ford, holds renewable timber without
					// competing with the grain.
					L.timber[i] = u < pool.fordB - .05 && !pool.central;
				}
				// A bank within 22 tiles of a home is left as open grass: no field reaches a
				// dooryard, and the rim drawn below parts it from the crops.
			}
		// Rasterize the cap in corner space too: a fractional-width outline can
		// skip a diagonal corner on a compact map. One closed corner row is sufficient
		// to stop eight-neighbour crop growth after tile conversion.
		const auto beforeCap = L.terrain;
		for (int i = 0; i < n; ++i)
			if (L.field[i] >= 0)
				for (int dy = -1; dy <= 1; ++dy)
					for (int dx = -1; dx <= 1; ++dx)
					{
						const int j = t.at(t.remainderX(i) + dx, i / t.w + dy);
						if (L.field[j] < 0 && !L.roads[j] && beforeCap[j] == GRASS)
						{
							L.terrain[i] = DIRT;
							L.roads[i] = 1;
							L.capOf[i] = L.field[i];
						}
					}
		// Crags are drawn as tiles at least three across, and rock stands on the vertices
		// every one of whose tiles is rock.
		rockTiles = openMask(t, rockTiles, 1);
		// A ridge may not seal ground off: where one closes a ring, open it and look again.
		for (int round = 0; round < 4; ++round)
		{
			for (int i = 0; i < n; ++i)
				if (L.terrain[i] == RIDGE_ROCK)
					L.terrain[i] = GRASS;
			const auto rock = rockVertices(t, rockTiles);
			for (int i = 0; i < n; ++i)
				if (rock[i] && L.terrain[i] == GRASS)
					L.terrain[i] = RIDGE_ROCK;
			const auto walkable = walkableTiles(L.terrain, t);
			const auto reach = reachFrom(t, {t.at(L.sites[0].x, L.sites[0].y)}, walkable, n);
			std::vector<unsigned char> sealed = walkable;
			for (int i : reach.tiles)
				sealed[i] = 0;
			const auto breach = dilate(t, sealed, 3);
			bool opened = false;
			for (int i = 0; i < n; ++i)
				if (rockTiles[i] && breach[i])
				{
					rockTiles[i] = 0;
					opened = true;
				}
			if (!opened)
				break;
			rockTiles = openMask(t, rockTiles, 1);
		}
		// Leave the sketch painted from the ridges as they finally stand.
		for (int i = 0; i < n; ++i)
			if (L.terrain[i] == RIDGE_ROCK)
				L.terrain[i] = GRASS;
		const auto rock = rockVertices(t, rockTiles);
		for (int i = 0; i < n; ++i)
			if (rock[i] && L.terrain[i] == GRASS)
				L.terrain[i] = RIDGE_ROCK;
	};
	draw();
	// No district between two homes may be far richer or poorer than the rest: a start beside
	// a rich one breaks away from its rivals. Measure each on the sketch and give the rich
	// ones a wider shore and the poor ones a narrower.
	{
		const auto fertility = cropGrowthField(L.terrain, t);
		const auto pure = pureTiles(L.terrain, t, GRASS);
		std::vector<long long> potential(L.pools.size(), 0);
		for (int i = 0; i < n; ++i)
			if (L.field[i] >= 0 && pure[i] && !L.timber[i])
				potential[L.field[i]] += fertility.values()[i];
		bool widened = false;
		for (int p = 0; p < innerPools; ++p)
		{
			const double held = double(potential[p]) / Fertility::kScale;
			if (L.pools[p].central)
				continue;
			if (held > richestOuterDistrict)
			{
				L.pools[p].shore = std::min(3.5, std::pow(held / richestOuterDistrict, 1.6));
				widened = true;
			}
			else if (held < poorestOuterDistrict * (compact ? .5 : 1.))
			{
				// And a poor one a narrower shore, down to none.
				L.pools[p].shore = std::pow(held / (poorestOuterDistrict * (compact ? .5 : 1.)), 2.5);
				widened = true;
			}
		}
		c.telemetry.measure("hungry-marches.districts-trimmed", widened ? 1 : 0);
		if (widened)
			draw();
	}
	// Prove every meadow's walk on the sketch: two homes within the outlying bound and a bounded
	// gap between them, approaching round the crops. Drop the ones that fail and draw again.
	int dropped = 0;
	for (int round = 0; round < 3 && int(L.pools.size()) > innerPools; ++round)
	{
		// Walk as the finished map will let a worker walk, round the crops and the stone at a
		// ridge's foot, twice over: once with scrub on all the ground it may take and once with
		// none, since the wood setting decides how much stands and a meadow must be fair in both.
		const auto ridgeFoot = dilate(t, rockTiles, 2);
		std::vector<unsigned char> sound(L.pools.size(), 1);
		for (int scrubbed = 0; scrubbed < 2; ++scrubbed)
		{
			auto open = walkableTiles(L.terrain, t);
			for (int i = 0; i < n; ++i)
				if (L.field[i] >= 0 || ridgeFoot[i] || (scrubbed && L.scenery[i] > 51000))
					open[i] = 0;
			std::vector<int> first(L.pools.size(), 1000), second(L.pools.size(), 1000);
			for (const auto &site : L.sites)
			{
				const auto reach = reachFrom(t, {t.at(site.x, site.y)}, open, farWalk - sketchMargin);
				std::vector<int> walk(L.pools.size(), -1);
				// As the final check measures it: to the first standing tile beside the meadow's
				// grain, which may be on the far bank from where a home first meets its cap.
				for (size_t j = 0; j < reach.tiles.size(); ++j)
				{
					const int at = reach.tiles[j];
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
						{
							const int i = t.at(t.remainderX(at) + dx, at / t.w + dy), p = L.field[i];
							if (p >= innerPools && !L.timber[i] && walk[p] < 0 &&
								reach.steps[j] < (L.pools[p].far ? farWalk : outlyingWalk) - sketchMargin)
								walk[p] = reach.steps[j] + 1;
						}
				}
				for (int p = innerPools; p < int(L.pools.size()); ++p)
					if (walk[p] >= 0)
					{
						if (walk[p] < first[p])
						{
							second[p] = first[p];
							first[p] = walk[p];
						}
						else if (walk[p] < second[p])
							second[p] = walk[p];
					}
			}
			for (int p = innerPools; p < int(L.pools.size()); ++p)
				if (second[p] >= 1000 || second[p] - first[p] > maximumRivalGap - 16)
					sound[p] = 0;
		}
		// A meadow must also hold a harvest worth the walk once its neighbours and the
		// country have taken their share of its ground.
		std::vector<int> grain(L.pools.size(), 0);
		for (int i = 0; i < n; ++i)
			if (L.field[i] >= innerPools && !L.timber[i])
				++grain[L.field[i]];
		std::vector<Pool> kept(L.pools.begin(), L.pools.begin() + innerPools);
		for (int p = innerPools; p < int(L.pools.size()); ++p)
			if (sound[p] && grain[p] >= 60)
				kept.push_back(L.pools[p]);
		while (int(kept.size()) - innerPools > wantedMeadows)
			kept.pop_back();
		if (kept.size() == L.pools.size())
			break;
		dropped += int(L.pools.size() - kept.size());
		L.pools = kept;
		draw();
	}
	L.rock = rockTiles;
	c.telemetry.measure("hungry-marches.meadows", int(L.pools.size()) - innerPools);
	// How many the map asked for and could not hold: no site two homes share, or no sound walk.
	c.telemetry.measure("hungry-marches.meadows-short",
						std::max(0, wantedMeadows - (int(L.pools.size()) - innerPools)));
	c.telemetry.measure("hungry-marches.meadows-dropped", dropped);
	// A road from every home's dooryard to the fen, and two to every meadow. The walk
	// is costed with fine noise so that it wanders, and never crosses a field, water or rock.
	{
		const auto walkable = walkableTiles(L.terrain, t);
		std::vector<unsigned char> paved(n, 0);
		const auto lay = [&](const Site &site, int meadow)
		{
			std::vector<int> sources;
			std::vector<unsigned char> goal(n, 0);
			bool any = false;
			for (int i = 0; i < n; ++i)
			{
				if (t.chebyshev(site.x, site.y, t.remainderX(i), i / t.w) == 6 && walkable[i] &&
					L.terrain[i] == GRASS)
					sources.push_back(i);
				if (L.capOf[i] >= 0 && walkable[i] &&
					(meadow < 0 ? !L.pools[L.capOf[i]].outlying : L.capOf[i] == meadow))
					goal[i] = any = true;
			}
			if (!any || sources.empty())
				return;
			const auto route = cheapestWalk(
				t, GridNeighbors::Eight, sources, goal,
				[&](int, int to, int dx, int dy)
				{
					if (!walkable[to] || L.field[to] >= 0 || L.rock[to] || L.terrain[to] == MUDFLAT)
						return -1;
					// A road leaves its own dooryard and gives every other home a wide berth: one
					// skirting a home would ring it, and the home's wood would fill the ring.
					for (const auto &other : L.sites)
						if (t.chebyshev(other.x, other.y, t.remainderX(to), to / t.w) <
							(&other == &site ? 6 : 15))
							return -1;
					// Cost by distance, so a diagonal step earns no discount from the noise.
					const int length = dx && dy ? 14 : 10;
					// Broad swells turn the road over tens of tiles and fine ones every few, each
					// raised to a power so the walk threads the low ground instead of averaging
					// across it; with either alone it runs in straight octile legs.
					const double broad = wander[to] / 65535., fine = ripple[to] / 65535.;
					return paved[to] ? length / 2
									 : length + int(length * (9 * broad * broad + 16 * fine * fine * fine));
				});
			// A stub of a few tiles is no road.
			if (route.size() < 10)
				return;
			// The walk steps by tiles and so runs in straight octile legs. Lay the road along its
			// moving average instead, wherever that still lies on ground a road may take; a road
			// that would leave such ground keeps the walk as found.
			const int ox = t.remainderX(route[0]), oy = route[0] / t.w;
			std::vector<std::pair<double, double>> walk;
			for (int i : route)
				walk.emplace_back(ox + t.offsetX(ox, t.remainderX(i)), oy + t.offsetY(oy, i / t.w));
			// Then bend it through the warp that bends the shores, pinned at both ends: a walk on
			// a grid turns only by eighths, and a road should not.
			std::vector<std::pair<double, double>> bent;
			const int count = int(walk.size()), window = 3;
			for (int k = 0; k < count; ++k)
			{
				double sx = 0, sy = 0;
				int taken = 0;
				for (int j = std::max(0, k - window); j <= std::min(count - 1, k + window); ++j, ++taken)
				{
					sx += walk[j].first;
					sy += walk[j].second;
				}
				const double weight = std::min({1., k / 8., (count - 1 - k) / 8.});
				const double px = walk[k].first + (sx / taken - walk[k].first) * weight,
							 py = walk[k].second + (sy / taken - walk[k].second) * weight;
				const int at = t.at(int(std::lround(px)), int(std::lround(py)));
				bent.emplace_back(px + (warpX[at] - 32768) / 32768. * 6 * weight,
								  py + (warpY[at] - 32768) / 32768. * 6 * weight);
			}
			std::vector<int> smooth;
			for (int k = 0; k < count; ++k)
			{
				// Join each point to the next, so the bend never leaves a gap.
				const double ax = bent[k].first, ay = bent[k].second;
				const double bx = bent[std::min(count - 1, k + 1)].first,
							 by = bent[std::min(count - 1, k + 1)].second;
				const int steps = std::max(1, int(std::ceil(std::max(std::abs(bx - ax), std::abs(by - ay)))));
				for (int j = 0; j < steps; ++j)
				{
					const int i = t.at(int(std::lround(ax + (bx - ax) * j / steps)),
									   int(std::lround(ay + (by - ay) * j / steps)));
					if (smooth.empty() || smooth.back() != i)
						smooth.push_back(i);
				}
			}
			bool sound = true;
			for (size_t k = 0; k < smooth.size() && sound; ++k)
			{
				const int i = smooth[k];
				sound = walkable[i] && L.field[i] < 0 && !L.rock[i] && L.terrain[i] != MUDFLAT;
				for (const auto &other : L.sites)
					if (&other != &site && t.chebyshev(other.x, other.y, t.remainderX(i), i / t.w) < 13)
						sound = false;
			}
			for (int i : sound ? smooth : route)
				paved[i] = 1;
		};
		for (const auto &site : L.sites)
			lay(site, -1);
		// Both of a meadow's nearest homes get a road to it: the haul is the same kind of walk
		// for each rival, and no later scatter of scrub can close either approach.
		for (int p = innerPools; p < int(L.pools.size()); ++p)
		{
			std::vector<std::pair<int, int>> nearest;
			for (int k = 0; k < int(L.sites.size()); ++k)
				nearest.emplace_back(t.dist2(L.sites[k].x, L.sites[k].y, L.pools[p].x, L.pools[p].y), k);
			std::sort(nearest.begin(), nearest.end());
			for (int k = 0; k < 2 && k < int(nearest.size()); ++k)
				lay(L.sites[nearest[k].second], p);
		}
		paveRoute(L.terrain, t, paved, 2, TRAIL,
				  [&](int vertex) { return L.terrain[vertex] == GRASS || L.terrain[vertex] == DIRT; });
		// Paving a tile sets its four corners, which its neighbours share: none of them may
		// take a deposit either.
		const auto verge = dilate(t, paved, 1);
		int roadTiles = 0;
		for (int i = 0; i < n; ++i)
		{
			L.roads[i] |= verge[i];
			roadTiles += paved[i];
		}
		c.telemetry.measure("hungry-marches.road-tiles", roadTiles);
	}
	// One look per rule group: heath for every barren cap and dry patch, the plain road for
	// tracks, and boardwalk (laid above) only where a ford is over or beside water.
	{
		std::vector<unsigned char> wet(n, 0);
		for (int i = 0; i < n; ++i)
			wet[i] = L.terrain[i] == WATER;
		const auto fromWater = distanceSquaredTo(t, wet);
		for (int i = 0; i < n; ++i)
			if (L.terrain[i] == DIRT)
				L.looks[i] = HEATH;
			else if (L.terrain[i] == MUDFLAT)
				L.looks[i] = MUD;
			else if (L.looks[i] == BOARDWALK && (fromWater[i] < 0 || fromWater[i] > 6))
				L.looks[i] = 0; // a ford's run across dry ground is the plain road
	}
	L.composed = composeLooks(L.terrain, L.looks);
	const auto grass = pureTiles(L.terrain, t, GRASS);
	L.fertility = cropGrowthField(L.terrain, t);
	for (int i = 0; i < n; ++i)
		if (!grass[i])
			L.field[i] = -1;
	const auto components = connectedRegions(grass, t.w, t.h, true, GridNeighbors::Eight);
	L.component = components;
	std::vector<int> woodVotes(n, 0), totalVotes(n, 0);
	for (int i = 0; i < n; ++i)
		if (L.field[i] >= 0 && components[i] >= 0)
		{
			++totalVotes[components[i]];
			woodVotes[components[i]] += L.timber[i];
		}
	// A bank shared with an interior district belongs wholly to grain.
	for (int i = 0; i < n; ++i)
		if (L.field[i] >= 0 && L.pools[L.field[i]].central && components[i] >= 0)
			woodVotes[components[i]] = 0;
	for (int i = 0; i < n; ++i)
		if (L.field[i] >= 0 && components[i] >= 0)
			L.timber[i] = woodVotes[components[i]] * 2 > totalVotes[components[i]];
	// Clipped shores can leave a token grain sliver beside a substantial wood
	// bank. Restore its timber components so that district is a useful
	// harvest alternative; never mix competing trees and wheat on one bank.
	L.grainCapacity.assign(L.pools.size(), 0);
	L.grainPotential.assign(L.pools.size(), 0);
	for (int i = 0; i < n; ++i)
		if (L.field[i] >= 0 && !L.timber[i] && L.fertility.values()[i] > 0)
		{
			++L.grainCapacity[L.field[i]];
			L.grainPotential[L.field[i]] += L.fertility.values()[i];
		}
	std::vector<unsigned char> restore(n, 0), restoredPool(L.pools.size(), 0);
	for (int i = 0; i < n; ++i)
	{
		const int p = L.field[i];
		if (p >= 0 && L.timber[i] && L.fertility.values()[i] > 0 &&
			(L.grainCapacity[p] < 24 || L.grainPotential[p] < 3 * Fertility::kScale))
		{
			restore[L.component[i]] = 1;
			restoredPool[p] = 1;
		}
	}
	for (int i = 0; i < n; ++i)
		if (L.field[i] >= 0 && restore[L.component[i]])
			L.timber[i] = 0;
	c.telemetry.measure("hungry-marches.restored-grain-banks",
						std::accumulate(restoredPool.begin(), restoredPool.end(), 0));
	std::fill(L.grainCapacity.begin(), L.grainCapacity.end(), 0);
	std::fill(L.grainPotential.begin(), L.grainPotential.end(), 0);
	for (int i = 0; i < n; ++i)
		if (L.field[i] >= 0 && !L.timber[i] && L.fertility.values()[i] > 0)
		{
			++L.grainCapacity[L.field[i]];
			L.grainPotential[L.field[i]] += L.fertility.values()[i];
		}
	dealStarts(c, L.sites, "hungry-marches.deal");
	c.telemetry.measure("hungry-marches.outer-districts", innerPools - centralCount);
	c.telemetry.measure("hungry-marches.central-districts", centralCount);
	return L;
}

Layout design(const GenerationRequest &r, GenerationContext &c)
{
	return cachedDesign<Layout>(r, c, designAfresh);
}
std::string foodAccess(const GenerationWorld &game, const Layout &L, int teams, bool future,
					   GenerationTelemetry *telemetry = nullptr)
{
	const auto &t = L.t;
	const auto workers = unitTilesByTeam(game.map, teams);
	auto open = walkableTiles(game.map);
	if (future)
		for (int i = 0; i < t.size(); ++i)
			if (L.field[i] >= 0)
				open[i] = 0;
	if (future)
	{
		const auto reach = reachFrom(t, workers[0], open, t.size());
		std::vector<unsigned char> reached(t.size(), 0);
		for (int i : reach.tiles)
			reached[i] = 1;
		for (int team = 1; team < teams; ++team)
			if (std::none_of(workers[team].begin(), workers[team].end(),
							 [&](int i) { return reached[i]; }))
				return "Mature crops disconnect the colonies.";
	}
	std::vector<int> visitors(L.pools.size(), 0), first(L.pools.size(), 1000),
		second(L.pools.size(), 1000);
	std::vector<std::vector<int>> approaches, harvests;
	for (int team = 0; team < teams; ++team)
	{
		const auto reach = reachFrom(t, workers[team], open, farWalk);
		std::vector<int> distances(L.pools.size(), -1), targets(L.pools.size(), -1);
		for (size_t j = 0; j < reach.tiles.size(); ++j)
		{
			const int at = reach.tiles[j];
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int i = t.at(t.remainderX(at) + dx, at / t.w + dy), p = L.field[i];
					if (p >= 0 && !L.timber[i] &&
						((future && L.fertility.values()[i] > 0) ||
						 (!future && game.map.getResource(t.remainderX(i), i / t.w).type == WHEAT)) &&
						distances[p] < 0 &&
						reach.steps[j] < (L.pools[p].far ? farWalk : L.pools[p].outlying ? outlyingWalk : innerWalk))
					{
						distances[p] = reach.steps[j] + 1;
						targets[p] = i;
					}
				}
		}
		approaches.push_back(distances);
		harvests.push_back(targets);
		int alternatives = 0;
		for (int p = 0; p < int(L.pools.size()); ++p)
			if (distances[p] >= 0)
			{
				++visitors[p];
				if (!L.pools[p].central && !L.pools[p].outlying && distances[p] <= 64 &&
					L.grainCapacity[p] >= 24 &&
					L.grainPotential[p] >= 3 * Fertility::kScale)
					++alternatives;
				if (distances[p] < first[p])
				{
					second[p] = first[p];
					first[p] = distances[p];
				}
				else if (distances[p] < second[p])
					second[p] = distances[p];
			}
		if (alternatives < 2)
		{
			// Name the colony and what each outer district offered it: walk/tiles/potential.
			std::string detail;
			for (int p = 0; p < int(L.pools.size()); ++p)
				if (!L.pools[p].central && !L.pools[p].outlying)
					detail += " " + std::to_string(distances[p]) + "/" +
							  std::to_string(L.grainCapacity[p]) + "/" +
							  std::to_string(L.grainPotential[p] / Fertility::kScale);
			return "A colony cannot reach two outer harvest alternatives within 64 steps: colony " +
				   std::to_string(team + 1) + " finds" + detail;
		}
	}
	for (int p = 0; p < int(L.pools.size()); ++p)
	{
		if (!L.grainCapacity[p])
			continue;
		if (visitors[p] < 2)
			return "A farming district is not accessible to two rival colonies within its walk: "
				   "district " +
				   std::to_string(p) + " walks " + std::to_string(first[p]) + "/" +
				   std::to_string(second[p]) + " capacity " + std::to_string(L.grainCapacity[p]);
		// A long haul to an outlying meadow may differ by more steps than a short walk to the
		// fen: the allowance grows with the nearer rival's own walk.
		const int allowed = maximumRivalGap + (L.pools[p].outlying ? first[p] / 4 : 0);
		if ((first[p] < 8 && second[p] - first[p] > 12) || second[p] - first[p] > allowed)
		{
			std::vector<std::pair<int, int>> nearest;
			for (int team = 0; team < teams; ++team)
				if (approaches[team][p] >= 0)
					nearest.emplace_back(approaches[team][p], team);
			std::sort(nearest.begin(), nearest.end());
			std::string detail;
			for (int k = 0; k < 2; ++k)
			{
				const int team = nearest[k].second, at = harvests[team][p];
				const auto &home = L.sites[team];
				detail += " home(" + std::to_string(home.x) + "," + std::to_string(home.y) +
						  ") grain(" + std::to_string(t.remainderX(at)) + "," + std::to_string(at / t.w) +
						  ")";
			}
			return "A shared field is too private: district " + std::to_string(p) + " walks " +
				   std::to_string(first[p]) + "/" + std::to_string(second[p]) + detail;
		}
		if (telemetry)
		{
			telemetry->measure(future ? "hungry-marches.field.mature-closest-walk"
									  : "hungry-marches.field.closest-walk",
							   first[p], p);
			telemetry->measure(future ? "hungry-marches.field.mature-rival-walk"
									  : "hungry-marches.field.rival-walk",
							   second[p], p);
		}
	}
	return {};
}

bool generate(GenerationWorld &game, GenerationContext &c)
{
	c.stage = "hungry marches landscape";
	const auto L = design(c.request, c);
	if (!L.failure.empty())
	{
		c.detail = L.failure;
		return false;
	}
	const auto &t = L.t;
	HungryMarchesOptions o(c.request);
	writeVertices(game.map, L.composed);
	for (int k = 0; k < c.request.nbTeams; ++k)
		game.addTeam();
	for (int k = 0; k < c.request.nbTeams; ++k)
	{
		const auto &s = L.sites[k];
		std::vector<unsigned char> home(t.size(), 0);
		for (int y = -9; y <= 9; ++y)
			for (int x = -9; x <= 9; ++x)
				home[t.at(s.x + x, s.y + y)] = 1;
		if (!placeSettlement(game, c, k, home, {s.x, s.y}, "hungry-marches.settlements"))
			return false;
	}
	c.stage = "hungry marches finite reserves";
	for (int k = 0; k < c.request.nbTeams; ++k)
	{
		const auto &s = L.sites[k];
		const int ax = s.x - int(7 * std::cos(s.angle)), ay = s.y - int(7 * std::sin(s.angle));
		const auto dry = [&](int i)
		{
			return L.field[i] < 0 && !L.roads[i] && !L.fertility.values()[i] &&
				   t.chebyshev(s.x, s.y, t.remainderX(i), i / t.w) >= 6 &&
				   t.chebyshev(s.x, s.y, t.remainderX(i), i / t.w) <= 16;
		};
		const int ration = o.ration;
		const auto food = growPatchesNear(game.map, t, ax, ay, 24, WHEAT, ration, dry);
		const auto timberGround = [&](int i)
		{
			return L.field[i] < 0 && !L.roads[i] && !L.fertility.values()[i] &&
				   t.chebyshev(s.x, s.y, t.remainderX(i), i / t.w) >= 6 &&
				   t.chebyshev(s.x, s.y, t.remainderX(i), i / t.w) <= 24;
		};
		const auto quarryGround = [&](int i)
		{
			return L.field[i] < 0 && !L.roads[i] &&
				   t.chebyshev(s.x, s.y, t.remainderX(i), i / t.w) >= 8 &&
				   t.chebyshev(s.x, s.y, t.remainderX(i), i / t.w) <= 24;
		};
		const auto wood = growPatchesNear(game.map, t, s.x - int(9 * std::sin(s.angle)),
										  s.y + int(9 * std::cos(s.angle)), 24, WOOD,
										  18 + int(scaledCount(52, o.wood)), timberGround);
		const auto stone = growPatchesNear(game.map, t, s.x + int(11 * std::sin(s.angle)),
										   s.y - int(11 * std::cos(s.angle)), 24, STONE,
										   2 + int(scaledCount(4, o.stone)), quarryGround);
		if (food.tiles < ration || wood.tiles < 18 || stone.tiles < 2)
		{
			c.detail = "Colony " + std::to_string(k + 1) + " has dry supplies " +
					   std::to_string(food.tiles) + "/" + std::to_string(ration) + " wheat, " +
					   std::to_string(wood.tiles) + "/18 wood, " + std::to_string(stone.tiles) +
					   "/2 stone; use fewer colonies or a larger map.";
			return false;
		}
		// Beyond the kit, the dry scrub falls where the noise puts it; every home also gets the
		// same copse a short walk out, so no colony runs out of wood because of where it stood.
		const auto copseGround = [&](int i)
		{
			// Ragged and thinned, so it reads as scrub and not as a planted block.
			if (L.field[i] >= 0 || L.roads[i] || L.fertility.values()[i] || L.scenery[i] < 26000 ||
				(unsigned(i) * 2654435761u >> 27) % 5 == 0)
				return false;
			for (const auto &other : L.sites)
				if (t.chebyshev(other.x, other.y, t.remainderX(i), i / t.w) < 20)
					return false;
			return true;
		};
		const auto copse = growPatchesNear(game.map, t, s.x + int(32 * std::cos(s.angle)),
										   s.y + int(32 * std::sin(s.angle)), 18, WOOD,
										   int(scaledCount(44, o.wood)), copseGround);
		c.telemetry.measure("hungry-marches.home.copse", copse.tiles, k);
		c.telemetry.measure("hungry-marches.home.wheat", food.tiles, k);
		c.telemetry.measure("hungry-marches.home.wood", wood.tiles, k);
		c.telemetry.measure("hungry-marches.home.wood-requested", 18 + int(scaledCount(52, o.wood)),
							k);
		c.telemetry.measure("hungry-marches.home.stone", stone.tiles, k);
		c.telemetry.measure("hungry-marches.home.stone-requested", 2 + int(scaledCount(4, o.stone)),
							k);
	}
	c.stage = "hungry marches shared harvest";
	for (int p = 0; p < int(L.pools.size()); ++p)
	{
		std::vector<int> tiles;
		for (int i = 0; i < t.size(); ++i)
			if (L.field[i] == p && !L.timber[i] && L.fertility.values()[i] > 0)
				tiles.push_back(i);
		c.shuffle(tiles.begin(), tiles.end(), "hungry-marches.wheat");
		std::vector<unsigned char> seeded(t.size(), 0);
		int planted = 0;
		long long potential = 0;
		// Crossings isolate banks permanently. Every productive grass component
		// gets a seed, even at zero optional wheat; otherwise its advertised
		// growing capacity would never become available to a player.
		for (int i : tiles)
		{
			potential += L.fertility.values()[i];
			if (!seeded[L.component[i]] && game.map.isResourceAllowed(t.remainderX(i), i / t.w, WHEAT))
			{
				game.map.setResourceByIndex(t.remainderX(i), i / t.w, WHEAT, 1);
				seeded[L.component[i]] = 1;
				++planted;
			}
		}
		const int wanted =
			std::min(int(tiles.size()), planted + int(tiles.size()) * o.wheat * 65 / 20000);
		for (int i : tiles)
			if (planted < wanted && !game.map.isResource(t.remainderX(i), i / t.w) &&
				game.map.isResourceAllowed(t.remainderX(i), i / t.w, WHEAT))
			{
				game.map.setResourceByIndex(t.remainderX(i), i / t.w, WHEAT, 1);
				++planted;
			}
		c.telemetry.measure("hungry-marches.field.wheat", planted, p);
		c.telemetry.measure("hungry-marches.field.x", L.pools[p].x, p);
		c.telemetry.measure("hungry-marches.field.y", L.pools[p].y, p);
		c.telemetry.measure("hungry-marches.field.crop-tiles", int(tiles.size()), p);
		c.telemetry.measure("hungry-marches.field.omitted", tiles.empty() ? 1 : 0, p);
		c.telemetry.measure("hungry-marches.field.growth-potential",
							double(potential) / Fertility::kScale, p);
		c.telemetry.measure("hungry-marches.field.central", L.pools[p].central ? 1 : 0, p);
		c.telemetry.measure("hungry-marches.field.outlying",
							L.pools[p].far ? 2 : L.pools[p].outlying ? 1 : 0, p);
	}
	// The ridges are the outer country's quarries: some carry a knot of stone at the foot,
	// never cut into the rock.
	{
		const auto ridges = connectedRegions(L.rock, t.w, t.h, true, GridNeighbors::Eight);
		const auto foot = dilate(t, L.rock, 2);
		std::vector<int> feet, size, faces;
		for (int i = 0; i < t.size(); ++i)
		{
			if (ridges[i] >= 0)
			{
				if (ridges[i] >= int(size.size()))
					size.resize(ridges[i] + 1, 0);
				++size[ridges[i]];
			}
			if (foot[i] && !L.rock[i] && !L.roads[i] && L.field[i] < 0)
				feet.push_back(i);
		}
		faces.assign(size.size(), 0);
		c.shuffle(feet.begin(), feet.end(), "hungry-marches.ridge-stone");
		// A few dense knots, about three to a colony over the whole map: stone is permanent,
		// and the quarries by each home stay the supply a colony can count on.
		int stone = 0, knots = 0;
		const int wanted = int(scaledCount(c.request.nbTeams * 3, o.stone));
		for (int i : feet)
		{
			if (knots >= wanted)
				break;
			int ridge = -1;
			for (int dy = -2; dy <= 2 && ridge < 0; ++dy)
				for (int dx = -2; dx <= 2 && ridge < 0; ++dx)
					ridge = ridges[t.at(t.remainderX(i) + dx, i / t.w + dy)];
			if (ridge < 0 || size[ridge] < 30 || faces[ridge] >= 1)
				continue;
			++faces[ridge];
			++knots;
			stone += growPatchesNear(game.map, t, t.remainderX(i), i / t.w, 3, STONE, 8,
									 [&](int j) { return foot[j] && !L.rock[j] && !L.roads[j] && L.field[j] < 0; })
						 .tiles;
		}
		c.telemetry.measure("hungry-marches.crag-stone", stone);
	}
	int timber = 0, scrub = 0;
	long long timberPotential = 0;
	std::vector<unsigned char> timberSeeded(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
	{
		bool home = false;
		for (const auto &site : L.sites)
			if (t.chebyshev(site.x, site.y, t.remainderX(i), i / t.w) < 20)
				home = true;
		const bool renewable = L.field[i] >= 0 && L.timber[i] && L.fertility.values()[i] > 0;
		if (renewable)
			timberPotential += L.fertility.values()[i];
		const bool seed = renewable && !timberSeeded[L.component[i]];
		const bool dry =
			!home && L.field[i] < 0 && !L.roads[i] && !L.fertility.values()[i] &&
			L.scenery[i] > 51000;
		if ((renewable || dry) &&
			(c.bounded("hungry-marches.timber", 100) < unsigned(10 + o.wood * 40 / 100) || seed) &&
			!game.map.isResource(t.remainderX(i), i / t.w) &&
			game.map.isResourceAllowed(t.remainderX(i), i / t.w, WOOD))
		{
			game.map.setResourceByIndex(t.remainderX(i), i / t.w, WOOD, 1);
			if (renewable)
			{
				++timber;
				timberSeeded[L.component[i]] = 1;
			}
			else
				++scrub;
		}
	}
	c.telemetry.measure("hungry-marches.renewable-timber", timber);
	c.telemetry.measure("hungry-marches.timber-growth-potential",
						double(timberPotential) / Fertility::kScale);
	c.telemetry.measure("hungry-marches.dry-scrub", scrub);
	// Other renewable resources live at the frontier too; no ambient wheat pass.
	seedAlgae(game.map, c, t, "hungry-marches.algae", o.algae, AlgaeBand::shallows(2, 4));
	c.detail = foodAccess(game, L, c.request.nbTeams, false, &c.telemetry);
	return c.detail.empty();
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &c)
{
	GenerationContext replay(c.request);
	const auto L = design(c.request, replay);
	if (const auto mismatch = designMismatch(L, game.map, "hungry marches"); !mismatch.empty())
		return mismatch;
	const auto &t = L.t;
	const auto grass = pureTiles(game.map, GRASS);
	const auto components = connectedRegions(grass, t.w, t.h, true, GridNeighbors::Eight);
	std::vector<unsigned char> shared(t.size(), 0), kinds(t.size(), 0);
	int privateWheat = 0;
	for (int i = 0; i < t.size(); ++i)
		if (L.field[i] >= 0 && components[i] >= 0)
			shared[components[i]] = 1;
	for (int i = 0; i < t.size(); ++i)
	{
		const int resource = game.map.getResource(t.remainderX(i), i / t.w).type;
		if (resource == WHEAT && L.field[i] < 0)
			++privateWheat;
		if (L.field[i] >= 0 && components[i] >= 0)
		{
			kinds[components[i]] |= resource == WHEAT ? 1 : resource == WOOD ? 2 : 0;
			if (kinds[components[i]] == 3)
				return "Timber and wheat share a growing bank.";
		}
		if (game.map.vertexTerrainAt(t.remainderX(i), i / t.w) != L.composed[i])
			return "The floodplain terrain changed after design.";
		// Algae stands in water beside a ford or a road's verge and blocks nobody.
		if (L.roads[i] && game.map.isResource(t.remainderX(i), i / t.w) && resource != ALGA)
			return "A harvest crossing is blocked.";
		if (L.field[i] < 0 && components[i] >= 0 && shared[components[i]])
			return "A shared field can spread into the surrounding country.";
		if (game.map.getResource(t.remainderX(i), i / t.w).type == WHEAT && L.field[i] < 0 &&
			L.fertility.values()[i])
			return "Private wheat must be a finite, dry opening ration.";
	}
	if (privateWheat != HungryMarchesOptions(c.request).ration * c.request.nbTeams)
		return "The finite opening wheat no longer matches the requested ration.";
	if (const auto access = startingAccessFailure(
			game.map, c.request.nbTeams, {{MaterialId::Food, 24, "opening food"}, {MaterialId::Wood, 32, "wood"}}, 32);
		!access.empty())
		return access;
	if (const auto error = foodAccess(game, L, c.request.nbTeams, false); !error.empty())
		return error;
	if (const auto error = foodAccess(game, L, c.request.nbTeams, true); !error.empty())
		return "Mature fields: " + error;
	return walkFromFirstColony(game.map, c.request.nbTeams, "the marches", "around the floodplain")
		.error;
}
} // namespace
HungryMarchesOptions::HungryMarchesOptions(const GenerationRequest &r)
	: ration(r.option("opening-ration")), concentration(r.option("central-concentration")),
	  wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), algae(r.option("algae-amount")),
	  meadows(r.option("outlying-meadows"))
{
}
GeneratorDefinition hungryMarchesDefinition()
{
	return {
		"hungry-marches",
		69,
		"The Hungry Marches",
		4, // 4: one fen of meres and channels, outlying meadows, crags, roads, catalogue terrain
		false,
		{GeneratorControl{"opening-ration", "Opening ration", 20, 100, 10, 50, ControlGroup::Layout}
			 .withSearchRange(40, 80),
		 GeneratorControl{"central-concentration", "Central concentration", 50, 80, 5, 65,
						  ControlGroup::Layout}
			 .withSearchRange(55, 75),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount", 200),
		 GeneratorControl::percentage("wood-amount", "Wood amount", 200),
		 GeneratorControl::percentage("stone-amount", "Stone amount", 200),
		 GeneratorControl::percentage("algae-amount", "Algae amount", 200),
		 GeneratorControl::percentage("outlying-meadows", "Outlying meadows", 200)},
		generate,
		true,
		validateRequest,
		validateWorld,
		{"terrain:natural", "feature:lakes", "style:wide-open", "style:contested-center"}};
}
