// SPDX-License-Identifier: GPL-3.0-or-later
#include "ContestedCommonsGenerator.h"
#include "Climates.h"
#include "DesignCache.h"
#include "Drawing.h"
#include "GenerationContext.h"
#include "GenerationNumeric.h"
#include "GenerationWorld.h"
#include "Geometry.h"
#include "Grid.h"
#include "Landmass.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Points.h"
#include "Roads.h"
#include "Sketch.h"
#include "Topology.h"
#include "Walls.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
using namespace MapGeneration;

// Contested Commons (id "contested-commons", legacy id 9): small home islands round one large rich
// island, the commons, each joined to it by a causeway of its own.
//
// WHY IT PLAYS. A home feeds an economy but has little room and little stone. Everything worth more is
// on the commons, and every colony walks there by its own causeway to its own landing, so rivals meet
// inland rather than on a shared bridge. The commons' coast is cliff but for the landings and a cove
// between each two of them: a landing somebody holds is flanked by swimmers through a cove.
//
// THE TERRAIN DOES THE WORK. Paths carry the causeways' decks, Rough their banks and the landings'
// throats, where nothing can be built, so nobody walls a crossing shut. Obstacles close the coast, and
// Ridges stand beside each landing, which towers shoot over. The look is always pastoral.
//
// FAIRNESS. One home design serves the whole map, stamped by quarter turns to face the commons, so the
// ground, crops and stone inside every home match tile for tile. Only the outer coast differs, at equal
// area. Every landing stands the same distance from its home's shore.
namespace
{
// Sizes, in tiles. A home's radius grows with the map's side and shrinks with the colonies, by
// kHomeScale of the side at the default size with four colonies.
constexpr double kHomeScale = 0.098, kHomeCrowding = 0.4;
// Every home asks for at least kWantedHome and is never squeezed below kLeastHome.
constexpr double kWantedHome = 10.5, kLeastHome = 8, kGreatestHome = 42;
constexpr int kDefaultHomeSize = 25;
// The commons' radius is this share of its size percentage of a home's radius: 400 is 2.8 homes, or
// about eight times a home's area, which is what the first version's maps measured.
constexpr double kCommonsShare = 0.7;
constexpr double kLeastCommons = 1.7, kLeastSmallCommons = 0.8;
// The moat's width at each home, as a multiple of the control's percentage of a home's radius. Six
// corners is the least that a level 3 tower cannot shoot across (Channels.h).
constexpr double kMoatShare = 1.6, kLeastMoat = 6;
// The home's coast: everything within kCore of its radius is the design's and the same for every
// colony; the rim beyond wanders by up to kRim, except facing the causeway.
constexpr double kCore = 0.82, kRim = 1.2, kRimRoughness = 0.34;
constexpr double kFrontPlain = 32 * kPi / 180, kFrontBlend = 38 * kPi / 180;
// Homes no bigger than this take no inlet, pond or brook: their crops all stand near the sea.
constexpr double kSmallHome = 12.5;
// Homes from this size have a ditch round their copse; a smaller one can't spare the ground.
constexpr double kDitchedHome = 16;
constexpr double kCommonsRoughness = 0.26;
// Both coasts are broken up by a noise field of this period, by up to this many tiles each way.
constexpr int kCoastPeriod = 9;
constexpr double kCoastFray = 3.2;
// Landings and coves: half the opening's width, the headland a causeway comes ashore on, and the bite
// a cove takes out of the coast.
constexpr double kLandingHalf = 5, kHeadland = 7.5, kCoveBite = 4.5, kCoveOpening = 8, kCoveInland = 4.5;
// Coves narrow together on a crowded coast, down to this opening and this much wall beside a landing.
constexpr double kLeastCove = 3.5, kLeastCoveWall = 2.5;
constexpr double kShoulder = 5.5;
constexpr double kCliffLeast = 3.1, kCliffSpread = 2.2;
// The causeway's bank reaches this far past its deck on both sides.
constexpr double kBankShoulder = 2.2, kCausewayWander = 2;
// Patches: this many tiles each, or more where that would make too many, and never fewer than
// kLeastPatch, below which a patch has no room inside its borders.
constexpr double kPatch = 640, kLeastPatch = 110;
constexpr double kCrowdedPatch = 330, kPatchesPerColony = 3.5;
constexpr int kMostPatches = 24, kFewestPatches = 7;
// Deals of the patches' roles, each improved by this many swaps.
constexpr int kDeals = 6, kSwaps = 1200;
constexpr double kHomeCropsMost = 0.85;
// Below kSmallHome, any more crowds the start, and the relief for that clears one home's crops and not another's.
constexpr double kSmallHomeCropsMost = 0.5;
// The worst placed colony may walk this many times the best placed one's way, and this much further.
constexpr int kWalkRatio = 2, kWalkSlack = 12;
constexpr double kGrainFill = 0.62, kCopseFill = 0.6, kOrchardShare = 0.075;
constexpr int kGreatQuarry = 18, kSmallQuarry = 9;
// Water between a home's farthest rim and its islet.
constexpr double kIsletGap = 7;
constexpr int kPlacementTurns = 72, kShrinkSteps = 24, kGrowSteps = 28;
constexpr double kGrowBy = 1.06;

enum class HomeDesign
{
	Cove = 1, // an inlet from the outer sea runs in behind the town
	Spring,	  // a pond behind the town
	Brook	  // a brook rises behind the town and runs out to the sea
};
const char *designName(HomeDesign d)
{
	return d == HomeDesign::Cove ? "cove" : d == HomeDesign::Spring ? "spring" : "brook";
}

// The home copse's middle, in radii, and how far its ditch stands from it: room for the wood the home
// is given, and no more.
constexpr double kCopseU = -0.05, kCopseV = 0.72;
double copseRoom(int homeCrops)
{
	return std::min(0.5, 0.4 * Numeric::sqrt(std::max(100, homeCrops) / 100.0));
}

// How far (u, v), in tiles in a home's frame, stands from its copse's middle, or beyond the middle from
// the line out to sea through it, so a ditch at one distance runs out to the coast on both sides.
double fromCopse(double u, double v, double radius)
{
	u -= kCopseU * radius;
	v -= kCopseV * radius;
	return v > 0 ? std::abs(u) : Numeric::hypot(u, v);
}

struct Home
{
	int x = 0, y = 0;	 // the vertex at its middle, which is its swarm's
	int facing = 0;		 // quarter turns from east to the side nearest the commons
	double heading = 0;	 // of its causeway, radians
	/// Offset (dx, dy) in the design's frame: `u` towards the commons, `v` to its left.
	template <typename T> std::array<T, 2> local(T dx, T dy) const
	{
		switch (facing)
		{
		case 0: return {dx, dy};
		case 1: return {dy, -dx};
		case 2: return {-dx, -dy};
		default: return {-dy, dx};
		}
	}
	/// The way back: an offset in the design's frame as one on the map.
	std::array<double, 2> world(double u, double v) const
	{
		switch (facing)
		{
		case 0: return {u, v};
		case 1: return {-v, u};
		case 2: return {-u, -v};
		default: return {v, -u};
		}
	}
};

// What a patch of the commons is for.
enum class Role
{
	Green, // open building ground
	Grain, // wheat round a heart of loam, which regrows away from the sea
	Copse,
	Orchard, // one fruit, or all three when there are fewer than three orchards
	Quarry,	 // stone at the foot of a rock knoll
	Pond
};

struct Patch
{
	double x = 0, y = 0; // offset from the commons' middle; patch 0 is the middle one
	Role role = Role::Green;
	int fruit = -1;		 // an orchard's fruit, or -1 for all three
	int heart = -1;		 // its vertex farthest from any border
	double room = 0;	 // how far that is
	std::vector<int> ground;
};

struct Layout
{
	Torus t{1, 1};
	TerrainSketch terrain;
	std::vector<int> land; // per vertex: -1 sea, a home's number, or `teams` for the commons
	std::vector<Home> homes;
	std::vector<unsigned char> causeways; // tiles touching a causeway
	std::vector<unsigned char> landings; // tiles touching a landing's throat
	std::vector<int> coves;				 // tiles touching a cove's opening, by its number from 1
	std::vector<unsigned char> commons;			// tiles wholly on the commons
	std::vector<unsigned char> paved;			// vertices of deck, road, yard and lane
	std::vector<int> patchOf;			   // per vertex of the commons' open ground: its patch, else -1
	std::vector<unsigned char> border;	   // vertices on a border between two patches
	std::vector<std::int64_t> depth;	   // squared distance to the patch's edge
	std::vector<Patch> patches;
	std::vector<int> islets; // the middle vertex of each
	double homeRadius = 0, commonsRadius = 0, moat = 0;
	int nearestWalk = 0, farthestWalk = 0; // inland for one of every kind: the best placed colony's, the worst's
	HomeDesign design = HomeDesign::Cove;
	std::string failure;
};

double unit(GenerationContext &context, const char *stream)
{
	return context.bounded(stream, 10000) / 10000.0;
}

// The commons as an oval: its half axes, and the point `gap` outside it at the parameter `angle`.
struct Oval
{
	double a = 1, b = 1;
	ShapePoint outside(double angle, double gap) const
	{
		const double c = Numeric::cos(angle), s = Numeric::sin(angle);
		const double nx = c / a, ny = s / b, length = Numeric::hypot(nx, ny);
		return {a * c + gap * nx / length, b * s + gap * ny / length};
	}
};

// Half the paved yard round the swarm: three vertices where a home has no more room to give.
int yardHalf(double radius)
{
	return radius < kSmallHome ? 3 : 4;
}

// How near and how far a home's rim may wander, in radii: a small home has no ground to give away.
double leastRim(double radius)
{
	return radius < kSmallHome ? 0.94 : kCore;
}
double greatestRim(double radius)
{
	return radius < kSmallHome ? 1.08 : kRim;
}

struct Budget
{
	double home = 0, commons = 0, moat = 0;
	Oval oval;
	std::vector<ShapePoint> homes; // offsets from the commons' middle
};

// Homes at even steps along the ring `gap` outside the oval, from `turn` of a step, each pushed along it
// by up to `lean` of a step.
std::vector<ShapePoint> ringSites(const Oval &oval, double gap, int teams, double turn,
								  const std::vector<double> &lean)
{
	constexpr int samples = 720;
	std::vector<ShapePoint> ring;
	std::vector<double> along{0};
	for (int k = 0; k <= samples; ++k)
	{
		ring.push_back(oval.outside(k * 2 * kPi / samples, gap));
		if (k)
			along.push_back(along.back() + Numeric::hypot(ring[k].x - ring[k - 1].x, ring[k].y - ring[k - 1].y));
	}
	std::vector<ShapePoint> sites;
	for (int k = 0; k < teams; ++k)
	{
		double at = (k + turn + lean[k]) / teams;
		at = (at - Numeric::floor(at)) * along.back();
		const auto next = std::upper_bound(along.begin(), along.end(), at);
		sites.push_back(ring[std::min<size_t>(samples, next - along.begin())]);
	}
	return sites;
}

// Whether every home keeps the moat from every image of the commons and from the other homes.
bool sitesFit(const Torus &t, const Budget &b)
{
	const double reach = b.home * greatestRim(b.home);
	for (size_t i = 0; i < b.homes.size(); ++i)
	{
		const ShapePoint p = b.homes[i];
		for (size_t j = 0; j < i; ++j)
		{
			const double dx = std::remainder(p.x - b.homes[j].x, double(t.w));
			const double dy = std::remainder(p.y - b.homes[j].y, double(t.h));
			if (Numeric::hypot(dx, dy) < 2 * reach + kLeastMoat)
				return false;
		}
		// A home must not reach round the torus to its own image or to the commons'.
		if (2 * reach + kLeastMoat > std::min(t.w, t.h))
			return false;
		for (int wy = -1; wy <= 1; ++wy)
			for (int wx = -1; wx <= 1; ++wx)
			{
				if (!wx && !wy)
					continue;
				const double gap = reach + b.moat;
				const double x = (p.x + wx * t.w) / (b.oval.a + gap), y = (p.y + wy * t.h) / (b.oval.b + gap);
				if (x * x + y * y < 1)
					return false;
			}
	}
	// Nor may the commons meet itself round the short way.
	return 2 * std::max(b.oval.a / t.w, b.oval.b / t.h) * (1 + kCommonsRoughness) < 0.94;
}

// The sizes asked for, taken down together until the colonies fit: first the commons and the moat to
// their floors, then the homes. Empty homes when nothing fits.
Budget budgetFor(const Torus &t, const ContestedCommonsOptions &o, int teams, GenerationContext &context)
{
	const double side = Numeric::sqrt(double(t.w) * t.h);
	const double asked = std::clamp(kHomeScale * side * o.homeSize / kDefaultHomeSize *
										Numeric::pow(4.0 / std::max(1, teams), kHomeCrowding),
									kWantedHome, kGreatestHome);
	const double squash = Numeric::pow(double(t.w) / t.h, 0.4);
	const double turn = unit(context, "contested-commons-ring");
	std::vector<double> lean;
	for (int k = 0; k < teams; ++k)
		lean.push_back((unit(context, "contested-commons-ring") * 2 - 1) * 0.12);
	const std::vector<double> straight(size_t(teams), 0.0);
	const auto attempt = [&](double home, double ease)
	{
		Budget b;
		b.home = home;
		const double least = (home < kSmallHome ? kLeastSmallCommons : kLeastCommons) * home;
		// Above 1 the commons grows past what was asked, for a ring too short for its homes.
		const double wanted = std::max(least, home * kCommonsShare * o.commonsSize / 100);
		b.commons = ease > 1 ? wanted * ease : least + (wanted - least) * ease;
		const double moat = std::max(kLeastMoat, home * kMoatShare * o.moatWidth / 100);
		b.moat = kLeastMoat + (moat - kLeastMoat) * std::min(1.0, 0.35 + ease);
		b.oval = {b.commons * squash, b.commons / squash};
		for (const auto *offsets : {static_cast<const std::vector<double> *>(&lean), &straight})
			for (int k = 0; k < kPlacementTurns; ++k)
			{
				b.homes = ringSites(b.oval, b.moat + home, teams, turn + double(k) / kPlacementTurns, *offsets);
				if (sitesFit(t, b))
					return b;
			}
		b.homes.clear();
		return b;
	};
	for (double home = asked;; home = std::max(kLeastHome, home * 0.93))
	{
		// A home gives up some of its size before the commons gives up most of its own.
		const int deepest = home > kLeastHome && home > asked * 0.75 ? kShrinkSteps / 3 : kShrinkSteps;
		for (int step = 0; step <= deepest; ++step)
			if (Budget b = attempt(home, 1 - double(step) / kShrinkSteps); !b.homes.empty())
				return b;
		for (int step = 1; step <= kGrowSteps; ++step)
			if (Budget b = attempt(home, Numeric::pow(kGrowBy, step)); !b.homes.empty())
				return b;
		if (home <= kLeastHome)
			return {};
	}
}

// How far the noise moves the coast of an island this big.
double coastFray(double radius)
{
	return std::min(kCoastFray, radius * 0.14);
}

double angleBetween(double a, double b)
{
	return std::abs(std::remainder(a - b, 2 * kPi));
}

// The home's own water in the design's frame, in units of its radius.
bool homeWater(HomeDesign design, double radius, double u, double v)
{
	if (radius < kSmallHome)
		return false;
	u /= radius;
	v /= radius;
	const auto within = [&](double cu, double cv, double ru, double rv)
	{ return (u - cu) * (u - cu) / (ru * ru) + (v - cv) * (v - cv) / (rv * rv) < 1; };
	const double least = 1.7 / radius;
	switch (design)
	{
	case HomeDesign::Cove:
		return within(-1.02, 0, 0.56, std::max(0.17, least)) || within(-0.62, 0.05, 0.17, std::max(0.21, least));
	case HomeDesign::Spring:
		return within(-0.56, 0, std::max(0.15, least), std::max(0.22, least));
	case HomeDesign::Brook:
	{
		if (u > -0.42)
			return within(-0.42, 0.02, std::max(0.10, least), std::max(0.13, least));
		// It leaves its spring to one side and straightens towards the sea.
		const double middle = 0.02 + 0.26 * Numeric::sin(std::min(1.0, (-0.42 - u) / 0.6) * kPi / 2);
		return std::abs(v - middle) < std::max(0.075, least);
	}
	}
	return false;
}

// One home's land: the design's core, and a rim that wanders everywhere but beside the causeway, sized
// so every home has the same land.
void drawHome(Layout &L, int k, bool jagged, int wanted, const std::vector<int> &fray, GenerationContext &context)
{
	const Torus &t = L.t;
	const Home &home = L.homes[k];
	const double r = L.homeRadius;
	const RadialShape rim(1, kRimRoughness, context, "contested-commons-homes");
	const int reach = int(Numeric::ceil(r * greatestRim(r))) + 1;
	std::vector<int> kept;
	double low = 0.8, high = 1.25;
	for (int pass = 0; pass < 14; ++pass)
	{
		const double swell = (low + high) / 2;
		kept.clear();
		for (int dy = -reach; dy <= reach; ++dy)
			for (int dx = -reach; dx <= reach; ++dx)
			{
				const double distance = Numeric::hypot(double(dx), double(dy));
				const double angle = Numeric::atan2(double(dy), double(dx));
				const double wild = std::clamp((angleBetween(angle, home.heading) - kFrontPlain) / kFrontBlend, 0.0, 1.0);
				const int vertex = t.at(home.x + dx, home.y + dy);
				const double wander =
					jagged ? rim.radiusAt(angle) + 2 * coastFray(r) * (fray[vertex] / 65536.0 - 0.5) / r : 1.0;
				const double edge = r * std::clamp((1 - wild) + wild * swell * wander, leastRim(r), greatestRim(r));
				if (distance >= edge)
					continue;
				const std::array<int, 2> at = home.local(dx, dy);
				if (!homeWater(L.design, r, at[0], at[1]))
					kept.push_back(vertex);
			}
		(int(kept.size()) < wanted ? low : high) = swell;
	}
	// The noise can cut a scrap off the coast; it goes back to the sea.
	std::vector<unsigned char> own(t.size(), 0);
	for (int i : kept)
		own[i] = 1;
	own = largestRegion(t, own, GridNeighbors::Cardinal);
	for (int i : kept)
		if (own[i])
			L.land[i] = k;
}

// Divides the open ground of the commons (`open`, vertices) into warped cells of about equal size round
// sites relaxed over it, the first one kept in the middle. Fills L.patchOf and L.patches.
void layPatches(Layout &L, const std::vector<unsigned char> &open, const ContestedCommonsOptions &o,
				GenerationContext &context)
{
	const Torus &t = L.t;
	const int n = t.size(), cx = t.w / 2, cy = t.h / 2;
	std::vector<int> ground;
	for (int i = 0; i < n; ++i)
		if (open[i])
			ground.push_back(i);
	// A crowd of colonies gets more and smaller patches, so each finds one of every kind near its landing.
	const double crowded = std::max(kCrowdedPatch, ground.size() / (kPatchesPerColony * L.homes.size()));
	const double usual = std::min(std::max(kPatch, double(ground.size()) / kMostPatches), crowded);
	const double size = std::max(kLeastPatch, usual * o.patchSize / 100);
	int wanted = int(Numeric::lround(ground.size() / size));
	wanted = std::clamp(wanted, std::min(kFewestPatches, int(ground.size() / kLeastPatch)), 2 * kMostPatches);
	wanted = std::max(1, wanted);
	const auto offset = [&](int i)
	{ return ShapePoint{double(t.offsetX(cx, t.remainderX(i))), double(t.offsetY(cy, i / t.w))}; };
	const double spacing = Numeric::sqrt(double(ground.size()) / wanted);
	L.patches.assign(1, Patch{});
	for (int tries = 0; int(L.patches.size()) < wanted && tries < wanted * 80; ++tries)
	{
		const ShapePoint p = offset(ground[context.bounded("contested-commons-patches", std::uint32_t(ground.size()))]);
		const double apart = spacing * (tries < wanted * 40 ? 0.75 : 0.45);
		if (std::all_of(L.patches.begin(), L.patches.end(),
						[&](const Patch &q) { return Numeric::hypot(p.x - q.x, p.y - q.y) >= apart; }))
			L.patches.push_back({p.x, p.y});
	}
	const auto nearest = [&](double x, double y)
	{
		int best = 0;
		double distance = 1e18;
		for (size_t k = 0; k < L.patches.size(); ++k)
		{
			const double dx = x - L.patches[k].x, dy = y - L.patches[k].y, d = dx * dx + dy * dy;
			if (d < distance)
			{
				distance = d;
				best = int(k);
			}
		}
		return best;
	};
	for (int round = 0; round < 5; ++round)
	{
		std::vector<std::array<double, 3>> sum(L.patches.size(), {0, 0, 0});
		for (int i : ground)
		{
			const ShapePoint p = offset(i);
			std::array<double, 3> &s = sum[nearest(p.x, p.y)];
			s[0] += p.x;
			s[1] += p.y;
			s[2] += 1;
		}
		for (size_t k = 1; k < sum.size(); ++k)
			if (sum[k][2] > 0)
			{
				L.patches[k].x = sum[k][0] / sum[k][2];
				L.patches[k].y = sum[k][1] / sum[k][2];
			}
	}
	const int period = std::max(8, int(spacing * 1.2));
	const std::vector<int> warpX = fractalNoise(t.w, t.h, period, 3, context.stream("contested-commons-warp"));
	const std::vector<int> warpY = fractalNoise(t.w, t.h, period, 3, context.stream("contested-commons-warp"));
	const double warp = spacing * o.waviness / 100.0;
	L.patchOf.assign(n, -1);
	for (int i : ground)
	{
		const ShapePoint p = offset(i);
		L.patchOf[i] = nearest(p.x + 2 * warp * (warpX[i] / 65536.0 - 0.5), p.y + 2 * warp * (warpY[i] / 65536.0 - 0.5));
	}
	// The vertices on a border, two abreast: one row of ground that grows nothing holds a crop in.
	L.border.assign(n, 0);
	for (int i : ground)
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int j = t.at(t.remainderX(i) + dx, i / t.w + dy);
				L.border[i] |= L.patchOf[j] >= 0 && L.patchOf[j] != L.patchOf[i];
			}
	std::vector<unsigned char> edge(n, 0);
	for (int i = 0; i < n; ++i)
		edge[i] = !open[i] || L.border[i];
	L.depth = distanceSquaredTo(t, edge);
	for (int i : ground)
	{
		Patch &patch = L.patches[L.patchOf[i]];
		patch.ground.push_back(i);
		if (patch.heart < 0 || L.depth[i] > L.depth[patch.heart])
			patch.heart = i;
	}
	for (Patch &patch : L.patches)
		patch.room = patch.heart < 0 ? 0 : Numeric::sqrt(double(L.depth[patch.heart]));
}

