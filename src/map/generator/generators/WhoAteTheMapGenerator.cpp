// SPDX-License-Identifier: GPL-3.0-or-later
#include "WhoAteTheMapGenerator.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Climates.h"
#include "Geometry.h"
#include "Grid.h"
#include "HeightFieldLooks.h"
#include "Growth.h"
#include "Homes.h"
#include "Landmass.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Points.h"
#include "Resources.h"
#include "Roads.h"
#include "Room.h"
#include "Sketch.h"
#include "StartQuality.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <vector>
using namespace MapGeneration;

// The map is a snack, chewed by a very large eater. The mouth is one cut with individual rounded
// tooth impressions along its back, not independent round bays. This is deliberately asymmetric
// novelty geography: at the highest appetite bites can divide the snack and colonies must build
// their own pools.
//
// A map is one of four flavours: an outline, a climate and one centrepiece that changes play.
//   Biscuit      scalloped round     arid       rings of docking holes (ponds) and chocolate chips
//                                               (rock knobs with stone at the foot)
//   Lava cake    fluted round        volcanic   a molten centre: walk round it, fly over at a price
//   Frosted bun  plump round         polar      dripping icing: a slow ice shortcut that wears units
//   Mint slice   rounded square      temperate  a band of fertile filling, the best farmland
// Bitten edges are torn cliffs, built out into the bite so they cost no farmland, with rubble
// landings where the teeth sank deepest; the uneaten coast keeps its beach. Crumbs trail out to
// sea from the first bite and are reached only by swimming.
//
// Settlement and resource repairs may clear deposits, but never change the designed terrain.
namespace
{
struct Layout
{
	Torus t{1, 1};
	int flavour = 0;
	// terrain: one canonical type per rule, read by every check and planting stage. looks: the
	// flavour's artwork for the same rules, written last.
	TerrainSketch terrain, looks;
	std::vector<unsigned char> sea;      // open water vertices, ponds excluded
	std::vector<unsigned char> landings; // rubble vertices in the gaps between cliffs
	std::vector<Island> crumbs;
	std::string failure;
};
struct Tooth
{
	double along, across, radius;
};
struct Bite
{
	AxisFrame frame;
	double width, depth;
	double cosine, sine;
	std::vector<Tooth> teeth;
};

enum Flavour
{
	kBiscuit,
	kLavaCake,
	kFrostedBun,
	kMintSlice,
	kFlavours
};
constexpr const char *kFlavourNames[kFlavours] = {"biscuit", "lava-cake", "frosted-bun",
												  "mint-slice"};
constexpr int kFlavourClimate[kFlavours] = {1, kVolcanicClimate, kPolarClimate, 0};
// Cliffs reach this far from the bitten land into the water: three vertices, so they draw as a mass.
constexpr double kCliffReach = 3.2;
// Half a landing's width, and how far its rubble runs inland.
constexpr double kLandingHalf = 3.5, kRubbleReach = 3.2;
constexpr double kLandingAngle = 0.66;
// Ground kept between a centrepiece and any shore, so it never parts the land.
constexpr int kCentreMargin = 13;
// Water kept round every crumb.
constexpr double kCrumbMoat = 4;
// Starts are meant to be uneven, within reason. Below kHelpBelow (fairness as StartQuality.h scores
// it, on which wheat near home weighs most) the poorest colony is given a small field, a few times
// over if need be; a map still under kMinimumFairness is turned away. Picking the evenest of several
// start layouts by predicted wheat was tried first and did not move the finished score: which
// colony is rich is decided by where individual wheat tiles land.
constexpr double kHelpBelow = 0.72, kMinimumFairness = 0.55;
constexpr int kHelpings = 8, kHelpingTiles = 14;
constexpr int kStartLayouts = 4; // complete start layouts compared for elbow room
constexpr int kTownRoom = 260;   // building sites within 24 steps that woodland may not take
constexpr int kHomeGrove = 30;   // wood tiles every home keeps within 24 steps
// The wheat each start should have within 24 steps, at the normal wheat setting. In rotated AI games
// starts under about 180 stayed tiny whichever AI held them, and the score, which averages over the
// colonies, hid a single lean start on a map of four.
constexpr int kLeanWheat = 220, kLeanHelpings = 4;
// A helping never takes a colony below this many building sites (the validator's floor is 40): on a
// narrow spur the richest colony's outlying wild wheat is thinned instead.
constexpr int kHelpingRoom = 90;
// Stone at the cliff feet keeps this far from a landing, so it never closes one.
constexpr int kLandingClearance = 5;

int flavourOf(const GenerationRequest &r)
{
	const int asked = r.option("flavour");
	return asked < kFlavours
			   ? asked
			   : GenerationContext::choiceFromSeed(r.seed, "eaten-flavour",
												   {kBiscuit, kLavaCake, kFrostedBun, kMintSlice});
}

double roll(GenerationContext &c, const char *stream)
{
	return c.bounded(stream, 1000000) / 1000000.0;
}

std::string validateRequest(const GenerationRequest &r)
{
	const int shorter = std::min(r.wDec, r.hDec), longer = std::max(r.wDec, r.hDec);
	if (shorter < 7 || longer > 9 || longer - shorter > 1 || r.nbTeams > (shorter == 7 ? 4 : 8))
		return "Who Ate the Map? needs 128–512 tile sides, an aspect ratio at most 2:1, "
			   "and at most 4 colonies on a 128-tile side or 8 on larger maps.";
	return {};
}

Layout design(const GenerationRequest &request, GenerationContext &context)
{
	Layout L;
	L.failure = validateRequest(request);
	if (!L.failure.empty())
		return L;
	const WhoAteTheMapOptions o(request);
	L.t = {1 << request.wDec, 1 << request.hDec};
	const Torus &t = L.t;
	const double side = std::min(t.w, t.h), cx = t.w * 0.5, cy = t.h * 0.5;
	const double phase = roll(context, "eaten-outline") * 2 * kPi;
	const double phase2 = roll(context, "eaten-outline") * 2 * kPi;
	L.flavour = flavourOf(request);
	context.telemetry.choice("eaten.flavour", kFlavourNames[L.flavour]);
	// The crimps keep their size in tiles, so a small biscuit has fewer of them, not finer ones.
	const int crimps =
		std::max(10, int(std::lround(2 * kPi * 0.425 * side / (side == 128 ? 20 : 27))));
	const double crimp = side == 128 ? 0.04 : side == 256 ? 0.03 : 0.018;
	const double tilt = (phase2 / kPi - 1) * 0.12;
	const auto radius = [&](double a)
	{
		switch (L.flavour)
		{
		case kBiscuit: // rounded scallops meeting in cusps
			return 0.415 * (1 + crimp * (2 * std::abs(std::cos(0.5 * crimps * a + phase)) - 1));
		case kLavaCake: // broad square flutes, as a cake tin presses them
			return 0.41 *
				   (1 + 1.35 * crimp * std::tanh(3 * std::sin((crimps * 2 / 3) * a + phase)));
		case kFrostedBun: // plump, hardly out of round
			return 0.425 * (1 + 0.03 * std::sin(2 * a + phase) + 0.015 * std::cos(3 * a + phase2));
		default: // a slab: a superellipse, slightly turned
		{
			const double c = std::abs(std::cos(a - tilt)), s = std::abs(std::sin(a - tilt));
			return 0.395 / std::pow(std::pow(c, 6) + std::pow(s, 6), 1.0 / 6);
		}
		}
	};
	std::vector<unsigned char> land(t.size(), 0);
	int original = 0;
	for (int i = 0; i < t.size(); ++i)
	{
		const double x = (t.remainderX(i) - cx) / t.w, y = (i / t.w - cy) / t.h;
		land[i] = std::hypot(x, y) < radius(std::atan2(y, x));
		original += land[i];
	}
	const double heading = roll(context, "eaten-bites") * 2 * kPi;
	const int count = 2 + o.appetite;
	std::vector<Bite> bites;
	for (int b = 0; b < count; ++b)
	{
		// Neighbouring large chomps can meet at the highest appetite. Other bites are smaller;
		// the survivor is several chunks of the original island, never a manufactured archipelago.
		const double a = heading +
						 (b == 1   ? (o.appetite == 2 ? 2.0 : kPi)
						  : b == 2 ? (o.appetite == 2 ? 4.05 : 1.55)
						  : b == 3 ? 5.1
								   : 0.0) +
						 (roll(context, "eaten-bites") - 0.5) * 0.22;
		const int profile = context.bounded("eaten-bites", 3);
		const double edge = radius(a);
		const double x = cx + t.w * edge * std::cos(a), y = cy + t.h * edge * std::sin(a);
		const double inward = std::atan2(cy - y, cx - x);
		// Broad jaws keep their individual teeth visible even when two bites meet. A deep
		// narrow ellipse instead leaves long straight-looking sides, like a knife cut.
		const double jaw = side * (o.appetite == 2 ? (b < 2 ? 0.245 : 0.135) : 0.185);
		double shift = side * (o.appetite == 0 ? -0.095 : -0.045);
		if (o.appetite == 2 && b < 2)
			shift = side * 0.105;
		if (b >= 2)
			shift = -side * 0.09;
		const double depth = jaw * (profile == 0 ? 0.94 : 1.0);
		Bite bite{{x + shift * std::cos(inward), y + shift * std::sin(inward), inward},
				  jaw,
				  depth,
				  std::cos(inward),
				  std::sin(inward),
				  {}};
		const int teeth = (side == 128 && o.appetite < 2) ? 4 : 6;
		const double toothRadius = jaw * std::sin(kPi / (2 * teeth)) * 1.04;
		for (int j = 0; j < teeth; ++j)
		{
			const double theta = -kPi / 2 + kPi * (j + 0.5) / teeth;
			const double r = toothRadius * (0.93 + 0.12 * roll(context, "eaten-bites"));
			const double skew = profile == 2 ? 0.07 * std::sin(theta) : 0;
			bite.teeth.push_back({(depth - 0.32 * r) * std::cos(theta) * (1 + skew),
								  (jaw - 0.32 * r) * std::sin(theta), r});
		}
		bites.push_back(bite);
		context.telemetry.choice("eaten.bite.profile",
								 profile == 0   ? "shallow"
								 : profile == 1 ? "deep"
												: "lopsided",
								 b);
		context.telemetry.measure("eaten.bite.depth", depth, b);
		context.telemetry.measure("eaten.bite.teeth", teeth, b);
	}
	int bitten = 0;
	for (int i = 0; i < t.size(); ++i)
		if (land[i])
			for (const Bite &b : bites)
			{
				// The mouth's rotation is fixed for the whole raster, not recalculated per tile.
				const double dx = t.remainderX(i) - b.frame.x, dy = i / t.w - b.frame.y;
				const ShapePoint p{dx * b.cosine + dy * b.sine, -dx * b.sine + dy * b.cosine};
				bool cut = p.x * p.x / (b.depth * b.depth) + p.y * p.y / (b.width * b.width) <= 1;
				for (const Tooth &tooth : b.teeth)
				{
					const double dx = p.x - tooth.along, dy = p.y - tooth.across;
					cut |= dx * dx + dy * dy <= tooth.radius * tooth.radius;
				}
				if (cut)
				{
					land[i] = 0;
					++bitten;
					break;
				}
			}
	// Drop uninhabitable specks without rounding the tooth impressions away.
	land = cleanLandmass(t, land, {32, 0, 1});
	if (o.appetite < 2)
		land = largestRegion(t, land);
	L.terrain.assign(t.size(), WATER);
	std::vector<unsigned char> sea(t.size(), 0), eaten(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
	{
		if (land[i])
			L.terrain[i] = GRASS;
		sea[i] = !land[i];
	}
	L.sea = sea;
	const auto shore = stepsFrom(t, sea);
	const auto fromSea = distanceSquaredTo(t, sea), fromLand = distanceSquaredTo(t, land);

	// The bitten coast. Cliffs stand in the bite's own water, except at the landings.
	const auto biteAt = [&](const Bite &b, int i)
	{
		const double dx = t.remainderX(i) - b.frame.x, dy = i / t.w - b.frame.y;
		return ShapePoint{dx * b.cosine + dy * b.sine, -dx * b.sine + dy * b.cosine};
	};
	std::vector<unsigned char> gap(t.size(), 0);
	L.landings.assign(t.size(), 0);
	int cliffs = 0;
	for (int i = 0; i < t.size(); ++i)
		for (const Bite &b : bites)
		{
			const ShapePoint p = biteAt(b, i);
			const double reach = (p.x * p.x) / ((b.depth + 8) * (b.depth + 8)) +
								 (p.y * p.y) / ((b.width + 8) * (b.width + 8));
			if (reach > 1.1)
				continue;
			eaten[i] = 1;
			// Two landings a bite, well inside the jaw: nearer its corners they run off the coast.
			for (const double side : {-1.0, 1.0})
			{
				const double ux = std::cos(kLandingAngle), uy = side * std::sin(kLandingAngle);
				gap[i] |= p.x * ux + p.y * uy > 0 && std::abs(p.x * uy - p.y * ux) <= kLandingHalf;
			}
		}
	for (int i = 0; i < t.size(); ++i)
		if (eaten[i])
		{
			if (land[i] && gap[i] && fromSea[i] <= kRubbleReach * kRubbleReach)
			{
				L.terrain[i] = MUD;
				L.landings[i] = 1;
			}
			else if (!land[i] && !gap[i] && fromLand[i] <= kCliffReach * kCliffReach)
			{
				L.terrain[i] = CLIFFS;
				L.sea[i] = 0;
				++cliffs;
			}
		}

	// Close what the cliffs pinched off: specks of sea become cliff, loose nibs go back to sea.
	const auto tidy = [&](auto member, int least, auto fix)
	{
		std::vector<unsigned char> mask(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			mask[i] = member(i);
		const auto labels = connectedRegions(mask, t.w, t.h, true, GridNeighbors::Cardinal);
		std::vector<int> size(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			if (mask[i])
				++size[labels[i]];
		for (int i = 0; i < t.size(); ++i)
			if (mask[i] && size[labels[i]] < least)
				fix(i);
	};
	tidy([&](int i) { return L.terrain[i] == CLIFFS; }, 24,
		 [&](int i)
		 {
			 L.terrain[i] = WATER;
			 L.sea[i] = 1;
		 });
	tidy([&](int i) { return L.sea[i] != 0; }, 60,
		 [&](int i)
		 {
			 L.terrain[i] = CLIFFS;
			 L.sea[i] = 0;
		 });

	// The centrepiece sits on the roomiest ground near the middle that the bites left.
	int centre = -1;
	double bestCentre = -1e9;
	for (int i = 0; i < t.size(); ++i)
		if (land[i])
		{
			const double away = std::hypot(t.remainderX(i) - cx, i / t.w - cy);
			const double score = std::min(double(shore[i]), 0.2 * side) - 0.5 * away;
			if (score > bestCentre)
			{
				bestCentre = score;
				centre = i;
			}
		}
	const double room = centre < 0 ? 0 : shore[centre] - kCentreMargin;
	std::vector<unsigned char> centrepiece(t.size(), 0);
	int centreTiles = 0;
	if (L.flavour == kLavaCake || L.flavour == kFrostedBun)
	{
		const double wanted = side * (L.flavour == kLavaCake ? 0.075 : 0.12);
		const double size = std::min(wanted, room);
		const double turn = roll(context, "eaten-centrepiece") * 2 * kPi;
		const int drips = side == 128 ? 6 : 8;
		if (size >= 5)
			for (int i = 0; i < t.size(); ++i)
			{
				const double dx = t.offsetX(t.remainderX(centre), t.remainderX(i)),
							 dy = t.offsetY(centre / t.w, i / t.w), a = std::atan2(dy, dx);
				// Icing drips in uneven lobes; the molten middle only wobbles.
				const double lobe =
					L.flavour == kFrostedBun
						? 0.70 + 0.22 * std::sqrt(std::abs(std::cos(0.5 * drips * a + turn))) +
							  0.08 * std::sin(3 * a - turn)
						: 0.94 + 0.06 * std::sin(3 * a + turn);
				if (std::hypot(dx, dy) > size * lobe)
					continue;
				L.terrain[i] = L.flavour == kLavaCake ? LAVA : ICE;
				centrepiece[i] = 1;
				++centreTiles;
			}
	}
	if (L.flavour == kMintSlice)
	{
		// The filling runs the length of the slab, stopping short of its crust and the bites.
		const double half = std::max(5.0, 0.042 * side);
		const bool upright = context.bounded("eaten-centrepiece", 2);
		const double a = tilt + (upright ? kPi / 2 : 0),
					 sway = roll(context, "eaten-centrepiece") * 2 * kPi;
		for (int i = 0; i < t.size(); ++i)
		{
			const double dx = t.remainderX(i) - cx, dy = i / t.w - cy;
			const double along = dx * std::cos(a) + dy * std::sin(a),
						 across = dy * std::cos(a) - dx * std::sin(a);
			if (land[i] && fromSea[i] >= 6 * 6 &&
				std::abs(across - 2.0 * std::sin(along * 2 * kPi / (0.45 * side) + sway)) <= half)
			{
				L.terrain[i] = LOAM;
				centrepiece[i] = 1;
				++centreTiles;
			}
		}
	}
	const auto fromCentrepiece = stepsFrom(t, centrepiece);
	const auto clearOfCentre = [&](int i, int gap)
	{ return fromCentrepiece[i] < 0 || fromCentrepiece[i] > gap; };

	// Ponds belong to the landscape, not one identical pond per colony. Keep the coast intact.
	std::vector<Site> ponds;
	if (L.flavour == kBiscuit)
	{
		// A biscuit's docking holes: rings pricked round the middle.
		const double spacing = side == 128 ? 32 : 42;
		const double turn = roll(context, "eaten-pond-sites") * 2 * kPi;
		ponds.push_back({int(cx), int(cy)});
		for (int ring = 1; ring * spacing < 0.36 * side; ++ring)
			for (int k = 0; k < 6 * ring; ++k)
			{
				const double a = turn + 2 * kPi * k / (6 * ring);
				ponds.push_back({int(std::lround(cx + t.w / side * ring * spacing * std::cos(a))),
								 int(std::lround(cy + t.h / side * ring * spacing * std::sin(a)))});
			}
	}
	else
		ponds = spreadPoints(t, side == 128 ? 32 : 42, context, "eaten-pond-sites");
	int pondCount = 0;
	std::vector<unsigned char> wet(sea);
	for (const auto &p : ponds)
		if (shore[t.at(p.x, p.y)] > 13 && clearOfCentre(t.at(p.x, p.y), 10))
		{
			const double size = 3.5 + 2 * roll(context, "eaten-pond-shape");
			const RadialShape pond(L.flavour == kBiscuit ? 4.5 : size,
								   L.flavour == kBiscuit ? 0.03 : 0.22, context,
								   "eaten-pond-shape");
			forEachTileInShape(t, p.x, p.y, pond, 0,
							   [&](int i, double, double)
							   {
								   L.terrain[i] = WATER;
								   wet[i] = 1;
							   });
			++pondCount;
		}

	// Chocolate chips: knobs of rock towers can shoot over, spread between the docking holes.
	int chips = 0;
	if (L.flavour == kBiscuit)
	{
		const auto fromWet = stepsFrom(t, wet);
		for (const auto &p : spreadPoints(t, side == 128 ? 24 : 30, context, "eaten-chips"))
			if (fromWet[t.at(p.x, p.y)] > 9)
			{
				const RadialShape chip(2.6 + 1.4 * roll(context, "eaten-chip-shape"), 0.12, context,
									   "eaten-chip-shape");
				forEachTileInShape(t, p.x, p.y, chip, 0,
								   [&](int i, double, double) { L.terrain[i] = RIDGE_ROCK; });
				++chips;
			}
	}

	// Crumbs trail from the first bite's mouth out to sea, shrinking as they go. Each takes the
	// straightest heading that keeps its moat; the trail ends early where the sea runs out.
	{
		const Bite &b = bites[0];
		const int wanted = side == 128 ? 4 : side == 256 ? 7 : 8;
		const double largest = side == 128 ? 6 : side == 256 ? 8.5 : 11;
		std::vector<unsigned char> dry(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			dry[i] = L.terrain[i] != WATER;
		double x = b.frame.x + b.depth * 0.2 * b.cosine, y = b.frame.y + b.depth * 0.2 * b.sine;
		double way = b.frame.angle + kPi, last = 0;
		const double bend = roll(context, "eaten-crumbs") < 0.5 ? 1 : -1;
		for (int k = 0; k < wanted; ++k)
		{
			const double size = largest - (largest - 4) * k / (wanted - 1);
			const auto away = distanceSquaredTo(t, dry);
			bool placed = false;
			for (int turn = 0; turn < 13 && !placed; ++turn)
				for (double stretch : {1.0, 1.35, 1.8})
				{
					const double a = way + bend * (turn % 2 ? 1 : -1) * ((turn + 1) / 2) * 0.25;
					const double step =
						k ? (last + size + kCrumbMoat + 2) * stretch : (stretch - 1) * size;
					const int px = t.x(int(std::lround(x + step * std::cos(a)))),
							  py = t.y(int(std::lround(y + step * std::sin(a))));
					const double need = size * 1.2 + kCrumbMoat;
					if (away[t.at(px, py)] < need * need)
						continue;
					const RadialShape crumb(size, 0.2, context, "eaten-crumbs");
					Island island{px, py, crumb.maximumRadius(), {}};
					forEachTileInShape(t, px, py, crumb, 0,
									   [&](int i, double, double)
									   {
										   L.terrain[i] = GRASS;
										   L.sea[i] = 0;
										   dry[i] = 1;
										   island.tiles.push_back(i);
									   });
					L.crumbs.push_back(island);
					x = px;
					y = py;
					way = k ? a : way;
					last = size;
					placed = true;
					break;
				}
			if (!placed)
				break;
		}
	}

	// Cliffs all round a chewed-off spur would leave dead ground nobody can ever reach. Break them
	// at its far tip, where a beach then forms.
	int opened = 0;
	{
		const auto open = walkableTiles(L.terrain, t);
		const auto labels = connectedRegions(open, t.w, t.h, true, GridNeighbors::Eight);
		std::vector<int> size(t.size(), 0);
		std::vector<unsigned char> shored(t.size(), 0), main(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			if (open[i])
			{
				++size[labels[i]];
				for (int dy = 0; dy <= 1; ++dy)
					for (int dx = 0; dx <= 1; ++dx)
						shored[labels[i]] |= L.sea[t.at(t.remainderX(i) + dx, i / t.w + dy)];
			}
		const int largest = std::max_element(size.begin(), size.end()) - size.begin();
		for (int i = 0; i < t.size(); ++i)
			main[i] = open[i] && labels[i] == largest;
		const auto fromMain = distanceSquaredTo(t, main);
		std::vector<int> tip(t.size(), -1);
		for (int i = 0; i < t.size(); ++i)
			if (open[i] && !shored[labels[i]] &&
				(tip[labels[i]] < 0 || fromMain[i] > fromMain[tip[labels[i]]]))
				tip[labels[i]] = i;
		for (const int at : tip)
			if (at >= 0)
			{
				++opened;
				for (int dy = -5; dy <= 5; ++dy)
					for (int dx = -5; dx <= 5; ++dx)
					{
						const int j = t.at(t.remainderX(at) + dx, at / t.w + dy);
						if (dx * dx + dy * dy <= 27 && L.terrain[j] == CLIFFS)
						{
							L.terrain[j] = WATER;
							L.sea[j] = 1;
						}
					}
			}
	}

	// Beaches only where grass meets water: cliffs, rubble and centrepieces keep their edge.
	TerrainSketch beached(L.terrain);
	layBeaches(beached, t);
	for (int i = 0; i < t.size(); ++i)
		if (L.terrain[i] == GRASS)
			L.terrain[i] = beached[i];

	L.looks = L.terrain;
	LookRoles roles;
	paintClimate(L.looks, t, kClimateLooks[kFlavourClimate[L.flavour]], roles);
	for (unsigned char &v : L.looks)
		if (v == ICE)
			v = WIND_SWEPT_SNOW;
	context.telemetry.measure("eaten.centrepiece.vertices", centreTiles);
	context.telemetry.measure("eaten.cliffs.vertices", cliffs);
	context.telemetry.measure("eaten.landings.vertices",
							  std::count(L.landings.begin(), L.landings.end(), 1));
	context.telemetry.measure("eaten.spurs.opened", opened);
	context.telemetry.measure("eaten.chips.placed", chips);
	context.telemetry.measure("eaten.crumbs.placed", L.crumbs.size());
	context.telemetry.measure("eaten.bites.placed", bites.size());
	context.telemetry.measure("eaten.land.original", original);
	context.telemetry.measure("eaten.land.bitten", bitten);
	context.telemetry.measure("eaten.land.removed-percent", 100.0 * bitten / original);
	context.telemetry.measure("eaten.ponds.placed", pondCount);
	return L;
}

// A detached colony must fit its town and swimming infrastructure on its own island.
// Overlapping origins exaggerate room on narrow crescents: count spaced footprints too.
struct IslandCapacity
{
	std::vector<int> labels, capacity;
	std::vector<unsigned char> service;
	int mainland = 0;
};

std::vector<int> spacedPlots(const Torus &t, const std::vector<unsigned char> &usable,
							 const std::vector<int> &labels)
{
	const auto origins = buildAnchors(t, usable);
	std::vector<unsigned char> used(t.size(), 0);
	std::vector<int> counts(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		if (origins[i])
		{
			bool clear = true;
			for (int dy = 0; dy < 6; ++dy)
				for (int dx = 0; dx < 6; ++dx)
					clear &= !used[t.at(t.remainderX(i) + dx, i / t.w + dy)];
			if (!clear)
				continue;
			++counts[labels[i]];
			for (int dy = 0; dy < 6; ++dy)
				for (int dx = 0; dx < 6; ++dx)
					used[t.at(t.remainderX(i) + dx, i / t.w + dy)] = 1;
		}
	return counts;
}

IslandCapacity islandCapacity(const Layout &L)
{
	const Torus &t = L.t;
	const auto grass = pureTiles(L.terrain, t, GRASS);
	const auto water = pureTiles(L.terrain, t, WATER);
	const auto open = walkableTiles(L.terrain, t);
	IslandCapacity result;
	result.labels = connectedRegions(open, t.w, t.h, true, GridNeighbors::Eight);
	std::vector<int> area(t.size(), 0), inland(t.size(), 0);
	result.service.resize(t.size());
	result.capacity.resize(t.size());
	for (int i = 0; i < t.size(); ++i)
		if (grass[i])
			++area[result.labels[i]];
	result.mainland = std::max_element(area.begin(), area.end()) - area.begin();
	result.capacity[result.mainland] = 8;
	bool detachedTown = false;
	for (int i = 0; i < t.size(); ++i)
		detachedTown |= i != result.mainland && area[i] >= 1200;
	// Most maps have no island large enough to settle. Their mainland never uses
	// this swimming-space budget, so skip two distance fields and footprint packing.
	if (!detachedTown)
		return result;
	std::vector<unsigned char> sand(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		for (int dy = 0; dy <= 1; ++dy)
			for (int dx = 0; dx <= 1; ++dx)
				sand[i] |= L.terrain[t.at(t.remainderX(i) + dx, i / t.w + dy)] == SAND;
	const auto dw = stepsFrom(t, water), ds = stepsFrom(t, sand);
	for (int i = 0; i < t.size(); ++i)
		if (grass[i])
		{
			const int label = result.labels[i];
			result.service[i] = dw[i] >= 6 && ds[i] >= 2;
			inland[label] += result.service[i];
		}
	const auto plots = spacedPlots(t, result.service, result.labels);
	for (int i = 0; i < t.size(); ++i)
		result.capacity[i] = std::min({area[i] / 1200, inland[i] / 400, plots[i] / 10});
	result.capacity[result.mainland] = 8;
	return result;
}

std::vector<int> chooseSites(const Layout &L, GenerationContext &context)
{
	const Torus &t = L.t;
	const auto grass = pureTiles(L.terrain, t, GRASS);
	const auto room = buildAnchors(t, grass, 13);
	const auto open = walkableTiles(L.terrain, t);
	const auto islands = islandCapacity(L);
	const auto &labels = islands.labels;
	std::vector<int> sizes(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		if (open[i])
			++sizes[labels[i]];
	const auto fertility = meanFertilityField(cropGrowthField(L.terrain, t), t, 12);
	std::vector<int> candidates;
	for (int i = 0; i < t.size(); ++i)
		if (room[t.at(t.remainderX(i) - 6, i / t.w - 6)] && fertility[i] >= 1900 &&
			sizes[labels[i]] >= 900 && islands.capacity[labels[i]] > 0)
			candidates.push_back(i);
	if (candidates.empty())
		return {};
	const auto origins = buildAnchors(t, grass);
	std::vector<signed char> checked(t.size(), -1);
	const auto suitable = [&](int i)
	{
		if (checked[i] < 0)
		{
			int ground = 0, plots = 0;
			for (int j : reachFrom(t, {i}, open, 24).tiles)
			{
				ground += grass[j];
				plots += origins[j];
			}
			checked[i] = ground >= 650 && plots >= 280;
		}
		return checked[i] != 0;
	};
	// A greedy spread can paint itself into a corner on a crescent. Retry the first
	// candidate, not the island or its resource settings, before declaring it too small.
	const auto spread = [&](size_t first, int separation)
	{
		std::vector<int> sites;
		std::vector<int> occupants(t.size(), 0);
		std::vector<int> distance(t.size(), std::numeric_limits<int>::max());
		int chosen = -1;
		for (size_t j = 0; j < candidates.size(); ++j)
			if (suitable(candidates[(first + j) % candidates.size()]))
			{
				chosen = candidates[(first + j) % candidates.size()];
				break;
			}
		if (chosen < 0)
			return std::vector<int>{};
		for (int k = 0; k < context.request.nbTeams; ++k)
		{
			if (k)
			{
				long long best = -1;
				chosen = -1;
				for (int i : candidates)
				{
					if (occupants[labels[i]] >= islands.capacity[labels[i]])
						continue;
					int direct = t.size();
					for (int s : sites)
						direct = std::min(
							direct, t.dist2(t.remainderX(i), i / t.w, t.remainderX(s), s / t.w));
					if (direct < separation * separation)
						continue;
					const int d = std::min(distance[i], int(std::sqrt(double(direct))) * 2);
					const long long score = 1LL * d * (3000 + std::min(6000u, fertility[i]));
					if (score > best && suitable(i))
					{
						best = score;
						chosen = i;
					}
				}
				if (chosen < 0)
					return std::vector<int>{};
			}
			sites.push_back(chosen);
			++occupants[labels[chosen]];
			const auto walk = stepsFrom(t, tileMask(t, {chosen}), open);
			for (int i : candidates)
				if (walk[i] >= 0)
					distance[i] = std::min(distance[i], walk[i]);
		}
		return sites;
	};
	// Of a few complete layouts, keep the one whose tightest start has the most grass within 48 steps:
	// a colony on a thin spur stays small whoever plays it.
	const auto tightest = [&](const std::vector<int> &sites)
	{
		int least = std::numeric_limits<int>::max();
		for (const int s : sites)
		{
			int ground = 0;
			for (const int j : reachFrom(t, {s}, open, 48).tiles)
				ground += grass[j];
			least = std::min(least, ground);
		}
		return least;
	};
	std::vector<int> sites;
	int trials = 0, layouts = 0, roomiest = -1;
	bool crowded = false;
	while (trials++ < 48 && layouts < kStartLayouts && !(trials > 24 && layouts))
	{
		const auto layout =
			spread(context.bounded("eaten-starts", candidates.size()), trials <= 24 ? 24 : 20);
		if (layout.size() != size_t(context.request.nbTeams))
			continue;
		++layouts;
		crowded = trials > 24;
		if (const int elbow = tightest(layout); elbow > roomiest)
		{
			roomiest = elbow;
			sites = layout;
		}
	}
	context.telemetry.measure("eaten.starts.layouts", layouts);
	context.telemetry.measure("eaten.starts.tightest-grass", roomiest);
	context.telemetry.measure("eaten.starts.trials", std::min(trials, 48));
	if (sites.size() != size_t(context.request.nbTeams))
		return {};

	if (crowded)
		context.telemetry.fallback(
			"eaten.starts.crowded",
			"Crescent needs twenty-tile spacing; farm and town capacity unchanged");
	std::set<int> occupied;
	for (int s : sites)
		occupied.insert(labels[s]);
	context.telemetry.measure("eaten.starts.components", occupied.size());
	context.telemetry.measure("eaten.starts.candidates", candidates.size());
	dealStarts(context, sites, "eaten-start-deal");
	return sites;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "bitten island";
	const auto L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	const auto &t = L.t;
	const WhoAteTheMapOptions o(context.request);
	const auto sites = chooseSites(L, context);
	if (sites.size() != size_t(context.request.nbTeams))
	{
		context.detail = "The surviving island has too few spacious fertile starts.";
		return false;
	}
	GenerationMap &map = game.map;
	writeVertices(map, L.terrain);
	const auto grass = pureTiles(L.terrain, t, GRASS);
	for (int k = 0; k < context.request.nbTeams; ++k)
		game.addTeam();
	if (!settleColonies(
			game, context, "eaten-settlement", [&](int) { return grass; }, [&](int k)
			{ return MapGeneratorPoint(t.remainderX(sites[k]) - 2, sites[k] / t.w - 2); }))
		return false;
	const auto bare = walkableTiles(map);
	const auto labels = connectedRegions(bare, t.w, t.h, true, GridNeighbors::Eight);
	const auto units = unitTilesByTeam(map, context.request.nbTeams);
	const auto fertility = Fertility::forMap(map, false);
	std::vector<unsigned char> reserved = swarmSurroundings(t, context), ambient(t.size(), 1);
	for (int s : sites)
		for (int dy = -14; dy <= 14; ++dy)
			for (int dx = -14; dx <= 14; ++dx)
			{
				const int i = t.at(t.remainderX(s) + dx, s / t.w + dy);
				if (dx * dx + dy * dy <= 14 * 14)
					ambient[i] = 0;
				if (dx * dx + dy * dy < 6 * 6)
					reserved[i] = 1;
			}
	context.stage = "shore and clearing farms";
	for (int k = 0; k < context.request.nbTeams; ++k)
	{
		const int s = sites[k];
		const auto walk = stepsFrom(t, tileMask(t, units[k]), bare);
		for (int type : {WHEAT, WOOD})
		{
			const auto kit = growPatchesNear(
				map, t, t.remainderX(s), s / t.w, 20, type, type == WHEAT ? 100 : 65,
				[&](int i)
				{
					return !reserved[i] && walk[i] >= 0 && walk[i] <= 24 &&
						   fertility.at(t.remainderX(i), i / t.w) > 0 &&
						   clearGround(map, t.remainderX(i), i / t.w);
				});
			context.telemetry.measure(type == WHEAT ? "eaten.home.wheat" : "eaten.home.wood",
									  kit.tiles, k);
		}
		plantOpenHomeKit(map, t, context, {double(t.remainderX(s)), double(s / t.w)}, 0, 12, 0, 0,
						 1,
						 [&](int i)
						 {
							 return !reserved[i] && walk[i] >= 0 && walk[i] <= 24 &&
									clearGround(map, t.remainderX(i), i / t.w);
						 });
	}
	context.stage = "wooded heartland";
	const auto patch = periodicNoise(t.w, t.h, 14, context.stream("eaten-woodland"));
	const auto split = periodicNoise(t.w, t.h, 8, context.stream("eaten-fields"));
	// Finite inland reserves form woods too: fertility alone would paint only a coastal fringe.
	std::vector<int> woodOrder;
	for (int i = 0; i < t.size(); ++i)
		if (ambient[i] && !reserved[i] && clearGround(map, t.remainderX(i), i / t.w))
			woodOrder.push_back(i);
	std::stable_sort(woodOrder.begin(), woodOrder.end(),
					 [&](int a, int b) { return patch[a] > patch[b]; });
	const int woodBudget =
		std::min(int(woodOrder.size() * 0.58), int(scaledCount(woodOrder.size() / 5, o.wood)));
	for (int j = 0; j < woodBudget; ++j)
		map.setResourceByIndex(t.remainderX(woodOrder[j]), woodOrder[j] / t.w, WOOD, 1);
	furnishGround(
		map, t, context, fertility, [&](int i)
		{ return ambient[i] && !reserved[i] && clearGround(map, t.remainderX(i), i / t.w); },
		[&](int i) { return float(split[i]); }, [&](int i) { return patch[i]; },
		[&](int area)
		{
			return GroundAmounts{int(scaledCount(area / 12, o.wheat)), 0,
								 int(scaledCount(area / 850, o.stone)),
								 int(scaledCount(area / 1100, o.fruit))};
		},
		"eaten-stone", "eaten-fruit");
	seedAlgae(map, context, t, "eaten-algae", o.algae, AlgaeBand::shallows(1, 6, 330));
	stockIslands(map, context, L.crumbs, "eaten-crumb-stock");
	context.stage = "cliff-foot quarries";
	{
		// Stone lies where the snack was torn: at the cliff feet and round the chocolate chips.
		std::vector<unsigned char> rock(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			rock[i] = L.terrain[i] == CLIFFS || L.terrain[i] == RIDGE_ROCK;
		const auto fromRock = stepsFrom(t, rock), fromLanding = stepsFrom(t, L.landings);
		const auto quarryGround = [&](int i)
		{
			return !reserved[i] && grass[i] && labels[i] >= 0 &&
				   (fromLanding[i] < 0 || fromLanding[i] > kLandingClearance) &&
				   clearGround(map, t.remainderX(i), i / t.w);
		};
		std::vector<KitSeed> faces;
		for (const auto &p : spreadPoints(t, 26, context, "eaten-quarries"))
		{
			const int i = t.at(p.x, p.y);
			if (fromRock[i] >= 0 && fromRock[i] <= 12)
				faces.push_back({p.x, p.y, 14});
		}
		const int face = int(scaledCount(9, o.stone));
		int stone = face ? plantQuarryFaces(map, t, faces, face, quarryGround) : 0;
		// A small map's few faces can all miss, on reserved ground or under trees: fell the woodland at
		// the first foot that will then hold one.
		for (int i = 0; face && !stone && i < t.size(); ++i)
			if (fromRock[i] >= 0 && fromRock[i] <= 3 && !reserved[i] && grass[i] &&
				labels[i] >= 0 && (fromLanding[i] < 0 || fromLanding[i] > kLandingClearance))
			{
				const int x = t.remainderX(i), y = i / t.w;
				if (map.getResource(x, y).type == WOOD)
					map.setNoResource(x, y, 0);
				stone = plantQuarryFaces(map, t, {{x, y, 3}}, face, quarryGround);
			}
		context.telemetry.measure("eaten.quarries.sites", faces.size());
		context.telemetry.measure("eaten.quarries.stone", stone);
	}
	openCrampedStarts(game, context, 48, 24);
	secureStartingCrops(game, context, t);
	// The woods planted since the sites were chosen can box a home in. Fell enough for a town.
	openCrampedStarts(game, context, kTownRoom, 24);
	secureStartingCrops(game, context, t);
	context.stage = "second helpings";
	int helpings = 0, thinned = 0, leanHelpings = 0;
	// Plants up to `tiles` of `crop` near colony k's home, unless that would cramp it. Returns the tiles planted.
	const auto help = [&](int k, int tiles, int crop)
	{
		const auto roomNow = [&]
		{
			const auto anchors = buildAnchors(t, buildableTiles(map));
			int room = 0;
			for (const int i :
				 floodFrom(t, tileMask(t, units[k]), groundUnitTiles(map), 24).visited)
				room += anchors[i];
			return room;
		};
		if (roomNow() < kHelpingRoom)
			return 0;
		const int s = sites[k];
		const auto walk = stepsFrom(t, tileMask(t, units[k]), groundUnitTiles(map));
		std::vector<unsigned char> sown(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			sown[i] = map.getResource(t.remainderX(i), i / t.w).type == crop;
		const int given = growPatchesNear(map, t, t.remainderX(s), s / t.w, 22, crop, tiles,
										  [&](int i)
										  {
											  return !reserved[i] && grass[i] && walk[i] >= 0 &&
													 walk[i] <= 22 &&
													 fertility.at(t.remainderX(i), i / t.w) > 0 &&
													 clearGround(map, t.remainderX(i), i / t.w);
										  })
							  .tiles;
		// A field can close a narrow neck as well as cover a site: take it back if it did.
		if (given && roomNow() < kHelpingRoom)
		{
			for (int i = 0; i < t.size(); ++i)
				if (!sown[i] && map.getResource(t.remainderX(i), i / t.w).type == crop)
					map.setNoResource(t.remainderX(i), i / t.w, 0);
			return 0;
		}
		return given;
	};
	const int lean = int(scaledCount(kLeanWheat, std::min(o.wheat, 100)));
	std::vector<unsigned char> served(context.request.nbTeams, 0);
	for (int round = 0; round < kLeanHelpings; ++round)
	{
		const auto quality = scoreStarts(game, context.request.nbTeams);
		if (!quality.measured)
			break;
		bool any = false;
		for (int k = 0; k < context.request.nbTeams; ++k)
		{
			const int stored = quality.colonies[k].distanceBands[1].storedAmount[WHEAT];
			if (served[k] || stored >= lean)
				continue;
			// A sown tile holds about two; a short last round is topped up by the next.
			if (help(k, std::clamp((lean - stored) / 2, 6, 2 * kHelpingTiles), WHEAT))
			{
				any = true;
				++leanHelpings;
			}
			else
				served[k] = 1;
		}
		if (!any)
			break;
	}
	context.telemetry.measure("eaten.starts.lean-helpings", leanHelpings);
	// Felling for the town can take nearly all the wood by a home: leave it a grove.
	if (const auto quality = scoreStarts(game, context.request.nbTeams); quality.measured)
		for (int k = 0; k < context.request.nbTeams; ++k)
			if (const int trees = quality.colonies[k].distanceBands[1].depositTiles[WOOD];
				trees < kHomeGrove)
				help(k, kHomeGrove - trees, WOOD);
	for (; context.request.nbTeams > 1 && helpings < kHelpings; ++helpings)
	{
		const auto quality = scoreStarts(game, context.request.nbTeams);
		if (!helpings)
			context.telemetry.measure("eaten.starts.fairness-before-percent",
									  100 * quality.fairness);
		if (!quality.measured || quality.fairness >= kHelpBelow)
			break;
		int poorest = 0, richest = 0;
		for (int k = 1; k < context.request.nbTeams; ++k)
		{
			if (quality.colonies[k].fitness < quality.colonies[poorest].fitness)
				poorest = k;
			if (quality.colonies[k].fitness > quality.colonies[richest].fitness)
				richest = k;
		}
		const int given = help(poorest, kHelpingTiles, WHEAT);
		if (!given)
		{
			// Outlying first: the opening field beside the swarm is never touched.
			const auto walk = stepsFrom(t, tileMask(t, units[richest]), bare);
			std::vector<std::pair<int, int>> field;
			for (int i = 0; i < t.size(); ++i)
				if (ambient[i] && walk[i] > 12 && walk[i] <= 40 &&
					map.getResource(t.remainderX(i), i / t.w).type == WHEAT)
					field.push_back({-walk[i], i});
			std::sort(field.begin(), field.end());
			// The inner half counts most, so thin from the middle of the field's range inwards.
			const size_t from = field.size() / 2,
						 to = std::min(field.size(), from + 3 * kHelpingTiles);
			for (size_t j = from; j < to; ++j)
				map.setNoResource(t.remainderX(field[j].second), field[j].second / t.w, 0);
			if (from == to)
				break;
			++thinned;
		}
	}
	context.telemetry.measure("eaten.starts.thinnings", thinned);
	context.telemetry.measure("eaten.starts.helpings", helpings);
	// Clear paths on existing land only, including an exit to the beach on every inhabited island.
	std::vector<unsigned char> coast(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		if (bare[i])
			for (int dy = 0; dy <= 1; ++dy)
				for (int dx = 0; dx <= 1; ++dx)
					coast[i] |= L.sea[t.at(t.remainderX(i) + dx, i / t.w + dy)];
	for (int k = 0; k < context.request.nbTeams; ++k)
	{
		if (!openRoad(map, t, units[k], coast))
			return false;
		for (int j = 0; j < k; ++j)
			if (labels[units[j][0]] == labels[units[k][0]] &&
				!openRoad(map, t, units[k], tileMask(t, units[j])))
				return false;
	}
	// A landing behind a wood is no landing: keep a way from the first colony on its land.
	const auto landingSets = connectedRegions(L.landings, t.w, t.h, true, GridNeighbors::Eight);
	std::set<int> cleared;
	for (int i = 0; i < t.size(); ++i)
		if (L.landings[i] && bare[i] && cleared.insert(landingSets[i]).second)
			for (int k = 0; k < context.request.nbTeams; ++k)
				if (labels[units[k][0]] == labels[i])
				{
					if (!openRoad(map, t, {i}, tileMask(t, units[k])))
						return false;
					break;
				}
	writeLayeredTerrain(map, L.terrain, L.looks);
	const auto quality = scoreStarts(game, context.request.nbTeams);
	context.telemetry.measure("eaten.starts.fairness-percent", 100 * quality.fairness);
	if (quality.measured && quality.fairness < kMinimumFairness)
	{
		context.detail = "The starting positions are too unequal; try another seed.";
		return false;
	}
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const auto L = design(context.request, replay);
	if (!L.failure.empty())
		return L.failure;
	const auto &t = L.t;
	const TerrainSketch composed = composeLooks(L.terrain, L.looks);
	for (int i = 0; i < t.size(); ++i)
		if (game.map.vertexTerrainAt(t.remainderX(i), i / t.w) != composed[i])
			return "Settlement changed the bitten coastline or ponds.";
	const auto buildable = buildableTiles(game.map);
	const auto anchors = buildAnchors(t, buildable);
	const auto islands = islandCapacity(L);
	auto service = islands.service;
	for (int i = 0; i < t.size(); ++i)
		service[i] &= buildable[i];
	const auto servicePlots = spacedPlots(t, service, islands.labels);
	std::vector<int> occupants(t.size(), 0);
	const auto units = unitTilesByTeam(game.map, context.request.nbTeams);
	const auto open = walkableTiles(game.map);
	const auto fertility = Fertility::forMap(game.map, false);
	for (int k = 0; k < context.request.nbTeams; ++k)
	{
		const int component = islands.labels[units[k][0]];
		if (component != islands.mainland &&
			(++occupants[component] > islands.capacity[component] ||
			 servicePlots[component] < 2 * occupants[component]))
			return "A detached colony lacks local swimming infrastructure space.";
		const auto reach = floodFrom(t, tileMask(t, units[k]), open, 24);
		int room = 0;
		std::set<int> wheat, wood;
		int fertileWheat = 0, fertileWood = 0;
		for (int i : reach.visited)
		{
			room += anchors[i];
			for (const auto &d : kCardinalSteps)
			{
				const int type =
					game.map.getResource(t.x(t.remainderX(i) + d[0]), t.y(i / t.w + d[1])).type;
				const int j = t.at(t.remainderX(i) + d[0], i / t.w + d[1]);
				if (type == WHEAT && wheat.insert(j).second &&
					fertility.at(t.remainderX(j), j / t.w) > 0)
					++fertileWheat;
				if (type == WOOD && wood.insert(j).second &&
					fertility.at(t.remainderX(j), j / t.w) > 0)
					++fertileWood;
			}
		}
		if (room < 40 || wheat.size() < 12 || wood.size() < 8 || fertileWheat < 4 ||
			fertileWood < 4)
			return "Colony " + std::to_string(k) +
				   " lacks accessible crops or construction room: " + std::to_string(room) +
				   " building sites, " + std::to_string(wheat.size()) + " wheat (" +
				   std::to_string(fertileWheat) + " fertile) and " + std::to_string(wood.size()) +
				   " wood (" + std::to_string(fertileWood) + " fertile) within reach.";
	}
	// Crumbs are for swimmers, and rock or lava on the snack is walked round, never a border.
	const auto bare = walkableTiles(L.terrain, t);
	for (const Island &crumb : L.crumbs)
		for (const int i : crumb.tiles)
			for (const auto &team : units)
				if (bare[i] && islands.labels[i] == islands.labels[team[0]])
					return "A crumb is joined to a colony's land.";
	auto unrocked = bare;
	for (int i = 0; i < t.size(); ++i)
		for (int dy = 0; dy <= 1; ++dy)
			for (int dx = 0; dx <= 1; ++dx)
			{
				const int type = L.terrain[t.at(t.remainderX(i) + dx, i / t.w + dy)];
				unrocked[i] |= type == RIDGE_ROCK || type == LAVA;
			}
	const auto whole = connectedRegions(unrocked, t.w, t.h, true, GridNeighbors::Eight);
	std::vector<int> part(t.size(), -1);
	for (int i = 0; i < t.size(); ++i)
		if (bare[i])
		{
			if (part[whole[i]] < 0)
				part[whole[i]] = islands.labels[i];
			if (part[whole[i]] != islands.labels[i])
				return "A rock or the molten centre parts the land.";
		}
	// The torn edge is where the stone is: some must still stand against a cliff or a chip.
	if (context.request.option("stone-amount") >= 100)
	{
		std::vector<unsigned char> rock(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			rock[i] = L.terrain[i] == CLIFFS || L.terrain[i] == RIDGE_ROCK;
		const auto fromRock = stepsFrom(t, rock);
		bool quarry = std::find(rock.begin(), rock.end(), 1) == rock.end();
		for (int i = 0; i < t.size() && !quarry; ++i)
			quarry = fromRock[i] >= 0 && fromRock[i] <= 3 &&
					 game.map.getResource(t.remainderX(i), i / t.w).type == STONE;
		if (!quarry)
			return "No stone stands at the foot of the cliffs.";
	}
	// Every landing on a colony's land must lead somewhere.
	const auto landingSets = connectedRegions(L.landings, t.w, t.h, true, GridNeighbors::Eight);
	const auto walked = stepsFrom(t,
								  tileMask(t,
										   [&]
										   {
											   std::vector<int> all;
											   for (const auto &team : units)
												   all.insert(all.end(), team.begin(), team.end());
											   return all;
										   }()),
								  open);
	std::set<int> settled, wanted, reached;
	for (const auto &team : units)
		settled.insert(islands.labels[team[0]]);
	for (int i = 0; i < t.size(); ++i)
		if (L.landings[i] && bare[i] && settled.count(islands.labels[i]))
		{
			wanted.insert(landingSets[i]);
			if (walked[i] >= 0)
				reached.insert(landingSets[i]);
		}
	if (wanted != reached)
		return "A landing is closed off from the colonies.";
	const auto swimming = groundUnitTiles(game.map, true);
	const auto reach = stepsFrom(t, tileMask(t, units[0]), swimming);
	for (const auto &team : units)
		if (reach[team[0]] < 0)
			return "An island colony cannot reach its rivals even with swimming.";
	if (context.request.option("appetite") < 2)
		return walkFromFirstColony(game.map, context.request.nbTeams, "the bitten island", "")
			.error;
	return {};
}
} // namespace
WhoAteTheMapOptions::WhoAteTheMapOptions(const GenerationRequest &r)
	: appetite(r.option("appetite")), wheat(r.option("wheat-amount")),
	  wood(r.option("wood-amount")), stone(r.option("stone-amount")),
	  algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}
GeneratorDefinition whoAteTheMapDefinition()
{
	return {"who-ate-the-map",
			66,
			"Who Ate the Map?",
			5, // 5: about 25 algae tiles a colony
			false,
			{GeneratorControl::choice("appetite", "Appetite",
									  {"A Little Nibble", "Hungry", "Who Ate the Map?"}, 1)
				 .withSearchValues({0, 1, 2}),
			 // Random is appended last, so stored flavours keep their meaning.
			 GeneratorControl::choice(
				 "flavour", "Flavour",
				 {"Biscuit", "Lava cake", "Frosted bun", "Mint slice", "Random"}, kFlavours)
				 .withSearchValues({0, 1, 2, 3}),
			 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
			 GeneratorControl::percentage("wood-amount", "Wood amount"),
			 GeneratorControl::percentage("stone-amount", "Stone amount"),
			 GeneratorControl::percentage("algae-amount", "Algae amount"),
			 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
			generate,
			true,
			validateRequest,
			validateWorld,
			{"terrain:novelty", "style:tight-building", "water:dominant", "land:connected",
			 "access:open", "homes:open", "center:none", "fruit:scattered", "vegetation:moderate",
			 "economy:rich-wood", "layout:figurative", "feature:lakes", "feature:ocean",
			 "feature:islands", "feature:cliffs", "feature:snow", "feature:volcanic",
			 "feature:forest", "feature:novelty-shapes"}};
}
