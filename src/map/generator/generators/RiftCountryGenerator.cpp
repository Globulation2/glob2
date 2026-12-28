// SPDX-License-Identifier: GPL-3.0-or-later
#include "RiftCountryGenerator.h"
#include "Drawing.h"
#include "GenerationContext.h"
#include "GenerationWorld.h"
#include "Growth.h"
#include "Geometry.h"
#include "Grid.h"
#include "Homes.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Resources.h"
#include "Roads.h"
#include "Rock.h"
#include "Settlements.h"
#include "Sketch.h"
#include "Tessellation.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numeric>
#include <string>
#include <vector>
using namespace MapGeneration;

// Rift Country: a rift zone of basalt plates pulled apart, with a different kind of seam along
// every border. What a seam is made of decides what may cross it:
//
//   seam            terrain             walk             swim   fly              tower shots
//   fissure         chasm               no               no     no               no
//   causeway        chasm + one bridge  over the bridge  no     over the bridge  over the bridge
//   column line     basalt columns      no               no     yes              yes
//   glacier tongue  glacier ice         slowly           -      yes              yes
//   fjord           deep water          no               slow   yes              yes
//   lava flow       lava                no               no     burning          yes
//
// The bridge is a path: walked at one and a half times the speed and built on. Ice is walked at half speed, wears
// units down, and nothing can be built on it.
//
// WHY IT PLAYS WELL (docs/map-generators/game-rules-for-map-design.md). Every home plate has six
// sides and one seam of each kind, so every colony has the same six relationships with the country
// round it: a fast door that towers and walls can shut (the causeway), a slow door nothing can be
// built on and so nothing can shut (the glacier), a side towers duel across (the columns), a side
// only swimmers cross (the fjord), a side fliers cross at a price (the lava) and a blind side no
// explorer crosses at all (the fissure). The causeway and the blind fissure are neighbouring sides,
// and the crack runs on past them into neutral country, so scouting round it is a journey.
// Neutral plates carry warm springs (a pond in a ring of spring meadow) and the prizes. The seam
// kinds are dealt so that glaciers and causeways join all the plates, and paved tracks run from
// every swarm to its doors and on from door to door, so crops never close the way between colonies.
//
// Order of stages: the plates and their seams are one pure design (`design`, one `attempt` per
// calm); terrain is drawn from tile masks (rockVertices for what blocks, so the blocked ground is
// the drawn tiles), then colonies, kits, springs and prizes, then the shared crop
// guarantee. The design stamps each rule's one look directly (ash, spring meadow, glacier ice,
// the basalt causeway) rather than composing looks afterwards: there is one look per group, and
// validateWorld compares the finished vertices with the design type for type.
namespace
{
// The order matters three ways: where two seams overlap the later kind is drawn (a fissure cuts
// through a glacier, never the other way round), the values are the bit numbers of the
// `rift-country.home.kinds` measurement, and the generator's contract names them by value.
enum Kind : unsigned char
{
	kNone = 0,
	kOpen, // no seam: two neutral plates that are one country
	kGlacier,
	kFjord,
	kColumns,
	kLava,
	kFissure,
	kCauseway, // a fissure with a bridge at its middle
	kKinds
};
const char *const kKindNames[kKinds] = {"none", "open",    "glacier", "fjord",
										"columns", "lava", "fissure", "causeway"};
// One of each round a home, clockwise from a per-home turn (mirrored on a per-home draw). The
// causeway and the blind fissure are neighbours, so they lie on one crack; the glacier is opposite
// the causeway, so a home's two doors face opposite ways.
constexpr Kind kHomeSides[6] = {kCauseway, kFissure, kColumns, kGlacier, kFjord, kLava};
// The neutral country's own seams, by weight; a quarter of them are fissures first.
constexpr Kind kNeutralSeams[] = {kGlacier, kGlacier, kGlacier, kColumns, kColumns, kColumns, kFjord,
								  kFjord,   kFjord,   kLava,    kLava,    kOpen,    kOpen,    kOpen};

// Plates. The pitch is the distance between neighbouring plate centres; seam widths and the wander
// are given at the reference pitch and scale with the pitch a map ends up with.
constexpr int kSmallestSide = 256; // of the map; kTooSmall says so
constexpr int kReferencePitch = 64;
constexpr int kSmallestPitch = 40, kPitchStep = 4;
constexpr int kPlatesPerColony = 3;
constexpr int kFewestPlates = 12;
// Widths shrink in step with the pitch as if a plate of pitch 16 had none, and no further than
// half; the largest plates draw them a tenth wider.
double pitchScale(int pitch) { return std::clamp((pitch - 16) / double(kReferencePitch - 16), 0.5, 1.1); }

// Seam half-widths in tiles at the reference pitch.
constexpr double kFissureHalf = 5.0;
constexpr double kLavaHalf = 4.0;
constexpr double kFjordHalf = 5.0;
// Columns do not scale: three vertices of rock, the least that reads as one mass, and with the
// tile the thickening adds still a gap a level-1 tower on one verge reaches across.
constexpr double kColumnsHalf = 1.6;
// A causeway's bridge: half its width along the fissure.
constexpr double kBridgeHalf = 2.5;

// How far a tile is read from itself, so seams wander: tiles at the reference pitch, and the
// spacing of each noise's lattice. A long drift bows whole borders, a middle one bends them along
// their length and a short one frays them.
constexpr double kWander = 14.0, kBend = 12.0, kFray = 3.0;
constexpr int kWanderPitch = 96, kBendPitch = 36, kFrayPitch = 32;
// A seam's width breathes between these shares of its nominal width.
constexpr int kBreathPitch = 36;
constexpr double kNarrowest = 0.65, kWidest = 1.35;

// Homes.
constexpr int kSmallestHome = 12;
// How many times the homes and seams are dealt, to keep the most even deal.
constexpr int kDeals = 24;
// A home's own hot spring, as shares of the home's radius: how far out from the middle its pond
// lies (away from the fjord), how far the meadow reaches round the pond, and how far the other
// way the swarm stands (clear of the meadow's rim).
constexpr double kHomeSpringOut = 0.35, kHomeMeadow = 0.6, kHomeSwarmIn = 0.45;
// A cramped home keeps a meadow this wide, and its swarm steps farther from the spring instead.
constexpr double kSmallestMeadow = 11;
double homeMeadow(double homeRadius) { return std::max(kHomeMeadow * homeRadius, kSmallestMeadow); }
// A pond's radius as a share of the room round it, for homes and neutral springs alike.
constexpr double kPondShare = 0.22;
// A home's kit, whatever the amounts are set to.
constexpr int kHomeWheat = 56, kHomeWood = 20, kHomeStone = 2;

// Levelling the homes' water: how far round a home its crops' regrowth is measured, every how
// many tiles a home site is tried, how wide a tarn may be, how many a home may be given and what
// a tile of deep water adds to the measure.
constexpr int kFertilityReach = 28;
constexpr int kSiteLattice = 8;
constexpr double kNarrowestTarn = 3.0, kWidestTarn = 8.0;
constexpr int kTarnsPerHome = 3;
constexpr double kFertilityPerTile = 20.0;
// Under this a start starves once its kit is cut (Growth.h, meanFertilityAround), so a home is
// watered up to it however dry the best home is.
constexpr std::uint32_t kFertilityFloor = 2000;
// A tarn lies between this far and this much farther from the garden's rim, with this much plain
// grass round it.
constexpr int kTarnGap = 4, kTarnBand = 20, kTarnMargin = 3;

// Tracks. A swarm stands on a paved yard of this radius.
constexpr int kYard = 6;
// A track strays no farther than an ellipse round its two ends: this many times the straight
// distance between them, and this many tiles more.
constexpr double kTrackSlack = 1.5;
constexpr int kTrackMargin = 24;
// A straight step, a diagonal one, and how many times dearer a step onto a spring's meadow is, so
// tracks go round the fields where they can.
constexpr int kStraightStep = 2, kDiagonalStep = 3, kMeadowToll = 3;

// Neutral plates: the least room for anything at all, for a heath's tarn and for a spring.
constexpr int kFieldRoom = 6, kHeathTarnRoom = 7, kSpringRoom = 9;
constexpr double kHeathTarn = 3.0;
// Algae: one clump to this many tiles of water.
constexpr int kAlgaeSpacing = 25;

// Deposits at the default amounts, in tiles: on a spring's meadow and beyond it, on a heath and
// an ash field, and in each bank along a seam.
constexpr int kSpringWheat = 44, kSpringWood = 16, kSpringOrchard = 8, kSpringStone = 6;
constexpr int kHeathWood = 40, kAshStone = 14;
constexpr int kFjordWheat = 40, kGlacierWood = 28, kLavaStone = 9, kColumnStone = 12;

// Calm. A layout whose homes are cramped is drawn again calmer: 0 warps the plates and their seams
// in full. Each step after it straightens the seams further, twice over at each strength because
// every attempt draws afresh, and keeps the plates irregular; only the last two calm the plates
// too, and the very last leaves them regular, which gives every home the most room a plate of
// this pitch can. kEase is the share of the seams' wander kept, kWarp of the plates' warp.
constexpr double kEase[] = {1.0, 0.6, 0.6, 0.35, 0.35, 0.2, 0.2, 0.1, 0.0};
constexpr double kWarp[] = {1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 0.5, 0.0};
constexpr int kCalmest = int(std::size(kEase)) - 1;

const char *const kTooSmall = "Rift Country needs a map at least 256 tiles on its shorter side.";
const char *const kCrowded = "Too many colonies for this map; use a bigger map or fewer colonies.";

bool walkable(Kind k) { return k == kOpen || k == kGlacier || k == kCauseway; }
bool isBlocked(Kind k) { return k == kColumns || k == kLava || k == kFissure || k == kCauseway; }
TerrainType terrainOf(Kind k)
{
	switch (k)
	{
	case kGlacier:
		return GLACIER_ICE;
	case kFjord:
		return DEEP_WATER;
	case kColumns:
		return RIDGE_ROCK;
	case kLava:
		return LAVA;
	case kFissure:
	case kCauseway:
		return CHASM;
	default:
		return GRASS;
	}
}
double halfWidth(Kind k, double scale, int glacierWidth)
{
	switch (k)
	{
	case kOpen:
		return 0.0;
	case kGlacier:
		return 0.5 * glacierWidth * scale;
	case kFjord:
		return kFjordHalf * scale;
	case kColumns:
		return kColumnsHalf;
	case kLava:
		return kLavaHalf * scale;
	default:
		return kFissureHalf * scale;
	}
}

struct Spring
{
	int plate;
	ShapePoint centre;
	double pond, meadow; // the pond's radius, and how far the meadow ring reaches from the centre
};

// A neutral plate without a spring: an ash field round a stone outcrop, or dry heath with a copse.
struct Field
{
	int plate;
	ShapePoint centre;
	bool ash;
};

// A meadow's two sides, either side of its sinter spokes.
enum Plot : unsigned char
{
	kNoPlot = 0,
	kWheatPlot,
	kCopsePlot
};

struct Layout
{
	Torus t{1, 1};
	TerrainSketch terrain;
	Tessellation g;
	std::vector<unsigned char> kindOfEdge;
	std::vector<unsigned char> shown;    // per edge: its seam meets open land of both its plates
	std::vector<int> plateOf;            // per tile, the plate it lies on
	std::vector<int> edgeAt;             // per tile, the seam it belongs to, or -1 on open land
	std::vector<unsigned char> kindAt;   // per tile, that seam's kind (kNone on open land)
	std::vector<unsigned char> bridge;   // per tile, a causeway's paved crossing
	std::vector<unsigned char> plot;     // per tile, which side of a spring's meadow (Plot)
	std::vector<int> yard;               // per colony, the paved tile nearest its swarm, or -1
	std::vector<int> homePlate;          // per colony
	std::vector<int> homeOf;             // per tile, the colony whose garden it is, or -1
	std::vector<ShapePoint> homes, kits; // per colony: the garden's middle and its spring
	std::vector<double> homeAxis;        // per colony, the heading from its fjord's shore to the home
	std::vector<Spring> springs;
	std::vector<Field> fields;
	double homeRadius = 0;
	int pitch = 0;
	int joins = 0;                // seams turned into glaciers and causeways to join the land
	int fjordShare = 0;           // fjord tiles in reach of the site every home was matched to
	int droppedPromises = 0;      // plates over a causeway or glacier with no room for their promise
	int missingTracks = 0;        // joins no track could make
	int trackTiles = 0;
	std::vector<int> sharedSides; // colonies whose home shares a side of another kind
	bool cramped = false;         // the failure is a home without room: a calmer layout may fit
	std::string failure;
};

// What the stages of one attempt hand to each other and the finished layout does not keep.
struct Workings
{
	RiftCountryOptions o;
	int teams;
	int calm;
	double scale;                     // pitchScale of the plates
	double ease;                      // how much of the wander this calm keeps
	std::vector<int> breath;          // per tile, the noise seam widths and meadow rims breathe with
	std::vector<unsigned char> land;  // per tile, no seam
	std::vector<int> room;            // per tile, steps to the nearest seam
	std::vector<int> roomiest;        // per plate, its tile with the most room, or -1
	std::vector<int> colonyOf;        // per plate, the colony at home there, or -1
	std::vector<unsigned char> water; // per tile, a pond
};

int tileX(const Torus &t, int i) { return t.remainderX(i); }
int tileY(const Torus &t, int i) { return i / t.w; }

// The tile and its eight neighbours, row by row.
template <typename Visit> void forEachAround(const Torus &t, int i, Visit visit)
{
	const int x = tileX(t, i), y = tileY(t, i);
	for (int dy = -1; dy <= 1; ++dy)
		for (int dx = -1; dx <= 1; ++dx)
			visit(t.at(x + dx, y + dy));
}

// Fails the attempt for want of room; a calmer one may fit.
bool failCramped(Layout &L)
{
	L.failure = kCrowded;
	L.cramped = true;
	return false;
}

double pointToSegment(double px, double py, double ax, double ay, double bx, double by)
{
	const double dx = bx - ax, dy = by - ay;
	const double length2 = dx * dx + dy * dy;
	const double s =
		length2 > 0 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / length2, 0.0, 1.0) : 0.0;
	return std::hypot(px - (ax + s * dx), py - (ay + s * dy));
}