// Deals the patches their roles: many deals are tried, and the one kept has the most even walks from
// the landings (`gates`, a tile for each colony) to the nearest patch of each kind, and the fewest
// neighbours alike. The middle patch is the centrepiece the options name.
void dealRoles(Layout &L, const std::vector<int> &gates, const ContestedCommonsOptions &o, GenerationContext &context)
{
	const Torus &t = L.t;
	const int patches = int(L.patches.size()), teams = int(gates.size());
	// Left to chance, the middle is never of a kind the options have switched off.
	std::vector<int> centres{4};
	if (o.quarries > 0 && o.stone > 0)
		centres.push_back(1);
	if (o.ponds > 0)
		centres.push_back(2);
	if (o.orchards > 0 && o.fruit > 0)
		centres.push_back(3);
	const int centre = o.centre > 0 ? o.centre : centres[context.bounded("contested-commons-centre", std::uint32_t(centres.size()))];
	const Role middle = centre == 1 ? Role::Quarry : centre == 2 ? Role::Pond : centre == 3 ? Role::Orchard : Role::Green;
	// The open ground asked for and a quarter for crops come first; quarries, orchards and ponds take
	// turns at what is left, none past three patches in ten.
	std::vector<Role> deck;
	const int rest = patches - 1;
	const int food = std::min(rest, std::max(2, rest / 4));
	const int greens = std::clamp(int(Numeric::lround(patches * o.openGround / 100.0)) - (middle == Role::Green), 0, rest - food);
	const int share = std::max(1, int(patches * 0.3));
	std::array<std::pair<Role, int>, 3> features{{{Role::Quarry, o.stone > 0 ? std::min(o.quarries, share) : 0},
												  {Role::Orchard, o.fruit > 0 ? std::min(o.orchards, share) : 0},
												  {Role::Pond, std::min(o.ponds, share)}}};
	for (auto &[role, count] : features)
		count -= role == middle;
	for (int turn = 0; turn < share; ++turn)
		for (const auto &[role, count] : features)
			if (turn < count && int(deck.size()) < rest - food - greens)
				deck.push_back(role);
	const int left = rest - int(deck.size());
	const int crops = left - greens;
	const int weight = o.wheat + o.wood;
	// An amount above the default takes fields from the open ground, one below gives some back.
	const int planted = std::clamp(int(Numeric::lround(crops * Numeric::sqrt(weight / 200.0))), 0, left);
	int grain = weight ? int(Numeric::lround(planted * double(o.wheat) / weight + 0.01)) : 0;
	if (planted >= 2 && o.wheat && o.wood)
		grain = std::clamp(grain, 1, planted - 1);
	for (int k = 0; k < planted; ++k)
		deck.push_back(k < grain ? Role::Grain : Role::Copse);
	deck.resize(rest, Role::Green);

	const std::vector<unsigned char> open = walkableTiles(L.terrain, t);
	std::vector<std::vector<int>> walk(size_t(teams), std::vector<int>(size_t(patches), INT_MAX));
	for (int k = 0; k < teams; ++k)
	{
		const std::vector<int> steps = stepsFrom(t, tileMask(t, {gates[k]}), open);
		for (int i = 0; i < t.size(); ++i)
			if (L.patchOf[i] >= 0 && steps[i] >= 0)
				walk[k][L.patchOf[i]] = std::min(walk[k][L.patchOf[i]], steps[i]);
	}
	const std::vector<std::vector<int>> beside = siteNeighbours(t, L.patchOf, patches);
	constexpr std::array<Role, 4> wants{Role::Grain, Role::Copse, Role::Quarry, Role::Orchard};
	// What each colony walks inland for one of every kind; and how far apart the best and the worst are.
	struct Walks
	{
		int nearest = INT_MAX, farthest = 0, spread = 0;
	};
	const auto walksOf = [&](const std::vector<Role> &roles)
	{
		Walks result;
		std::array<int, 4> least, most;
		least.fill(INT_MAX);
		most.fill(0);
		for (int k = 0; k < teams; ++k)
		{
			std::array<int, 4> best;
			best.fill(INT_MAX);
			for (int p = 0; p < patches; ++p)
				for (size_t r = 0; r < wants.size(); ++r)
					if (roles[p] == wants[r])
						best[r] = std::min(best[r], walk[k][p]);
			int sum = 0;
			for (size_t r = 0; r < wants.size(); ++r)
			{
				if (best[r] == INT_MAX)
					best[r] = 0;
				sum += best[r];
				least[r] = std::min(least[r], best[r]);
				most[r] = std::max(most[r], best[r]);
			}
			result.nearest = std::min(result.nearest, sum);
			result.farthest = std::max(result.farthest, sum);
		}
		for (size_t r = 0; r < wants.size(); ++r)
			result.spread += most[r] - least[r];
		return result;
	};
	const auto costOf = [&](const std::vector<Role> &roles)
	{
		const Walks walks = walksOf(roles);
		int cost = 3 * (walks.farthest - walks.nearest) + walks.spread;
		for (int p = 0; p < patches; ++p)
			for (int q : beside[p])
				if (q > p && roles[p] == roles[q])
					cost += roles[p] == Role::Green ? 4 : 16;
		return cost;
	};
	std::vector<Role> kept, roles(size_t(patches), middle);
	int score = INT_MAX;
	for (int deal = 0; deal < kDeals; ++deal)
	{
		context.shuffle(deck.begin(), deck.end(), "contested-commons-roles");
		std::copy(deck.begin(), deck.end(), roles.begin() + 1);
		int cost = costOf(roles);
		for (int swap = 0; swap < kSwaps && rest >= 2; ++swap)
		{
			const int a = 1 + int(context.bounded("contested-commons-roles", std::uint32_t(rest)));
			const int b = 1 + int(context.bounded("contested-commons-roles", std::uint32_t(rest)));
			if (roles[a] == roles[b])
				continue;
			std::swap(roles[a], roles[b]);
			if (const int now = costOf(roles); now <= cost)
				cost = now;
			else
				std::swap(roles[a], roles[b]);
		}
		if (cost < score)
		{
			score = cost;
			kept = roles;
		}
	}
	int orchards = int(std::count(kept.begin(), kept.end(), Role::Orchard)), next = 0;
	const int first = int(context.bounded("contested-commons-fruit", 3));
	for (int p = 0; p < patches; ++p)
	{
		L.patches[p].role = kept[p];
		if (kept[p] == Role::Orchard && orchards >= 3)
			L.patches[p].fruit = (first + next++) % 3;
	}
	context.telemetry.choice("contested-commons.centre", centre == 1 ? "quarry" : centre == 2 ? "lake" : centre == 3 ? "orchard" : "green");
	context.telemetry.measure("contested-commons.patches", patches);
	const Walks walks = walksOf(kept);
	L.nearestWalk = walks.nearest;
	L.farthestWalk = walks.farthest;
	context.telemetry.measure("contested-commons.deal.nearest", walks.nearest);
	context.telemetry.measure("contested-commons.deal.farthest", walks.farthest);
	for (int k = 0; k < teams; ++k)
		for (const auto &[role, key] : {std::pair{Role::Grain, "contested-commons.walk.grain"}, {Role::Copse, "contested-commons.walk.copse"},
										{Role::Quarry, "contested-commons.walk.quarry"}, {Role::Orchard, "contested-commons.walk.orchard"}})
		{
			int best = INT_MAX;
			for (int p = 0; p < patches; ++p)
				if (kept[p] == role)
					best = std::min(best, walk[k][p]);
			if (best != INT_MAX)
				context.telemetry.measure(key, best, k);
		}
}

