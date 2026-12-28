// SPDX-License-Identifier: GPL-3.0-or-later
#include "TwinShoresGenerator.h"
#include "GenerationContext.h"
#include "GenerationNumeric.h"
#include "GenerationWorld.h"
#include "Grid.h"
#include "Orbits.h"
#include "Pipeline.h"
#include "Sketch.h"
#include "TerrainType.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>
using namespace MapGeneration;

// Twin Shores (id "twin-shores"): long green islands lie side by side across the map, two colonies
// to an island, one at either end. A volcanic spine of obsidian and lava stands in the channel at the
// middle of the map, and the islands' inner shores bow away from it.
//
// WHY IT PLAYS WELL (docs/map-generators/game-rules-for-map-design.md, twin-shores.md).
// - Two wars in sequence. A colony's island-mate is a walk away over a broad front at mid-island;
//   every other rival is across water, which no unit crosses before a swimming pool has trained it.
//   The land war is on from the first minute and the sea war opens when a colony chooses to pay for it.
// - The middle is a barrier. Nothing walks over the spine, even after swimming to it: its obsidian
//   core runs from one end to the other and meets the sea at both, so its two flanks never join.
// - Stone pulls a colony to sea. A quarry never runs out, so scarcity is about frontage: every home
//   has an outcrop of three tiles, enough to open, and the broad faces are on the spine's flanks,
//   which every colony reaches by the same swim.
// - Home orchards. Each colony's three fruits stand on the cape behind it, on its own end of the
//   island, so the two inns of an island compete for each other's units across the front.
// - Lush, and still open. Woods and wheat fill the capes and the shores; the home, the walk to the
//   front and the front itself are kept as meadow. Growth needs water within fifteen tiles, so the
//   island's dry middle stays open however long the game runs.
//
// HOW IT IS BUILT. One cell is designed: half an island's length by one band, from the spine's line
// (b = 0) to the middle of the open channel (b = P), and from the island's middle (a = 0) to the
// middle of the sea at its end (a = A). Every vertex and tile of the map reads the cell at its own
// folded coordinates, so the map is that cell mirrored along and across the islands: an exact copy at
// every colony, deposits included, checked on the finished world with orbitMismatch. Noise is sampled
// in the cell, so the coast looks grown and is still the same coast at every home.
//
// Colonies come in pairs, so the count is 2, 4, 8 or 16 (two colonies share one of two islands and
// the other is left wild). The islands run along the side that gives the better-proportioned cell;
// a square map takes either way from the seed.
namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kNarrows = 0, kInlet = 1, kRidge = 2, kRandomDivide = 3;
const char *const kDivideNames[] = {"narrows", "inlet", "ridge"};
const char *const kPairs =
	"Twin Shores puts two colonies on each island: choose 2, 4, 8 or 16 colonies.";
const char *const kBroken = "Twin Shores cannot keep a colony's ground in one piece on this seed.";
const char *const kCrowded = "Too many colonies for this map; use a bigger map or fewer colonies.";

// The share of the map's tiles the ambient woods and wheat take at an amount of 100, and the
// stock each colony's kit holds whatever the amounts are.
constexpr double kWoodShare = 0.095, kWheatShare = 0.042;
constexpr int kKitWheat = 56, kKitWood = 48, kKitStone = 3;
constexpr int kAlgaeTiles = 25, kGroveTiles = 8, kFaceTiles = 3;
// Clear ground round the swarm.
constexpr double kSwarmClear = 7.0;
// A crop within this many steps of open water regrows (the growth probe reaches 15).
constexpr int kWateredSteps = 10;

int scaled(int base, int percent)
{
	return (base * percent + 50) / 100;
}

/// Ground a unit walks on, of the kinds this map draws.
bool walkingGround(int terrain)
{
	return terrain == GRASS || terrain == SAND || terrain == TRAIL || terrain == LOAM ||
		   terrain == VOLCANIC_ASH;
}

int reflect(int v, int n)
{
	if (v < 0)
		return -v;
	return v > n ? 2 * n - v : v;
}

/// Value noise over the cell: a lattice of draws blended with a smoothstep. A function of the
/// cell's own coordinates, so it is the same at every image of a tile.
struct CellNoise
{
	int columns, rows;
	double cell;
	std::vector<double> lattice;
	CellNoise(int width, int height, double cellSize, std::mt19937 &random)
		: columns(int(width / cellSize) + 2), rows(int(height / cellSize) + 2), cell(cellSize),
		  lattice(size_t(columns) * rows)
	{
		for (double &v : lattice)
			v = double(random() >> 8) / double(1 << 24);
	}
	double at(double x, double y) const
	{
		const double fx = std::clamp(x / cell, 0.0, columns - 1.001);
		const double fy = std::clamp(y / cell, 0.0, rows - 1.001);
		const int ix = int(fx), iy = int(fy);
		double tx = fx - ix, ty = fy - iy;
		tx = tx * tx * (3 - 2 * tx);
		ty = ty * ty * (3 - 2 * ty);
		const auto v = [&](int cx, int cy) { return lattice[size_t(cy) * columns + cx]; };
		return (v(ix, iy) * (1 - tx) + v(ix + 1, iy) * tx) * (1 - ty) +
			   (v(ix, iy + 1) * (1 - tx) + v(ix + 1, iy + 1) * tx) * ty;
	}
	/// In [-1, 1].
	double signedAt(double x, double y) const { return at(x, y) * 2 - 1; }
};

double segmentDistance(double px, double py, double ax, double ay, double bx, double by,
					   double *along = nullptr)
{
	const double dx = bx - ax, dy = by - ay;
	const double length2 = dx * dx + dy * dy;
	const double s =
		length2 > 0 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / length2, 0.0, 1.0) : 0.0;
	if (along)
		*along = s;
	return Numeric::hypot(px - (ax + s * dx), py - (ay + s * dy));
}

/// The frame: which way the islands run, the cell's size and every length of the design, all from
/// the request alone.
struct Frame
{
	int W = 0, H = 0;
	bool alongX = true;
	int LU = 0, LV = 0, bands = 0;
	int A = 0, P = 0;       // the cell, in tiles: half the map along, one band across
	double Lh = 0, Hh = 0;  // the island's half length and half breadth
	double bc = 0;          // its centre line
	double c0 = 0, c1 = 0;  // half the spine channel and half the open channel
	double SW = 0, SL = 0;  // the spine's half breadth and half length
	double cw = 0;          // water between the spine and an island
	double shelf = 0;       // the grass at the spine's foot
	double front = 0;       // the land front at mid-island
	double bIn0 = 0, bOut = 0; // the inner and outer coasts at mid-island
	int ha = 0, hb = 0;     // the home's swarm vertex
	std::string failure;
};

