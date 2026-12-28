// SPDX-License-Identifier: GPL-3.0-or-later
#include "field/Grid.h"
#include "PowerOfTwo.h"
#include "WatershedGenerator.h"
#include "FertilityField.h"
#include "GenerationWorld.h"
#include "Channels.h"
#include "GenerationContext.h"
#include "Geometry.h"
#include "Grid.h"
#include "LatticeNoise.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Resources.h"
#include "ResourceSemantics.h"
#include "Rock.h"
#include "Morphology.h"
#include "Roads.h"
#include "Settlements.h"
#include "Sketch.h"
#include "Topology.h"
#include "Unit.h"
#include "TerrainGroupTable.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>
using namespace MapGeneration;

// A branching river system draining into a sea along one side of the map. Tributaries rise at
// springs in the uplands and join a trunk that splits into a delta at the coast. Every channel is
// wide enough to keep a core of open water, so on foot a river can only be crossed at a ford: a
// strip of sand laid across it. Wheat and wood only regrow near water, so farmland follows the
// rivers in long ribbons, while ground far from any river dries out to sand.
//
// The coast, rivers and fords are planned in a canonical frame with the sea along the bottom,
// then turned so the sea lies along one side of the map. Planning draws only from its
// own named streams and never reads the map, so validateWorld can plan the same layout again and
// check every ford and channel against the finished world.
//
// Terrain is stamped on the map's vertices with Map::layBeaches' shoreline rule already applied,
// then layBeaches itself is run and must change nothing: the shores are already what it would
// make of them.
//
// WHY IT PLAYS WELL (docs/map-generators/game-rules-for-map-design.md). Rivers are the map's
// walls and its wealth at once: wheat and wood regrow only near water, so the best land is right
// against the channels a colony cannot cross, and fords are the few places armies can. Colonies
// start on the floodplain (5 to 11 steps from water), preferably on different banks, so a
// neighbour is usually across a river and contact runs through the fords. Stone lies out at the
// dry edge of the uplands and fruit at confluences, so both mean leaving the river you live on.
// Every guarantee (fords that really cross, channels no one can step over, a land route between
// all colonies) is checked on the finished world by validateWorld, not assumed.
//
// THE SIZES AT THE DEFAULTS (256x256, density 5, width 2, dryness 5, fords 3): a sea band 44
// tiles deep; about 41 tributaries joining a trunk, springs about 25 tiles apart; channels 3.6
// tiles in radius at a spring, widening to about 6.6 on the trunk; a ford every 44 tiles of river;
// uplands turning to sand from 12 to 24 tiles away from water.
//
// WATERSHED 2.0 (revision 4): the same river network, drawn with the engine's full terrain palette.
// The design brief: an aerial photograph of a river basin shows (1) dark, deep water in the sea and down
// the middle of the trunk and the delta, with paler shallows along every bank; (2) a ribbon of rich,
// wet levee soil right against each channel, the greenest ground in view, fading through lush meadow
// to ordinary grass and dry grass as the ground rises away from the water; (3) mudflats where the
// delta splits and where rivers meet; (4) on the divides between the catchments, bare stony upland
// beyond any river's reach, broken by knots of rock where the bedrock shows. Keeping every mechanism
// of revision 3 and its play (the same rivers, fords, starts and kits for the same seed):
// - Two sketches. The design keeps a mechanic sketch, the canonical type of each rule group (GRASS,
//   SAND, WATER, DEEP_WATER, LOAM, SHALE, MUDFLAT, SCREE, RIDGE_ROCK) that every shared helper and
//   check reads, and paints looks over it with composeLooks (Sketch.h), so looks never change a rule.
//   The stamp of revision 3 (grass, sand, water, fords) is written and Map::layBeaches must leave it
//   unchanged, exactly as before; the 2.0 layers then go on top, and the finished terrain must again
//   be a fixed point of layBeaches: no grass-group vertex ever touches plain water.
// - Deep water (`deep-water`): the sea's core four steps from land and the wide channels' (the trunk,
//   the delta and any reach well above a spring's width) three steps from land are deep (deepCore,
//   Rock.h), opened so no single-vertex holes remain and kept clear of every ford. Swimmable but
//   slower, no algae, and it waters the land as plain water does; the shallow margins keep the algae,
//   the beaches and the fords. Swimming the trunk and the sea is slower than in revision 3.
// - Levees: a band of fertile ground (Fertile, spring meadow, loam or moss by look: buildable crop land
//   that waters the ground round it at 48/256 of water) from the beach out to kLeveeDeep vertices along
//   every channel, outside the home gardens. The levees' own watering more than repays the row of farmland their edge
//   costs (a tile between grass and loam corners grows crops but is not buildable): a band two or three
//   deep lost a quarter of the map's growth potential, five deep gains about 8% (see the docs' food
//   table), so the river country is a little richer than revision 3, never poorer.
// - Mudflats where the delta splits and where rivers meet: the river beach there is mudflat (Rough:
//   slow, unbuildable, holds nothing, and unlike sand it does not inhibit growth), clear of the fords
//   and the home gardens. The sea's own beaches stay sand, since algae regrow only where sand supports
//   the shore. (Frayed patches of mud up the bank as well cost 3% of the growth potential.)
// - Pavement: revision 3's dry uplands were sand; sand stays where it was, but beyond kPaveReach
//   steps from water, where nothing grows anyway, it is pavement (Barren: walkable and buildable,
//   holds nothing, inhibits growth exactly as sand does), so the divides become building room and
//   the food is unchanged.
// - Outcrops (`outcrops`): knots of rock (Ridges: impassable, towers shoot over) on the crest of the
//   divides, at least kKnotReach steps from water, broken (never two within kKnotSpacing), each core
//   at least two tiles thick (rockVertices). Stone-amount sets how many carry a quarry face on their
//   downhill side (stone on grass, tiles left out of the rock, a ring of grass before them), with
//   scree skirting the rest. Knots are planned from the request alone, so validateWorld plans them
//   again: every quarry holds its stone (quarryFault), and no knot parts the ground round it.
// - A climate, looks only (Temperate, Steppe, Tropical): one look per rule group (grass, levee,
//   pavement, sand, deep water, mudflat, rock). Every choice is in telemetry.
//
// REVISION 5 (one look per role): the grass graded lush and dry by distance from water, the dune sand
// behind the beaches and the second levee and pavement looks dealt out by noise are gone; the climate's
// one grass look goes on last, gardens included, once guaranteeStartingResources (which tests exact
// GRASS) has run. Looks only: every rule, deposit and start is revision 4's.
namespace
{

constexpr const char *kLayoutStream = "watershed-layout";
constexpr const char *kRiverStream = "watershed-rivers";
constexpr const char *kStartStream = "watershed-starts";

// Channel radius, in terrain vertices, before the shores are sanded. Sanding takes up to about
// 1.5 vertices off a diagonal channel, and a tile is water only when all four corners are, so this
// is the narrowest channel whose water tiles still form a 4-connected core in every direction: a
// line no unit can step across.
constexpr double kMinimumChannelRadius = 3.2;
// Distance between consecutive points of a river's centreline.
constexpr double kSpacing = 0.5;
// A ford is sand this far either side of its centre line along the river - three rows of pure
// sand tiles, five rows walkable - reaching this far past the channel's radius across it.
constexpr double kFordHalfWidth = 2.0;
constexpr double kFordReach = 2.5;
// A tributary joins a point downstream of its spring by at least this much per tile of sideways
// travel, so rivers run towards the sea rather than along it.
constexpr double kSlope = 0.3;
// Tiles of map per colony that validateRequest allows.
constexpr int kTilesPerColony = 1024;
// Distance along a river between fords, for each setting of the fords control.
constexpr int kFordSpacing[5] = {80, 60, 44, 34, 26};
// Colonies start between these many steps from open water: on the floodplain, not its shore.
constexpr int kColonyWaterNear = 5, kColonyWaterFar = 11;
constexpr double kColonySpacing = 14;

// --- 2.0 ----------------------------------------------------------------------------------------
//
// Streams of their own, so every draw revision 3 made is the draw it made.
constexpr const char *kKnotStream = "watershed-knots";
constexpr const char *kLookStream = "watershed-looks";
constexpr const char *kClimateStream = "watershed-climate";
constexpr const char *kMudStream = "watershed-mud";
// Deep water: sea vertices kDeepSeaSteps four-connected steps from land (opened by kDeepOpen); in the
// channels, a thread kDeepChannelSteps narrower than the channel's radius round its centre line, only in
// reaches at least kDeepChannelGain wider than a spring (and the trunk and delta), and never beside
// land; none within kDeepFordClear tiles of a ford, and only in bodies of kDeepLeast vertices or more,
// so no lone dark vertex reads as a hole.
constexpr int kDeepSeaSteps = 4, kDeepChannelSteps = 3, kDeepFordClear = 3, kDeepOpen = 1, kDeepLeast = 12;
constexpr double kDeepChannelGain = 1.5;
// A channel's deep thread tapers in and out over this many tiles, and a thread the sea's core does not
// join keeps at least kDeepThreadLeast vertices.
constexpr double kDeepTaper = 8;
constexpr int kDeepThreadLeast = 30;
// Pavement: old upland sand at least kPaveReach eight-neighbour steps from water, frayed outwards by up
// to kPaveFray more. Barren pavement inhibits crop growth as sand does, and growth probes reach far, so
// it never stands where the river's crops could grow; laid on sand only, it changes no growth at all.
constexpr int kPaveReach = 22, kPaveFray = 3;
// Levees: grass vertices two to kLeveeDeep (or one more where a noise passes kLeveeWide) steps from
// water, outside every home garden (kGardenRadius tiles, frayed by kGardenFray, from a home's middle),
// which stays plain grass for the starting-crop guarantee. Four deep cost 7% of the growth potential,
// five gain 8% and nine 52% (levees water the land round them), so five keeps the food near revision 3.
constexpr int kLeveeDeep = 5, kLeveeWide = 40000;
constexpr double kGardenRadius = 12, kGardenFray = 3;
// Mudflats: within kDeltaMud tiles of a distributary's banks and kConfluenceMud tiles of a junction,
// the river beach; never within kMudFordClear tiles of a ford's span, nor in a garden, nor on the sea's
// own beach (kMudSeaClear steps from the sea), where algae need sand.
constexpr double kDeltaMud = 7, kConfluenceMud = 9;
constexpr int kMudFordClear = 4, kMudSeaClear = 4;
// Outcrops: knot centres on the crest of a divide (a tile no nearer water than any neighbour) at least
// kKnotReach steps from water, kKnotSpacing apart, kKnotFordClear clear of a ford, one per kTilesPerKnot
// of map at most. A knot is a wavering lens kKnotHalfLength (plus up to three more) tiles long each
// way along the crest and four to six tiles thick at its middle; every tile of it must lie
// kKnotReach - kKnotSlack steps from water. The quarry face is the knot's downhill rim within
// kFaceHalf tiles of its middle (at least kFaceLeast tiles); faces go on kFaceShare of the knots at the
// default stone-amount. Scree skirts the rock kTalusInner deep and kTalusOuter where a noise peaks.
constexpr int kKnotReach = 20, kKnotSlack = 3, kKnotSpacing = 24, kKnotFordClear = 8, kTilesPerKnot = 3500;
constexpr int kKnotHalfLength = 4, kFaceHalf = 2, kFaceLeast = 4, kTalusInner = 0, kTalusOuter = 2;
constexpr double kFaceShare = 0.6;

// The look-only climates: one look per rule group. The grass look goes on last (finishGrass); until
// then the grass is staged as revision 4 drew it, plain GRASS only in the gardens and from stagedLush
// to stagedGreen steps from water, so guaranteeStartingResources' top-up (which plants on exact GRASS)
// finds exactly the ground it found then.
struct Climate
{
	const char *name;
	TerrainType grass, levee, pave, sand, deep, mud, rock;
	int stagedLush, stagedGreen;
};
constexpr Climate kClimates[3] = {
	{"temperate", GRASS, SPRING_MEADOW, HEATH, PALE_SAND, DEEP_WATER, MUDFLAT, OUTCROP, 9, 15},
	{"steppe", DRY_GRASS, LOAM, WEATHERED_SANDSTONE, SAND, DEEP_WATER, HARDPAN, HOODOOS, 7, 10},
	{"tropical", LUSH_GRASS, MOSS, LATERITE, SAND, DARK_WATER, MUD, OUTCROP, 11, 18}};

double sq(double v)
{
	return v * v;
}

struct Vec
{
	double x, y;
};
Vec operator+(Vec a, Vec b)
{
	return {a.x + b.x, a.y + b.y};
}
Vec operator-(Vec a, Vec b)
{
	return {a.x - b.x, a.y - b.y};
}
Vec operator*(Vec a, double s)
{
	return {a.x * s, a.y * s};
}
double dot(Vec a, Vec b)
{
	return a.x * b.x + a.y * b.y;
}
double length(Vec a)
{
	return std::sqrt(dot(a, a));
}
Vec normalized(Vec a)
{
	const double l = length(a);
	return l > 1e-9 ? a * (1.0 / l) : Vec{0, 1};
}
double wrapped(double value, double period)
{
	return value - period * std::floor(value / period);
}
double centred(double delta, double period)
{
	return delta - period * std::round(delta / period);
}
int wrapIndex(int value, int period)
{
	return field::Grid(period, 1).wrapX(value);
}

double unit(GenerationContext &context, const char *stream)
{
	return context.bounded(stream, 1u << 20) / double(1u << 20);
}
double between(GenerationContext &context, const char *stream, double lo, double hi)
{
	return lo + (hi - lo) * unit(context, stream);
}

double channelRadius(int riverWidth)
{
	return kMinimumChannelRadius + 0.4 * (riverWidth - 1);
}

// A coastline: a sum of sinusoids whose frequencies are whole cycles of the coast's length, so it
// joins itself seamlessly across the torus seam.
struct Ripple
{
	double base = 0, period = 1;
	std::array<double, 4> amplitude{}, phase{}, frequency{};
	// A smooth bulge, such as a delta building land out into the sea.
	double lobeCentre = 0, lobeHeight = 0, lobeWidth = 1;
	double at(double u) const
	{
		double value = base;
		for (size_t k = 0; k < amplitude.size(); ++k)
			value += amplitude[k] * std::sin(2 * kPi * frequency[k] * u / period + phase[k]);
		if (lobeHeight != 0)
			value += lobeHeight * std::exp(-sq(centred(u - lobeCentre, period) / lobeWidth));
		return value;
	}
};

Ripple makeRipple(GenerationContext &context, double base, double amplitude, int period)
{
	// Whole numbers of cycles along the coast, so it joins itself across the seam: one long swell
	// and three shorter ripples with falling weights. scale adds cycles on longer coasts so the
	// ripples keep about the same length in tiles on every map size, and each amplitude is drawn at
	// 50% to 100% of its weight.
	static const double harmonics[4] = {1, 3, 5, 9}, weights[4] = {0.35, 0.3, 0.2, 0.15};
	Ripple ripple;
	ripple.base = base;
	ripple.period = period;
	const int scale = std::max(1, period / 128);
	for (size_t k = 0; k < 4; ++k)
	{
		ripple.frequency[k] = harmonics[k] * scale;
		ripple.amplitude[k] = amplitude * weights[k] * between(context, kLayoutStream, 0.5, 1.0);
		ripple.phase[k] = between(context, kLayoutStream, 0, 2 * kPi);
	}
	return ripple;
}

// The canonical frame: u runs along the coast, v across it with the sea at large v. The map is
// the frame turned so the sea lies along one of its sides: orientations 0 and 1 put it south or
// north, 2 and 3 east or west.
struct Frame
{
	int width = 0, height = 0; // the map
	int along = 0, across = 0; // the frame
	int orientation = 0;
	Vec toMap(Vec c) const
	{
		switch (orientation)
		{
		case 0:
			return {c.x, c.y};
		case 1:
			return {c.x, across - c.y};
		case 2:
			return {c.y, c.x};
		default:
			return {across - c.y, c.x};
		}
	}
	Vec toCanonical(Vec m) const
	{
		const double x = m.x, y = m.y;
		Vec c{x, y};
		switch (orientation)
		{
		case 1:
			c = {x, across - y};
			break;
		case 2:
			c = {y, x};
			break;
		case 3:
			c = {y, across - x};
			break;
		default:
			break;
		}
		return {wrapped(c.x, along), wrapped(c.y, across)};
	}
};

// One stretch of river, from its upstream end (a spring, or the delta's apex for a distributary)
// to where it ends: joining its parent at joinIndex, at the apex for the trunk, or in the sea.
struct Reach
{
	std::vector<Vec> points;
	std::vector<double> radius;
	// Distance across the frame to the nearer coast; small or negative where a reach meets the sea.
	std::vector<double> coastGap;
	int parent = -1, joinIndex = -1;
	bool distributary = false;
	double length() const { return (points.size() - 1) * kSpacing; }
};

struct Ford
{
	Vec center, along, across;
	double span;
};
// A ford as Channels.h stamps and checks it.
SandFord asSandFord(const Ford &f)
{
	return {f.center.x, f.center.y, f.along.x, f.along.y,
			f.across.x, f.across.y, f.span,    kFordHalfWidth};
}

struct Layout
{
	Frame frame;
	Ripple north, south;
	int trunk = 0;
	// Everything below is in map coordinates.
	std::vector<Reach> reaches;
	std::vector<std::vector<int>> joins;
	// Lines from every spring straight upstream to the sea: they split the land into banks.
	std::vector<std::vector<Vec>> divides;
	std::vector<Vec> mouths, junctions;
	std::vector<Ford> fords;
};

// River centreline points in map coordinates, bucketed so a ford can check what is near it.
class ChannelIndex
{
  public:
	// 16-tile buckets: a lookup cell a bit wider than the widest channel plus its margin, so
	// checking the 3x3 cells round a point finds every channel that could touch it. Only speed
	// depends on this.
	explicit ChannelIndex(const Layout &layout)
		: layout(layout), w(layout.frame.width), h(layout.frame.height),
		  columns(std::max(1, w / 16)), rows(std::max(1, h / 16)), cells(size_t(columns) * rows)
	{
		for (int r = 0; r < int(layout.reaches.size()); ++r)
			for (int i = 0; i < int(layout.reaches[r].points.size()); ++i)
				cells[cellOf(layout.reaches[r].points[i])].push_back({r, i});
	}