// The lanes: from every landing to the middle, then from every patch no lane passes, along the borders
// wherever that is not far out of the way. The rest of a field's or a copse's border is a ditch.
void layLanes(Layout &L, const std::vector<int> &gates, const ContestedCommonsOptions &o, GenerationContext &context)
{
	const Torus &t = L.t;
	const int n = t.size();
	const std::vector<unsigned char> open = walkableTiles(L.terrain, t);
	std::vector<unsigned char> lane(n, 0);
	const auto cost = [&](int, int to, int dx, int dy)
	{
		if (!open[to] || L.patchOf[to] < 0)
			return -1;
		return (dx && dy ? 14 : 10) * (lane[to] ? 5 : L.border[to] ? 10 : 34) / 10;
	};
	const auto lay = [&](const std::vector<int> &from, const std::vector<unsigned char> &goal)
	{
		const std::vector<int> route = cheapestWalk(t, GridNeighbors::Eight, from, goal, cost);
		for (int i : route)
			lane[i] = 1;
		return !route.empty();
	};
	const auto edgeOf = [&](int patch)
	{
		std::vector<int> edge;
		for (int i : L.patches[patch].ground)
			if (L.border[i])
				edge.push_back(i);
		return edge;
	};
	const std::vector<unsigned char> hub = tileMask(t, L.patches.size() > 1 ? edgeOf(0) : std::vector<int>{L.patches[0].heart});
	for (size_t k = 0; k < gates.size(); ++k)
		if (!lay({gates[k]}, hub))
			context.telemetry.fallback("contested-commons.lanes.none", "No way for a lane from a landing", int(k));
	for (size_t p = 1; p < L.patches.size(); ++p)
	{
		const std::vector<int> edge = edgeOf(int(p));
		if (std::none_of(edge.begin(), edge.end(), [&](int i) { return lane[i] != 0; }) && !edge.empty())
			lay(edge, std::vector<unsigned char>(lane));
	}
	if (o.loops > 0)
	{
		// Loops: whole borders between two patches, paved as well.
		const std::vector<std::vector<int>> beside = siteNeighbours(t, L.patchOf, int(L.patches.size()));
		std::vector<std::vector<unsigned char>> paved(L.patches.size(), std::vector<unsigned char>(L.patches.size(), 0));
		for (size_t p = 0; p < L.patches.size(); ++p)
			for (int q : beside[p])
				if (q > int(p))
					paved[p][q] = paved[q][p] = int(context.bounded("contested-commons-loops", 100)) < o.loops;
		for (int i = 0; i < n; ++i)
			if (L.border[i])
				for (const auto &step : {std::array<int, 2>{1, 0}, {0, 1}})
				{
					const int j = t.at(t.remainderX(i) + step[0], i / t.w + step[1]);
					if (open[i] && L.patchOf[j] >= 0 && L.patchOf[j] != L.patchOf[i] && paved[L.patchOf[i]][L.patchOf[j]])
						lane[i] = 1;
				}
	}
	const auto crop = [&](int patch) { return L.patches[patch].role == Role::Grain || L.patches[patch].role == Role::Copse; };
	if (o.ditches)
		for (int i = 0; i < n; ++i)
		{
			if (!L.border[i] || L.terrain[i] != GRASS)
				continue;
			bool field = false;
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int j = L.patchOf[t.at(t.remainderX(i) + dx, i / t.w + dy)];
					field = field || (j >= 0 && crop(j));
				}
			if (field)
				L.terrain[i] = MUD;
		}
	if (o.lanes)
		paveRoute(L.terrain, t, lane, 2, TRAIL, [&](int c) { return L.patchOf[c] >= 0 && L.terrain[c] != WATER; });
	for (int i = 0; i < n; ++i)
		L.paved[i] |= L.terrain[i] == TRAIL;
}

