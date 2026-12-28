// SPDX-License-Identifier: GPL-3.0-or-later
#include "AllotmentsGenerator.h"
#include "ResourceSemantics.h"
#include "Contact.h"
#include "Drawing.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Geometry.h"
#include "Grid.h"
#include "LatticeNoise.h"
#include "Orbits.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Resources.h"
#include "Roads.h"
#include "Room.h"
#include "Settlements.h"
#include "Sketch.h"
#include "Tessellation.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include "TerrainProperties.h"
using namespace MapGeneration;

// Allotments: villages among allotment gardens.
//
// WHAT IT LOOKS LIKE. Allotment gardens on the edge of town seen from the air: parcels of land cut
// by lanes, most of them divided into rows of narrow plots side by side, each tended differently -
// grain, fruit bushes, a thicket someone let go, a bare plot with a shed at the end of it - with a
// water ditch running across the rows where the gardeners fill their cans. Between the garden sites
// lie commons (meadow round a pond) and the odd woodlot. Every colony's village is an open green
// behind its own allotment block. (The first version tiled one square lot with a sand ring over the
// whole map: it read as graph paper and left room for 316 buildings on a whole 256 map.)
//
// HOW IT PLAYS. Fast tracks link the villages and follow the edges of warped parcels.
// Slower earthen dividers give workers access to both sides of a bed even at full growth.
// Market gardens renew quickly, orchard rows offer fruit and commons leave room to build.
// Only the outer gardens respond to Cultivation and the resource amount controls.
//
// FAIRNESS. Villages stand on a lattice and are one stencil stamped by quarter turns, so every
// village, allotment block, ditch and planting pattern is identical. The parcels between them are a
// warped tiling whose kinds and plot mixes are drawn, which the lobby's best-of-five start scoring
// evens out.
namespace
{
// The village green faces a block of nine-wide beds on both banks of an irrigation ditch.
enum Village { Green, Farmstead, Orchard };
enum Garden { Strips, Market, Grove };
constexpr int kVillageHalf = 24, kTownFront = -5, kDitchCorners = 4, kVillageStrip = 9;
constexpr double kSwarmForward = 5;
// Two banks per row. Put wheat directly across from the swarm and timber beside it.
// The field nearest the swarm must stay compact even at the narrowest outer Plot width.
constexpr char kVillagePattern[] = "WWWWDWWDWW";
// Parcels: the tiling's cells. A site's plots are `strip-width` tiles wide (varied a tile either
// way per site), in bands of two rows of plots kLeastPlot to kMostPlot long either side of a ditch.
constexpr int kLeastPlot = 5, kMostPlot = 8;
// Parcel kinds by the Commons control: commons percent; woodlots take kWoodlotPercent; the rest
// are garden sites. Parcels with less interior than kLeastParcel are always commons.
constexpr int kCommonsPercent[3] = {12, 25, 40};
constexpr int kWoodlotPercent = 15, kLeastParcel = 150;
// Plot styles by the Plot mix control (Tended, Mixed, Overgrown): percent wheat, wood, fruit; the
// rest are bare, and a bare plot has a shed (a stone) with kShedPercent probability.
constexpr int kStyleShares[3][3] = {{58, 14, 8}, {46, 24, 7}, {30, 44, 5}};
constexpr int kShedPercent = 45;
// Cover: a wheat or wood plot is planted over this share of its ground; a fruit plot holds this
// many bushes; a woodlot is wooded over this share of its best (noisiest) ground.
constexpr int kPlotCoverPercent = 75, kFruitTiles = 6, kWoodlotCoverPercent = 60;
// A commons: a pond of radius kCommonsPond to kCommonsPond + 2, and a fruit clump or a stone clump.
constexpr double kCommonsPond = 2.5;

enum Kind : signed char
{
	kNone,
	kTown,
	kPlot,
	kCommons,
	kWoodlot
};
enum Style : signed char
{
	kWheat,
	kWood,
	kFruit,
	kBare
};

struct VillageStencil
{
	int extent = kVillageHalf + 1;
	std::vector<unsigned char> vertex;
	std::vector<signed char> kind;
	std::vector<int> plot;              // plot index in `styles`, or -1
	std::vector<signed char> styles;    // per plot
	int townSites = 0;
	int side() const { return 2 * extent + 1; }
	int index(int dx, int dy) const { return (dy + extent) * side() + dx + extent; }
};

VillageStencil buildVillage(Village village)
{
	VillageStencil s;
	const int side = s.side(), H = kVillageHalf;
	s.vertex.assign(size_t(side) * side, GRASS);
	s.kind.assign(size_t(side) * side, kNone);
	s.plot.assign(size_t(side) * side, -1);
	const int pitch = kVillageStrip + 1;
	const int ditch = (-H + kTownFront) / 2 - kDitchCorners / 2;
	for (int dy = -s.extent; dy <= s.extent; ++dy)
		for (int dx = -s.extent; dx <= s.extent; ++dx)
		{
			const int at = s.index(dx, dy), ring = std::max(std::abs(dx), std::abs(dy));
			// The farmstead brings the two ends of the garden forward around a yard.
			// The breaks in the ditch coincide with the dividers between plot rows.
			const bool wing = village == Farmstead && (dy < -14 || dy > 16);
			const int front = kTownFront + (wing ? 6 : 0);
			const int bank = ditch + (wing ? 3 : 0);
			const int pond = (dx - 15) * (dx - 15) + (dy + 15) * (dy + 15);
			unsigned char v = GRASS;
			if (ring >= H)
				v = TRAIL;
			else if (dx <= front)
			{
				if (dx == front || (village == Farmstead && (dy == -14 || dy == 16)))
					v = MUDFLAT;
				else if (dx >= bank && dx < bank + kDitchCorners)
					v = std::abs(dy) < H - 1 ? WATER : MUDFLAT;
				else if ((dy + H) % pitch == 0)
					v = MUDFLAT;
				else if (village == Orchard && dy > -14 && dy < -4 && dx < bank)
					v = LOAM;
			}
			else if (dx >= 12 && std::abs(dy) <= 1)
				v = TRAIL;
			else if (village == Orchard && pond <= 16)
				v = pond <= 9 ? WATER : SAND;
			else if (village == Farmstead ? dx <= 1 : (dx >= 10 && dx <= 15 && std::abs(dy) <= 5))
				v = SHALE;
			s.vertex[at] = v;
			// The tile whose top-left corner this is.
			if (ring >= H)
				continue;
			if (dx >= front)
				s.kind[at] = kTown;
			else if (dx < bank - 1 || dx >= bank + kDitchCorners)
			{
				s.kind[at] = kPlot;
				const int band = (dy + H) / pitch, west = dx < bank;
				s.plot[at] = band * 2 + west;
			}
		}
	constexpr int plots = 2 * ((2 * kVillageHalf) / (kVillageStrip + 1) + 1);
	static_assert(sizeof(kVillagePattern) == plots + 1);
	for (int p = 0; p < plots; ++p)
	{
		const char c = village == Orchard && p == 2 ? 'F' : kVillagePattern[p];
		s.styles.push_back(c == 'W' ? kWheat : c == 'D' ? kWood : c == 'F' ? kFruit : kBare);
	}
	// All four corners must permit construction, including mixed yard and grass tiles.
	const auto townTile = [&](int dx, int dy)
	{
		if (s.kind[s.index(dx, dy)] != kTown)
			return false;
		for (int y = dy; y <= dy + 1; ++y)
			for (int x = dx; x <= dx + 1; ++x)
				if (!terrainProperties(TerrainType(s.vertex[s.index(x, y)])).buildable)
					return false;
		return true;
	};
	for (int dy = -H; dy + 4 < H; ++dy)
		for (int dx = kTownFront; dx + 4 < H; ++dx)
		{
			bool fits = true;
			for (int y = 0; y < 4 && fits; ++y)
				for (int x = 0; x < 4 && fits; ++x)
					fits = townTile(dx + x, dy + y);
			s.townSites += fits;
		}
	return s;
}

struct Parcel
{
	signed char kind;
	int orientation, strip, length;
	Garden garden = Strips;
};

struct Layout
{
	Torus t{1, 1};
	VillageStencil village;
	std::vector<ShapePoint> homes;
	std::vector<int> facings;
	Tessellation parcels;
	std::vector<Parcel> kinds;
	TerrainSketch sketch;
	std::vector<signed char> kind;
	std::vector<int> homeOf;   // colony of every village tile, else -1
	std::vector<int> cellOf;   // parcel of every tile outside the villages, else -1
	std::vector<int> plotOf;   // global plot id of every plot tile, else -1
	std::vector<signed char> styles; // per global plot id
	std::vector<unsigned char> lanes;
	std::string failure;
};

Layout design(const GenerationRequest &request, GenerationContext &context)
{
	const AllotmentsOptions o(request);
	Layout L;
	L.t = {1 << request.wDec, 1 << request.hDec};
	const Torus &t = L.t;
	const int n = t.size(), teams = std::max(1, request.nbTeams);
	const int H = kVillageHalf;

	const int offsetX = int(context.bounded("allotments-layout", std::uint32_t(t.w)));
	const int offsetY = int(context.bounded("allotments-layout", std::uint32_t(t.h)));
	L.homes = latticeSites(t.w, t.h, teams, offsetX, offsetY).sites;
	for (ShapePoint &h : L.homes)
		h = {double(t.remainderX(int(std::lround(h.x)))), double(t.remainderY(int(std::lround(h.y))))};
	dealStarts(context, L.homes);
	// One facing for every colony, drawn once per map. A home stencil turned by different quarter
	// turns covers identical tiles, but the AIs scan along the map's axes: with a facing per colony,
	// Numbi colonies on The Glacis grew to 60 in one facing and 20 to 30 in the others (rotation
	// tournaments, 2026-09-16). The same facing makes every home an exact translation of the others.
	L.facings.assign(teams, int(context.bounded("allotments-facing", 4)));
	if (nearestSiteDistance(t, L.homes) < 2 * H + 10 || std::min(t.w, t.h) < 2 * H + 10)
	{
		L.failure = "Too many colonies for this map; use a bigger map or fewer colonies.";
		return L;
	}
	const auto village = Village(context.bounded("allotments-village", 3));
	context.telemetry.measure("allotments.village.design", int(village));
	L.village = buildVillage(village);
	const VillageStencil &v = L.village;
	context.telemetry.measure("allotments.village.town-sites", v.townSites);

	L.sketch.assign(n, GRASS);
	L.kind.assign(n, kNone);
	L.homeOf.assign(n, -1);
	L.cellOf.assign(n, -1);
	L.plotOf.assign(n, -1);
	L.lanes.assign(n, 0);
	std::vector<unsigned char> villages(n, 0);
	for (int k = 0; k < teams; ++k)
	{
		const int cx = int(L.homes[k].x), cy = int(L.homes[k].y);
		for (int dy = -v.extent - 2; dy <= v.extent + 2; ++dy)
			for (int dx = -v.extent - 2; dx <= v.extent + 2; ++dx)
				villages[t.at(cx + dx, cy + dy)] = 1;
	}

	// The parcels: a warped square tiling, its edges wide enough to have a pure track tile.
	L.parcels = squareTessellation(t.w, t.h, o.siteSize);
	Tessellation &g = L.parcels;
	const std::vector<unsigned char> allEdges(g.edges.size(), 1);
	warpCorners(g, warpLimit(g), allEdges, 8, o.siteSize / 4, context, "allotments-warp");
	const std::vector<int> labels = labelTiles(g);
	if (labels.empty())
	{
		L.failure = "Too many colonies for this map; use a bigger map or fewer colonies.";
		return L;
	}
	auto tracks = rasterizeBoundaries(g, allEdges, 0);
	// A large warped parcel can enclose a whole village without ever touching its ring.
	// Join it before drawing beds, so the spur is itself a sealed plot boundary.
	int spurs = 0;
	for (const auto &home : L.homes)
	{
		const int x = int(home.x), y = int(home.y);
		const auto onTrack = [&](int i) { return tracks[i] != 0; };
		if (seedNear(t, x, y, kVillageHalf, onTrack) >= 0)
			continue;
		const int near = seedNear(t, x, y, o.siteSize * 2, onTrack);
		if (near < 0)
			continue;
		const int dx = t.offsetX(x, t.remainderX(near)), dy = t.offsetY(y, near / t.w);
		traceSealedPath(tracks, t, {subtileCentre(x, y), subtileCentre(x + dx, y + dy)});
		++spurs;
	}
	context.telemetry.measure("allotments.trail.spurs", spurs);
	const auto lanes = tileCorners(t, tracks);
	for (int i = 0; i < n; ++i)
		if (!villages[i])
		{
			L.cellOf[i] = labels[i];
			if (lanes[i])
			{
				L.lanes[i] = 1;
				L.sketch[i] = TRAIL;
			}
		}
	std::vector<int> interior(g.cellCount(), 0);
	for (int i = 0; i < n; ++i)
		if (L.cellOf[i] >= 0 && !L.lanes[i])
			++interior[L.cellOf[i]];
	const int commons = kCommonsPercent[std::clamp(o.commons, 0, 2)];
	std::array<int, 3> counts{}, gardens{};
	for (int c = 0; c < g.cellCount(); ++c)
	{
		Parcel parcel{kPlot, 0, o.stripWidth, kLeastPlot};
		const int roll = int(context.bounded("allotments-parcels", 100));
		parcel.orientation = int(context.bounded("allotments-parcels", 2));
		parcel.strip = std::max(2, o.stripWidth - 1 + int(context.bounded("allotments-parcels", 3)));
		parcel.length = kLeastPlot + int(context.bounded("allotments-parcels", kMostPlot - kLeastPlot + 1));
		if (interior[c] < kLeastParcel || roll < commons)
			parcel.kind = kCommons;
		else if (roll < commons + kWoodlotPercent)
			parcel.kind = kWoodlot;
		else
		{
			const int draw = int(context.bounded("allotments-gardens", 100));
			parcel.garden = draw < 20 ? Grove : draw < 20 + 30 * o.cultivation ? Market : Strips;
			if (parcel.garden == Market)
				parcel.length -= 2;
			if (parcel.garden == Grove)
				parcel.strip += 2;
			++gardens[parcel.garden];
		}
		L.kinds.push_back(parcel);
		++counts[parcel.kind == kPlot ? 0 : parcel.kind == kCommons ? 1 : 2];
	}
	context.telemetry.measure("allotments.gardens.strips", gardens[Strips]);
	context.telemetry.measure("allotments.gardens.market", gardens[Market]);
	context.telemetry.measure("allotments.gardens.orchard", gardens[Grove]);
	context.telemetry.measure("allotments.parcels.gardens", counts[0]);
	context.telemetry.measure("allotments.parcels.commons", counts[1]);
	context.telemetry.measure("allotments.parcels.woodlots", counts[2]);

	// Garden sites: bands of plots either side of a ditch, the plots divided by earthen paths.
	// A corner takes its parcel's pattern when the tile it is the top-left corner of lies in the
	// parcel off the lanes (the lanes' own corners stay clear).
	const auto cornerInside = [&](int i, int c) { return L.cellOf[i] == c && !L.lanes[i]; };
	const auto styleOf = [&](int mix, Garden garden)
	{
		const int roll = int(context.bounded("allotments-plots", 100));
		if (garden == Grove && context.bounded("allotments-orchards", 100) < 55)
			return static_cast<signed char>(kFruit);
		const auto &share = kStyleShares[std::clamp(mix, 0, 2)];
		return static_cast<signed char>(roll < share[0]                         ? kWheat
										: roll < share[0] + share[1]            ? kWood
										: roll < share[0] + share[1] + share[2] ? kFruit
																				: kBare);
	};
	std::vector<std::vector<int>> cellTiles(g.cellCount());
	for (int i = 0; i < n; ++i)
		if (L.cellOf[i] >= 0)
			cellTiles[L.cellOf[i]].push_back(i);
	for (int c = 0; c < g.cellCount(); ++c)
	{
		const Parcel &parcel = L.kinds[c];
		if (parcel.kind != kPlot)
			continue;
		const int band = 2 * parcel.length + kDitchCorners + 2, pitch = parcel.strip + 1;
		const int cx = g.centreTileX(c), cy = g.centreTileY(c);
		const int bandOffset = int(context.bounded("allotments-plots", std::uint32_t(band)));
		const int stripOffset = int(context.bounded("allotments-plots", std::uint32_t(pitch)));
		for (int i : cellTiles[c])
		{
			if (!cornerInside(i, c))
				continue;
			const int dx = t.offsetX(cx, t.remainderX(i)), dy = t.offsetY(cy, i / t.w);
			const int u = (parcel.orientation ? dy : dx) + 1024 * band + bandOffset;
			const int w = (parcel.orientation ? dx : dy) + 1024 * pitch + stripOffset;
			// Along a band: a path, a row of plots, the ditch, a row of plots; across it, a path
			// between every two plots.
			const int inBand = u % band;
			if (inBand > parcel.length && inBand <= parcel.length + kDitchCorners)
				L.sketch[i] = WATER;
			else if (inBand == 0 || w % pitch == 0)
				L.sketch[i] = MUDFLAT;
		}
	}
	// Commons: a pond in the middle of the parcel.
	for (int c = 0; c < g.cellCount(); ++c)
	{
		if (L.kinds[c].kind == kPlot)
			continue;
		for (int i : cellTiles[c])
			if (!L.lanes[i])
				L.kind[i] = L.kinds[c].kind;
		const int cx = g.centreTileX(c), cy = g.centreTileY(c);
		if (L.kinds[c].kind == kWoodlot)
		{
			// A harvesting aisle from the edge into the timber.
			for (int i : cellTiles[c])
				if (!L.lanes[i] && t.offsetX(cx, t.remainderX(i)) <= 0 && i / t.w == t.remainderY(cy))
					L.sketch[i] = MUDFLAT;
			continue;
		}
		const double radius = kCommonsPond + context.bounded("allotments-commons", 3);
		const RadialShape pond(radius, 0.25, context, "allotments-commons");
		// Put the building yard on one bank, leaving the other side for the grove or quarry.
		const int side = int(context.bounded("allotments-yards", 4));
		for (int i : cellTiles[c])
		{
			const auto [dx, dy] = turnStencilVertex(side, t.offsetX(cx, t.remainderX(i)), t.offsetY(cy, i / t.w));
			if (!L.lanes[i] && dx >= 7 && dx <= 13 && std::abs(dy) <= 4)
				L.sketch[i] = SHALE;
		}
		forEachTileInShape(t, cx, cy, pond, 0,
						   [&](int i, double, double)
						   {
							   if (cornerInside(i, c))
								   L.sketch[i] = WATER;
						   });
	}

	// Only commons ponds get a natural shore. Keep ditches directly against the beds.
	for (int i = 0; i < n; ++i)
		if (L.kind[i] == kCommons && L.sketch[i] == WATER)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int j = t.at(t.remainderX(i) + dx, i / t.w + dy);
					if (L.kind[j] == kCommons && L.sketch[j] == GRASS)
						L.sketch[j] = SAND;
				}