	// Whether p lies at least `margin` outside every channel, ignoring reach r within `skip` tiles
	// of point i along it.
	bool clear(Vec p, double margin, int r, int i, double skip) const
	{
		const int cx = column(p), cy = row(p);
		int xs[3], ys[3], nx = 0, ny = 0;
		for (int d = -1; d <= 1; ++d)
		{
			const int x = wrapIndex(cx + d, columns), y = wrapIndex(cy + d, rows);
			if (std::find(xs, xs + nx, x) == xs + nx)
				xs[nx++] = x;
			if (std::find(ys, ys + ny, y) == ys + ny)
				ys[ny++] = y;
		}
		for (int a = 0; a < ny; ++a)
			for (int b = 0; b < nx; ++b)
				for (const auto &entry : cells[size_t(ys[a]) * columns + xs[b]])
				{
					if (entry.first == r && std::abs(entry.second - i) * kSpacing <= skip)
						continue;
					const Reach &reach = layout.reaches[entry.first];
					double radius = reach.radius[entry.second];
					if (entry.second == 0 && !reach.distributary)
						radius += 1.3; // the spring's pond
					const Vec q = reach.points[entry.second];
					if (sq(centred(p.x - q.x, w)) + sq(centred(p.y - q.y, h)) < sq(radius + margin))
						return false;
				}
		return true;
	}

  private:
	int column(Vec p) const { return std::min(columns - 1, int(wrapped(p.x, w) / 16)); }
	int row(Vec p) const { return std::min(rows - 1, int(wrapped(p.y, h) / 16)); }
	size_t cellOf(Vec p) const { return size_t(row(p)) * columns + column(p); }
	const Layout &layout;
	int w, h, columns, rows;
	std::vector<std::vector<std::pair<int, int>>> cells;
};

std::vector<Vec> resample(const std::vector<Vec> &line)
{
	std::vector<Vec> out{line.front()};
	double carried = 0;
	for (size_t i = 1; i < line.size(); ++i)
	{
		Vec a = line[i - 1];
		const Vec b = line[i];
		double segment = length(b - a);
		while (segment > 0 && carried + segment >= kSpacing)
		{
			a = a + (b - a) * ((kSpacing - carried) / segment);
			out.push_back(a);
			segment = length(b - a);
			carried = 0;
		}
		carried += segment;
	}
	if (out.size() > 1 && length(line.back() - out.back()) < kSpacing / 2)
		out.back() = line.back();
	else
		out.push_back(line.back());
	return out;
}

// Grows the river network in the canonical frame. Springs join the nearest point downstream of
// them on the network so far, nearest first, which grows a branching tree the way a spanning tree
// does. A path that would run out into the sea is refused; one that runs into another river joins
// that river instead.
class RiverPlanner
{
  public:
	struct Attachment
	{
		double distance2;
		int reach, index;
	};

	RiverPlanner(const Frame &frame, const Ripple &north, const Ripple &south, double clearance,
				 double northMargin, double southMargin)
		: along(frame.along), across(frame.across), north(north), south(south),
		  clearance(clearance), northMargin(northMargin), southMargin(southMargin)
	{
		// 24-tile buckets, about two clearances, so the 3x3 cells round a point hold every river
		// point within the clearance. Only speed depends on this.
		columns = std::max(1, along / 24);
		rows = std::max(1, across / 24);
		cellW = double(along) / columns;
		cellH = double(across) / rows;
		cells.resize(size_t(columns) * rows);
	}

	std::vector<Reach> reaches;
	// Per reach: where each tributary joins it, and from which side.
	std::vector<std::vector<std::pair<int, int>>> joins;
	int trunk = -1;
	// 0 plans every river without its meander.
	double meanderScale = 1.0;

	int sideOf(int r, int i, Vec source) const
	{
		const Vec t = tangent(r, i), p = reaches[r].points[i];
		const Vec d{centred(source.x - p.x, along), source.y - p.y};
		return t.x * d.y - t.y * d.x >= 0 ? 1 : -1;
	}

	double distance2(Vec a, Vec b) const { return sq(centred(a.x - b.x, along)) + sq(a.y - b.y); }

	int add(Reach reach)
	{
		reaches.push_back(std::move(reach));
		joins.emplace_back();
		const int id = int(reaches.size()) - 1;
		const auto &points = reaches[id].points;
		for (size_t i = 0; i < points.size(); i += 2)
			cells[cellOf(points[i])].push_back({id, int(i)});
		return id;
	}

	// Squared distance to the nearest indexed river point within about one cell, or the largest
	// double when there is none that close; `only` limits the search to one reach.
	double nearest2(Vec p, int ignore = -1, int only = -1, int *nearestReach = nullptr) const
	{
		const int cx = column(p), cy = row(p);
		int xs[3], count = 0;
		for (int dx = -1; dx <= 1; ++dx)
		{
			const int x = wrapIndex(cx + dx, columns);
			if (std::find(xs, xs + count, x) == xs + count)
				xs[count++] = x;
		}
		double best = std::numeric_limits<double>::max();
		for (int dy = -1; dy <= 1; ++dy)
		{
			const int y = cy + dy;
			if (y < 0 || y >= rows)
				continue;
			for (int k = 0; k < count; ++k)
				for (const auto &entry : cells[size_t(y) * columns + xs[k]])
					if (entry.first != ignore && (only < 0 || entry.first == only))
					{
						const double d = distance2(p, reaches[entry.first].points[entry.second]);
						if (d < best)
						{
							best = d;
							if (nearestReach)
								*nearestReach = entry.first;
						}
					}
		}
		return best;
	}

	// The point of reach r nearest to p where a spring at `source` may join it, if one is close.
	int nearestAttachable(int r, Vec p, Vec source) const
	{
		int best = -1;
		double bestDistance = sq(2 * clearance);
		for (int i = 0; i < int(reaches[r].points.size()); i += 2)
		{
			if (!attachable(r, i, source))
				continue;
			const Vec q = reaches[r].points[i];
			const double du = centred(q.x - source.x, along), dv = q.y - source.y;
			if (dv < std::max(4.0, kSlope * std::abs(du)))
				continue;
			const double d = distance2(p, q);
			if (d < bestDistance)
			{
				bestDistance = d;
				best = i;
			}
		}
		return best;
	}

	bool inland(Vec p, double northGap, double southGap) const
	{
		return p.y >= north.at(p.x) + northGap && p.y <= south.at(p.x) - southGap;
	}

	Vec tangent(int r, int i) const
	{
		const auto &points = reaches[r].points;
		const int a = std::max(0, i - 2), b = std::min(int(points.size()) - 1, i + 2);
		return normalized(
			Vec{centred(points[b].x - points[a].x, along), points[b].y - points[a].y});
	}

	// A cubic curve that leaves `from` towards `to` and arrives leaning into the direction the
	// river it joins is flowing, with a meander that fades to nothing at both ends.
	std::vector<Vec> path(Vec from, Vec to, Vec endDirection, double meander,
						  GenerationContext &context) const
	{
		const Vec delta{centred(to.x - from.x, along), to.y - from.y};
		const Vec end = from + delta;
		const double span = std::max(1.0, length(delta));
		// The curve arrives leaning 40% into the parent river's direction of flow, so tributaries
		// join at the acute, downstream-pointing angle of real rivers rather than head-on. The
		// control points a third of the way along each end are the usual choice for a smooth cubic;
		// 3 samples per tile are resampled to kSpacing afterwards.
		const Vec blend = normalized(endDirection * 0.4 + normalized(delta) * 0.6);
		const Vec c1 = from + delta * 0.33, c2 = end - blend * (0.33 * span);
		const int steps = std::max(16, int(span * 3));
		std::vector<Vec> raw;
		raw.reserve(steps + 1);
		for (int k = 0; k <= steps; ++k)
		{
			const double t = double(k) / steps, s = 1 - t;
			raw.push_back(from * (s * s * s) + c1 * (3 * s * s * t) + c2 * (3 * s * t * t) +
						  end * (t * t * t));
		}
		const std::vector<Vec> base = resample(raw);
		// The meander swings a tenth of the path's length to each side, at most 6.5 tiles: enough
		// to read as a winding river, while staying inside the clearance (about 13 tiles at the
		// default width) so a meander never bends into a neighbouring river. One wave per 34 tiles,
		// plus a quarter-weight wave 2.3 times as fast (not a whole multiple, so the pattern does
		// not visibly repeat).
		const double amplitude = std::min(6.5, 0.1 * span) * meander * meanderScale;
		const double waves = std::max(1.0, span / 34.0);
		const double phase1 = between(context, kRiverStream, 0, 2 * kPi);
		const double phase2 = between(context, kRiverStream, 0, 2 * kPi);
		const double last = double(base.size() - 1);
		std::vector<Vec> bent(base.size());
		for (size_t i = 0; i < base.size(); ++i)
		{
			const double t = last > 0 ? i / last : 0;
			const Vec direction =
				normalized(base[std::min(base.size() - 1, i + 1)] - base[i ? i - 1 : 0]);
			const double offset = amplitude * std::sin(kPi * t) *
								  (0.75 * std::sin(2 * kPi * waves * t + phase1) +
								   0.25 * std::sin(2 * kPi * 2.3 * waves * t + phase2));
			bent[i] = base[i] + Vec{-direction.y, direction.x} * offset;
		}
		return resample(bent);
	}

	// Where along the network a tributary may join: not on the delta, not at a spring or a
	// junction, and not beside another tributary's mouth.
	bool attachable(int r, int i, Vec source) const
	{
		const Reach &reach = reaches[r];
		if (reach.distributary)
			return false;
		const double s = i * kSpacing;
		// Not within 8 tiles of either end: a junction right at a spring or mouth would read as two
		// rivers touching, not one joining the other.
		if (s < 8 || reach.length() - s < 8)
			return false;
		// Junctions on the same bank well apart leave straight stretches between them to ford, and
		// send later springs to join tributaries instead of all lining up along the trunk; one from
		// the opposite bank only needs room for its own mouth.
		const int side = sideOf(r, i, source);
		for (const auto &join : joins[r])
			if (std::abs(i - join.first) * kSpacing < (join.second == side ? 20 : 8))
				return false;
		return true;
	}

	std::vector<Attachment> attachments(Vec source, int firstReach = 0) const
	{
		std::vector<Attachment> out;
		for (int r = firstReach; r < int(reaches.size()); ++r)
			for (int i = 0; i < int(reaches[r].points.size()); i += 2)
			{
				if (!attachable(r, i, source))
					continue;
				const Vec p = reaches[r].points[i];
				const double du = centred(p.x - source.x, along), dv = p.y - source.y;
				if (dv < std::max(4.0, kSlope * std::abs(du)))
					continue;
				out.push_back({du * du + dv * dv, r, i});
			}
		std::sort(out.begin(), out.end(),
				  [](const Attachment &a, const Attachment &b)
				  {
					  if (a.distance2 != b.distance2)
						  return a.distance2 < b.distance2;
					  return a.reach != b.reach ? a.reach < b.reach : a.index < b.index;
				  });
		return out;
	}

	struct Verdict
	{
		bool ok = false;
		int blocking = -1; // the other river the path ran into, when that is why it was refused
		Vec where{0, 0};
	};

	Verdict review(const std::vector<Vec> &points, int parent) const
	{
		Verdict verdict;
		const size_t n = points.size();
		// A river under 12 tiles long is a pond, not a tributary, and cannot hold a ford.
		if ((n - 1) * kSpacing < 12)
			return verdict;
		const double joinZone = clearance + 4;
		for (size_t i = 0; i < n; i += 2)
		{
			const double toEnd = (n - 1 - i) * kSpacing;
			const Vec p = points[i];
			if (toEnd > 4 && !inland(p, northMargin, southMargin))
				return verdict;
			if (toEnd <= 6)
				continue;
			// Clear of every other river; and while it swings in to join its parent, arriving at an
			// angle rather than running alongside it.
			// Not near: it is a legacy macro in Windows' windef.h and expands to nothing there.
			int nearestRiver = -1;
			if (nearest2(p, parent, -1, &nearestRiver) <
				sq(toEnd > joinZone ? clearance : 0.75 * clearance))
			{
				verdict.blocking = nearestRiver;
				verdict.where = p;
				return verdict;
			}
			if (nearest2(p, -1, parent) < sq(std::min(clearance, 0.35 * toEnd)))
				return verdict;
		}
		verdict.ok = true;
		return verdict;
	}