// The ground inside each patch: a field's loam, a quarry's knoll, a pond with a damp bank.
void furnishPatches(Layout &L, const ContestedCommonsOptions &o, GenerationContext &context)
{
	const Torus &t = L.t;
	const std::vector<int> ripple = periodicNoise(t.w, t.h, 7, context.stream("contested-commons-ripple"));
	for (size_t p = 0; p < L.patches.size(); ++p)
	{
		Patch &patch = L.patches[p];
		if (patch.heart < 0)
			continue;
		const int hx = t.remainderX(patch.heart), hy = patch.heart / t.w;
		const auto blob = [&](double radius, double wobble, int margin, TerrainType type)
		{
			for (int i : patch.ground)
				if (L.terrain[i] == GRASS && L.depth[i] >= margin * margin &&
					Numeric::sqrt(double(t.dist2(hx, hy, t.remainderX(i), i / t.w))) < radius * (1 + wobble * (ripple[i] / 32768.0 - 1)))
					L.terrain[i] = type;
		};
		if (patch.role == Role::Grain && o.fertility > 0)
		{
			// Loam regrows a crop only where a good stretch of it lies together: seven vertices across.
			const double radius = patch.room * (0.3 + 0.8 * o.fertility / 100);
			if (patch.room >= 4.5)
				blob(std::max(3.6, radius), radius > 5 ? 0.3 : 0.0, 1, LOAM);
		}
		else if (patch.role == Role::Pond)
		{
			const double radius = std::clamp(patch.room * 0.52 * o.pondSize / 100, 2.2, std::max(2.2, patch.room - 2.5));
			blob(radius + 1.8, 0.2, 2, LOAM);
			for (int i : patch.ground)
				if (L.depth[i] >= 4 && Numeric::sqrt(double(t.dist2(hx, hy, t.remainderX(i), i / t.w))) <
										   radius * (1 + (radius > 3.5 ? 0.25 : 0.0) * (ripple[i] / 32768.0 - 1)))
					L.terrain[i] = WATER;
		}
		else if (patch.role == Role::Quarry)
		{
			blob(std::clamp(patch.room * (p == 0 ? 0.42 : 0.3), 2.0, p == 0 ? 6.0 : 4.0), 0.35, 2, RIDGE_ROCK);
			thickenRidges(L.terrain, t, [&](int i) { return L.patchOf[i] == int(p) && L.terrain[i] == GRASS && L.depth[i] >= 2; });
		}
	}
}

