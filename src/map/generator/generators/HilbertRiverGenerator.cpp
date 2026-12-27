// SPDX-License-Identifier: GPL-3.0-or-later
#include "HilbertRiverGenerator.h"
#include "FractalMapSupport.h"
#include "Drawing.h"
#include "Morphology.h"
#include "GenerationWorld.h"
#include <algorithm>
#include <cmath>
using namespace FractalMaps;
namespace
{
struct RiverOptions
{
	int depth, width, spacing, local, major;
	explicit RiverOptions(const GenerationRequest &r)
		: depth(r.option("maximum-fold-depth")), width(r.option("river-width")),
		  spacing(r.option("minimum-land-spacing")), local(r.option("local-crossings")),
		  major(r.option("major-shortcuts"))
	{
	}
};
// Cell centres and the fold endpoints of a default 64-tile reach sit
// halfway between the principal avenues. The border repeat divides the
// shortest possible reach, so a turn never leaves a partial panel.
constexpr int avenuePitch = 64;
constexpr int borderPitch = 16;

// A knot garden is read from the centre out: a scalloped pool, a cream
// surround, four floral quarters and an octagonal frame.
void knotGarden(Layout &L, int cx, int cy, int r)
{
	const auto &t = L.t;
	for (int y = -r; y <= r; ++y)
		for (int x = -r; x <= r; ++x)
		{
			const int a = std::abs(x), b = std::abs(y);
			const int outer = std::max(a, b), inner = std::min(a, b);
			const int edge = std::min(r - outer, 2 * r - r / 2 - a - b);
			if (edge < 0)
				continue;
			const int i = t.at(cx + x, cy + y);
			const int lobe =
				std::min((outer - r / 4) * (outer - r / 4) + inner * inner, a * a + b * b);
			const int pool = std::max(2, r / 5);
			if (r >= 10 && lobe <= pool * pool)
				L.terrain[i] = WATER;
			else if (r < 10 && outer + inner <= 4)
				L.terrain[i] = outer + inner <= 2 ? TRAIL : DIRT;
			else if ((r >= 10 && lobe <= (pool + 2) * (pool + 2)) || edge == 0)
				L.terrain[i] = SAND;
			else if (edge <= 1)
				L.terrain[i] = DIRT;
			else if (inner == 0 || (r >= 14 && a == b))
				L.terrain[i] = SAND;
			else
			{
				L.terrain[i] = LOAM;
				const int u = std::abs(2 * x + 1), v = std::abs(2 * y + 1);
				(std::max(u, v) >= 2 * r - 6 && std::min(u, v) >= 6 ? L.wood : L.wheat)[i] = 1;
			}
		}
}

// The two banks use the same centres. Fit the shorter bed or leave a blank
// on the axis before covering a bridge approach, a home or an orchard.
bool bankPanel(Layout &L, int cx, int cy, int rx, int ry)
{
	// Protect a four-tile expansion strip even if the planting itself fits.
	const RegionBounds box{cx - rx, cy - ry, cx + rx + 1, cy + ry + 1};
	if (!gardenFits(L, box) || overlapsHome(L, box, 4))
		return false;
	for (int y = -ry; y <= ry; ++y)
		for (int x = -rx; x <= rx; ++x)
		{
			const int a = std::abs(x), b = std::abs(y);
			if (a + b > rx + ry - 2)
				continue;
			const int i = L.t.at(cx + x, cy + y);
			if (a + b <= 1)
				L.terrain[i] = DIRT;
			else if (a == rx || b == ry || a + b == rx + ry - 2)
				L.terrain[i] = SAND;
			else
			{
				L.terrain[i] = LOAM;
				// Evaluate the tile centre so timber frames both ends equally.
				(std::max(std::abs(2 * x + 1), std::abs(2 * y + 1)) >= 9 ? L.wood : L.wheat)[i] = 1;
			}
		}
	return true;
}

int canalBorders(Layout &L, const HilbertPath &path, int width)
{
	int beds = 0;
	const int bank = (width + 1) / 2 + 1;
	for (const auto &s : path.segments)
	{
		const int dx = (s.to.x > s.from.x) - (s.to.x < s.from.x);
		const int dy = (s.to.y > s.from.y) - (s.to.y < s.from.y);
		const int length = int(std::abs(s.to.x - s.from.x) + std::abs(s.to.y - s.from.y));
		for (int step = borderPitch / 2; step < length; step += borderPitch)
			for (int side : {-1, 1})
				for (int half : {5, 3})
				{
					const int offset = side * (bank + half);
					const int x = int(s.from.x) + dx * step - dy * offset;
					const int y = int(s.from.y) + dy * step + dx * offset;
					if (bankPanel(L, x, y, dx ? 6 : half, dy ? 6 : half))
					{
						++beds;
						break;
					}
				}
	}
	return beds;
}

void layAvenues(Layout &L)
{
	const auto &t = L.t;
	// Unbuildable sand can split the only strip of expansion land on a
	// crowded map. Pave the approaches within six steps of the estates.
	const auto apron = dilate(t, L.reserved, 6);
	const auto quay = dilate(t, L.wheatShore, 2);
	const auto axisDistance = [](int x)
	{ return std::min(x % avenuePitch, avenuePitch - x % avenuePitch); };
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
		{
			const int i = t.at(x, y);
			if (L.terrain[i] != GRASS || L.wheat[i] || L.wood[i])
				continue;
			const int distance = std::min(axisDistance(x), axisDistance(y));
			if (distance > 3)
			{
				if (quay[i] && !L.objectives[i])
					L.terrain[i] = DIRT;
				continue;
			}
			if (L.reserved[i])
			{
				// The four detached beds leave the sides of the court open.
				const int extent = L.homeDesign == HomeDesign::FourBeds ? 16 : kHomeHalf;
				if (L.objectives[i] ||
					std::any_of(L.homes.begin(), L.homes.end(),
								[&](Home h) { return t.chebyshev(x, y, h.x, h.y) < extent; }))
					continue;
			}
			L.terrain[i] = distance <= 1 ? (apron[i] ? TRAIL : SAND) : DIRT;
		}
}

void finishGardens(Layout &L)
{
	const auto &t = L.t;
	// A buildable moonstone and clay inlay centred on the construction court.
	// Leave the service apron and the openings at all four corners untouched.
	for (Home h : L.homes)
		for (int y = -9; y <= 13; ++y)
			for (int x = -11; x <= 11; ++x)
			{
				const int i = t.at(h.x + x, h.y + y);
				const int a = std::abs(x), b = std::abs(y - 2);
				if (L.terrain[i] == GRASS && (a + b <= 7 || (std::max(a, b) >= 9 && a + b <= 16)))
					L.terrain[i] = (std::max(a, b) <= 3 || a + b <= 4) ? TRAIL : DIRT;
			}
	// Highlight only planted plots inside the estate, never the building court.
	for (int i = 0; i < t.size(); ++i)
		if (L.reserved[i] && (L.wheat[i] || L.wood[i]) && L.terrain[i] == GRASS)
			L.terrain[i] = LOAM;
	layBeaches(L.terrain, t);
	TerrainSketch looks = L.terrain;
	for (int i = 0; i < t.size(); ++i)
	{
		switch (L.terrain[i])
		{
		case GRASS:
			looks[i] = LUSH_GRASS;
			break;
		case LOAM:
			looks[i] = SPRING_MEADOW;
			break;
		case DIRT:
			looks[i] = CLAY;
			break;
		case SAND:
			looks[i] = PALE_SAND;
			break;
		case TRAIL:
			looks[i] = MOONSTONE_LOZENGE;
			break;
		}
	}
	L.terrain = composeLooks(L.terrain, looks);
}

Layout design(const GenerationRequest &r, GenerationContext &context)
{
	const RiverOptions o(r);
	Layout L;
	initialize(L, r);
	if (!L.failure.empty())
		return L;
	const auto &t = L.t;
	// Only legal global Hilbert orientations are varied. Recursive entry/exit orientations
	// come from the shared decoder; independently rotating children would break the river.
	const int orientation = context.bounded("hilbert-orientation", 8);
	HilbertPath path;
	std::vector<StrokePoint> river;
	int homeLimited = 0;
	for (int maximum = o.depth; maximum >= 1; --maximum)
	{
		path = hilbertPath({0, 0, t.w, t.h}, maximum, o.width + o.spacing, orientation);
		if (!path.failure.empty())
		{
			L.failure = path.failure;
			return L;
		}
		L.terrain.assign(t.size(), GRASS);
		river.clear();
		for (const auto &p : path.points)
			river.push_back({p.x, p.y, o.width / 2.0});
		strokePath(L.terrain, t, river, WATER);
		// The river stops at the first/last cell centre. Leaving those ends inside the map
		// preserves a deliberate long walking alternative and useful swimming shortcuts.
		// If homes cannot fit, lower the UNIFORM order, not selected pieces of the river.
		// This preserves recognizable self-similarity and every entry/exit relationship.
		GenerationContext homes(r);
		if (reserveHomes(L, homes, {}, &context.telemetry))
		{
			L.failure.clear();
			break;
		}
		maximum = path.actualOrder;
		++homeLimited;
		if (maximum == 1)
			return L;
	}
	// The river is the shore that gets wheat spots when the resources go down.
	strokePath(L.wheatShore, t, river);
	// Include home irrigation in the graph's real end-around and seam distances.
	if (!layHomeEconomies(L, context))
		return L;
	std::vector<CrossingCandidate> candidates;
	const double reach = o.width / 2.0 + 5;
	const auto propose = [&](const std::vector<double> &fractions)
	{
		const auto samples = transverseCrossings(path.segments, fractions, reach, reach + 4);
		if (!samples.failure.empty())
		{
			L.failure = samples.failure;
			return;
		}
		for (const auto &c : samples.candidates)
		{
			const double mx = (c.from.x + c.to.x) / 2, my = (c.from.y + c.to.y) / 2;
			// Reserve a court wider than the bridge, including its beach shoulders.
			// The shared sampler keeps the full court clear of rounded river bends.
			if (!overlapsHome(L, {int(mx - reach - 4), int(my - reach - 4), int(mx + reach + 5),
								  int(my + reach + 5)}))
				candidates.push_back(c);
		}
	};
	propose({0.5});
	const bool extraSamples = candidates.empty();
	// A first-order U has just three midpoints. Homes can occupy all three while
	// long stretches of bank remain empty (seed 20002, depth 1). Try fixed interior
	// samples only in that case; never relocate homes or erase a fold to force a road.
	// Slot zero remains the midpoint, preserving stable IDs across both passes.
	if (extraSamples)
		propose({0.5, 0.25, 0.75, 0.125, 0.375, 0.625, 0.875});
	context.telemetry.measure("hilbert.crossings.extra-samples", extraSamples);
	context.telemetry.measure("hilbert.crossings.legal-candidates", candidates.size());
	if (!L.failure.empty())
		return L;
	if (candidates.empty())
	{
		L.failure = "No crossing court fits outside the reserved homes.";
		return L;
	}
	// Graph travel uses the preliminary land mask. Finished-world validators later
	// account for deposits, settlements, and actual engine movement predicates.
	const auto passable = walkableTiles(L.terrain, t);
	const auto graph = crossingEndpointGraph(t, passable, candidates);
	if (!graph.failure.empty())
	{
		L.failure = graph.failure;
		return L;
	}
	auto edges = graph.edges;
	// On a torus an open-ended river need not disconnect land. "Mandatory" here means
	// one guaranteed direct bank connection, even with both optional sliders at zero.
	// Pick the greatest real end-around detour reduction, then include it in the graph
	// before buying optional bridges; their benefit must be incremental, not double-counted.
	auto mandatoryCandidates = candidates;
	for (auto &c : mandatoryCandidates)
		c.level = 0;
	auto mandatory = selectCrossings(t, int(candidates.size()) * 2, edges, {}, mandatoryCandidates,
									 0, 1, 12, r.seed);
	if (mandatory.selected.empty())
	{
		L.failure = "No useful mandatory river crossing fits.";
		return L;
	}
	mandatory.mandatory = 1;
	mandatory.major = 0;
	const auto bridge = mandatory.selected.front();
	edges.push_back({bridge.fromRegion, bridge.toRegion, bridge.length});
	std::vector<CrossingCandidate> optional;
	for (const auto &c : candidates)
		if (c.id != bridge.id && t.dist2(int((c.from.x + c.to.x) / 2), int((c.from.y + c.to.y) / 2),
										 int((bridge.from.x + bridge.to.x) / 2),
										 int((bridge.from.y + bridge.to.y) / 2)) >= 144)
			optional.push_back(c);
	auto selected = selectCrossings(t, int(candidates.size()) * 2, edges, {}, optional, o.local,
									o.major, 12, r.seed);
	if (!selected.failure.empty())
	{
		L.failure = selected.failure;
		return L;
	}
	stampCrossings(L, mandatory, context);
	stampCrossings(L, selected, context);
	// Fruit courts flank the mandatory bridge and the selected regional crossings. Their
	// gathering lanes and the sand crossings stay open even when fruit is high.
	for (const auto &c : selected.selected)
		if (c.level == 0)
			for (ShapePoint p : {c.from, c.to})
				fillRectangle(L.objectives, t,
							  {int(p.x) - 10, int(p.y) - 10, int(p.x) + 11, int(p.y) + 11}, 1);
	for (ShapePoint p : {bridge.from, bridge.to})
		fillRectangle(L.objectives, t, {int(p.x) - 10, int(p.y) - 10, int(p.x) + 11, int(p.y) + 11},
					  1);
	// Fit whole knots at avenue junctions, scaling down in place. The last
	// size uses a dry inlay where there is no room for a pool and walks.
	int knots = 0, smallKnots = 0;
	for (int y = 0; y < t.h; y += avenuePitch)
		for (int x = 0; x < t.w; x += avenuePitch)
			for (int radius : {o.spacing / 2 + 3, 13, 10, 7})
			{
				if (!gardenFits(L, {x - radius, y - radius, x + radius + 1, y + radius + 1}, 1))
					continue;
				knotGarden(L, x, y, radius);
				++knots;
				smallKnots += radius == 7;
				break;
			}
	const int borders = canalBorders(L, path, o.width);
	layAvenues(L);
	finishGardens(L);
	context.telemetry.measure("hilbert.canal-borders.placed", borders);
	context.telemetry.measure("hilbert.knot-gardens.placed", knots);
	context.telemetry.measure("hilbert.knot-gardens.dry", smallKnots);
	context.telemetry.measure("hilbert.depth.requested", o.depth);
	context.telemetry.measure("hilbert.depth.achieved", path.actualOrder);
	context.telemetry.measure("hilbert.depth.home-reductions", homeLimited);
	context.telemetry.measure("hilbert.depth.spacing-limited", path.stop == RegionStop::Spacing);
	context.telemetry.measure("hilbert.orientation", orientation);
	context.telemetry.measure("hilbert.crossings.local-per-parent-requested", o.local);
	context.telemetry.measure("hilbert.crossings.major-requested", o.major);
	return L;
}
bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "Hilbert River design";
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	return furnishAndSettle(game, context, L);
}
std::string validateRequest(const GenerationRequest &r)
{
	GenerationContext context(r);
	return design(r, context).failure;
}
std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	return validate(game, context, design(context.request, replay));
}
} // namespace
GeneratorDefinition hilbertRiverDefinition()
{
	std::vector<GeneratorControl> controls{
		GeneratorControl{"maximum-fold-depth", "Maximum fold depth", 1, 4, 1, 3,
						 ControlGroup::Layout}
			.withSearchRange(2, 3),
		GeneratorControl{"river-width", "River width", 4, 10, 1, 6, ControlGroup::Terrain}
			.withSearchRange(4, 8),
		GeneratorControl{"minimum-land-spacing", "Minimum land spacing", 24, 40, 2, 28,
						 ControlGroup::Terrain}
			.withSearchRange(28, 40),
		GeneratorControl{"local-crossings", "Optional local crossings per parent", 0, 2, 1, 1,
						 ControlGroup::Layout}
			.withSearchRange(1, 2),
		GeneratorControl{"major-shortcuts", "Optional major shortcuts", 0, 4, 1, 2,
						 ControlGroup::Layout}
			.withSearchRange(1, 3)};
	const auto resources = resourceControls();
	controls.insert(controls.end(), resources.begin(), resources.end());
	// Revision 11: Royal Gardens along the Grand Canal.
	return {"hilbert-river",
			50,
			"Hilbert River",
			12, // 12: about 25 algae tiles a colony
			false,
			controls,
			generate,
			true,
			validateRequest,
			validateWorld,
			{"terrain:urban", "style:tight-building", "water:moderate", "land:connected",
			 "access:chokepoints", "homes:defined", "center:none", "fruit:contested",
			 "vegetation:moderate", "economy:scarce-wood", "layout:recursive", "feature:river",
			 "feature:canals", "feature:orchard", "feature:roads", "feature:bridges"}};
}