	void attachSources(const std::vector<Vec> &sources, GenerationContext &context)
	{
		const double none = std::numeric_limits<double>::max();
		std::vector<double> cached(sources.size(), none);
		std::vector<unsigned char> alive(sources.size(), 1);
		for (size_t k = 0; k < sources.size(); ++k)
		{
			const auto list = attachments(sources[k]);
			if (!list.empty())
				cached[k] = list.front().distance2;
		}
		while (true)
		{
			int pick = -1;
			for (size_t k = 0; k < sources.size(); ++k)
				if (alive[k] && cached[k] < none && (pick < 0 || cached[k] < cached[pick]))
					pick = int(k);
			if (pick < 0)
				return;
			const auto list = attachments(sources[pick]);
			if (list.empty())
			{
				alive[pick] = 0;
				continue;
			}
			// A cached distance can only be optimistic (junctions since added rule points out), so
			// a spring whose real best is further than cached waits its proper turn.
			if (list.front().distance2 > cached[pick] + 1e-9)
			{
				cached[pick] = list.front().distance2;
				continue;
			}
			alive[pick] = 0;
			std::vector<Vec> tried;
			int added = -1;
			for (const Attachment &a : list)
			{
				// Up to 12 join points, skipping any within 6 tiles (squared 36) of one already
				// tried, since nearby points fail for the same reason; a spring that fits none is
				// dropped and a fresh one sampled next round.
				if (tried.size() >= 12 || added >= 0)
					break;
				const Vec p = reaches[a.reach].points[a.index];
				bool repeat = false;
				for (Vec t : tried)
					repeat = repeat || distance2(t, p) < 36;
				if (repeat)
					continue;
				tried.push_back(p);
				// A full meander first, then a gentler one. A river joins whatever river it runs
				// into: a path refused for passing too near another river is tried again as its
				// tributary.
				int target = a.reach, index = a.index;
				// A refused path may hop to the river that blocked it, up to 3 times; the gentler
				// meander (0.35) is tried when the full one bends into something.
				for (int hop = 0; hop < 3 && added < 0; ++hop)
				{
					Verdict last;
					for (double meander : {1.0, 0.35})
					{
						Reach reach;
						reach.points = path(sources[pick], reaches[target].points[index],
											tangent(target, index), meander, context);
						last = review(reach.points, target);
						if (!last.ok)
							continue;
						reach.parent = target;
						reach.joinIndex = index;
						const int side = sideOf(target, index, sources[pick]);
						added = add(std::move(reach));
						joins[target].push_back({index, side});
						break;
					}
					if (added >= 0 || last.blocking < 0)
						break;
					// Nothing joins the delta itself: a path that runs into it joins the trunk
					// above it.
					const int blocking =
						reaches[last.blocking].distributary ? trunk : last.blocking;
					const int next =
						blocking >= 0 ? nearestAttachable(blocking, last.where, sources[pick]) : -1;
					if (next < 0)
						break;
					target = blocking;
					index = next;
				}
			}
			if (added < 0)
				continue;
			for (size_t k = 0; k < sources.size(); ++k)
			{
				if (!alive[k])
					continue;
				if (nearest2(sources[k]) < sq(clearance))
				{
					alive[k] = 0; // it would only add a stub beside the river that just passed it
					continue;
				}
				const auto fresh = attachments(sources[k], added);
				if (!fresh.empty())
					cached[k] = std::min(cached[k], fresh.front().distance2);
			}
		}
	}

  private:
	int column(Vec p) const { return std::min(columns - 1, int(wrapped(p.x, along) / cellW)); }
	int row(Vec p) const { return std::clamp(int(std::floor(p.y / cellH)), 0, rows - 1); }
	size_t cellOf(Vec p) const { return size_t(row(p)) * columns + column(p); }

	int along, across;
	const Ripple &north, &south;
	double clearance, northMargin, southMargin;
	int columns, rows;
	double cellW, cellH;
	std::vector<std::vector<std::pair<int, int>>> cells;
};

// Fords go where a river can be crossed cleanly: the middle of every straight, uncluttered run of
// river, longest runs first, about one per `spacing` tiles of each reach.
void chooseFords(Layout &layout, const WatershedOptions &o)
{
	const double spacing = kFordSpacing[std::clamp(o.fords, 1, 5) - 1];
	const Frame &frame = layout.frame;
	auto distance2 = [&](Vec a, Vec b)
	{ return sq(centred(a.x - b.x, frame.width)) + sq(centred(a.y - b.y, frame.height)); };
	const int count = int(layout.reaches.size());
	const ChannelIndex channels(layout);
	std::vector<int> order;
	for (int r = layout.trunk; r < count; ++r)
		order.push_back(r);
	for (int r = 0; r < layout.trunk; ++r)
		order.push_back(r);
	for (int r : order)
	{
		const Reach &reach = layout.reaches[r];
		const int n = int(reach.points.size());
		const double len = reach.length();
		// A reach shorter than 20 tiles, or than half the ford spacing, gets no ford: it is short
		// enough to walk round, through its spring.
		if (len < std::max(20.0, spacing / 2))
			continue;
		auto valid = [&](int i)
		{
			// 16 points is 8 tiles: a ford needs straight channel on both sides of it, so not at
			// the very ends.
			if (i < 16 || i >= n - 16)
				return false;
			const double radius = reach.radius[i], span = radius + kFordReach;
			// Not within 6 tiles of the coast beyond its own span, where the ford would run into
			// the beach.
			if (reach.coastGap[i] < span + 6)
				return false;
			for (int j : layout.joins[r])
				// Not within 8 tiles past the channel's radius of a junction, where a crossing
				// would touch two rivers.
				if (std::abs(i - j) * kSpacing < radius + 8)
					return false;
			// Only on a straight stretch, eight tiles either way, where the channel runs on in line
			// beyond both sides of the ford and is no wider across than its radius.
			const Vec before = reach.points[i] - reach.points[i - 16];
			const Vec after = reach.points[i + 16] - reach.points[i];
			// At most a 25 degree bend across the 16 tiles centred on the ford: on a sharper bend
			// the sand strip would cut the channel obliquely and could leave water round one end.
			if (dot(normalized(before), normalized(after)) < std::cos(25 * kPi / 180))
				return false;
			// The crossing, and dry ground a little past both of its ends, touch no other channel:
			// a ford crosses one river, not a junction, a spring's pond or a neighbouring bend.
			const Vec along = normalized(reach.points[i + 2] - reach.points[i - 2]);
			const Vec across{-along.y, along.x};
			for (double s = -(span + 1); s <= span + 1 + 1e-9; s += 1.0)
				for (double a : {-kFordHalfWidth, 0.0, kFordHalfWidth})
					if (!channels.clear(reach.points[i] + across * s + along * a,
										std::abs(s) <= span ? 1.5 : 0.5, r, i, span + 6))
						return false;
			return true;
		};
		std::vector<std::pair<int, int>> runs; // first and last fordable point, a tile apart
		for (int i = 12; i < n - 12; i += 2)
		{
			if (!valid(i))
				continue;
			if (!runs.empty() && runs.back().second == i - 2)
				runs.back().second = i;
			else
				runs.push_back({i, i});
		}
		struct Spot
		{
			int index;
			int run;
		};
		std::vector<Spot> spots;
		for (const auto &run : runs)
		{
			const int steps = (run.second - run.first) / 2;
			const int extra = int(steps / spacing);
			for (int k = 0; k <= extra; ++k)
				spots.push_back({run.first + 2 * int(steps * (k + 0.5) / (extra + 1)), steps});
		}
		std::stable_sort(spots.begin(), spots.end(),
						 [](const Spot &a, const Spot &b) { return a.run > b.run; });
		const int limit = std::max(1, int(std::lround(len / spacing)));
		std::vector<int> chosen;
		for (const Spot &spot : spots)
		{
			if (int(chosen.size()) >= limit)
				break;
			const double span = reach.radius[spot.index] + kFordReach;
			bool apart = true;
			for (int c : chosen)
				// Fords on one reach at least three quarters of the spacing apart, and 10 tiles
				// clear of any other ford, so each crossing is its own chokepoint rather than a
				// wide shared one.
				apart = apart && std::abs(c - spot.index) * kSpacing >= 0.75 * spacing;
			for (const Ford &f : layout.fords)
				apart = apart &&
						distance2(reach.points[spot.index], f.center) >= sq(f.span + span + 10);
			if (!apart)
				continue;
			chosen.push_back(spot.index);
			const Vec along =
				normalized(reach.points[spot.index + 2] - reach.points[spot.index - 2]);
			layout.fords.push_back({reach.points[spot.index], along, Vec{-along.y, along.x}, span});
		}
	}
}

// The whole plan: a pure function of the request's size, options and seed.
Layout planLayout(int width, int height, const WatershedOptions &o, GenerationContext &context)
{
	Layout layout;
	Frame &frame = layout.frame;
	frame.width = width;
	frame.height = height;
	// Any of the four sides on a square map. On a rectangular one the rivers run the long way, with
	// the sea across one of its short ends: one network cannot gather a coast twice as long as the
	// land is deep, and would leave most of the map a desert.
	frame.orientation = int(context.bounded(kLayoutStream, width == height ? 4 : 2));
	if (width > height)
		frame.orientation += 2;
	frame.along = frame.orientation < 2 ? width : height;
	frame.across = frame.orientation < 2 ? height : width;
	const double along = frame.along, across = frame.across;

	// One band of sea along the map's edge: deep off the delta, and a narrow strait along the
	// uplands on the far side of the torus seam.
	// The sea band grows with the map but stays between 16 and 64 tiles: 44 on a 256 map. It is a
	// band on the torus, so a third of it (the north ripple, 0.35 of it) lies past the seam as a
	// narrow strait off the uplands and two thirds as the deep water off the delta. The delta coast
	// ripples more (0.2 of the band) than the strait (0.08, plus a tile).
	const double sea = std::clamp(std::round(8 + 0.14 * across), 16.0, 64.0);
	layout.north = makeRipple(context, 0.35 * sea, 0.08 * sea + 1.0, frame.along);
	layout.south = makeRipple(context, across - 0.65 * sea, 0.2 * sea, frame.along);

	const double minimumRadius = channelRadius(o.riverWidth);
	// How fast rivers widen downstream, more for wider settings. The clearance keeps two channels
	// of the estimated width apart by 5 tiles of floodplain between their banks; the margins keep
	// every river's banks 8 tiles from the strait and 6 from the delta coast, so no river spills
	// into the sea along its side.
	const double gain = 0.35 + 0.1 * o.riverWidth;
	const double estimate = minimumRadius + 0.5;
	const double clearance = 2 * estimate + 5;
	const double northMargin = estimate + 8, southMargin = estimate + 6;
	RiverPlanner planner(frame, layout.north, layout.south, clearance, northMargin, southMargin);
	planner.meanderScale = o.meanders ? 1.0 : 0.0;

	context.telemetry.measure("watershed.frame.orientation", frame.orientation);
	context.telemetry.measure("watershed.sea.depth", sea);
	context.telemetry.measure("watershed.channels.minimum-radius", minimumRadius);
	context.telemetry.measure("watershed.channels.clearance", clearance);
	// The delta: one to three distributaries fanning out from an apex to the coast. Without a
	// delta there is no lobe and only the middle mouth is kept; the others are still planned, so
	// every later draw is the one it would have been.
	// The apex sits 12 to 44 tiles inland (37 on a 256 map) and mouths are spread 18 to 44 tiles
	// apart along the coast (41): wide enough that the land between two distributaries holds a
	// colony's fields, and no more mouths than fit in 70% of the coast.
	const double deltaLength = std::clamp(0.12 * across + 6, 12.0, 44.0);
	const double spread = std::clamp(0.16 * along, 18.0, 44.0);
	const int mouthLimit = std::max(1, int(0.7 * along / spread) + 1);
	const int mouthCount = std::min(mouthLimit, 1 + int(context.bounded(kLayoutStream, 3)));
	const double u0 = between(context, kLayoutStream, 0, along);
	layout.south.lobeCentre = u0;
	// The delta pushes the coast out by 30% of the sea band in a bump somewhat wider than the
	// mouths' spread, the land a real delta builds from silt.
	layout.south.lobeHeight = o.delta ? 0.3 * sea : 0.0;
	layout.south.lobeWidth = 1.1 * spread + 6;
	const Vec apex{u0, layout.south.at(u0) - deltaLength};
	// How the trunk's flow divides among 1, 2 or 3 distributaries, the middle one a little larger,
	// so each mouth's width follows its share.
	static const double shares[3][3] = {{1, 0, 0}, {0.5, 0.5, 0}, {0.32, 0.36, 0.32}};
	std::vector<Vec> mouths;
	for (int m = 0; m < mouthCount; ++m)
	{
		const double u = u0 + (m - (mouthCount - 1) / 2.0) * spread *
								  between(context, kLayoutStream, 0.85, 1.15);
		Reach reach;
		reach.points = planner.path(apex, {u, layout.south.at(u) + std::min(8.0, 0.25 * sea)},
									{0, 1}, 0.5, context);
		reach.distributary = true;
		if (!o.delta && m != mouthCount / 2)
			continue;
		mouths.push_back({u, layout.south.at(u)});
		planner.add(std::move(reach));
	}

	// The trunk rises well up in the uplands; every other spring joins the network it starts.
	// The trunk's head lies within 15% of the coast's length to either side of the delta, and 10%
	// to 30% of the way down from the uplands' margin toward the apex: high enough that the trunk
	// crosses most of the land and every later spring has a river to run down to.
	const double headU = u0 + between(context, kLayoutStream, -0.15, 0.15) * along;
	const double top = layout.north.at(headU) + northMargin;
	const Vec head{headU,
				   top + std::max(0.0, apex.y - top) * between(context, kLayoutStream, 0.1, 0.3)};
	{
		Reach reach;
		reach.points = planner.path(head, apex, {0, 1}, 1.0, context);
		layout.trunk = planner.add(std::move(reach));
		planner.trunk = layout.trunk;
	}
	const int trunk = layout.trunk;

	const double landArea = along * (across - sea);
	// One spring per 6700 tiles of land at density 1, per 1300 at the default 5 (about 41
	// tributaries on a 256 map). Springs are spread by 70% of the spacing their share of land would
	// give, loose enough that the tree still gets its branches and tight enough that no stretch of
	// upland is left without a river.
	const int wanted = int(std::lround(landArea * o.riverDensity * 1.5e-4));
	const double sourceSpacing = 0.7 * std::sqrt(landArea / (wanted + 1.0));
	context.telemetry.measure("watershed.springs.requested", wanted);
	context.telemetry.measure("watershed.springs.spacing", sourceSpacing);
	// A spring that finds no way onto the network is dropped, so springs are sampled again wherever
	// there is still room until enough have joined it. Up to six rounds of resampling, each with up
	// to 60 tries per missing spring: a cap on the work, not a promise; when the land is too
	// crowded by rivers for another spring to join, the map simply has fewer tributaries.
	for (int round = 0; round < 6; ++round)
	{
		const int missing = wanted - (int(planner.reaches.size()) - trunk - 1);
		if (missing <= 0)
			break;
		std::vector<Vec> sources;
		for (int attempt = 0; attempt < 60 * missing && int(sources.size()) < missing; ++attempt)
		{
			const double u = between(context, kRiverStream, 0, along);
			// Upstream of the delta's apex: nearer the sea than that, there is no river to run down
			// to.
			const double lo = layout.north.at(u) + northMargin;
			const double hi =
				std::min(layout.south.at(u) - (deltaLength + southMargin), apex.y - 6);
			const double v = between(context, kRiverStream, 0, 1);
			if (hi <= lo)
				continue;
			const Vec s{u, lo + (hi - lo) * v};
			bool clear = planner.nearest2(s) >= sq(clearance);
			for (size_t k = 0; clear && k < sources.size(); ++k)
				clear = planner.distance2(s, sources[k]) >= sq(sourceSpacing);
			for (int r = trunk + 1; clear && r < int(planner.reaches.size()); ++r)
				clear =
					planner.distance2(s, planner.reaches[r].points.front()) >= sq(sourceSpacing);
			if (clear)
				sources.push_back(s);
		}
		context.telemetry.measure("watershed.springs.sampled", sources.size(), round);
		planner.attachSources(sources, context);
		context.telemetry.measure("watershed.tributaries.after-round",
								  int(planner.reaches.size()) - trunk - 1, round);
	}

	// Width grows with the number of springs upstream.
	const int count = int(planner.reaches.size());
	std::vector<double> outflow(count, 1.0);
	std::vector<std::vector<int>> children(count);
	for (int r = count - 1; r > trunk; --r)
	{
		outflow[planner.reaches[r].parent] += outflow[r];
		children[planner.reaches[r].parent].push_back(r);
	}
	auto radiusFor = [&](double flow)
	// Width grows with the square root of the springs upstream, as a river's width grows with the
	// square root of its discharge, and is capped 3.5 tiles above the spring's width so the trunk
	// stays crossable at fords and does not swallow its floodplain.
	{ return std::min(minimumRadius + 3.5, minimumRadius + gain * (std::sqrt(flow) - 1)); };
	for (int r = trunk; r < count; ++r)
	{
		Reach &reach = planner.reaches[r];
		std::vector<std::pair<int, double>> inflows;
		for (int c : children[r])
			inflows.push_back({planner.reaches[c].joinIndex, outflow[c]});
		std::sort(inflows.begin(), inflows.end());
		double flow = 1;
		size_t next = 0;
		reach.radius.resize(reach.points.size());
		for (size_t i = 0; i < reach.points.size(); ++i)
		{
			while (next < inflows.size() && inflows[next].first <= int(i))
				flow += inflows[next++].second;
			reach.radius[i] = radiusFor(flow);
		}
	}
	const int distributaries = int(mouths.size());
	for (int m = 0; m < distributaries; ++m)
	{
		Reach &reach = planner.reaches[m];
		const double radius =
			radiusFor(std::max(1.0, outflow[trunk] * shares[distributaries - 1][m]));
		const double last = double(reach.points.size() - 1);
		reach.radius.resize(reach.points.size());
		for (size_t i = 0; i < reach.points.size(); ++i)
			// Distributaries widen by 0.8 tiles toward the sea, so the mouths flare.
			reach.radius[i] = radius + 0.8 * (i / last);
	}

	// Into map coordinates.
	for (Reach &reach : planner.reaches)
	{
		reach.coastGap.resize(reach.points.size());
		for (size_t i = 0; i < reach.points.size(); ++i)
		{
			const Vec c = reach.points[i];
			reach.coastGap[i] = std::min(c.y - layout.north.at(c.x), layout.south.at(c.x) - c.y);
		}
	}
	for (int r = trunk + 1; r < count; ++r)
	{
		const Reach &reach = planner.reaches[r];
		layout.junctions.push_back(
			frame.toMap(planner.reaches[reach.parent].points[reach.joinIndex]));
	}
	layout.junctions.push_back(frame.toMap(apex));
	for (int r = trunk; r < count; ++r)
	{
		std::vector<Vec> line;
		Vec p = planner.reaches[r].points.front();
		for (int k = 0; k < frame.across * 2; ++k)
		{
			line.push_back(frame.toMap(p));
			if (p.y < layout.north.at(p.x) - 1)
				break;
			p.y -= kSpacing;
		}
		layout.divides.push_back(std::move(line));
	}
	for (Vec m : mouths)
		layout.mouths.push_back(frame.toMap(m));
	for (Reach &reach : planner.reaches)
		for (Vec &p : reach.points)
			p = frame.toMap(p);
	layout.reaches = std::move(planner.reaches);
	layout.joins.resize(planner.joins.size());
	for (size_t r = 0; r < planner.joins.size(); ++r)
		for (const auto &join : planner.joins[r])
			layout.joins[r].push_back(join.first);
	chooseFords(layout, o);
	context.telemetry.measure("watershed.tributaries.actual", count - trunk - 1);
	context.telemetry.measure("watershed.delta.mouths", layout.mouths.size());
	context.telemetry.measure("watershed.fords.actual", layout.fords.size());
	if (count - trunk - 1 < wanted)
		context.telemetry.fallback("watershed.springs.omitted",
								   "Bounded resampling could not attach all requested springs");
	return layout;
}

// Distance in fifths of a tile (5 across, 7 diagonally) from every vertex to the nearest water.
std::vector<int> waterDistance(const std::vector<unsigned char> &terrain, int w, int h)
{
	const int unreached = std::numeric_limits<int>::max();
	std::vector<int> distance(terrain.size(), unreached);
	std::array<std::vector<int>, 8> buckets;
	size_t pending = 0;
	for (size_t i = 0; i < terrain.size(); ++i)
		if (terrain[i] == WATER)
		{
			distance[i] = 0;
			buckets[0].push_back(int(i));
			++pending;
		}
	for (int current = 0; pending > 0; ++current)
	{
		std::vector<int> items;
		items.swap(buckets[current % 8]);
		pending -= items.size();
		for (int p : items)
		{
			if (distance[p] != current)
				continue;
			const int x = powerOfTwoRemainder(p, w), y = p / w;
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					if (!dx && !dy)
						continue;
					const int q = wrapIndex(y + dy, h) * w + wrapIndex(x + dx, w);
					const int next = current + (dx && dy ? 7 : 5);
					if (next < distance[q])
					{
						distance[q] = next;
						buckets[next % 8].push_back(q);
						++pending;
					}
				}
		}
	}
	return distance;
}