// Small islands in the outer sea, `count` to a colony, at the same bearings from every home: laid only
// where every colony's fit, so nobody has one that another lacks. Fills L.land with `teams` + 1.
void raiseIslets(Layout &L, int count, bool jagged, const std::vector<int> &coast, GenerationContext &context)
{
	const Torus &t = L.t;
	const int teams = int(L.homes.size());
	const double radius = std::clamp(L.homeRadius * 0.3, 4.5, 9.0);
	std::vector<double> bearings{0, 26, -26, 48, -48, 70, -70};
	int laid = 0;
	for (double degrees : bearings)
	{
		if (laid >= count)
			break;
		std::vector<unsigned char> land(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			land[i] = L.land[i] >= 0;
		const std::vector<std::int64_t> away = distanceSquaredTo(t, land);
		std::vector<ShapePoint> sites;
		bool fits = true;
		for (const Home &home : L.homes)
		{
			const ShapePoint p = polarPoint(home.x, home.y, L.homeRadius * greatestRim(L.homeRadius) + kIsletGap + radius + 1,
											home.heading + kPi + degrees * kPi / 180);
			const double clear = radius + kLeastMoat + 1;
			fits = fits && double(away[t.at(int(Numeric::lround(p.x)), int(Numeric::lround(p.y)))]) >= clear * clear;
			for (const ShapePoint &q : sites)
				fits = fits && Numeric::hypot(std::remainder(p.x - q.x, double(t.w)), std::remainder(p.y - q.y, double(t.h))) >=
								   2 * radius + kLeastMoat;
			sites.push_back(p);
		}
		if (!fits)
			continue;
		++laid;
		for (const ShapePoint &p : sites)
		{
			const int x = int(Numeric::lround(p.x)), y = int(Numeric::lround(p.y)), reach = int(radius) + 2;
			for (int dy = -reach; dy <= reach; ++dy)
				for (int dx = -reach; dx <= reach; ++dx)
				{
					const int i = t.at(x + dx, y + dy);
					if (Numeric::hypot(double(dx), double(dy)) < radius * (jagged ? 0.8 + 0.4 * coast[i] / 65536.0 : 1.0))
						L.land[i] = teams + 1;
				}
			L.islets.push_back(t.at(x, y));
		}
	}
	context.telemetry.measure("contested-commons.islets", int(L.islets.size()));
}

Layout designAfresh(const GenerationRequest &request, GenerationContext &context)
{
	const ContestedCommonsOptions o(request);
	Layout L;
	L.t = Torus(1 << request.wDec, 1 << request.hDec);
	const Torus &t = L.t;
	const int n = t.size(), teams = request.nbTeams;
	L.terrain.assign(n, WATER);
	L.land.assign(n, -1);
	L.design = o.homeDesign > 0 ? HomeDesign(o.homeDesign)
								: HomeDesign(1 + context.bounded("contested-commons-design", 3));
	Budget budget = budgetFor(t, o, teams, context);
	if (budget.homes.empty())
	{
		L.failure = "This map has no room for that many colonies; use a bigger map or fewer colonies.";
		return L;
	}
	L.homeRadius = budget.home;
	L.commonsRadius = budget.commons;
	L.moat = budget.moat;
	dealStarts(context, budget.homes, "contested-commons-deal");
	const double cx = t.w / 2, cy = t.h / 2;

	// The homes, each turned so its causeway leaves by the design's front.
	for (const ShapePoint &p : budget.homes)
	{
		Home home;
		home.x = int(Numeric::lround(cx + p.x));
		home.y = int(Numeric::lround(cy + p.y));
		// The causeway runs in along the oval's normal, which is where the moat is narrowest.
		double best = 1e18;
		ShapePoint nearest{0, 0};
		for (int k = 0; k < 720; ++k)
		{
			const ShapePoint q = budget.oval.outside(k * 2 * kPi / 720, 0);
			const double d = Numeric::hypot(p.x - q.x, p.y - q.y);
			if (d < best)
			{
				best = d;
				nearest = q;
			}
		}
		home.heading = Numeric::atan2(nearest.y - p.y, nearest.x - p.x);
		home.facing = (int(Numeric::lround(home.heading / (kPi / 2))) % 4 + 4) % 4;
		L.homes.push_back(home);
	}
	const std::vector<int> coast = fractalNoise(t.w, t.h, kCoastPeriod, 2, context.stream("contested-commons-fray"));
	{
		// The land every home gets: what a plain round one of this design has.
		int wanted = 0;
		const int reach = int(Numeric::ceil(L.homeRadius));
		for (int dy = -reach; dy <= reach; ++dy)
			for (int dx = -reach; dx <= reach; ++dx)
				wanted += Numeric::hypot(double(dx), double(dy)) < L.homeRadius &&
						  !homeWater(L.design, L.homeRadius, dx, dy);
		for (int k = 0; k < teams; ++k)
			drawHome(L, k, o.jaggedCoasts, wanted, coast, context);
	}

	// The commons: a rough oval kept a moat's width from every home, with a headland reaching out to
	// meet each causeway, so every crossing is the same length.
	const auto landfall = [&](const Home &home, double beyond)
	{ return polarPoint(home.x, home.y, L.homeRadius + L.moat + beyond, home.heading); };
	{
		std::vector<unsigned char> homeLand(n, 0), raised(n, 0);
		for (int i = 0; i < n; ++i)
			homeLand[i] = L.land[i] >= 0;
		const std::vector<std::int64_t> fromHomes = distanceSquaredTo(t, homeLand);
		const RadialShape outline(1, o.jaggedCoasts ? kCommonsRoughness : 0.0, context, "contested-commons-coast");
		for (int i = 0; i < n; ++i)
		{
			const double x = t.offsetX(int(cx), t.remainderX(i)) / budget.oval.a;
			const double y = t.offsetY(int(cy), i / t.w) / budget.oval.b;
			const double wander = o.jaggedCoasts ? 2 * kCoastFray * (coast[i] / 65536.0 - 0.5) / L.commonsRadius : 0;
			raised[i] = Numeric::hypot(x, y) < outline.radiusAt(Numeric::atan2(y, x)) + wander;
		}
		for (const Home &home : L.homes)
		{
			const double tip = std::min(kHeadland, L.commonsRadius * 0.45);
			const ShapePoint head = landfall(home, tip), root = landfall(home, L.commonsRadius * 0.7);
			strokePath(raised, t, {{head.x, head.y, tip}, {root.x, root.y, tip * 1.7}});
		}
		const double clear = L.moat - 0.5;
		for (int i = 0; i < n; ++i)
			raised[i] = raised[i] && !homeLand[i] && double(fromHomes[i]) >= clear * clear;
		// Coves: a bite out of the coast midway between each two neighbouring landings.
		std::vector<double> bearings;
		for (const Home &home : L.homes)
		{
			const ShapePoint p = landfall(home, 0);
			bearings.push_back(Numeric::atan2(double(t.offsetY(int(cy), int(Numeric::lround(p.y)))),
											  double(t.offsetX(int(cx), int(Numeric::lround(p.x))))));
		}
		std::sort(bearings.begin(), bearings.end());
		std::vector<ShapePoint> coves;
		double coveScale = 1;
		// As many between each two landings as fit between every two, so nobody lacks a flank another has.
		for (int asked = o.cliffs ? o.coves : 0; asked > 0 && coves.empty(); --asked)
		{
			const int each = (teams == 1 ? 3 : teams == 2 ? 2 : 1) * asked;
			double opening = kCoveOpening;
			for (int k = 0; k < teams; ++k)
			{
				const double from = bearings[k], to = k + 1 < teams ? bearings[k + 1] : bearings[0] + 2 * kPi;
				for (int c = 1; c <= each; ++c)
				{
					const double lean = (unit(context, "contested-commons-coves") - 0.5) * 0.24 / each;
					const double bearing = from + (to - from) * (double(c) / (each + 1) + lean);
					double rim = 0;
					for (double r = 0; r < t.w + t.h; r += 0.5)
					{
						const ShapePoint p = polarPoint(cx, cy, r, bearing);
						if (raised[t.at(int(Numeric::lround(p.x)), int(Numeric::lround(p.y)))])
							rim = r;
						else if (r > rim + 6)
							break;
					}
					const ShapePoint p = polarPoint(cx, cy, rim + 1, bearing);
					for (const Home &home : L.homes)
					{
						const ShapePoint q = landfall(home, 0);
						const double apart = Numeric::hypot(std::remainder(p.x - q.x, double(t.w)), std::remainder(p.y - q.y, double(t.h)));
						opening = std::min(opening, apart - kLandingHalf - kLeastCoveWall);
					}
					coves.push_back(p);
				}
			}
			coveScale = opening / kCoveOpening;
			if (opening < kLeastCove)
				coves.clear();
		}
		context.telemetry.measure("contested-commons.coves", int(coves.size()));
		std::vector<unsigned char> bite(n, 0);
		std::vector<int> beach(n, 0);
		for (size_t c = 0; c < coves.size(); ++c)
		{
			const ShapePoint p = coves[c];
			std::vector<unsigned char> opening(n, 0);
			strokePath(bite, t, {{p.x, p.y, kCoveBite * coveScale}});
			// The opening runs on inland past the thickest cliff behind the bite.
			const ShapePoint in = polarPoint(p.x, p.y, kCoveBite + kCliffLeast + kCliffSpread + 2,
											 Numeric::atan2(cy - p.y, cx - p.x));
			strokePath(opening, t, {{p.x, p.y, kCoveOpening * coveScale}, {in.x, in.y, kCoveInland * std::max(0.6, coveScale)}});
			for (int i = 0; i < n; ++i)
				if (opening[i])
					beach[i] = int(c) + 1;
		}
		for (int i = 0; i < n; ++i)
			raised[i] = raised[i] && !bite[i];
		raised = largestRegion(t, raised, GridNeighbors::Cardinal);
		for (int i = 0; i < n; ++i)
			if (raised[i])
				L.land[i] = teams;
		if (o.islets > 0)
			raiseIslets(L, o.islets, o.jaggedCoasts, coast, context);
		for (int i = 0; i < n; ++i)
			L.terrain[i] = L.land[i] >= 0 ? GRASS : WATER;
		layBeaches(L.terrain, t);
		// A strip of mud keeps an islet's wood off its stone.
		for (int islet : L.islets)
			for (int dy = -12; dy <= 12; ++dy)
				for (int dx = 0; dx <= 1; ++dx)
					if (const int i = t.at(t.remainderX(islet) + dx, islet / t.w + dy); L.land[i] == teams + 1)
						L.terrain[i] = MUD;

		// The coast: cliff of an uneven thickness everywhere but the openings, ridge beside a landing.
		std::vector<unsigned char> sea(n, 0), landing(n, 0);
		std::vector<int> cove(n, 0);
		for (int i = 0; i < n; ++i)
			sea[i] = !raised[i];
		const std::vector<std::int64_t> depth = distanceSquaredTo(t, sea);
		const std::vector<int> fray = periodicNoise(t.w, t.h, 8, context.stream("contested-commons-cliffs"));
		for (const Home &home : L.homes)
		{
			const ShapePoint from = landfall(home, -3), to = landfall(home, kCliffLeast + kCliffSpread + 1.5);
			strokePath(landing, t, {{from.x, from.y, kLandingHalf}, {to.x, to.y, kLandingHalf}});
		}
		for (int i = 0; i < n; ++i)
		{
			const bool rim = raised[i] && Numeric::sqrt(double(depth[i])) <= kCliffLeast + kCliffSpread;
			landing[i] = landing[i] && rim;
			cove[i] = rim && !landing[i] ? beach[i] : 0;
		}
		const std::vector<std::int64_t> fromLanding = distanceSquaredTo(t, landing);
		for (int i = 0; i < n; ++i)
		{
			if (!raised[i])
				continue;
			if (landing[i])
				L.terrain[i] = MUD;
			else if (o.cliffs && !cove[i] && Numeric::sqrt(double(depth[i])) <= kCliffLeast + kCliffSpread * fray[i] / 65536.0)
				L.terrain[i] = fromLanding[i] >= 0 && fromLanding[i] <= kShoulder * kShoulder ? RIDGE_ROCK : CLIFFS;
		}
		const auto canGrow = [&](int i) { return raised[i] && L.terrain[i] == GRASS && !landing[i] && !cove[i]; };
		thickenRidges(L.terrain, t, canGrow, nullptr, CLIFFS);
		thickenRidges(L.terrain, t, canGrow, nullptr, RIDGE_ROCK);
		L.landings.assign(n, 0);
		L.coves.assign(n, 0);
		L.commons.assign(n, 0);
		for (int i = 0; i < n; ++i)
		{
			const int x = t.remainderX(i), y = i / t.w;
			int onCommons = 0;
			for (int c : {i, t.at(x + 1, y), t.at(x, y + 1), t.at(x + 1, y + 1)})
			{
				L.landings[i] |= landing[c];
				L.coves[i] = std::max(L.coves[i], cove[c]);
				onCommons += raised[c];
			}
			L.commons[i] = onCommons == 4;
		}
	}

	// The causeways: a deck on a wider bank of mud, from the town's yard to behind the landing.
	L.causeways.assign(n, 0);
	L.paved.assign(n, 0);
	const double deckHalf = (o.causewayWidth - 1) / 2.0 + 0.3;
	for (int k = 0; k < teams; ++k)
	{
		const Home &home = L.homes[k];
		const ShapePoint yard{double(home.x), double(home.y)};
		const ShapePoint quay = polarPoint(home.x, home.y, L.homeRadius - 3, home.heading);
		const ShapePoint inland = landfall(home, kCliffLeast + kCliffSpread + 2);
		std::vector<StrokePoint> path = wanderingPath(t, quay, inland, deckHalf, kCausewayWander, 0,
													  context.stream("contested-commons-causeways"));
		std::vector<unsigned char> bank(n, 0), deck(n, 0);
		if (o.causeways)
		{
			strokePath(deck, t, path);
			for (StrokePoint &p : path)
				p.halfWidth = deckHalf + kBankShoulder;
			strokePath(bank, t, path);
			for (int i = 0; i < n; ++i)
				if (bank[i] && L.land[i] < 0)
				{
					L.terrain[i] = MUD;
					for (int dy = -1; dy <= 0; ++dy)
						for (int dx = -1; dx <= 0; ++dx)
							L.causeways[t.at(t.remainderX(i) + dx, i / t.w + dy)] = 1;
				}
			strokePath(deck, t, {{yard.x, yard.y, 1.3}, {quay.x, quay.y, 1.3}});
		}
		// A ditch between the home copse and the town, coast to coast, or the wood takes the island.
		if (o.ditches && L.homeRadius >= kDitchedHome)
		{
			const double room = copseRoom(o.homeCrops) * L.homeRadius + 1;
			const int reach = int(Numeric::ceil(L.homeRadius * greatestRim(L.homeRadius))) + 1;
			for (int dy = -reach; dy <= reach; ++dy)
				for (int dx = -reach; dx <= reach; ++dx)
				{
					const std::array<int, 2> at = home.local(dx, dy);
					const int i = t.at(home.x + dx, home.y + dy);
					if (L.land[i] != k || L.terrain[i] == WATER)
						continue;
					const double from = fromCopse(at[0], at[1], L.homeRadius);
					if (from >= room && from < room + 2)
						L.terrain[i] = MUD;
				}
		}
		// The yard round the swarm.
		const int yardReach = yardHalf(L.homeRadius);
		for (int dy = -yardReach; dy <= yardReach; ++dy)
			for (int dx = -yardReach; dx <= yardReach; ++dx)
				if (std::abs(dx) + std::abs(dy) < 2 * yardReach)
					deck[t.at(home.x + dx, home.y + dy)] = 1;
		for (int i = 0; i < n; ++i)
			if (deck[i] && L.terrain[i] != WATER)
			{
				L.terrain[i] = TRAIL;
				L.paved[i] = 1;
			}
	}

	// The patchwork, on the open ground inside the coast.
	{
		std::vector<unsigned char> open(n, 0);
		for (int i = 0; i < n; ++i)
			open[i] = L.land[i] == teams && L.terrain[i] == GRASS;
		open = largestRegion(t, open, GridNeighbors::Cardinal);
		// Scraps of grass between the cliffs would carry a crop round the end of a ditch.
		for (int i = 0; i < n; ++i)
			if (L.land[i] == teams && L.terrain[i] == GRASS && !open[i])
				L.terrain[i] = MUD;
		if (std::count(open.begin(), open.end(), 1) < kLeastPatch)
		{
			L.failure = "This map has no room for that many colonies; use a bigger map or fewer colonies.";
			return L;
		}
		layPatches(L, open, o, context);
		// Where each landing meets the open ground.
		std::vector<int> gates;
		for (const Home &home : L.homes)
		{
			const ShapePoint p = landfall(home, kCliffLeast + kCliffSpread + 1);
			int best = -1, distance = INT_MAX;
			for (int i = 0; i < n; ++i)
				if (open[i])
					if (const int d = t.dist2(int(Numeric::lround(p.x)), int(Numeric::lround(p.y)), t.remainderX(i), i / t.w); d < distance)
					{
						distance = d;
						best = i;
					}
			gates.push_back(best);
		}
		dealRoles(L, gates, o, context);
		layLanes(L, gates, o, context);
		furnishPatches(L, o, context);
	}

	// The look: pastoral. Tended grass on the homes, the fields and the orchards.
	LookRoles roles;
	roles.tended = [&](int i)
	{
		if (L.patchOf[i] >= 0)
			return L.patches[L.patchOf[i]].role == Role::Grain || L.patches[L.patchOf[i]].role == Role::Orchard;
		return L.land[i] >= 0 && L.land[i] < teams;
	};
	roles.path = [&](int i)
	{
		if (L.land[i] < 0)
			return PathLook::Bridge;
		if (L.land[i] < teams)
		{
			const Home &home = L.homes[L.land[i]];
			if (t.chebyshev(home.x, home.y, t.remainderX(i), i / t.w) <= yardHalf(L.homeRadius))
				return PathLook::Town;
		}
		return PathLook::Road;
	};
	paintClimate(L.terrain, t, kClimateLooks[0], roles);

	int commonsLand = 0;
	std::vector<int> homeLand(size_t(teams), 0);
	for (int i = 0; i < n; ++i)
		if (L.land[i] == teams)
			++commonsLand;
		else if (L.land[i] >= 0 && L.land[i] < teams)
			++homeLand[L.land[i]];
	context.telemetry.choice("contested-commons.home.design", L.homeRadius < kSmallHome ? "plain" : designName(L.design));
	context.telemetry.measure("contested-commons.home.radius", L.homeRadius);
	context.telemetry.measure("contested-commons.commons.radius", L.commonsRadius);
	context.telemetry.measure("contested-commons.commons.land", commonsLand);
	context.telemetry.measure("contested-commons.moat.width", L.moat);
	for (int k = 0; k < teams; ++k)
		context.telemetry.measure("contested-commons.home.land", homeLand[k], k);
	return L;
}

Layout design(const GenerationRequest &request, GenerationContext &context)
{
	return cachedDesign<Layout>(request, context, designAfresh);
}

// The tiles that may hold `type` in every one of `homes` alike, in the design's frame, nearest (u, v)
// first. Where the copse has a ditch, `woodRoom` from its middle, wood stays inside it and all else
// outside. A coast that comes in further at one home takes the ground from them all.
std::vector<std::array<double, 2>> commonHomeTiles(const GenerationMap &map, const Layout &L, const std::vector<Home> &homes, double u, double v, int type,
												   double woodRoom)
{
	const Torus &t = L.t;
	const double clear = yardHalf(L.homeRadius) + (L.homeRadius < kSmallHome ? 0.6 : 2);
	const double limit = L.homeRadius * (L.homeRadius < kWantedHome ? kCore : 1);
	const int reach = int(Numeric::ceil(L.homeRadius));
	std::vector<std::array<double, 3>> tiles;
	for (int dy = -reach; dy < reach; ++dy)
		for (int dx = -reach; dx < reach; ++dx)
		{
			const double a = dx + 0.5, b = dy + 0.5;
			// Never the way out to the causeway.
			if (Numeric::hypot(a, b) > limit || std::max(std::abs(a), std::abs(b)) < clear ||
				(a > 0 && a > std::abs(b) * 0.6) || (woodRoom > 0 && (type == WOOD) != (fromCopse(a, b, L.homeRadius) <= woodRoom)))
				continue;
			const bool everywhere = std::all_of(homes.begin(), homes.end(), [&](const Home &home)
			{
				const auto [x, y] = home.world(a, b);
				const int i = t.at(home.x + int(Numeric::floor(x)), home.y + int(Numeric::floor(y)));
				return clearGround(map, t.remainderX(i), i / t.w) && map.isResourceAllowed(t.remainderX(i), i / t.w, type);
			});
			if (everywhere)
				tiles.push_back({Numeric::hypot(a - u * L.homeRadius, b - v * L.homeRadius), a, b});
		}
	std::sort(tiles.begin(), tiles.end());
	std::vector<std::array<double, 2>> places;
	for (const auto &tile : tiles)
		places.push_back({tile[1], tile[2]});
	return places;
}

// One patch of every home's kit: the same `count` tiles in each, or on the tiniest maps, where no home
// has ground to give up for another's coast, the nearest in each. Returns how many the least home got.
int plantHomePatch(GenerationMap &map, const Layout &L, double u, double v, int type, int count, double woodRoom)
{
	const Torus &t = L.t;
	std::vector<std::vector<Home>> groups{L.homes};
	if (L.homeRadius < kWantedHome)
	{
		groups.clear();
		for (const Home &home : L.homes)
			groups.push_back({home});
	}
	int least = count;
	for (const std::vector<Home> &homes : groups)
	{
		const std::vector<std::array<double, 2>> tiles = commonHomeTiles(map, L, homes, u, v, type, woodRoom);
		const int placed = std::min(count, int(tiles.size()));
		least = std::min(least, placed);
		for (const Home &home : homes)
			for (int j = 0; j < placed; ++j)
			{
				const auto [x, y] = home.world(tiles[j][0], tiles[j][1]);
				const int i = t.at(home.x + int(Numeric::floor(x)), home.y + int(Numeric::floor(y)));
				map.setResourceByIndex(t.remainderX(i), i / t.w, type, 1);
			}
	}
	return least;
}

// The commons' resources, patch by patch, and the islets'.
void stockCommons(GenerationMap &map, const Layout &L, const ContestedCommonsOptions &o, GenerationContext &context)
{
	const Torus &t = L.t;
	const std::vector<int> clump = fractalNoise(t.w, t.h, 9, 2, context.stream("contested-commons-clumps"));
	const auto tileAt = [&](int i) { return std::pair<int, int>{t.remainderX(i), i / t.w}; };
	const auto free = [&](int i, int type)
	{
		const auto [x, y] = tileAt(i);
		return clearGround(map, x, y) && map.isResourceAllowed(x, y, type);
	};
	for (size_t p = 0; p < L.patches.size(); ++p)
	{
		const Patch &patch = L.patches[p];
		if (patch.heart < 0)
			continue;
		const int hx = t.remainderX(patch.heart), hy = patch.heart / t.w;
		if (patch.role == Role::Grain || patch.role == Role::Copse)
		{
			const int type = patch.role == Role::Grain ? WHEAT : WOOD;
			const int amount = patch.role == Role::Grain ? o.wheat : o.wood;
			std::vector<std::pair<double, int>> tiles;
			for (int i : patch.ground)
				if (free(i, type))
				{
					// A field fills out from its heart, a copse stands in clumps with ways between.
					const double noise = clump[i] / 65536.0;
					const double middle = Numeric::sqrt(double(t.dist2(hx, hy, t.remainderX(i), i / t.w))) / std::max(1.0, patch.room);
					tiles.push_back({type == WHEAT ? middle + 0.5 * noise : noise + 0.2 * middle, i});
				}
			std::sort(tiles.begin(), tiles.end());
			const double fill = std::min(0.95, (type == WHEAT ? kGrainFill : kCopseFill) * Numeric::sqrt(amount / 100.0));
			for (int j = 0; j < int(tiles.size() * fill); ++j)
				map.setResourceByIndex(t.remainderX(tiles[j].second), tiles[j].second / t.w, type, 1);
		}
		else if (patch.role == Role::Orchard)
		{
			// Rows of trees, two in every four tiles of every third row, nearest the heart first.
			std::vector<std::pair<int, int>> trees;
			for (int i : patch.ground)
			{
				const int dx = t.offsetX(hx, t.remainderX(i)), dy = t.offsetY(hy, i / t.w);
				// Past what single rows hold, each row doubles.
				const int row = ((dy % 3) + 3) % 3;
				if (((dx % 4) + 4) % 4 < 2 && row < 2 && free(i, CHERRY))
					trees.push_back({dx * dx + dy * dy + row * 100000, i});
			}
			std::sort(trees.begin(), trees.end());
			const int wanted = o.fruit == 0 ? 0 : std::clamp(int(patch.ground.size() * kOrchardShare * o.fruit / 100), 3, 400);
			for (int j = 0; j < std::min(wanted, int(trees.size())); ++j)
			{
				const int i = trees[j].second;
				// With all three in one orchard, each has a third of the rows.
				const int row = int(Numeric::floor(t.offsetY(hy, i / t.w) / 3.0));
				map.setResourceByIndex(t.remainderX(i), i / t.w, CHERRY + (patch.fruit >= 0 ? patch.fruit : ((row % 3) + 3) % 3), 1);
			}
		}
		else if (patch.role == Role::Quarry)
		{
			const int stone = o.stone == 0 ? 0 : std::max(2, int(Numeric::lround((p == 0 ? kGreatQuarry : kSmallQuarry) * o.stone / 100.0)));
			const int reach = int(patch.room) + 2;
			std::vector<KitSeed> seeds;
			for (int side = 0; side < 3; ++side)
			{
				const ShapePoint q = polarPoint(hx, hy, patch.room * 0.45, side * 2 * kPi / 3 + 0.5 * p);
				seeds.push_back({int(Numeric::lround(q.x)), int(Numeric::lround(q.y)), reach});
			}
			int placed = 0;
			for (int side = 0; side < 3 && stone > 0; ++side)
				placed += plantQuarryFaces(map, t, {seeds[side]}, stone * (side + 1) / 3 - stone * side / 3,
										   [&](int i) { return L.patchOf[i] == int(p) && free(i, STONE); });
			context.telemetry.measure("contested-commons.quarry.stone", placed, int(p));
		}
	}
	for (int islet : L.islets)
	{
		const int x = t.remainderX(islet), y = islet / t.w;
		const auto open = [&](int i) { return L.land[i] == int(L.homes.size()) + 1; };
		growPatchesNear(map, t, x - 2, y - 1, 5, STONE, o.stone > 0 ? 3 : 0, [&](int i) { return open(i) && t.offsetX(x, t.remainderX(i)) < 0 && free(i, STONE); });
		growPatchesNear(map, t, x + 3, y + 1, 5, WOOD, o.wood > 0 ? 8 : 0, [&](int i) { return open(i) && t.offsetX(x, t.remainderX(i)) > 0 && free(i, WOOD); });
	}
	seedAlgae(map, context, t, "contested-commons-algae", o.algae, AlgaeBand::shallows(1, 9, 600).thriving(0.6));
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "contested-commons layout";
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	for (int k = 0; k < teams; ++k)
		game.addTeam();
	writeVertices(map, L.terrain);

	context.stage = "contested-commons colonies";
	const auto homeMask = [&](int team)
	{
		std::vector<unsigned char> ground(size_t(n), 0);
		for (int i = 0; i < n; ++i)
			ground[i] = L.land[i] == team && map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
		return ground;
	};
	const auto anchor = [&](int team) { return MapGeneratorPoint(L.homes[team].x - 2, L.homes[team].y - 2); };
	if (!settleColonies(game, context, "contested-commons-starts", homeMask, anchor))
		return false;

	context.stage = "contested-commons kits";
	const ContestedCommonsOptions o(context.request);
	// A small home keeps more of its ground to build on.
	const double area = kPi * L.homeRadius * L.homeRadius * std::clamp(L.homeRadius / 16, 0.5, 1.0);
	const double woodRoom = o.ditches && L.homeRadius >= kDitchedHome ? copseRoom(o.homeCrops) * L.homeRadius + 1 : 0;
	const int stone = plantHomePatch(map, L, 0.05, -0.72, STONE, std::max(2, int(area * 0.005)), woodRoom);
	// Crops never take more than this share of the ground that can hold them, divided as they were asked for.
	const double most = L.homeRadius < kSmallHome ? kSmallHomeCropsMost : kHomeCropsMost;
	const double ground = double(commonHomeTiles(map, L, L.homes, 0, 0, WHEAT, 0).size());
	const double asked = area * (0.10 + 0.08) * o.homeCrops / 100;
	const double eased = std::min(1.0, ground * most / std::max(1.0, asked)) * area * o.homeCrops / 100;
	const double crops = L.homeRadius >= kWantedHome ? eased : area * o.homeCrops / 100;
	int wood = 0, wheat = 0;
	const auto plantWheat = [&] { wheat = plantHomePatch(map, L, -0.55, -0.42, WHEAT, std::max(12, int(crops * 0.10)), woodRoom); };
	const auto plantWood = [&] { wood = plantHomePatch(map, L, kCopseU, kCopseV, WOOD, std::max(8, int(crops * 0.08)), woodRoom); };
	// Where the two meet, a tiny home goes without wood before it goes without food.
	if (L.homeRadius < kWantedHome)
		plantWheat(), plantWood();
	else
		plantWood(), plantWheat();
	context.telemetry.measure("contested-commons.home.stone", stone);
	context.telemetry.measure("contested-commons.home.wheat", wheat);
	context.telemetry.measure("contested-commons.home.wood", wood);
	context.stage = "contested-commons resources";
	stockCommons(map, L, o, context);
	// Tiny homes lean on the ground beyond their landings for room; elsewhere this changes nothing.
	openStartsBuriedByResources(game, context);
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	const GenerationMap &map = game.map;
	if (const std::string mismatch = designMismatch(L, map, "contested commons"); !mismatch.empty())
		return mismatch;
	const ContestedCommonsOptions o(context.request);
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	if (const std::string floor = startingFloorFailure(map, teams); !floor.empty())
		return floor;
	if (L.farthestWalk > L.nearestWalk * kWalkRatio + kWalkSlack)
		return "One colony walks " + std::to_string(L.farthestWalk) + " tiles for the commons' goods, another " +
			   std::to_string(L.nearestWalk) + ".";
	const auto at = [&](int i)
	{ return "(" + std::to_string(t.remainderX(i)) + ", " + std::to_string(i / t.w) + ")"; };
	const std::vector<std::vector<int>> workers = unitTilesByTeam(map, teams);
	const std::vector<unsigned char> none(n, 0);
	std::vector<unsigned char> openings(n, 0);
	int coves = 0;
	for (int i = 0; i < n; ++i)
	{
		openings[i] = L.landings[i] || L.coves[i];
		coves = std::max(coves, L.coves[i]);
	}
	const auto outside = [&](int i) { return !L.commons[i]; };
	// A causeway and its landing with a building on every tile that takes one.
	std::vector<unsigned char> builtOver(n, 0);
	for (int i = 0; i < n; ++i)
		builtOver[i] = (L.causeways[i] || L.landings[i]) &&
					   map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
	for (int k = 0; k < teams; ++k)
	{
		const std::string colony = "Colony " + std::to_string(k);
		if ((leakWithShut(map, t, workers[k], none, false, outside) >= 0) != o.causeways)
			return colony + (o.causeways ? " cannot walk to the commons." : " can walk to the commons without a causeway.");
		if (const int leak = leakWithShut(map, t, workers[k], L.causeways, false, outside); leak >= 0)
			return colony + " walks to the commons without a causeway, at " + at(leak) + ".";
		if (const int leak = !o.cliffs ? -1
									   : leakWithShut(map, t, workers[k], openings, true,
													  [&](int i) { return !L.commons[i] || openings[i]; });
			leak >= 0)
			return colony + " can swim to the commons past its cliffs, at " + at(leak) + ".";
		if (!o.causeways)
			continue;
		if (leakWithShut(map, t, workers[k], builtOver, false, outside) < 0)
			return colony + "'s causeway can be built shut.";
		std::vector<unsigned char> neighbour(n, 0);
		for (int i : workers[(k + 1) % teams])
			neighbour[i] = 1;
		if (teams > 1 && leakWithShut(map, t, workers[k], none, false, [&](int i) { return !neighbour[i]; }) < 0)
			return colony + " cannot walk to the next colony.";
	}
	// Every home has the same crops and stone.
	std::vector<std::array<int, 3>> kits(size_t(teams), {0, 0, 0});
	for (int i = 0; i < n; ++i)
		if (L.land[i] >= 0 && L.land[i] < teams)
		{
			const int type = map.getResource(t.remainderX(i), i / t.w).type;
			std::array<int, 3> &kit = kits[L.land[i]];
			kit[0] += type == WHEAT;
			kit[1] += type == WOOD;
			kit[2] += type == STONE;
		}
	// On the tiniest maps the relief for a cramped start may have cleared some.
	for (int k = 1; k < teams && L.homeRadius >= kWantedHome; ++k)
		if (kits[k] != kits[0])
			return "Colony " + std::to_string(k) + "'s home is not stocked like colony 0's.";
	// With the ditches dug, no field or copse can grow out of its own patch, nor a home's wood reach its field.
	if (o.ditches)
	{
		std::vector<int> grown(n, -1), queue;
		for (int i = 0; i < n; ++i)
		{
			const int type = map.getResource(t.remainderX(i), i / t.w).type;
			if (L.patchOf[i] < 0 || (type != WHEAT && type != WOOD))
				continue;
			// The relief for a cramped start may plant a little on open ground, which has no ditch.
			if (const Role role = L.patches[L.patchOf[i]].role; role != Role::Grain && role != Role::Copse)
				continue;
			grown[i] = L.patchOf[i];
			queue.push_back(i);
		}
		for (size_t head = 0; head < queue.size(); ++head)
		{
			const int i = queue[head];
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int j = t.at(t.remainderX(i) + dx, i / t.w + dy);
					if (grown[j] >= 0 || !map.terrainPropertiesAt(t.remainderX(j), j / t.w).resourcesGrow)
						continue;
					if (L.patchOf[j] >= 0 && L.patchOf[j] != grown[i] && !L.border[j])
						return "Crops can spread from patch " + std::to_string(grown[i]) + " to patch " +
							   std::to_string(L.patchOf[j]) + ", at " + at(j) + ".";
					grown[j] = grown[i];
					queue.push_back(j);
				}
		}
		std::vector<unsigned char> woods(n, 0);
		queue.clear();
		for (int i = 0; i < n && L.homeRadius >= kDitchedHome; ++i)
			if (L.land[i] >= 0 && L.land[i] < teams && map.getResource(t.remainderX(i), i / t.w).type == WOOD)
			{
				woods[i] = 1;
				queue.push_back(i);
			}
		for (size_t head = 0; head < queue.size(); ++head)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int j = t.at(t.remainderX(queue[head]) + dx, queue[head] / t.w + dy);
					if (woods[j] || !map.terrainPropertiesAt(t.remainderX(j), j / t.w).resourcesGrow)
						continue;
					if (map.getResource(t.remainderX(j), j / t.w).type == WHEAT)
						return "A home's wood can spread to its field, at " + at(j) + ".";
					woods[j] = 1;
					queue.push_back(j);
				}
	}
	// Every cove lets a swimmer inland by itself.
	for (int c = 1; c <= coves; ++c)
	{
		std::vector<unsigned char> others(n, 0);
		for (int i = 0; i < n; ++i)
			others[i] = openings[i] && L.coves[i] != c;
		if (leakWithShut(map, t, workers[0], others, true, [&](int i) { return !L.commons[i] || openings[i]; }) < 0)
			return "Cove " + std::to_string(c) + " lets no swimmer inland.";
	}
	for (int i = 0; i < n; ++i)
		if (map.vertexTerrainAt(t.remainderX(i), i / t.w) != L.terrain[i])
			return "The ground at " + at(i) + " is not as designed.";
	return "";
}
} // namespace