	// Find real beds before enriching individual wheat plots. Replacing grass with loam
	// preserves crop permission at every corner, including grass/loam transitions.
	{
		const auto pure = pureTiles(L.sketch, t, GRASS);
		for (int c = 0; c < g.cellCount(); ++c)
		{
			if (L.kinds[c].kind != kPlot)
				continue;
			for (int start : cellTiles[c])
			{
				if (!pure[start] || L.lanes[start] || L.plotOf[start] >= 0)
					continue;
				const int id = int(L.styles.size());
				std::vector<int> patch{start};
				L.plotOf[start] = id;
				for (size_t q = 0; q < patch.size(); ++q)
				{
					const int x = t.remainderX(patch[q]), y = patch[q] / t.w;
					for (int dy = -1; dy <= 1; ++dy)
						for (int dx = -1; dx <= 1; ++dx)
						{
							const int j = t.at(x + dx, y + dy);
							if (pure[j] && L.cellOf[j] == c && !L.lanes[j] && L.plotOf[j] < 0)
							{
								L.plotOf[j] = id;
								patch.push_back(j);
							}
						}
				}
				for (int j : patch)
					L.kind[j] = kPlot;
				// A sliver a lane cut off is left bare.
				const Garden garden = L.kinds[c].garden;
				const auto style = patch.size() < 6 ? static_cast<signed char>(kBare) : styleOf(o.plotMix, garden);
				L.styles.push_back(style);
				if (garden == Market && style == kWheat)
					for (int j : patch)
					{
						const int x = t.remainderX(j), y = j / t.w;
						for (int dy = 0; dy <= 1; ++dy)
							for (int dx = 0; dx <= 1; ++dx)
								L.sketch[t.at(x + dx, y + dy)] = LOAM;
					}
			}
		}
	}