std::vector<unsigned char> stampTerrain(const Layout &layout, const WatershedOptions &o,
										GenerationContext &context)
{
	const Frame &frame = layout.frame;
	const int w = frame.width, h = frame.height;
	std::vector<unsigned char> terrain(size_t(w) * h, GRASS);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const Vec c = frame.toCanonical({double(x), double(y)});
			if (c.y < layout.north.at(c.x) || c.y > layout.south.at(c.x))
				terrain[size_t(y) * w + x] = WATER;
		}
	auto disc = [&](Vec centre, double radius)
	{
		const int x0 = int(std::floor(centre.x - radius)), x1 = int(std::ceil(centre.x + radius));
		const int y0 = int(std::floor(centre.y - radius)), y1 = int(std::ceil(centre.y + radius));
		for (int y = y0; y <= y1; ++y)
			for (int x = x0; x <= x1; ++x)
				if (sq(x - centre.x) + sq(y - centre.y) <= radius * radius)
					terrain[size_t(wrapIndex(y, h)) * w + wrapIndex(x, w)] = WATER;
	};
	for (const Reach &reach : layout.reaches)
	{
		for (size_t i = 0; i < reach.points.size(); ++i)
			disc(reach.points[i], reach.radius[i]);
		if (!reach.distributary)
			disc(reach.points.front(), reach.radius.front() + 1.3); // the spring's pond
	}

	// Uplands far from any water dry out to sand. The floor keeps a floodplain of grass wide enough
	// to farm and build on beside every river, whatever the setting.
	if (o.dryness > 0)
	{
		const std::vector<int> distance = waterDistance(terrain, w, h);
		std::mt19937 &random = context.stream("watershed-terrain");
		const PeriodicNoise coarse(w, h, 28, random), fine(w, h, 9, random);
		const double reach = 24.0 - 1.3 * o.dryness;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const size_t i = size_t(y) * w + x;
				if (terrain[i] != GRASS)
					continue;
				const double n = 0.7 * coarse.at(x, y) + 0.3 * fine.at(x, y);
				// Distance is in fifths of a tile. Ground dries to sand from `reach` tiles out
				// (22.7 at dryness 1, 17.5 at 5 and 11 at 10; 0 skips drying), pushed 6 tiles
				// either way by the noise so the desert edge is ragged, and never within 11 tiles
				// of water: the floodplain where fields regrow and colonies build.
				if (distance[i] > 5 * std::max(11.0, reach + 12.0 * (n - 0.5)))
					terrain[i] = SAND;
			}
	}

	// Map::layBeaches' rule, applied to every vertex at once: water touching grass and grass
	// touching water both become sand, so every shore gets the same sand on both sides and the
	// result is already a fixed point of layBeaches.
	const std::vector<unsigned char> before = terrain;
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const size_t i = size_t(y) * w + x;
			if (before[i] == SAND)
				continue;
			const unsigned char other = before[i] == WATER ? GRASS : WATER;
			for (int dy = -1; dy <= 1 && terrain[i] != SAND; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
					if (before[size_t(wrapIndex(y + dy, h)) * w + wrapIndex(x + dx, w)] == other)
					{
						terrain[i] = SAND;
						break;
					}
		}
	for (const Ford &f : layout.fords)
		stampFord(terrain, Torus{w, h}, asSandFord(f));
	return terrain;
}

// Every ford interrupts a real channel - open water runs on in line just upstream and downstream
// of it - is open from bank to bank along three parallel lines, and reaches dry land at both
// ends (fordFault, Channels.h). `water(x, y)` answers for a tile.
template <typename Water> std::string checkFords(const Layout &layout, Water water)
{
	const Torus t{layout.frame.width, layout.frame.height};
	for (const Ford &f : layout.fords)
		if (const std::string fault = fordFault(t, asSandFord(f), water); !fault.empty())
			return fault;
	return "";
}

// Every channel keeps a 4-connected core of open water from its spring to where it ends, except
// where a ford crosses it - so the fords are the only way over on foot (channelCoreFault,
// Channels.h); the check starts afresh past every ford and where a reach meets the sea.
template <typename Water> std::string checkChannels(const Layout &layout, Water water)
{
	const Torus t{layout.frame.width, layout.frame.height};
	for (const Reach &reach : layout.reaches)
	{
		std::vector<ShapePoint> line;
		line.reserve(reach.points.size());
		for (const Vec &p : reach.points)
			line.push_back({p.x, p.y});
		const auto skip = [&](int i)
		{
			if (reach.coastGap[i] < 2.0)
				return true;
			for (const Ford &f : layout.fords)
				if (asSandFord(f).covers(t, line[i].x, line[i].y, 2, 1))
					return true;
			return false;
		};
		if (const std::string fault = channelCoreFault(t, line, skip, water); !fault.empty())
			return fault;
	}
	return "";
}

// Labels 8-connected components of open tiles; closed tiles get -1.
std::vector<int> components(const std::vector<unsigned char> &open, int w, int h, int &count)
{
	const std::vector<int> label = connectedRegions(open, w, h, true, GridNeighbors::Eight);
	count = label.empty() ? 0 : *std::max_element(label.begin(), label.end()) + 1;
	return label;
}

// The finished terrain seen tile by tile.
struct Tiles
{
	int w = 0, h = 0;
	std::vector<unsigned char> water; // pure plain water: where algae stand
	std::vector<unsigned char> grass; // crop land: every corner grass or loam (2.0 levees)
	std::vector<unsigned char> walkable;
	std::vector<int> waterSteps; // 8-neighbour steps to the nearest tile of water corners, deep or plain
	std::vector<int> grassDepth; // 8-neighbour steps to the nearest tile that isn't crop land
	std::vector<int> component;  // walkable component, -1 on impassable ground
	int mainComponent = -1;
};

// The tiles whose four corners all hold one of `types` (a mechanic sketch: canonical types only).
std::vector<unsigned char> tilesOf(const std::vector<unsigned char> &terrain, int w, int h,
								   std::initializer_list<unsigned char> types)
{
	const Torus t{w, h};
	std::vector<unsigned char> corner(terrain.size(), 0), tiles(terrain.size(), 0);
	for (size_t i = 0; i < terrain.size(); ++i)
		corner[i] = std::find(types.begin(), types.end(), terrain[i]) != types.end();
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
			tiles[size_t(y) * w + x] = corner[t.at(x, y)] && corner[t.at(x + 1, y)] &&
									   corner[t.at(x, y + 1)] && corner[t.at(x + 1, y + 1)];
	return tiles;
}

Tiles tileView(const std::vector<unsigned char> &terrain, int w, int h)
{
	Tiles t;
	t.w = w;
	t.h = h;
	const size_t n = size_t(w) * h;
	t.water = pureTiles(terrain, Torus{w, h}, WATER);
	t.grass = tilesOf(terrain, w, h, {GRASS, LOAM});
	t.walkable = walkableTiles(terrain, Torus{w, h});
	t.waterSteps = stepsFrom(Torus{w, h}, tilesOf(terrain, w, h, {WATER, DEEP_WATER}));
	std::vector<unsigned char> land(n), notGrass(n);
	for (size_t i = 0; i < n; ++i)
	{
		land[i] = t.walkable[i];
		notGrass[i] = !t.grass[i];
	}
	t.grassDepth = stepsFrom(Torus{w, h}, notGrass);
	int count = 0;
	t.component = components(land, w, h, count);
	std::vector<int> sizes(count, 0);
	for (int c : t.component)
		if (c >= 0)
			++sizes[c];
	if (count)
		t.mainComponent = int(std::max_element(sizes.begin(), sizes.end()) - sizes.begin());
	return t;
}

// The banks: land split by the rivers, by every ford as if it were still water, and by a line
// from each spring upstream to the sea, so the ground either side of a river counts as two banks
// even though a colony could walk around its spring.
std::vector<int> bankRegions(const Layout &layout, const Tiles &t)
{
	const int w = t.w, h = t.h;
	std::vector<unsigned char> open(t.water.size());
	for (size_t i = 0; i < open.size(); ++i)
		open[i] = t.walkable[i];
	auto close = [&](int x, int y) { open[size_t(wrapIndex(y, h)) * w + wrapIndex(x, w)] = 0; };
	for (const Ford &f : layout.fords)
	{
		const int reach = int(std::ceil(f.span + kFordHalfWidth)) + 2;
		const int cx = int(std::floor(f.center.x)), cy = int(std::floor(f.center.y));
		for (int dy = -reach; dy <= reach; ++dy)
			for (int dx = -reach; dx <= reach; ++dx)
			{
				const Vec d{cx + dx + 0.5 - f.center.x, cy + dy + 0.5 - f.center.y};
				if (std::abs(dot(d, f.along)) <= kFordHalfWidth + 1 &&
					std::abs(dot(d, f.across)) <= f.span + 1)
					close(cx + dx, cy + dy);
			}
	}
	for (const auto &line : layout.divides)
		for (Vec p : line)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
					close(int(std::floor(p.x)) + dx, int(std::floor(p.y)) + dy);
	int count = 0;
	return components(open, w, h, count);
}

