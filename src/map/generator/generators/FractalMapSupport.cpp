// SPDX-License-Identifier: GPL-3.0-or-later
#include "field/Grid.h"
#include "PowerOfTwo.h"
#include "FractalMapSupport.h"
#include "Drawing.h"
#include "BalancedStarts.h"
#include "GenerationWorld.h"
#include "Growth.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Room.h"
#include "Settlements.h"
#include <algorithm>
#include <climits>
#include <numeric>
namespace FractalMaps
{
namespace
{
// Opening-game probes found food-limited colonies while their first inn upgraded.
// Move the swarm six tiles toward its contained wheat instead of enlarging crops
// into the building court. The full swarm still fits inside the 24x24 court; the
// timber bays beside the wheat stay reachable and are rechecked after workers are placed.
// This is an economic tuning offset, not a change to the neutral site selector.
constexpr int kStarterNorthOffset = 6;
// A tile the design has already given a purpose: a home module, a crossing, an objective court
// or a crop plot. Nothing laid later — a bed, a copse, a quarry, a spot of shore wheat — may sit on it.
bool claimed(const Layout &L, int i)
{
	return L.reserved[i] || L.crossings[i] || L.objectives[i] || L.wheat[i] || L.wood[i];
}
} // namespace

void initialize(Layout &L, const GenerationRequest &r)
{
	// Guard before shifting or allocating, including calls made outside the catalog.
	if (r.wDec < 7 || r.wDec > 9 || r.hDec < 7 || r.hDec > 9 || r.nbTeams < 2 || r.nbTeams > 8)
	{
		L.failure = "Fractal maps support 128–512 tiles per axis and 2–8 colonies.";
		return;
	}
	L.t = Torus(1 << r.wDec, 1 << r.hDec);
	L.terrain.assign(L.t.size(), GRASS);
	L.reserved.assign(L.t.size(), 0);
	L.wheat = L.wood = L.objectives = L.crossings = L.wheatShore = L.reserved;
}
bool reserveHomes(Layout &L, GenerationContext &context, const std::vector<Home> &preferred,
				  GenerationTelemetry *observations)
{
	const auto &t = L.t;
	// Hilbert retries use fresh deterministic search streams at each uniform order.
	// Send their existing counters to the parent report without sharing RNG state.
	auto &telemetry = observations ? *observations : context.telemetry;
	std::vector<Home> candidates;
	std::vector<Home> offered = preferred;
	if (offered.empty())
		for (int y = 0; y < t.h; y += 8)
			for (int x = 0; x < t.w; x += 8)
				offered.push_back({x, y});
	// Whole modules, including their external lane and beach margin, must be grass before
	// reservation. This rejects impossible layouts instead of erasing a fold after generation.
	for (Home site : offered)
	{
		const int x = site.x, y = site.y;
		bool fits = true;
		for (int dy = -kHomeHalf; fits && dy <= kHomeHalf; ++dy)
			for (int dx = -kHomeHalf; fits && dx <= kHomeHalf; ++dx)
				fits = L.terrain[t.at(x + dx, y + dy)] == GRASS;
		if (fits)
			candidates.push_back({x, y});
	}
	// Seeded traversal changes which equally roomy perimeter/pocket wins without introducing
	// sub-tile jitter that could turn a valid home into an occasional seed-dependent rejection.
	context.shuffle(candidates.begin(), candidates.end(), "fractal-home-search");
	std::vector<int> tiles;
	for (Home h : candidates)
		tiles.push_back(t.at(h.x, h.y));
	const auto selected =
		selectSeparatedSites(t, tiles, context.request.nbTeams, 2 * kHomeHalf + 4);
	std::vector<Home> best;
	for (int index : selected.indices)
		best.push_back(candidates[index]);
	telemetry.measure("fractal.homes.search-attempts", selected.attempts);
	telemetry.measure("fractal.homes.search-relaxation", 0);
	telemetry.measure("fractal.homes.candidates", candidates.size());
	telemetry.measure("fractal.homes.fitted", best.size());
	if (best.size() != size_t(context.request.nbTeams))
	{
		L.failure = "Cannot fit " + std::to_string(context.request.nbTeams) +
					" separated 56×56 home/farm modules on this terrain; enlarge the map or reduce "
					"colonies/folds/lake size.";
		return false;
	}
	// One spare module, when it fits without changing the terrain, lets the finished-
	// world scorer reject an exposed/poorly connected site. It becomes a real expansion
	// farm and building court, not unused candidate debris. Never lower recursion just
	// to obtain this optional spare; the requested colony count is the hard fit target.
	for (Home p : candidates)
	{
		bool separate = true;
		for (Home h : best)
			separate &= t.chebyshev(p.x, p.y, h.x, h.y) >= 2 * kHomeHalf + 4;
		if (separate)
		{
			best.push_back(p);
			break;
		}
	}
	telemetry.measure("fractal.homes.spare", int(best.size()) - context.request.nbTeams);
	L.homes = best;
	for (Home h : L.homes)
		fillRectangle(L.reserved, t, {h.x - 30, h.y - 30, h.x + 31, h.y + 31}, 1);
	return true;
}
bool overlapsHome(const Layout &L, RegionBounds bounds, int margin)
{
	for (int y = bounds.y0 - margin; y < bounds.y1 + margin; ++y)
		for (int x = bounds.x0 - margin; x < bounds.x1 + margin; ++x)
			if (L.reserved[L.t.at(x, y)])
				return true;
	return false;
}
const char *homeDesignName(HomeDesign design)
{
	static const char *const names[] = {"parterre", "horseshoe", "cloister", "four-beds"};
	return names[int(design)];
}
bool layHomeEconomies(Layout &L, GenerationContext &context)
{
	const auto &t = L.t;
	// One garden per map, drawn at every home: the design sets how much water waters each crop
	// and how far a worker walks to it, so colonies on one map must share it, but a map that
	// always drew the same stamp read as monotonous across games (maintainer review 2026-09-16).
	L.homeDesign = HomeDesign(context.bounded("fractal-home-design", unsigned(HomeDesign::Count)));
	context.telemetry.choice("fractal.homes.design", homeDesignName(L.homeDesign));
	for (Home h : L.homes)
	{
		// Every rectangle below is relative to the home's centre, half-open like fillRectangle.
		const auto at = [&](int x0, int y0, int x1, int y1)
		{ return RegionBounds{h.x + x0, h.y + y0, h.x + x1, h.y + y1}; };
		const auto paint = [&](TerrainType type, int x0, int y0, int x1, int y1)
		{ fillRectangle(L.terrain, t, at(x0, y0, x1, y1), type); };
		const auto crop = [&](bool timber, int x0, int y0, int x1, int y1)
		{
			fillRectangle(L.wheat, t, at(x0, y0, x1, y1), !timber);
			fillRectangle(L.wood, t, at(x0, y0, x1, y1), timber);
		};
		// A pure-sand aisle through a crop bed limits patch width and guarantees access even after
		// every eligible crop tile has filled in. Aisles stop at the crops: run through the water
		// as well and one long canal becomes several short ponds, which waters the same crops
		// less and reads as a sand grid.
		const auto clearCrops = [&](int x0, int y0, int x1, int y1)
		{
			fillRectangle(L.wheat, t, at(x0, y0, x1, y1), 0);
			fillRectangle(L.wood, t, at(x0, y0, x1, y1), 0);
		};
		const auto aisle = [&](int x0, int y0, int x1, int y1)
		{
			paint(SAND, x0, y0, x1, y1);
			clearCrops(x0, y0, x1, y1);
		};
		// A square bed: a sand cap two corners wide, grass inside it, and a pool whose beach the
		// shoreline pass takes out of the innermost grass row, leaving crops all round it.
		const auto bed = [&](bool timber, int x0, int y0, int side)
		{
			paint(SAND, x0, y0, x0 + side, y0 + side);
			paint(GRASS, x0 + 2, y0 + 2, x0 + side - 2, y0 + side - 2);
			crop(timber, x0 + 2, y0 + 2, x0 + side - 3, y0 + side - 3);
			paint(WATER, x0 + 6, y0 + 6, x0 + side - 6, y0 + side - 6);
			clearCrops(x0 + 5, y0 + 5, x0 + side - 5, y0 + side - 5);
		};
		// Construction ground is 24×24 pure tiles (25×25 corners), surrounded by two
		// corners of sand. The ring stops resource spread while remaining walkable;
		// its northern side opens onto the service apron below.
		switch (L.homeDesign)
		{
		case HomeDesign::Parterre:
		{
			// A long wheat frontage lets several workers harvest without queuing at a single
			// deposit. Water is behind the crops, the home is in front. Crop plots have their
			// own sand cap, so renewable supplies cannot engulf the construction district.
			// Two corners of sand on every side of each water strip, matching the flanks and the
			// width of a garden path: a one-corner rim on the water side read as a thinner,
			// notched border.
			paint(SAND, -26, -29, 27, -12);
			paint(WATER, -24, -27, 25, -22);
			paint(GRASS, -24, -20, 25, -14);
			crop(false, -23, -19, 24, -15);
			// Keep timber in the two outer bays beside the wheat. Saved-state probes
			// showed an inn could be 26 walking tiles from the southern timber plot:
			// its sole feeding service closed for an upgrade, then hungry workers
			// could not finish the long wood deliveries. Nearby wood shortens that
			// construction trip without giving free buildings or changing AI policy.
			// The two-corner sand aisles separate these bays from the two inner wheat
			// beds, so later forest growth cannot replace their grain.
			crop(true, -23, -19, -16, -15);
			crop(true, 18, -19, 24, -15);
			// The southern plot is wheat too: a home's renewable timber is the two bays above,
			// and the rest comes from copses and timber bank plots out on the map, so a colony
			// that wants to build big has a reason to leave home. Five rows of water, matching
			// the northern strip: two rows fed the plot slowly and left the south of every
			// module looking dry. Crops regrow at a rate set by how much water is near them, so
			// the width of this strip is the plot's supply.
			paint(SAND, -26, 17, 27, 31);
			paint(WATER, -24, 24, 25, 29);
			paint(GRASS, -24, 19, 25, 24);
			crop(false, -23, 20, 24, 23);
			for (int offset : {-16, 0, 16})
			{
				aisle(offset, -21, offset + 2, -12);
				aisle(offset, 17, offset + 2, 24);
			}
			L.quarryX = 20;
			L.quarryY = -3;
			break;
		}
		case HomeDesign::Horseshoe:
		{
			// One canal bent round three sides of the court, with its crops on the inside of the
			// bend, and the south left as lawn. The arms end in timber, the rest is wheat.
			// The canal is narrower than a parterre's and keeps two corners of lawn outside its
			// sand: a home in a tight pocket of the map builds its first expansion on the ground
			// round the module's edge, and a canal out to the rim left it none within a day's walk.
			paint(SAND, -27, -27, 28, -12);
			paint(SAND, 15, -12, 28, 24);
			paint(SAND, -27, -12, -14, 24);
			paint(SAND, 13, 17, 15, 22);
			paint(SAND, -14, 17, -12, 22);
			paint(WATER, -25, -25, 26, -22);
			paint(WATER, 23, -22, 26, 22);
			paint(WATER, -25, -22, -22, 22);
			paint(GRASS, -20, -20, 21, -14);
			paint(GRASS, 15, -14, 21, 20);
			paint(GRASS, -20, -14, -14, 20);
			crop(false, -19, -19, 20, -15);
			crop(false, 16, -15, 20, 19);
			crop(false, -19, -15, -15, 19);
			crop(true, 16, 11, 20, 19);
			crop(true, -19, 11, -15, 19);
			for (int offset : {-10, 0, 10})
				aisle(offset, -21, offset + 2, -12);
			for (int offset : {-6, 8})
			{
				aisle(15, offset, 21, offset + 2);
				aisle(-20, offset, -14, offset + 2);
			}
			// A causeway north across the bend: colonies start by the service apron, and on a
			// crowded map the way round by the lawn left too little ground within a day's walk.
			aisle(-1, -27, 2, -14);
			L.quarryX = 6;
			L.quarryY = 21;
			break;
		}
		case HomeDesign::Cloister:
		{
			// A canal all the way round, crops on its inner bank, and a sand causeway across it on
			// each side. Two corners of lawn stay outside the canal's sand, as round a horseshoe.
			// The quarry is the well in a corner of the court: nowhere else inside is dry ground.
			paint(SAND, -27, -27, 28, 28);
			paint(WATER, -25, -25, 26, -22);
			paint(WATER, -25, 24, 26, 26);
			paint(WATER, 23, -22, 26, 24);
			paint(WATER, -25, -22, -22, 24);
			paint(GRASS, -20, -20, 21, -14);
			paint(GRASS, -20, 17, 21, 22);
			paint(GRASS, 15, -14, 21, 17);
			paint(GRASS, -20, -14, -14, 17);
			crop(false, -19, -19, 20, -15);
			crop(false, -19, 18, 20, 21);
			crop(false, 16, -15, 20, 18);
			crop(false, -19, -15, -15, 18);
			crop(true, 16, 10, 20, 21);
			crop(true, -19, 10, -15, 21);
			for (int offset : {-10, 0, 10})
				aisle(offset, -21, offset + 2, -12);
			for (int offset : {-12, 11})
				aisle(offset, 17, offset + 2, 23);
			for (int offset : {-8, 8})
			{
				aisle(15, offset, 21, offset + 2);
				aisle(-20, offset, -14, offset + 2);
			}
			// Causeways: three corners of sand straight across water, bank and crops, one on each
			// side, so the colony by the service apron has a way straight out.
			aisle(-1, -27, 2, -14);
			aisle(-1, 17, 2, 28);
			aisle(15, 0, 28, 3);
			aisle(-27, 0, -14, 3);
			L.quarryX = -12;
			L.quarryY = 12;
			break;
		}
		case HomeDesign::FourBeds:
		{
			// A short canal feeds the wheat along the service apron; a square pool bed stands in
			// each corner of the module, one of them timber, and the flanks and the south between
			// the beds stay lawn.
			paint(SAND, -13, -29, 14, -12);
			paint(WATER, -11, -27, 12, -22);
			paint(GRASS, -11, -20, 12, -14);
			crop(false, -10, -19, 11, -15);
			aisle(0, -21, 2, -12);
			bed(false, -29, -29, 16);
			bed(false, 14, -29, 16);
			bed(false, -29, 14, 16);
			bed(true, 14, 14, 16);
			L.quarryX = 6;
			L.quarryY = 21;
			break;
		}
		default:
			break;
		}
		paint(SAND, -14, -12, 15, 17);
		paint(GRASS, -12, -10, 13, 15);
		// Food-service buildings need to hug the grain, especially policies that
		// require an upgraded inn footprint within one tile of harvestable wheat, so
		// a grass apron runs straight off the wheat bed: five clear rows fit a 3x3 inn
		// (or a 4x4 swarm) against the grain. Wheat may grow over the apron, as farmland
		// does, but never into the construction court: a single row of sand corners
		// along the apron's foot makes the two tile rows either side of it unplantable,
		// which no crop can extend across. The court loses only its top row, which lies
		// inside the building grid's inset margin. Terrain is the only containment: generated
		// maps may not use the saved no-growth flag, which belongs to hand-made scenarios.
		paint(GRASS, -12, -15, 13, -9);
		paint(SAND, -14, -10, 15, -9);
		// Reserve the quarry before drawing the promenades.
		fillRectangle(L.objectives, t, at(L.quarryX, L.quarryY, L.quarryX + 2, L.quarryY + 3), 1);
	}
	// Grass may never touch water: the engine's terrain model expects a beach between them,
	// and without one the shoreline renders as a hard edge that reads as a bug. Everything
	// stamped after this call needs its own pass, which is why both maps finish their design
	// with one.
	layBeaches(L.terrain, t);
	// Every design must keep its crops inside its own sand: growth follows pure grass in eight
	// directions, so a crop that can reach past the module's reservation would, given time, cover
	// the meadow. Checked on the design, before anything else is laid round the homes.
	const auto grass = pureTiles(L.terrain, t, GRASS);
	std::vector<unsigned char> crops(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		crops[i] = grass[i] && (L.wheat[i] || L.wood[i]);
	const auto spread = floodFrom(t, crops, grass);
	for (int i : spread.visited)
		if (!L.reserved[i])
		{
			L.failure = std::string("The ") + homeDesignName(L.homeDesign) +
						" home garden lets its crops grow out past its sand.";
			return false;
		}
	return true;
}
bool gardenFits(const Layout &L, RegionBounds b, int margin)
{
	for (int y = b.y0 - margin; y < b.y1 + margin; ++y)
		for (int x = b.x0 - margin; x < b.x1 + margin; ++x)
		{
			const int i = L.t.at(x, y);
			if (L.terrain[i] != GRASS || claimed(L, i))
				return false;
		}
	return true;
}

void stampCrossings(Layout &L, const CrossingSelection &selection, GenerationContext &context)
{
	for (size_t k = 0; k < selection.selected.size(); ++k)
	{
		const auto &c = selection.selected[k];
		// Seven terrain vertices across yields at least six traversable tiles.
		strokePath(L.crossings, L.t, {{c.from.x, c.from.y, 3.5}, {c.to.x, c.to.y, 3.5}});
		context.telemetry.measure("fractal.crossing.benefit-estimate", selection.benefits[k], c.id);
		context.telemetry.measure("fractal.crossing.level", c.level, c.id);
	}
	for (int i = 0; i < L.t.size(); ++i)
		if (L.crossings[i] && L.terrain[i] == WATER)
			L.terrain[i] = SAND;
	context.telemetry.measure("fractal.crossings.mandatory", selection.mandatory);
	context.telemetry.measure("fractal.crossings.local", selection.local);
	context.telemetry.measure("fractal.crossings.major", selection.major);
	context.telemetry.measure("fractal.crossings.local-shortfall", selection.localShortfall);
	context.telemetry.measure("fractal.crossings.major-shortfall", selection.majorShortfall);
}

bool furnishAndSettle(GenerationWorld &game, GenerationContext &context, const Layout &L)
{
	const auto &t = L.t;
	GenerationMap &map = game.map;
	context.stage = "fractal terrain and contained farms";
	writeVertices(map, L.terrain);

	const int wheatAmount = context.request.option("wheat-amount"),
			  woodAmount = context.request.option("wood-amount");
	// Starter minima live only on their contained renewable plots. Amount controls change
	// how fully those plots begin stocked; no global emergency planter may create crops on
	// the home or cut an undesigned route. Later growth can fill the same fixed plot area.
	for (int i = 0; i < t.size(); ++i)
	{
		const int type = L.wheat[i] ? WHEAT : L.wood[i] ? WOOD : -1;
		if (type < 0 || !map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, type))
			continue;
		const int amount = type == WHEAT ? wheatAmount : woodAmount;
		const int density =
			L.reserved[i] ? std::min(100, 50 + amount / 6) : std::min(100, amount / 3);
		if (int(context.bounded("fractal-farm-stock", 100)) < density)
			map.setResourceByIndex(t.remainderX(i), i / t.w, type, 1);
	}
	for (Home h : L.homes)
	{
		// Quarry is outside the farm plots, on lawn the design leaves dry (in a cloister, whose
		// canal leaves no lawn, it is the well in a corner of the court). A 2×3 patch
		// has multiple gathering edges but does not make a wall. This opening minimum is
		// deliberately retained at zero stone amount, like the renewable food and wood.
		for (int y = L.quarryY; y < L.quarryY + 3; ++y)
			for (int x = L.quarryX; x < L.quarryX + 2; ++x)
				map.setResourceByIndex(t.x(h.x + x), t.y(h.y + y), STONE, 1);
	}
	// Ambient deposits stay in designated objective courts. This prevents high resource
	// sliders from turning the map's open land lanes into transient resource walls.
	for (int i = 0; i < t.size(); ++i)
	{
		if (!L.objectives[i] || L.reserved[i] || L.crossings[i] ||
			!clearGround(map, t.remainderX(i), i / t.w))
			continue;
		const int x = t.remainderX(i), y = i / t.w;
		if (x % 8 >= 3 || y % 8 >= 3)
			continue; // permanent gathering lanes between 3×3 patches
		// All three fruits and nothing else. A court sits on the central island or beside a
		// crossing — the places both sides have to come to — and fruit is what an inn turns
		// into a reason to hold ground, so this is where it belongs rather than sprinkled
		// over the whole map. Stone goes out to the quarries below instead.
		const int type = CHERRY + ((x / 8) + (y / 8)) % 3;
		// Full at the default amount: at a third, a court holding forty tiles of fruit across a
		// whole map was not a prize anyone crosses a bridge for.
		if (int(context.bounded("fractal-objectives", 100)) < context.request.option("fruit-amount"))
			map.setResourceByIndex(x, y, type, 1);
	}
	// Spots of wheat along the shore of the water the design names — Hilbert's river,
	// Gardens' central lake — so the banks of the map's centrepiece carry food of their own.
	// A spot is a 3x3 of wheat right against the beach, at least a court's width from the
	// next, and never on anything the design owns. It grows and spreads like any farmland:
	// how fast wheat regrows depends on how much water its random probe finds, so a spot
	// laid back from the shore barely grew, and the beaches and paths round it are sand, so
	// it can spread along the bank without shutting a route.
	{
		const auto nearShore = dilate(t, L.wheatShore, 4);
		std::vector<int> centres;
		const int spacing = 20;
		for (int i = 0; i < t.size(); ++i)
		{
			if (!nearShore[i] || L.wheatShore[i])
				continue;
			const int cx = t.remainderX(i), cy = i / t.w;
			bool clear = true;
			for (int dy = -1; clear && dy <= 1; ++dy)
				for (int dx = -1; clear && dx <= 1; ++dx)
				{
					const int x = t.x(cx + dx), y = t.y(cy + dy), j = t.at(x, y);
					clear = map.terrainSupportsResourceAtByIndex(x, y, WHEAT) && clearGround(map, x, y) && !claimed(L, j);
				}
			if (!clear)
				continue;
			bool apart = true;
			for (const int c : centres)
				apart &= t.chebyshev(cx, cy, t.remainderX(c), c / t.w) >= spacing;
			if (apart)
				centres.push_back(i);
		}
		int planted = 0;
		for (const int c : centres)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int x = t.x(t.remainderX(c) + dx), y = t.y(c / t.w + dy);
					if (int(context.bounded("fractal-shore-wheat", 100)) >=
						context.request.option("wheat-amount"))
						continue;
					map.setResourceByIndex(x, y, WHEAT, 1);
					++planted;
				}
		context.telemetry.measure("fractal.shore-wheat.spots", int(centres.size()));
		context.telemetry.measure("fractal.shore-wheat.tiles", planted);
	}
	// Outside the courts and plots the open land once carried nothing at all, which is most of
	// why these two maps measured barren beside every other landscape: a quarter the resource
	// tiles of the median map, and three quarters of the ground bare. It carries timber on the
	// same 8-lattice the courts use, so 3x3 copses always alternate with permanent gathering
	// lanes and no slider can build a wall across the land. Timber only: stone belongs at the
	// quarries, fruit in the contested courts, and food inside the contained plots and along the
	// shore. Scattering all three everywhere read as confetti rather than as somewhere with
	// places worth going.
	// The growth field of the finished terrain, water from beds, plots and lakes included.
	const auto dryGround = Fertility::forMap(map, false);
	int ambientTiles = 0;
	for (int i = 0; i < t.size(); ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		if (claimed(L, i))
			continue;
		// Only on dry ground, where the growth probe can never find water: a copse there
		// cannot extend, so it stays the size it was planted. On fertile ground a scattered
		// copse is a forest with a delay — one 50,000-tick game grew the fractal maps to a
		// third wood. Generated maps may not hold it back with the saved no-growth flag, so
		// where the ground is fertile there is simply no copse.
		if (dryGround.at(x, y) != 0)
			continue;
		// 3x3 patches with five clear tiles between them, the same lattice the objective
		// courts use: a patch costs building anchors as well as giving resources, and the
		// gaps are what keep a module's expansion room and the walking lanes open.
		if (x % 8 >= 3 || y % 8 >= 3 || !clearGround(map, x, y))
			continue;
		// One cell of the lattice in eight, scattered rather than gridded: dense enough to
		// read as woods on the way somewhere, sparse enough that the land between the
		// design's features still looks like land. Every other cell put five times as much
		// timber on the map as food, and even at half that it read as sprinkled everywhere.
		if (((x / 8) * 3 + (y / 8) * 7) % 8)
			continue;
		if (int(context.bounded("fractal-ambient", 100)) >= context.request.option("wood-amount"))
			continue;
		map.setResourceByIndex(x, y, WOOD, 1);
		++ambientTiles;
	}
	context.telemetry.measure("fractal.ambient.deposit-tiles", ambientTiles);
	// Stone is the one thing worth a journey. Rather than a patch every eight tiles, a handful
	// of real quarries go as far from every home as the map allows: the ground between homes
	// on a torus, which is also the ground you have to hold to work them. Each is a clump the
	// size of a building court, and the six-tile opening quarry inside every module is what
	// keeps a colony from being stuck before it gets there.
	std::vector<int> quarries;
	const int wanted = 2 + context.request.nbTeams / 2;
	for (int round = 0; round < wanted; ++round)
	{
		int best = -1, bestScore = -1;
		for (int y = 4; y < t.h; y += 8)
			for (int x = 4; x < t.w; x += 8)
			{
				const int i = t.at(x, y);
				if (claimed(L, i) || !clearGround(map, x, y) || !map.terrainSupportsResourceAtByIndex(x, y, STONE))
					continue;
				int score = INT_MAX;
				for (Home h : L.homes)
					score = std::min(score, t.chebyshev(x, y, h.x, h.y));
				for (int other : quarries)
					score = std::min(score, t.chebyshev(x, y, t.remainderX(other), other / t.w));
				if (score > bestScore)
				{
					bestScore = score;
					best = i;
				}
			}
		if (best < 0 || bestScore < 24)
			break;
		quarries.push_back(best);
	}
	int quarryStone = 0;
	for (const int site : quarries)
	{
		const int cx = t.remainderX(site), cy = site / t.w;
		for (int dy = -4; dy <= 4; ++dy)
			for (int dx = -4; dx <= 4; ++dx)
			{
				// A rounded clump, and never on a lane the design owns.
				if (dx * dx + dy * dy > 20)
					continue;
				const int x = t.x(cx + dx), y = t.y(cy + dy), i = t.at(x, y);
				if (claimed(L, i) || !map.terrainSupportsResourceAtByIndex(x, y, STONE) || !clearGround(map, x, y))
					continue;
				if (int(context.bounded("fractal-quarries", 100)) >=
					context.request.option("stone-amount"))
					continue;
				map.setResourceByIndex(x, y, STONE, 1);
				++quarryStone;
			}
	}
	// Stone never extends (its resource type is not expendable), so a quarry needs nothing to
	// keep it the size it was placed.
	context.telemetry.measure("fractal.quarries.placed", int(quarries.size()));
	context.telemetry.measure("fractal.quarries.stone-tiles", quarryStone);
	if (!quarries.empty())
	{
		int nearest = INT_MAX;
		for (const int site : quarries)
			for (Home h : L.homes)
				nearest = std::min(nearest, t.chebyshev(t.remainderX(site), site / t.w, h.x, h.y));
		context.telemetry.measure("fractal.quarries.nearest-home-distance", nearest);
	}
	seedAlgae(map, context, t, "fractal-algae", context.request.option("algae-amount"),
			  AlgaeBand::anyWater(100));