// Whether plate `b` can be reached from plate `a` across seam `e` alone: a flood over the two
// plates' open land and that one seam's tiles, through tiles `passes` allows. `stamp` is scratch
// the size of the map, and `mark` a value no earlier call on it used.
template <typename Passes>
bool crosses(const Layout &L, int e, std::vector<int> &stamp, int mark, Passes passes)
{
	const Torus &t = L.t;
	const int a = L.g.edges[e].cells[0], b = L.g.edges[e].cells[1];
	const auto inside = [&](int i)
	{
		// A wide seam can take tiles from a neighbour of its own kind where they meet at a corner;
		// those are the same ice or water, and belong to the crossing.
		return (L.plateOf[i] == a || L.plateOf[i] == b) &&
			   (L.edgeAt[i] < 0 || L.edgeAt[i] == e || L.kindAt[i] == L.kindOfEdge[e]) && passes(i);
	};
	std::vector<int> queue;
	for (int i = 0; i < t.size(); ++i)
		if (L.plateOf[i] == a && L.edgeAt[i] < 0 && passes(i))
		{
			stamp[i] = mark;
			queue.push_back(i);
		}
	for (size_t head = 0; head < queue.size(); ++head)
	{
		bool reached = false;
		forEachAround(t, queue[head], [&](int n)
		{
			if (reached || stamp[n] == mark || !inside(n))
				return;
			if (L.plateOf[n] == b && L.edgeAt[n] < 0)
			{
				reached = true;
				return;
			}
			stamp[n] = mark;
			queue.push_back(n);
		});
		if (reached)
			return true;
	}
	return false;
}

// What the stages of a deal share.
struct SeamDeal
{
	std::vector<unsigned char> fixed;            // per edge: a home's side, never changed afterwards
	std::vector<std::vector<int>> edgesAtCorner; // per corner of the tiling
};

// A crack walks from a corner along edges not yet dealt, up to `steps` of them, and makes each a
// fissure.
void crack(Layout &L, const SeamDeal &deal, GenerationContext &context, int corner, int from, int steps)
{
	const Tessellation &g = L.g;
	for (int n = 0; n < steps; ++n)
	{
		std::vector<int> onward;
		for (int e : deal.edgesAtCorner[corner])
			if (e != from && L.kindOfEdge[e] == kNone)
				onward.push_back(e);
		if (onward.empty())
			return;
		const int e = onward[context.bounded("rift-country-cracks", std::uint32_t(onward.size()))];
		L.kindOfEdge[e] = kFissure;
		corner = g.edges[e].corners[0] == corner ? g.edges[e].corners[1] : g.edges[e].corners[0];
		from = e;
	}
}

// The six kinds go round each home from a drawn turn and handedness; where a neighbouring home
// has already fixed a side, the turn that clashes with the fewest is taken instead. A crack runs
// on from both free ends of the home's causeway and blind fissure.
void dealHomeSides(Layout &L, SeamDeal &deal, GenerationContext &context)
{
	const Tessellation &g = L.g;
	for (size_t k = 0; k < L.homePlate.size(); ++k)
	{
		const auto &sides = g.cells[L.homePlate[k]].edges;
		const int turn0 = int(context.bounded("rift-country-home-turn", 6));
		const int mirror0 = int(context.bounded("rift-country-home-turn", 2));
		const auto sideAt = [&](int turn, int mirror, int j) { return sides[(turn + (mirror ? 6 - j : j)) % 6]; };
		int best = -1, bestClashes = 7;
		for (int n = 0; n < 12 && bestClashes > 0; ++n)
		{
			const int turn = (turn0 + n) % 6, mirror = (mirror0 + n / 6) % 2;
			int clashes = 0;
			for (int j = 0; j < 6; ++j)
			{
				const int e = sideAt(turn, mirror, j);
				clashes += deal.fixed[e] && L.kindOfEdge[e] != kHomeSides[j];
			}
			if (clashes < bestClashes)
			{
				bestClashes = clashes;
				best = turn + 6 * mirror;
			}
		}
		if (bestClashes > 0)
			L.sharedSides.push_back(int(k));
		int chain[2] = {-1, -1}; // the causeway and the blind fissure
		for (int j = 0; j < 6; ++j)
		{
			const int e = sideAt(best % 6, best / 6, j);
			if (!deal.fixed[e])
				L.kindOfEdge[e] = kHomeSides[j];
			deal.fixed[e] = 1;
			if (j < 2)
				chain[j] = e;
		}
		for (int side = 0; side < 2; ++side)
		{
			const auto &mine = g.edges[chain[side]].corners, &other = g.edges[chain[1 - side]].corners;
			for (int c : mine)
				if (c != other[0] && c != other[1])
					crack(L, deal, context, c, chain[side], 2 + int(context.bounded("rift-country-cracks", 3)));
		}
	}
}

// The neutral country's seams: cracks of its own until a quarter of them are fissures, then the
// rest by weight.
void dealNeutralSeams(Layout &L, const SeamDeal &deal, GenerationContext &context)
{
	const Tessellation &g = L.g;
	const int edges = int(g.edges.size());
	const auto neutral = [&](bool fissuresOnly)
	{
		int count = 0;
		for (int e = 0; e < edges; ++e)
			count += !deal.fixed[e] && (!fissuresOnly || L.kindOfEdge[e] == kFissure);
		return count;
	};
	const int neutralSeams = neutral(false);
	for (int tries = 0; tries < 4 * edges && neutral(true) * 4 < neutralSeams; ++tries)
	{
		const int e = int(context.bounded("rift-country-crack-seeds", std::uint32_t(edges)));
		if (L.kindOfEdge[e] != kNone)
			continue;
		L.kindOfEdge[e] = kFissure;
		crack(L, deal, context, g.edges[e].corners[1], e, 1 + int(context.bounded("rift-country-cracks", 3)));
	}
	// A fjord waters the crops for a long way round it, so a second one beside a home would hand
	// that colony twice its rivals' harvest: the seams that meet a home plate's corners are never
	// fjords of the neutral country's own.
	std::vector<unsigned char> besideHome(g.corners.size(), 0);
	for (int home : L.homePlate)
		for (int e : g.cells[home].edges)
			for (int c : g.edges[e].corners)
				besideHome[c] = 1;
	for (int e = 0; e < edges; ++e)
		if (L.kindOfEdge[e] == kNone)
		{
			L.kindOfEdge[e] = kNeutralSeams[context.bounded("rift-country-seams", std::size(kNeutralSeams))];
			if (L.kindOfEdge[e] == kFjord &&
				(besideHome[g.edges[e].corners[0]] || besideHome[g.edges[e].corners[1]]))
				L.kindOfEdge[e] = kOpen;
		}
}