	// The villages, over whatever the parcels drew there.
	for (int k = 0; k < teams; ++k)
	{
		const int cx = int(L.homes[k].x), cy = int(L.homes[k].y);
		const int base = int(L.styles.size());
		L.styles.insert(L.styles.end(), v.styles.begin(), v.styles.end());
		for (int dy = -v.extent - 2; dy <= v.extent + 2; ++dy)
			for (int dx = -v.extent - 2; dx <= v.extent + 2; ++dx)
			{
				const int i = t.at(cx + dx, cy + dy);
				// A lane round the village's margin closes off the parcels the village cut into.
				L.sketch[i] = TRAIL;
				L.kind[i] = kNone;
				L.plotOf[i] = -1;
			}
		for (int dy = -v.extent; dy <= v.extent; ++dy)
			for (int dx = -v.extent; dx <= v.extent; ++dx)
			{
				const int at = v.index(dx, dy);
				const auto [vx, vy] = turnStencilVertex(L.facings[k], dx, dy);
				L.sketch[t.at(cx + vx, cy + vy)] = TerrainType(v.vertex[at]);
				const auto [tx, ty] = turnStencilTile(L.facings[k], dx, dy);
				const int i = t.at(cx + tx, cy + ty);
				if (v.kind[at] != kNone)
				{
					L.kind[i] = v.kind[at];
					L.homeOf[i] = k;
				}
				if (v.plot[at] >= 0)
					L.plotOf[i] = base + v.plot[at];
			}
	}
	context.telemetry.measure("allotments.plots.count", int(L.styles.size()));
	return L;
}