ContestedCommonsOptions::ContestedCommonsOptions(const GenerationRequest &r)
	: homeSize(r.option("home-island-size")), commonsSize(r.option("commons-size")),
	  moatWidth(r.option("moat-width")), causewayWidth(r.option("causeway-width")),
	  homeDesign(r.option("home-design")), causeways(r.option("moat-bridges") != 0), homeCrops(r.option("home-crops")),
	  centre(r.option("commons-centre")), patchSize(r.option("patch-size")),
	  waviness(r.option("patch-waviness")), openGround(r.option("open-ground")),
	  quarries(r.option("quarries")), orchards(r.option("orchards")), ponds(r.option("ponds")),
	  pondSize(r.option("pond-size")), fertility(r.option("field-fertility")),
	  loops(r.option("lane-loops")), coves(r.option("coves")), islets(r.option("islets")),
	  lanes(r.option("paved-lanes") != 0), ditches(r.option("ditches") != 0),
	  cliffs(r.option("cliff-coast") != 0),
	  jaggedCoasts(r.option("jagged-coasts") != 0), wheat(r.option("wheat-amount")),
	  wood(r.option("wood-amount")), stone(r.option("stone-amount")), algae(r.option("algae-amount")),
	  fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition contestedCommonsDefinition()
{
	return {
		"contested-commons",
		9,
		"Contested commons",
		6, // 6: about 25 algae tiles a colony
		false,
		// The home islands' size, 25 being the size the map is balanced at; the commons' and the moat's
		// as percentages of a home's radius. Crowded maps shrink all three.
		{GeneratorControl{"home-island-size", "Home island size", 20, 35, 5, 25, ControlGroup::Terrain}
			 .withSearchRange(25, 35),
		 GeneratorControl{"commons-size", "Commons size", 250, 500, 50, 400, ControlGroup::Terrain}
			 .withSearchRange(350, 450),
		 GeneratorControl{"moat-width", "Moat width", 20, 50, 5, 35, ControlGroup::Terrain}
			 .withSearchRange(25, 40),
		 // Every colony has one causeway now; old requests still name the count.
		 GeneratorControl{"bridge-count", "Bridge count", 1, 5, 1, 3, ControlGroup::Layout}
			 .withSearchValues({3})
			 .asRetired(),
		 // Off, nothing crosses the moat and the commons is reached by swimming.
		 GeneratorControl::toggle("moat-bridges", "Moat bridges", true, ControlGroup::Layout)
			 .withSearchValues({1}),
		 GeneratorControl{"causeway-width", "Causeway width", 3, 7, 1, 3, ControlGroup::Layout}
			 .withSearchRange(3, 5),
		 GeneratorControl::choice("home-design", "Home design", {"Random", "Cove", "Spring", "Brook"}, 0,
								  ControlGroup::Layout)
			 .withSearchValues({0}),
		 GeneratorControl{"home-crops", "Home crops", 50, 150, 25, 100, ControlGroup::Resources}
			 .withSearchRange(75, 150),
		 // What stands on the middle patch.
		 GeneratorControl::choice("commons-centre", "Commons centre",
								  {"Random", "Quarry", "Lake", "Orchard", "Open ground"}, 0, ControlGroup::Layout)
			 .withSearchValues({0}),
		 GeneratorControl{"patch-size", "Patch size", 50, 200, 25, 100, ControlGroup::Layout}
			 .withSearchRange(75, 150),
		 GeneratorControl{"patch-waviness", "Waviness", 0, 60, 10, 40, ControlGroup::Layout}
			 .withSearchRange(20, 50),
		 // The share of the patches left open to build on, as a percentage.
		 GeneratorControl{"open-ground", "Open ground", 0, 60, 5, 20, ControlGroup::Layout}
			 .withSearchRange(10, 35),
		 // Counts of patches, the middle one included; none takes more than three patches in ten.
		 GeneratorControl{"quarries", "Quarries", 0, 6, 1, 2, ControlGroup::Layout}
			 .withSearchRange(1, 4),
		 GeneratorControl{"orchards", "Orchards", 0, 6, 1, 3, ControlGroup::Layout}
			 .withSearchRange(2, 5),
		 GeneratorControl{"ponds", "Ponds", 0, 6, 1, 2, ControlGroup::Layout}.withSearchRange(1, 4),
		 GeneratorControl{"pond-size", "Pond size", 50, 175, 25, 100, ControlGroup::Terrain}
			 .withSearchRange(75, 150),
		 // How much of each grain patch is loam, whose crops regrow away from water.
		 GeneratorControl{"field-fertility", "Fertility", 0, 100, 25, 50, ControlGroup::Terrain}
			 .withSearchRange(25, 75),
		 GeneratorControl::toggle("paved-lanes", "Paved roads", true, ControlGroup::Layout)
			 .withSearchValues({1}),
		 // The chance that a border no lane needs is paved as well.
		 GeneratorControl{"lane-loops", "Loops", 0, 100, 10, 10, ControlGroup::Layout}
			 .withSearchRange(0, 40),
		 // Mud round every field and copse, which holds its crop in.
		 GeneratorControl::toggle("ditches", "Ditches", true, ControlGroup::Terrain).withSearchValues({1}),
		 // Coves between each two landings (more with one or two colonies), and the cliffs they break.
		 GeneratorControl{"coves", "Coves", 0, 3, 1, 1, ControlGroup::Terrain}.withSearchRange(1, 2),
		 GeneratorControl::toggle("cliff-coast", "Cliff walls", true, ControlGroup::Terrain)
			 .withSearchValues({1}),
		 // To each colony, where every colony's fit.
		 GeneratorControl{"islets", "Islets", 0, 2, 1, 1, ControlGroup::Terrain}.withSearchRange(0, 2),
		 // Off, the home islands and the commons are smooth rounds.
		 GeneratorControl::toggle("jagged-coasts", "Jagged coastlines", true, ControlGroup::Terrain)
			 .withSearchValues({0, 1}),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		nullptr,
		validateWorld,
		{"terrain:natural", "style:expansion", "water:dominant", "land:connected",
		 "access:chokepoints", "homes:defined", "center:prize", "fruit:central",
		 "vegetation:moderate", "economy:balanced", "layout:radial", "feature:lakes",
		 "feature:ocean", "feature:islands", "feature:cliffs", "feature:orchard",
		 "feature:farmland", "feature:roads", "feature:causeways"}};
}