// Swarm anchors on the floodplain of the main landmass, clear of the fords, spread as far apart
// as possible and, where the map allows, each on a bank of its own.
std::vector<MapGeneratorPoint> chooseSites(const Layout &layout, const Tiles &t,
										   const std::vector<int> &regions,
										   const Fertility::Field &fertility, int teams,
										   GenerationContext &context, std::string &detail)
{
	const int w = t.w, h = t.h;
	struct Site
	{
		int x, y, region;
		double fertility;
	};
	std::vector<Site> candidates;
	for (int y = 0; y < h; y += 2)
		for (int x = 0; x < w; x += 2)
		{
			const size_t c = size_t(powerOfTwoRemainder(y + 2, h)) * w + powerOfTwoRemainder(x + 2, w);
			if (t.component[c] != t.mainComponent || regions[c] < 0 ||
				t.waterSteps[c] < kColonyWaterNear || t.waterSteps[c] > kColonyWaterFar)
				continue;
			bool open = true;
			// An 8x8 square of grass round the 4x4 swarm, so it has pure grass to stand on and a
			// ring for its workers.
			for (int dy = -2; dy <= 5 && open; ++dy)
				for (int dx = -2; dx <= 5 && open; ++dx)
					open = t.grass[size_t(wrapIndex(y + dy, h)) * w + wrapIndex(x + dx, w)] != 0;
			const Vec centre{x + 2.0, y + 2.0};
			for (size_t k = 0; open && k < layout.fords.size(); ++k)
			{
				const Ford &f = layout.fords[k];
				// Colonies start 12 tiles clear of every ford, so no swarm sits on a crossing and
				// blocks it.
				open =
					sq(centred(centre.x - f.center.x, w)) + sq(centred(centre.y - f.center.y, h)) >=
					sq(f.span + 12);
			}
			if (!open)
				continue;
			// How fertile the ground a young colony works is, around the swarm.
			double sum = 0;
			int samples = 0;
			// Fertility sampled on a 3-tile grid over the 24x24 square round the swarm: the ground
			// its first workers will farm.
			for (int dy = -10; dy <= 13; dy += 3)
				for (int dx = -10; dx <= 13; dx += 3, ++samples)
					sum += fertility.at(wrapIndex(x + dx, w), wrapIndex(y + dy, h));
			candidates.push_back({x, y, regions[c], sum / samples});
		}
	context.telemetry.measure("watershed.starts.floodplain-candidates", candidates.size());
	if (int(candidates.size()) < teams)
	{
		detail = "only " + std::to_string(candidates.size()) + " floodplain sites for " +
				 std::to_string(teams) + " colonies";
		return {};
	}
	// Every colony starts on the more fertile half of the floodplain, so none is handed the dry
	// fringe while another gets the river bank; spacing is then chosen within that half.
	std::stable_sort(candidates.begin(), candidates.end(),
					 [](const Site &a, const Site &b) { return a.fertility > b.fertility; });
	const std::vector<Site> all = candidates;
	candidates.resize(std::max<size_t>(size_t(teams) * 6, candidates.size() / 2));
	if (candidates.size() > all.size())
		candidates = all;
	auto distance2 = [&](const Site &a, const Site &b)
	{ return sq(centred(double(a.x - b.x), w)) + sq(centred(double(a.y - b.y), h)); };
	std::vector<int> best;
	double bestScore = -1;
	std::vector<double> nearest(candidates.size());
	// 32 greedy spreads from random first sites, keeping the best; 16 on the fertile half first.
	for (int trial = 0; trial < 32; ++trial)
	{
		// Half the trials in the fertile half; if no spacing fits there, the rest use every site.
		if (trial == 16)
		{
			if (!best.empty())
				break;
			context.telemetry.fallback("watershed.starts.expanded-pool",
									   "No complete spread fit the preferred fertile candidates");
			candidates = all;
			nearest.assign(candidates.size(), 0);
		}
		std::vector<int> chosen{int(context.bounded(kStartStream, candidates.size()))};
		std::fill(nearest.begin(), nearest.end(), std::numeric_limits<double>::max());
		auto claim = [&](int k)
		{
			for (size_t c = 0; c < candidates.size(); ++c)
				nearest[c] = std::min(nearest[c], distance2(candidates[c], candidates[k]));
		};
		claim(chosen.front());
		while (int(chosen.size()) < teams)
		{
			int pick = -1;
			double pickScore = -1;
			for (size_t c = 0; c < candidates.size(); ++c)
			{
				if (nearest[c] < sq(kColonySpacing))
					continue;
				bool shared = false;
				for (int k : chosen)
					shared = shared || candidates[k].region == candidates[c].region;
				// A site on a bank that already holds a colony counts as 30% as far away: colonies
				// spread across banks first, so neighbours face each other over a river.
				const double score = nearest[c] * (shared ? 0.3 : 1.0);
				if (score > pickScore)
				{
					pickScore = score;
					pick = int(c);
				}
			}
			if (pick < 0)
				break;
			chosen.push_back(pick);
			claim(pick);
		}
		if (int(chosen.size()) < teams)
			continue;
		double closest = std::numeric_limits<double>::max();
		int shared = 0;
		for (size_t a = 0; a < chosen.size(); ++a)
			for (size_t b = a + 1; b < chosen.size(); ++b)
			{
				closest =
					std::min(closest, distance2(candidates[chosen[a]], candidates[chosen[b]]));
				shared += candidates[chosen[a]].region == candidates[chosen[b]].region;
			}
		const double score = (teams > 1 ? closest : 1.0) * std::pow(0.5, shared);
		if (score > bestScore)
		{
			bestScore = score;
			best = chosen;
		}
	}
	if (best.empty())
	{
		detail = "the floodplain sites are too close together for " + std::to_string(teams) +
				 " colonies";
		return {};
	}
	context.telemetry.measure("watershed.starts.spread-score", bestScore);
	context.telemetry.measure("watershed.starts.selected", best.size());
	std::vector<MapGeneratorPoint> sites;
	for (int k : best)
		sites.emplace_back(candidates[k].x, candidates[k].y);
	return sites;
}

// Clumps keep a gap of open ground between them, so no two can join into a wall.
class Reservations
{
  public:
	Reservations(int w, int h) : w(w), h(h), taken(size_t(w) * h, 0) {}
	bool free(int x, int y, int radius) const
	{
		const int reach = radius + 2;
		for (int dy = -reach; dy <= reach; ++dy)
			for (int dx = -reach; dx <= reach; ++dx)
				if (dx * dx + dy * dy <= reach * reach &&
					taken[size_t(wrapIndex(y + dy, h)) * w + wrapIndex(x + dx, w)])
					return false;
		return true;
	}
	void mark(size_t i) { taken[i] = 1; }
	void reserve(int x, int y, int radius)
	{
		const int reach = radius + 1;
		for (int dy = -reach; dy <= reach; ++dy)
			for (int dx = -reach; dx <= reach; ++dx)
				if (dx * dx + dy * dy <= reach * reach)
					taken[size_t(wrapIndex(y + dy, h)) * w + wrapIndex(x + dx, w)] = 1;
	}

  private:
	int w, h;
	std::vector<unsigned char> taken;
};

// Every colony gets the same kit on its own floodplain: wheat and wood where the ground is most
// fertile, on different sides of the swarm, and a little stone on the drier side.
void placeStarterKits(GenerationWorld &game, GenerationContext &context, int teams, const Tiles &t,
					  const Fertility::Field &fertility, Reservations &reservations)
{
	GenerationMap &map = game.map;
	const int w = map.getW(), h = map.getH();
	const auto workers = unitTilesByTeam(map, teams);
	for (int team = 0; team < teams; ++team)
	{
		const std::vector<int> distance =
			stepsFrom(Torus(map), tileMask(Torus(map), workers[team]), walkableTiles(map));
		const int bx = context.bootX[team], by = context.bootY[team];
		const Vec centre{bx + 2.0, by + 2.0};
		struct Spot
		{
			int x, y, steps;
			Vec offset;
			std::uint32_t fertility;
		};
		std::vector<Spot> spots;
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x)
			{
				const int steps = distance[size_t(y) * w + x];
				// Kits go 6 to 22 steps from the colony's workers and outside the 15-tile square
				// round the swarm (7.5 each way), so they neither crowd the swarm nor lie beyond an
				// early worker's walk.
				if (steps < 6 || steps > 22 ||
					!map.isResourceAllowed(x, y, WHEAT))
					continue;
				const Vec offset{centred(x - centre.x, w), centred(y - centre.y, h)};
				if (std::max(std::abs(offset.x), std::abs(offset.y)) < 7.5)
					continue;
				spots.push_back({x, y, steps, offset, fertility.at(x, y)});
			}
		// On the preferred side at full size if possible; then on any side; then a smaller clump a
		// little further out that may sit beside another, for a colony on a narrow strip of
		// floodplain. Any route a kit closes is opened again by connectColonies.
		auto pick = [&](int nearSteps, int farSteps, bool fertile, const std::vector<Vec> &avoid,
						double minimumAngle, int radius) -> std::pair<const Spot *, int>
		{
			for (int pass = 0; pass < 3; ++pass)
			{
				const int size = pass < 2 ? radius : 1, reach = pass < 2 ? farSteps : farSteps + 8;
				const Spot *chosen = nullptr;
				for (const Spot &s : spots)
				{
					if (s.steps < nearSteps || s.steps > reach ||
						t.grassDepth[size_t(s.y) * w + s.x] <= size ||
						(pass < 2 && !reservations.free(s.x, s.y, size)))
						continue;
					bool apart = true;
					for (Vec a : avoid)
						apart = apart && (pass > 0 || dot(normalized(a), normalized(s.offset)) <=
														  std::cos(minimumAngle * kPi / 180));
					if (!apart)
						continue;
					if (!chosen || (fertile ? s.fertility > chosen->fertility
											: s.fertility < chosen->fertility))
						chosen = &s;
				}
				if (chosen)
					return {chosen, size};
			}
			return {nullptr, 0};
		};
		std::vector<Vec> used;
		for (const auto &kit : {std::pair<int, int>{WHEAT, 2}, std::pair<int, int>{WOOD, 2},
								std::pair<int, int>{STONE, 1}})
		{
			const bool stone = kit.first == STONE;
			// Wheat and wood 6 to 10 steps out on the most fertile ground, where they regrow, and
			// at least 100 degrees apart round the swarm so one never walls off the other; stone 10
			// to 14 steps out on the least fertile ground, where it takes nothing from farming, at
			// least 60 degrees from both.
			const auto [spot, size] =
				pick(stone ? 10 : 6, stone ? 14 : 10, !stone, used, stone ? 60 : 100, kit.second);
			if (!spot)
				continue;
			placeResourceClump(map, context, MapGeneratorPoint(spot->x, spot->y), kit.first, size);
			reservations.reserve(spot->x, spot->y, size);
			used.push_back(spot->offset);
		}
	}
}

// Farmland in ribbons along the rivers: clumps seeded on the most fertile free ground, 2:1 wheat
// to wood, with the crop chosen by a coarse field so stretches of bank favour one or the other.
void placeFarmland(GenerationWorld &game, GenerationContext &context, const Tiles &t,
				   const Fertility::Field &fertility, const std::vector<unsigned char> &keepClear,
				   Reservations &reservations, const WatershedOptions &o)
{
	GenerationMap &map = game.map;
	const int w = t.w, h = t.h;
	std::mt19937 &random = context.stream("watershed-farmland");
	// patch (6-tile features) breaks the ribbons into clumps with bare bank between them; crop
	// (20-tile features) picks the crop, so a stretch of bank tends to one of them.
	const PeriodicNoise patch(w, h, 6, random), crop(w, h, 20, random);
	struct Candidate
	{
		double score;
		int index;
	};
	std::vector<Candidate> order;
	// Ground under 5% fertility never gets farmland: crops there would never regrow once harvested.
	const std::uint32_t floor = Fertility::kScale / 20;
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const size_t i = size_t(y) * w + x;
			const std::uint32_t f = fertility.at(x, y);
			if (t.grassDepth[i] < 3 || keepClear[i] || f < floor ||
				!map.isResourceAllowed(x, y, WHEAT) || map.isResource(x, y))
				continue;
			order.push_back({f * (0.5 + patch.at(x + 0.5, y + 0.5)), int(i)});
		}
	std::sort(order.begin(), order.end(), [](const Candidate &a, const Candidate &b)
			  { return a.score != b.score ? a.score > b.score : a.index < b.index; });
	// Farmland covers a fifth of the eligible ground: dense ribbons along the banks, with room left
	// to walk and build between them. crop below 0.62 is wheat, the threshold that gives about two
	// wheat clumps for each wood.
	int budget = int(order.size()) / 5;
	// Other wheat or wood amounts than the default give each crop a budget of its own: its share
	// of the candidates the crop field gives it, scaled.
	const bool shared = o.wheat == 100 && o.wood == 100;
	int wheatBudget = 0, woodBudget = 0;
	if (!shared && !order.empty())
	{
		std::int64_t wheatCandidates = 0;
		for (const Candidate &c : order)
			wheatCandidates += crop.at(powerOfTwoRemainder(c.index, w) + 0.5, c.index / w + 0.5) < 0.62;
		const int wheatShare = int(budget * wheatCandidates / std::int64_t(order.size()));
		wheatBudget = int(scaledCount(wheatShare, o.wheat));
		woodBudget = int(scaledCount(budget - wheatShare, o.wood));
	}
	for (const Candidate &c : order)
	{
		if (shared ? budget <= 0 : wheatBudget <= 0 && woodBudget <= 0)
			break;
		const int x = powerOfTwoRemainder(c.index, w), y = c.index / w;
		// Two clumps in five are the larger radius 3 where the grass is deep enough to hold one.
		const int radius = context.bounded("resources", 5) < 2 && t.grassDepth[c.index] > 3 ? 3 : 2;
		if (!reservations.free(x, y, radius))
			continue;
		const int type = crop.at(x + 0.5, y + 0.5) < 0.62 ? WHEAT : WOOD;
		int &remaining = shared ? budget : type == WHEAT ? wheatBudget : woodBudget;
		if (remaining <= 0)
			continue;
		remaining -= placeResourceClump(map, context, MapGeneratorPoint(x, y), type, radius);
		reservations.reserve(x, y, radius);
	}
}

// Stone outcrops at the edge of the dry uplands, well away from the rivers.
void placeStone(GenerationWorld &game, GenerationContext &context, const Tiles &t,
				const std::vector<unsigned char> &keepClear, Reservations &reservations,
				int stonePercent)
{
	GenerationMap &map = game.map;
	const int w = t.w, h = t.h;
	std::vector<int> candidates;
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const size_t i = size_t(y) * w + x;
			// Stone goes on ground at least 9 steps from water, off the farmland, either where the
			// grass meets the dry sand (within 2 tiles of it) or deep in the uplands (14 steps or
			// more): a trip away from the river.
			if (!t.grass[i] || keepClear[i] || t.waterSteps[i] < 9)
				continue;
			bool edge = false;
			for (int dy = -2; dy <= 2 && !edge; ++dy)
				for (int dx = -2; dx <= 2 && !edge; ++dx)
					edge = !t.grass[size_t(wrapIndex(y + dy, h)) * w + wrapIndex(x + dx, w)];
			if (edge || t.waterSteps[i] >= 14)
				candidates.push_back(int(i));
		}
	// One outcrop per 3000 tiles (21 on a 256 map), each 20 tiles from the next, radius 1 or 2:
	// stone never runs out, so a scattering of small quarries is enough and spreading them makes
	// colonies travel.
	const int outcrops = int(scaledCount(std::max(2, w * h / 3000), stonePercent));
	std::vector<MapGeneratorPoint> placed;
	for (int attempt = 0;
		 attempt < outcrops * 20 && int(placed.size()) < outcrops && !candidates.empty(); ++attempt)
	{
		const int i = candidates[context.bounded("resources", candidates.size())];
		const int x = powerOfTwoRemainder(i, w), y = i / w, radius = 1 + int(context.bounded("resources", 2));
		bool apart = reservations.free(x, y, radius) && map.isResourceAllowed(x, y, STONE);
		for (const auto &p : placed)
			apart = apart &&
					sq(centred(double(x - p.x), w)) + sq(centred(double(y - p.y), h)) >= sq(20);
		if (!apart)
			continue;
		placeResourceClump(map, context, MapGeneratorPoint(x, y), STONE, radius);
		reservations.reserve(x, y, radius);
		placed.emplace_back(x, y);
	}
}