TerrainSketch countryside(const Layout &L)
{
	TerrainSketch looks = L.sketch;
	for (auto &v : looks)
		if (v == GRASS)
			v = LUSH_GRASS;
		else if (v == SHALE)
			v = DIRT;
		else if (v == MUDFLAT)
			v = MUD;
	return composeLooks(L.sketch, looks);
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "allotments layout";
	const AllotmentsOptions o(context.request);
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.telemetry.fallback("allotments.layout.failure", L.failure);
		context.detail = L.failure;
		return false;
	}
	GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	for (int k = 0; k < teams; ++k)
		game.addTeam();

	context.stage = "allotments terrain";
	writeVertices(map, countryside(L));

	context.stage = "allotments colonies";
	std::vector<int> townOf(n, -1);
	int roads = 0, beds = 0;
	for (int i = 0; i < n; ++i)
	{
		if (L.kind[i] == kTown)
			townOf[i] = L.homeOf[i];
		if (context.telemetry.enabled())
		{
			roads += map.terrainTypeAt(i) == TRAIL;
			beds += map.terrainTypeAt(i) == LOAM;
		}
	}
	context.telemetry.measure("allotments.trail.tiles", roads);
	context.telemetry.measure("allotments.loam.tiles", beds);
	if (!settleColonies(
			game, context, "allotments-starts",
			[&](int k) { return homeGrassMask(map, t, townOf, k); },
			[&](int k)
			{
				const ShapePoint p = turnStencilPoint(L.facings[k], {kSwarmForward, 0});
				return MapGeneratorPoint(int(L.homes[k].x + p.x) - 2, int(L.homes[k].y + p.y) - 2);
			}))
		return false;
	const std::vector<unsigned char> reserved = swarmSurroundings(t, context);

	context.stage = "allotments plots";
	std::vector<std::vector<int>> plotTiles(L.styles.size());
	for (int i = 0; i < n; ++i)
	{
		if (L.plotOf[i] < 0 || reserved[i] || !clearGround(map, t.remainderX(i), i / t.w))
			continue;
		const int plot = L.plotOf[i];
		const Style style = Style(L.styles[plot]);
		const int resource = style == kWheat ? WHEAT : style == kWood ? WOOD :
			style == kFruit ? CHERRY + (L.homeOf[i] >= 0 ? 0 : plot % 3) : STONE;
		if (map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, resource))
			plotTiles[plot].push_back(i);
	}
	std::array<int, 4> planted{};
	std::vector<unsigned char> topup(n, 0);
	for (size_t p = 0; p < plotTiles.size(); ++p)
	{
		auto &tiles = plotTiles[p];
		if (tiles.empty())
			continue;
		const int colony = L.homeOf[tiles.front()];
		const bool home = colony >= 0;
		if (home)
		{
			// A row-major prefix in world coordinates would split the planting at the seam.
			const ShapePoint centre = L.homes[colony];
			const auto local = [&](int i)
			{
				return std::pair{t.offsetY(int(centre.y), i / t.w), t.offsetX(int(centre.x), t.remainderX(i))};
			};
			std::sort(tiles.begin(), tiles.end(), [&](int a, int b) { return local(a) < local(b); });
		}
		for (int i : tiles)
			topup[i] = home;
		const Style style = Style(L.styles[p]);
		if (style == kWheat || style == kWood)
		{
			// A village's plots are its opening and are unscaled; the gardens' scale.
			const int share = int(tiles.size()) * kPlotCoverPercent / 100;
			const int count = std::min(int(tiles.size()),
									   home ? share : int(scaledCount(share, style == kWheat ? o.wheat : o.wood)));
			for (int j = 0; j < count; ++j)
				map.setResourceByIndex(t.remainderX(tiles[j]), tiles[j] / t.w, style == kWheat ? WHEAT : WOOD, 1);
			planted[style] += count;
		}
		else if (style == kFruit)
		{
			const int count = std::min(int(tiles.size()), home ? kFruitTiles : int(scaledCount(kFruitTiles, o.fruit)));
			const int fruit = home ? CHERRY : CHERRY + int(p % 3);
			for (int j = 0; j < count; ++j)
				map.setResourceByIndex(t.remainderX(tiles[j]), tiles[j] / t.w, fruit, 1);
			planted[kFruit] += count;
		}
		else if (int(context.bounded("allotments-sheds", 10000)) < kShedPercent * o.stone)
		{
			map.setResourceByIndex(t.remainderX(tiles.back()), tiles.back() / t.w, STONE, 1);
			++planted[kBare];
		}
	}
	context.telemetry.measure("allotments.plots.wheat-tiles", planted[kWheat]);
	context.telemetry.measure("allotments.plots.wood-tiles", planted[kWood]);
	context.telemetry.measure("allotments.plots.fruit-tiles", planted[kFruit]);
	context.telemetry.measure("allotments.plots.sheds", planted[kBare]);

	context.stage = "allotments parcels";
	const std::vector<int> noise = fractalNoise(t.w, t.h, 16, 2, context.stream("allotments-woods"));
	for (int c = 0; c < L.parcels.cellCount(); ++c)
	{
		const Parcel &parcel = L.kinds[c];
		std::vector<int> ground;
		for (int i = 0; i < n; ++i)
			if (L.cellOf[i] == c && L.kind[i] == parcel.kind && L.homeOf[i] < 0 &&
				(parcel.kind == kWoodlot ? map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, WOOD) : (map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, STONE) &&
					map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, CHERRY) &&
					map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, ORANGE) &&
					map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, PRUNE))) && clearGround(map, t.remainderX(i), i / t.w) &&
					!reserved[i])
				ground.push_back(i);
		if (ground.empty())
			continue;
		if (parcel.kind == kWoodlot)
		{
			std::stable_sort(ground.begin(), ground.end(),
							 [&](int a, int b) { return noise[a] > noise[b]; });
			const int count = std::min(int(ground.size()),
									   int(scaledCount(int(ground.size()) * kWoodlotCoverPercent / 100, o.wood)));
			for (int j = 0; j < count; ++j)
				map.setResourceByIndex(t.remainderX(ground[j]), ground[j] / t.w, WOOD, 1);
		}
		else if (parcel.kind == kCommons)
		{
			// One grove or one small quarry on every commons.
			const int seed = ground[context.bounded("allotments-commons", std::uint32_t(ground.size()))];
			const bool grove = context.bounded("allotments-commons", 2) != 0;
			const int type = grove ? CHERRY + int(context.bounded("allotments-commons", 3)) : STONE;
			growPatch(map, t, seed, type, int(scaledCount(5, grove ? o.fruit : o.stone)),
					  [&](int i)
					  {
						  return L.cellOf[i] == c && L.kind[i] == kCommons &&
								 clearGround(map, t.remainderX(i), i / t.w);
					  });
		}
	}
	seedAlgae(map, context, t, "allotments-algae", o.algae, AlgaeBand::anyWater(170));

	// The engine rolls amounts per deposit and the ambient algae pass samples all water.
	// Repeat the first village's stocks, including the ditch, at the same local offsets.
	for (int k = 1; k < teams; ++k)
		for (int y = -kVillageHalf; y < kVillageHalf; ++y)
			for (int x = -kVillageHalf; x < kVillageHalf; ++x)
			{
				const int a = t.at(int(L.homes[0].x) + x, int(L.homes[0].y) + y);
				const int b = t.at(int(L.homes[k].x) + x, int(L.homes[k].y) + y);
				if (map.getResource(a).type != NO_RES_TYPE || map.getResource(b).type != NO_RES_TYPE)
					map.replaceResource(b, map.getResource(a));
			}
	secureStartingCrops(game, context, t, 24, 32, 0, nullptr, &topup);
	reopenCrampedStarts(game, context, {o.wheat, o.wood, o.stone, o.algae, o.fruit}, 24, 32, 0);
	context.stage = "allotments routes";
	const bool repaired = openColonyRoutes(map, context, t, StepCosts{1, 3, -1, -1, -1}, 0, &topup);
	context.telemetry.measure("allotments.routes.repaired", repaired);
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	const GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	if (const std::string mismatch = designMismatch(L, map, "allotments"); !mismatch.empty())
		return mismatch;
	// Verify the finished world, including the uninterrupted fast route between rings.
	const auto expected = countryside(L);
	std::vector<unsigned char> road(n);
	int first = -1;
	for (int i = 0; i < n; ++i)
	{
		if (map.vertexTerrainAt(i) != expected[i])
			return "Allotments terrain changed after the gardens were laid out.";
		if (map.terrainTypeAt(i) == TRAIL)
		{
			road[i] = 1;
			first = i;
		}
	}
	if (first < 0 || floodFrom(t, tileMask(t, {first}), road).visited.size() !=
							size_t(std::count(road.begin(), road.end(), 1)))
		return "A country track is disconnected.";
	// Every plot keeps its crops to itself: flooding every plot's grass at once, labelled by plot,
	// never reaches grass of another plot or outside the plots.
	std::vector<int> label(n, -1);
	std::vector<int> queue;
	const auto open = [&](int i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		return (map.canResourcesGrow(x, y) && (map.terrainSupportsResourceAtByIndex(x, y, WHEAT) ||
			map.terrainSupportsResourceAtByIndex(x, y, WOOD))) && !permanentResourceBarrier(map, i);
	};
	for (int i = 0; i < n; ++i)
		if (L.plotOf[i] >= 0 && open(i))
		{
			label[i] = L.plotOf[i];
			queue.push_back(i);
		}
	for (size_t q = 0; q < queue.size(); ++q)
	{
		const int i = queue[q], x = t.remainderX(i), y = i / t.w;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int j = t.at(x + dx, y + dy);
				if (j == i || !open(j))
					continue;
				if (label[j] < 0)
				{
					if (L.plotOf[j] != label[i])
					{
						return "A plot's crops can spread out of it.";
					}
					label[j] = label[i];
					queue.push_back(j);
				}
				else if (label[j] != label[i])
					return "Two plots' crops can spread into each other.";
			}
	}
	if (const ColonyWalk walk = walkFromFirstColony(map, teams, "the lanes", "along the lanes");
		!walk.error.empty())
		return walk.error;
	return startingAccessFailure(map, teams, {{MaterialId::Food, 24, "food"}, {MaterialId::Wood, 32, "wood"}}, 16, 24);
}
} // namespace