	context.stage = "fractal finished-terrain start evaluation";
	context.telemetry.measure("fractal.homes.starter-north-offset", kStarterNorthOffset);
	const auto open = groundUnitTiles(map);
	const auto anchors = buildAnchors(t, buildableTiles(map));
	const auto fertility = Fertility::forMap(map, false);
	const auto swimming = groundUnitTiles(map, true);
	std::vector<double> quality(L.homes.size(), 0);
	std::vector<std::vector<int>> contacts(L.homes.size(), std::vector<int>(L.homes.size(), -1));
	std::vector<int> order(L.homes.size());
	std::iota(order.begin(), order.end(), 0);
	// Evaluate actual resources, buildability and expansion before the team deal. Reservations
	// already guarantee geometry; this is a hard viability check, not a seed-selection retry.
	for (size_t h = 0; h < L.homes.size(); ++h)
	{
		const Home home = L.homes[h];
		const auto walk =
			floodFrom(t, tileMask(t, {t.at(home.x, home.y - kStarterNorthOffset)}), open);
		const auto swim =
			stepsFrom(t, tileMask(t, {t.at(home.x, home.y - kStarterNorthOffset)}), swimming);
		for (size_t other = 0; other < L.homes.size(); ++other)
		{
			const Home target = L.homes[other];
			const int tile = t.at(target.x, target.y - kStarterNorthOffset);
			contacts[h][other] = walk.steps[tile];
			if (walk.steps[tile] < 0 || swim[tile] < 0)
			{
				context.detail = "A candidate home is disconnected on finished terrain.";
				return false;
			}
			context.telemetry.measure("fractal.home.walk-contact", walk.steps[tile], int(h));
			context.telemetry.measure("fractal.home.swim-contact", swim[tile], int(h));
		}
		auto frontage = materialFrontages(map, walk, 48, true);
		const int wheat = frontage[MaterialId::Food].edges, wood = frontage[MaterialId::Wood].edges;
		const int quarry = frontage[MaterialId::Stone].edges;
		const int renewableWheat = frontage[MaterialId::Food].renewableEdges;
		const int renewableWood = frontage[MaterialId::Wood].renewableEdges;
		int expansion = 0;
		for (int i : walk.visited)
			if (walk.steps[i] <= 48 && !L.reserved[i] && anchors[i])
				++expansion;
		context.telemetry.measure("fractal.home.wheat-frontage", wheat, int(h));
		context.telemetry.measure("fractal.home.wood-frontage", wood, int(h));
		context.telemetry.measure("fractal.home.expansion-anchors", expansion, int(h));
		context.telemetry.measure("fractal.home.renewable-wheat-frontage", renewableWheat, int(h));
		context.telemetry.measure("fractal.home.renewable-wood-frontage", renewableWood, int(h));
		// Saturation points are tuning weights, not resource guarantees: food
		// gets a broader frontage target (100 edges) than timber (60), while
		// 500 expansion anchors is roughly one generous nearby meadow. Multiple
		// edges can border the same crop; this measures harvesting frontage.
		quality[h] = std::min(1.0, renewableWheat / 100.0) + std::min(1.0, renewableWood / 60.0) +
					 std::min(1.0, expansion / 500.0);
		if (!wheat || !wood || !quarry || !renewableWheat || !renewableWood || expansion < 16)
		{
			std::string lacking;
			for (const auto &[missing, name] :
				 {std::pair{!wheat || !renewableWheat, " food"}, {!wood || !renewableWood, " wood"},
				  {!quarry, " quarry"}, {expansion < 16, " expansion room"}})
				if (missing)
					lacking += name;
			context.detail = "Home " + std::to_string(h) + " lacks reachable" + lacking + ".";
			return false;
		}
	}
	// Exhaust the at-most-nine ways to omit the spare. Maximize the weakest finished
	// economy, then penalize uneven contact distances. Saturated room/resource terms
	// prevent a vast empty meadow from compensating for poor food access. These are
	// bounded design heuristics, not a claim of statistical fairness or human fun.
	if (order.size() > size_t(context.request.nbTeams))
	{
		int omitted = -1;
		double bestScore = -1e30;
		for (size_t skip = 0; skip < order.size(); ++skip)
		{
			double worst = 3;
			int closest = INT_MAX, longest = 0;
			for (size_t a = 0; a < order.size(); ++a)
				if (a != skip)
				{
					worst = std::min(worst, quality[a]);
					int contact = INT_MAX;
					for (size_t b = 0; b < order.size(); ++b)
						if (b != a && b != skip)
							contact = std::min(contact, contacts[a][b]);
					closest = std::min(closest, contact);
					longest = std::max(longest, contact);
				}
			// A 128-step disparity costs one whole saturated economy term. Use
			// tile distances rather than map percentages so rectangles and seam
			// routes are judged by the journey workers actually have to make.
			const double score = worst - (longest - closest) / 128.0;
			if (score > bestScore)
			{
				bestScore = score;
				omitted = int(skip);
			}
		}
		context.telemetry.measure("fractal.homes.omitted-site", omitted);
		order.erase(order.begin() + omitted);
	}
	context.shuffle(order.begin(), order.end(), "fractal-team-deal");
	for (int team = 0; team < context.request.nbTeams; ++team)
	{
		game.addTeam();
		const Home h = L.homes[order[team]];
		std::vector<unsigned char> home(t.size(), 0);
		fillRectangle(home, t, {h.x - 12, h.y - 10, h.x + 12, h.y + 14}, 1);
		if (!placeSettlement(game, context, team, home,
							 {t.x(h.x - 2), t.y(h.y - 2 - kStarterNorthOffset)},
							 "fractal-settlements"))
			return false;
		context.telemetry.measure("fractal.home.team", team, order[team]);
	}
	return true;
}
std::string validate(const GenerationWorld &game, const GenerationContext &context, const Layout &L)
{
	if (const auto error = designMismatch(L, game.map, "fractal map"); !error.empty())
		return error;
	const GenerationMap &map = game.map;
	const auto &t = L.t;
	const auto walk = walkFromFirstColony(map, context.request.nbTeams, "fractal land",
										  "over the designed routes");
	if (!walk.error.empty())
		return walk.error;
	const auto finishedOpen = groundUnitTiles(map);
	for (size_t team = 0; team < walk.workers.size(); ++team)
	{
		const auto access = floodFrom(t, tileMask(t, walk.workers[team]), finishedOpen, 32);
		auto frontage = materialFrontages(map, access, 32);
		if (!frontage[MaterialId::Food].edges || !frontage[MaterialId::Wood].edges || !frontage[MaterialId::Stone].edges)
			return "Colony " + std::to_string(team) +
				   " lost opening resource access after settlement.";
	}
	// Over-approximate all future crop spread by flooding every pure-grass tile from
	// today's wheat/wood. Ignore buildings in this flood: even demolition must not let
	// crops enter a home court. Sand caps must contain the components geometrically.
	const auto spread = cropSpreadEnvelope(map).steps;
	for (Home h : L.homes)
		for (int y = -10; y < 14; ++y)
			for (int x = -12; x < 12; ++x)
				if (spread[t.at(h.x + x, h.y + y)] >= 0)
					return "A farm's grass component can spread into its home construction court.";
	// Validate complete nonoverlapping 4×4 buildings on a six-tile grid, with two-tile
	// circulation between them. Units can move away; buildings and deposits cannot. This
	// is a feasible arrangement, rather than counting overlapping placement anchors.
	const auto buildable = potentialBuildingTiles(map);
	for (size_t k = 0; k < L.homes.size(); ++k)
	{
		const Home h = L.homes[k];
		const BuildingGrid grid{{h.x - 12, h.y - 10, h.x + 12, h.y + 14}, 4, 4, 2, 1};
		const auto arrangement =
			arrangeBuildingGrid(t, buildable, finishedOpen, grid, {t.at(h.x - 13, h.y)});
		if (!arrangement.failure.empty() || arrangement.footprints.size() < 10)
			return "Home " + std::to_string(k) +
				   " cannot fit ten separate buildings with circulation: " + arrangement.failure;
		// Barracks/swimming training buildings grow from 4x4 to 6x6 around
		// their engine-defined centre (BuildingTypesUpgrade.cpp, decLeft/Top=-3).
		// Check an alternative layout reserving the full upgraded envelopes, not
		// ten 4x4 anchors whose two-tile gaps upgrades would consume. Six such
		// cells can host a mixed core of inns, schools and training buildings;
		// smaller initial footprints stay inside their reserved future envelopes.
		const BuildingGrid serviceGrid{{h.x - 13, h.y - 16, h.x + 13, h.y - 10}, 3, 3, 2, 1};
		const auto service = arrangeBuildingGrid(t, buildable, finishedOpen, serviceGrid,
												 {t.at(h.x - 13, h.y - 12)});
		if (!service.failure.empty() || service.footprints.size() < 2)
			return "Home " + std::to_string(k) + " lacks two accessible grown-inn service pads.";
		const BuildingGrid upgradeGrid{grid.bounds, 6, 6, 2, 1};
		const auto upgrades =
			arrangeBuildingGrid(t, buildable, finishedOpen, upgradeGrid, {t.at(h.x - 13, h.y)});
		if (!upgrades.failure.empty() || upgrades.footprints.size() < 6)
			return "Home " + std::to_string(k) +
				   " cannot fit six complete upgrade envelopes with circulation: " +
				   upgrades.failure;
	}
	// Crossings reserve terrain vertices. The walking footprint consists of
	// cells with at least two crossing corners; a lone boundary corner is a
	// water-majority fringe, not part of the designed lane. Check every cell
	// of that footprint, in addition to the finished-world connectivity above.
	for (int i = 0; i < t.size(); ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		const unsigned crossingCorners = unsigned(L.crossings[i] != 0) +
			unsigned(L.crossings[t.at(x + 1, y)] != 0) +
			unsigned(L.crossings[t.at(x, y + 1)] != 0) +
			unsigned(L.crossings[t.at(x + 1, y + 1)] != 0);
		if (crossingCorners >= 2 && !map.terrainPropertiesAt(x, y).walkable)
			return "A designed crossing was lost at (" + std::to_string(x) + "," +
				   std::to_string(y) + ") during terrain rasterization.";
	}
	return "";
}
std::vector<GeneratorControl> resourceControls()
{
	return {GeneratorControl::percentage("wheat-amount", "Wheat amount"),
			GeneratorControl::percentage("wood-amount", "Wood amount"),
			GeneratorControl::percentage("stone-amount", "Stone amount"),
			GeneratorControl::percentage("algae-amount", "Algae amount"),
			GeneratorControl::percentage("fruit-amount", "Fruit amount")};
}
} // namespace FractalMaps