// Fruit is rare: a small grove in the fertile wedge where two rivers meet, one kind at a time.
void placeFruit(GenerationWorld &game, GenerationContext &context, const Layout &layout, const Tiles &t,
				const Fertility::Field &fertility, const std::vector<unsigned char> &keepClear,
				Reservations &reservations, int fruitPercent)
{
	GenerationMap &map = game.map;
	const int w = t.w, h = t.h;
	std::vector<Vec> junctions = layout.junctions;
	context.shuffle(junctions.begin(), junctions.end(), "resources");
	// One grove per 6000 tiles (10 on a 256 map, at least 3), each a small clump 5 to 12 tiles from
	// a confluence on its most fertile ground, the kinds dealt in turn so all three are on the map
	// and a colony must travel for the ones it lacks.
	const int groves = int(scaledCount(std::max(3, w * h / 6000), fruitPercent));
	int type = int(context.bounded("resources", 3)), placed = 0;
	for (size_t j = 0; j < junctions.size() && placed < groves; ++j)
	{
		const int jx = int(std::floor(junctions[j].x)), jy = int(std::floor(junctions[j].y));
		int bestX = 0, bestY = 0;
		std::uint32_t bestFertility = 0;
		for (int dy = -12; dy <= 12; ++dy)
			for (int dx = -12; dx <= 12; ++dx)
			{
				const int d2 = dx * dx + dy * dy;
				const int x = wrapIndex(jx + dx, w), y = wrapIndex(jy + dy, h);
				const size_t i = size_t(y) * w + x;
				if (d2 < 25 || d2 > 144 || !t.grass[i] || keepClear[i] ||
					fertility.at(x, y) <= bestFertility || !map.isResourceAllowed(x, y, CHERRY) ||
					!reservations.free(x, y, 1))
					continue;
				bestFertility = fertility.at(x, y);
				bestX = x;
				bestY = y;
			}
		if (!bestFertility)
			continue;
		placeResourceClump(map, context, MapGeneratorPoint(bestX, bestY), CHERRY + type, 1);
		reservations.reserve(bestX, bestY, 1);
		type = (type + 1) % 3;
		++placed;
	}
}

// Algae off every mouth and in the sea's shallows, where there is sand near enough for it to
// grow back.
void placeAlgae(GenerationWorld &game, GenerationContext &context, const Layout &layout, const Tiles &t,
				int algaePercent)
{
	GenerationMap &map = game.map;
	const int w = t.w, h = t.h;
	for (Vec mouth : layout.mouths)
	{
		std::vector<int> water;
		const int mx = int(std::floor(mouth.x)), my = int(std::floor(mouth.y));
		for (int dy = -10; dy <= 10; ++dy)
			for (int dx = -10; dx <= 10; ++dx)
			{
				const int x = wrapIndex(mx + dx, w), y = wrapIndex(my + dy, h);
				const size_t i = size_t(y) * w + x;
				if (dx * dx + dy * dy <= 100 && t.water[i] && t.waterSteps[i] == 0)
					water.push_back(int(i));
			}
		// Three clumps within 10 tiles of each mouth, where river and sea meet beside sand.
		for (int clump = 0; clump < scaledCount(3, algaePercent) && !water.empty(); ++clump)
		{
			const int i = water[context.bounded("resources", water.size())];
			placeResourceClump(map, context, MapGeneratorPoint(powerOfTwoRemainder(i, w), i / w), ALGA, 2);
		}
	}
	std::vector<int> shallows;
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const size_t i = size_t(y) * w + x;
			if (!t.water[i])
				continue;
			bool shore = false;
			for (int dy = -3; dy <= 3 && !shore; ++dy)
				for (int dx = -3; dx <= 3 && !shore; ++dx)
					shore = !t.water[size_t(wrapIndex(y + dy, h)) * w + wrapIndex(x + dx, w)];
			if (!shore)
				continue;
			const Vec c = layout.frame.toCanonical({x + 0.5, y + 0.5});
			if (c.y < layout.north.at(c.x) - 1 || c.y > layout.south.at(c.x) + 1)
				shallows.push_back(int(i));
		}
	// One small clump per 60 tiles of sea within 3 tiles of a shore: near the coast, so it regrows.
	for (int clump = 0; clump < scaledCount(int(shallows.size()) / 60, algaePercent); ++clump)
	{
		const int i = shallows[context.bounded("resources", shallows.size())];
		placeResourceClump(map, context, MapGeneratorPoint(powerOfTwoRemainder(i, w), i / w), ALGA, 1);
	}
}


// ===== 2.0 ======================================================================================

// Tiles within `reach` tiles of any ford's span: the ground a ford's landings need left alone.
std::vector<unsigned char> fordZone(const Layout &layout, int w, int h, double reach)
{
	std::vector<unsigned char> zone(size_t(w) * h, 0);
	for (const Ford &f : layout.fords)
	{
		const int r = int(std::ceil(f.span + kFordHalfWidth + reach)) + 1;
		const int cx = int(std::floor(f.center.x)), cy = int(std::floor(f.center.y));
		for (int dy = -r; dy <= r; ++dy)
			for (int dx = -r; dx <= r; ++dx)
			{
				const Vec d{cx + dx + 0.5 - f.center.x, cy + dy + 0.5 - f.center.y};
				if (std::abs(dot(d, f.along)) <= kFordHalfWidth + reach &&
					std::abs(dot(d, f.across)) <= f.span + reach)
					zone[size_t(wrapIndex(cy + dy, h)) * w + wrapIndex(cx + dx, w)] = 1;
			}
	}
	return zone;
}

// The vertices of the sea: outside both coast ripples in the canonical frame.
std::vector<unsigned char> seaVertices(const Layout &layout)
{
	const Frame &frame = layout.frame;
	const int w = frame.width, h = frame.height;
	std::vector<unsigned char> sea(size_t(w) * h, 0);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const Vec c = frame.toCanonical({double(x), double(y)});
			sea[size_t(y) * w + x] = c.y < layout.north.at(c.x) || c.y > layout.south.at(c.x);
		}
	return sea;
}

// The outcrops on the divides, planned from the stamped terrain and the request alone, so
// validateWorld can plan them again. Tile masks.
struct Knots
{
	std::vector<unsigned char> body;   // every knot tile: rock and quarry
	std::vector<unsigned char> rock;   // the tiles drawn as rock (rockVertices)
	std::vector<unsigned char> quarry; // quarry faces: stone on grass, left out of the rock
	std::vector<int> owner;            // -1 everywhere: faces belong to no colony
	std::vector<int> id;               // the knot a body tile belongs to, -1 elsewhere
	int knots = 0, faces = 0, dropped = 0, wanted = 0;
};

// Keeps only the tiles of `mask` that lie in some 2x2 block of it, so every kept tile has a rock vertex.
std::vector<unsigned char> blocksOfTwo(const Torus &t, const std::vector<unsigned char> &mask)
{
	std::vector<unsigned char> out(mask.size(), 0);
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
			if (mask[t.at(x, y)] && mask[t.at(x + 1, y)] && mask[t.at(x, y + 1)] && mask[t.at(x + 1, y + 1)])
				for (int dy = 0; dy <= 1; ++dy)
					for (int dx = 0; dx <= 1; ++dx)
						out[t.at(x + dx, y + dy)] = 1;
	return out;
}

// The tiles a body of rock tiles blocks: two or more rock corners, as the engine derives a tile.
std::vector<unsigned char> rockBlocked(const Torus &t, const std::vector<unsigned char> &rockTiles)
{
	const std::vector<unsigned char> v = rockVertices(t, rockTiles);
	std::vector<unsigned char> blocked(v.size(), 0);
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
			blocked[t.at(x, y)] = v[t.at(x, y)] + v[t.at(x + 1, y)] + v[t.at(x, y + 1)] + v[t.at(x + 1, y + 1)] >= 2;
	return blocked;
}

// Whether some blocked group of `blocked` (8-connected) parts the ground round it: the open tiles
// beside it fall in more than one walkable component, so the group cut some ground off. Returns the
// first such group's label, or -1; `label` receives the groups.
int partingGroup(const Torus &t, const std::vector<unsigned char> &walkable,
				 const std::vector<unsigned char> &blocked, std::vector<int> &label)
{
	const int n = t.size();
	std::vector<unsigned char> open(size_t(n), 0);
	for (int i = 0; i < n; ++i)
		open[i] = walkable[i] && !blocked[i];
	const std::vector<int> component = connectedRegions(open, t.w, t.h, true, GridNeighbors::Eight);
	label = connectedRegions(blocked, t.w, t.h, true, GridNeighbors::Eight);
	int groups = 0;
	for (int l : label)
		groups = std::max(groups, l + 1);
	std::vector<int> seen(size_t(groups), -1);
	for (int i = 0; i < n; ++i)
	{
		if (label[i] < 0)
			continue;
		const int x = t.remainderX(i), y = i / t.w;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int j = t.at(x + dx, y + dy);
				if (!open[j])
					continue;
				if (seen[label[i]] < 0)
					seen[label[i]] = component[j];
				else if (seen[label[i]] != component[j])
					return label[i];
			}
	}
	return -1;
}

Knots planKnots(const Layout &layout, const std::vector<unsigned char> &stamp, const WatershedOptions &o,
				GenerationContext &context)
{
	const int w = layout.frame.width, h = layout.frame.height, n = w * h;
	const Torus t{w, h};
	Knots k;
	k.body.assign(size_t(n), 0);
	k.rock.assign(size_t(n), 0);
	k.quarry.assign(size_t(n), 0);
	k.owner.assign(size_t(n), -1);
	k.id.assign(size_t(n), -1);
	if (!o.outcrops)
		return k;
	const std::vector<int> steps = stepsFrom(t, pureTiles(stamp, t, WATER));
	const std::vector<unsigned char> walk = walkableTiles(stamp, t);
	const std::vector<unsigned char> fords = fordZone(layout, w, h, kKnotFordClear);
	std::vector<int> candidates;
	for (int i = 0; i < n; ++i)
	{
		const int s = steps[i];
		if (s < kKnotReach || !walk[i] || fords[i])
			continue;
		const int x = t.remainderX(i), y = i / w;
		// On the crest: no neighbour further from water.
		bool crest = true;
		for (int dy = -1; dy <= 1 && crest; ++dy)
			for (int dx = -1; dx <= 1 && crest; ++dx)
				crest = steps[t.at(x + dx, y + dy)] <= s;
		if (crest)
			candidates.push_back(i);
	}
	context.shuffle(candidates.begin(), candidates.end(), kKnotStream);
	k.wanted = std::max(1, n / kTilesPerKnot);
	struct Placed
	{
		int centre;
		std::vector<int> tiles;
		Vec downhill;
	};
	std::vector<Placed> placed;
	std::vector<unsigned char> taken(size_t(n), 0);
	for (int c : candidates)
	{
		if (int(placed.size()) >= k.wanted)
			break;
		const int cx = t.remainderX(c), cy = c / w;
		bool apart = true;
		for (const Placed &p : placed)
			apart = apart && t.dist2(cx, cy, t.remainderX(p.centre), p.centre / w) >= kKnotSpacing * kKnotSpacing;
		if (!apart)
			continue;
		// Along the crest: of eight headings, the one whose line through the centre stays highest
		// (furthest from water); downhill is the lower side across it, where the colonies come from.
		const auto stepsAt = [&](Vec d) { return steps[t.at(cx + int(std::lround(d.x)), cy + int(std::lround(d.y)))]; };
		Vec along{1, 0};
		int best = -1;
		const int turn = int(context.bounded(kKnotStream, 8));
		for (int k8 = 0; k8 < 8; ++k8)
		{
			const double a = (k8 + turn) % 8 * kPi / 8;
			const Vec dir{std::cos(a), std::sin(a)};
			int sum = 0;
			for (double r : {-6.0, -3.0, 3.0, 6.0})
				sum += stepsAt(dir * r);
			if (sum > best)
			{
				best = sum;
				along = dir;
			}
		}
		const Vec across{-along.y, along.x};
		const int lower = stepsAt(across * 4.0) + stepsAt(across * 7.0) - stepsAt(across * -4.0) - stepsAt(across * -7.0);
		const Vec downhill = lower < 0 || (lower == 0 && context.bounded(kKnotStream, 2)) ? across : across * -1.0;
		// A lens kKnotHalfLength to kKnotHalfLength + 3 tiles each way along the crest, 2.2 to 3.2 tiles
		// thick each way at its middle, its sides wavering by up to 0.7 of a tile.
		const double half = kKnotHalfLength + context.bounded(kKnotStream, 4);
		const double thick = 2.2 + context.bounded(kKnotStream, 11) / 10.0;
		const double phase = context.bounded(kKnotStream, 628) / 100.0;
		std::vector<unsigned char> local(size_t(n), 0);
		std::vector<int> tiles;
		bool fits = true;
		const int box = int(half) + 3;
		for (int dy = -box; dy <= box && fits; ++dy)
			for (int dx = -box; dx <= box && fits; ++dx)
			{
				const Vec d{double(dx), double(dy)};
				const double a = dot(d, along), b = dot(d, across);
				if (std::abs(a) > half + 0.5)
					continue;
				const double reach = thick * std::sqrt(std::max(0.0, 1 - sq(a / (half + 1)))) +
									 0.7 * std::sin(0.9 * a + phase) * (b > 0 ? 1 : -1) * 0.5 + 0.35;
				if (std::abs(b) > reach)
					continue;
				const int i = t.at(cx + dx, cy + dy);
				if (!walk[i] || steps[i] < kKnotReach - kKnotSlack || fords[i] || taken[i])
					fits = false;
				local[i] = 1;
				tiles.push_back(i);
			}
		if (!fits)
			continue;
		std::vector<int> kept;
		{
			const std::vector<unsigned char> blocks = blocksOfTwo(t, local);
			for (int i : tiles)
				if (blocks[i])
					kept.push_back(i);
		}
		if (kept.size() < 8)
			continue;
		for (int i : kept)
			for (int dy = -4; dy <= 4; ++dy)
				for (int dx = -4; dx <= 4; ++dx)
					taken[t.at(t.remainderX(i) + dx, i / w + dy)] = 1;
		placed.push_back({c, kept, downhill});
	}
	// Quarry faces on the first share of the knots by stone-amount, then rock, then a parting check:
	// a knot whose rock (and stone) parts the ground round it is dropped, and the check runs again.
	const int faceQuota = int(std::min<std::int64_t>(
		std::int64_t(placed.size()), scaledCount(int(std::lround(placed.size() * kFaceShare)), o.stone)));
	std::vector<unsigned char> alive(placed.size(), 1);
	std::vector<std::vector<int>> faces(placed.size());
	for (size_t q = 0; q < placed.size(); ++q)
	{
		if (int(q) >= faceQuota)
			continue;
		const Placed &p = placed[q];
		std::vector<unsigned char> local(size_t(n), 0);
		for (int i : p.tiles)
			local[i] = 1;
		const int cx = t.remainderX(p.centre), cy = p.centre / w;
		const Vec along{p.downhill.y, -p.downhill.x};
		std::vector<int> face;
		for (int i : p.tiles)
		{
			const Vec d{double(t.offsetX(cx, t.remainderX(i))), double(t.offsetY(cy, i / w))};
			if (dot(d, p.downhill) < 0.5 || std::abs(dot(d, along)) > kFaceHalf + 0.5)
				continue;
			// On the rim: a tile beside it is open ground.
			bool rim = false;
			for (const auto &step : kCardinalSteps)
				rim = rim || !local[t.at(t.remainderX(i) + step[0], i / w + step[1])];
			if (rim)
				face.push_back(i);
		}
		// The rock behind the face must still stand two tiles thick.
		std::vector<unsigned char> rest = local;
		for (int i : face)
			rest[i] = 0;
		const std::vector<unsigned char> blocks = blocksOfTwo(t, rest);
		int rockLeft = 0;
		for (int i : p.tiles)
			rockLeft += blocks[i];
		if (int(face.size()) >= kFaceLeast && rockLeft >= 6)
			faces[q] = face;
	}
	for (int round = 0; round < int(placed.size()) + 1; ++round)
	{
		std::fill(k.body.begin(), k.body.end(), 0);
		std::fill(k.rock.begin(), k.rock.end(), 0);
		std::fill(k.quarry.begin(), k.quarry.end(), 0);
		std::fill(k.id.begin(), k.id.end(), -1);
		for (size_t q = 0; q < placed.size(); ++q)
		{
			if (!alive[q])
				continue;
			std::vector<unsigned char> local(size_t(n), 0);
			for (int i : placed[q].tiles)
				local[i] = 1;
			for (int i : faces[q])
				local[i] = 0;
			const std::vector<unsigned char> blocks = blocksOfTwo(t, local);
			for (int i : placed[q].tiles)
				if (blocks[i])
				{
					k.rock[i] = 1;
					k.body[i] = 1;
					k.id[i] = int(q);
				}
			for (int i : faces[q])
			{
				k.quarry[i] = 1;
				k.body[i] = 1;
				k.id[i] = int(q);
			}
		}
		std::vector<unsigned char> blocked = rockBlocked(t, k.rock);
		for (int i = 0; i < n; ++i)
			blocked[i] = blocked[i] || k.quarry[i];
		std::vector<int> label;
		const int parting = partingGroup(t, walk, blocked, label);
		if (parting < 0)
			break;
		for (int i = 0; i < n; ++i)
			if (label[i] == parting && k.id[i] >= 0)
				alive[size_t(k.id[i])] = 0;
		++k.dropped;
	}
	for (size_t q = 0; q < placed.size(); ++q)
		if (alive[q])
		{
			++k.knots;
			k.faces += !faces[q].empty();
		}
	return k;
}

