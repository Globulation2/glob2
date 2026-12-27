// SPDX-License-Identifier: GPL-3.0-or-later
#include "LastTreelineGenerator.h"
#include "Contact.h"
#include "DesignCache.h"
#include "Drawing.h"
#include "Farmland.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Growth.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Rock.h"
#include "Room.h"
#include "Sketch.h"
#include "Topology.h"
#include <algorithm>
#include <limits>
using namespace MapGeneration;

// A lake is dying in the middle of dry country. What is left of it lies in a wide bed of cracked
// clay, breaking up into pools with dry bars between them, and the only living woodland is a broken
// band on its shore: one grove between each pair of neighbouring colonies. Colonies stand on the old
// shoreline. Their own timber is a finite dry copse; continued building means working a grove a
// neighbour also wants, and a grove cut to the last tree never returns.
//
// Wood is the only scarce thing here. Wheat is plentiful and unbounded: home ponds and the outer
// wetlands grow it on open grass, and it spreads wherever water reaches. The groves are the one
// containment on the map, sealed by water, mud and the clay bed, which keeps wood in and wheat out.
// No special simulation rules.
namespace
{
constexpr int kHomeWood = 48;
constexpr int kHomeWheat = 96;
constexpr int kGroveWood = 40;
constexpr double kTau = 2 * kPi;

struct Home
{
	double x, y, angle;
};
struct Grove
{
	ShapePoint centre;
	double angle = 0, halfSpan = 0, depth = 0;
	std::vector<int> tiles;
};
struct Layout
{
	Torus t{1, 1};
	TerrainSketch terrain, composed;
	std::vector<Home> homes;
	std::vector<ShapePoint> ponds;
	std::vector<Grove> groves;
	std::vector<int> groveOf, plotOf;
	std::vector<unsigned char> wheatland, strand;
	std::vector<ShoreField> shoreFields;
	double hand = 1;
	int shelfDry = 0;
	std::string failure;
};
int colonyLimit(const GenerationRequest &r)
{
	const int side = std::min(r.wDec, r.hDec);
	return side <= 7 ? 4 : side == 8 ? 8 : 12;
}
std::string validateRequest(const GenerationRequest &r)
{
	if (r.wDec < 7 || r.hDec < 7 || r.wDec > 9 || r.hDec > 9)
		return "The Last Treeline needs 128, 256 or 512 tile sides.";
	if (r.nbTeams < 2 || r.nbTeams > colonyLimit(r))
		return "The Last Treeline supports 2 to " + std::to_string(colonyLimit(r)) +
			   " colonies on a map this size.";
	return "";
}
double wrapAngle(double a) { return std::remainder(a, kTau); }

Layout designAfresh(const GenerationRequest &r, GenerationContext &c)
{
	Layout L;
	L.failure = validateRequest(r);
	if (!L.failure.empty())
		return L;
	L.t = {1 << r.wDec, 1 << r.hDec};
	const Torus &t = L.t;
	const int n = t.size(), teams = r.nbTeams;
	const LastTreelineOptions o(r);
	L.terrain.assign(n, GRASS);
	L.groveOf.assign(n, -1);
	L.plotOf.assign(n, -1);
	L.wheatland.assign(n, 0);
	L.strand.assign(n, 0);
	const double cx = t.w / 2., cy = t.h / 2.;
	const int side = std::min(t.w, t.h);

	// --- The basin. Neighbours stand a contest apart, so the ring is set by the colony count and
	// only then by the map; the lake is what the bed leaves of it.
	const double chord = side <= 128 ? 64 : side <= 256 ? 72 : 84;
	const double ring0 =
		std::clamp(chord / (2 * std::sin(kPi / teams)), 44., side / 2. - 16);
	// Three levels out of the room the ring really has, so the control moves on a small basin too.
	const double bedRoom = std::min(32., ring0 - 18);
	const double bed0 = bedRoom - (bedRoom >= 30 ? 4 : 3) * (o.lakeLevel - 1);
	const double heading = c.bounded("treeline-heading", 6283) / 1000.;
	const double phase = c.bounded("treeline-basin-phase", 6283) / 1000.;
	const double bedPhase = c.bounded("treeline-bed-phase", 6283) / 1000.;
	const int groveForm = c.bounded("treeline-grove-form", 3);
	// A small map has room for the round pond only: a long one waters the whole of a town's
	// ground and leaves none dry for its finite copse.
	const int farmDraw = c.bounded("treeline-farm-form", 3);
	const int farmForm = side <= 128 ? 0 : farmDraw;
	// An oval basin, more so on a roomy map: the old shore is no circle.
	const double oval = std::min(.12, (side / 2. - 14) / ring0 - 1.06) * c.bounded("treeline-oval", 1001) / 1000.;
	const auto ring = [&](double a)
	{ return ring0 * (1 + oval * std::sin(2 * a + phase) + .04 * std::sin(3 * a - phase)); };
	const auto bed = [&](double a)
	{ return bed0 + 2.5 * std::sin(2 * a + bedPhase) + 1.5 * std::sin(5 * a - bedPhase); };
	const double sector = kTau / teams;
	// The water has drawn back farthest in front of the towns and holds out in arms between them:
	// each arm's tip is where a grove survives.
	// How far it has gone differs from town to town, so the lake is no flower.
	std::vector<double> notch;
	for (int k = 0; k < teams; ++k)
	{
		// About one town in three has water close in front of it: two arms run together there.
		const double draw = c.bounded("treeline-notch", 1501) / 1000.;
		notch.push_back(draw < .5 ? .08 : draw - .2);
		c.telemetry.measure("treeline.basin.notch", notch.back(), k);
	}
	const double recess0 = std::min(.5 * (ring0 - bed0), 34.);
	const auto lake = [&](double a)
	{
		int k = int(std::lround(wrapAngle(a - heading) / sector));
		k = ((k % teams) + teams) % teams;
		const double facing = .5 + .5 * std::cos(teams * (a - heading));
		return ring(a) - bed(a) - recess0 * notch[k] * facing * std::sqrt(facing);
	};
	const double pondOut = 22;

	for (int k = 0; k < teams; ++k)
	{
		const double ha = heading + k * sector;
		const ShapePoint p = polarPoint(cx, cy, ring(ha), ha);
		L.homes.push_back({p.x, p.y, ha});
		Grove g;
		const double drift = (int(c.bounded("treeline-grove-drift", 161)) - 80) / 1000.;
		c.telemetry.measure("treeline.grove.drift", drift, k);
		g.angle = heading + (k + .5 + drift) * sector;
		g.depth = std::min(double(o.depth), bed(g.angle) - 9);
		g.halfSpan = std::min(.34 * sector, (1.5 * o.depth + 2) / lake(g.angle));
		g.centre = polarPoint(cx, cy, lake(g.angle) + g.depth / 2, g.angle);
		L.groves.push_back(g);
	}

	const PeriodicNoise bankEdge(t.w, t.h, 9, c.stream("treeline-bank-edge"));
	const PeriodicNoise waterEdge(t.w, t.h, 16, c.stream("treeline-water-edge"));
	const PeriodicNoise groveEdge(t.w, t.h, 7, c.stream("treeline-grove-edge"));
	const double reach = ring0 * 1.09 + 8;
	std::vector<double> shoreGap(n, -1); // tiles past the waterline, inside the basin
	std::vector<unsigned char> damp(n, 0);
	std::vector<int> spare(n, -1); // mud behind a grove that a thin one may still take
	std::vector<float> alongGrove(n, 0); // 0 at a grove's middle, 1 at its ends
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
		{
			const double dx = x - cx, dy = y - cy, d = std::hypot(dx, dy);
			if (d >= reach)
				continue;
			const int i = t.at(x, y);
			const double a = std::atan2(dy, dx);
			const double water = lake(a) + 6 * (waterEdge.at(x, y) - .5);
			if (d < water)
			{
				L.terrain[i] = WATER;
				continue;
			}
			if (d >= ring(a) - 4 + 5 * (bankEdge.at(x, y) - .5))
				continue;
			L.terrain[i] = DIRT;
			shoreGap[i] = d - water;
			int k = int(std::floor(wrapAngle(a - heading) / sector));
			k = ((k % teams) + teams) % teams;
			const Grove &g = L.groves[k];
			const double u = std::abs(wrapAngle(a - g.angle)) / g.halfSpan;
			// Damp mud lies behind a grove where clay would: clay holds growth back as sand does,
			// and a bank with clay at its back grows a third of what its water could carry.
			if (u < 1.2 && d - water < g.depth + 7)
				damp[i] = 1;
			if (u < 1 && d - water < g.depth + 5 && d <= ring(a) - 9)
			{
				spare[i] = k;
				alongGrove[i] = float(u);
			}
			if (u >= 1)
				continue;
			// One form per map, so every colony's two groves are the same kind of wood: a plain
			// crescent, a bank with a backwater behind it, or two lobes round a dry notch.
			double depth = g.depth * std::sqrt(1 - u * u);
			if (groveForm == 2)
				depth *= .72 + .28 * std::cos(kPi * (1 - 2 * std::min(u * 1.6, 1.)));
			depth += 3 * (groveEdge.at(x, y) - .5);
			// Clay always parts a grove from the old shore, whatever the noise does.
			if (d - water >= depth || d > ring(a) - 9)
				continue;
			if (groveForm == 1 && u < .55 && std::abs(d - water - .58 * g.depth) < 1.7)
			{
				L.terrain[i] = WATER;
				continue;
			}
			L.terrain[i] = GRASS;
			L.groveOf[i] = k;
			alongGrove[i] = float(u);
		}

	// --- Dry bars. The lake is breaking up: shoals reach into it from the shore in front of one
	// colony towards the shore in front of another, and on a big lake some join.
	{
		int bars = teams <= 3 ? int(c.bounded("treeline-bars", 2))
							  : 1 + int(c.bounded("treeline-bars", 2)) + (teams >= 7);
		if (o.lakeLevel == 1)
			++bars;
		if (o.lakeLevel == 3)
			bars = std::max(0, bars - 1);
		std::vector<unsigned char> bar(n, 0);
		std::vector<std::pair<int, int>> drawn;
		for (int b = 0; b < bars; ++b)
		{
			const int from = int(c.bounded("treeline-bar-from", teams));
			const int across = teams / 2 + (teams >= 6 ? int(c.bounded("treeline-bar-skew", 3)) - 1 : 0);
			const int to = (from + std::max(1, across)) % teams;
			const double bend = (int(c.bounded("treeline-bar-bend", 2001)) - 1000) / 1000.;
			const std::pair<int, int> ends = std::minmax(from, to);
			if (from == to || std::find(drawn.begin(), drawn.end(), ends) != drawn.end())
				continue;
			drawn.push_back(ends);
			const double a0 = L.homes[from].angle, a1 = L.homes[to].angle;
			const ShapePoint p0 = polarPoint(cx, cy, lake(a0) + 5, a0);
			const ShapePoint p1 = polarPoint(cx, cy, lake(a1) + 5, a1);
			// A bar wanders through the middle of the lake: shoals, not a causeway.
			const double reachIn = .3 * (ring0 - bed0);
			const ShapePoint mid{cx + reachIn * bend * std::cos(a0 + 2), cy + reachIn * bend * std::sin(a0 + 2)};
			std::vector<StrokePoint> path;
			const double length = std::hypot(mid.x - p0.x, mid.y - p0.y) + std::hypot(p1.x - mid.x, p1.y - mid.y);
			const int joints = std::max(4, int(length / 10));
			const double swing = c.bounded("treeline-bar-swing", 6283) / 1000.;
			for (int j = 0; j <= joints; ++j)
			{
				const double f = double(j) / joints, g = 1 - f;
				const double off = std::sin(kPi * f) * .04 * length * std::sin(6 * f + swing);
				path.push_back({g * g * p0.x + 2 * g * f * mid.x + f * f * p1.x + off,
								g * g * p0.y + 2 * g * f * mid.y + f * f * p1.y - off,
								4.5 + 1.5 * std::sin(7 * f + swing)});
			}
			strokePath(bar, t, path);
		}
		// A bar keeps its distance from every grove: the wood needs its water.
		std::vector<unsigned char> wooded(n, 0);
		for (int i = 0; i < n; ++i)
			wooded[i] = L.groveOf[i] >= 0;
		wooded = dilate(t, wooded, 12);
		// What is left of a bar must still join a shore: a shoal reaching out, never an islet.
		std::vector<unsigned char> shoal(n, 0);
		for (int i = 0; i < n; ++i)
			shoal[i] = bar[i] && L.terrain[i] == WATER && !wooded[i];
		const auto pieces = connectedRegions(shoal, t.w, t.h, true);
		std::vector<int> pieceSize;
		std::vector<unsigned char> ashore;
		for (int i = 0; i < n; ++i)
		{
			if (pieces[i] < 0)
				continue;
			if (pieces[i] >= int(pieceSize.size()))
			{
				pieceSize.resize(pieces[i] + 1);
				ashore.resize(pieces[i] + 1);
			}
			++pieceSize[pieces[i]];
			for (const auto &step : kCardinalSteps)
			{
				const int q = t.at(t.remainderX(i) + step[0], i / t.w + step[1]);
				ashore[pieces[i]] |= !shoal[q] && L.terrain[q] != WATER;
			}
		}
		int barTiles = 0, kept = 0;
		for (int piece = 0; piece < int(pieceSize.size()); ++piece)
			kept += ashore[piece] && pieceSize[piece] >= 24;
		for (int i = 0; i < n; ++i)
			if (pieces[i] >= 0 && ashore[pieces[i]] && pieceSize[pieces[i]] >= 24)
			{
				L.terrain[i] = DIRT;
				shoreGap[i] = 0;
				++barTiles;
			}
		c.telemetry.measure("treeline.basin.bars", kept);
		c.telemetry.measure("treeline.basin.bar-corners", barTiles);
	}

	// --- Homes on the old shoreline, each with open grass and a pond behind it.
	for (const Home &h : L.homes)
		for (int dy = -10; dy <= 10; ++dy)
			for (int dx = -10; dx <= 10; ++dx)
				if (dx * dx + dy * dy <= 90)
				{
					const int i = t.at(int(h.x) + dx, int(h.y) + dy);
					if (L.groveOf[i] < 0 && L.terrain[i] != WATER)
						L.terrain[i] = GRASS;
				}
	dealStarts(c, L.homes);
	// The pond lies on one shoulder of the town and the dry shelf for its finite copse on the
	// other, the same hand for every colony, so the pond's water never reaches the copse.
	const double hand = L.hand = c.bounded("treeline-farm-hand", 2) ? 1 : -1;
	for (const Home &h : L.homes)
	{
		const AxisFrame frame{h.x, h.y, h.angle};
		const ShapePoint pond = frame.at(11, hand * 19);
		L.ponds.push_back(pond);
		// One pond form per map: round, long along the old shore, or long across it.
		const Teardrop shape = side <= 128 ? Teardrop{13, 12, .5}
							   : farmForm == 0 ? Teardrop{15, 14, .5}
							   : farmForm == 1 ? Teardrop{22, 10, .4} : Teardrop{20, 11, .45};
		const double turn = farmForm == 2 ? h.angle : h.angle + kPi / 2;
		const ShapePoint centre = farmForm == 1 ? frame.at(11, hand * 22)
								  : farmForm == 2 ? frame.at(16, hand * 18) : pond;
		forEachTileInTeardrop(t, centre.x, centre.y, turn,
							  Teardrop{shape.length, shape.width * 1.3, shape.headShare},
							  [&](int i, double along, double across)
							  {
								  if (std::abs(across) <
									  shape.halfWidthAt(along) +
										  3 * (waterEdge.at(t.remainderX(i), i / t.w) - .5))
									  L.terrain[i] = WATER;
							  });
	}
	// The dry shelf for the finite copse: the same place in every home's frame, and of a few
	// places the one where the worst-off town has most ground that no water reaches. Where the
	// lake stands close in front of a town, the shoulder beside it is watered and the shelf
	// moves back.
	{
		std::vector<unsigned char> watered(n, 0);
		for (int i = 0; i < n; ++i)
			watered[i] = L.terrain[i] == WATER;
		watered = dilate(t, watered, 16);
		const double places[4][2] = {{3, 15}, {11, 17}, {18, 13}, {24, 6}};
		// Wider on a tight ring, where the next town's pond waters part of it.
		const int shelfRoom = ring0 < 50 ? 100 : 56;
		int best = 0, bestDry = -1;
		for (int place = 0; place < 4; ++place)
		{
			int worst = n;
			for (const Home &h : L.homes)
			{
				const ShapePoint shelf =
					AxisFrame{h.x, h.y, h.angle}.at(places[place][0], -hand * places[place][1]);
				int dry = 0;
				for (int dy = -10; dy <= 10; ++dy)
					for (int dx = -10; dx <= 10; ++dx)
					{
						const int i = t.at(int(shelf.x) + dx, int(shelf.y) + dy);
						dry += dx * dx + dy * dy <= shelfRoom && !watered[i] && L.groveOf[i] < 0 &&
							   L.terrain[i] != WATER;
					}
				worst = std::min(worst, dry);
			}
			// The nearest place that is dry enough wins; a farther one only for more dry ground.
			if (worst > bestDry && bestDry < 80)
			{
				best = place;
				bestDry = worst;
			}
		}
		c.telemetry.measure("treeline.home.shelf-place", best);
		c.telemetry.measure("treeline.home.shelf-dry-corners", bestDry);
		L.shelfDry = bestDry * 10 + best;
		for (const Home &h : L.homes)
		{
			const ShapePoint shelf =
				AxisFrame{h.x, h.y, h.angle}.at(places[best][0], -hand * places[best][1]);
			for (int dy = -10; dy <= 10; ++dy)
				for (int dx = -10; dx <= 10; ++dx)
					if (dx * dx + dy * dy <= shelfRoom)
					{
						const int i = t.at(int(shelf.x) + dx, int(shelf.y) + dy);
						if (L.groveOf[i] < 0 && L.terrain[i] != WATER)
							L.terrain[i] = GRASS;
					}
		}
	}

	// --- The outer country: wetlands and grain, fading in with distance from the old shore and
	// from every town, so no arc or circle shows where it begins.
	const PeriodicNoise lakes(t.w, t.h, 34, c.stream("treeline-country-lakes"));
	std::vector<unsigned char> countryside(n, 0);
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
		{
			const int i = t.at(x, y);
			const double dx = x - cx, dy = y - cy, d = std::hypot(dx, dy);
			double outer = (d - (ring(std::atan2(dy, dx)) + pondOut + 20)) / 26;
			for (const Home &h : L.homes)
				outer = std::min(
					outer, (std::sqrt(double(t.dist2(x, y, int(h.x), int(h.y)))) - 46) / 18);
			if (outer <= 0)
				continue;
			countryside[i] = 1;
			if (lakes.at(x, y) < .27 * std::min(outer, 1.))
				L.terrain[i] = WATER;
			else
				L.wheatland[i] = 1;
		}

	std::vector<unsigned char> wet(n, 0);
	for (int i = 0; i < n; ++i)
		wet[i] = L.terrain[i] == WATER;
	const auto fromWater = stepsFrom(t, wet);

	// Broken dry terraces farther out, the same cracked clay as the bed. A broad grass apron
	// stays round every water body: decoration must not cost a colony its food frontage.
	{
		const PeriodicNoise terraces(t.w, t.h, 19, c.stream("treeline-dry-terraces"));
		std::vector<unsigned char> dry(n, 0);
		for (int i = 0; i < n; ++i)
			dry[i] = countryside[i] && L.terrain[i] == GRASS && fromWater[i] >= 22 &&
					 terraces.at(t.remainderX(i), i / t.w) > .69;
		dry = openMask(t, dry, 2);
		const auto labels = connectedRegions(dry, t.w, t.h, true);
		std::vector<int> sizes;
		for (int label : labels)
			if (label >= 0)
			{
				if (label >= int(sizes.size()))
					sizes.resize(label + 1);
				++sizes[label];
			}
		int corners = 0;
		for (int i = 0; i < n; ++i)
			if (dry[i] && sizes[labels[i]] >= 40)
			{
				L.terrain[i] = DIRT;
				L.wheatland[i] = 0;
				++corners;
			}
		c.telemetry.measure("treeline.country.dry-terrace-corners", corners);
	}

	// --- Strandlines: the lake's older shores, left as broken arcs of low rock beyond the towns.
	{
		const PeriodicNoise breaks(t.w, t.h, 34, c.stream("treeline-strand-breaks"));
		const PeriodicNoise wander(t.w, t.h, 16, c.stream("treeline-strand-wander"));
		std::vector<unsigned char> rock(n, 0);
		const int lines = side / 2. - ring0 < 44 ? 0 : side / 2. - ring0 < 80 ? 1 : 2;
		for (int y = 0; y < t.h; ++y)
			for (int x = 0; x < t.w && lines > 0; ++x)
			{
				const int i = t.at(x, y);
				if (L.terrain[i] != GRASS || fromWater[i] < 5 || breaks.at(x, y) < .47)
					continue;
				const double dx = x - cx, dy = y - cy, d = std::hypot(dx, dy);
				const double a = std::atan2(dy, dx);
				bool nearHome = false;
				for (const Home &h : L.homes)
					nearHome |= t.dist2(x, y, int(h.x), int(h.y)) < 34 * 34;
				if (nearHome)
					continue;
				for (int line = 0; line < lines; ++line)
				{
					const double at = ring(a) * (1 + .03 * line) + pondOut + 17 + 26 * line +
									  7 * (wander.at(x, y) - .5);
					if (std::abs(d - at) < 2.2)
						rock[i] = 1;
				}
			}
		rock = openMask(t, rock, 1);
		const auto vertices = rockVertices(t, rock);
		int corners = 0;
		for (int i = 0; i < n; ++i)
			if (vertices[i] && L.terrain[i] == GRASS)
			{
				L.terrain[i] = RIDGE_ROCK;
				L.strand[i] = 1;
				L.wheatland[i] = 0;
				++corners;
			}
		c.telemetry.measure("treeline.country.strandline-corners", corners);
	}

	// --- Mudflats where the bed meets the water, uneven in width, and damp ground behind every grove.
	{
		const PeriodicNoise mudWidth(t.w, t.h, 10, c.stream("treeline-mud-width"));
		for (int i = 0; i < n; ++i)
			if (L.terrain[i] == DIRT && shoreGap[i] >= 0 &&
				(damp[i] || fromWater[i] <= 2 + int(4 * mudWidth.at(t.remainderX(i), i / t.w))))
				L.terrain[i] = MUDFLAT;
	}

	// --- Even the groves out. Arms and noise leave some banks far better watered than others, and
	// a colony's wood must not depend on which two it drew: the richer groves lose their ends to
	// the shore until none grows much more than the poorest.
	{
		std::vector<std::vector<std::pair<float, int>>> members(teams);
		for (int i = 0; i < n; ++i)
			if (L.groveOf[i] >= 0)
				members[L.groveOf[i]].push_back({alongGrove[i], i});
		// First the other way: a bank too thin to keep a wood alive takes the mud behind it.
		{
			const auto growth = cropGrowthField(L.terrain, t);
			const auto pure = pureTiles(L.terrain, t, GRASS);
			std::vector<double> yield(teams, 0);
			for (int i = 0; i < n; ++i)
				if (L.groveOf[i] >= 0 && pure[i])
					yield[L.groveOf[i]] += growth.at(t.remainderX(i), i / t.w) / double(Fertility::kScale);
			for (int i = 0; i < n; ++i)
				if (spare[i] >= 0 && L.groveOf[i] < 0 && L.terrain[i] == MUDFLAT && yield[spare[i]] < 18)
				{
					L.terrain[i] = GRASS;
					L.groveOf[i] = spare[i];
					members[spare[i]].push_back({alongGrove[i], i});
				}
			for (int k = 0; k < teams; ++k)
				if (yield[k] < 18)
					c.telemetry.fallback("treeline.grove.deepened", "A thin bank took the mud behind it", k);
		}
		for (auto &member : members)
			std::sort(member.begin(), member.end());
		std::vector<int> trimmed(teams, 0);
		for (int pass = 0; pass < 4; ++pass)
		{
			const auto growth = cropGrowthField(L.terrain, t);
			const auto pure = pureTiles(L.terrain, t, GRASS);
			std::vector<double> yield(teams, 0);
			for (int k = 0; k < teams; ++k)
				for (const auto &member : members[k])
					if (pure[member.second])
						yield[k] += growth.at(t.remainderX(member.second), member.second / t.w) /
									double(Fertility::kScale);
			const double target = 1.15 * *std::min_element(yield.begin(), yield.end());
			bool changed = false;
			for (int k = 0; k < teams; ++k)
			{
				if (pass == 0)
					c.telemetry.measure("treeline.grove.untrimmed-potential", yield[k], k);
				// Take a little less than the estimate asks: bare shore beside what is left
				// costs it some growth too, and the next pass measures that.
				const double stop = target + .35 * (yield[k] - target);
				while (yield[k] > target && yield[k] > stop && !members[k].empty())
				{
					const int i = members[k].back().second;
					members[k].pop_back();
					if (pure[i])
						yield[k] -= growth.at(t.remainderX(i), i / t.w) / double(Fertility::kScale);
					L.terrain[i] = fromWater[i] <= 3 || damp[i] ? MUDFLAT : DIRT;
					L.groveOf[i] = -1;
					++trimmed[k];
					changed = true;
				}
			}
			if (!changed)
				break;
		}
		for (int k = 0; k < teams; ++k)
			c.telemetry.measure("treeline.grove.trimmed-corners", trimmed[k], k);
	}

	// --- Tracks from every town to the near end of both its groves, across the slow mud to the
	// trees: nothing grows on a road, so the haul stays open whatever the woods and the wheat do.
	{
		int paved = 0;
		for (const Home &h : L.homes)
		{
			std::vector<std::pair<double, int>> nearest;
			for (int g = 0; g < teams; ++g)
				nearest.push_back({std::abs(wrapAngle(L.groves[g].angle - h.angle)), g});
			std::sort(nearest.begin(), nearest.end());
			for (int pick = 0; pick < 2 && pick < int(nearest.size()); ++pick)
			{
				const Grove &g = L.groves[nearest[pick].second];
				const double towards = wrapAngle(h.angle - g.angle) > 0 ? 1 : -1;
				const double a = g.angle + towards * g.halfSpan * .8;
				const ShapePoint landing = polarPoint(cx, cy, lake(a) + g.depth * .6 + 5, a);
				std::vector<unsigned char> line(n, 0);
				tracePath(line, t, {{h.x, h.y, 0}, {landing.x, landing.y, 0}});
				paved += paveRoute(L.terrain, t, line, 2, TRAIL,
								   [&](int v)
								   {
									   return L.terrain[v] == DIRT || L.terrain[v] == MUDFLAT ||
											  (L.terrain[v] == GRASS && L.groveOf[v] < 0);
								   });
			}
		}
		// A paved square under each town: wheat spreads freely here, and it must not take the town.
		for (const Home &h : L.homes)
			for (int dy = -5; dy <= 5; ++dy)
				for (int dx = -5; dx <= 5; ++dx)
					if (dx * dx + dy * dy <= 27)
					{
						const int i = t.at(int(h.x) + dx, int(h.y) + dy);
						if (L.terrain[i] == GRASS || L.terrain[i] == DIRT)
							L.terrain[i] = TRAIL;
					}
		c.telemetry.measure("treeline.basin.track-corners", paved);
	}

	L.shoreFields = layShoreFields(L.terrain, t, L.wheatland, L.plotOf, 0, false);

	// --- Groves as the game will see them: pure grass, sealed from all other grass.
	const auto grass = pureTiles(L.terrain, t, GRASS);
	std::vector<int> groveTile(n, -1);
	for (int i = 0; i < n; ++i)
	{
		if (!grass[i])
			continue;
		const int x = t.remainderX(i), y = i / t.w;
		const int k = L.groveOf[i];
		if (k >= 0 && L.groveOf[t.at(x + 1, y)] == k && L.groveOf[t.at(x, y + 1)] == k &&
			L.groveOf[t.at(x + 1, y + 1)] == k)
			groveTile[i] = k;
	}
	for (int i = 0; i < n; ++i)
	{
		if (groveTile[i] < 0)
			continue;
		const int x = t.remainderX(i), y = i / t.w;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int q = t.at(x + dx, y + dy);
				if (grass[q] && groveTile[q] != groveTile[i])
				{
					L.failure = "A shoreline grove is not sealed from open grass.";
					return L;
				}
			}
		L.groves[groveTile[i]].tiles.push_back(i);
	}
	L.groveOf = groveTile;