// Every plate can be walked to: the pieces of the walking graph are joined through neutral seams,
// a fissure by bridging it and anything else by freezing it. False when a piece is cut off by
// homes' sides alone.
bool joinPlates(Layout &L, const SeamDeal &deal, GenerationContext &context)
{
	const Tessellation &g = L.g;
	const int edges = int(g.edges.size());
	std::vector<int> parent(g.cellCount());
	std::iota(parent.begin(), parent.end(), 0);
	const auto find = [&](int c)
	{
		while (parent[c] != c)
			c = parent[c] = parent[parent[c]];
		return c;
	};
	for (int e = 0; e < edges; ++e)
		if (walkable(Kind(L.kindOfEdge[e])))
			parent[find(g.edges[e].cells[0])] = find(g.edges[e].cells[1]);
	std::vector<int> order(edges);
	std::iota(order.begin(), order.end(), 0);
	context.shuffle(order.begin(), order.end(), "rift-country-joins");
	for (int e : order)
	{
		const int a = find(g.edges[e].cells[0]), b = find(g.edges[e].cells[1]);
		if (a == b || deal.fixed[e])
			continue;
		L.kindOfEdge[e] = L.kindOfEdge[e] == kFissure ? kCauseway : kGlacier;
		parent[a] = b;
		++L.joins;
	}
	for (int c = 1; c < g.cellCount(); ++c)
		if (find(c) != find(0))
			return false;
	return true;
}

// Deals a seam kind to every edge of the tiling: the home plates' six sides first, then the
// neutral country's, and last whatever glaciers and bridges it takes for every plate to be walked
// to. False when the land cannot be joined without changing a home's side.
bool dealSeams(Layout &L, GenerationContext &context)
{
	const Tessellation &g = L.g;
	const int edges = int(g.edges.size());
	L.kindOfEdge.assign(edges, kNone);
	L.sharedSides.clear();
	L.joins = 0;
	SeamDeal deal{std::vector<unsigned char>(edges, 0), std::vector<std::vector<int>>(g.corners.size())};
	for (int e = 0; e < edges; ++e)
		for (int c : g.edges[e].corners)
			deal.edgesAtCorner[c].push_back(e);
	dealHomeSides(L, deal, context);
	dealNeutralSeams(L, deal, context);
	return joinPlates(L, deal, context);
}

// How unevenly a deal spaces the colonies: each home's walk to its rivals, plate to plate over
// the seams that can be walked, summed over the rivals and to the nearest one, and how far those
// differ between the homes. 0 is perfectly even.
double spacing(const Layout &L)
{
	const Tessellation &g = L.g;
	std::vector<double> toAll, toNearest;
	for (int home : L.homePlate)
	{
		std::vector<double> far(g.cellCount(), 1e18);
		far[home] = 0;
		for (bool moved = true; moved;)
		{
			moved = false;
			for (size_t e = 0; e < g.edges.size(); ++e)
			{
				if (!walkable(Kind(L.kindOfEdge[e])))
					continue;
				const int a = g.edges[e].cells[0], b = g.edges[e].cells[1];
				const double step = std::sqrt(double(g.distance2(a, b)));
				if (far[a] + step < far[b])
					far[b] = far[a] + step, moved = true;
				if (far[b] + step < far[a])
					far[a] = far[b] + step, moved = true;
			}
		}
		double sum = 0, near = 1e18;
		for (int rival : L.homePlate)
			if (rival != home)
				sum += far[rival], near = std::min(near, far[rival]);
		toAll.push_back(sum);
		toNearest.push_back(near);
	}
	const auto spread = [](const std::vector<double> &v)
	{
		const auto [low, high] = std::minmax_element(v.begin(), v.end());
		return *high > 0 ? (*high - *low) / *high : 0.0;
	};
	return spread(toAll) + 0.5 * spread(toNearest);
}

// Plates: hexagons at the requested pitch, shrunk until every colony has its share of them, then
// warped as far as this calm allows.
bool choosePlates(Layout &L, Workings &w, GenerationContext &context)
{
	const Torus &t = L.t;
	if (std::min(t.w, t.h) < kSmallestSide)
	{
		L.failure = kTooSmall;
		return false;
	}
	const auto platesAt = [&](int pitch)
	{
		Tessellation g = hexTessellation(t.w, t.h, pitch);
		return g.columns >= 3 && g.rows >= 4 ? g : Tessellation{};
	};
	int pitch = std::min(w.o.plateSize, std::min(t.w / 3, t.h / 3));
	L.g = platesAt(pitch);
	while (L.g.cellCount() < kPlatesPerColony * w.teams && pitch > kSmallestPitch)
	{
		pitch = std::max(kSmallestPitch, pitch - kPitchStep);
		L.g = platesAt(pitch);
	}
	if (L.g.cellCount() < std::max(kPlatesPerColony * w.teams, kFewestPlates))
	{
		L.failure = kCrowded;
		return false;
	}
	L.pitch = t.w / L.g.columns;
	w.scale = pitchScale(L.pitch);
	if (kWarp[w.calm] > 0)
	{
		// Every edge is a wall here: two fissures stay a fissure and a verge apart, and every
		// plate keeps a fifth of the pitch between its centre and its sides.
		const std::vector<unsigned char> allEdges(L.g.edges.size(), 1);
		warpCorners(L.g, int(warpLimit(L.g) * kWarp[w.calm]), allEdges, 2 * int(kFissureHalf) + 4,
					L.pitch / 5, context, "rift-country-warp");
	}
	return true;
}

// Homes: plates spread as far apart as the tiling allows, then dealt to the colonies, and the
// seams dealt round them. A colony that stands nearer its rivals than they stand to each other is
// the one they all reach first, so the deal is drawn many times and the most evenly spaced kept.
bool dealHomesAndSeams(Layout &L, const Workings &w, GenerationContext &context)
{
	const Tessellation &g = L.g;
	struct Deal
	{
		std::vector<int> homePlate, sharedSides;
		std::vector<unsigned char> kindOfEdge;
		int joins = 0;
		double spacing = -1;
	} best;
	for (int draw = 0; draw < kDeals; ++draw)
	{
		// Farthest-first from a drawn plate.
		std::vector<int> chosen{int(context.bounded("rift-country-homes", std::uint32_t(g.cellCount())))};
		while (int(chosen.size()) < w.teams)
		{
			int pick = -1;
			long long pickGap = -1;
			for (int c = 0; c < g.cellCount(); ++c)
			{
				long long gap = -1;
				for (int h : chosen)
					gap = gap < 0 ? g.distance2(c, h) : std::min(gap, g.distance2(c, h));
				if (gap > pickGap)
				{
					pickGap = gap;
					pick = c;
				}
			}
			chosen.push_back(pick);
		}
		L.homePlate = chosen;
		dealStarts(context, L.homePlate, "rift-country-deal");
		if (!dealSeams(L, context))
			continue;
		const double found = w.teams > 1 ? spacing(L) : 0;
		if (best.spacing < 0 || found < best.spacing)
			best = {L.homePlate, L.sharedSides, L.kindOfEdge, L.joins, found};
	}
	if (best.spacing < 0)
	{
		L.failure = kCrowded;
		return false;
	}
	L.homePlate = best.homePlate;
	L.sharedSides = best.sharedSides;
	L.kindOfEdge = best.kindOfEdge;
	L.joins = best.joins;
	return true;
}

// Rasterize. Every tile is read at a gently warped copy of itself, so seams wander instead of
// running ruled between corners, and their widths breathe with a second noise. Where seams
// overlap the later Kind is drawn.
bool rasterizeSeams(Layout &L, Workings &w, GenerationContext &context)
{
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	const std::vector<int> labels = labelTiles(g);
	if (labels.empty())
		return failCramped(L);
	std::vector<std::vector<ShapePoint>> outlines(g.cellCount());
	std::vector<ShapePoint> centres(g.cellCount());
	for (int c = 0; c < g.cellCount(); ++c)
	{
		centres[c] = tilePoint(g.cells[c].centre);
		for (const SubtilePoint &p : g.outline(c))
			outlines[c].push_back(tilePoint(p));
	}
	const std::vector<int> bendX = periodicNoise(t.w, t.h, kBendPitch, context.stream("rift-country-bend"));
	const std::vector<int> bendY = periodicNoise(t.w, t.h, kBendPitch, context.stream("rift-country-bend"));
	const std::vector<int> driftX = periodicNoise(t.w, t.h, kWanderPitch, context.stream("rift-country-wander"));
	const std::vector<int> driftY = periodicNoise(t.w, t.h, kWanderPitch, context.stream("rift-country-wander"));
	const std::vector<int> frayX = periodicNoise(t.w, t.h, kFrayPitch, context.stream("rift-country-fray"));
	const std::vector<int> frayY = periodicNoise(t.w, t.h, kFrayPitch, context.stream("rift-country-fray"));
	w.breath = periodicNoise(t.w, t.h, kBreathPitch, context.stream("rift-country-breath"));
	// A calmer layout straightens the borders but keeps half of their fray.
	const double wander = kWander * w.scale * w.ease, bend = kBend * w.scale * w.ease,
				 fray = kFray * w.scale * (0.5 + 0.5 * w.ease);
	// The bridge reaches across the fissure at its widest, the tile the thickening adds and a
	// tile of verge beyond on both sides.
	const double bridgeReach = kFissureHalf * w.scale * kWidest + 2;
	const auto signedNoise = [](int value) { return value / 32767.5 - 1; };
	L.plateOf.assign(t.size(), 0);
	L.edgeAt.assign(t.size(), -1);
	L.kindAt.assign(t.size(), kNone);
	L.bridge.assign(t.size(), 0);
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
		{
			const int i = t.at(x, y);
			const double qx = x + 0.5 + wander * signedNoise(driftX[i]) + bend * signedNoise(bendX[i]) +
							  fray * signedNoise(frayX[i]);
			const double qy = y + 0.5 + wander * signedNoise(driftY[i]) + bend * signedNoise(bendY[i]) +
							  fray * signedNoise(frayY[i]);
			const int c = labels[t.at(int(std::floor(qx)), int(std::floor(qy)))];
			L.plateOf[i] = c;
			// The warped point in the plate's own unwrapped frame.
			double px = qx - centres[c].x, py = qy - centres[c].y;
			px -= t.w * std::round(px / t.w);
			py -= t.h * std::round(py / t.h);
			px += centres[c].x;
			py += centres[c].y;
			const double swell = kNarrowest + (kWidest - kNarrowest) * w.breath[i] / 65535.0;
			const auto &outline = outlines[c];
			const auto &sides = g.cells[c].edges;
			for (size_t s = 0; s < sides.size(); ++s)
			{
				const Kind kind = Kind(L.kindOfEdge[sides[s]]);
				const ShapePoint a = outline[s], b = outline[(s + 1) % outline.size()];
				// Columns keep a tower's reach and fjords an even share of water: neither breathes.
				const double reach = halfWidth(kind, w.scale, w.o.glacierWidth) *
									 (kind == kColumns || kind == kFjord ? 1.0 : swell);
				if (pointToSegment(px, py, a.x, a.y, b.x, b.y) < reach && kind > L.kindAt[i])
				{
					L.kindAt[i] = kind;
					L.edgeAt[i] = sides[s];
				}
				if (kind == kCauseway)
				{
					// The bridge: a strip across the fissure at the middle of the edge.
					const double mx = (a.x + b.x) / 2, my = (a.y + b.y) / 2;
					const double length = std::hypot(b.x - a.x, b.y - a.y);
					const double ux = (b.x - a.x) / length, uy = (b.y - a.y) / length;
					const double along = (px - mx) * ux + (py - my) * uy;
					const double across = -(px - mx) * uy + (py - my) * ux;
					if (std::abs(along) <= kBridgeHalf && std::abs(across) <= bridgeReach)
					{
						L.bridge[i] = 1;
						L.edgeAt[i] = sides[s];
					}
				}
			}
			if (L.bridge[i])
				L.kindAt[i] = kCauseway;
		}
	return true;
}