Frame frameFor(const GenerationRequest &r, const TwinShoresOptions &o)
{
	Frame f;
	f.W = 1 << r.wDec;
	f.H = 1 << r.hDec;
	const int teams = r.nbTeams;
	if (teams < 2 || teams > 16 || (teams & (teams - 1)) != 0)
	{
		f.failure = kPairs;
		return f;
	}
	f.bands = std::max(2, teams / 2);
	// The islands run along the side that gives the cell nearest a square (islands a little over
	// twice as long as broad); a tie goes to the longer islands, and on a square map to the seed.
	double best = -1;
	for (const bool alongX : {true, false})
	{
		const int LU = alongX ? f.W : f.H, LV = alongX ? f.H : f.W;
		const int A = LU / 2, P = LV / f.bands;
		if (A < 64 || P < 64)
			continue;
		const double skew = std::abs(std::log2(double(A) / P));
		const bool tie = best >= 0 && skew == best;
		const bool wins =
			best < 0 || skew < best ||
			(tie && (f.W == f.H
						 ? GenerationContext::choiceFromSeed(r.seed, "twin-shores/axis", {0, 1}) ==
							   (alongX ? 0 : 1)
						 : A > P));
		if (!wins)
			continue;
		best = skew;
		f.alongX = alongX;
		f.LU = LU;
		f.LV = LV;
		f.A = A;
		f.P = P;
	}
	if (best < 0)
	{
		f.failure = kCrowded;
		return f;
	}
	const double P = f.P;
	f.c0 = std::clamp(std::round(0.075 * P), 6.0, 16.0);
	f.c1 = std::clamp(std::round(0.095 * P), 7.0, 22.0);
	f.SW = std::clamp(std::round(0.11 * P), 8.0, 18.0);
	f.cw = std::clamp(std::round(0.09 * P), 7.0, 16.0);
	f.shelf = f.SW >= 10 ? 5 : 4;
	f.Lh = std::round(f.A * o.islandLength / 100.0);
	f.Hh = (P - f.c1 - f.c0) / 2;
	f.bc = (f.c0 + P - f.c1) / 2;
	f.SL = std::round(0.45 * f.Lh);
	f.bIn0 = f.SW + f.cw;
	f.bOut = P - f.c1;
	f.front = std::clamp(std::round(0.42 * 2 * f.Hh), 20.0, 70.0);
	// Island-mates stand about as far apart as the rivals across the water, however long the
	// island is: on a long island the homes keep to its middle and the capes behind them are wild.
	f.ha = int(std::round(std::max(24.0, std::min(0.46 * f.Lh, 0.44 * P))));
	f.hb = int(std::round(f.bc + 0.08 * f.Hh));
	return f;
}

struct Layout
{
	Torus t{1, 1};
	Frame f;
	int divide = kNarrows;
	Symmetry s;
	TerrainSketch terrain;         // every map vertex
	std::vector<signed char> plan; // every map tile's deposit, or -1
	int homeU = 0, homeV = 0;      // colony 0's swarm vertex on the map
	std::vector<int> islandOf;     // each colony's island
	// A tile on each flank of every spine: the walk from one must not reach the other.
	std::vector<std::pair<int, int>> flanks;
	bool fruit = false;
	std::string failure;
};

int resolvedDivide(const GenerationRequest &r, const TwinShoresOptions &o)
{
	return o.divide >= kNarrows && o.divide <= kRidge
			   ? o.divide
			   : GenerationContext::choiceFromSeed(r.seed, "twin-shores/divide",
												   {kNarrows, kInlet, kRidge});
}

/// The cell: vertices (A + 1) x (P + 1), tiles A x P.
struct Cell
{
	int A, P;
	std::vector<unsigned char> terrain;
	std::vector<signed char> plan;
	Cell(int a, int p)
		: A(a), P(p), terrain(size_t(a + 1) * (p + 1), WATER), plan(size_t(a) * p, -1)
	{
	}
	int vi(int a, int b) const { return reflect(b, P) * (A + 1) + reflect(a, A); }
	int ti(int a, int b) const { return b * A + a; }
	bool inside(int a, int b) const { return a >= 0 && b >= 0 && a < A && b < P; }
	bool pure(int a, int b, TerrainType type) const
	{
		return terrain[vi(a, b)] == type && terrain[vi(a + 1, b)] == type &&
			   terrain[vi(a, b + 1)] == type && terrain[vi(a + 1, b + 1)] == type;
	}
};