	// One look per rule group: cracked clay, dark mud, outcrop; the track is the plain road.
	TerrainSketch looks(n, 0);
	for (int i = 0; i < n; ++i)
		looks[i] = L.terrain[i] == DIRT ? CLAY : L.terrain[i] == MUDFLAT ? MUD
				 : L.terrain[i] == RIDGE_ROCK ? OUTCROP : 0;
	L.composed = composeLooks(L.terrain, looks);

	c.telemetry.measure("treeline.basin.ring-radius", ring0);
	c.telemetry.measure("treeline.basin.bed-width", bed0);
	c.telemetry.measure("treeline.woodland.depth", o.depth);
	c.telemetry.measure("treeline.lake-level", o.lakeLevel);
	c.telemetry.measure("treeline.grove.form", groveForm);
	c.telemetry.measure("treeline.farm.form", farmForm);
	c.telemetry.measure("treeline.farm.hand", hand);
	c.telemetry.measure("treeline.basin.heading", heading);
	c.telemetry.measure("treeline.basin.oval", oval);
	for (int k = 0; k < teams; ++k)
		c.telemetry.measure("treeline.grove.tiles", L.groves[k].tiles.size(), k);
	return L;
}
Layout design(const GenerationRequest &r, GenerationContext &c)
{
	return cachedDesign<Layout>(r, c, designAfresh);
}
int walkBound(const Torus &t) { return std::min(t.w, t.h) > 256 ? 84 : 72; }