// How many vertices each 2.0 layer took.
struct LayerCounts
{
	int pave = 0, rock = 0, scree = 0, deep = 0, deepSea = 0, levee = 0, mud = 0;
};

// The mechanic sketch's 2.0 layers that need nothing but the plan: pavement on the far uplands, the
// knots' rock with grass round them and scree, and the deep cores.
void paintPlanLayers(std::vector<unsigned char> &mech, const Layout &layout, const Knots &knots,
					 const WatershedOptions &o, GenerationContext &context, LayerCounts &counts)
{
	const int w = layout.frame.width, h = layout.frame.height, n = w * h;
	const Torus t{w, h};
	std::vector<unsigned char> waterVertex(size_t(n), 0);
	for (int i = 0; i < n; ++i)
		waterVertex[i] = mech[i] == WATER;
	const std::vector<int> fromWater = stepsFrom(t, waterVertex);
	std::mt19937 &random = context.stream(kLookStream);
	const std::vector<int> fray = periodicNoise(w, h, 7, random);
	// Before every quarry face the ground is grass, so the face and its approach have grass corners:
	// exactly those corners and no more, since grass in the pavement shows as dry grass (a disc of 2.5
	// tiles round every face drew olive patches across the grey uplands).
	std::vector<unsigned char> approached = quarryApproach(t, knots.quarry);
	for (int i = 0; i < n; ++i)
		approached[i] = approached[i] || knots.quarry[i];
	const std::vector<unsigned char> halo = tileCorners(t, approached);
	for (int i = 0; i < n; ++i)
	{
		if (mech[i] != SAND || halo[i] || fromWater[i] < 0)
			continue;
		if (fromWater[i] >= kPaveReach + kPaveFray * (65535 - fray[i]) / 65536)
		{
			mech[i] = SHALE;
			++counts.pave;
		}
	}
	for (int i = 0; i < n; ++i)
		if (halo[i] && mech[i] == SAND)
			mech[i] = GRASS;
	if (knots.knots > 0)
	{
		std::vector<unsigned char> eligible(size_t(n), 0);
		const std::vector<unsigned char> nearFace = dilate(t, knots.quarry, 2);
		for (int i = 0; i < n; ++i)
			eligible[i] = !knots.body[i] && !nearFace[i];
		const std::vector<unsigned char> talus =
			talusApron(t, knots.rock, eligible, fray, kTalusInner, kTalusOuter, 30000);
		for (int i = 0; i < n; ++i)
			if (talus[i] && (mech[i] == GRASS || mech[i] == SAND || mech[i] == SHALE))
			{
				mech[i] = SCREE;
				++counts.scree;
			}
		const std::vector<unsigned char> rock = rockVertices(t, knots.rock);
		for (int i = 0; i < n; ++i)
			if (rock[i])
			{
				mech[i] = RIDGE_ROCK;
				++counts.rock;
			}
	}
	if (!o.deepWater)
		return;
	// The sea's core, and the wide channels' core.
	const std::vector<unsigned char> sea = seaVertices(layout);
	std::vector<unsigned char> wide(size_t(n), 0);
	const double springRadius = channelRadius(o.riverWidth);
	for (int r = 0; r < int(layout.reaches.size()); ++r)
	{
		const Reach &reach = layout.reaches[r];
		const bool big = reach.distributary || r == layout.trunk;
		const size_t count = reach.points.size();
		// The points where the thread runs, and how far each lies along the run from its nearer end, so
		// the thread tapers in and out over kDeepTaper tiles rather than starting and stopping in round
		// caps (short runs read as dark pills in the channel).
		std::vector<unsigned char> runs(count, 0);
		for (size_t i = 0; i < count; ++i)
			runs[i] = (big || reach.radius[i] >= springRadius + kDeepChannelGain) &&
					  reach.radius[i] - kDeepChannelSteps >= 0.75;
		std::vector<int> fromEnd(count, 0);
		for (size_t i = 0, run = 0; i < count; ++i)
			fromEnd[i] = int(run = runs[i] ? run + 1 : 0);
		for (size_t i = count, run = 0; i-- > 0;)
			fromEnd[i] = std::min(fromEnd[i], int(run = runs[i] ? run + 1 : 0));
		for (size_t i = 0; i < count; ++i)
		{
			if (!runs[i])
				continue;
			const Vec c = reach.points[i];
			// The thread down the middle of the channel: its radius less the shallow margin, so the deep
			// water follows the river's bends smoothly rather than in boxes an opening leaves.
			const double radius = std::min(reach.radius[i] - kDeepChannelSteps,
										   0.25 + (fromEnd[i] - 1) * kSpacing * (reach.radius[i] - kDeepChannelSteps) / kDeepTaper);
			if (radius < 0.75)
				continue;
			for (int y = int(std::floor(c.y - radius)); y <= int(std::ceil(c.y + radius)); ++y)
				for (int x = int(std::floor(c.x - radius)); x <= int(std::ceil(c.x + radius)); ++x)
					if (sq(x - c.x) + sq(y - c.y) <= radius * radius)
						wide[t.at(x, y)] = 1;
		}
	}
	const std::vector<unsigned char> seaCore = deepCore(t, waterVertex, kDeepSeaSteps);
	const std::vector<unsigned char> channelCore = deepCore(t, waterVertex, 2);
	const std::vector<unsigned char> fords = fordZone(layout, w, h, kDeepFordClear);
	std::vector<unsigned char> core(size_t(n), 0);
	for (int i = 0; i < n; ++i)
		core[i] = !fords[i] && sea[i] && seaCore[i];
	const std::vector<unsigned char> grown = dilateRound(t, erode(t, core, kDeepOpen), kDeepOpen);
	for (int i = 0; i < n; ++i)
		core[i] = (core[i] && grown[i]) || (!fords[i] && !sea[i] && wide[i] && channelCore[i]);
	core = dropSmallRegions(t, core, kDeepLeast);
	{
		// A body of the channels' deep water that the sea's core does not join must be a thread, not a
		// speck: kDeepThreadLeast vertices or more.
		const std::vector<int> body = connectedRegions(core, w, h, true, GridNeighbors::Cardinal);
		std::vector<int> size, seaward;
		for (int i = 0; i < n; ++i)
			if (body[i] >= 0)
			{
				if (body[i] >= int(size.size()))
				{
					size.resize(size_t(body[i]) + 1, 0);
					seaward.resize(size_t(body[i]) + 1, 0);
				}
				++size[size_t(body[i])];
				seaward[size_t(body[i])] |= sea[i];
			}
		for (int i = 0; i < n; ++i)
			if (body[i] >= 0 && !seaward[size_t(body[i])] && size[size_t(body[i])] < kDeepThreadLeast)
				core[i] = 0;
	}
	for (int i = 0; i < n; ++i)
		if (core[i])
		{
			mech[i] = DEEP_WATER;
			++counts.deep;
			counts.deepSea += sea[i];
		}
}

// The home gardens: within kGardenRadius (frayed) of a home's middle, plain grass for the starting crops.
std::vector<unsigned char> gardens(const std::vector<MapGeneratorPoint> &sites, int w, int h,
								   const std::vector<int> &fray)
{
	const Torus t{w, h};
	std::vector<unsigned char> garden(size_t(w) * h, 0);
	const int reach = int(kGardenRadius + kGardenFray) + 1;
	for (const auto &site : sites)
		for (int dy = -reach; dy <= reach; ++dy)
			for (int dx = -reach; dx <= reach; ++dx)
			{
				const int i = t.at(site.x + 2 + dx, site.y + 2 + dy);
				const double r = kGardenRadius + kGardenFray * (fray[i] - 32768) / 32768.0;
				if (dx * dx + dy * dy <= r * r)
					garden[i] = 1;
			}
	return garden;
}

// The layers that keep clear of the homes: mudflats where the delta splits and rivers meet, then the
// levees along every channel.
void paintBankLayers(std::vector<unsigned char> &mech, const Layout &layout,
					 const std::vector<unsigned char> &garden, GenerationContext &context, LayerCounts &counts)
{
	const int w = layout.frame.width, h = layout.frame.height, n = w * h;
	const Torus t{w, h};
	std::vector<unsigned char> wet(size_t(n), 0), seaWater(size_t(n), 0);
	const std::vector<unsigned char> sea = seaVertices(layout);
	for (int i = 0; i < n; ++i)
	{
		wet[i] = mech[i] == WATER || mech[i] == DEEP_WATER;
		seaWater[i] = wet[i] && sea[i];
	}
	const std::vector<int> fromWet = stepsFrom(t, wet), fromSea = stepsFrom(t, seaWater);
	std::mt19937 &random = context.stream(kMudStream);
	const std::vector<int> width = periodicNoise(w, h, 9, random);
	const std::vector<unsigned char> fords = fordZone(layout, w, h, kMudFordClear);
	// The mud zone: round the delta's channels and every junction.
	std::vector<unsigned char> zone(size_t(n), 0);
	const auto disc = [&](Vec c, double radius)
	{
		for (int y = int(std::floor(c.y - radius)); y <= int(std::ceil(c.y + radius)); ++y)
			for (int x = int(std::floor(c.x - radius)); x <= int(std::ceil(c.x + radius)); ++x)
				if (sq(x - c.x) + sq(y - c.y) <= radius * radius)
					zone[t.at(x, y)] = 1;
	};
	for (const Reach &reach : layout.reaches)
		if (reach.distributary)
			for (size_t i = 0; i < reach.points.size(); i += 2)
				disc(reach.points[i], reach.radius[i] + kDeltaMud);
	for (Vec j : layout.junctions)
		disc(j, kConfluenceMud);
	for (int i = 0; i < n; ++i)
	{
		if (!zone[i] || garden[i] || fords[i] || mech[i] != SAND || fromWet[i] != 1 ||
			(fromSea[i] >= 0 && fromSea[i] <= kMudSeaClear))
			continue;
		mech[i] = MUDFLAT;
		++counts.mud;
	}
	for (int i = 0; i < n; ++i)
		if (mech[i] == GRASS && !garden[i] && fromWet[i] >= 2 &&
			fromWet[i] <= kLeveeDeep + (width[i] > kLeveeWide ? 1 : 0))
		{
			mech[i] = LOAM;
			++counts.levee;
		}
}

// The looks over the mechanic sketch, by climate (composeLooks keeps each inside its rule group); the
// grass only staged (see Climate).
TerrainSketch lookSketch(const std::vector<unsigned char> &mech, int w, int h, const Climate &climate,
						 const std::vector<unsigned char> &garden, GenerationContext &context)
{
	const int n = w * h;
	const Torus t{w, h};
	std::vector<unsigned char> wet(size_t(n), 0);
	for (int i = 0; i < n; ++i)
		wet[i] = mech[i] == WATER || mech[i] == DEEP_WATER;
	const std::vector<int> fromWet = stepsFrom(t, wet);
	std::mt19937 &random = context.stream(kLookStream);
	const std::vector<int> fray = periodicNoise(w, h, 9, random);
	TerrainSketch looks(size_t(n), 0);
	for (int i = 0; i < n; ++i)
	{
		const double shift = 3.0 * (fray[i] - 32768) / 32768.0;
		switch (mech[i])
		{
		case GRASS:
			// Staged: plain GRASS where revision 4's looks left it, any other grass look elsewhere.
			if (garden[i])
				break;
			if (fromWet[i] <= climate.stagedLush + shift)
				looks[i] = LUSH_GRASS;
			else if (fromWet[i] > climate.stagedGreen + shift)
				looks[i] = DRY_GRASS;
			break;
		case LOAM:
			looks[i] = climate.levee;
			break;
		case SAND:
			looks[i] = climate.sand;
			break;
		case SHALE:
			looks[i] = climate.pave;
			break;
		case DEEP_WATER:
			looks[i] = climate.deep;
			break;
		case MUDFLAT:
			looks[i] = climate.mud;
			break;
		case RIDGE_ROCK:
			looks[i] = climate.rock;
			break;
		default:
			break;
		}
	}
	return looks;
}