// The whole layout as a pure function of the request and the context's streams: validateWorld builds it
// again and checks the finished map against it.
Layout design(const GenerationRequest &request, GenerationContext &context)
{
	const TwinShoresOptions o(request);
	Layout L;
	L.f = frameFor(request, o);
	const Frame &f = L.f;
	if (!f.failure.empty())
	{
		L.failure = f.failure;
		return L;
	}
	L.t = {f.W, f.H};
	const Torus &t = L.t;
	const int A = f.A, P = f.P, teams = request.nbTeams;
	L.divide = resolvedDivide(request, o);
	Cell cell(A, P);

	// --- The coast. A rounded box bowed away from the spine, frayed by two scales of noise.
	const CellNoise broad(A + 1, P + 1, std::max(14.0, 0.19 * P), context.stream("twin-shores-coast"));
	const CellNoise fine(A + 1, P + 1, std::max(7.0, 0.075 * P), context.stream("twin-shores-coast"));
	const double fray = std::min(0.05 * f.Hh, std::min(f.c0, f.c1) - 3.5);
	const double bays = std::min(0.26 * f.Hh, 0.8 * f.c1);
	// Headlands: the open shore and the island's ends swell out into the channel and draw back,
	// never closer to the next island than a swimmer needs.
	const CellNoise swells(A + 1, P + 1, std::max(18.0, 0.3 * P), context.stream("twin-shores-headlands"));
	// At its most a swell reaches 1.4 times this far out, and the fray a little further.
	const double swell = std::max(
		0.0, std::min({0.16 * f.Hh, (f.c1 - 4 - fray) / 1.4, (A - f.Lh - 4 - fray) / 1.4}));
	const double radius = 0.6 * f.Hh;
	const double bulgeLength = f.SL + f.cw + 2;
	const auto innerCoast = [&](double a)
	{
		const double x = a / bulgeLength;
		return f.c0 + (f.bIn0 - f.c0) * (x < 1 ? std::sqrt(1 - x * x) : 0.0);
	};
	// Clear ground, scaled to the island: round the home (no ambient wood), along the walk to the
	// front, and round the orchard.
	const double homeMeadow = std::clamp(0.38 * f.Hh, 11.0, 20.0);
	const double laneHalf = std::clamp(0.12 * f.Hh, 4.0, 6.5);
	const double orchardGlade = std::clamp(0.2 * f.Hh, 7.0, 11.0);
	const double frontMeadow = std::clamp(0.09 * f.Lh, 5.0, 10.0);
	const double sign = context.bounded("twin-shores-home", 2) ? 1.0 : -1.0;
	// The cove: an inlet from the open shore to a round head beside the home.
	const double headA = f.ha + sign * 2, headB = f.hb + 15;
	const double mouthB = f.bOut + 6;
	const double mouthA = headA + sign * 0.35 * std::max(0.0, mouthB - headB);
	const double headRadius = 5.5;
	// Algae just outside the cove's mouth.
	const double algaeA = headA + (mouthA - headA) * 0.85, algaeB = headB + (mouthB - headB) * 0.85;
	const double frontTop = f.bIn0 + f.front; // the front ends here; the divide lies beyond
	const double bayHalf = std::min(std::clamp(0.22 * f.Lh, 12.0, 40.0), 0.45 * f.ha);
	std::vector<unsigned char> island(cell.terrain.size(), 0);
	for (int b = 0; b <= P; ++b)
		for (int a = 0; a <= A; ++a)
		{
			// Fine noise frays the shore both ways; broad noise only ever takes land away, so
			// the coast is bays between headlands and the channels keep their least width.
			const double bite = broad.at(a, b);
			// The swell fades out towards the spine's side, whose channel the spine already fills.
			const double outer = std::clamp((b - f.bc) / (0.6 * f.Hh) + 0.5, 0.0, 1.0);
			const double n = fray * fine.signedAt(a, b) - bays * bite * bite +
							 swell * std::max(outer, std::clamp((a - f.Lh + radius) / radius, 0.0, 1.0)) *
								 (2 * swells.at(a, b) - 0.6);
			const double qx = a - (f.Lh - radius), qy = std::abs(b - f.bc) - (f.Hh - radius);
			const double sd = Numeric::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) +
							  std::min(std::max(qx, qy), 0.0) - radius;
			bool land = sd < n && b > innerCoast(a) + 0.5 * fray * fine.signedAt(a, b);
			if (land && L.divide == kNarrows)
			{
				const double da = a / bayHalf, db = (f.bOut + 2 - b) / (f.bOut + 2 - frontTop);
				land = da * da + db * db > 1 + 0.12 * fine.signedAt(a, b);
			}
			if (land && L.divide == kInlet && b > frontTop)
			{
				// An estuary: narrow at its head, flaring where it meets the sea.
				const double up = (b - frontTop) / std::max(1.0, f.bOut - frontTop);
				const double flare = std::clamp((up - 0.7) / 0.3, 0.0, 1.0);
				const double half =
					4.5 + 2.5 * up + 8 * flare * flare + 1.5 * fine.signedAt(a + A, b);
				land = segmentDistance(a, b, 0, frontTop + 5, 0, P) > half;
			}
			if (land)
			{
				double along = 0;
				const double d = segmentDistance(a, b, headA, headB, mouthA, mouthB, &along);
				if (d < 3.8 + 2.7 * along || Numeric::hypot(a - headA, b - headB) < headRadius)
					land = false;
			}
			if (land)
			{
				cell.terrain[cell.vi(a, b)] = GRASS;
				island[cell.vi(a, b)] = 1;
			}
		}
	// Only the ground the home stands on is the island: a bay can cut an islet off, and it sinks.
	{
		std::vector<unsigned char> kept(island.size(), 0);
		std::vector<int> frontier;
		if (island[cell.vi(f.ha, f.hb)])
		{
			kept[cell.vi(f.ha, f.hb)] = 1;
			frontier.push_back(cell.vi(f.ha, f.hb));
		}
		for (size_t head = 0; head < frontier.size(); ++head)
		{
			const int a = frontier[head] % (A + 1), b = frontier[head] / (A + 1);
			for (const auto &step : kCardinalSteps)
			{
				const int na = a + step[0], nb = b + step[1];
				if (na < 0 || nb < 0 || na > A || nb > P)
					continue;
				const int next = cell.vi(na, nb);
				if (island[next] && !kept[next])
				{
					kept[next] = 1;
					frontier.push_back(next);
				}
			}
		}
		for (size_t i = 0; i < island.size(); ++i)
			if (island[i] && !kept[i])
			{
				island[i] = 0;
				cell.terrain[i] = WATER;
			}
	}
	// A ridge across the island's middle, from the open shore to the front.
	if (L.divide == kRidge)
		for (int b = int(std::ceil(frontTop)); b <= P; ++b)
			for (int a = 0; a <= 5; ++a)
				if (island[cell.vi(a, b)] && a <= 3.2 + 1.8 * fine.signedAt(a + A, b))
					cell.terrain[cell.vi(a, b)] = RIDGE_ROCK;
	// --- The country on the islands. Everything below is drawn in the cell, so every colony has
	// the same of it.
	const double cape = f.Lh - f.ha; // the island behind a home
	const double orchardA = f.ha + std::min(std::max(homeMeadow - 1, 17.0), f.Lh - f.ha - 9), orchardB = f.hb - 2;
	// Steps from the sea for land vertices (the tarn below does not count as sea).
	const auto stepsFromSea = [&]
	{
		std::vector<int> steps(cell.terrain.size(), -1);
		std::vector<int> frontier;
		for (int b = 0; b <= P; ++b)
			for (int a = 0; a <= A; ++a)
				if (cell.terrain[cell.vi(a, b)] == WATER)
				{
					steps[cell.vi(a, b)] = 0;
					frontier.push_back(cell.vi(a, b));
				}
		for (size_t head = 0; head < frontier.size(); ++head)
		{
			const int a = frontier[head] % (A + 1), b = frontier[head] / (A + 1);
			if (steps[frontier[head]] >= 12)
				continue;
			for (int db = -1; db <= 1; ++db)
				for (int da = -1; da <= 1; ++da)
				{
					const int na = a + da, nb = b + db;
					if (na < 0 || nb < 0 || na > A || nb > P || steps[cell.vi(na, nb)] >= 0)
						continue;
					steps[cell.vi(na, nb)] = steps[frontier[head]] + 1;
					frontier.push_back(cell.vi(na, nb));
				}
		}
		return steps;
	};
	const std::vector<int> fromSea = stepsFromSea();
	const auto seaSteps = [&](int a, int b)
	{
		const int steps = fromSea[cell.vi(a, b)];
		return steps < 0 ? 99 : steps;
	};
	const auto coveDistance = [&](double a, double b)
	{ return segmentDistance(a, b, headA, headB, mouthA, mouthB); };

	// The tarn: a small lake in the cape behind each home, ringed with loam. It waters the island's
	// interior, which the sea is too far from, and its meadow is the cape's farmland.
	const bool hasTarn = cape >= 34 && f.Hh >= 20;
	const double tarnAlong = 0.6 + 0.012 * context.bounded("twin-shores-tarn", 11);
	const double tarnA = f.ha + tarnAlong * cape, tarnB = f.bc - 0.28 * f.Hh;
	const double tarnRadius = std::clamp(0.14 * f.Hh, 3.5, 7.5), tarnMeadow = tarnRadius + 4.5;
	const double beckPhase = 0.6 * context.bounded("twin-shores-beck", 10);
	// The beck: the tarn's outflow, a meandering stream down to the shore that faces the spine.
	// It is water two or three corners wide: a walker goes round by the tarn's far side.
	const auto beckDistance = [&](double a, double b)
	{
		if (!hasTarn || b >= tarnB)
			return 1e9;
		const double down = tarnB - b;
		return std::abs(a - (tarnA + std::min(1.0, down / 6) * (4.0 * std::sin(down / 4.2 + beckPhase) +
																2.0 * broad.signedAt(tarnA, b))));
	};
	const auto tarnDistance = [&](double a, double b)
	{ return hasTarn ? Numeric::hypot(a - tarnA, 1.25 * (b - tarnB)) : 1e9; };
	if (hasTarn)
		for (int b = 0; b <= P; ++b)
			for (int a = 0; a <= A; ++a)
			{
				if (!island[cell.vi(a, b)])
					continue;
				if (beckDistance(a, b) <= 1.6)
				{
					cell.terrain[cell.vi(a, b)] = WATER;
					continue;
				}
				if (seaSteps(a, b) < 5)
					continue;
				const double d = tarnDistance(a, b) + 1.8 * fine.signedAt(a + A, b + P);
				if (d < tarnRadius)
					cell.terrain[cell.vi(a, b)] = WATER;
				else if (d < tarnMeadow)
					cell.terrain[cell.vi(a, b)] = LOAM;
			}

	// The tracks: a trail from each home to the front, meeting the island-mate's at mid-island, and
	// one out to the tarn and the cape's end. Nothing grows on a trail, so however far the woods
	// spread in a long game the two colonies of an island keep a road to each other.
	const double roadB = f.bIn0 + f.front / 2;
	const double wander = std::min(3.5, laneHalf - 2.5);
	const auto trackDistance = [&](double a, double b)
	{
		const double wa = a, wb = b + wander * broad.signedAt(a + A, b);
		double d = segmentDistance(wa, wb, f.ha, f.hb, 0, roadB);
		if (hasTarn)
		{
			const double bankA = tarnA - tarnMeadow + 1, endA = f.Lh - 0.5 * radius;
			d = std::min(d, segmentDistance(wa, wb, f.ha, f.hb, bankA, tarnB + 4));
			d = std::min(d, segmentDistance(wa, wb, bankA, tarnB + 4, tarnA, tarnB + tarnMeadow + 2));
			d = std::min(d, segmentDistance(wa, wb, tarnA, tarnB + tarnMeadow + 2, endA, f.bc));
		}
		return d;
	};
	for (int b = 0; b <= P; ++b)
		for (int a = 0; a <= A; ++a)
			if (cell.terrain[cell.vi(a, b)] == GRASS && island[cell.vi(a, b)] &&
				Numeric::hypot(a - f.ha, b - f.hb) >= 9 && seaSteps(a, b) >= 2 && trackDistance(a, b) < 1.6)
				cell.terrain[cell.vi(a, b)] = TRAIL;

	// Crags: knots of bare rock that break the capes and the country between home and front into
	// rooms. They hold no stone.
	const CellNoise crags(A + 1, P + 1, std::max(7.0, 0.065 * P), context.stream("twin-shores-crags"));
	const double homeClear = std::clamp(0.38 * f.Hh, 11.0, 20.0) + 4;
	for (int b = 0; b <= P; ++b)
		for (int a = 0; a <= A; ++a)
			if (cell.terrain[cell.vi(a, b)] == GRASS && island[cell.vi(a, b)] && seaSteps(a, b) >= 6 &&
				0.65 * crags.at(a, b) + 0.35 * fine.at(a + 0.5 * A, b + 0.5 * P) > 0.72 && beckDistance(a, b) >= 5 &&
				Numeric::hypot(a - f.ha, b - f.hb) >= homeClear &&
				trackDistance(a, b) >= laneHalf + 3 && coveDistance(a, b) >= 10 &&
				tarnDistance(a, b) >= tarnMeadow + 4 && a >= 8 &&
				Numeric::hypot(a - orchardA, b - orchardB) >= orchardGlade + 4)
				cell.terrain[cell.vi(a, b)] = RIDGE_ROCK;

	// Cliffs: the open shore and the cape's end stand as headlands of cliff between beaches. A
	// swimmer lands on a beach; the cove, the divide and the shore facing the spine are never cliff.
	const CellNoise headlands(A + 1, P + 1, std::max(12.0, 0.12 * P), context.stream("twin-shores-cliffs"));
	const double divideClear = (L.divide == kRidge ? 9.0 : bayHalf + 6);
	for (int b = 0; b <= P; ++b)
		for (int a = 0; a <= A; ++a)
			if (cell.terrain[cell.vi(a, b)] == GRASS && island[cell.vi(a, b)] && seaSteps(a, b) <= 2 &&
				headlands.at(a, b) > 0.5 && (b > f.bc + 0.3 * f.Hh || a > f.Lh - 0.7 * radius) &&
				a >= divideClear && coveDistance(a, b) >= 12 && trackDistance(a, b) >= 6)
				cell.terrain[cell.vi(a, b)] = CLIFFS;

	// Ash: the shore that faces the spine lies under its fall. Ash is bare, buildable ground where
	// nothing grows, so the landings opposite the spine and the front beside them stay open.
	for (int b = 0; b <= P; ++b)
		for (int a = 0; a <= A; ++a)
			if (cell.terrain[cell.vi(a, b)] == GRASS && island[cell.vi(a, b)] && a < f.SL &&
				b < f.bc - 0.35 * f.Hh &&
				seaSteps(a, b) <= 4.5 + 1.5 * fine.signedAt(a + A, b + P) - 3.0 * a / f.SL)
				cell.terrain[cell.vi(a, b)] = VOLCANIC_ASH;

	// An islet where four islands' channels cross: a stepping stone for swimmers, with a grove.
	const double isletRadius = std::min({f.c1, A - f.Lh, 11.0}) - 3.5;
	if (isletRadius >= 3.5)
		for (int b = 0; b <= P; ++b)
			for (int a = 0; a <= A; ++a)
			{
				if (cell.terrain[cell.vi(a, b)] != WATER ||
					Numeric::hypot(a - A, b - P) >= isletRadius + 0.8 * fine.signedAt(a, b + P))
					continue;
				// Never within a swimmer's channel of an island.
				bool clear = true;
				for (int db = -5; db <= 5 && clear; ++db)
					for (int da = -5; da <= 5 && clear; ++da)
						clear = !island[cell.vi(a + da, b + db)];
				if (clear)
					cell.terrain[cell.vi(a, b)] = GRASS;
			}

	// The beach: grass beside water. Cliff, loam and ash meet the water as they are.
	{
		const std::vector<unsigned char> drawn = cell.terrain;
		for (int b = 0; b <= P; ++b)
			for (int a = 0; a <= A; ++a)
			{
				if (drawn[cell.vi(a, b)] != GRASS && drawn[cell.vi(a, b)] != TRAIL)
					continue;
				bool shore = false;
				for (int db = -1; db <= 1 && !shore; ++db)
					for (int da = -1; da <= 1 && !shore; ++da)
						shore = drawn[cell.vi(a + da, b + db)] == WATER;
				if (shore)
					cell.terrain[cell.vi(a, b)] = SAND;
			}
	}

	// --- The spine: a lens of obsidian with a grass shelf at its foot on either flank, vents of
	// lava along its crest, and bare rock into the sea at both ends so the flanks never join.
	const CellNoise vents(A + 1, 2, std::max(9.0, 0.2 * f.SL), context.stream("twin-shores-spine"));
	const double capLength = std::max(6.0, 0.18 * f.SL);
	for (int b = 0; b <= P; ++b)
		for (int a = 0; a <= A && a < f.SL; ++a)
		{
			const double x = a / f.SL;
			const double half = f.SW * std::pow(1 - x * x, 0.55) + 1.2 * fine.signedAt(a, b + P);
			if (b >= half)
				continue;
			const double core = half - f.shelf;
			const bool rock = b < std::max(core, 3.0) || a > f.SL - capLength;
			// A narrow spine keeps a thin crest of lava; a broad one has vents that swell and close.
			const bool broad = core >= 5.5;
			const bool vent = rock && a < f.SL - capLength - 3 &&
							  (broad ? b <= 1.2 + 4.5 * (vents.at(a, 0) - 0.4) && b <= core - 3
									 : core >= 2.2 && b <= 0.6 && vents.at(a, 0) > 0.3);
			cell.terrain[cell.vi(a, b)] = vent ? LAVA : rock ? OBSIDIAN_RIDGE : GRASS;
		}
	{
		const std::vector<unsigned char> drawn = cell.terrain;
		for (int b = 0; b <= P; ++b)
			for (int a = 0; a <= A; ++a)
			{
				if (drawn[cell.vi(a, b)] != LAVA)
					continue;
				bool rim = false;
				for (int db = -1; db <= 1 && !rim; ++db)
					for (int da = -1; da <= 1 && !rim; ++da)
						rim = drawn[cell.vi(a + da, b + db)] != LAVA;
				if (rim)
					cell.terrain[cell.vi(a, b)] = EMBER_FIELD;
			}
	}

	// Skerries: the spine runs on under the sea as a broken line of rocks beyond both its ends.
	{
		const CellNoise skerries(A + 1, 2, 5.0, context.stream("twin-shores-skerries"));
		for (int a = int(f.SL) + 4; a <= A && a < f.SL + 0.5 * (f.Lh - f.SL); ++a)
			if (skerries.at(a, 0) > 0.62)
				for (int b = 0; b <= 1; ++b)
					if (cell.terrain[cell.vi(a, b)] == WATER)
						cell.terrain[cell.vi(a, b)] = OBSIDIAN_RIDGE;
	}
	// The deep: the middle of every channel, well off the shores. It swims slower and grows no
	// algae, and it shows where the sea is widest.
	{
		const std::vector<unsigned char> drawn = cell.terrain;
		const int reach = 8;
		for (int b = 0; b <= P; ++b)
			for (int a = 0; a <= A; ++a)
			{
				if (drawn[cell.vi(a, b)] != WATER)
					continue;
				const double least = 5.5 + 1.3 * fine.signedAt(a, b);
				bool deep = true;
				for (int db = -reach; db <= reach && deep; ++db)
					for (int da = -reach; da <= reach && deep; ++da)
						if (da * da + db * db < least * least && drawn[cell.vi(a + da, b + db)] != WATER)
							deep = false;
				if (deep)
					cell.terrain[cell.vi(a, b)] = DEEP_WATER;
			}
	}

	// --- Deposits, on the cell's tiles.
	const auto grass = [&](int a, int b) { return cell.inside(a, b) && cell.pure(a, b, GRASS); };
	const auto freeGrass = [&](int a, int b) { return grass(a, b) && cell.plan[cell.ti(a, b)] < 0; };
	const auto fromHome = [&](int a, int b) { return Numeric::hypot(a + 0.5 - f.ha, b + 0.5 - f.hb); };
	const auto onIsland = [&](int a, int b) { return b > f.SW + 3; };
	// The nearest `count` free grass tiles to a point that `allowed` accepts take `type`.
	const auto plantNearest = [&](double pa, double pb, int count, int type, double reach,
								  const auto &allowed)
	{
		std::vector<std::pair<double, int>> ranked;
		for (int b = std::max(0, int(pb - reach)); b < std::min(P, int(pb + reach) + 1); ++b)
			for (int a = std::max(0, int(pa - reach)); a < std::min(A, int(pa + reach) + 1); ++a)
				if (freeGrass(a, b) && allowed(a, b))
					ranked.push_back({Numeric::hypot(a + 0.5 - pa, b + 0.5 - pb), cell.ti(a, b)});
		std::stable_sort(ranked.begin(), ranked.end());
		const int placed = std::min(count, int(ranked.size()));
		for (int k = 0; k < placed; ++k)
			cell.plan[ranked[size_t(k)].second] = static_cast<signed char>(type);
		return placed;
	};
	const auto offSwarm = [&](int a, int b) { return fromHome(a, b) >= kSwarmClear; };
	// The kit: wheat on one side of the cove's head, a grove on the other, an outcrop inland.
	const int kitWheat = plantNearest(headA - sign * 9, headB - 3, kKitWheat, WHEAT, 16, offSwarm);
	const int kitWood = plantNearest(headA + sign * 10, headB - 2, kKitWood, WOOD, 16, offSwarm);
	const int kitStone =
		plantNearest(f.ha - sign * 8, f.hb - 9, kKitStone, STONE, 6,
					 [&](int a, int b) { return fromHome(a, b) >= kSwarmClear + 1; });
	// The orchard, on the cape behind the home: a grove of each fruit round one point.
	const double orchardTurn = context.bounded("twin-shores-orchard", 360) * kPi / 180;
	const int groveTiles = scaled(kGroveTiles, o.fruit);
	int fruitTiles = 0;
	for (int k = 0; k < 3 && groveTiles > 0; ++k)
	{
		const double angle = orchardTurn + k * 2 * kPi / 3;
		fruitTiles += plantNearest(orchardA + 5.5 * std::cos(angle), orchardB + 5.5 * std::sin(angle),
								   groveTiles, CHERRY + k, 2.6,
								   [&](int a, int b) { return fromHome(a, b) >= kSwarmClear + 4; });
	}
	L.fruit = groveTiles > 0;
	// Quarry faces on the spine's shelf, against the foot of the rock.
	const int faceTiles = scaled(kFaceTiles, o.stone);
	const double faceShift = context.bounded("twin-shores-spine-faces", 5) - 2.0;
	int spineStone = 0;
	for (const double at : {0.22, 0.58})
		for (int k = 0; k < faceTiles; ++k)
		{
			const int a = int(at * f.SL + faceShift) + k;
			for (int b = 0; b < int(f.SW) + 3; ++b)
				if (freeGrass(a, b))
				{
					cell.plan[cell.ti(a, b)] = STONE;
					++spineStone;
					break;
				}
		}
	// Steps from open water, for watered ground and for algae offshore.
	std::vector<int> fromWater(size_t(A) * P, -1), fromLand(size_t(A) * P, -1);
	const auto spread = [&](std::vector<int> &steps, const auto &source, int limit)
	{
		std::vector<int> frontier;
		for (int b = 0; b < P; ++b)
			for (int a = 0; a < A; ++a)
				if (source(a, b))
				{
					steps[size_t(cell.ti(a, b))] = 0;
					frontier.push_back(cell.ti(a, b));
				}
		for (size_t head = 0; head < frontier.size(); ++head)
		{
			const int i = frontier[head], a = i % A, b = i / A;
			if (steps[size_t(i)] >= limit)
				continue;
			for (int db = -1; db <= 1; ++db)
				for (int da = -1; da <= 1; ++da)
					if (cell.inside(a + da, b + db) && steps[size_t(cell.ti(a + da, b + db))] < 0)
					{
						steps[size_t(cell.ti(a + da, b + db))] = steps[size_t(i)] + 1;
						frontier.push_back(cell.ti(a + da, b + db));
					}
		}
	};
	const auto wet = [&](int a, int b)
	{
		for (int corner = 0; corner < 4; ++corner)
		{
			const unsigned char terrain = cell.terrain[cell.vi(a + (corner & 1), b + (corner >> 1))];
			if (terrain != WATER && terrain != DEEP_WATER)
				return false;
		}
		return true;
	};
	spread(fromWater, wet, kWateredSteps + 1);
	spread(fromLand, [&](int a, int b) { return !wet(a, b); }, 4);
	// The tracks and the orchard, kept as meadow.
	const auto onLane = [&](int a, int b)
	{
		return trackDistance(a + 0.5, b + 0.5) < laneHalf ||
			   Numeric::hypot(a + 0.5 - orchardA, b + 0.5 - orchardB) < orchardGlade;
	};
	const auto nearPrize = [&](int a, int b)
	{
		for (int db = -2; db <= 2; ++db)
			for (int da = -2; da <= 2; ++da)
				if (cell.inside(a + da, b + db) && cell.plan[cell.ti(a + da, b + db)] >= STONE)
					return true;
		return false;
	};
	// The highest `count` of the tiles `eligible` allows, by `score`, take `type`: cover in patches.
	const auto plantCover = [&](int count, int type, const auto &eligible, const auto &score)
	{
		std::vector<std::pair<double, int>> ranked;
		for (int b = 0; b < P; ++b)
			for (int a = 0; a < A; ++a)
				if (freeGrass(a, b) && onIsland(a, b) && eligible(a, b))
					ranked.push_back({-score(a, b), cell.ti(a, b)});
		std::stable_sort(ranked.begin(), ranked.end());
		const int placed = std::min(count, int(ranked.size()));
		for (int k = 0; k < placed; ++k)
			cell.plan[ranked[size_t(k)].second] = static_cast<signed char>(type);
		return placed;
	};
	const CellNoise fields(A, P, std::max(10.0, 0.11 * P), context.stream("twin-shores-fields"));
	const CellNoise woods(A, P, std::max(9.0, 0.085 * P), context.stream("twin-shores-woods"));
	const CellNoise thickets(A, P, std::max(5.0, 0.04 * P), context.stream("twin-shores-woods"));
	const CellNoise sprigs(A, P, 3.0, context.stream("twin-shores-sprigs"));
	const int cellTiles = A * P;
	const int ambientWheat = plantCover(
		scaled(int(kWheatShare * cellTiles), o.wheat), WHEAT,
		[&](int a, int b)
		{
			const int wet = fromWater[size_t(cell.ti(a, b))];
			return a >= frontMeadow && wet >= 0 && wet <= kWateredSteps && fromHome(a, b) >= 13 && !onLane(a, b) &&
				   !nearPrize(a, b);
		},
		[&](int a, int b) { return fields.at(a, b); });
	const int ambientWood = plantCover(
		scaled(int(kWoodShare * cellTiles), o.wood), WOOD,
		[&](int a, int b)
		{ return a >= frontMeadow && fromHome(a, b) >= homeMeadow && !onLane(a, b) && !nearPrize(a, b); },
		[&](int a, int b)
		{ return 0.5 * woods.at(a, b) + 0.3 * thickets.at(a, b) + 0.2 * sprigs.at(a, b); });
	// The tarn's meadow is farmland: about half of its loam is under wheat at an amount of 100.
	int meadowWheat = 0;
	for (int b = 0; b < P; ++b)
		for (int a = 0; a < A; ++a)
			if (cell.plan[cell.ti(a, b)] < 0 && cell.pure(a, b, LOAM) &&
				thickets.at(a, b) * 200 < o.wheat)
			{
				cell.plan[cell.ti(a, b)] = WHEAT;
				++meadowWheat;
			}
	// Algae off the cove's mouth, in water with water all round it.
	int algae = 0;
	{
		std::vector<std::pair<double, int>> ranked;
		for (int b = 0; b < P; ++b)
			for (int a = 0; a < A; ++a)
				if (fromLand[size_t(cell.ti(a, b))] < 0 || fromLand[size_t(cell.ti(a, b))] >= 2)
					if (cell.pure(a, b, WATER))
						ranked.push_back(
							{Numeric::hypot(a + 0.5 - algaeA, b + 0.5 - algaeB), cell.ti(a, b)});
		std::stable_sort(ranked.begin(), ranked.end());
		algae = std::min(scaled(kAlgaeTiles, o.algae), int(ranked.size()));
		for (int k = 0; k < algae; ++k)
			cell.plan[ranked[size_t(k)].second] = ALGA;
	}

	// --- What the cell has to hold for the map to play: the home's ground, its kit, the front.
	bool homeFits = f.ha - 8 >= 0 && f.ha + 8 < A && f.hb - 8 >= 0 && f.hb + 8 < P;
	for (int b = f.hb - 6; homeFits && b < f.hb + 6; ++b)
		for (int a = f.ha - 6; homeFits && a < f.ha + 6; ++a)
			homeFits = freeGrass(a, b);
	int sites = 0, frontTiles = 0;
	for (int b = std::max(0, f.hb - 20); homeFits && b < std::min(P - 3, f.hb + 20); ++b)
		for (int a = std::max(0, f.ha - 20); a < std::min(A - 3, f.ha + 20); ++a)
		{
			bool open = true;
			for (int db = 0; db < 4 && open; ++db)
				for (int da = 0; da < 4 && open; ++da)
					open = freeGrass(a + da, b + db);
			sites += open;
		}
	// The front is what an army walks over: meadow and the road's sand, free of deposits.
	const auto walkable = [&](int a, int b)
	{
		if (!cell.inside(a, b) || cell.plan[cell.ti(a, b)] >= 0)
			return false;
		for (int corner = 0; corner < 4; ++corner)
		{
			const unsigned char terrain = cell.terrain[cell.vi(a + (corner & 1), b + (corner >> 1))];
			if (!walkingGround(terrain))
				return false;
		}
		return true;
	};
	for (int b = 0; b < P; ++b)
		frontTiles += walkable(0, b);
	if (!homeFits || sites < 40 || frontTiles < 12 || kitWheat < kKitWheat / 2 ||
		kitWood < kKitWood / 2 || kitStone < kKitStone)
	{
		L.failure = kCrowded;
		return L;
	}
	// The home's own walk, over open land in the cell: it has to come to the front, to every
	// deposit of its kit and to each fruit of its orchard. A bay or a wood in the way fails the seed.
	{
		const auto open = [&](int a, int b)
		{
			if (!cell.inside(a, b) || cell.plan[cell.ti(a, b)] >= 0)
				return false;
			for (int db = 0; db < 2; ++db)
				for (int da = 0; da < 2; ++da)
				{
					const int corner = cell.terrain[cell.vi(a + da, b + db)];
					if (!walkingGround(corner))
						return false;
				}
			return true;
		};
		std::vector<unsigned char> reached(size_t(cellTiles), 0);
		std::vector<int> frontier{cell.ti(f.ha, f.hb)};
		reached[size_t(frontier[0])] = 1;
		bool front = false;
		unsigned found = 0;
		for (size_t head = 0; head < frontier.size(); ++head)
		{
			const int a = frontier[head] % A, b = frontier[head] / A;
			front = front || a == 0;
			for (int db = -1; db <= 1; ++db)
				for (int da = -1; da <= 1; ++da)
				{
					if (!cell.inside(a + da, b + db))
						continue;
					const int next = cell.ti(a + da, b + db);
					if (cell.plan[size_t(next)] >= 0)
						found |= 1u << cell.plan[size_t(next)];
					else if (open(a + da, b + db) && !reached[size_t(next)])
					{
						reached[size_t(next)] = 1;
						frontier.push_back(next);
					}
				}
		}
		unsigned wanted = 1u << WHEAT | 1u << WOOD | 1u << STONE;
		if (L.fruit)
			wanted |= 1u << CHERRY | 1u << ORANGE | 1u << PRUNE;
		if (!front || (found & wanted) != wanted)
		{
			L.failure = kBroken;
			return L;
		}
	}

	// --- The cell onto the map, and the group that carries colony 0 onto the others.
	const int originU = int(context.bounded("twin-shores-origin", std::uint32_t(f.LU)));
	const int originV = int(context.bounded("twin-shores-origin", std::uint32_t(f.LV)));
	const auto fold = [](int d, int period, int half, bool tile)
	{
		d %= period;
		if (d < 0)
			d += period;
		return tile ? (d < half ? d : period - 1 - d) : (d <= half ? d : period - d);
	};
	L.terrain.assign(size_t(t.size()), WATER);
	L.plan.assign(size_t(t.size()), -1);
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
		{
			const int u = (f.alongX ? x : y) - originU, v = (f.alongX ? y : x) - originV;
			L.terrain[size_t(y) * t.w + x] =
				cell.terrain[cell.vi(fold(u, f.LU, A, false), fold(v, 2 * P, P, false))];
			L.plan[size_t(y) * t.w + x] =
				cell.plan[cell.ti(fold(u, f.LU, A, true), fold(v, 2 * P, P, true))];
		}
	const auto mapTile = [&](int u, int v)
	{ return f.alongX ? t.at(u + originU, v + originV) : t.at(v + originV, u + originU); };
	L.s.width = t.w;
	L.s.height = t.h;
	const int mirrors = teams >= 4 ? 2 : 1;
	for (int slide = 0; slide < std::max(1, teams / 4); ++slide)
		for (int across = 0; across < mirrors; ++across)
			for (int along = 0; along < 2; ++along)
			{
				// In the frame: u -> 2 * originU - u and v -> 2 * originV - v, then v + 2P * slide.
				const int mu = along ? -1 : 1, mv = across ? -1 : 1;
				const int tu = along ? 2 * originU - f.LU : 0;
				const int tv = (across ? 2 * originV - f.LV : 0) + 2 * P * slide;
				L.s.elements.push_back(f.alongX ? Isometry{mu, 0, 0, mv, tu, tv}
												: Isometry{mv, 0, 0, mu, tv, tu});
			}
	// Which colonies share an island changes from map to map.
	context.shuffle(L.s.elements.begin() + 1, L.s.elements.end(), "twin-shores-deal");
	const int homeTile = mapTile(f.ha, f.hb);
	L.homeU = homeTile % t.w;
	L.homeV = homeTile / t.w;
	for (int k = 0; k < teams; ++k)
	{
		const int image = L.s.tile(k, L.homeU, L.homeV);
		const int v = f.alongX ? image / t.w : image % t.w;
		int across = (v - originV) % f.LV;
		if (across < 0)
			across += f.LV;
		L.islandOf.push_back(across / P);
	}
	for (int spine = 0; spine < f.bands / 2; ++spine)
		for (int b = 0; b < int(f.SW) + 3; ++b)
			if (grass(0, b))
			{
				L.flanks.push_back(
					{mapTile(0, b + 2 * P * spine), mapTile(0, -1 - b + 2 * P * spine)});
				break;
			}
	if (int(L.flanks.size()) != f.bands / 2)
	{
		L.failure = kCrowded;
		return L;
	}

	auto &telemetry = context.telemetry;
	telemetry.choice("twin-shores.divide", kDivideNames[L.divide]);
	telemetry.choice("twin-shores.islands.axis", f.alongX ? "east-west" : "north-south");
	telemetry.measure("twin-shores.islands.count", f.bands);
	telemetry.measure("twin-shores.islands.half-length", f.Lh);
	telemetry.measure("twin-shores.islands.half-breadth", f.Hh);
	telemetry.measure("twin-shores.front.width", f.front);
	telemetry.measure("twin-shores.front.open-tiles", frontTiles);
	telemetry.measure("twin-shores.mates.apart", 2 * f.ha);
	telemetry.measure("twin-shores.home.build-sites", sites);
	telemetry.measure("twin-shores.kit.wheat", kitWheat);
	telemetry.measure("twin-shores.kit.wood", kitWood);
	telemetry.measure("twin-shores.kit.stone", kitStone);
	telemetry.measure("twin-shores.cell.wheat", ambientWheat);
	telemetry.measure("twin-shores.cell.meadow-wheat", meadowWheat);
	telemetry.measure("twin-shores.cell.wood", ambientWood);
	telemetry.measure("twin-shores.cell.fruit", fruitTiles);
	telemetry.measure("twin-shores.cell.spine-stone", spineStone);
	telemetry.measure("twin-shores.cell.algae", algae);
	return L;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "twin-shores layout";
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	GenerationMap &map = game.map;
	const Torus &t = L.t;
	for (int k = 0; k < context.request.nbTeams; ++k)
		game.addTeam();

	context.stage = "twin-shores terrain";
	writeVertices(map, L.terrain);

	if (!placeOrbitSettlements(game, context, L.s, L.homeU, L.homeV))
		return false;

	context.stage = "twin-shores resources";
	for (int y = 0; y < t.h; ++y)
		for (int x = 0; x < t.w; ++x)
			if (L.plan[size_t(y) * t.w + x] >= 0)
				map.setResourceByIndex(x, y, L.plan[size_t(y) * t.w + x], 1);
	// The engine draws each deposit's amount from the gameplay RNG; every orbit takes one amount.
	return equaliseDeposits(map, L.s, context.detail);
}