// The wander can pinch a seam thin, and a seam that blocks is drawn only where whole 2x2 blocks
// of it stand: every blocking tile takes the passable tiles touching it, so a seam is three tiles
// through at its narrowest and never parts. It takes ice and water the same way, where it ends
// against a glacier or a fjord.
void thickenBlockingSeams(Layout &L)
{
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	// First the ends. The wander can pull a blocking seam short of its corner, so that the land
	// of its two plates touches round the end of it: those tiles join the seam. (What is crossed
	// needs no such care: walking round the end of a fjord or a glacier breaks no promise.)
	std::vector<int> plug(t.size(), -1);
	for (int i = 0; i < t.size(); ++i)
	{
		if (L.kindAt[i] != kNone)
			continue;
		forEachAround(t, i, [&](int n)
		{
			if (L.kindAt[n] != kNone || L.plateOf[n] == L.plateOf[i])
				return;
			for (int e : g.cells[L.plateOf[i]].edges)
				if (isBlocked(Kind(L.kindOfEdge[e])) &&
					(g.edges[e].cells[0] == L.plateOf[n] || g.edges[e].cells[1] == L.plateOf[n]))
					plug[i] = e;
		});
	}
	for (int i = 0; i < t.size(); ++i)
		if (plug[i] >= 0)
		{
			L.edgeAt[i] = plug[i];
			L.kindAt[i] = L.kindOfEdge[plug[i]];
		}
	const auto blocks = [&](int i) { return isBlocked(Kind(L.kindAt[i])) && !L.bridge[i]; };
	std::vector<int> grown, source(t.size(), -1);
	for (int i = 0; i < t.size(); ++i)
	{
		if (isBlocked(Kind(L.kindAt[i])) || L.bridge[i])
			continue;
		int from = -1;
		forEachAround(t, i, [&](int n)
		{
			if (blocks(n) && (from < 0 || L.kindAt[n] > L.kindAt[from]))
				from = n;
		});
		if (from >= 0)
		{
			grown.push_back(i);
			source[i] = from;
			L.edgeAt[i] = L.edgeAt[from];
		}
	}
	for (int i : grown)
		L.kindAt[i] = L.kindAt[source[i]];
}

// A short border can vanish under the seams that end beside it. A seam shows when it meets open
// land of both its plates (an open border, when the two plates' land meets) along one stretch;
// only a seam that shows promises a crossing, and every side of a home must show.
bool markShownSeams(Layout &L)
{
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	std::vector<unsigned char> meets(2 * g.edges.size(), 0); // per edge and side
	for (int i = 0; i < t.size(); ++i)
	{
		if (L.kindAt[i] != kNone)
			continue;
		const int c = L.plateOf[i];
		forEachAround(t, i, [&](int n)
		{
			if (L.kindAt[n] != kNone && L.edgeAt[n] >= 0)
			{
				const int e = L.edgeAt[n];
				if (g.edges[e].cells[0] == c || g.edges[e].cells[1] == c)
					meets[2 * e + (g.edges[e].cells[1] == c)] = 1;
			}
			else if (L.kindAt[n] == kNone && L.plateOf[n] != c)
				for (int e : g.cells[c].edges)
					if (L.kindOfEdge[e] == kOpen &&
						(g.edges[e].cells[0] == L.plateOf[n] || g.edges[e].cells[1] == L.plateOf[n]))
						meets[2 * e] = meets[2 * e + 1] = 1;
		});
	}
	// The two meetings must be one stretch of the seam: a border cut in two by a wider seam, with
	// one plate on each piece, is crossed nowhere. Nor is one pinched against a fissure: the tiles
	// that touch a void are drawn as its rim, which nothing crosses.
	std::vector<unsigned char> clear(t.size(), 1);
	for (int i = 0; i < t.size(); ++i)
		if ((L.kindAt[i] == kFissure || L.kindAt[i] == kCauseway) && !L.bridge[i])
			forEachAround(t, i, [&](int n) { clear[n] = 0; });
	L.shown.assign(g.edges.size(), 0);
	std::vector<int> stamp(t.size(), 0);
	for (int e = 0; e < int(g.edges.size()); ++e)
	{
		const bool chasm = L.kindOfEdge[e] == kFissure || L.kindOfEdge[e] == kCauseway;
		L.shown[e] = meets[2 * e] && meets[2 * e + 1] &&
					 (chasm || crosses(L, e, stamp, e + 1, [&](int i) { return clear[i] != 0; }));
	}
	for (int c : L.homePlate)
		for (int e : g.cells[c].edges)
			if (!L.shown[e])
				return failCramped(L);
	return true;
}

