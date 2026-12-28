// SPDX-License-Identifier: GPL-3.0-or-later
#include "SwitchbacksGenerator.h"
#include "Climates.h"
#include "Drawing.h"
#include "Farmland.h"
#include "FertilityField.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Geometry.h"
#include "Grid.h"
#include "Homes.h"
#include "LatticeNoise.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Resources.h"
#include "Roads.h"
#include "Settlements.h"
#include "Sketch.h"
#include "Territories.h"
#include "Towers.h"
#include "Walls.h"
#include "Wedge.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>
using namespace MapGeneration;

// Switchbacks: a plateau in the middle of the sea, and round it a ring of homes, each joined to the
// plateau by a mountain of solid rock with one trail cut through it.
//
// THE SHAPE. The trail zigzags: out of the home it runs along one side of the mountain, across to the
// other, back, and across again, one leg after another, before it climbs out onto the plateau. Walking
// from a home to the plateau takes several times the distance as the crow flies, but the walls between
// the legs are only `leg-wall` tiles thick (4 by default), and a defence tower shoots over their rock
// spires (Ridges). So the
// trail is a fortification: every colony's towers stand on its own trail, against the inner side of each
// wall (the side towards the middle of the map), and shoot across it at the next leg up, where
// attackers coming down from the plateau must pass. Every attack walks the whole zigzag under fire from
// towers that ignore it.
//
// THE WATER. Nothing but a wall parts two colonies' ground (third play, as on Carousel): each home
// reaches two wheat farms, one on either flank, laid in rows that regrow best and shared out by equal
// yield (Farmland), and the fields grow to fill every tile of sea between the mountains and round the
// rim, with a single wall of cliff on every border between colonies, which no unit walks through and
// no tower shoots across. The farms are the homes' water, on
// every size of map, and their food: a home has no starter kit of wheat and wood blocks (FEEDBACK
// 2026-09-14), only its own scattered fields. Whatever sea a design leaves (none at the defaults)
// keeps a coast sealed in cliff, with no beach to land on; the trails are the only way anywhere for the whole game. The plateau
// has a pond and only fruit, the prize every trail climbs to, with no wheat or wood to smother it.
//
// HOW IT IS BUILT. Everything is designed once in the wedge's frame, along the colony's axis and across
// it, and turned round the centre for every colony, so every colony's ground and trail are the same and
// the layout is fair for any colony count. The map stays round, in a circle on the shorter side, with
// farms filling a rectangle's ends. The design is a pure function of the request, so validateWorld
// rebuilds it and checks the finished world.
//
// GAME RULES BEHIND IT (docs/map-generators/game-rules-for-map-design.md): terrain walls can never be
// cleared, so a mountain's walls are permanent and its trail is the only door; a tower scans round its footprint
// with no line of sight (BuildingUtils::turretScanTile), which is what makes a thin wall between two legs
// a firing line; wheat and wood regrow only near water, which is why every home has farms; and fruit lets an
// inn pull hungry enemy units across, which makes the plateau's orchard worth the climb.
//
// THE SIZES AT THE DEFAULTS (256x256, 4 colonies): a plateau 28 tiles in radius; mountains about 40
// tiles wide, each with a trail of several legs about 26 tiles long and 2 tiles of stone between them;
// homes 24 tiles in radius on the rim, each with a farm on either flank; three level-1 towers per colony.
namespace
{

// The rim: ground kept between the homes' outer edge and the map's wrap, as a share of the half side
// (farm, since the fill takes every tile of sea).
constexpr double kRimShare = 0.04;
constexpr int kRimMinimum = 4;
// A home's radius at 100% of home size: a share of the half side, never below this many tiles, never
// across more than this share of its ring's arc (half share, as in Carousel), and never more than
// the room left outside the mountains; its outline wobbles by up to this share.
constexpr double kHomeShare = 0.2;
constexpr double kMinimumHome = 14;
constexpr double kHomeArcShare = 0.2;
constexpr double kHomeRoughness = 0.12;
// The plateau's pond as a share of the plateau's radius, and the land kept round it.
constexpr double kPlateauPondShare = 0.25;
constexpr double kPlateauPondShore = 5;
// How far a small map narrows its trail and walls (see geometryFor), and the narrowest of each.
constexpr double kMinimumScale = 0.72;
constexpr int kMinimumTrail = 5;
constexpr int kMinimumWall = 2;
// A trail needs at least this many legs to zigzag at all.
constexpr int kMinimumLegs = 2;
// Stone kept between a trail's outermost legs and the mountain's sides.
constexpr double kSideWall = 3;
// A leg's centre line runs this far either side of the mountain's axis: a share of the half side,
// but at least two trail widths.
constexpr double kSpanShare = 0.1;
// The gap kept between two mountains, and between a mountain and another colony's home: once sea
// with a beach and a coast wall on each side, now the guard's rock near the plateau and farm beyond,
// still what keeps the mountains from touching.
constexpr double kPieceGap = 4;
// A home has no starter kit of wheat and wood blocks (FEEDBACK 2026-09-14: the farms on either flank
// feed it, and secureStartingCrops is the backstop), and no stone, since the mountains are stone. Its
// scattered farmland, as percentages of its tiles at 100% wheat and wood.
constexpr int kHomeWheatShare = 4;
constexpr int kHomeWoodShare = 2;
// Deposits keep this many steps from every trail, so no field grows across a trail's mouth.
constexpr int kTrailClearance = 6;
// A sand road vertex keeps this many steps from any water.
constexpr int kRoadSeaGap = 5;
// The most the colonies' walks to the plateau may differ.
constexpr int kWalkSpread = 12;
// The farms: the neck joining a farm to its home; the least share of a farm's crop land its colony must
// be able to walk to; how far apart, along a farm's rows, the sand bridges across its water rows stand;
// the land a farm keeps between its water rows and its edge (a wall or a beach, and the sand cap), and
// the extra it keeps from any open sea (a beach and its sealed coast); and the smallest farm worth
// having, as a share of the home's area.
// FEEDBACK 2026-09-13, third play: "the farms on switchback still don't seem to expand fully into the
// available area ... get rid of whatever is causing the map to keep all of this inaccessible water and
// just ensure that the farms always grow to fill the available space", and "in order to make more space
// available for the farms on switchback, can we get rid of the water channels in between bases? similar
// to how we had to modify carousel?" Before this the fields kept three tiles of water from each other
// and from the mountains, and on a 256x128 map that gap, cut through fields grown into fingers, took two
// fifths of the open sea and the fields' opening most of the rest, so the farms held under half of it.
// Now the fields grow with no gap, every tile of sea is filled to its nearest field, and a single line
// of stone stands on every border between colonies (fillAndWall); with no coast beside a farm, its rim
// need only hold the cap and the wall, as Carousel's does.
constexpr double kNeckHalf = 8;
constexpr double kFarmReach = 0.95;
constexpr int kFarmBridgeSpacing = 16;
constexpr int kFarmRim = 3;
constexpr int kFarmSeaRim = 3;
constexpr double kMinimumFarmShare = 0.5;
// Sea this close to the plateau's ground becomes rock before the farms fill the rest: the channels
// between neighbouring mountains used to be sea with sealed coasts, reaching from the outside right to
// the plateau's edge, and a fill would carry the farms up them onto the plateau. With the mountains'
// inner ends joined round it, no farm comes nearer the plateau than a level-3 tower's range, so the
// plateau is still won only by the trails (its towers cover their last legs, nothing outside shoots in).
constexpr int kPlateauGuard = kTowerRange[2] + 1;
// A farm is a wheat farm: wheat on this share of its crop rows at 100, and a small woodlot of this
// share along one row.
constexpr int kFarmWheatShare = 45;
constexpr int kFarmWoodShare = 3;
// Open 2x2 pads beside every colony's `tower-count` towers, and the spacing between sites.
constexpr int kTowerPads = 4;
constexpr int kTowerSpacing = 4;
// Tiles either side of a trail's centre line kept free of towers, the walkway attackers and workers use.
constexpr int kWalkway = 1;
// A tower hugs a wall: rock within this many tiles of its footprint towards the middle of the map.
constexpr int kWallHug = 3;
// The level of tower (0, 1 or 2) that must reach a trail's first leg from its home and its last leg
// from the plateau: level 1 shoots 7 tiles.
constexpr int kCoverTower = 1;
// THE GROUND (revision 7). Every home has two quarry faces of this many stone at the mountain's foot,
// seeded this share of the home's radius in from its centre towards the plateau and this share of
// it to either side: the mountains were the colonies' stone when they were built of it. The sea is
// one plain water: no deep water.
constexpr int kQuarryFace = 12;
constexpr double kQuarryIn = 0.7, kQuarryAcross = 0.6;
// Every starting tower also has a face of this much stone at the foot of its wall, seeded within this
// many tiles of it (plantTowerStone): towers stand up the trail, a long walk from the home's faces.
constexpr int kTowerStone = 6;
constexpr int kTowerStoneReach = 4;
// A home's paved square reaches this far round its swarm, and its walls keep a grass verge this many
// vertices wide, where its quarry faces and towers stand (barren ground holds no stone, and a tile
// mixing grass and barren corners holds no building).
constexpr double kCore = 7;
constexpr int kVerge = 4;

struct Geometry
{
	int teams = 0, half = 0, legs = 0;
	double wedge = 0, outer = 0;
	double trailHalf = 0, narrowestHalf = 0, legWall = 0, pitch = 0, span = 0, blockHalf = 0;
	double plateauR = 0, plateauPondR = 0;
	double innerLeg = 0, outerLeg = 0, blockOut = 0; // along the axis from the centre
	double homeR = 0, homeReach = 0, homeRadius = 0;
	bool roads = true;
	std::string failure;
};

// The legs share the ground between the plateau's edge and the home's (`homeEdge` along the axis): every
// wall between two legs, and between the end legs and the plateau and the home, is exactly the control's
// thickness, as many legs fit as leave each trail at least its narrowest width, and the trails widen to
// use up the rest. Walls stay thin, so a tower on one leg reaches across to the next.
void layLegs(Geometry &g, double homeEdge)
{
	// The walls between legs are the control's thickness; the walls at the trail's two ends stay at
	// the thinnest, so a tower at home still reaches the first leg and one on the plateau the last.
	const double narrowest = g.narrowestHalf;
	const double depth = homeEdge - g.plateauR, end = kMinimumWall + 1;
	// With L legs of half width h: depth = 2 (h + end) + (L - 1) (2 h + wall), so h = (depth - 2 end -
	// (L - 1) wall) / (2 L).
	const auto legsFor = [&](double wall)
	{ return std::max(0, int(std::floor((depth - 2 * end + wall) / (2 * narrowest + wall)))); };
	const double wall = g.legWall;
	g.legs = legsFor(wall);
	g.trailHalf = g.legs > 0 ? (depth - 2 * end - (g.legs - 1) * wall) / (2 * g.legs) : narrowest;
	g.pitch = 2 * g.trailHalf + wall;
	g.innerLeg = g.plateauR + end + g.trailHalf;
	g.outerLeg = homeEdge - end - g.trailHalf;
	g.blockHalf = g.span + g.trailHalf + kSideWall;
}

// The geometry with the leg walls `thinner` tiles thinner than asked (never below the thinnest).
Geometry geometryWith(const GenerationRequest &r, int thinner)
{
	const SwitchbacksOptions o(r);
	Geometry g;
	g.teams = std::max(1, r.nbTeams);
	g.half = std::min(1 << r.wDec, 1 << r.hDec) / 2;
	g.wedge = 2 * kPi / g.teams;
	g.outer = g.half - std::max<double>(kRimMinimum, kRimShare * g.half);
	// The trail and wall controls are widths on a 256-tile map; a smaller map narrows both with the
	// square root of its size, down to a trail still wide enough for its road and a wall two tiles
	// thick, so a 128-tile map still fits a zigzag.
	const double narrow = std::clamp(std::sqrt(g.half / 128.0), kMinimumScale, 1.0);
	const int trailWidth =
		std::max(kMinimumTrail, 2 * int(std::lround((o.trailWidth * narrow - 1) / 2)) + 1);
	g.trailHalf = trailWidth / 2.0;
	g.narrowestHalf = g.trailHalf;
	g.legWall = std::max(kMinimumWall, int(std::lround(o.legWall * narrow)) - thinner);
	g.span = std::max(4.0 * g.trailHalf, kSpanShare * g.half);
	g.blockHalf = g.span + g.trailHalf + kSideWall;
	// The plateau is a share of the half side, but on a crowded ring it grows until the mountains
	// fit round it with water between them at their innermost legs.
	const double halfAngle = std::min(g.wedge / 2, 1.5);
	g.plateauR =
		std::max(g.half * o.plateauSize / 100.0,
				 (g.blockHalf + kPieceGap) / std::tan(halfAngle) - (g.trailHalf + g.legWall + 1));
	g.plateauPondR = std::max(kHomeSmallestPond, kPlateauPondShare * g.plateauR);
	// Homes stand on the rim, as big as their share of the ring allows. The mountain fills the ground
	// between the plateau and the homes with as many legs as fit a pitch apart, the innermost a wall's
	// thickness of stone from the plateau and the outermost the same from the home, so a bigger map
	// gets a longer trail rather than a sea between mountain and home.
	const double ringShare = kHomeArcShare * g.wedge;
	// ...and never so big that the mountain between it and the plateau has no room for two legs.
	const double end = g.trailHalf + g.legWall + 1;
	// However its rough outline falls, a home reaches in no further than its wobbled reach.
	const double mountain = (g.outer - g.plateauR - 2 * end - (2 * g.trailHalf + g.legWall)) / 2;
	const double reach =
		std::min({std::max(kMinimumHome, kHomeShare * g.half) * (1 + kHomeRoughness),
				  ringShare * g.outer / (1 + ringShare), mountain});
	g.homeReach = reach * o.homeSize / 100.0;
	g.homeR = g.homeReach / (1 + kHomeRoughness);
	g.homeRadius = g.outer - g.homeReach;
	layLegs(g, g.homeRadius - g.homeR);
	g.blockOut = g.homeRadius;
	g.roads = o.sandRoads;
	if (!homeHasRoom(g.homeR))
		g.failure = "Too many colonies for this map: the homes are too small.";
	else if (g.legs < kMinimumLegs)
		g.failure = "No room for a trail on this map: use a bigger map, a smaller plateau or a "
					"narrower trail.";
	else if (g.plateauR - g.plateauPondR < kPlateauPondShore + 3)
		g.failure = "The plateau is too small for its pond on this map.";
	// Measured at the trail's narrowest width, as the plateau was sized: trails widened to use up a
	// mountain's depth are trimmed to their wedges near the plateau, and the validator checks the rest.
	else if (g.innerLeg * std::tan(std::min(g.wedge / 2, 1.5)) <
			 g.span + g.narrowestHalf + kSideWall + kPieceGap)
		g.failure =
			"Too many colonies for this map: the mountains crowd each other at the plateau.";
	return g;
}

// The leg walls are as thick as asked where the map has room (4 by default, so the rock reads as a
// wall); a crowded map thins them a tile at a time down to the thinnest before it gives up.
Geometry geometryFor(const GenerationRequest &r)
{
	for (int thinner = 0;; ++thinner)
	{
		Geometry g = geometryWith(r, thinner);
		if (g.failure.empty() || g.legWall <= kMinimumWall)
			return g;
	}
}

struct Layout
{
	Torus t{1, 1};
	Geometry g;
	double phase = 0, cx = 0, cy = 0;
	int climate = 0;
	std::vector<int> homeOf, blockOf, trailOf,
		legOf; // legOf: which leg (0 first) a trail tile is on
	std::vector<int> farmOf, farmColony;
	std::vector<Farm> farms;
	std::vector<unsigned char> farmSand; // all the farms' sand: plot rings, bridges and caps
	std::vector<unsigned char> plateau, land, pond, stone, road, roadTile;
	std::vector<unsigned char> wall; // the stone lines on the borders between colonies' ground
	std::vector<double> axis;
	std::vector<AxisFrame>
		frames; // every colony's frame: along its axis from the centre, and across
	std::vector<std::vector<StrokePoint>> trails; // every colony's trail as drawn
	std::vector<ShapePoint> homes, kitCentre,
		summit; // kitCentre: stampRoundHome's; summit: where each trail reaches the plateau
	std::string failure;
};

Layout design(const GenerationRequest &request, GenerationContext &context)
{
	const SwitchbacksOptions o(request);
	Layout L;
	L.t = Torus(1 << request.wDec, 1 << request.hDec);
	const Torus &t = L.t;
	const int n = t.size();
	L.g = geometryFor(request);
	const Geometry &g = L.g;
	if (!g.failure.empty())
	{
		L.failure = g.failure;
		return L;
	}
	const int teams = g.teams;
	L.cx = t.w / 2;
	L.cy = t.h / 2;
	L.phase = context.bounded("switchbacks-phase", 3600) / 3600.0 * 2 * kPi;
	L.climate = drawClimate(context, "switchbacks-climate");
	context.telemetry.choice("switchbacks.climate", kClimateLooks[L.climate].name);
	L.homeOf.assign(n, -1);
	L.blockOf.assign(n, -1);
	L.trailOf.assign(n, -1);
	L.legOf.assign(n, -1);
	L.plateau.assign(n, 0);
	L.land.assign(n, 0);
	L.pond.assign(n, 0);
	L.stone.assign(n, 0);
	L.road.assign(n, 0);
	L.roadTile.assign(n, 0);
	for (int k = 0; k < teams; ++k)
	{
		L.axis.push_back(L.phase + g.wedge * k);
		L.frames.push_back({L.cx, L.cy, L.axis.back()});
	}

	const RadialShape homeShape(g.homeR, kHomeRoughness, context, "switchbacks-home");
	// The home's outline is rough, so its inner edge is where the outline facing the plateau says:
	// the legs are laid out from there, the same for every colony.
	layLegs(L.g, g.homeRadius - homeShape.radiusAt(kPi));
	if (L.g.legs < kMinimumLegs)
	{
		L.failure = "No room for a trail on this map: use a bigger map, a smaller plateau or a "
					"narrower trail.";
		return L;
	}
	const RadialShape pondShape(homePondRadius(g.homeR), 0.2, context, "switchbacks-pond");
	const RadialShape plateauShape(g.plateauR, 0.0001, context, "switchbacks-plateau");
	const RadialShape plateauPondShape(g.plateauPondR, 0.0001, context, "switchbacks-plateau-pond");

	// The mountains: a straight block along each axis from inside the plateau to inside the home. The
	// plateau is round and the block square, so the block starts where the plateau's edge meets the
	// block's sides, and no strip of sea is left at its corners.
	const double blockIn =
		std::sqrt(std::max(0.0, g.plateauR * g.plateauR - g.blockHalf * g.blockHalf)) - 2;
	const WedgeFrame wedges(t, L.phase - g.wedge / 2, teams);
	const double halfAngle = std::min(g.wedge / 2, 1.5);
	for (int i = 0; i < n; ++i)
	{
		const WedgeFrame::Cell cell = wedges.cell(t.remainderX(i), i / t.w);
		const ShapePoint p = L.frames[cell.k].project(cell.dx, cell.dy);
		// Near the plateau, where the wedges narrow, a mountain keeps half the gap between mountains
		// from its wedge's edge, so neighbours never touch.
		const double room = p.x * std::tan(halfAngle) - (kPieceGap + 1) / (2 * std::cos(halfAngle));
		if (p.x >= blockIn && p.x <= g.homeRadius && std::abs(p.y) <= std::min(g.blockHalf, room))
			L.blockOf[i] = cell.k;
	}

	for (int k = 0; k < teams; ++k)
	{
		// The trail (zigzagPath): out of the home down one side of the mountain, then leg after leg
		// across it from the outermost in, turning down the sides, and up onto the plateau.
		const double top = g.plateauR - g.trailHalf - 2;
		Zigzag trail = zigzagPath(L.frames[k], g.homeRadius - 0.3 * g.homeR, g.outerLeg, g.pitch,
								  g.legs, g.span, top, g.trailHalf);
		// The trail leaves from the home's middle, so it reaches the home however small the home is
		// beside the mountain's side.
		const ShapePoint middle = L.frames[k].at(g.homeRadius, 0);
		trail.path.insert(trail.path.begin(), {middle.x, middle.y, g.trailHalf});
		L.summit.push_back(L.frames[k].at(top, trail.finishAcross));
		std::vector<unsigned char> mask(n, 0);
		strokePath(mask, t, trail.path);
		for (int i = 0; i < n; ++i)
			if (mask[i])
				L.trailOf[i] = k;
		for (size_t j = 0; j < trail.legs.size(); ++j)
		{
			std::vector<unsigned char> leg(n, 0);
			strokePath(leg, t, trail.legs[j]);
			for (int i = 0; i < n; ++i)
				if (leg[i])
					L.legOf[i] = int(j);
		}
		if (g.roads)
			tracePath(L.road, t, trail.path);
		L.trails.push_back(trail.path);
		L.homes.push_back(polarPoint(L.cx, L.cy, g.homeRadius, L.axis[k]));
	}
	for (int k = 0; k < teams; ++k)
		// No pond in a home: its farms are its water, on every size of map.
		L.kitCentre.push_back(stampRoundHome(t, L.homes[k], L.axis[k], homeShape, g.homeR, 0,
											 &pondShape, L.pond, [&](int i) { L.homeOf[i] = k; }));
	fillShape(L.plateau, t, L.cx, L.cy, plateauShape);
	fillShape(L.pond, t, L.cx, L.cy, plateauPondShape);
	for (int i = 0; i < n; ++i)
	{
		const bool open = L.homeOf[i] >= 0 || L.plateau[i];
		if (open)
		{
			L.trailOf[i] = -1;
			L.legOf[i] = -1;
		}
		L.land[i] = open || L.blockOf[i] >= 0 || L.trailOf[i] >= 0;
		L.stone[i] = !open && L.blockOf[i] >= 0 && L.trailOf[i] < 0;
		if (L.trailOf[i] < 0)
			L.road[i] = 0;
	}

	// The mountains must keep their gap from each other and from every home but their own, beyond
	// their innermost legs; inside those the climbs come together at the plateau, and the validator
	// checks that no climb meets another's trail.
	for (int k = 0; k < teams && teams > 1; ++k)
	{
		std::vector<unsigned char> mine(n, 0);
		for (int i = 0; i < n; ++i)
			mine[i] = L.blockOf[i] == k || L.homeOf[i] == k || L.trailOf[i] == k;
		const std::vector<int> steps = stepsFrom(t, mine);
		for (int i = 0; i < n; ++i)
		{
			const int other = L.blockOf[i] >= 0   ? L.blockOf[i]
							  : L.trailOf[i] >= 0 ? L.trailOf[i]
												  : L.homeOf[i];
			// Chebyshev steps: two tiles between is the least the gap allows.
			if (other >= 0 && other != k && !L.plateau[i] && steps[i] < kPieceGap - 1 &&
				std::hypot(t.offsetX(int(L.cx), t.remainderX(i)), t.offsetY(int(L.cy), i / t.w)) >
					g.innerLeg + g.trailHalf)
			{
				L.failure = "Too many colonies for this map: the mountains crowd each other.";
				return L;
			}
		}
	}
	L.farmOf.assign(n, -1);
	L.farmSand.assign(n, 0);
	// THE FARMS (growFarmFields, then the fill and the walls). Every home reaches out sideways, across
	// its axis, to a field on either flank, and the fields share all the open sea between the mountains
	// and round the rim by equal yield, with no gap between them or from the mountains (a mountain's
	// face is rock). Then every tile of sea left over is filled to its nearest field, so the farms
	// always grow to fill the available space, and a single line of stone stands on every border between
	// one colony's ground and another's (labelBorders): nothing but stone parts two colonies, as on
	// Carousel (FEEDBACK 2026-09-13, third play; see kFarmRim). Farms on every size of map: they were
	// off below a half side of 100 (128 maps got two home ponds instead) because a farm squeezed between
	// the mountains kept losing a strip to its own coast walls (FEEDBACK 2026-09-13: "on 128x128 on
	// switchback, for some reason the farms lands are not generating"); with no coast beside a farm,
	// that cannot happen.
	// The plateau's guard (kPlateauGuard): the sea between the mountains' inner ends becomes rock.
	const std::vector<int> fromPlateau = stepsFrom(t, L.plateau);
	for (int i = 0; i < n; ++i)
		if (!L.land[i] && fromPlateau[i] >= 0 && fromPlateau[i] <= kPlateauGuard)
		{
			L.stone[i] = 1;
			L.land[i] = 1;
		}
	std::vector<ShapePoint> seeds, anchors;
	for (int k = 0; k < teams; ++k)
		for (const double side : {-1.0, 1.0})
		{
			seeds.push_back(L.frames[k].at(g.homeRadius, side * (g.homeReach + 2)));
			anchors.push_back(L.homes[k]);
		}
	const std::vector<unsigned char> everywhere(n, 1);
	const FarmPlot plot;
	// Rows run across every colony's axis; fields whose rows fall on the diagonal get more ground, so
	// every farm yields alike (farmYield).
	std::vector<int> owners;
	std::vector<double> angles;
	for (size_t f = 0; f < seeds.size(); ++f)
	{
		owners.push_back(int(f) / 2);
		angles.push_back(L.axis[f / 2] + kPi / 2);
	}
	std::vector<int> fields = growFarmFields(t, L.land, L.homeOf, everywhere, seeds, owners,
											 anchors, 0, kNeckHalf, angles);
	// Every field must have grown to a worthwhile size on its own before the fill tops it up.
	const double homeArea = kPi * g.homeR * g.homeR;
	for (int f = 0; f < 2 * teams; ++f)
	{
		const auto fieldTiles = std::count(fields.begin(), fields.end(), f);
		if (fieldTiles < kMinimumFarmShare * homeArea)
		{
			context.telemetry.measure("switchbacks.farm.tiles", fieldTiles, f);
			context.telemetry.measure("switchbacks.farm.minimum-tiles",
									  kMinimumFarmShare * homeArea, f);
			L.failure =
				"Too many colonies for this map: there is no room for every colony's farms.";
			return L;
		}
	}
	// The fill: every tile of sea becomes part of the nearest field, however far (the reach is the whole
	// map), so no water is left but the farms' own rows and the plateau's pond. Homes take no part, so
	// the ground behind a home becomes rows too, not more home. A field's opening (growFarmFields) can
	// have cut a finger off it; the fill hands the finger back to whichever field is nearest, which
	// leaves a stub rather than a waist for the walls to close.
	std::vector<unsigned char> sea(n, 0);
	for (int i = 0; i < n; ++i)
		sea[i] = !L.land[i] && fields[i] < 0;
	fillToNearest(t, fields, sea, t.w + t.h);
	// The sides: a colony's home and both its fields are one side, and the plateau the highest of all,
	// so should any farm reach it (the guard's rock keeps them off) the wall stands on the plateau's
	// edge; the mountains and trails are none, since their rock parts them from everything (a trail
	// meets its home through the home's own ground, so no wall stands in the door). The wall stands on
	// the higher side.
	std::vector<int> side(n, -1);
	for (int i = 0; i < n; ++i)
		side[i] = L.homeOf[i] >= 0 ? L.homeOf[i]
				  : fields[i] >= 0 ? owners[fields[i]]
				  : L.plateau[i]   ? teams
								   : -1;
	L.wall = labelBorders(t, side);
	for (int i = 0; i < n; ++i)
		if (fields[i] >= 0 && L.homeOf[i] < 0)
		{
			L.farmOf[i] = owners[fields[i]];
			L.land[i] = 1;
		}
	// The rows over every field inside its walls (layFarm), across the axis at the widths that yield
	// most (bestFarmRows), with sand caps, bridges and a building plot; kFarmSeaRim more from any sea
	// the fill could not reach.
	std::vector<unsigned char> openSea(n, 0);
	for (int i = 0; i < n; ++i)
		openSea[i] = !L.land[i];
	const std::vector<int> fromSea = stepsFrom(t, openSea);
	for (int f = 0; f < 2 * teams; ++f)
	{
		const int k = f / 2;
		std::vector<unsigned char> region(n, 0);
		for (int i = 0; i < n; ++i)
			region[i] = fields[i] == f && L.homeOf[i] < 0 && !L.wall[i] &&
						(fromSea[i] < 0 || fromSea[i] > kFarmSeaRim);
		const double across = L.axis[k] + kPi / 2;
		TerrainSketch rows(n, GRASS);
		L.farms.push_back(layFarm(rows, t, region, across, seeds[f], kFarmRim, bestFarmRows(across),
								  o.farmPlots ? &plot : nullptr,
								  {kFarmBridgeSpacing, o.waterCrossings, o.cropCrossings}));
		L.farmColony.push_back(k);
		for (int i = 0; i < n; ++i)
			if (region[i])
			{
				if (L.farms.back().water[i])
					L.pond[i] = 1;
				if (L.farms.back().sand[i])
					L.farmSand[i] = 1;
			}
	}
	// A road keeps well inside the land, so its sand never meets a beach.
	std::vector<unsigned char> water(n, 0);
	for (int i = 0; i < n; ++i)
		water[i] = !L.land[i] || L.pond[i];
	keepRoadInland(L.road, t, water, kRoadSeaGap);
	// ...and no road vertex touches a wall tile, since stone stands only on pure grass.
	for (int i = 0; i < n; ++i)
		for (int dy = -1; dy <= 0 && L.road[i]; ++dy)
			for (int dx = -1; dx <= 0; ++dx)
				if (L.wall[t.at(t.remainderX(i) + dx, i / t.w + dy)])
					L.road[i] = 0;
	L.roadTile = roadTiles(t, L.road);
	context.telemetry.measure("switchbacks.trail.legs", g.legs);
	context.telemetry.measure("switchbacks.trail.half-width-fitted", g.trailHalf);
	context.telemetry.measure("switchbacks.wall.width-fitted", g.legWall);
	context.telemetry.measure("switchbacks.home.radius-fitted", g.homeR);
	context.telemetry.measure("switchbacks.plateau.radius-fitted", g.plateauR);
	if (context.telemetry.enabled())
	{
		for (size_t f = 0; f < L.farms.size(); ++f)
		{
			const Farm &farm = L.farms[f];
			context.telemetry.measure("switchbacks.farm.water-rows", farm.rows, int(f));
			context.telemetry.measure("switchbacks.farm.plot-present", farm.plotX >= 0, int(f));
			if (o.farmPlots && farm.plotX < 0)
				context.telemetry.fallback("switchbacks.farm.plot-omitted",
										   "The fitted farm has no room for a building plot.",
										   int(f));
		}
	}
	context.telemetry.measure("switchbacks.farms.actual", L.farms.size());
	return L;
}

// THE GROUND, as the finished world must hold it: a pure function of the design, so validateWorld
// rebuilds it and compares every vertex. Revision 7 draws the mountains from the terrain catalogue
// (TerrainGroup.h) where earlier revisions were stone:
//  - the core of every mountain, the walls between its legs and at both ends of its trail, is rock
//    towers shoot over (Ridges), banded leg by leg in the climate's two rocks, so the trail stays the
//    firing line it was;
//  - the mountain's flanks, the plateau's guard and every border between colonies are cliffs
//    (Obstacles), which no tower shoots through, and any coast of open sea is sealed in cliffs with no
//    beach;
//  - the trail is paved (Paths) with the sand road down its middle, so no building closes it and the
//    climb is quicker; walls lean away from open ground (wallVertices), so no trail, home or farm
//    loses a tile to them.
// The climate (Climates.h) paints the looks last.
TerrainSketch sketchTerrain(const Layout &L)
{
	const Torus &t = L.t;
	const Geometry &g = L.g;
	const int n = t.size();
	TerrainSketch terrain(n, WATER);
	std::vector<unsigned char> trail(n, 0), open(n, 0), paved(n, 0), none(n, 0);
	for (int i = 0; i < n; ++i)
	{
		if (L.land[i])
			terrain[i] = GRASS;
		if (L.pond[i])
			// The plateau's pond is a lava pool in the volcanic climate.
			terrain[i] = L.plateau[i] && L.climate == kVolcanicClimate ? LAVA : WATER;
		trail[i] = L.trailOf[i] >= 0 && !L.stone[i] && !L.wall[i];
		open[i] = L.land[i] && !L.stone[i] && !L.wall[i];
	}
	// The farms' crossings are road and their caps and plot rings barren ground (dressFarmSand).
	for (const Farm &farm : L.farms)
		dressFarmSand(terrain, farm);
	// The trail is paved from wall to wall.
	paveTiles(terrain, t, trail, none, paved);
	// The mountain's core - across no further from its axis than the outermost legs reach - is rock
	// towers shoot over; the rest of the rock and every border wall is cliff.
	const WedgeFrame wedges(t, L.phase - g.wedge / 2, g.teams);
	std::vector<unsigned char> ridge(n, 0), cliff(n, 0), band(n, 0);
	for (int i = 0; i < n; ++i)
	{
		if (!L.stone[i] && !L.wall[i])
			continue;
		const WedgeFrame::Cell cell = wedges.cell(t.remainderX(i), i / t.w);
		const ShapePoint p = L.frames[cell.k].project(cell.dx, cell.dy);
		const bool core = L.blockOf[i] >= 0 && std::abs(p.y) <= g.span + g.trailHalf + 0.5;
		(L.stone[i] && core ? ridge : cliff)[i] = 1;
		band[i] = int(std::floor((p.x - g.innerLeg) / std::max(1.0, g.pitch))) % 2 != 0;
	}
	const std::vector<unsigned char> cliffs = wallVertices(t, cliff, &open),
									 ridges = wallVertices(t, ridge, &open);
	for (int i = 0; i < n; ++i)
		if (terrain[i] != WATER && (cliffs[i] || ridges[i]))
			terrain[i] = ridges[i] ? RIDGE_ROCK : CLIFFS;
	// The core at least three vertices thick, so its rock draws peaks; never into the trail or a
	// farm. A new rock vertex takes the band of the rock beside it.
	{
		const TerrainSketch before(terrain);
		thickenRidges(terrain, t,
					  [&](int i) { return terrain[i] == GRASS && L.farmOf[i] < 0 && !cornerOf(t, trail, i); });
		for (int i = 0; i < n; ++i)
			if (terrain[i] == RIDGE_ROCK && before[i] != RIDGE_ROCK)
				for (int d = 0; d < 9; ++d)
				{
					const int j = t.at(t.remainderX(i) + d % 3 - 1, i / t.w + d / 3 - 1);
					if (before[j] == RIDGE_ROCK)
					{
						band[i] = band[j];
						break;
					}
				}
	}
	// Every cliff at least three vertices thick too, so the border walls between colonies draw as
	// one continuous mass: a wall two vertices across, above all a diagonal one, has no tile with four
	// cliff corners and draws as a string of separate blobs. It grows into grass and barren ground,
	// a farm's edge and cap ring included, never into the trail, a farm's crossings or water rows.
	thickenRidges(
		terrain, t,
		[&](int i) { return (terrain[i] == GRASS || terrain[i] == DIRT) && !cornerOf(t, trail, i); },
		nullptr, CLIFFS);
	cliffCoast(
		terrain, t,
		[&](int i) { return L.land[i] && !L.pond[i] && terrain[i] != WATER && !cornerOf(t, trail, i); },
		[&](int i) { return terrain[i] == WATER && !L.land[i]; }, 2);
	// Every home is barren ground, its food growing on its farms, with a paved square round its swarm
	// and a grass verge at the foot of its walls where its quarry stands.
	barrenBase(
		terrain, t, [&](int i) { return L.homeOf[i] >= 0 && !L.wall[i] && !L.stone[i]; }, nullptr,
		kVerge);
	// The paved square keeps off that verge, so a tower's stone always finds grass at the wall's foot.
	std::vector<unsigned char> rock(n, 0);
	for (int i = 0; i < n; ++i)
		rock[i] = terrain[i] == CLIFFS || terrain[i] == RIDGE_ROCK;
	const std::vector<int> fromRock = stepsFrom(t, rock);
	for (int k = 0; k < g.teams; ++k)
	{
		const MapGeneratorPoint swarm = homeSwarmSite(L.homes[k], L.axis[k], g.homeR);
		paveCore(terrain, t, swarm.x + 2, swarm.y + 2, kCore,
				 [&](int i) { return L.homeOf[i] == k && (fromRock[i] < 0 || fromRock[i] > kVerge); });
	}
	LookRoles roles;
	roles.tended = [&](int i) { return L.homeOf[i] >= 0; };
	roles.farm = [&](int i) { return L.farmOf[i] >= 0; };
	roles.path = [&](int) { return PathLook::Road; };
	roles.rockAccent = [&](int i) { return band[i] != 0; };
	paintClimate(terrain, t, kClimateLooks[L.climate], roles);
	return terrain;
}

// The tiles a terrain wall blocks: no unit walks or swims them.
std::vector<unsigned char> blockedTiles(const GenerationMap &map, const Torus &t)
{
	std::vector<unsigned char> blocked(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
	{
		const TerrainProperties &p = map.terrainPropertiesAt(t.remainderX(i), i / t.w);
		blocked[i] = !p.walkable && !p.swimmable;
	}
	return blocked;
}

std::vector<int> stepsFromWalkway(const Layout &L);

void furnish(GenerationMap &map, const Layout &L, GenerationContext &context,
			 const SwitchbacksOptions &o, const TowerPlan &towers, const std::vector<unsigned char> &pads)
{
	const Torus &t = L.t;
	const Geometry &g = L.g;
	const int n = t.size();
	const std::vector<unsigned char> reserved = swarmSurroundings(t, context);
	const Fertility::Field fertility = Fertility::forMap(map, false);
	const WedgeFrame wedges(t, L.phase - g.wedge / 2, g.teams);
	const WedgeField patch{wedges,
						   PeriodicNoise(t.w, t.h, 12, context.stream("switchbacks-patch"))};
	const WedgeField split{wedges, PeriodicNoise(t.w, t.h, 6, context.stream("switchbacks-split"))};
	std::vector<unsigned char> trails(n, 0);
	for (int i = 0; i < n; ++i)
		trails[i] = L.trailOf[i] >= 0;
	const std::vector<int> fromTrails = stepsFrom(t, trails);
	const auto free = [&](int i)
	{
		return !L.roadTile[i] && !reserved[i] && !pads[i] && fromTrails[i] > kTrailClearance &&
			   clearGround(map, t.remainderX(i), i / t.w);
	};
	// The towers' ammunition: on the colony's own trail or home, off the walkway, at the foot of the
	// wall each tower stands against.
	const std::vector<int> fromWalkway = stepsFromWalkway(L);
	int faceTiles = 0, towerTiles = 0, nicheTiles = 0;
	for (int k = 0; k < g.teams; ++k)
	{
		const auto eligible = [&](int i) { return L.homeOf[i] == k && free(i); };
		const auto nicheGround = [&](int i)
		{
			return (L.trailOf[i] == k || L.homeOf[i] == k) && !L.roadTile[i] && !reserved[i] && !pads[i] &&
				   (fromWalkway[i] < 0 || fromWalkway[i] > kWalkway);
		};
		const auto towerGround = [&](int i)
		{ return nicheGround(i) && clearGround(map, t.remainderX(i), i / t.w); };
		if (k < int(towers.towers.size()))
		{
			// The trail is paved and paving holds no stone: the wall's foot beside each tower is a
			// grass niche first.
			nicheTiles += openTowerNiches(map, t, towers.towers[k], kTowerStone, kTowerStoneReach,
										  kClimateLooks[L.climate].homeGrass, nicheGround,
										  [&](int i) { return pads[i] != 0; });
			towerTiles += plantTowerStone(map, t, towers.towers[k], kTowerStone, kTowerStoneReach, towerGround);
		}
		// The quarry faces first, at the mountain's foot on either side of the trail's mouth.
		const KitFrame frame{int(std::lround(L.homes[k].x)), int(std::lround(L.homes[k].y)), L.axis[k]};
		faceTiles += plantQuarryFaces(map, t,
									  {frame.at(-kQuarryIn * g.homeR, -kQuarryAcross * g.homeR, 10),
									   frame.at(-kQuarryIn * g.homeR, kQuarryAcross * g.homeR, 10)},
									  kQuarryFace, eligible);
		furnishGround(
			map, t, context, fertility, eligible, patch, split,
			[&](int area)
			{
				return GroundAmounts{int(scaledCount(area * kHomeWheatShare / 100, o.wheat)),
									 int(scaledCount(area * kHomeWoodShare / 100, o.wood)), 0,
									 int(scaledCount(1, o.fruit))};
			},
			"switchbacks-home-stone", "switchbacks-home-fruit");
	}
	context.telemetry.measure("switchbacks.quarry-faces.tiles", faceTiles);
	context.telemetry.measure("switchbacks.tower-stone.tiles", towerTiles);
	context.telemetry.measure("switchbacks.tower-niches.tiles", nicheTiles);
	// The plateau: only fruit, so nothing overgrows its groves - in every wedge the orchard's three groves
	// on the pond's shore, halfway between one trail's summit and the next.
	const auto plateauFree = [&](int i) { return L.plateau[i] && free(i); };
	if (scaledCount(1, o.fruit) > 0)
	{
		std::vector<double> between;
		for (int k = 0; k < g.teams; ++k)
			between.push_back(L.axis[k] + g.wedge / 2);
		plantOrchard(map, t, context, L.cx, L.cy, g.plateauPondR + 4, between, 5, 5, 1,
					 plateauFree);
	}
	// The farms: wheat along the water on every crop row and a small woodlot on one (plantFarm).
	for (size_t f = 0; f < L.farms.size(); ++f)
	{
		const Farm &farm = L.farms[f];
		int crops = 0;
		for (int i = 0; i < n; ++i)
			crops += farm.row[i] >= 0 && farm.row[i] % 2 == 0;
		const int k = L.farmColony[f];
		plantFarm(map, t, farm, int(scaledCount(crops * kFarmWheatShare / 100, o.wheat)),
				  int(scaledCount(crops * kFarmWoodShare / 100, o.wood)),
				  [&](int i) { return L.farmOf[i] == k && free(i); });
	}
}

// Steps from the trails' centre lines: the walkway is the centre line and kWalkway tiles either side,
// which no tower, pad or tower stone may take.
std::vector<int> stepsFromWalkway(const Layout &L)
{
	const Torus &t = L.t;
	std::vector<unsigned char> centre(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		centre[i] = L.road[i];
	if (!L.g.roads)
		for (int k = 0; k < L.g.teams; ++k)
			tracePath(centre, t, L.trails[k]);
	return stepsFrom(t, centre);
}

// The towers every colony starts with and the open pads beside them (chooseTowerSites), all built into
// its switchback: on the trail, against the inner side of each wall - the wall between the tower and the
// middle of the map - so each tower shoots across the stone at the next leg up, where attackers coming
// down from the plateau must pass. Sites keep clear of the walkway down the trail's middle and are chosen
// for how much of the colony's own trail they cover. With the control at 0 every site is an open pad.
TowerPlan planTowers(const GenerationMap &map, const Layout &L, const GenerationContext &context,
					 const SwitchbacksOptions &o, const std::vector<unsigned char> &stone)
{
	const Torus &t = L.t;
	const int n = t.size();
	const std::vector<int> fromCentre = stepsFromWalkway(L);
	const std::vector<unsigned char> reserved = swarmSurroundings(t, context);
	// Against a wall on the side towards the middle of the map: rock within a couple of tiles that way.
	const auto facesInwardWall = [&](int i)
	{
		const double dx = t.offsetX(t.remainderX(i), int(L.cx)), dy = t.offsetY(i / t.w, int(L.cy));
		const double d = std::max(1.0, std::hypot(dx, dy));
		for (int step = 1; step <= kWallHug; ++step)
			if (L.stone[t.at(int(std::lround(t.remainderX(i) + dx / d * step)),
							 int(std::lround(i / t.w + dy / d * step)))])
				return true;
		return false;
	};
	std::vector<int> owner(n, -1);
	std::vector<unsigned char> buildable(n, 0), target(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		owner[i] = L.homeOf[i] >= 0 ? L.homeOf[i] : L.farmOf[i] >= 0 ? L.farmOf[i] : L.trailOf[i];
		buildable[i] = L.trailOf[i] >= 0 && map.terrainPropertiesAt(x, y).buildable && !stone[i] && !L.roadTile[i] &&
					   !reserved[i] && (fromCentre[i] < 0 || fromCentre[i] > kWalkway) &&
					   !map.isResource(x, y) && facesInwardWall(i);
		target[i] = L.trailOf[i] >= 0 && map.terrainPropertiesAt(x, y).walkable && !stone[i];
	}
	TowerRequest request = startingTowerRequest(o.towers, o.towerCount, kTowerPads, kTowerSpacing);
	request.otherWeight = 0;
	request.ownWeight = 1;
	request.against = &stone;
	return chooseTowerSites(t, owner, buildable, target, swarmSurroundings(t, context, 0),
							L.g.teams, request);
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "switchbacks layout";
	const SwitchbacksOptions o(context.request);
	GenerationMap &map = game.map;
	const int teams = context.request.nbTeams;
	map.fillTerrain(WATER);
	for (int i = 0; i < teams; ++i)
		game.addTeam();
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	const Torus &t = L.t;
	const int n = t.size();

	context.stage = "switchbacks terrain";
	writeVertices(map, sketchTerrain(L));
	// The walls are terrain: the towers stand against them, and no repair below can clear one.
	const std::vector<unsigned char> stone = blockedTiles(map, t), none(n, 0);

	context.stage = "switchbacks colonies";
	const auto home = [&](int team)
	{
		std::vector<unsigned char> ground(n, 0);
		for (int i = 0; i < n; ++i)
			ground[i] =
				L.homeOf[i] == team && !stone[i] && !L.roadTile[i] && map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
		return ground;
	};
	const auto anchor = [&](int team)
	{ return homeSwarmSite(L.homes[team], L.axis[team], L.g.homeR); };
	if (!settleColonies(game, context, "switchbacks-starts", home, anchor))
		return false;

	context.stage = "switchbacks towers";
	TowerPlan towers = planTowers(map, L, context, o, stone);
	// No tower or pad may close a colony's trail to the plateau's heart; every colony keeps as many as the
	// fewest got, and a trail too narrow for any tower simply has none.
	std::vector<unsigned char> plateauHeart(n, 0);
	for (int i = 0; i < n; ++i)
		plateauHeart[i] = L.plateau[i] &&
						  std::hypot(t.offsetX(int(L.cx), t.remainderX(i)), t.offsetY(int(L.cy), i / t.w)) <
							  L.g.plateauPondR + 3;
	if (!settleStartingTowers(game, context, towers, o.towers, false, &plateauHeart))
		return false;
	const std::vector<unsigned char> pads = towerFootprints(t, towers);

	context.stage = "switchbacks resources";
	furnish(map, L, context, o, towers, pads);
	const WedgeFrame algaeWedges(t, L.phase - L.g.wedge / 2, L.g.teams);
	seedAlgae(map, context, t, "switchbacks-algae", o.algae, AlgaeBand::shallows(1, 4, 400),
			  &algaeWedges);
	secureStartingCrops(game, context, t, 24, 32, 0, &none);
	reopenCrampedStarts(game, context, {o.wheat, o.wood, o.stone, o.algae, o.fruit}, 24, 32, 0,
						&none);
	clearFarmPlots(map, t, L.farms);

	// Keep every trail open, clearing only deposits on it, from each home to the plateau's pond shore.
	context.stage = "switchbacks trails";
	const std::vector<std::vector<int>> workers = unitTilesByTeam(map, teams);
	std::vector<unsigned char> heart(n, 0);
	for (int i = 0; i < n; ++i)
		heart[i] = L.plateau[i] && map.terrainPropertiesAt(t.remainderX(i), i / t.w).walkable && !stone[i] &&
				   std::hypot(t.remainderX(i) - L.cx, i / t.w - L.cy) < L.g.plateauPondR + 3;
	for (int team = 0; team < teams; ++team)
		if (!workers[team].empty() && !openRoad(map, t, workers[team], heart, &none))
		{
			context.detail = "colony " + std::to_string(team) + " has no trail to the plateau";
			return false;
		}
	return true;
}

std::string validateRequest(const GenerationRequest &r)
{
	if (r.nbTeams < 2)
		return "Switchbacks need at least two colonies.";
	// The geometry's own reason stays in the candidate's diagnostics; the player sees one message
	// that says what to change.
	return geometryFor(r).failure.empty()
			   ? ""
			   : "The switchbacks do not fit this map; use a bigger map, a smaller plateau, "
				 "narrower trails or fewer colonies.";
}

// Checked on the finished world against the rebuilt design: every designed stone stands; every colony
// walks to colony 0; nothing landing from the sea gets inside; with the trails shut no home reaches the
// plateau or another home; with only each trail's middle leg shut, the same (the walls between the
// legs hold, so no leg can be skipped); a tower at home reaches the first leg and one on the plateau the
// last; and the colonies' walks to the plateau are even.
std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	const GenerationMap &map = game.map;
	if (const std::string mismatch = designMismatch(L, map, "switchbacks"); !mismatch.empty())
		return mismatch;
	const Torus &t = L.t;
	const Geometry &g = L.g;
	const int n = t.size(), teams = context.request.nbTeams;
	const auto where = [&](int i)
	{ return "(" + std::to_string(t.remainderX(i)) + ", " + std::to_string(i / t.w) + ")"; };
	// Every mountain, wall, coast and trail stands as designed, vertex for vertex, except the towers'
	// grass niches in the paving (openTowerNiches), which only ever replace paving on a trail.
	const TerrainSketch designed = sketchTerrain(L);
	const TerrainType niche = kClimateLooks[L.climate].homeGrass;
	for (int i = 0; i < n; ++i)
	{
		const TerrainType actual = map.vertexTerrainAt(t.remainderX(i), i / t.w);
		if (actual == designed[i])
			continue;
		const bool trailVertex = L.trailOf[i] >= 0 || L.trailOf[t.at(t.remainderX(i) - 1, i / t.w)] >= 0 ||
								 L.trailOf[t.at(t.remainderX(i), i / t.w - 1)] >= 0 ||
								 L.trailOf[t.at(t.remainderX(i) - 1, i / t.w - 1)] >= 0;
		if (actual != niche || !trailVertex || TERRAIN_TYPE_GROUPS[designed[i]].group != TerrainGroup::Paths)
			return "The ground at " + where(i) + " is not as designed.";
	}
	const ColonyWalk walk = walkFromFirstColony(map, teams, "the switchbacks", "");
	if (!walk.error.empty())
		return walk.error;

	const std::vector<unsigned char> open = walkableTiles(map);
	// Nothing in the sea can land: from every tile of open sea, swimming, no walkable land is reached.
	const std::vector<unsigned char> margin(n, 0);
	std::vector<int> sea;
	for (int i = 0; i < n; ++i)
		if (!L.land[i] && map.terrainPropertiesAt(t.remainderX(i), i / t.w).swimmable)
			sea.push_back(i);
	if (const int entry =
			leakWithShut(map, t, sea, margin, true,
						 [&](int i)
						 { return !L.land[i] || !map.terrainPropertiesAt(t.remainderX(i), i / t.w).walkable; });
		entry >= 0)
		return "Land at " + where(entry) + " can be reached from the sea.";

	std::vector<int> piece(n, -1);
	std::vector<unsigned char> trails(n, 0), middle(n, 0);
	for (int i = 0; i < n; ++i)
	{
		if (!margin[i])
			piece[i] = L.homeOf[i] >= 0   ? L.homeOf[i]
					   : L.farmOf[i] >= 0 ? L.farmOf[i]
					   : L.plateau[i]     ? teams
										  : -1;
		trails[i] = L.trailOf[i] >= 0;
		middle[i] = L.legOf[i] == g.legs / 2;
	}
	// Every farm is joined to its home: nearly all of its crop land, and all of its plot, is a walk from
	// its colony's workers.
	for (size_t f = 0; f < L.farms.size(); ++f)
		if (farmReachable(map, t, L.farms[f], walk.workers[L.farmColony[f]]) < kFarmReach)
			return "Colony " + std::to_string(L.farmColony[f]) +
				   " cannot walk into one of its farms.";
	if (const int leak = pieceLeak(map, t, piece, trails); leak >= 0)
		return "With the trails shut, " + where(leak) +
			   " can still be reached from another part of the map.";
	if (const int leak = pieceLeak(map, t, piece, middle); leak >= 0)
		return "With the middle legs shut, " + where(leak) +
			   " can still be reached: a wall between legs has a gap.";

	for (int k = 0; k < teams; ++k)
	{
		std::vector<unsigned char> homeGround(n, 0), plateauGround(n, 0), first(n, 0), last(n, 0);
		for (int i = 0; i < n; ++i)
		{
			const int x = t.remainderX(i), y = i / t.w;
			const bool buildable = map.terrainPropertiesAt(x, y).buildable && !map.isResource(x, y) && !L.roadTile[i];
			homeGround[i] = buildable && L.homeOf[i] == k;
			plateauGround[i] = buildable && L.plateau[i];
			first[i] = L.trailOf[i] == k && L.legOf[i] == 0;
			last[i] = L.trailOf[i] == k && L.legOf[i] == g.legs - 1;
		}
		if (towerReach(t, homeGround, first) > kTowerRange[kCoverTower])
			return "No tower at home " + std::to_string(k) + " reaches its trail's first leg.";
		if (towerReach(t, plateauGround, last) > kTowerRange[kCoverTower])
			return "No tower on the plateau reaches trail " + std::to_string(k) + "'s last leg.";
	}

	std::vector<int> targets;
	for (int k = 0; k < teams; ++k)
	{
		const int hx = int(std::lround(L.summit[k].x)), hy = int(std::lround(L.summit[k].y));
		const int seed = seedNear(t, hx, hy, 3, [&](int i) { return open[i] && !margin[i]; });
		targets.push_back(seed >= 0 ? seed : t.at(hx, hy));
	}
	const WalkSpread spread = walkSpread(map, t, walk.workers, targets);
	if (spread.unreached >= 0)
		return "Colony " + std::to_string(spread.unreached) + " cannot climb to the plateau.";
	if (spread.tooUneven(kWalkSpread))
		return "The colonies' walks to the plateau differ by " +
			   std::to_string(spread.longest - spread.shortest) + " steps.";
	return "";
}
} // namespace

SwitchbacksOptions::SwitchbacksOptions(const GenerationRequest &r)
	: trailWidth(r.option("trail-width")), legWall(r.option("leg-wall")),
	  plateauSize(r.option("plateau-size")), homeSize(r.option("home-size")),
	  towers(r.option("starting-towers")), towerCount(r.option("tower-count")),
	  sandRoads(r.option("sand-roads") != 0), farmPlots(r.option("farm-plots") != 0),
	  waterCrossings(r.option("water-crossings") != 0), cropCrossings(r.option("crop-crossings") != 0),
	  wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), algae(r.option("algae-amount")),
	  fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition switchbacksDefinition()
{
	return {
		"switchbacks",
		24,
		"Switchbacks",
		13, // 13: about 25 algae tiles a colony
		false,
		// The trail's width and the stone between its legs in tiles; the plateau's radius as a
		// share of the half side (the mountains fill the rest with as many legs as fit); each home's
		// radius as a percentage of the standard.
		// Wider trails can meet across a bend and bypass the intended mountain walls.
		{GeneratorControl{"trail-width", "Trail width", 5, 9, 2, 7, ControlGroup::Terrain}
			 .withSearchRange(7, 7),
		 // 4 by default since revision 7: a 2-tile wall of rock spires was too thin to show its
		 // spires, so the switchback did not read as a wall at all (maintainer review, 2026-11-07).
		 GeneratorControl{"leg-wall", "Wall between legs", 2, 6, 1, 4, ControlGroup::Terrain}
			 .withSearchRange(4, 5),
		 GeneratorControl{"plateau-size", "Plateau size", 14, 34, 2, 22, ControlGroup::Layout}
			 .withSearchRange(22, 28),
		 GeneratorControl{"home-size", "Home size", 60, 160, 10, 100, ControlGroup::Layout}
			 .withSearchRange(100, 120),
		 // The towers every colony starts with, all against its walls: their level (0 for none, just
		 // open pads; level 1 by default since 2026-09-14, so players upgrade their own towers) and
		 // how many.
		 GeneratorControl{"starting-towers", "Starting tower level", 0, 3, 1, 1,
						  ControlGroup::Layout}
			 .withSearchRange(0, 1),
		 GeneratorControl{"tower-count", "Towers per colony", 0, 12, 1, 3, ControlGroup::Layout}
			 .withSearchRange(2, 4),
		 // Off, the trails are grass from wall to wall.
		 // Search keeps roads open as adjacent crops and trees regrow.
		 GeneratorControl::toggle("sand-roads", "Sand roads", true, ControlGroup::Layout)
			 .withSearchValues({1}),
		 // On, every farm has a 10x4 clearing of grass ringed with sand in its middle, for a
		 // swarm or an inn.
		 GeneratorControl::toggle("farm-plots", "Farm building plots", true, ControlGroup::Layout)
			 .withSearchValues({1}),
		 // The farm rows' sand bridges over the water and lanes through the crops (FarmBridges),
		 // both on by default so workers cross the rows rather than walking round them.
		 waterCrossingsControl(), cropCrossingsControl(),
		 // Every home's scattered fields and grove, the farms' wheat and woodlots, the plateau's
		 // orchard, and the algae; the homes' quarry faces and the towers are unscaled.
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		validateRequest,
		validateWorld,
		{"terrain:arena", "style:siege", "style:fortified", "water:moderate", "land:connected",
		 "access:chokepoints", "homes:walled", "center:prize", "fruit:home", "fruit:central",
		 "vegetation:lush", "economy:rich-wheat", "layout:radial", "feature:mountains",
		 "feature:orchard", "feature:farmland", "feature:stone-walls", "feature:roads",
		 "fairness:repeated-wedge"}};
}