AllotmentsOptions::AllotmentsOptions(const GenerationRequest &r)
	: siteSize(r.option("site-size")), stripWidth(r.option("strip-width")),
	  plotMix(r.option("plot-mix")), commons(r.option("commons")),
	  cultivation(r.option("cultivation")),
	  wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), algae(r.option("algae-amount")),
	  fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition allotmentsDefinition()
{
	return {
		"allotments",
		40,
		"Allotments",
		5, // 5: about 25 algae tiles a colony
		false,
		// Site size is the pitch of the parcel tiling: 36 gives a 256 map seven parcels a side.
		// Plots four tiles wide are narrow enough to read as strips and wide enough to work.
		{GeneratorControl{"site-size", "Site size", 28, 48, 4, 36, ControlGroup::Layout}
			 .withSearchRange(32, 44),
		 GeneratorControl{"strip-width", "Plot width", 3, 5, 1, 4, ControlGroup::Layout}
			 .withSearchRange(3, 5),
		 GeneratorControl::choice("cultivation", "Cultivation", {"Traditional", "Mixed", "Intensive"}, 1)
			 .withSearchValues({0, 1, 2}),
		 GeneratorControl::choice("plot-mix", "Plot mix", {"Tended", "Mixed", "Overgrown"}, 1)
			 .withSearchValues({0, 1, 2}),
		 GeneratorControl::choice("commons", "Commons", {"Few", "Some", "Many"}, 1)
			 .withSearchValues({0, 1, 2}),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		designFailure<design>,
		validateWorld,
		{"terrain:natural", "style:expansion", "water:moderate", "land:connected", "access:open",
		 "homes:defined", "center:none", "fruit:scattered", "vegetation:lush", "economy:rich-wood",
		 "layout:grid", "feature:orchard", "feature:farmland", "feature:roads",
		 "fairness:stamped-lattice"}};
}