// The climate's one grass look over every grass vertex, the gardens included, once no stage needs
// exact GRASS. A look inside the grass group changes no rule and no deposit.
void finishGrass(GenerationMap &map, const Climate &climate)
{
	const int w = map.getW(), h = map.getH();
	TerrainSketch sketch(size_t(w) * h, 0);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const TerrainType v = map.vertexTerrainAt(x, y);
			sketch[size_t(y) * w + x] = terrainGroup(v) == TerrainGroup::Grass ? climate.grass : v;
		}
	writeVertices(map, sketch);
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "watershed layout";
	const WatershedOptions o(context.request);
	GenerationMap &map = game.map;
	const int w = map.getW(), h = map.getH(), teams = context.request.nbTeams;
	const Layout layout = planLayout(w, h, o, context);

	context.stage = "watershed terrain";
	const std::vector<unsigned char> terrain = stampTerrain(layout, o, context);
	const std::vector<unsigned char> stampedTiles = pureTiles(terrain, Torus{w, h}, WATER);
	const auto stampedWater = [&](int x, int y) { return stampedTiles[size_t(y) * w + x] != 0; };
	context.detail = checkFords(layout, stampedWater);
	if (context.detail.empty())
		context.detail = checkChannels(layout, stampedWater);
	if (!context.detail.empty())
		return false;
	writeVertices(map, terrain);
	map.layBeaches();
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
			if (map.vertexTerrainAt(x, y) != terrain[size_t(y) * w + x])
			{
				context.detail = "Map::layBeaches changed the stamped shoreline";
				return false;
			}

	context.stage = "watershed colonies";
	const Tiles stampedView = tileView(terrain, w, h);
	const std::vector<int> regions = bankRegions(layout, stampedView);
	const std::vector<MapGeneratorPoint> sites =
		chooseSites(layout, stampedView, regions, Fertility::forMap(map, false), teams, context, context.detail);
	if (int(sites.size()) != teams)
		return false;

	// 2.0: the mechanic sketch's new layers over the stamp, the looks over them, and the finished
	// terrain a fixed point of Map::layBeaches as the stamp was.
	context.stage = "watershed 2.0 terrain";
	const Torus t{w, h};
	const Knots knots = planKnots(layout, terrain, o, context);
	std::vector<unsigned char> mech = terrain;
	LayerCounts counts;
	paintPlanLayers(mech, layout, knots, o, context, counts);
	const std::vector<unsigned char> garden =
		gardens(sites, w, h, periodicNoise(w, h, 9, context.stream(kLookStream)));
	paintBankLayers(mech, layout, garden, context, counts);
	const int climateIndex =
		o.climate > 0 ? std::clamp(o.climate, 1, 3) - 1 : int(context.bounded(kClimateStream, 3));
	const Climate &climate = kClimates[climateIndex];
	const TerrainSketch finished = composeLooks(mech, lookSketch(mech, w, h, climate, garden, context));
	writeVertices(map, finished);
	map.layBeaches();
	for (int i = 0; i < w * h; ++i)
		if (map.vertexTerrainAt(t.remainderX(i), i / w) != finished[i])
		{
			context.detail = "Map::layBeaches changed the finished shoreline";
			return false;
		}
	context.telemetry.choice("watershed.climate", climate.name);
	context.telemetry.choice("watershed.deep-water", o.deepWater ? "on" : "off");
	context.telemetry.measure("watershed.deep.vertices", counts.deep);
	context.telemetry.measure("watershed.deep.sea-vertices", counts.deepSea);
	context.telemetry.measure("watershed.pavement.vertices", counts.pave);
	context.telemetry.measure("watershed.levee.vertices", counts.levee);
	context.telemetry.measure("watershed.mudflat.vertices", counts.mud);
	context.telemetry.measure("watershed.scree.vertices", counts.scree);
	context.telemetry.measure("watershed.rock.vertices", counts.rock);
	context.telemetry.measure("watershed.knots.wanted", knots.wanted);
	context.telemetry.measure("watershed.knots.placed", knots.knots);
	context.telemetry.measure("watershed.knots.faces", knots.faces);
	context.telemetry.measure("watershed.knots.dropped", knots.dropped);

	// The quarry faces go down before the colonies, so nothing lands on their stone.
	int quarryStone = 0;
	for (int i = 0; i < w * h; ++i)
		if (knots.quarry[i] && map.isResourceAllowed(t.remainderX(i), i / w, STONE))
		{
			map.setResourceByIndex(t.remainderX(i), i / w, STONE, 1);
			++quarryStone;
		}
	context.telemetry.measure("watershed.quarry.stone", quarryStone);

	const Tiles tiles = tileView(mech, w, h);
	const Fertility::Field fertility = Fertility::forMap(map, false);
	for (int team = 0; team < teams; ++team)
		game.addTeam();
	const auto floodplain = [&](int team)
	{
		std::vector<unsigned char> home(size_t(w) * h, 0);
		for (int dy = -6; dy <= 9; ++dy)
			for (int dx = -6; dx <= 9; ++dx)
			{
				const int x = wrapIndex(sites[team].x + dx, w),
						  y = wrapIndex(sites[team].y + dy, h);
				home[size_t(y) * w + x] = tiles.walkable[size_t(y) * w + x];
			}
		return home;
	};
	if (!settleColonies(game, context, "starts", floodplain, [&](int team) { return sites[team]; }))
		return false;

	context.stage = "watershed resources";
	std::vector<unsigned char> keepClear(size_t(w) * h, 0);
	for (const Ford &f : layout.fords)
	{
		const int reach = int(std::ceil(f.span + 5));
		const int cx = int(std::floor(f.center.x)), cy = int(std::floor(f.center.y));
		for (int dy = -reach; dy <= reach; ++dy)
			for (int dx = -reach; dx <= reach; ++dx)
				if (sq(cx + dx + 0.5 - f.center.x) + sq(cy + dy + 0.5 - f.center.y) <=
					sq(f.span + 5))
					keepClear[size_t(wrapIndex(cy + dy, h)) * w + wrapIndex(cx + dx, w)] = 1;
	}
	for (int team = 0; team < teams; ++team)
		for (int dy = -3; dy <= 6; ++dy)
			for (int dx = -3; dx <= 6; ++dx)
				keepClear[size_t(wrapIndex(context.bootY[team] + dy, h)) * w +
						  wrapIndex(context.bootX[team] + dx, w)] = 1;
	// The ground before every quarry face stays open.
	const std::vector<unsigned char> approach = quarryApproach(t, knots.quarry);
	for (int i = 0; i < w * h; ++i)
		keepClear[i] = keepClear[i] || (approach[i] && !knots.body[i]);
	Reservations reservations(w, h);
	{
		const std::vector<unsigned char> busy = dilate(t, knots.body, 1);
		for (int i = 0; i < w * h; ++i)
			if (busy[i] || approach[i])
				reservations.mark(size_t(i));
	}
	placeStarterKits(game, context, teams, tiles, fertility, reservations);
	placeFruit(game, context, layout, tiles, fertility, keepClear, reservations, o.fruit);
	placeStone(game, context, tiles, keepClear, reservations, o.stone);
	placeFarmland(game, context, tiles, fertility, keepClear, reservations, o);
	placeAlgae(game, context, layout, tiles, o.algae);
	clearDeposits(map, t, keepClear, &knots.quarry);
	context.stage = "watershed connectivity";
	if (connectColonies(map, teams, &knots.quarry, context.detail) < 0)
		return false;
	// Opening a route can clear part of a starter kit, so the kits are topped up afterwards - held
	// to the kit's own distance rather than the shared defaults, so a colony whose kit could not be
	// placed still gets wheat and wood as near as its rivals do - and the routes checked once more
	// in case a top-up closed one.
	guaranteeStartingResources(game, context, 16, 16, 0, &knots.quarry);
	if (connectColonies(map, teams, &knots.quarry, context.detail) < 0)
		return false;
	// Last, the grass look: nothing after this tests exact GRASS.
	finishGrass(map, climate);
	if (context.telemetry.enabled())
	{
		// How far each colony walks to the nearest quarry face: the fairness of the outcrops' stone,
		// measured on the finished map (-1 when none can be reached).
		const std::vector<unsigned char> walkable = walkableTiles(map);
		int least = INT_MAX, most = -1;
		for (int team = 0; team < teams; ++team)
		{
			std::vector<unsigned char> swarm(size_t(w) * h, 0);
			for (int dy = 0; dy < 4; ++dy)
				for (int dx = 0; dx < 4; ++dx)
					swarm[t.at(context.bootX[team] + dx, context.bootY[team] + dy)] = 1;
			const std::vector<int> steps = stepsFrom(t, swarm, walkable);
			int nearest = INT_MAX;
			for (int i = 0; i < w * h; ++i)
			{
				if (!knots.quarry[i])
					continue;
				for (const auto &step : kCardinalSteps)
				{
					const int s = steps[t.at(t.remainderX(i) + step[0], i / w + step[1])];
					if (s >= 0)
						nearest = std::min(nearest, s + 1);
				}
			}
			const int walk = nearest == INT_MAX ? -1 : nearest;
			context.telemetry.measure("watershed.quarry.nearest-walk", walk, team);
			least = std::min(least, walk);
			most = std::max(most, walk);
		}
		if (teams > 0 && least >= 0)
			context.telemetry.measure("watershed.quarry.nearest-walk-spread", most - least);
	}
	return true;
}

std::string validate(const GenerationRequest &r)
{
	if (r.nbTeams > (1 << (r.wDec + r.hDec)) / kTilesPerColony)
		return "The watershed has too little floodplain for this many colonies; use a bigger map "
			   "or "
			   "fewer colonies.";
	return "";
}

// Checked on the finished world rather than trusted. Walking treats water, buildings and every
// resource tile as walls (units move, so they don't count): every colony must reach colony 0 and
// stand beside wheat and wood that way. The layout is planned again from the request to find the
// fords and channels: every ford must interrupt a real channel, be open from bank to bank and have
// walkable land at both ends, and every channel must keep its core of open water everywhere else.
// Water there is a tile of water corners, deep or plain. The outcrops are planned again too: every
// quarry face holds its stone, and no knot of rock parts the walkable ground round it.
std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	const GenerationMap &map = game.map;
	const int w = map.getW(), h = map.getH(), teams = context.request.nbTeams;
	const Torus t(map);
	const auto workers = unitTilesByTeam(map, teams);
	for (int team = 0; team < teams; ++team)
		if (workers[team].empty())
			return "Colony " + std::to_string(team) + " has no workers.";
	std::vector<int> fromFirst;
	for (int team = 0; team < teams; ++team)
	{
		const std::vector<int> reach =
			stepsFrom(Torus(map), tileMask(Torus(map), workers[team]), walkableTiles(map));
		if (team == 0)
			fromFirst = reach;
		bool met = false;
		for (int p : workers[team])
			met = met || fromFirst[p] >= 0;
		if (!met)
			return "Colony " + std::to_string(team) + " cannot walk to colony 0 without swimming.";
		if (const std::string missing = cropsBesideReach(map, reach).missing(); !missing.empty())
			return "Colony " + std::to_string(team) + " " + missing;
	}

	const WatershedOptions o(context.request);
	GenerationContext replay(context.request);
	const Layout layout = planLayout(w, h, o, replay);
	const auto wet = [&](int x, int y)
	{
		const TerrainType v = map.vertexTerrainAt(t.x(x), t.y(y));
		return terrainGroup(v) == TerrainGroup::Water || terrainGroup(v) == TerrainGroup::DeepWater;
	};
	const auto water = [&](int x, int y)
	{ return wet(x, y) && wet(x + 1, y) && wet(x, y + 1) && wet(x + 1, y + 1); };
	std::string error = checkFords(layout, water);
	if (!error.empty())
		return error;
	for (const Ford &f : layout.fords)
		if (const auto fault = fordWalkabilityFault(map, Torus(map), asSandFord(f)); !fault.empty())
			return fault;
	for (const Ford &f : layout.fords)
		for (int side : {-1, 1})
			if (!fordLandingWalkable(map, Torus(map), asSandFord(f), side))
				return "A ford at (" + std::to_string(map.normalizeX(int(f.center.x))) + ", " +
					   std::to_string(map.normalizeY(int(f.center.y))) +
					   ") has no walkable land on one bank.";
	error = checkChannels(layout, water);
	if (!error.empty())
		return error;

	// The outcrops: every quarry face keeps its stone.
	const std::vector<unsigned char> stamp = stampTerrain(layout, o, replay);
	const Knots knots = planKnots(layout, stamp, o, replay);
	if (const std::string fault = quarryFault(map, t, knots.quarry, knots.owner, teams, 0); !fault.empty())
		return fault;
	// No knot of rock (blocked tiles with a ridges corner) parts the walkable ground round it into more
	// than one piece. A quarry tile's stone never runs out, so it blocks as the rock does, as planKnots
	// counted it.
	std::vector<unsigned char> walkable(size_t(w) * h, 0), rock(size_t(w) * h, 0);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			const int i = t.at(x, y);
			walkable[i] = map.terrainPropertiesAt(x, y).walkable;
			bool ridges = false;
			for (int dy = 0; dy <= 1; ++dy)
				for (int dx = 0; dx <= 1; ++dx)
					ridges = ridges || terrainGroup(map.vertexTerrainAt(t.x(x + dx), t.y(y + dy))) == TerrainGroup::Ridges;
			rock[i] = ridges && !walkable[i] && !map.terrainPropertiesAt(x, y).swimmable;
			if (knots.quarry[i] && permanentResourceBarrier(map, size_t(i)))
			{
				rock[i] = 1;
				walkable[i] = 0;
			}
		}
	std::vector<int> label;
	if (const int parting = partingGroup(t, walkable, rock, label); parting >= 0)
		for (int i = 0; i < w * h; ++i)
			if (label[i] == parting)
				return "A knot of rock at (" + std::to_string(t.remainderX(i)) + ", " + std::to_string(i / w) +
					   ") cuts ground off.";
	return "";
}
} // namespace

WatershedOptions::WatershedOptions(const GenerationRequest &r)
	: riverDensity(r.option("river-density")), riverWidth(r.option("river-width")),
	  dryness(r.option("dryness")), fords(r.option("fords")), delta(r.option("river-delta") != 0),
	  meanders(r.option("meanders") != 0), deepWater(r.option("deep-water") != 0),
	  outcrops(r.option("outcrops") != 0), climate(r.option("climate")), wheat(r.option("wheat-amount")),
	  wood(r.option("wood-amount")), stone(r.option("stone-amount")),
	  algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition watershedDefinition()
{
	return {
		"watershed",
		13,
		"Watershed",
		5, // 5: one look per role
		false,
		{// Springs per area of land; each one that finds its way to the network is a tributary.
		 GeneratorControl{"river-density", "River density", 1, 10, 1, 5, ControlGroup::Terrain}
			 .withSearchRange(3, 5),
		 // The narrowest channel, at a spring; rivers widen downstream as tributaries join.
		 // Thin channels at high density can leave a declared ford outside its channel.
		 GeneratorControl{"river-width", "River width", 1, 5, 1, 2, ControlGroup::Terrain}
			 .withSearchRange(2, 3),
		 // How near to the rivers the uplands dry out to sand; 0 leaves them grass, and no
		 // setting dries ground within 11 tiles of water, so every river keeps a floodplain.
		 // Beyond 22 steps from water the dry ground is pavement (buildable, holds nothing).
		 GeneratorControl{"dryness", "Dryness", 0, 10, 1, 5, ControlGroup::Terrain}.withSearchRange(
			 2, 7),
		 // How often a ford crosses a river: about one per 80 tiles of river at 1, one per 26
		 // at 5, and at least one on every reach long enough to hold one.
		 GeneratorControl{"fords", "Fords", 1, 5, 1, 3, ControlGroup::Layout}.withSearchRange(3, 5),
		 // Off, the trunk reaches the sea through a single mouth, with no delta lobe.
		 GeneratorControl::toggle("river-delta", "River delta", true, ControlGroup::Terrain)
			 .withSearchValues({0, 1}),
		 // Off, rivers run without their meanders.
		 GeneratorControl::toggle("meanders", "Meandering rivers", true, ControlGroup::Terrain)
			 .withSearchValues({0, 1}),
		 // On, the sea and the wide channels (the trunk, the delta, the big tributaries) have a
		 // core of deep water: swimming across is slower and no algae grows there. The shallows
		 // along every bank, and every route on foot, are the same either way.
		 GeneratorControl::toggle("deep-water", "Deep channels", true, ControlGroup::Terrain)
			 .withSearchValues({0, 1}),
		 // On, knots of rock stand on the crests of the divides, far from water, some with a
		 // quarry face of stone (how many follows the stone amount) and scree round them.
		 GeneratorControl::toggle("outcrops", "Divide outcrops", true, ControlGroup::Layout)
			 .withSearchValues({0, 1}),
		 // Looks only: Temperate (green grass, spring meadows, heath, blue water), Steppe (dry grass,
		 // sandstone and hoodoos) or Tropical (lush grass, moss, laterite, dark water). All play alike.
		 GeneratorControl::choice("climate", "Climate", {"Random", "Temperate", "Steppe", "Tropical"}, 0,
								  ControlGroup::Terrain)
			 .withSearchValues({1, 2, 3}),
		 // The farmland along the rivers (wheat and wood each), stone outcrops and quarry faces on
		 // the divides' knots, fruit groves at the confluences and algae off the mouths and
		 // shallows. Every colony's starter kit and all the rock stay as they are.
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		validate,
		validateWorld,
		{"terrain:natural", "style:wide-open", "water:abundant", "land:connected",
		 "access:chokepoints", "homes:open", "center:none", "fruit:scattered", "vegetation:sparse",
		 "economy:balanced", "layout:organic", "feature:river", "feature:ocean", "feature:fords"}};
}