bool generate(GenerationWorld &game, GenerationContext &c)
{
	c.stage = "treeline landscape";
	const Layout L = design(c.request, c);
	if (!L.failure.empty())
	{
		c.detail = L.failure;
		return false;
	}
	const Torus &t = L.t;
	const int teams = c.request.nbTeams;
	const LastTreelineOptions o(c.request);
	writeVertices(game.map, L.composed);
	for (int k = 0; k < teams; ++k)
		game.addTeam();
	c.stage = "treeline colonies";
	if (!settleColonies(
			game, c, "treeline-settlements",
			[&](int k)
			{
				std::vector<unsigned char> mask(t.size(), 0);
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
					{
						const int i = t.at(int(L.homes[k].x) + dx, int(L.homes[k].y) + dy);
						mask[i] = game.map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
					}
				return mask;
			},
			[&](int k) { return MapGeneratorPoint{int(L.homes[k].x) - 2, int(L.homes[k].y) - 2}; }))
		return false;
	c.stage = "treeline supplies";
	const auto fertility = cropGrowthField(L.terrain, t);
	const auto fertile = [&](int i) { return fertility.at(t.remainderX(i), i / t.w) > 0; };

	// The groves. Seed both ends of each bank before filling its fertile core: first access must
	// not depend on which end happens to have deeper water.
	for (int k = 0; k < teams; ++k)
	{
		const Grove &g = L.groves[k];
		const int wanted = kGroveWood + int(scaledCount(int(g.tiles.size()) / 5, o.wood));
		const auto eligible = [&](int i)
		{ return L.groveOf[i] == k && fertile(i) && clearGround(game.map, t.remainderX(i), i / t.w); };
		std::vector<std::pair<int, int>> neighbours;
		for (int home = 0; home < teams; ++home)
			neighbours.push_back({t.dist2(game.teamStart(home).x + 2, game.teamStart(home).y + 2,
										  int(g.centre.x), int(g.centre.y)),
								  home});
		std::sort(neighbours.begin(), neighbours.end());
		int planted = 0;
		for (int end = 0; end < 2; ++end)
		{
			const GenerationTeamStart home = game.teamStart(neighbours[end].second);
			const int seed = seedNear(t, home.x + 2, home.y + 2, 96, eligible);
			if (seed >= 0)
				planted += growPatch(game.map, t, seed, WOOD, 8, eligible);
		}
		planted += plantContainedPlot(game.map, t, g.tiles, fertility, WOOD, wanted - planted, true);
		c.telemetry.measure("treeline.grove.planted", planted, k);
		if (planted < kGroveWood)
		{
			c.detail = "A shoreline grove lacks renewable seed stock (" + std::to_string(k) + ": " +
					   std::to_string(planted) + " of " + std::to_string(g.tiles.size()) + ").";
			return false;
		}
		if (planted < wanted)
			c.telemetry.fallback("treeline.grove.saturated", "Productive ground filled", k);
		if (c.telemetry.enabled())
		{
			double yield = 0;
			for (int i : g.tiles)
				yield += fertility.at(t.remainderX(i), i / t.w) / double(Fertility::kScale);
			c.telemetry.measure("treeline.grove.growth-potential", yield, k);
		}
	}

	// Home wheat: plentiful, on the open grass round the pond, free to spread. The first 56 go on
	// the nearest watered ground, and every town gets the same number within a dozen steps: how
	// much watered grass lies that close differs from town to town, so all take the least.
	std::vector<std::vector<std::pair<int, int>>> homeGround(teams);
	// Seventeen tiles from the swarm's middle covers a dozen steps' walk from its walls.
	const int kNear = 17;
	int closeShare = 56;
	for (int k = 0; k < teams; ++k)
	{
		const GenerationTeamStart home = game.teamStart(k);
		const int px = int(L.ponds[k].x), py = int(L.ponds[k].y);
		int close = 0;
		for (int dy = -26; dy <= 26; ++dy)
			for (int dx = -26; dx <= 26; ++dx)
			{
				const int i = t.at(px + dx, py + dy);
				const int x = t.remainderX(i), y = i / t.w;
				if (L.groveOf[i] < 0 && fertile(i) && clearGround(game.map, x, y) &&
					game.map.isResourceAllowed(x, y, WHEAT) &&
					t.chebyshev(x, y, home.x + 2, home.y + 2) > 5)
				{
					// A town's wheat stands on its own side: on a tight ring one pond's far
					// bank is another town's doorstep.
					const int own = t.dist2(x, y, home.x + 2, home.y + 2);
					bool foreign = false;
					for (int other = 0; other < teams; ++other)
						foreign |= other != k && t.dist2(x, y, game.teamStart(other).x + 2,
														 game.teamStart(other).y + 2) < own;
					if (foreign)
						continue;
					homeGround[k].push_back({own, i});
					close += homeGround[k].back().first <= kNear * kNear;
				}
			}
		std::sort(homeGround[k].begin(), homeGround[k].end());
		closeShare = std::min(closeShare, close);
	}
	c.telemetry.measure("treeline.home.near-wheat", closeShare);
	for (int k = 0; k < teams; ++k)
	{
		std::vector<int> tiles;
		const int wanted = kHomeWheat + int(scaledCount(160, o.wheat));
		int planted = 0, close = 0;
		for (const auto &entry : homeGround[k])
		{
			const int x = t.remainderX(entry.second), y = entry.second / t.w;
			const bool near = entry.first <= kNear * kNear;
			if (near ? close < closeShare : planted < 56)
			{
				game.map.setResourceByIndex(x, y, WHEAT, 1);
				if (game.map.getResource(x, y).type == WHEAT)
				{
					++planted;
					close += near;
					continue;
				}
			}
			if (!near)
				tiles.push_back(entry.second);
		}
		std::sort(tiles.begin(), tiles.end());
		planted += plantContainedPlot(game.map, t, tiles, fertility, WHEAT, wanted - planted, true);
		c.telemetry.measure("treeline.home.wheat", planted, k);
		if (planted < kHomeWheat)
		{
			c.detail = "A home pond lacks room for its wheat.";
			return false;
		}
	}

	// Finite wood is budgeted in harvested tiles, not visual tree size: wood is nongranular and
	// each collection clears its tile. It stands on ground no water reaches, so it never regrows.
	for (int k = 0; k < teams; ++k)
	{
		const int sx = game.teamStart(k).x + 2, sy = game.teamStart(k).y + 2;
		std::vector<std::pair<int, int>> dry, quarry;
		for (int dy = -30; dy <= 30; ++dy)
			for (int dx = -30; dx <= 30; ++dx)
			{
				const int i = t.at(sx + dx, sy + dy), d = dx * dx + dy * dy;
				if (d < 9 * 9 || d > 30 * 30 || L.groveOf[i] >= 0 ||
					!clearGround(game.map, t.remainderX(i), i / t.w))
					continue;
				// Its own side only, as with the wheat: a copse must be plainly one town's.
				bool foreign = false;
				for (int other = 0; other < teams; ++other)
					foreign |= other != k &&
							   t.dist2(t.remainderX(i), i / t.w, game.teamStart(other).x + 2,
									   game.teamStart(other).y + 2) <= d + 64;
				if (foreign)
					continue;
				if (!fertile(i))
					dry.push_back({d, i});
				if (d >= 14 * 14)
					quarry.push_back({d, i});
			}
		std::sort(dry.begin(), dry.end());
		if (int(dry.size()) < kHomeWood)
		{
			c.detail = "A home lacks dry ground for finite opening timber (" + std::to_string(k) + ": " + std::to_string(dry.size()) + " of a shelf of " + std::to_string(L.shelfDry) + ").";
			return false;
		}
		// Group the reserve into a copse on the nearest dry flank, leaving town clear.
		const int root = dry.front().second;
		const auto nearer = [&](int centre)
		{
			return [&t, centre](const auto &a, const auto &b)
			{
				return t.dist2(t.remainderX(a.second), a.second / t.w, t.remainderX(centre),
							   centre / t.w) <
					   t.dist2(t.remainderX(b.second), b.second / t.w, t.remainderX(centre),
							   centre / t.w);
			};
		};
		std::stable_sort(dry.begin(), dry.end(), nearer(root));
		for (int m = 0; m < kHomeWood; ++m)
			game.map.setResourceByIndex(t.remainderX(dry[m].second), dry[m].second / t.w, WOOD, 1);
		// The quarry lies behind the town on the copse's side, the same place in every home's frame.
		const ShapePoint behind =
			AxisFrame{L.homes[k].x, L.homes[k].y, L.homes[k].angle}.at(17, -L.hand * 8);
		std::sort(quarry.begin(), quarry.end());
		std::stable_sort(quarry.begin(), quarry.end(), nearer(t.at(int(behind.x), int(behind.y))));
		// Fruit stands apart from the quarry: it never runs out, so a ring of it would wall stone in.
		const ShapePoint orchard =
			AxisFrame{L.homes[k].x, L.homes[k].y, L.homes[k].angle}.at(24, L.hand * 3);
		std::vector<std::pair<int, int>> grove = quarry;
		std::stable_sort(grove.begin(), grove.end(), nearer(t.at(int(orchard.x), int(orchard.y))));
		int stones = 0, fruits = 0;
		const int wantedStone = 4 + int(scaledCount(8, o.stone));
		const int wantedFruit = int(scaledCount(6, o.fruit));
		for (const auto &entry : quarry)
		{
			const int i = entry.second;
			const int x = t.remainderX(i), y = i / t.w;
			if (!clearGround(game.map, x, y))
				continue;
			// Count only what the map took: a deposit refused by its ground is no deposit.
			if (stones >= wantedStone)
				break;
			if (game.map.isResourceAllowed(x, y, STONE))
			{
				game.map.setResourceByIndex(x, y, STONE, 1);
				stones += game.map.getResource(x, y).type == STONE;
			}
		}
		for (const auto &entry : grove)
		{
			const int x = t.remainderX(entry.second), y = entry.second / t.w;
			const int type = CHERRY + fruits % 3;
			if (fruits >= wantedFruit)
				break;
			bool byStone = false;
			for (int dy = -2; dy <= 2; ++dy)
				for (int dx = -2; dx <= 2; ++dx)
					byStone |= game.map.getResource(t.remainderX(t.at(x + dx, y + dy)),
													t.at(x + dx, y + dy) / t.w).type == STONE;
			if (byStone || !clearGround(game.map, x, y) || !game.map.isResourceAllowed(x, y, type))
				continue;
			game.map.setResourceByIndex(x, y, type, 1);
			fruits += game.map.getResource(x, y).type == type;
		}
		if (stones < 4)
		{
			c.detail = "A home lacks ground for its quarry.";
			return false;
		}
		c.telemetry.measure("treeline.home.stone", stones, k);
		c.telemetry.measure("treeline.home.fruit", fruits, k);
	}

	// Stone at the foot of the strandlines: the outer country's quarries.
	{
		const int every = o.stone <= 0 ? 0 : std::max(2, 1400 / o.stone);
		int placed = 0, seen = 0;
		for (int i = 0; i < t.size() && every > 0; ++i)
		{
			const int x = t.remainderX(i), y = i / t.w;
			if (L.strand[i] || !clearGround(game.map, x, y))
				continue;
			bool foot = false;
			for (const auto &step : kCardinalSteps)
				foot |= L.strand[t.at(x + 2 * step[0], y + 2 * step[1])] != 0;
			if (foot && seen++ % every == 0)
			{
				game.map.setResourceByIndex(x, y, STONE, 1);
				++placed;
			}
		}
		c.telemetry.measure("treeline.country.stone", placed);
	}

	// Outer wetland shores carry open grain, not timber.
	const int grainCount = plantShoreFields(game.map, t, L.shoreFields, fertility, o.wheat);
	c.telemetry.measure("treeline.shore.fields", L.shoreFields.size());
	c.telemetry.measure("treeline.shore.wheat", grainCount);
	seedAlgae(game.map, c, t, "treeline-algae", o.algae, AlgaeBand::anyWater(215));
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &c)
{
	GenerationContext replay(c.request);
	const Layout L = design(c.request, replay);
	if (auto e = designMismatch(L, game.map, "The Last Treeline"); !e.empty())
		return e;
	const GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int teams = c.request.nbTeams, n = t.size();
	// Read the FINISHED terrain, so a late edit cannot silently irrigate home wood or open a grove.
	TerrainSketch actual(n);
	for (int i = 0; i < n; ++i)
		actual[i] = TerrainType(map.vertexTerrainAt(t.remainderX(i), i / t.w));
	const auto fertility = cropGrowthField(actual, t);
	const auto grass = pureTiles(map, GRASS);
	const auto resourceAt = [&](int i) { return map.getResource(t.remainderX(i), i / t.w).type; };

	// Wood is the bounded crop. Renewable trees stand only in a grove; every grove is sealed from
	// all other grass, so no tree leaves it and no wheat enters; wheat is free everywhere else.
	std::vector<int> living(teams, 0);
	for (int i = 0; i < n; ++i)
	{
		const int type = resourceAt(i), x = t.remainderX(i), y = i / t.w;
		const int grove = L.groveOf[i];
		if (grove >= 0)
		{
			if (!grass[i])
				return "A shoreline grove lost its ground.";
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int q = t.at(x + dx, y + dy);
					if (grass[q] && L.groveOf[q] != grove)
						return "A shoreline grove is no longer sealed from open grass.";
				}
			if (type == WHEAT)
				return "Wheat was planted in a shoreline grove.";
			if (type == WOOD && fertility.at(x, y) > 0)
				++living[grove];
		}
		else if (type == WOOD && fertility.at(x, y) > 0)
			return "Renewable wood was planted outside the shoreline groves.";
	}
	const auto connected =
		walkFromFirstColony(map, teams, "the treeline basin", "without swimming");
	if (!connected.error.empty())
		return connected.error;

	std::vector<unsigned char> open(n, 0), future(n, 0);
	const auto land = walkableTiles(actual, t);
	for (int i = 0; i < n; ++i)
	{
		open[i] = stepCost(map, t.remainderX(i), i / t.w, StepCosts::walking()) >= 0;
		// Once every grove has filled and wheat has taken all it can, what still walks.
		future[i] = L.groveOf[i] < 0 && resourceAt(i) != STONE && resourceAt(i) != WOOD &&
					land[i] && !(grass[i] && fertility.at(t.remainderX(i), i / t.w) > 0);
	}
	// Each grove: growing room, living trees, and a gathering edge on each flank that stays open.
	std::vector<std::vector<int>> faces(teams);
	std::vector<double> yield(teams, 0);
	for (int g = 0; g < teams; ++g)
	{
		const Grove &grove = L.groves[g];
		int frontage[2] = {0, 0};
		for (int i : grove.tiles)
		{
			const int x = t.remainderX(i), y = i / t.w;
			yield[g] += fertility.at(x, y) / double(Fertility::kScale);
			for (const auto &step : kCardinalSteps)
			{
				const int q = t.at(x + step[0], y + step[1]);
				if (L.groveOf[q] >= 0 || !open[q])
					continue;
				faces[g].push_back(q);
				if (future[q])
				{
					const double tangent = -(x - grove.centre.x) * std::sin(grove.angle) +
										   (y - grove.centre.y) * std::cos(grove.angle);
					++frontage[tangent > 0];
				}
			}
		}
		if (living[g] < kGroveWood)
			return "A shoreline grove has too few living trees (" + std::to_string(g) + ": " +
				   std::to_string(living[g]) + ").";
		if (yield[g] < 12 || std::min(frontage[0], frontage[1]) < 8)
			return "A woodland lacks productive growing room or two gathering edges (" +
				   std::to_string(g) + ": " + std::to_string(yield[g]) + "," +
				   std::to_string(frontage[0]) + "," + std::to_string(frontage[1]) + ").";
	}
	const auto anchors = buildAnchors(t, potentialBuildingTiles(map), 8);
	const int bound = walkBound(t);
	std::vector<std::vector<int>> reaches(teams);
	std::vector<int> first, nearFood;
	std::vector<double> share;
	// Every dry tree belongs to the nearest home's copse.
	std::vector<int> owner(n, -1);
	for (int i = 0; i < n; ++i)
		if (resourceAt(i) == WOOD && L.groveOf[i] < 0)
		{
			int best = -1;
			for (int k = 0; k < teams; ++k)
				if (best < 0 || t.dist2(t.remainderX(i), i / t.w, game.teamStart(k).x + 2,
										game.teamStart(k).y + 2) <
									t.dist2(t.remainderX(i), i / t.w, game.teamStart(best).x + 2,
											game.teamStart(best).y + 2))
					best = k;
			owner[i] = best;
		}
	for (int k = 0; k < teams; ++k)
	{
		const int sx = game.teamStart(k).x, sy = game.teamStart(k).y;
		std::vector<unsigned char> sources(n, 0);
		for (int dy = -1; dy <= 4; ++dy)
			for (int dx = -1; dx <= 4; ++dx)
			{
				const int i = t.at(sx + dx, sy + dy);
				if (open[i])
					sources[i] = 1;
			}
		const auto d = stepsFrom(t, sources, open);
		const auto later = stepsFrom(t, sources, future);
		int room = 0, food = 0, earlyFood = 0, timber = 0, copse = 0, quarry = 0, close = 0;
		for (int i = 0; i < n; ++i)
		{
			if (d[i] >= 0 && d[i] <= 24 && anchors[i])
				++room;
			const int type = resourceAt(i);
			if (type != WHEAT && type != WOOD && type != STONE)
				continue;
			int distance = n;
			for (const auto &step : kCardinalSteps)
			{
				const int q = t.at(t.remainderX(i) + step[0], i / t.w + step[1]);
				if (d[q] >= 0)
					distance = std::min(distance, d[q]);
			}
			const bool watered = fertility.at(t.remainderX(i), i / t.w) > 0;
			if (type == WHEAT && distance <= 24 && watered)
				++food;
			if (type == WHEAT && distance <= 12 && watered)
				++earlyFood;
			// Standing wheat blocks the walk, so the count above depends on a field's outline;
			// equality is judged on what stands within reach, edge or middle.
			if (type == WHEAT && t.dist2(t.remainderX(i), i / t.w, sx + 2, sy + 2) <= 17 * 17)
				++close;
			if (type == STONE && distance <= 40)
				++quarry;
			if (type == WOOD && L.groveOf[i] < 0 && distance <= 40)
				++timber;
			if (type == WOOD && owner[i] == k)
				++copse;
		}
		// Exactly the budgeted copse, no more: stray dry timber would be a second, unequal stock.
		if (room < 16 || food < kHomeWheat / 4 || earlyFood < 16 || timber < 12 ||
			copse != kHomeWood || quarry < 4)
			return "A treeline home lacks building room or accessible opening supplies (" +
				   std::to_string(k) + ": " + std::to_string(room) + "," + std::to_string(food) +
				   "," + std::to_string(earlyFood) + "," + std::to_string(timber) + "," +
				   std::to_string(copse) + "," + std::to_string(quarry) + ").";
		nearFood.push_back(close);
		std::vector<std::pair<int, int>> choices;
		std::vector<int> laterWalk;
		for (int g = 0; g < teams; ++g)
		{
			int best = n, bestLater = n;
			for (int i : faces[g])
			{
				if (d[i] >= 0)
					best = std::min(best, d[i]);
				if (later[i] >= 0)
					bestLater = std::min(bestLater, later[i]);
			}
			reaches[g].push_back(best);
			choices.push_back({best, g});
			laterWalk.push_back(bestLater);
		}
		std::sort(choices.begin(), choices.end());
		// Its own two fronts must stay within reach once every crop has filled.
		for (int pick = 0; pick < 2; ++pick)
			if (laterWalk[choices[pick].second] > bound + 24)
				return "A colony loses its walk to a grove once the crops fill (" + std::to_string(k) +
					   ": " + std::to_string(choices[pick].first) + "," +
					   std::to_string(laterWalk[choices[pick].second]) + ").";
		if (choices[1].first > bound)
			return "A colony cannot reach two woodland fronts within " + std::to_string(bound) +
				   " steps (" + std::to_string(k) + ": " + std::to_string(choices[0].first) + "," +
				   std::to_string(choices[1].first) + ").";
		first.push_back(choices.front().first);
		share.push_back(yield[choices[0].second] + yield[choices[1].second]);
	}
	for (auto &reach : reaches)
	{
		std::sort(reach.begin(), reach.end());
		if (reach[1] > bound || reach[1] - reach[0] > 28)
			return "A shoreline grove lacks competing access from two colonies (" +
				   std::to_string(reach[0]) + "," + std::to_string(reach[1]) + ").";
	}
	if (*std::max_element(first.begin(), first.end()) >
		*std::min_element(first.begin(), first.end()) + 24)
		return "First woodland access differs by more than 24 steps.";
	if (*std::max_element(share.begin(), share.end()) >
		1.35 * *std::min_element(share.begin(), share.end()))
		return "One colony's two groves grow far more wood than another's.";
	if (*std::max_element(nearFood.begin(), nearFood.end()) >
		1.25 * *std::min_element(nearFood.begin(), nearFood.end()) + 4)
		return "Wheat close to home is far from equal (" +
			   std::to_string(*std::min_element(nearFood.begin(), nearFood.end())) + "," +
			   std::to_string(*std::max_element(nearFood.begin(), nearFood.end())) + ").";
	return "";
}
} // namespace
LastTreelineOptions::LastTreelineOptions(const GenerationRequest &r)
	: depth(r.option("woodland-depth")), lakeLevel(r.option("lake-level") + 1),
	  wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), algae(r.option("algae-amount")),
	  fruit(r.option("fruit-amount"))
{
}
GeneratorDefinition lastTreelineDefinition()
{
	return {
		"last-treeline",
		70,
		"The Last Treeline",
		6, // 6: about 25 algae tiles a colony
		false,
		{GeneratorControl{"woodland-depth", "Woodland depth", 12, 16, 2, 14, ControlGroup::Layout}
			 .withSearchRange(12, 16),
		 GeneratorControl::choice("lake-level", "Lake level", {"Low", "Medium", "High"}, 1,
								   ControlGroup::Layout)
			 .withSearchValues({0, 1, 2}),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		validateRequest,
		validateWorld,
		{"terrain:natural", "style:wide-open", "water:moderate", "land:connected", "access:open",
		 "homes:open", "center:prize", "fruit:home", "vegetation:sparse", "economy:scarce-wood",
		 "layout:radial", "feature:lakes", "feature:plains", "feature:roads"}};
}