// The promises, checked on the finished world: the terrain and every deposit are the design's;
// every symmetry carries the world onto itself with the colonies permuted; island-mates walk to
// each other and to no one else; every colony swims to every other; no walk joins a spine's flanks;
// and every colony walks to wheat, wood, stone and each fruit of its orchard.
std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	if (const std::string mismatch = designMismatch(L, game.map, "twin shores"); !mismatch.empty())
		return mismatch;
	const GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int teams = context.request.nbTeams;
	const auto where = [&](int i)
	{ return " at (" + std::to_string(i % t.w) + ", " + std::to_string(i / t.w) + ")"; };
	for (int i = 0; i < t.size(); ++i)
	{
		if (map.vertexTerrainAt(size_t(i)) != L.terrain[size_t(i)])
			return "The terrain is not as designed" + where(i) + ".";
		const int type = map.getResource(size_t(i)).type;
		if ((type == NO_RES_TYPE ? -1 : type) != L.plan[size_t(i)])
			return "A deposit is not as designed" + where(i) + ".";
	}
	if (const std::string broken = orbitMismatch(game, L.s, teams); !broken.empty())
		return broken;

	const std::vector<unsigned char> walk = groundUnitTiles(map), swim = groundUnitTiles(map, true);
	const auto workers = unitTilesByTeam(map, teams);
	for (int a = 0; a < teams; ++a)
	{
		const std::vector<int> steps = stepsFrom(t, tileMask(t, workers[size_t(a)]), walk);
		for (int b = a + 1; b < teams; ++b)
		{
			const bool reached = !workers[size_t(b)].empty() && steps[size_t(workers[size_t(b)][0])] >= 0;
			const bool mates = L.islandOf[size_t(a)] == L.islandOf[size_t(b)];
			if (reached != mates)
				return "Colony " + std::to_string(a) + (reached ? " can" : " cannot") +
					   " walk to colony " + std::to_string(b) + ".";
		}
		for (const auto &flank : L.flanks)
			if (steps[size_t(flank.first)] >= 0 || steps[size_t(flank.second)] >= 0)
				return "Colony " + std::to_string(a) + " can walk to the spine.";
	}
	const std::vector<int> swum = stepsFrom(t, tileMask(t, workers[0]), swim);
	if (const int cut = firstColonyCutOff(swum, workers); cut >= 0)
		return "Colony " + std::to_string(cut) + " cannot be reached by swimming.";
	for (const auto &flank : L.flanks)
	{
		if (swum[size_t(flank.first)] < 0 || swum[size_t(flank.second)] < 0)
			return "The spine's shelf cannot be reached by swimming" + where(flank.first) + ".";
		if (stepsFrom(t, tileMask(t, {flank.first}), walk)[size_t(flank.second)] >= 0)
			return "The spine can be walked across" + where(flank.first) + ".";
	}
	std::vector<MaterialAccessRule> rules = {{MaterialId::Food, 24, "wheat"},
											 {MaterialId::Wood, 32, "wood"},
											 {MaterialId::Stone, 32, "stone"}};
	if (L.fruit)
	{
		rules.push_back({MaterialId::Cherries, 96, "cherries"});
		rules.push_back({MaterialId::Oranges, 96, "oranges"});
		rules.push_back({MaterialId::Prunes, 96, "prunes"});
	}
	return startingAccessFailure(map, teams, rules);
}
} // namespace