// Where each plate has the most room, and the one garden radius every home can have.
bool measureRoom(Layout &L, Workings &w)
{
	const Torus &t = L.t;
	w.land.assign(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		w.land[i] = L.kindAt[i] == kNone;
	w.room = clearance(t, w.land);
	w.roomiest.assign(L.g.cellCount(), -1);
	for (int i = 0; i < t.size(); ++i)
	{
		const int c = L.plateOf[i];
		if (w.land[i] && (w.roomiest[c] < 0 || w.room[i] > w.room[w.roomiest[c]]))
			w.roomiest[c] = i;
	}
	w.colonyOf.assign(L.g.cellCount(), -1);
	L.homeRadius = w.o.homeSize;
	for (int k = 0; k < w.teams; ++k)
	{
		const int c = L.homePlate[k];
		w.colonyOf[c] = k;
		if (w.roomiest[c] < 0)
			return failCramped(L);
		L.homeRadius = std::min(L.homeRadius, double(w.room[w.roomiest[c]] - 1));
	}
	if (L.homeRadius < kSmallestHome || !homeHasRoom(L.homeRadius))
		return failCramped(L);
	return true;
}

// Where colony `k`'s swarm is meant to stand: across the home from its spring, three tiles clear
// of the meadow's rim.
ShapePoint swarmPoint(const Layout &L, int k)
{
	const double in = std::max(kHomeSwarmIn * L.homeRadius,
							   homeMeadow(L.homeRadius) - kHomeSpringOut * L.homeRadius + 3);
	return polarPoint(L.homes[k].x, L.homes[k].y, in, L.homeAxis[k] + kPi);
}

// How much fjord lies within a colony's reach decides how fast its crops come back, and the
// fjords are whatever length their borders happened to be. So every home takes the site on its
// plate that has as much fjord in reach as the poorest home's best site has, and of those the one
// nearest its own fjord's shore, with its back to the water: the swarm on the shore side, its
// spring behind. The colonies start with the same water, and the richer plates keep theirs for
// later. A home without a fjord (a neighbouring home took that side) stands where its plate is
// roomiest.
void siteHomes(Layout &L, Workings &w, GenerationContext &context)
{
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	L.homeOf.assign(t.size(), -1);
	w.water.assign(t.size(), 0);
	const RadialShape home(L.homeRadius, 0.2, context, "rift-country-home");
	const RadialShape pond(std::clamp(kPondShare * L.homeRadius, 3.0, 5.0), 0.3, context, "rift-country-pond");
	struct Site
	{
		int tile, fjord; // fjord tiles within kFertilityReach
	};
	// The roomy ground is a broad patch, not a point, so one tile in kSiteLattice is tried (on a
	// skewed lattice, so the tries are spread over both axes), and the plate's roomiest tile
	// always: on the tightest plate it may be the only one that fits.
	std::vector<std::vector<Site>> sites(w.teams);
	int fjordShare = -1;
	for (int k = 0; k < w.teams; ++k)
	{
		int most = 0;
		for (int i = 0; i < t.size(); ++i)
		{
			if (i != w.roomiest[L.homePlate[k]] &&
				(L.plateOf[i] != L.homePlate[k] || !w.land[i] || w.room[i] < L.homeRadius + 1 ||
				 (tileX(t, i) + 3 * tileY(t, i)) % kSiteLattice))
				continue;
			int fjord = 0;
			for (int dy = -kFertilityReach; dy <= kFertilityReach; ++dy)
				for (int dx = -kFertilityReach; dx <= kFertilityReach; ++dx)
					fjord += L.kindAt[t.at(tileX(t, i) + dx, tileY(t, i) + dy)] == kFjord;
			sites[k].push_back({i, fjord});
			most = std::max(most, fjord);
		}
		fjordShare = fjordShare < 0 ? most : std::min(fjordShare, most);
	}
	L.fjordShare = int(fjordShare);
	for (int k = 0; k < w.teams; ++k)
	{
		const int c = L.homePlate[k];
		// The home's fjord: its one, or the last of two where a neighbouring home's side is a
		// fjord as well.
		std::vector<int> shore;
		for (int e : g.cells[c].edges)
			if (L.kindOfEdge[e] == kFjord)
			{
				shore.clear();
				for (int i = 0; i < t.size(); ++i)
					if (L.edgeAt[i] == e && L.kindAt[i] == kFjord)
						shore.push_back(i);
			}
		// The shore tile nearest a tile, and the squared distance to it.
		const auto toShore = [&](int i)
		{
			std::pair<long long, int> best{-1, -1};
			for (int n : shore)
			{
				const long long d = t.dist2(tileX(t, i), tileY(t, i), tileX(t, n), tileY(t, n));
				if (best.second < 0 || d < best.first)
					best = {d, n};
			}
			return best;
		};
		int at = w.roomiest[c];
		double axis = 0;
		if (!shore.empty())
		{
			long long nearest = -1;
			int miss = -1;
			for (const Site &site : sites[k])
			{
				const int off = std::abs(site.fjord - fjordShare);
				const long long d = toShore(site.tile).first;
				if (miss < 0 || off < miss || (off == miss && d < nearest))
				{
					miss = off;
					nearest = d;
					at = site.tile;
				}
			}
			const int n = toShore(at).second;
			double dx = tileX(t, at) - tileX(t, n), dy = tileY(t, at) - tileY(t, n);
			dx -= t.w * std::round(dx / t.w);
			dy -= t.h * std::round(dy / t.h);
			axis = std::atan2(dy, dx);
		}
		const ShapePoint centre{double(tileX(t, at)), double(tileY(t, at))};
		L.homes.push_back(centre);
		L.homeAxis.push_back(axis);
		forEachTileInShape(t, centre.x, centre.y, home, axis, [&](int i, double, double) { L.homeOf[i] = k; });
		const ShapePoint spring = polarPoint(centre.x, centre.y, kHomeSpringOut * L.homeRadius, axis);
		fillShape(w.water, t, spring.x, spring.y, pond, axis);
		L.kits.push_back(spring);
	}
}

// A spring's meadow: fertile ground round its pond, cut by two spokes of sinter (ash, where
// nothing grows) from the water to its edge, so the copse on the smaller side is slow to smother
// the wheat on the larger. The copse's side is centred on `woodAxis`.
void layMeadow(Layout &L, const Workings &w, ShapePoint centre, double radius, double woodAxis, int plate)
{
	const Torus &t = L.t;
	constexpr double kWoodHalf = 0.96; // radians: the copse has 110 degrees of the ring
	constexpr double kSpokeHalf = 1.25; // tiles
	const int reach = int(std::ceil(radius * 1.2)) + 3;
	const int cx = int(std::lround(centre.x)), cy = int(std::lround(centre.y));
	for (int dy = -reach; dy <= reach; ++dy)
		for (int dx = -reach; dx <= reach; ++dx)
		{
			const int i = t.at(cx + dx, cy + dy);
			// The rim breathes between 85% and 115% of the radius.
			const double edge = radius * (0.85 + 0.3 * w.breath[i] / 65535.0);
			if (L.terrain[i] != GRASS || L.kindAt[i] != kNone || L.plateOf[i] != plate ||
				dx * dx + dy * dy >= edge * edge)
				continue;
			double turn = std::atan2(double(dy), double(dx)) - woodAxis;
			turn -= 2 * kPi * std::round(turn / (2 * kPi));
			// A spoke lies along either edge of the copse's sector.
			const double d = std::hypot(double(dx), double(dy));
			const bool spoke = d * std::abs(std::sin(std::abs(turn) - kWoodHalf)) < kSpokeHalf &&
							   std::cos(std::abs(turn) - kWoodHalf) > 0;
			L.terrain[i] = spoke ? VOLCANIC_ASH : SPRING_MEADOW;
			if (!spoke)
				L.plot[i] = std::abs(turn) < kWoodHalf ? kCopsePlot : kWheatPlot;
		}
}

// The neutral plates and the ground of every plate: springs, ash fields and heaths where a plate
// has the room, then ponds, beaches and meadows.
void layCountry(Layout &L, Workings &w, GenerationContext &context)
{
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	// A neutral plate's country is drawn from four: two are spring country, so half the plates.
	enum Country
	{
		kSpringCountry = 0,
		kMoreSpringCountry,
		kAshField,
		kHeath
	};
	// What a colony walks to first is the same for every colony: the plate over its causeway is
	// spring country and the one over its glacier a wooded heath, where those plates have the
	// room. The rest are dealt.
	std::vector<int> promised(g.cellCount(), -1);
	for (Kind door : {kGlacier, kCauseway})
		for (int k = 0; k < w.teams; ++k)
			for (int e : g.cells[L.homePlate[k]].edges)
				if (L.kindOfEdge[e] == door)
				{
					const int across = g.edges[e].cells[g.edges[e].cells[0] == L.homePlate[k]];
					promised[across] = door == kCauseway ? kSpringCountry : kHeath;
				}
	for (int c = 0; c < g.cellCount(); ++c)
	{
		if (w.colonyOf[c] >= 0)
			continue;
		const int at = w.roomiest[c], reach = at < 0 ? 0 : w.room[at];
		if (promised[c] >= 0 && reach < (promised[c] == kHeath ? kFieldRoom : kSpringRoom))
			++L.droppedPromises;
		if (reach < kFieldRoom)
			continue;
		const ShapePoint centre{double(tileX(t, at)), double(tileY(t, at))};
		const int dealt = int(context.bounded("rift-country-country", 4));
		const int country = promised[c] >= 0 ? promised[c] : dealt;
		if (country >= kAshField || reach < kSpringRoom)
		{
			const Field field{c, centre, country == kAshField};
			// A heath has a tarn where there is room: water for the woods round it.
			if (!field.ash && reach >= kHeathTarnRoom)
				fillShape(w.water, t, centre.x, centre.y,
						  RadialShape(kHeathTarn, 0.3, context, "rift-country-heath-tarns"), 0);
			L.fields.push_back(field);
			continue;
		}
		// Warm springs: a pond in a ring of spring meadow.
		// A pond of 2.5 to 5 tiles, a beach, and a meadow 4 to 9 tiles deep round them.
		Spring spring{c, centre, std::clamp(kPondShare * reach, 2.5, 5.0), 0};
		spring.meadow = spring.pond + 2 + std::clamp(0.35 * reach, 4.0, 9.0);
		fillShape(w.water, t, centre.x, centre.y,
				  RadialShape(spring.pond, 0.3, context, "rift-country-springs"), 0);
		L.springs.push_back(spring);
	}
	L.terrain.assign(t.size(), GRASS);
	for (int i = 0; i < t.size(); ++i)
		if (w.water[i])
			L.terrain[i] = WATER;
	layBeaches(L.terrain, t);
	L.plot.assign(t.size(), kNoPlot);
	for (const Spring &spring : L.springs)
		layMeadow(L, w, spring.centre, spring.meadow, 0.0, spring.plate);
	for (int k = 0; k < w.teams; ++k)
		layMeadow(L, w, L.kits[k], homeMeadow(L.homeRadius), L.homeAxis[k] + kPi / 2, L.homePlate[k]);
}

// Ash: over the ash fields, but for a green hollow round each one's outcrop, and as a frayed
// apron along every lava flow. Barren ground: buildable, and nothing grows on it.
void layAsh(Layout &L, GenerationContext &context)
{
	const Torus &t = L.t;
	constexpr int kHollow = 5;                  // tiles round an ash field's outcrop left green
	constexpr int kAshCover = 20000;            // of 65,535: the noise above which an ash field is ash
	constexpr double kApron = 2, kApronFray = 4; // tiles of ash beside lava, and how far it frays
	const std::vector<int> drift = fractalNoise(t.w, t.h, 32, 2, context.stream("rift-country-ash"));
	std::vector<int> ashField(L.g.cellCount(), -1);
	for (size_t n = 0; n < L.fields.size(); ++n)
		if (L.fields[n].ash)
			ashField[L.fields[n].plate] = int(n);
	std::vector<unsigned char> lava(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		lava[i] = L.kindAt[i] == kLava;
	const std::vector<std::int64_t> fromLava = distanceSquaredTo(t, lava);
	for (int i = 0; i < t.size(); ++i)
	{
		if (L.terrain[i] != GRASS || L.homeOf[i] >= 0 || L.kindAt[i] != kNone)
			continue;
		const double apron = kApron + kApronFray * drift[i] / 65535.0;
		bool ash = fromLava[i] >= 0 && fromLava[i] < apron * apron;
		if (const int n = ashField[L.plateOf[i]]; n >= 0)
		{
			const ShapePoint &centre = L.fields[n].centre;
			const int d2 = t.dist2(tileX(t, i), tileY(t, i), int(centre.x), int(centre.y));
			ash = ash || (d2 > kHollow * kHollow && drift[i] > kAshCover);
		}
		if (ash)
			L.terrain[i] = VOLCANIC_ASH;
	}
}

// Crops block walking, and left to themselves they close every gap they can reach: a stand of
// birch along a glacier's lip, a wheat bank across the neck beside a bridge. So the ways through
// are paved, and nothing grows on paving. Every walkable border has a door on each side of it; on
// a home plate a track runs from the swarm's yard to each door, and on a neutral plate the doors
// are joined one to the next round the plate. With the bridges and the ice, which carry no crops
// either, the tracks join the colonies for good, and validateWorld refuses a map where they do
// not. The yard is paved too, so a swarm keeps room for a first base. Paving is the engine's
// path ground: units walk it at one and a half times the speed and it can be built on.

// A tile a track may take: land with no pond at a corner and no fjord beside it, whose water
// would be stamped over the paving.
bool pavable(const Layout &L, int i)
{
	const Torus &t = L.t;
	const int x = tileX(t, i), y = tileY(t, i);
	if (L.kindAt[i] != kNone || L.terrain[i] == WATER || L.terrain[t.at(x + 1, y)] == WATER ||
		L.terrain[t.at(x, y + 1)] == WATER || L.terrain[t.at(x + 1, y + 1)] == WATER)
		return false;
	bool dry = true;
	forEachAround(t, i, [&](int n) { dry = dry && L.kindAt[n] != kFjord; });
	return dry;
}

int apart(const Torus &t, int a, int b) { return t.dist2(tileX(t, a), tileY(t, a), tileX(t, b), tileY(t, b)); }

// The doors, at 2 * edge + side (side 1 is the edge's second plate), or -1: on each side of a
// walkable border, the pavable tile of that plate touching the way across (the ice, the bridge or
// the other plate's land) that is nearest the middle of the border.
std::vector<int> findDoors(const Layout &L)
{
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	std::vector<int> middle(g.edges.size());
	for (size_t e = 0; e < g.edges.size(); ++e)
	{
		// The ends as they lie beside the edge's first plate, not wherever a corner shared
		// across the wrap is stored.
		const auto [first, second] = g.edgeEnds(int(e), g.edges[e].cells[0]);
		const ShapePoint a = tilePoint(first), b = tilePoint(second);
		middle[e] = t.at(int(std::floor((a.x + b.x) / 2)), int(std::floor((a.y + b.y) / 2)));
	}
	std::vector<int> door(2 * g.edges.size(), -1);
	for (int i = 0; i < t.size(); ++i)
	{
		if (!pavable(L, i))
			continue;
		const int c = L.plateOf[i];
		forEachAround(t, i, [&](int n)
		{
			int e = -1;
			if (L.kindAt[n] == kGlacier || L.bridge[n])
				e = L.edgeAt[n];
			else if (L.kindAt[n] == kNone && L.plateOf[n] != c && pavable(L, n))
				for (int side : g.cells[c].edges)
					if (L.kindOfEdge[side] == kOpen &&
						(g.edges[side].cells[0] == L.plateOf[n] || g.edges[side].cells[1] == L.plateOf[n]))
						e = side;
			if (e < 0 || !walkable(Kind(L.kindOfEdge[e])) ||
				(g.edges[e].cells[0] != c && g.edges[e].cells[1] != c))
				return;
			int &best = door[2 * e + (g.edges[e].cells[1] == c)];
			if (best < 0 || apart(t, i, middle[e]) < apart(t, best, middle[e]))
				best = i;
		});
	}
	// An open border has nothing between its doors, so they must touch: the second is a
	// neighbour of the first.
	for (size_t e = 0; e < g.edges.size(); ++e)
		if (L.kindOfEdge[e] == kOpen && door[2 * e] >= 0)
		{
			door[2 * e + 1] = -1;
			forEachAround(t, door[2 * e], [&](int n)
			{
				if (door[2 * e + 1] < 0 && pavable(L, n) && L.plateOf[n] == g.edges[e].cells[1])
					door[2 * e + 1] = n;
			});
		}
	return door;
}

// Paves the cheapest way between two tiles, two tiles wide so a unit passes whatever stands on
// the verge. False when there is no way.
bool paveTrack(const Layout &L, std::vector<unsigned char> &track, int start, int goal)
{
	const Torus &t = L.t;
	const double reach = kTrackSlack * std::sqrt(double(apart(t, start, goal))) + kTrackMargin;
	std::vector<unsigned char> isGoal(t.size(), 0);
	isGoal[goal] = 1;
	const std::vector<int> way = cheapestWalk(t, GridNeighbors::Eight, {start}, isGoal, [&](int, int to, int dx, int dy)
	{
		if (!pavable(L, to) ||
			std::sqrt(double(apart(t, to, start))) + std::sqrt(double(apart(t, to, goal))) > reach)
			return -1;
		return (dx && dy ? kDiagonalStep : kStraightStep) * (L.plot[to] == kNoPlot ? 1 : kMeadowToll);
	});
	for (int i : way)
		for (int dy = 0; dy <= 1; ++dy)
			for (int dx = 0; dx <= 1; ++dx)
				if (const int n = t.at(tileX(t, i) + dx, tileY(t, i) + dy); pavable(L, n))
					track[n] = 1;
	return !way.empty();
}

// Paves colony `k`'s yard, the disc round its swarm on its own plate, and returns the paved tile
// nearest the swarm, or -1 when none could be paved.
int paveYard(const Layout &L, std::vector<unsigned char> &track, int k)
{
	const Torus &t = L.t;
	const ShapePoint swarm = swarmPoint(L, k);
	const int centre = t.at(int(std::lround(swarm.x)), int(std::lround(swarm.y)));
	int nearest = -1;
	for (int dy = -kYard; dy <= kYard; ++dy)
		for (int dx = -kYard; dx <= kYard; ++dx)
		{
			const int i = t.at(tileX(t, centre) + dx, tileY(t, centre) + dy);
			if (dx * dx + dy * dy > kYard * kYard || !pavable(L, i) || L.plateOf[i] != L.homePlate[k])
				continue;
			track[i] = 1;
			if (nearest < 0 || apart(t, i, centre) < apart(t, nearest, centre))
				nearest = i;
		}
	return nearest;
}

// Joins a neutral plate's doors one to the next round the plate. A ring of three or more leaves
// out its longest leg, unless another leg found no way. Returns how many joins the ring is left
// short of: the legs that found no way, less the one a ring can spare.
int paveRing(const Layout &L, std::vector<unsigned char> &track, int plate, std::vector<int> doors)
{
	const Torus &t = L.t;
	if (doors.size() < 2)
		return 0;
	const ShapePoint centre = tilePoint(L.g.cells[plate].centre);
	const auto bearing = [&](int i)
	{
		double dx = tileX(t, i) - centre.x, dy = tileY(t, i) - centre.y;
		dx -= t.w * std::round(dx / t.w);
		dy -= t.h * std::round(dy / t.h);
		return std::atan2(dy, dx);
	};
	std::sort(doors.begin(), doors.end(), [&](int a, int b)
	{
		const double ba = bearing(a), bb = bearing(b);
		return ba != bb ? ba < bb : a < b;
	});
	const size_t legs = doors.size() == 2 ? 1 : doors.size();
	const auto next = [&](size_t n) { return doors[(n + 1) % doors.size()]; };
	size_t longest = 0;
	for (size_t n = 1; n < legs; ++n)
		if (apart(t, doors[n], next(n)) > apart(t, doors[longest], next(longest)))
			longest = n;
	int missing = 0;
	for (size_t n = 0; n < legs; ++n)
		if (n != longest || legs == 1)
			missing += !paveTrack(L, track, doors[n], next(n));
	if (missing && legs > 1 && paveTrack(L, track, doors[longest], next(longest)))
		--missing;
	return missing;
}

// Lays the yards and the tracks. False, with the attempt failed, when they leave a colony
// unjoined: a door pinched off its ice, or a border with no land to put a door on.
bool layTracks(Layout &L, const Workings &w)
{
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	const std::vector<int> door = findDoors(L);
	std::vector<unsigned char> track(t.size(), 0);
	L.yard.assign(w.teams, -1);
	int missing = 0;
	for (int c = 0; c < g.cellCount(); ++c)
	{
		std::vector<int> doors;
		for (int e : g.cells[c].edges)
			if (const int d = door[2 * e + (g.edges[e].cells[1] == c)]; d >= 0)
				doors.push_back(d);
		const int k = w.colonyOf[c];
		if (k < 0)
		{
			missing += paveRing(L, track, c, doors);
			continue;
		}
		L.yard[k] = paveYard(L, track, k);
		for (int d : doors)
			missing += L.yard[k] < 0 || !paveTrack(L, track, L.yard[k], d);
	}
	// Every yard is reached from the first over paving, ice and bridges.
	std::vector<unsigned char> bare(t.size()), firstYard(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		bare[i] = track[i] || L.kindAt[i] == kGlacier || L.bridge[i];
	if (L.yard[0] >= 0)
		firstYard[L.yard[0]] = 1;
	const std::vector<int> joined = stepsFrom(t, firstYard, bare);
	for (int yard : L.yard)
		if (yard < 0 || joined[yard] < 0)
			return failCramped(L);
	const std::vector<unsigned char> paved = tileCorners(t, track);
	for (int i = 0; i < t.size(); ++i)
	{
		if (paved[i])
			L.terrain[i] = BASALT_CAUSEWAY;
		if (track[i])
			L.plot[i] = kNoPlot;
	}
	L.missingTracks = missing;
	L.trackTiles = int(std::count(track.begin(), track.end(), 1));
	return true;
}

// Seams. What is crossed (ice, deep water, a bridge) takes every corner of its tiles; what blocks
// takes only the vertices all of whose tiles block (rockVertices), so the walkable ground stops
// exactly at the seam's tiles.
void stampSeams(Layout &L)
{
	const Torus &t = L.t;
	std::vector<unsigned char> blocked(t.size(), 0), crossed(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
	{
		const Kind k = Kind(L.kindAt[i]);
		blocked[i] = isBlocked(k) && !L.bridge[i];
		crossed[i] = k == kGlacier || k == kFjord;
	}
	// A vertex takes the latest kind among the four tiles it is a corner of.
	const auto stamp = [&](const std::vector<unsigned char> &vertices, const std::vector<unsigned char> &among)
	{
		for (int y = 0; y < t.h; ++y)
			for (int x = 0; x < t.w; ++x)
			{
				if (!vertices[t.at(x, y)])
					continue;
				Kind k = kNone;
				for (int dy = -1; dy <= 0; ++dy)
					for (int dx = -1; dx <= 0; ++dx)
						if (const int n = t.at(x + dx, y + dy); among[n])
							k = std::max(k, Kind(L.kindAt[n]));
				L.terrain[t.at(x, y)] = terrainOf(k);
			}
	};
	stamp(tileCorners(t, crossed), crossed);
	stamp(rockVertices(t, blocked), blocked);
	const std::vector<unsigned char> paved = tileCorners(t, L.bridge);
	for (int i = 0; i < t.size(); ++i)
		if (paved[i])
			L.terrain[i] = BASALT_CAUSEWAY;
}

// The nearest tile to colony `k`'s home, on its plate and outside its garden, with plain grass
// for a tarn of this radius and a margin all round it; -1 when the plate has none.
int tarnSite(const Layout &L, int k, double radius)
{
	const Torus &t = L.t;
	const int hx = int(L.homes[k].x), hy = int(L.homes[k].y);
	const int margin = int(radius) + kTarnMargin;
	const double inner = L.homeRadius + radius + kTarnGap, outer = inner + kTarnBand;
	int at = -1;
	long long nearest = -1;
	for (int i = 0; i < t.size(); ++i)
	{
		if (L.plateOf[i] != L.homePlate[k])
			continue;
		const long long d = t.dist2(tileX(t, i), tileY(t, i), hx, hy);
		if (d < inner * inner || d > outer * outer || (at >= 0 && d >= nearest))
			continue;
		bool clear = true;
		for (int dy = -margin; dy <= margin && clear; ++dy)
			for (int dx = -margin; dx <= margin && clear; ++dx)
			{
				const int n = t.at(tileX(t, i) + dx, tileY(t, i) + dy);
				clear = L.terrain[n] == GRASS && L.homeOf[n] < 0 && L.kindAt[n] == kNone && !L.plot[n];
			}
		if (clear)
		{
			at = i;
			nearest = d;
		}
	}
	return at;
}

// Crops regrow by the water near them, less the ice, lava and ash that hold them back, and a
// home's share of all that is whatever its plate's seams happened to be. A colony whose ground
// regrows slower than its rivals' falls behind for the whole game, so a home more than a tenth
// short of the best watered, or under the floor a start starves below, is given tarns of deep
// water on its own plate, outside the garden: up to kTarnsPerHome, each as wide as the shortfall
// asks, where the plate has the room.
// (waterDrySite digs shallow ponds of a fixed size to a fixed floor; here the floor is the
// best home's and the water is deep, so that the tarn counts for as much as the fjords do.)
void levelFertility(Layout &L, const Workings &w, GenerationContext &context)
{
	const Torus &t = L.t;
	const auto measure = [&]()
	{
		const Fertility::Field field = cropGrowthField(L.terrain, t);
		std::vector<std::uint32_t> found;
		for (int k = 0; k < w.teams; ++k)
			found.push_back(
				meanFertilityAround(field, t, t.at(int(L.homes[k].x), int(L.homes[k].y)), kFertilityReach));
		return found;
	};
	// Nine tenths of the best home's regrowth, and never less than the floor.
	const auto wanted = [](const std::vector<std::uint32_t> &found)
	{
		return std::max(*std::max_element(found.begin(), found.end()) / 10 * 9, kFertilityFloor);
	};
	std::vector<std::uint32_t> found = measure();
	const std::vector<std::uint32_t> before = found;
	std::vector<int> dug(w.teams, 0);
	for (int round = 0; round < kTarnsPerHome; ++round)
	{
		const std::uint32_t enough = wanted(found);
		bool any = false;
		for (int k = 0; k < w.teams; ++k)
		{
			if (found[k] >= enough)
				continue;
			double radius = std::clamp(std::sqrt((enough - found[k]) / (kPi * kFertilityPerTile)),
									   kNarrowestTarn, kWidestTarn);
			int at = tarnSite(L, k, radius);
			while (at < 0 && radius - 1.0 >= kNarrowestTarn)
			{
				radius -= 1.0;
				at = tarnSite(L, k, radius);
			}
			if (at < 0)
				continue;
			const RadialShape tarn(radius, 0.3, context, "rift-country-tarns");
			std::vector<unsigned char> pond(t.size(), 0);
			fillShape(pond, t, tileX(t, at), tileY(t, at), tarn, 0);
			for (int i = 0; i < t.size(); ++i)
				if (pond[i])
					L.terrain[i] = DEEP_WATER;
			++dug[k];
			any = true;
		}
		if (!any)
			break;
		found = measure();
	}
	const std::uint32_t enough = wanted(found);
	for (int k = 0; k < w.teams; ++k)
	{
		if (found[k] < enough)
			context.telemetry.fallback("rift-country.home.dry",
									   "A home is still short of the water it was meant to have", k);
		context.telemetry.measure("rift-country.home.fertility-before", before[k], k);
		context.telemetry.measure("rift-country.home.fertility", found[k], k);
		context.telemetry.measure("rift-country.home.tarns", dug[k], k);
	}
}

void recordLayout(const Layout &L, const Workings &w, GenerationContext &context)
{
	const Torus &t = L.t;
	// Which seam kinds each home has round it, as a set of bits numbered by Kind: all six unless
	// homes are neighbours.
	for (size_t k = 0; k < L.homePlate.size(); ++k)
	{
		int kinds = 0;
		for (int e : L.g.cells[L.homePlate[k]].edges)
			kinds |= 1 << L.kindOfEdge[e];
		context.telemetry.measure("rift-country.home.kinds", kinds, int(k));
		context.telemetry.measure("rift-country.home.axis",
								  int(std::lround(L.homeAxis[k] * 180 / kPi)), int(k));
	}
	for (int k : L.sharedSides)
		context.telemetry.fallback("rift-country.home.shared-sides",
								   "Neighbouring homes share a side of another kind", k);
	context.telemetry.measure("rift-country.home.fjord-share", L.fjordShare);
	for (int n = 0; n < L.droppedPromises; ++n)
		context.telemetry.fallback("rift-country.promise.dropped",
								   "The plate over a home's causeway or glacier has no room for what was promised");
	for (int n = 0; n < L.missingTracks; ++n)
		context.telemetry.fallback("rift-country.tracks.missing", "A track found no way between its ends");
	context.telemetry.measure("rift-country.tracks", L.trackTiles);
	context.telemetry.measure("rift-country.seams.joins", L.joins);
	context.telemetry.measure("rift-country.seams.hidden", std::count(L.shown.begin(), L.shown.end(), 0));
	context.telemetry.measure("rift-country.calm", w.calm);
	context.telemetry.measure("rift-country.plates", L.g.cellCount());
	context.telemetry.measure("rift-country.plate.pitch", L.pitch);
	context.telemetry.measure("rift-country.home.radius", L.homeRadius);
	context.telemetry.measure("rift-country.springs", L.springs.size());
	if (!context.telemetry.enabled())
		return;
	std::array<int, kKinds> counts{};
	for (unsigned char k : L.kindOfEdge)
		++counts[k];
	for (int k = 1; k < kKinds; ++k)
		context.telemetry.measure(std::string("rift-country.seams.") + kKindNames[k], counts[k]);
	// How far each colony walks to its nearest rival: over open land, ice and bridges.
	std::vector<unsigned char> open(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		open[i] = L.kindAt[i] == kNone || L.kindAt[i] == kGlacier || L.bridge[i];
	const auto homeTile = [&](int k) { return t.at(int(L.homes[k].x), int(L.homes[k].y)); };
	for (int k = 0; k < w.teams; ++k)
	{
		std::vector<unsigned char> source(t.size(), 0);
		source[homeTile(k)] = 1;
		const std::vector<int> steps = stepsFrom(t, source, open);
		int nearest = -1;
		for (int j = 0; j < w.teams; ++j)
			if (const int d = steps[homeTile(j)]; j != k && d >= 0 && (nearest < 0 || d < nearest))
				nearest = d;
		context.telemetry.measure("rift-country.home.rival-walk", nearest, k);
	}
}

// One layout at a given calm.
Layout attempt(const GenerationRequest &request, GenerationContext &context, int calm)
{
	Layout L;
	L.t = {1 << request.wDec, 1 << request.hDec};
	Workings w{RiftCountryOptions(request), request.nbTeams, calm, 1.0, kEase[calm], {}, {}, {}, {}, {}, {}};
	if (!choosePlates(L, w, context) || !dealHomesAndSeams(L, w, context) ||
		!rasterizeSeams(L, w, context))
		return L;
	thickenBlockingSeams(L);
	if (!markShownSeams(L) || !measureRoom(L, w))
		return L;
	siteHomes(L, w, context);
	layCountry(L, w, context);
	layAsh(L, context);
	if (!layTracks(L, w))
		return L;
	stampSeams(L);
	levelFertility(L, w, context);
	recordLayout(L, w, context);
	return L;
}

// The whole layout as a pure function of the request and the context's streams: validateWorld builds
// it again and checks the finished map against it. A layout whose homes are cramped is drawn again
// calmer before the request is refused.
Layout design(const GenerationRequest &request, GenerationContext &context)
{
	Layout L = attempt(request, context, 0);
	for (int calm = 1; calm <= kCalmest && L.cramped; ++calm)
		L = attempt(request, context, calm);
	return L;
}

// What the furnishing stages share.
struct Furnishing
{
	GenerationMap &map;
	const Layout &L;
	const RiftCountryOptions &o;
	const std::vector<unsigned char> &reserved; // per tile, kept clear round a swarm
	// Open land of `plate` that can take a deposit of `type`.
	bool free(int i, int plate, int type) const
	{
		const int x = tileX(L.t, i), y = tileY(L.t, i);
		return L.plateOf[i] == plate && L.kindAt[i] == kNone && clearGround(map, x, y) &&
			   map.isResourceAllowed(x, y, type);
	}
};

// A home's kit round its own spring: wheat on the meadow's wheat side and a copse off it, each
// starting on the nearest such ground to where the swarm settled, so every colony's first walks
// are as short as its neighbours'; and a little stone beyond the water. Fixed amounts: the
// controls scale the country, not the homes.
void plantHomeKits(const Furnishing &f, int teams)
{
	const Layout &L = f.L;
	const Torus &t = L.t;
	const std::vector<std::vector<int>> settled = unitTilesByTeam(f.map, teams);
	for (int k = 0; k < teams; ++k)
	{
		const double ax = std::cos(L.homeAxis[k]), ay = std::sin(L.homeAxis[k]);
		// A point beside the spring: `along` the home's axis and `across` it.
		const auto beside = [&](double along, double across)
		{
			return KitSeed{int(std::lround(L.kits[k].x + along * ax - across * ay)),
						   int(std::lround(L.kits[k].y + along * ay + across * ax)), 8};
		};
		// Where the swarm's first worker stands; a colony without workers gets its crops by the spring.
		const auto bySwarm = [&](const KitSeed &otherwise)
		{
			if (settled[k].empty())
				return otherwise;
			return KitSeed{tileX(t, settled[k][0]), tileY(t, settled[k][0]), 2 * int(L.homeRadius)};
		};
		const auto plant = [&](const KitSeed &at, int type, int count)
		{
			plantPatchNear(f.map, t, at, type, count, [&](int i)
			{
				const bool plot = type == WHEAT ? L.plot[i] == kWheatPlot
												: type == WOOD ? L.plot[i] != kWheatPlot : L.plot[i] == kNoPlot;
				return plot && !f.reserved[i] && f.free(i, L.homePlate[k], type);
			});
		};
		const double side = 0.3 * L.homeRadius + 2;
		plant(bySwarm(beside(-2, -side)), WHEAT, kHomeWheat);
		plant(bySwarm(beside(-2, side)), WOOD, kHomeWood);
		plant(beside(side + 2, 0), STONE, kHomeStone);
	}
}

// Springs: a wheat bank and a copse on the meadow either side of the pond, and beyond them an
// orchard on one spring in three and a stone outcrop on another. Heaths have a copse and ash
// fields an outcrop.
void furnishPlates(const Furnishing &f, GenerationContext &context)
{
	const Layout &L = f.L;
	const Torus &t = L.t;
	int orchards = 0, outcrops = 0;
	for (size_t n = 0; n < L.springs.size(); ++n)
	{
		const Spring &spring = L.springs[n];
		const int cx = int(spring.centre.x), cy = int(spring.centre.y);
		const auto plant = [&](int dx, int dy, int type, int count)
		{
			const int plot = type == WHEAT ? kWheatPlot : type == WOOD ? kCopsePlot : kNoPlot;
			return count <= 0 ? 0 : plantPatchNear(f.map, t, {cx + dx, cy + dy, 6}, type, count, [&](int i)
			{
				return L.plot[i] == plot && f.free(i, spring.plate, type);
			});
		};
		const int out = int(spring.pond) + 4, beyond = int(spring.meadow) + 5;
		plant(0, -out, WHEAT, int(scaledCount(kSpringWheat, f.o.wheat)));
		plant(out, 0, WOOD, int(scaledCount(kSpringWood, f.o.wood)));
		if (n % 3 == 0)
			orchards += plant(0, beyond, CHERRY + int(n / 3) % 3, int(scaledCount(kSpringOrchard, f.o.fruit))) > 0;
		else if (n % 3 == 1)
			outcrops += plant(0, beyond, STONE, int(scaledCount(kSpringStone, f.o.stone))) > 0;
	}
	for (const Field &field : L.fields)
	{
		const int type = field.ash ? STONE : WOOD;
		const int count = field.ash ? int(scaledCount(kAshStone, f.o.stone)) : int(scaledCount(kHeathWood, f.o.wood));
		const KitSeed at{int(field.centre.x), int(field.centre.y), 8};
		if (count > 0 &&
			plantPatchNear(f.map, t, at, type, count, [&](int i) { return f.free(i, field.plate, type); }) > 0)
			outcrops += field.ash;
	}
	context.telemetry.measure("rift-country.orchards", orchards);
	context.telemetry.measure("rift-country.outcrops", outcrops);
}

// The seams furnish the land beside them: wheat banks on a fjord's shores, where its water
// regrows them; birch along a glacier's edges; stone under the columns and beside the lava. So
// what a colony wants lies along its borders, and each border offers something else.
void furnishSeams(const Furnishing &f, GenerationContext &context)
{
	const Layout &L = f.L;
	const Torus &t = L.t;
	const Tessellation &g = L.g;
	// Per edge and side, the open tiles three steps from the seam.
	std::vector<std::vector<int>> beside(2 * g.edges.size());
	constexpr int kNearby[8][2] = {{3, 0}, {-3, 0}, {0, 3}, {0, -3}, {2, 2}, {-2, 2}, {2, -2}, {-2, -2}};
	for (int i = 0; i < t.size(); ++i)
	{
		if (L.kindAt[i] != kNone || L.plot[i] || f.reserved[i])
			continue;
		for (const auto &d : kNearby)
		{
			const int n = t.at(tileX(t, i) + d[0], tileY(t, i) + d[1]);
			if (L.kindAt[n] == kNone || L.edgeAt[n] < 0)
				continue;
			// A third plate's land can lie this near a seam's end; it is not that seam's shore.
			const int e = L.edgeAt[n];
			if (g.edges[e].cells[0] != L.plateOf[i] && g.edges[e].cells[1] != L.plateOf[i])
				continue;
			beside[2 * e + (g.edges[e].cells[1] == L.plateOf[i])].push_back(i);
			break;
		}
	}
	int banks = 0;
	for (size_t e = 0; e < g.edges.size(); ++e)
		for (int side = 0; side < 2; ++side)
		{
			int type = -1, count = 0, patches = 1;
			switch (Kind(L.kindOfEdge[e]))
			{
			case kFjord:
				type = WHEAT, count = int(scaledCount(kFjordWheat, f.o.wheat)), patches = 2;
				break;
			case kGlacier:
				type = WOOD, count = int(scaledCount(kGlacierWood, f.o.wood)), patches = 2;
				break;
			case kLava:
				type = STONE, count = int(scaledCount(kLavaStone, f.o.stone));
				break;
			case kColumns: // on one side only, alternating from seam to seam
				type = STONE, count = side == int(e % 2) ? int(scaledCount(kColumnStone, f.o.stone)) : 0;
				break;
			default:
				break;
			}
			const std::vector<int> &shore = beside[2 * e + side];
			const int plate = g.edges[e].cells[side];
			for (int n = 0; n < patches && count > 0 && !shore.empty(); ++n)
			{
				// Two banks on one shore start in its two halves.
				const size_t half = shore.size() / size_t(patches);
				int from = shore[size_t(n) * half +
								 context.bounded("rift-country-shores", std::uint32_t(std::max<size_t>(1, half)))];
				// A home's own fjord has its first bank on the shore nearest the home.
				if (n == 0 && type == WHEAT)
					for (size_t k = 0; k < L.homePlate.size(); ++k)
						if (L.homePlate[k] == plate)
						{
							const auto toHome = [&](int i)
							{
								return t.dist2(tileX(t, i), tileY(t, i), int(L.homes[k].x), int(L.homes[k].y));
							};
							for (int i : shore)
								if (toHome(i) < toHome(from))
									from = i;
						}
				banks += plantPatchNear(f.map, t, {tileX(t, from), tileY(t, from), 4}, type, count, [&](int i)
				{
					return !L.plot[i] && !f.reserved[i] && f.free(i, plate, type);
				}) > 0;
			}
		}
	context.telemetry.measure("rift-country.seam-patches", banks);
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "rift-country layout";
	const RiftCountryOptions o(context.request);
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int teams = context.request.nbTeams;
	for (int k = 0; k < teams; ++k)
		game.addTeam();

	context.stage = "rift-country terrain";
	writeVertices(map, L.terrain);

	context.stage = "rift-country colonies";
	const auto homeMask = [&](int team)
	{
		std::vector<unsigned char> ground(size_t(t.size()), 0);
		for (int i = 0; i < t.size(); ++i)
			ground[i] = L.homeOf[i] == team && map.terrainPropertiesAt(size_t(i)).buildable;
		return ground;
	};
	const auto anchor = [&](int team)
	{
		const ShapePoint p = swarmPoint(L, team);
		return MapGeneratorPoint(int(std::lround(p.x)) - 2, int(std::lround(p.y)) - 2);
	};
	if (!settleColonies(game, context, "rift-country-starts", homeMask, anchor))
		return false;

	context.stage = "rift-country resources";
	const std::vector<unsigned char> reserved = swarmSurroundings(t, context);
	const Furnishing f{map, L, o, reserved};
	plantHomeKits(f, teams);
	furnishPlates(f, context);
	furnishSeams(f, context);
	seedAlgae(map, context, t, "rift-country-algae", o.algae, AlgaeBand::anyWater(kAlgaeSpacing));
	secureStartingCrops(game, context, t);
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	if (const std::string mismatch = designMismatch(L, game.map, "rift country"); !mismatch.empty())
		return mismatch;
	const GenerationMap &map = game.map;
	const Torus &t = L.t;
	for (int i = 0; i < t.size(); ++i)
		if (map.vertexTerrainAt(size_t(i)) != L.terrain[i])
			return "The rift country's terrain does not match its design.";
	// Every seam passes exactly what its kind promises, measured on the finished tiles.
	const auto walks = [&](int i) { return map.terrainPropertiesAt(size_t(i)).walkable; };
	const auto swims = [&](int i)
	{
		const auto &p = map.terrainPropertiesAt(size_t(i));
		return p.walkable || p.swimmable;
	};
	const auto flies = [&](int i) { return map.terrainPropertiesAt(size_t(i)).flyable; };
	std::vector<int> stamp(t.size(), 0);
	int mark = 0;
	for (int e = 0; e < int(L.g.edges.size()); ++e)
	{
		const Kind kind = Kind(L.kindOfEdge[e]);
		const std::string name =
			std::string("A ") + kKindNames[kind] + " seam (" + std::to_string(e) + ") ";
		// What a seam stops, it stops wherever it lies; what it lets across, it lets across
		// where it shows.
		const bool shown = L.shown[e];
		if (const bool walked = crosses(L, e, stamp, ++mark, walks); walked != walkable(kind))
		{
			if (walked)
				return name + "can be walked across.";
			if (shown)
				return name + "cannot be walked across.";
		}
		if (kind == kFjord && shown && !crosses(L, e, stamp, ++mark, swims))
			return name + "cannot be swum across.";
		if (const bool flown = crosses(L, e, stamp, ++mark, flies); flown != (kind != kFissure))
		{
			if (flown)
				return name + "can be flown across.";
			if (shown)
				return name + "cannot be flown across.";
		}
	}
	if (const std::string error =
			walkFromFirstColony(map, context.request.nbTeams, "the rift country", "").error;
		!error.empty())
		return error;
	// The colonies stay joined whatever grows: over ground that is walked and bears no crop.
	std::vector<unsigned char> bare(t.size());
	for (int i = 0; i < t.size(); ++i)
	{
		const auto &p = map.terrainPropertiesAt(size_t(i));
		bare[i] = p.walkable && !p.resourcesGrow;
	}
	std::vector<unsigned char> firstYard(t.size(), 0);
	if (L.yard[0] >= 0)
		firstYard[L.yard[0]] = 1;
	const std::vector<int> paved = stepsFrom(t, firstYard, bare);
	for (int k = 0; k < context.request.nbTeams; ++k)
	{
		if (L.yard[k] < 0)
			return "Colony " + std::to_string(k) + " has no yard.";
		if (paved[L.yard[k]] < 0)
			return "Colony " + std::to_string(k) + " is not joined to the first by tracks, ice and bridges.";
	}
	return startingAccessFailure(map, context.request.nbTeams,
								 {{MaterialId::Food, 24, "food"}, {MaterialId::Wood, 32, "wood"}});
}
} // namespace

RiftCountryOptions::RiftCountryOptions(const GenerationRequest &r)
	: plateSize(r.option("plate-size")), glacierWidth(r.option("glacier-width")),
	  homeSize(r.option("home-size")), wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition riftCountryDefinition()
{
	return {"rift-country",
			71,
			"Rift Country",
			1,
			false,
			{GeneratorControl{"plate-size", "Plate size", 48, 80, 16, 64, ControlGroup::Layout}
				 .withSearchRange(48, 80),
			 GeneratorControl{"glacier-width", "Glacier width", 8, 32, 2, 20, ControlGroup::Terrain}
				 .withSearchRange(14, 26),
			 GeneratorControl{"home-size", "Home size", 12, 22, 2, 18, ControlGroup::Layout}
				 .withSearchRange(14, 18),
			 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
			 GeneratorControl::percentage("wood-amount", "Wood amount"),
			 GeneratorControl::percentage("stone-amount", "Stone amount"),
			 GeneratorControl::percentage("algae-amount", "Algae amount"),
			 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
			generate,
			true,
			designFailure<design>,
			validateWorld,
			{"terrain:natural", "style:expansion", "style:siege", "water:moderate",
			 "land:connected", "access:chokepoints", "homes:walled", "center:none",
			 "fruit:contested", "vegetation:sparse", "economy:balanced", "layout:organic",
			 "feature:lakes", "feature:snow", "feature:volcanic", "feature:chasms", "feature:roads",
			 "feature:bridges"}};
}
