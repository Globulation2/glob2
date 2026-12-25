// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationContext.h"
#include "HierarchicalCrossings.h"
#include "RecursiveGeometry.h"
#include "Sketch.h"
class GenerationWorld;
namespace FractalMaps
{
using namespace MapGeneration;
// Economic policy shared only by the two fractal maps. It lives with the generators, not in
// the geometry toolkit: a 56-tile home and these crop budgets are design decisions, not engine rules.
constexpr int kHomeHalf = 28;
struct Home
{
	int x, y;
};
/// The garden a home module is drawn as. One design is chosen per map and every home draws it, so
/// the colonies still start with the same court, crops and water; the next map may draw another.
/// Every design keeps the same 24×24 construction court, the service apron with wheat along its
/// north edge, and the 56-tile footprint, so reservation, settlement and validation are shared.
enum class HomeDesign
{
	Parterre,  // long canals north and south of the court
	Horseshoe, // one canal round the north, east and west, open lawn to the south
	Cloister,  // a canal all the way round, crossed by a causeway on each side
	FourBeds,  // a short north canal and four square pool beds at the corners
	Count
};
const char *homeDesignName(HomeDesign);
struct Layout
{
	Torus t{1, 1};
	TerrainSketch terrain;
	std::vector<Home> homes;
	HomeDesign homeDesign = HomeDesign::Parterre;
	/// Offset from a home's centre of the top-left tile of its 2×3 opening quarry.
	int quarryX = 20, quarryY = -3;
	std::vector<unsigned char> reserved, wheat, wood, objectives, crossings;
	/// Water whose shore gets spots of wheat: Hilbert's river, Gardens' central lake.
	std::vector<unsigned char> wheatShore;
	std::string failure;
};
void initialize(Layout &, const GenerationRequest &);
/// Bounded, deterministic maximin search over legal 8-tile lattice anchors. Tries every initial
/// anchor in a bounded shortlist; never changes seed or cuts terrain to make a home fit.
bool reserveHomes(Layout &, GenerationContext &, const std::vector<Home> &preferred = {},
				  GenerationTelemetry *observations = nullptr);
bool overlapsHome(const Layout &, RegionBounds, int margin = 0);
/// Chooses the map's home design and draws it at every home. Fails (sets `failure`) if a home's
/// crops could grow out past its own sand.
bool layHomeEconomies(Layout &, GenerationContext &);
/// True when the whole garden and its walking margin fit on unclaimed lawn.
bool gardenFits(const Layout &, RegionBounds, int margin = 0);
void stampCrossings(Layout &, const CrossingSelection &, GenerationContext &);
bool furnishAndSettle(GenerationWorld &, GenerationContext &, const Layout &);
std::string validate(const GenerationWorld &, const GenerationContext &, const Layout &);
std::vector<GeneratorControl> resourceControls();
} // namespace FractalMaps