TwinShoresOptions::TwinShoresOptions(const GenerationRequest &r)
	: islandLength(r.option("island-length")), divide(r.option("divide")),
	  wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), algae(r.option("algae-amount")),
	  fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition twinShoresDefinition()
{
	return {"twin-shores",
			73,
			"Twin Shores",
			1,
			false,
			// island-length: the island as a percentage of the map along it; a longer island leaves
			// wilder capes behind its homes and narrows the sea at its ends. divide: what marks
			// the middle of every island, the same on all of them.
			{GeneratorControl{"island-length", "Island length", 80, 95, 5, 85, ControlGroup::Layout}
				 .withSearchRange(80, 90),
			 GeneratorControl::choice("divide", "Island divide",
									  {"Narrows", "Inlet", "Ridge", "Random"}, kRandomDivide,
									  ControlGroup::Layout)
				 .withSearchValues({kNarrows, kInlet, kRidge}),
			 // The ambient woods and wheat fields, the quarry faces on the spine, the algae off
			 // every cove and the orchards' groves. Every home's kit stays as it is.
			 GeneratorControl::percentage("wheat-amount", "Wheat amount", 200),
			 GeneratorControl::percentage("wood-amount", "Wood amount", 200),
			 GeneratorControl::percentage("stone-amount", "Stone amount", 200),
			 GeneratorControl::percentage("algae-amount", "Algae amount", 200),
			 GeneratorControl::percentage("fruit-amount", "Fruit amount", 200)},
			generate,
			true,
			designFailure<design>,
			validateWorld,
			{"terrain:natural", "style:wide-open", "style:expansion", "water:abundant",
			 "land:shared-islands", "access:open", "access:swimming", "homes:defined",
			 "center:barrier", "fruit:home", "vegetation:lush", "economy:rich-wood",
			 "economy:scarce-stone", "layout:banded", "feature:islands", "feature:ocean",
			 "feature:mountains", "feature:volcanic", "feature:forest", "feature:orchard",
			 "feature:cliffs", "feature:lakes", "feature:river", "fairness:exact-symmetry"}};
}
