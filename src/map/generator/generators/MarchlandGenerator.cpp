// SPDX-License-Identifier: GPL-3.0-or-later
#include "MarchlandGenerator.h"
#include "Contact.h"
#include "DesignCache.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Grid.h"
#include "Climates.h"
#include "Homes.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Points.h"
#include "Regions.h"
#include "Relief.h"
#include "Rock.h"
#include "Resources.h"
#include "Rivers.h"
#include "Roads.h"
#include "Settlements.h"
#include "Solve.h"
#include "Sketch.h"
#include "Territories.h"
#include "Topology.h"
#include "Walls.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
using namespace MapGeneration;

// Marchland (id "marchland", legacy id 61) draws private homelands, dry crop-containment
// collars and expandable commons. Fruit groves with nearby quarries form contested prizes.
// The solver chooses prize sites using walking costs on the drawn terrain: each prize should
// have at least two nearby contenders, and colonies should contest similar numbers of prizes.
// It does not equalise every colony's walk to every prize or guarantee balanced games.
//
// Territory, lake and home construction use the shared toolkit. Only prize selection is annealed;
// cached colony cost fields make each proposal a table lookup. Levelling controls search effort,
// with zero leaving a random selection and relaxing only the final rope-balance checks.
// See docs/map-generators/marchland.md for the play contract and measured limitations.
//
// GAME RULES IT LEANS ON (docs/map-generators/game-rules-for-map-design.md):
// - Fruit is a weapon: it wins hungry enemy units over to your inns. Putting every fruit tree on
//   the rope is what makes the rope worth pulling.
// - Stone never runs out, so the prize quarries are permanent strategic ground, not a resource that
//   runs dry and stops mattering halfway through the game.
// - Resources block walking and building, so the prize groves are open clumps rather than a wall,
//   and the march is otherwise kept clear: it is ground to fight over, not ground to hack through.
// - Grass may not touch water, so layBeaches runs before any deposit is placed.
namespace
{

// A grove prize: this many fruit trees at 100 per cent of the fruit slider, planted every other
// tile.
constexpr int kGroveFruit = 15;
/// A quarry prize: a face of permanent stone, this many tiles at 100 per cent of the stone slider,
/// about twice a home's own quarry.
constexpr int kQuarryStone = 24;
/// An oasis prize: a pond in the march, this many vertices across its radius, with wheat round it
/// out to the field's radius in tiles. The pond keeps the wheat growing back, so it is food that
/// does not run out, in country that otherwise grows little.
constexpr double kOasisPond = 3.2;
constexpr int kOasisField = 4;
/// What a prize is. Every seed strings a mix unless the lobby names one kind: groves are half the
/// rope, since fruit is the weapon the rope is named for, and quarries and oases share the rest.
enum PrizeKind
{
	kGrove = 0,
	kQuarry = 1,
	kOasis = 2,
	kPrizeKinds = 3
};
constexpr PrizeKind kPrizeMix[] = {kGrove, kQuarry, kGrove, kOasis};
constexpr const char *kPrizeNames[] = {"grove", "quarry", "oasis"};
// The grass clearing kept round every prize in the dry march: enough for the grove, the quarry
// beside it and room to fight over both.
constexpr int kPrizeClearing = 8;
// How far apart two prizes must stand. Prizes in a huddle are one prize, so the rope wants them
// spread - but the demand has to give way as more of them are asked for, or a long rope simply
// cannot be strung and the last few beads end up wherever there was room rather than where the
// search wanted them. Six prizes is the figure the share is quoted for; twice as many get half the
// separation, and it is never more than a quarter of the short side nor less than kLeastPrizeGap.
constexpr double kPrizeGapShare = 0.16;
constexpr int kPrizeGapPrizes = 6;
constexpr int kLeastPrizeGap = 20;
// Room a prize needs around it: its grove, its quarry, and ground to fight on. Measured as
// clearance, so this is half the width of the march at that point; the march control's own minimum
// is set to match, because a march too narrow to hold a prize is a map with no rope.
constexpr int kPrizeRoom = 4;
// How far in from the march a swarm sits, and the slack the search for that site is allowed.
constexpr int kHomeDepth = 16, kHomeDepthSpread = 28, kHomeRoom = 5;
/// On a small homeland the depth is this share of its radius instead, never less than the least,
/// and the swarm settles for less room when it must.
constexpr double kHomeDepthShare = 0.45;
constexpr int kLeastHomeDepth = 6, kLeastHomeRoom = 3;
// The nominal home radius the shared kit layout is scaled from (Homes.h); a territory is not round,
// so this is only the reach the kit's seeds are spread over.
constexpr double kKitRadius = 18;
// How the country's own crops are laid: the share of a territory's ground under each, and the
// starter kit every colony gets whatever the sliders say.
constexpr double kWoodOfFarmed = 0.75;
// How coarse the fields are. Finer than the 24 steps a colony's catchment is reckoned over, so that
// every colony has some of both crops within reach whatever its share of the homeland looks like.
constexpr int kFieldGrain = 12;
// The clear town round every swarm that the country's ambient fields keep out of. Wide enough for
// a colony to build in and no wider: a colony's catchment is reckoned 24 steps out, so a town of 17
// left the fields starting almost at the edge of it and what a colony had to farm came down to
// whatever happened to fall in a seven-tile ring. Wood then varied between colonies by more than it
// varied between generators.
constexpr double kTownRadius = 14;
/// The paved square at the middle of that town, as a radius in vertices round the swarm.
constexpr double kTownSquare = 4.5;
constexpr int kKitWheat = 22, kKitWood = 18, kKitQuarry = 2;
// How far from its kit a colony's own quarry may be sought before the colony is given up on, and
// how near its swarm the home lake must end up.
constexpr int kQuarryReach = 26;
constexpr int kPondReach = 30;
// Every colony's private lake: its size in tiles, how clear of the homeland's edge and its swarm it
// keeps, and how far out from the swarm it may be sought. The size is the same for everyone, which
// is the whole point of it.
/// How far a colony is jostled off the spread that chose it, as a share of the spacing between
/// colonies (the side of a colony's equal share of the map). As a share of the map's own side it
/// threw crowded colonies into each other, and the most crowded colony sets everyone's homeland.
///
/// There is deliberately no recentreSites pass here, though the toolkit has one and most maps want
/// it: walking a site to the middle of its own ground is the exact opposite of this jostle, and it
/// puts back the regular lattice the jostle exists to break.
constexpr double kSiteJostle = 0.2;
/// How near another colony's site a jostle may bring one, as a share of that spacing, and how
/// many spreads are tried.
constexpr double kSiteApart = 0.7;
constexpr int kSpreadTrials = 6;
/// How much of its fair share of the map a colony keeps as its own homeland, as a percentage, drawn
/// per seed. The rest of the country is commons: expansion ground, battlefield and the rope. At the
/// low end the colonies are islands of farm in a wide shared country; at the high end they are
/// neighbours with a march between them.
constexpr double kHomelandLeast = 18, kHomelandMost = 58;
/// How far either side of the march control's setting a seed may draw its homeland share.
constexpr double kHomelandDraw = 6;
/// The least gap left between two homelands whatever their share: room for a prize and its fight.
constexpr int kLeastMarch = 16;
/// How far the coarse field stretches a homeland's reach, in 64ths of the distance (so 48 lets the
/// far side of a lobe lie about twice as far out as the back of a bay), and how many of its
/// periods cross the map's short side.
constexpr int kHomelandLobes = 48, kHomelandLobePeriods = 7;
/// How densely a homeland is farmed, drawn per seed. This is also what tells a homeland apart from
/// the commons at a glance: the commons is planted to a fixed light share, so the further this is
/// drawn above it the more sharply a colony's own country reads against the open ground.
constexpr double kFarmedLeast = 13, kFarmedMost = 42;
/// How many steps' worth of the relief field the edge of a homeland may wander by, drawn per seed:
/// at the low end a compact country, at the high end one that follows the valleys.
constexpr double kRaggedLeast = 2.0, kRaggedMost = 16.0;
/// How coarse the fraying field is: a few tiles, so a homeland's edge breaks up along its length
/// rather than being shifted bodily.
constexpr int kFrayPeriod = 9;
/// The river, when a seed draws one (Rivers.h). How many beds are drawn and scored before one is
/// laid: the route is the part of a landform that construction cannot settle on its own, because
/// whether a bed is a good one depends on where the homelands and their lakes already are. Few
/// enough that every candidate is scored outright rather than annealed - a search over fourteen
/// things is a search that should have been a loop.
constexpr int kRiverBeds = 14;
/// The bed itself, in terrain vertices: wide enough that no unit steps over it, even diagonally.
/// The wander is a share of the side the bed crosses, and it has to be read against that side: at
/// 0.17 over 256 tiles the beds came out as canals, which is the ruled line the head of Rivers.h
/// argues a positional constraint would give. A fourth harmonic wrinkles the long bends.
constexpr double kRiverHalfWidth = 2.6, kRiverWander = 0.30, kRiverSwell = 0.35;
/// Tiles between centre-line points, and how many harmonics the meander is built from.
constexpr double kBedPointStep = 2.0;
constexpr int kBedHarmonics = 4;
/// The sand of a ford, and how near the bed's radius it reaches across.
constexpr double kFordHalfWidth = 2.0, kFordReach = 2.5;
/// How far apart candidate fords stand, in centre-line points. A river crossed every few tiles is
/// not a river; this keeps the crossings far enough apart to be worth choosing between.
constexpr int kFordApart = 14;
/// How far past the bed a bank is read when looking for somewhere to ford.
constexpr double kBankReach = 2.0;
/// Crossings per colony. Rejoining the banks takes as few as one, and a river forded only that far
/// is a wall: measured at 512x512 it left one colony contesting five prizes and another one, which
/// is this map's own rope check failing. The rope wants the march to stay one fighting ground, so
/// the bed is crossed often enough to route a war rather than stop it.
constexpr int kFordsPerColony = 2;
/// What a bed is scored on. The bed is chosen before the homelands are claimed, and the homelands
/// then keep clear of it, so it lies in the commons by construction; all that is left to score is
/// where it runs between the colonies. A bed that crowds a colony's site leaves that colony no
/// country, which is not a tradeable cost, so it is priced out of reach of the other term: a
/// candidate that crowds anyone never wins. After that the bed should pass as near one colony as
/// another, so the water is nobody's in particular.
///
/// Revision 4 cut the river after the homelands and refused any bed less than 45% in the commons,
/// which left a river on about three seeds in ten and none at all on crowded country.
constexpr double kBedTownWeight = 1000, kBedEvenWeight = 40;
/// How near a site a bed may pass, as a share of the radius of the homeland the seed asked for,
/// and the grass a homeland keeps between itself and the bank.
constexpr double kBedKeepOut = 0.55;
constexpr int kRiverVerge = 5;
/// A river that leaves the most crowded colony less than this share of the homeland it was
/// promised is refused, and the seed takes another landform.
constexpr double kRiverLeastHomeland = 0.75;
/// Every landform but the river stands in the commons, this far beyond the collar of any homeland.
constexpr int kLandformVerge = 3;
/// The range: a band of the relief field's contour at `kRangeLevel` percent of the commons' height,
/// wide enough to take `kRangeShare` percent of the commons, broken into separate ridges by a
/// second field that opens `kRangeGaps` percent of it. wallRanges then drops what is too thin to be
/// a wall and cuts a pass wherever ground would be closed off.
constexpr int kRangeLevel = 55, kRangeShare = 13, kRangeGaps = 16, kRangeGapPeriod = 30;
constexpr int kRangePassRadius = 2, kRangePocket = 120, kRangePocketShare = 400, kRangeLeastPocket = 30;
/// The talus at the foot of the range: always the inner width in tiles, and out to the outer where
/// the fray field passes the cut.
constexpr int kTalusInner = 1, kTalusOuter = 2, kTalusCut = 36000;
/// The least rock, in ten-thousandths of the map, for a seed to count as having a range.
constexpr int kRangeLeastShare = 60;
/// The lake chain: water along the fronts between homelands, where a field is high enough. The
/// wettest `kChainWet` percent of the front floods, out to between `kChainLeast` and `kChainMost`
/// tiles either side of the bisector, widest where the field is highest, so each lake tapers to the
/// land neck that parts it from the next.
constexpr int kChainWet = 55, kChainPeriod = 20, kChainSmallest = 40;
constexpr double kChainLeast = 1.5, kChainMost = 7.0;
constexpr int kChainLeastShare = 60;
/// The forest belt: the fronts under wood, `kBeltReach` tiles either side of the bisector, with
/// `100 - kBeltWooded` percent of it left as glades (by a field `kBeltPeriod` tiles coarse) and
/// the wooded part planted to `kBeltCover` percent.
constexpr int kBeltReach = 11, kBeltWooded = 62, kBeltPeriod = 14, kBeltCover = 88;
/// The dry collar between a homeland and the commons. Thin on purpose: it is there to stop a farm
/// creeping out into ground that should be taken rather than grown into, not to wall the map off.
constexpr int kCollarWidth = 6;
/// What the commons carries of its own, as a share of its ground: enough to be worth settling out
/// into, well short of what a homeland grows.
constexpr int kCommonsWheat = 9, kCommonsWood = 8;
// The least ground a colony's homeland needs: a town, a lake, a farm and a door onto the march.
//
// Set from where the late failures actually start, because the whole point of the figure is to
// refuse early instead of failing late, and at 2600 it did not. Ten to twelve seeds per cell: at
// 2730 tiles a colony (128x128 with 6, 64x256 with 6, 128x256 with 12) only a third to a half of
// seeds finish, and at 2978 (128x256 with 11) a fifth, almost always because a homeland ends up
// with no water beside it to regrow a crop from. At 3276 (128x128 with 5, 128x256 with 10) it is
// eight to twelve in twelve, which is the ordinary rate the lobby's retries already cover. So the
// floor sits between them rather than at the bottom of the range that technically fits.
//
// Revision 5 measured the cliff again once homelands were sized to the map: 2048 tiles a colony
// (64x64 with two, 128x64 with four, 128x128 with eight) made a valid map on every seed of 12 to
// 36, and 1820 (128x128 with nine) on eight of twelve, short of water again.
constexpr int kLeastHomelandTiles = 2000;
constexpr int kHomeLakeTiles = 110, kLakeGap = 3, kLakeFromSwarm = 7, kLakeReach = 22;
/// A small homeland's lake: a tile of lake for this many of homeland, never fewer than the least,
/// sought within a share of the homeland's radius, and the pond stamped when no lake will grow.
constexpr int kHomelandPerLakeTile = 22, kLeastHomeLakeTiles = 36, kLeastLakeReach = 11;
constexpr double kLakeReachShare = 0.65;
constexpr int kPondRadius = 3;
// How far from a swarm the march's own lakes are pushed back, so the private lake is the only water
// a colony farms beside.
constexpr double kHomeDryMargin = 26;
// What walking costs, for every measurement this map makes: open ground one, a crop three to cut
// through, and water, stone and buildings impassable. The solver and the validator share it, so the
// promise checked is the promise searched for.
constexpr StepCosts kWalk{1, 3, -1, -1, -1};
// What the finished world is held to: every prize a genuine front, and every colony a contender for
// the same number of prizes give or take kFrontTolerance.
//
// The second of those was first written as "every colony's mean walk to the whole rope is equal",
// and that was a mis-statement of the map rather than a hard target. With more than two colonies a
// colony is naturally near the prizes on its own fronts and far from the ones across the country,
// so the mean walk measures the shape of the map at least as much as the fairness of the rope: on a
// 4:1 map it came out 126 steps apart for reasons no arrangement of prizes could fix, and chasing
// it only moved the homelands about to no good end. What this map actually needs is that
// everybody has
// the same number of prizes they can fight for on equal terms, which is what this asks for and what
// the search delivers on every shape.
//
// Contest is a tolerance rather than an equality because the cost field the search used is not
// quite the one the finished map has: the prizes themselves are standing on it by then.
// Both scale with the map, because walking costs do: a fixed margin of 14 steps that is generous on
// a 256-tile map is far tighter than the ground can meet on a 512-tile one, where the same journey
// costs twice as much. Held fixed, it left two colonies on a 256 by 512 map with no contested
// ground at all to hang a rope on.
constexpr int kLeastContestMargin = 14;
constexpr int kFrontTolerance = 2;
/// What a step past one short of that tolerance costs the search, in fronts, when the contenders
/// are counted in the validator's band: the search keeps a step clear of what would refuse the map.
constexpr int kWideFrontWeight = 4;
// The margin a candidate site must already meet before the search will even consider it, chosen
// well inside the tolerance above so that the drift between the cost field the search used and the
// finished map's cannot carry a chosen site past it.
/// How near the nearest colony's walk another colony's has to come for it to count as a contender
/// for that prize, on a map of this size, and what the finished world is then held to.
int contestMargin(const Torus &t) { return std::max(kLeastContestMargin, (t.w + t.h) / 32); }
int contestTolerance(const Torus &t) { return 2 * contestMargin(t); }
// How heavily an unevenly shared rope counts against a less contested one, and how heavily a rope
// whose beads are not spread over everybody's fronts counts against both.
//
// The front term is what makes an elongated map work. Sharing by walking cost alone leaves the
// search free to pile several prizes onto one front and make the sums come out by distance, which
// on a long map means one colony borders half the rope and another borders none of it; four
// colonies on a 4:1 map failed the finished-world share check on both orientations that way. This
// counts, for each colony, the prizes it is one of the two nearest to, and asks for that to come
// out level. Its unit is prizes rather than steps, hence the much larger weight.
constexpr int kShareWeight = 4;
constexpr int kFrontWeight = 30;
// How many placements the rope search tries. A move is a table lookup, so this is microseconds.
constexpr int kRopeMoves = 24000;
constexpr double kRopeHeat[2] = {12.0, 0.05};

/// What the march is made of beyond open ground. Every seed draws one; the numbers are the
/// landform control's values.
enum Landform
{
	kNoLandform = 0,
	kRiver = 1,
	kRange = 2,
	kLakeChain = 3,
	kForestBelt = 4
};
constexpr const char *kLandformNames[] = {"none", "river", "range", "lake-chain", "forest-belt"};

struct Layout
{
	Torus t{1, 1};
	TerrainSketch terrain;
	std::vector<int> ownerOf;          // the colony whose homeland a tile is, or -1 for the march
	std::vector<unsigned char> march;  // the no-man's land the rope is strung through
	std::vector<unsigned char> ground; // the mainland: where everything happens
	std::vector<RegionHome> homes;
	double farmed = 0; // the share of a homeland under crops, drawn per seed
	std::int64_t homeland = 0; // the tiles every colony's homeland was given
	int landform = 0;         // which Landform the march carries, kNoLandform when none had room
	bool hasRiver = false;
	River river;              // the bed this seed drew, when it drew one
	std::vector<int> fords;   // the centre-line points it is crossed at
	std::vector<int> front;   // how much nearer a tile's nearest colony is than the next, 64 a tile
	std::vector<unsigned char> rock;  // the range's rock, as vertices
	std::vector<unsigned char> scree; // the talus at its foot, as tiles
	std::vector<unsigned char> belt;  // the tiles the forest belt is planted over
	std::string failure;
};

/// What the country thinks of a bed laid across it, before any of it is claimed, as named terms so
/// a seed's river can be read back as the brief it was chosen against (Objective, Solve.h).
Objective rateBed(const Torus &t, const std::vector<int> &sites, double keepOut,
				  const std::vector<unsigned char> &bed)
{
	std::vector<std::int64_t> nearest(sites.size(), std::numeric_limits<std::int64_t>::max());
	for (int i = 0; i < t.size(); ++i)
	{
		if (!bed[i])
			continue;
		for (size_t k = 0; k < sites.size(); ++k)
			nearest[k] = std::min<std::int64_t>(
				nearest[k], t.dist2(t.remainderX(sites[k]), sites[k] / t.w, t.remainderX(i), i / t.w));
	}
	int crowded = 0;
	double least = 1e18, most = 0;
	for (const std::int64_t d2 : nearest)
	{
		const double d = std::sqrt(double(d2));
		crowded += d < keepOut;
		least = std::min(least, d);
		most = std::max(most, d);
	}
	Objective score;
	score.add("town", kBedTownWeight, double(crowded));
	score.add("even", kBedEvenWeight, sites.empty() ? 0.0 : (most - least) / std::min(t.w, t.h));
	return score;
}

/// A river for this country, chosen before anybody claims a homeland: the bed is not something a
/// solver could find - see the head of Rivers.h for why a target on where the water goes buys a
/// blob or a ruled line and never a river - so it is drawn, closed and winding and the right width.
/// Which bed to cut is a handful of discrete options, exactly measurable, so it is scored outright.
/// Returns false when every bed crowds some colony's site.
bool chooseRiver(Layout &L, const std::vector<int> &sites, double keepOut,
				 GenerationContext &context, std::vector<unsigned char> &bed)
{
	const Torus &t = L.t;
	const RiverStyle style{kRiverHalfWidth, kRiverWander, kRiverSwell, kBedPointStep, kBedHarmonics};
	// Both ways across, since which way the country lies open is not known until the beds are
	// rated; the first way tried is the seed's, and wins a tie.
	const bool vertical = context.bounded("marchland-river", 2) != 0;
	const auto rate = [&](const River &, const std::vector<unsigned char> &water)
	{ return rateBed(t, sites, keepOut, water); };
	RiverChoice chosen =
		bestRiverAcross(t, context, "marchland-river", vertical, kRiverBeds, style, rate);
	RiverChoice other =
		bestRiverAcross(t, context, "marchland-river", !vertical, kRiverBeds, style, rate);
	if (other.found && (!chosen.found || other.score.total() < chosen.score.total()))
		chosen = std::move(other);
	if (!chosen.found || chosen.score.residual("town") != 0)
		return false;
	L.river = chosen.bed;
	bed = chosen.water;
	reportObjective(context.telemetry, "marchland.river.bed", chosen.score);
	return true;
}

/// The homelands: every colony's own country, the same size for all of them, with a march left
/// between any two. None of it is searched.
///
/// A tile's distance from a site is the straight line stretched by a coarse field and frayed by a
/// fine one, so a homeland has lobes and bays and a ragged edge. A colony claims the ground that is
/// nearer to it, by that measure, than to any other colony by at least the march; where two
/// homelands meet, the border is therefore the wavy bisector of that stretched distance, and where
/// they do not, the homeland ends at the size all of them share. Revision 4 grew territories by
/// walking steps and trimmed each to a core ranked by the walk, which drew every homeland as the
/// square of an eight-way flood and every shared border as a ruled line.
struct Reach
{
	std::vector<std::vector<std::int64_t>> of; // per colony, per tile, 64 to the tile
};

Reach measureReach(const Torus &t, const std::vector<int> &sites, std::int64_t ragged,
				   std::mt19937 &rng)
{
	const int n = t.size(), teams = int(sites.size());
	const std::vector<int> fray = fractalNoise(t.w, t.h, kFrayPeriod, 3, rng);
	const std::vector<int> lobes =
		fractalNoise(t.w, t.h, std::max(12, std::min(t.w, t.h) / kHomelandLobePeriods), 2, rng);
	Reach reach;
	reach.of.assign(teams, std::vector<std::int64_t>(n));
	for (int k = 0; k < teams; ++k)
	{
		const int sx = t.remainderX(sites[k]), sy = sites[k] / t.w;
		for (int i = 0; i < n; ++i)
			reach.of[k][i] =
				std::int64_t(std::sqrt(double(t.dist2(sx, sy, t.remainderX(i), i / t.w))) *
							 (64 - kHomelandLobes / 2 + double(lobes[i]) * kHomelandLobes / 65535)) +
				std::int64_t(fray[i]) * ragged / 65535;
	}
	return reach;
}

/// Claims the homelands. `barred` is ground nobody may claim (a river's bed and its banks), or
/// null. Sets L.ownerOf and L.front, and returns what each colony could have claimed and, in
/// `homeland`, the size they all got.
Territories partitionHomelands(Layout &L, const Reach &reach, const std::vector<int> &sites,
	double homelandShare, int marchWidth, const std::vector<unsigned char> *barred,
	std::int64_t &homeland)
{
	const Torus &t = L.t;
	const int n = t.size(), teams = int(sites.size());
	// What each colony may claim: ground nearer to it than to anyone else by the march. A border
	// moves one tile for 128 of the difference, so the march is 64 to the tile.
	const std::int64_t clear = std::int64_t(marchWidth) * 64;
	std::vector<std::vector<std::pair<std::int64_t, int>>> claim(teams);
	L.front.assign(n, 0);
	for (int i = 0; i < n; ++i)
	{
		int nearest = 0;
		std::int64_t next = std::numeric_limits<std::int64_t>::max();
		for (int k = 1; k < teams; ++k)
			if (reach.of[k][i] < reach.of[nearest][i])
				nearest = k;
		for (int k = 0; k < teams; ++k)
			if (k != nearest)
				next = std::min(next, reach.of[k][i]);
		L.front[i] = int(std::min<std::int64_t>(next - reach.of[nearest][i], 1 << 30));
		if (next - reach.of[nearest][i] >= clear && !(barred && (*barred)[i]))
			claim[nearest].push_back({reach.of[nearest][i], i});
	}
	// The same size for everyone: the share asked for, or what the most crowded colony can claim.
	Territories claimed;
	claimed.labels.assign(n, -1);
	homeland = std::int64_t(std::int64_t(n) * homelandShare) / (100 * teams);
	for (int k = 0; k < teams; ++k)
	{
		claimed.areas.push_back(int(claim[k].size()));
		homeland = std::min<std::int64_t>(homeland, std::int64_t(claim[k].size()));
		std::sort(claim[k].begin(), claim[k].end());
	}
	L.ownerOf.assign(n, -1);
	for (int k = 0; k < teams; ++k)
	{
		std::vector<unsigned char> own(n, 0);
		for (std::int64_t c = 0; c < homeland; ++c)
			own[claim[k][size_t(c)].second] = 1;
		// A lobe the fray or a river cut off from its site is not part of the country.
		if (!(barred && (*barred)[sites[k]]))
			own[sites[k]] = 1;
		const std::vector<int> walk = stepsFrom(t, tileMask(t, {sites[k]}), own);
		for (int i = 0; i < n; ++i)
			if (own[i] && walk[i] >= 0)
				L.ownerOf[i] = claimed.labels[i] = k;
	}
	return claimed;
}

bool placeHomelandHomes(Layout &L, int teams)
{
	const Torus &t = L.t;
	// Target a common depth inside each homeland; regionHome permits depth slack.
	for (int k = 0; k < teams; ++k)
	{
		std::vector<unsigned char> home(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			home[i] = L.ownerOf[i] == k;
		std::vector<int> door;
		for (int i = 0; i < t.size(); ++i)
		{
			if (!home[i])
				continue;
			const int x = t.remainderX(i), y = i / t.w;
			// The rim of the homeland, whatever lies beyond it. Asking specifically for a tile
			// touching the commons fails a homeland whose whole edge happens to be shore, which
			// bounding the homelands to a core made reachable: they are small enough now to sit
			// wholly against their own lake.
			for (const auto &step : kCardinalSteps)
				if (L.ownerOf[t.at(x + step[0], y + step[1])] != k)
				{
					door.push_back(i);
					break;
				}
		}
		if (door.empty())
		{
			L.failure = "A colony's homeland has no way out onto the march; use a bigger map or a "
						"narrower march.";
			return false;
		}
		// As deep as the homeland can afford: a small country keeps its swarm nearer its edge and
		// in less room rather than having no swarm at all.
		const int depth = std::clamp(
			int(kHomeDepthShare * std::sqrt(double(L.homeland) / kPi)), kLeastHomeDepth, kHomeDepth);
		RegionHome home_;
		for (int room = kHomeRoom; room >= kLeastHomeRoom && home_.site < 0; --room)
			home_ = regionHome(t, home, door, depth, kHomeDepthSpread, room);
		if (home_.site < 0)
		{
			L.failure = "A colony's homeland has no room for a swarm; use a bigger map, fewer "
						"colonies or a narrower march.";
			return false;
		}
		L.homes.push_back(home_);
	}

	return true;
}

void placeHomelandLakes(Layout &L, int teams, const std::vector<int> &relief,
	GenerationContext &context, std::vector<unsigned char> &water)
{
	const Torus &t = L.t;
	// Reserve dry space around homes before cutting their individual lakes.
	std::vector<unsigned char> townSeeds(t.size(), 0);
	for (const RegionHome &home : L.homes)
		townSeeds[home.site] = 1;
	const std::vector<unsigned char> dry = dilateRound(t, townSeeds, kHomeDryMargin);
	for (int i = 0; i < t.size(); ++i)
		if (dry[i])
			water[i] = 0;

	// Use a common lake-size target, scaled down with a small homeland. A constrained homeland may
	// receive less; record that fallback.
	const int lakeTiles =
		std::clamp(int(L.homeland / kHomelandPerLakeTile), kLeastHomeLakeTiles, kHomeLakeTiles);
	const int lakeReach = std::clamp(
		int(kLakeReachShare * std::sqrt(double(L.homeland) / kPi)), kLeastLakeReach, kLakeReach);
	std::vector<int> queued(t.size(), 0);
	for (int k = 0; k < teams; ++k)
	{
		std::vector<unsigned char> home(t.size(), 0), blocked(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
		{
			home[i] = L.ownerOf[i] == k;
			blocked[i] = L.ownerOf[i] != k;
		}
		const int sx = t.remainderX(L.homes[k].site), sy = L.homes[k].site / t.w;
		for (int dy = -kHomeRoom; dy <= kHomeRoom; ++dy)
			for (int dx = -kHomeRoom; dx <= kHomeRoom; ++dx)
				blocked[t.at(sx + dx, sy + dy)] = 1;
		const std::vector<int> depth = stepsFrom(t, tileMask(t, {L.homes[k].site}), home);
		const std::vector<int> room = stepsFrom(t, blocked);
		const int side = context.bounded("marchland-lakes", 2) ? 1 : -1;
		int grown = 0;
		// Either flank will do, and then a narrower gap round the lake: a colony with a small lake
		// in a tight corner still regrows its crops, and one with none does not.
		for (int gap = kLakeGap; gap >= 1 && grown == 0; --gap)
			for (const int flank : {side, -side})
				if (grown == 0)
					grown = growLakeBeside(
						t, water, depth, room, gap, lakeTiles, L.homes[k].site, L.homes[k].axis,
						flank, kLakeFromSwarm, lakeReach, [&](int i) { return relief[i] / 65535.0; },
						queued, k + 1);
		if (grown == 0)
		{
			// The last resort is a pond stamped on the roomiest of the colony's own ground near
			// its swarm, whatever side that is.
			int best = -1;
			for (int i = 0; i < t.size(); ++i)
				if (home[i] && depth[i] >= kLakeFromSwarm && depth[i] <= lakeReach &&
					(best < 0 || room[i] > room[best]))
					best = i;
			if (best >= 0 && room[best] >= 2)
			{
				const int radius = std::min(room[best] - 1, kPondRadius);
				for (int dy = -radius; dy <= radius; ++dy)
					for (int dx = -radius; dx <= radius; ++dx)
						if (dx * dx + dy * dy <= radius * radius)
						{
							const int i = t.at(t.remainderX(best) + dx, best / t.w + dy);
							grown += !water[i];
							water[i] = 1;
						}
				context.telemetry.fallback("marchland.home.lake-pond",
										   "A homeland took a stamped pond for its lake.", k);
			}
		}
		context.telemetry.measure("marchland.home.lake-tiles", grown, k);
		if (grown < lakeTiles)
			context.telemetry.fallback("marchland.home.lake-short",
									   "A homeland had no room for its whole lake.", k);
	}

}

/// The colonies' sites, spread over the mainland by the straight line, the short way round: each
/// in turn the candidate farthest from every site so far. A few spreads are run from different
/// first sites and the one whose closest pair is farthest apart is kept.
///
/// The homelands are claimed by straight-line reach, so the spread has to be by the straight line
/// too. Revision 4 spread by the walk, which is right for territories grown by the walk; under a
/// straight-line claim it put two colonies a lake's width apart on either shore, and the one
/// crowded colony cut every homeland on the map to nothing.
std::vector<int> spreadSites(const Torus &t, const std::vector<unsigned char> &candidates, int count,
							 GenerationContext &context)
{
	std::vector<int> pool;
	for (int y = 0; y < t.h; y += 2)
		for (int x = 0; x < t.w; x += 2)
			if (candidates[t.at(x, y)])
				pool.push_back(t.at(x, y));
	std::vector<int> best;
	std::int64_t bestApart = -1;
	if (int(pool.size()) < count)
		return best;
	for (int trial = 0; trial < kSpreadTrials; ++trial)
	{
		std::vector<int> sites{pool[context.bounded("marchland-homes", std::uint32_t(pool.size()))]};
		std::vector<std::int64_t> nearest(pool.size(), std::numeric_limits<std::int64_t>::max());
		std::int64_t closest = std::numeric_limits<std::int64_t>::max();
		while (int(sites.size()) < count)
		{
			const int last = sites.back();
			size_t farthest = 0;
			for (size_t c = 0; c < pool.size(); ++c)
			{
				nearest[c] = std::min<std::int64_t>(
					nearest[c], t.dist2(t.remainderX(last), last / t.w, t.remainderX(pool[c]),
										pool[c] / t.w));
				if (nearest[c] > nearest[farthest])
					farthest = c;
			}
			closest = std::min(closest, nearest[farthest]);
			sites.push_back(pool[farthest]);
		}
		if (closest > bestApart)
		{
			bestApart = closest;
			best = sites;
		}
	}
	return best;
}

/// A prize's deposits: the `count` placeable tiles nearest the site, every other tile of them when
/// `open`, and never fewer than one. Counted rather than drawn to a radius, because a radius has
/// four or five sizes between nothing and three times the default and the amount sliders landed
/// on the same map at neighbouring steps; a count has one size for every step.
void plantPrize(GenerationMap &map, const Torus &t, int sx, int sy, int type, int count, bool open)
{
	std::vector<std::pair<int, int>> order;
	const int reach = kPrizeClearing - 1;
	for (int dy = -reach; dy <= reach; ++dy)
		for (int dx = -reach; dx <= reach; ++dx)
			if (dx * dx + dy * dy <= reach * reach && (!open || (dx + dy) % 2 == 0))
				order.push_back({dx * dx + dy * dy, (dy + reach) * (2 * reach + 1) + dx + reach});
	std::sort(order.begin(), order.end());
	int left = std::max(1, count);
	for (const auto &[d2, offset] : order)
	{
		if (left == 0)
			break;
		const int i = t.at(sx + offset % (2 * reach + 1) - reach, sy + offset / (2 * reach + 1) - reach);
		const int x = t.remainderX(i), y = i / t.w;
		if (!clearGround(map, x, y) || !map.isResourceAllowed(x, y, type))
			continue;
		map.setResourceByIndex(x, y, type, 1);
		--left;
	}
}

/// The commons clear of every homeland's collar and of water: where a landform may stand.
std::vector<unsigned char> innerCommons(const Layout &L, const std::vector<unsigned char> &water)
{
	const Torus &t = L.t;
	std::vector<unsigned char> owned(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		owned[i] = L.ownerOf[i] >= 0;
	const std::vector<unsigned char> verge = dilateRound(t, owned, kCollarWidth + kLandformVerge);
	std::vector<unsigned char> inner(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		inner[i] = !verge[i] && !water[i];
	return inner;
}

/// A range across the commons: ridges along a contour of the relief, with passes. Rock is drawn as
/// Ridges, so a tower shoots over it and a column has to go round or through a pass. Returns false,
/// and leaves the layout alone, when the commons has too little room for one.
bool raiseRange(Layout &L, const std::vector<int> &relief, const std::vector<unsigned char> &water,
				GenerationContext &context)
{
	const Torus &t = L.t;
	const int n = t.size();
	const std::vector<unsigned char> inner = innerCommons(L, water);
	std::vector<int> heights;
	for (int i = 0; i < n; ++i)
		if (inner[i])
			heights.push_back(relief[i]);
	if (int(heights.size()) < n / 16)
		return false;
	const int level = percentile(heights, kRangeLevel);
	std::vector<int> off;
	for (int i = 0; i < n; ++i)
		if (inner[i])
			off.push_back(std::abs(relief[i] - level));
	// A contour band a set share of the commons is a ridge five tiles wide on 256x256 and two on
	// 128x128, which is no wall at all, so a smaller map gives the range a larger share.
	const int share = std::clamp(int(kRangeShare * std::sqrt(65536.0 / n)), kRangeShare, 2 * kRangeShare);
	const int band = std::max(1, percentile(off, share));
	const std::vector<int> gap =
		periodicNoise(t.w, t.h, kRangeGapPeriod, context.stream("marchland-range"));
	std::vector<int> gaps;
	for (int i = 0; i < n; ++i)
		if (inner[i])
			gaps.push_back(gap[i]);
	const int open = percentile(gaps, 100 - kRangeGaps);
	std::vector<unsigned char> crest(n, 0), ground(n, 0);
	std::vector<int> height(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const int from = std::abs(relief[i] - level);
		crest[i] = inner[i] && from <= band && gap[i] < open;
		ground[i] = !water[i];
		// Highest along the contour itself, so a pass takes the thin end of a ridge.
		height[i] = crest[i] ? 8 - std::min(8, from * 8 / band) : 0;
	}
	// A ridge counts from a size that goes with the map: what is a stub on 256x256 is a range on
	// 128x128, where a fixed size left the range undrawn on every seed with four colonies.
	const int pocket = std::clamp(n / kRangePocketShare, kRangeLeastPocket, kRangePocket);
	RangeWalls walls = wallRanges(t, crest, ground, height, kRangePassRadius, pocket);
	// wallRanges gives a pocket too small to matter to the wall wherever it lies; only the commons'
	// own ridges are this map's range.
	const std::vector<unsigned char> nearCrest = dilate(t, crest, 2);
	int rockTiles = 0;
	for (int i = 0; i < n; ++i)
	{
		walls.wall[i] = walls.wall[i] && nearCrest[i] && inner[i];
		rockTiles += walls.wall[i];
	}
	if (std::int64_t(rockTiles) * 10000 < std::int64_t(n) * kRangeLeastShare)
		return false;
	// Every corner of a wall tile is rock, so the ridge is as wide as it was drawn and shows its
	// peaks; rockVertices would keep only the corners four wall tiles share and leave a thin ridge
	// mostly talus.
	L.rock = tileCorners(t, walls.wall);
	std::vector<unsigned char> foot(n, 0);
	for (int i = 0; i < n; ++i)
		foot[i] = inner[i] && !walls.wall[i] && !walls.pass[i];
	const std::vector<int> fray =
		periodicNoise(t.w, t.h, 5, context.stream("marchland-range"));
	L.scree = talusApron(t, walls.wall, foot, fray, kTalusInner, kTalusOuter, kTalusCut);
	context.telemetry.measure("marchland.range.rock-tiles", rockTiles);
	context.telemetry.measure("marchland.range.passes", walls.passes);
	return true;
}

/// A chain of lakes along the fronts between homelands, each parted from the next by a neck of
/// land: the ways across are few and plain to see. Returns false, and leaves the water alone, when
/// the fronts have too little room or the lakes would part the country.
bool floodLakeChain(Layout &L, const std::vector<int> &sites, std::vector<unsigned char> &water,
					GenerationContext &context)
{
	const Torus &t = L.t;
	const int n = t.size();
	const std::vector<unsigned char> inner = innerCommons(L, water);
	const std::vector<int> field =
		fractalNoise(t.w, t.h, kChainPeriod, 2, context.stream("marchland-chain"));
	std::vector<int> along;
	for (int i = 0; i < n; ++i)
		if (inner[i] && L.front[i] < kChainMost * 128)
			along.push_back(field[i]);
	if (int(along.size()) < n / 64)
		return false;
	const int wet = percentile(along, 100 - kChainWet);
	const int top = std::max(wet + 1, percentile(along, 99));
	std::vector<unsigned char> lake(n, 0);
	for (int i = 0; i < n; ++i)
	{
		if (!inner[i] || field[i] < wet)
			continue;
		const double fill = std::min(1.0, double(field[i] - wet) / double(top - wet));
		lake[i] = L.front[i] < (kChainLeast + (kChainMost - kChainLeast) * fill) * 128;
	}
	lake = dropSmallRegions(t, lake, kChainSmallest);
	int lakeTiles = 0;
	std::vector<unsigned char> land(n, 0);
	for (int i = 0; i < n; ++i)
	{
		lakeTiles += lake[i];
		land[i] = !water[i] && !lake[i];
	}
	if (std::int64_t(lakeTiles) * 10000 < std::int64_t(n) * kChainLeastShare)
		return false;
	// Every colony must still be able to walk to every other; the necks are there for that.
	const std::vector<int> parts = connectedRegions(land, t.w, t.h, true, GridNeighbors::Cardinal);
	for (const int site : sites)
		if (parts[site] < 0 || parts[site] != parts[sites[0]])
			return false;
	for (int i = 0; i < n; ++i)
		water[i] = water[i] || lake[i];
	context.telemetry.measure("marchland.chain.lake-tiles", lakeTiles);
	return true;
}

/// A belt of forest along the fronts, with glades in it: a middle that is cut through over the game
/// rather than crossed. The prizes stand in the glades. Returns false when there are no fronts wide
/// enough to carry one.
bool growForestBelt(Layout &L, const std::vector<unsigned char> &water, GenerationContext &context)
{
	const Torus &t = L.t;
	const int n = t.size();
	const std::vector<unsigned char> inner = innerCommons(L, water);
	const std::vector<int> field =
		periodicNoise(t.w, t.h, kBeltPeriod, context.stream("marchland-belt"));
	std::vector<int> along;
	for (int i = 0; i < n; ++i)
		if (inner[i] && L.front[i] < kBeltReach * 128)
			along.push_back(field[i]);
	if (int(along.size()) < n / 64)
		return false;
	const int wooded = percentile(along, 100 - kBeltWooded);
	L.belt.assign(n, 0);
	int beltTiles = 0;
	for (int i = 0; i < n; ++i)
	{
		L.belt[i] = inner[i] && L.front[i] < kBeltReach * 128 && field[i] >= wooded;
		beltTiles += L.belt[i];
	}
	context.telemetry.measure("marchland.belt.tiles", beltTiles);
	return true;
}

void finishTerrain(Layout &L, int teams, GenerationContext &context,
	const std::vector<unsigned char> &water)
{
	const Torus &t = L.t;
	L.ground.assign(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		L.ground[i] = !water[i];

	// Choose a spanning forest of available bank connections, then add spaced crossings.
	if (L.hasRiver)
	{
		const std::vector<int> banks =
			connectedRegions(L.ground, t.w, t.h, true, GridNeighbors::Eight);
		int pieces = 0;
		for (const int bank : banks)
			pieces = std::max(pieces, bank + 1);
		const std::vector<RiverFord> sites =
			fordSites(t, L.river, L.ground, banks, kBankReach, kFordApart);
		const FordConnections connections = fordsToRejoin(sites, pieces);
		context.telemetry.measure("marchland.river.unjoined-components",
			std::max(0, connections.remainingComponents - 1));
		// Keep the established fallback: final-world reachability decides whether to refuse.
		const std::vector<int> taken =
			fordsSpreadAlong(sites, connections.sites, teams * kFordsPerColony,
							 int(L.river.line.size()));
		for (const int site : taken)
			L.fords.push_back(sites[site].index);
		context.telemetry.measure("marchland.river.ford-sites", int(sites.size()));
		context.telemetry.measure("marchland.river.fords", int(L.fords.size()));
	}

	L.terrain.assign(t.size(), GRASS);
	for (int i = 0; i < t.size(); ++i)
		if (water[i])
			L.terrain[i] = WATER;
	layBeaches(L.terrain, t);
	// Fords go on after the beaches, whose own sand they leave alone, and are drawn as what they
	// are: a paved causeway rather than a sand bar.
	{
		const TerrainSketch banks = L.terrain;
		for (const int ford : L.fords)
			layFord(L.terrain, t, L.river, ford, kFordHalfWidth, kFordReach);
		for (int i = 0; i < t.size(); ++i)
			if (L.terrain[i] != banks[i])
				L.terrain[i] = TRAIL;
	}
	// A paved square round every swarm: the town reads as a town, and nothing overgrows it.
	for (int k = 0; k < teams; ++k)
		paveCore(L.terrain, t, L.homes[k].swarm.x + 2, L.homes[k].swarm.y + 2, kTownSquare,
				 [&](int i) { return L.ownerOf[i] == k; });
	// The range, after the beaches so that no shore eats the rock. Every rock vertex is grown into
	// a full block so the ridge draws its peaks, and the talus lies on the grass at its foot.
	if (!L.rock.empty())
	{
		const std::vector<unsigned char> inner = innerCommons(L, water);
		for (int i = 0; i < t.size(); ++i)
			if (L.rock[i] && L.terrain[i] == GRASS)
				L.terrain[i] = RIDGE_ROCK;
		thickenRidges(L.terrain, t, [&](int i) { return L.terrain[i] == GRASS && inner[i]; });
		const std::vector<unsigned char> talus = tileCorners(t, L.scree);
		for (int i = 0; i < t.size(); ++i)
			if (talus[i] && L.terrain[i] == GRASS && inner[i])
				L.terrain[i] = SCREE;
	}
	// The ground and the march are read back from the terrain, because a ford is walkable and rock
	// is not, and the prizes may be strung along either.
	L.ground = walkableTiles(L.terrain, t);
	L.march.assign(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		L.march[i] = L.ownerOf[i] < 0 && L.ground[i];
}

/// The one look this map is painted in, over the mechanics every helper and check reads: a
/// homeland's own ground is lush and the commons is plain grass, so whose country a field stands in
/// shows without reading the collar.
TerrainSketch looksOf(const Layout &L, const TerrainSketch &mechanics)
{
	TerrainSketch looks(mechanics.size(), 0);
	for (size_t i = 0; i < mechanics.size(); ++i)
		if (mechanics[i] == GRASS && L.ownerOf[i] >= 0)
			looks[i] = LUSH_GRASS;
	return looks;
}

Layout design(const GenerationRequest &request, GenerationContext &context)
{
	const MarchlandOptions o(request);
	Layout L;
	L.t = {1 << request.wDec, 1 << request.hDec};
	const Torus &t = L.t;
	const int teams = request.nbTeams;

	// Draw all per-seed character before construction; names and order are part of map identity.
	Brief brief(context, "marchland");
	// The march control is how much of the country is commons. It sets the middle of the range the
	// seed draws its homeland share from, so the slider moves the map and two seeds at one setting
	// still differ.
	const double homelandMiddle =
		kHomelandMost - kHomelandDraw -
		(kHomelandMost - kHomelandLeast - 2 * kHomelandDraw) * (std::clamp(o.march, 8, 40) - 8) / 32.0;
	const double homelandShare =
		brief.target("homeland-share", homelandMiddle - kHomelandDraw, homelandMiddle + kHomelandDraw);
	L.farmed = brief.target("farmed-share", kFarmedLeast, kFarmedMost);
	const std::int64_t ragged =
		std::int64_t(brief.target("ragged-steps", kRaggedLeast, kRaggedMost) * 64);
	// One landform for the march, drawn per seed unless the lobby named it.
	const int drawnLandform =
		o.landform ? o.landform : 1 + int(context.bounded("marchland-landform", 4));

	// The country's water, from a smooth field: the first thing that makes one seed's march
	// different from the next's, and the reason the walk to a prize is never the straight line.
	std::mt19937 &rng = context.stream("marchland-terrain");
	const std::vector<int> relief =
		fractalNoise(t.w, t.h, std::max(16, std::min(t.w, t.h) / 6), 4, rng);
	std::vector<unsigned char> water(t.size(), 0);
	const int shore = percentile(relief, std::clamp(o.lakes, 0, 100));
	for (int i = 0; i < t.size(); ++i)
		water[i] = relief[i] < shore;
	// Puddles are not lakes and only cost building room; drop them before anything is measured.
	water = dropSmallRegions(t, water, 24);

	// The homes are spread over the one landmass, so no colony is stranded on an island.
	std::vector<unsigned char> land(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		land[i] = !water[i];
	const std::vector<int> parts = connectedRegions(land, t.w, t.h, true, GridNeighbors::Eight);
	std::vector<int> partSize;
	for (const int part : parts)
		if (part >= 0)
		{
			if (part >= int(partSize.size()))
				partSize.resize(part + 1, 0);
			++partSize[part];
		}
	const int mainland =
		int(std::max_element(partSize.begin(), partSize.end()) - partSize.begin());
	std::vector<unsigned char> mainlandMask(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		mainlandMask[i] = parts[i] == mainland;

	// The homes, as far apart as the mainland's own walking distances allow, then dealt to the
	// colonies so a team number never lands on the same ground map after map.
	std::vector<int> sites = spreadSites(t, mainlandMask, teams, context);
	if (int(sites.size()) < teams)
	{
		L.failure = "Too many colonies for this map to give each a homeland; use a bigger map or "
					"fewer colonies.";
		return L;
	}
	dealStarts(context, sites, "marchland-homes-deal");
	// Jostle the spread within the mainland to avoid a rigid lattice of territories, but never into
	// a neighbour: the most crowded colony sets the size of everybody's homeland.
	const double spacing = std::sqrt(double(t.size()) / teams);
	const int jostle = std::max(2, int(spacing * kSiteJostle));
	const std::int64_t apart = std::int64_t(spacing * kSiteApart * spacing * kSiteApart);
	for (int &site : sites)
	{
		const int dx = int(context.bounded("marchland-homes", 2 * jostle + 1)) - jostle;
		const int dy = int(context.bounded("marchland-homes", 2 * jostle + 1)) - jostle;
		const int moved = t.at(t.remainderX(site) + dx, site / t.w + dy);
		bool clear = mainlandMask[moved] != 0;
		for (const int other : sites)
			clear = clear && (&other == &site ||
							  t.dist2(t.remainderX(moved), moved / t.w, t.remainderX(other),
									  other / t.w) >= apart);
		if (clear)
			site = moved;
	}

	const Reach reach = measureReach(t, sites, ragged, rng);
	std::int64_t homeland = 0;
	const std::int64_t promised = std::int64_t(std::int64_t(t.size()) * homelandShare) / (100 * teams);
	Territories shared;
	// A river is chosen before anybody claims ground, so the homelands keep clear of it and the bed
	// lies in the commons by construction.
	std::vector<unsigned char> bed;
	if (drawnLandform == kRiver)
	{
		const double keepOut = kBedKeepOut * std::sqrt(double(promised) / kPi);
		if (chooseRiver(L, sites, keepOut, context, bed))
		{
			const std::vector<unsigned char> banks = dilateRound(t, bed, kRiverVerge);
			shared = partitionHomelands(L, reach, sites, homelandShare, kLeastMarch, &banks, homeland);
			L.hasRiver = double(homeland) >= kRiverLeastHomeland * double(promised);
		}
		if (!L.hasRiver)
			context.telemetry.fallback("marchland.river.no-room",
									   "This country had no bed a river could take.");
	}
	if (!L.hasRiver)
		shared = partitionHomelands(L, reach, sites, homelandShare, kLeastMarch, nullptr, homeland);
	L.homeland = homeland;
	context.telemetry.measure("marchland.homeland.promised-tiles", promised);
	context.telemetry.measure("marchland.homeland.claimed-tiles", homeland);

	// Remove ambient homeland water before placing lakes against a common target.
	for (int i = 0; i < t.size(); ++i)
		if (L.ownerOf[i] >= 0)
			water[i] = 0;
	L.march.assign(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		L.march[i] = L.ownerOf[i] < 0 && !water[i];

	if (!placeHomelandHomes(L, teams))
		return L;

	placeHomelandLakes(L, teams, relief, context, water);

	// The landform. The seed's own draw first; where the country has no room for it, the next
	// that fits, and the forest belt fits wherever there is a front at all.
	if (L.hasRiver)
	{
		L.landform = kRiver;
		int bedTiles = 0;
		for (int i = 0; i < t.size(); ++i)
			if (bed[i])
			{
				water[i] = 1;
				++bedTiles;
			}
		context.telemetry.measure("marchland.river.tiles", bedTiles);
	}
	std::vector<int> homeSites;
	for (const RegionHome &home : L.homes)
		homeSites.push_back(home.site);
	for (const int landform : {drawnLandform, int(kRange), int(kLakeChain), int(kForestBelt)})
	{
		if (L.landform != kNoLandform)
			break;
		if ((landform == kRange && raiseRange(L, relief, water, context)) ||
			(landform == kLakeChain && floodLakeChain(L, homeSites, water, context)) ||
			(landform == kForestBelt && growForestBelt(L, water, context)))
			L.landform = landform;
		else if (landform != kRiver)
			context.telemetry.fallback(std::string("marchland.landform.no-room.") +
										   kLandformNames[landform],
									   "The commons had no room for this landform.");
	}
	context.telemetry.choice("marchland.landform", kLandformNames[L.landform]);

	finishTerrain(L, teams, context, water);

	context.telemetry.measure("marchland.ground.mainland-tiles", partSize[mainland]);
	// Report territory allocation separately from the smaller, finished homelands.
	context.telemetry.measure("marchland.territory.smallest-tiles", shared.smallest());
	context.telemetry.measure("marchland.territory.largest-tiles", shared.largest());
	int marchTiles = 0;
	std::vector<int> homelandTiles(teams, 0);
	for (int i = 0; i < t.size(); ++i)
	{
		marchTiles += L.march[i];
		if (L.ownerOf[i] >= 0 && L.ownerOf[i] < teams && L.ground[i])
			++homelandTiles[L.ownerOf[i]];
	}
	context.telemetry.measure("marchland.march.tiles", marchTiles);
	// The homelands as they finish: what the march control takes away, and what the lakes and the
	// river leave. The territory above is equal by construction; this is not promised to be, and the
	// gap between the two is the part of a colony's ground that the water took.
	const auto [least, most] = std::minmax_element(homelandTiles.begin(), homelandTiles.end());
	context.telemetry.measure("marchland.homeland.smallest-tiles", *least);
	context.telemetry.measure("marchland.homeland.largest-tiles", *most);
	return L;
}

// ---------------------------------------------------------------------------
// The one thing that is searched for: a level rope
// ---------------------------------------------------------------------------

/// What a colony's walk costs when there is no walk: more than any real one, so the search treats
/// an unreachable prize as the failure it is without any special case.
constexpr int kNoWalk = 1 << 20;

/// What the rope is scored on. Two properties, because either one alone describes a map nobody
/// would want to play.
///
/// The first formulation tried here asked for one property - every prize the same walk from every
/// colony - and it was the wrong property twice over. It is over-constrained: a site equidistant
/// from all of four colonies lies near one place on the map, so asking for six such sites that are
/// also well separated asks for something the ground does not contain, and the search stalled at a
/// spread of 31 steps having started at 72. And it was not even what a tug of war wants,
/// because a
/// rope with no near end for anybody is a rope nobody can start pulling.
///
/// What this map wants is that each prize sits on a front between the two colonies contending
/// for it,
/// and that no colony is near more of the rope than any other. Both are satisfiable at once, and
/// together they say the real thing: every prize is a fight, and the fights are shared out evenly.
struct RopeScore
{
	int contest = 0; // mean over prizes of how much nearer the closest colony is than the next
	int share = 0;   // how unevenly the colonies' walks to the whole rope are shared, per prize
	int fronts = 0;  // how unevenly the prizes are spread over the colonies' fronts
	/// Contest is already guaranteed by the candidate filter, so what the search is really spending
	/// its moves on is the other two; contest stays in to break ties towards the more contested of
	/// two otherwise equal ropes, but it cannot be allowed to outvote what is still at stake.
	int total() const { return contest + kShareWeight * share + kFrontWeight * fronts; }
};

RopeScore scoreRope(const std::vector<int> &prize, const std::vector<int> &kind,
					const std::vector<std::vector<int>> &cost, int margin)
{
	RopeScore score;
	const int teams = int(cost.size()), prizes = int(prize.size());
	if (prizes == 0 || teams == 0)
		return score;
	std::vector<std::int64_t> share(teams, 0);
	// Contenders per colony, for the whole rope and for each kind of prize on it.
	// The same again within the validator's wider band. Where colonies are crowded a prize has
	// more of them within twice the margin than within the margin, and a rope level by the one
	// count was refused by the other on a quarter of the seeds with eight colonies on 128x128.
	std::vector<int> onFront(size_t(teams) * (kPrizeKinds + 1), 0), walk(teams);
	std::vector<int> inReach(onFront.size(), 0);
	std::int64_t contest = 0;
	for (int p = 0; p < prizes; ++p)
	{
		const int site = prize[p];
		int nearest = kNoWalk, next = kNoWalk;
		for (int k = 0; k < teams; ++k)
		{
			walk[k] = cost[k][site] < 0 ? kNoWalk : cost[k][site];
			share[k] += walk[k];
			if (walk[k] < nearest)
			{
				next = nearest;
				nearest = walk[k];
			}
			else if (walk[k] < next)
				next = walk[k];
		}
		contest += teams > 1 ? next - nearest : 0;
		// Who is a contender for this prize: everyone whose walk is within the contest margin of
		// the nearest colony's, not simply the two nearest. At a prize that is doing its job those
		// walks are nearly tied, so "the two nearest" flips between colonies on a step or two of
		// difference and neither the search nor the validator can agree with itself from one
		// measurement to the next. A band is stable, and it is also the truer question: can this
		// colony fight for this prize on equal terms?
		for (int k = 0; k < teams; ++k)
		{
			if (walk[k] - nearest <= margin)
			{
				++onFront[size_t(k)];
				++onFront[size_t(teams) * (1 + kind[p]) + k];
			}
			if (walk[k] - nearest <= 2 * margin)
			{
				++inReach[size_t(k)];
				++inReach[size_t(teams) * (1 + kind[p]) + k];
			}
		}
	}
	const auto [least, most] = std::minmax_element(share.begin(), share.end());
	score.contest = int(contest / prizes);
	score.share = int((*most - *least) / prizes);
	// The whole rope shared out, and then each kind on it: a colony that fights for as many prizes
	// as its neighbour but for none of the groves has not been dealt the same rope.
	for (int group = 0; group <= kPrizeKinds; ++group)
	{
		const auto first = onFront.begin() + std::ptrdiff_t(teams) * group;
		const auto [fewest, mostFronts] = std::minmax_element(first, first + teams);
		score.fronts += *mostFronts - *fewest;
		const auto wide = inReach.begin() + std::ptrdiff_t(teams) * group;
		const auto [fewestWide, mostWide] = std::minmax_element(wide, wide + teams);
		score.fronts += kWideFrontWeight * std::max(0, *mostWide - *fewestWide - (kFrontTolerance - 1));
	}
	return score;
}

struct Rope
{
	std::vector<int> prize; // the chosen sites, as tiles
	std::vector<int> kind;  // what stands at each, a PrizeKind
	RopeScore dealt, solved;
	SolveReport run;
	int candidates = 0;
};

// A feasible proposal preserves prize spacing; the objective ranks those feasible placements.
struct RopeSearch
{
	Rope &rope;
	const std::vector<int> &candidates;
	const std::vector<std::vector<int>> &walkCosts;
	const Torus &t;
	int gap;
	GenerationContext &context;
	int slot = -1, was = -1;
	std::vector<int> best;

	bool apart(int site, int ignore) const
	{
		for (size_t p = 0; p < rope.prize.size(); ++p)
			if (int(p) != ignore &&
				t.dist2(t.remainderX(site), site / t.w, t.remainderX(rope.prize[p]), rope.prize[p] / t.w) < gap * gap)
				return false;
		return true;
	}
	bool propose()
	{
		if (rope.prize.empty())
			return false;
		slot = int(context.bounded("marchland-rope", std::uint32_t(rope.prize.size())));
		const int site = candidates[context.bounded("marchland-rope", std::uint32_t(candidates.size()))];
		if (!apart(site, slot))
			return false;
		was = rope.prize[slot];
		rope.prize[slot] = site;
		return true;
	}
	double cost() const
	{
		return double(scoreRope(rope.prize, rope.kind, walkCosts, contestMargin(t)).total());
	}
	void undo() { rope.prize[slot] = was; }
	void remember() { best = rope.prize; }
	void recall() { rope.prize = best; }
};

/// Chooses which of the march's candidate sites carry the prizes: every prize on a front between
/// the two colonies contending for it, the rope shared evenly between all of them, and no two
/// prizes in a huddle.
///
/// This is the only search in the generator. It is cheap because the expensive part - what it costs
/// each colony to walk anywhere - was flooded once before it started, so scoring a whole rope is a
/// few dozen table lookups. Annealing rather than a greedy pick because the prizes are emphatically
/// not independent: the share term couples every prize to every other, and the separation rule
/// couples them again, so the greedy choice for an early prize routinely leaves no good site for a
/// later one.
Rope levelRope(const std::vector<int> &candidates, const std::vector<std::vector<int>> &cost,
			   const Torus &t, int wanted, int mix, int gap, int levelling,
			   GenerationContext &context)
{
	Rope rope;
	rope.candidates = int(candidates.size());
	if (candidates.empty() || wanted <= 0)
		return rope;
	RopeSearch state{rope, candidates, cost, t, gap, context};
	// A first rope of separated sites, taken at random: this is what an ordinary generator would
	// place, and it is exactly what the search is measured against.
	for (int k = 0; k < wanted; ++k)
	{
		int chosen = -1;
		for (int attempt = 0; attempt < 256 && chosen < 0; ++attempt)
		{
			const int site = candidates[context.bounded("marchland-rope", std::uint32_t(candidates.size()))];
			if (state.apart(site, -1))
				chosen = site;
		}
		if (chosen < 0)
			break;
		rope.prize.push_back(chosen);
		// The kind belongs to the bead, not the site: the search moves a grove about as a grove.
		rope.kind.push_back(mix ? mix - 1 : kPrizeMix[k % 4]);
	}
	rope.dealt = rope.solved = scoreRope(rope.prize, rope.kind, cost, contestMargin(t));
	// Levelling buys search: the slider is how many proposals the solver gets. At zero the rope stays
	// where chance put it, which is the baseline the map's telemetry reports beside the solved figure.
	const Anneal schedule{int(std::int64_t(kRopeMoves) * std::clamp(levelling, 0, 100) / 100),
						  kRopeHeat[0], kRopeHeat[1], "marchland-rope"};
	rope.run = anneal(schedule, context, state);
	// Publish diagnostics for the restored arrangement, independently of the last proposal.
	rope.solved = scoreRope(rope.prize, rope.kind, cost, contestMargin(t));
	return rope;
}

/// Every colony's cost to walk anywhere on the finished map, under the map's one cost model.
std::vector<std::vector<int>> colonyCosts(const GenerationMap &map, const Torus &t, int teams)
{
	std::vector<std::vector<int>> cost;
	for (const auto &units : unitTilesByTeam(map, teams))
		cost.push_back(costsFrom(map, t, units, kWalk));
	return cost;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "marchland country";
	const MarchlandOptions o(context.request);
	const Layout L = cachedDesign<Layout>(context.request, context, design);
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

	context.stage = "marchland terrain";
	writeVertices(map, composeLooks(L.terrain, looksOf(L, L.terrain)));

	context.stage = "marchland colonies";
	const auto homeMask = [&](int team)
	{
		std::vector<unsigned char> home(size_t(t.size()), 0);
		for (int i = 0; i < t.size(); ++i)
			home[i] = L.ownerOf[i] == team && map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
		return home;
	};
	const auto anchor = [&](int team) { return L.homes[team].swarm; };
	if (!settleColonies(game, context, "marchland-starts", homeMask, anchor))
		return false;

	context.stage = "marchland homelands";
	// What a homeland carries: a starter kit at the swarm, then fields and woods over its own
	// ground. No fruit, and no quarry worth marching for: those are on the rope.
	const std::vector<unsigned char> reserved = swarmSurroundings(t, context);
	// Wheat and wood get a field each, and both fields are finer than a colony's own neighbourhood.
	// Laying wood on the wheat field inverted looks like a tidy way to keep the two crops in
	// separate patches, and it is a trap: the two are then perfectly anti-correlated, and since the
	// share is taken over a whole homeland while a colony farms only the part of it within reach, a
	// colony can land wholly on one side of the field. Measured that way one colony had 531 wheat
	// and 46 wood in its catchment while another had 43 wheat and 401 wood on the same map.
	std::mt19937 &fields = context.stream("marchland-fields");
	const std::vector<int> wheatGrain = fractalNoise(t.w, t.h, kFieldGrain, 3, fields);
	const std::vector<int> woodGrain = fractalNoise(t.w, t.h, kFieldGrain, 3, fields);
	// A town round every swarm that the country's fields stay out of. The kit's own crops go inside
	// it, placed where the design wants them; everything ambient starts beyond it. Without this the
	// fields simply cover whatever the noise points them at, and how much building room a colony
	// ends up with is a matter of luck: one colony measured 298 four-by-four sites in its
	// neighbourhood against another's 1284 on the same map.
	std::vector<unsigned char> centres(t.size(), 0);
	for (const RegionHome &home : L.homes)
		centres[home.site] = 1;
	const std::vector<unsigned char> towns = dilateRound(t, centres, kTownRadius);
	for (int k = 0; k < teams; ++k)
	{
		const auto ownGround = [&](int i)
		{ return L.ownerOf[i] == k && !reserved[i] && clearGround(map, t.remainderX(i), i / t.w); };
		const auto openCountry = [&](int i) { return ownGround(i) && !towns[i]; };
		// The kit's crops round the pond. Its quarry is placed separately and with a far wider
		// search than the kit frame's own: on ground this irregular the frame's ten-tile box can
		// land wholly on water or on another colony's side of a border, and a colony that starts
		// with no stone at all cannot build a tower. Seed 7 left one colony quarryless that way.
		plantOpenHomeKit(map, t, context, L.homes[k].kitCentre, L.homes[k].axis, kKitRadius,
						 kKitWheat, kKitWood, -1, ownGround);
		// The whole quarry stays on the homeland. On a crowded map a homeland is small enough for
		// a clump seeded near its edge to spill into the march, where stone is a prize: one that
		// only its owner can reach first, which is exactly what the rope forbids.
		const auto quarryGround = [&](int i)
		{
			if (!ownGround(i))
				return false;
			const int x = t.remainderX(i), y = i / t.w, r = kKitQuarry + 1;
			for (int dy = -r; dy <= r; ++dy)
				for (int dx = -r; dx <= r; ++dx)
					if (L.ownerOf[t.at(x + dx, y + dy)] != k)
						return false;
			return true;
		};
		if (const int quarry = seedNear(t, int(std::lround(L.homes[k].kitCentre.x)),
										int(std::lround(L.homes[k].kitCentre.y)), kQuarryReach,
										quarryGround);
			quarry >= 0)
			placeResourceClump(map, context, MapGeneratorPoint(t.remainderX(quarry), quarry / t.w), STONE,
							   kKitQuarry);
		std::vector<int> ground;
		for (int i = 0; i < t.size(); ++i)
			if (openCountry(i))
				ground.push_back(i);
		plantCoverShare(map, t, ground, WHEAT, int(scaledCount(std::int64_t(L.farmed), o.wheat)),
						[&](int i) { return wheatGrain[i]; });
		ground.clear();
		for (int i = 0; i < t.size(); ++i)
			if (openCountry(i))
				ground.push_back(i);
		plantCoverShare(map, t, ground, WOOD,
						int(scaledCount(std::int64_t(L.farmed * kWoodOfFarmed), o.wood)),
						[&](int i) { return woodGrain[i]; });
	}

	// The forest belt goes in before the rope is strung, so the walks the search levels are the
	// walks through the trees, and the prizes land in its glades.
	if (L.landform == kForestBelt)
	{
		std::vector<int> belt;
		for (int i = 0; i < t.size(); ++i)
			if (L.belt[i] && !reserved[i] && clearGround(map, t.remainderX(i), i / t.w) &&
				map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, WOOD))
				belt.push_back(i);
		context.telemetry.measure(
			"marchland.belt.wood-tiles",
			plantCoverShare(map, t, belt, WOOD,
							std::min(100, int(scaledCount(kBeltCover, o.wood))),
							[&](int i) { return woodGrain[i]; }));
	}

	context.stage = "marchland rope";
	// The march's candidate sites: open ground out in the no-man's land with room for a prize and
	// the fighting round it.
	const std::vector<std::vector<int>> cost = colonyCosts(map, t, teams);
	std::vector<unsigned char> open(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		open[i] = L.march[i] && (map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, STONE) &&
			map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, CHERRY) &&
			map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, ORANGE) &&
			map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, PRUNE)) &&
			clearGround(map, t.remainderX(i), i / t.w);
	const std::vector<int> room = clearance(t, open);
	// Only genuinely contested ground is a candidate at all. A prize is required to sit on a front,
	// so a site that no search could ever make contested has no business being proposed: filtering
	// it out up front turns the map's promise from something the search hopes to reach into
	// something the candidate set guarantees. It matters most where the march is widest - few
	// colonies on a big map - where most of the no-man's land is plainly nearer one colony than any
	// other and a search over all of it spends its moves in places that can never qualify. Before
	// this filter, three colonies on a 512-tile map produced a valid rope on four seeds in eight.
	std::vector<int> candidates, walk(teams);
	for (int i = 0; i < t.size(); ++i)
	{
		if (!open[i] || room[i] < kPrizeRoom)
			continue;
		bool reachable = true;
		for (int k = 0; k < teams; ++k)
		{
			walk[k] = cost[k][i];
			reachable = reachable && walk[k] >= 0;
		}
		if (!reachable)
			continue;
		std::sort(walk.begin(), walk.end());
		if (teams < 2 || walk[1] - walk[0] <= contestMargin(t))
			candidates.push_back(i);
	}
	context.telemetry.measure("marchland.rope.contested-candidates", int(candidates.size()));
	// Too little contested ground for the whole rope is not a failure: a shorter rope is still a
	// rope, and it is a far better answer than refusing the map. Two colonies have only one front
	// between them, so a long rope asked for on a cramped march simply cannot be strung, and the
	// fallback below records how many beads it actually managed.
	if (candidates.size() < 2)
	{
		context.detail = "The march has no contested ground to hang a rope on; use a wider march, "
						 "fewer colonies or a bigger map.";
		return false;
	}
	const int side = std::min(t.w, t.h);
	// On a supported 64-tile-wide map the quarter-side cap is below the usual minimum.
	// Keep that cap while lowering the minimum; std::clamp requires ordered bounds.
	const int gap = std::clamp(int(side * kPrizeGapShare * kPrizeGapPrizes / std::max(2, o.prizes)),
							   std::min(kLeastPrizeGap, side / 4), side / 4);
	const Rope rope =
		levelRope(candidates, cost, t, o.prizes, o.prizeMix, gap, o.levelling, context);
	if (rope.prize.empty())
	{
		context.detail = "The march has no room for a prize; use a bigger map, fewer colonies or a "
						 "wider march.";
		return false;
	}
	context.telemetry.measure("marchland.rope.candidates", rope.candidates);
	context.telemetry.measure("marchland.rope.prizes-wanted", o.prizes);
	context.telemetry.measure("marchland.rope.prizes-strung", int(rope.prize.size()));
	reportSolve(context.telemetry, "marchland.rope", rope.run);
	context.telemetry.measure("marchland.rope.contest-dealt", rope.dealt.contest);
	context.telemetry.measure("marchland.rope.contest-solved", rope.solved.contest);
	context.telemetry.measure("marchland.rope.share-dealt", rope.dealt.share);
	context.telemetry.measure("marchland.rope.share-solved", rope.solved.share);
	if (int(rope.prize.size()) < o.prizes)
		context.telemetry.fallback("marchland.rope.short",
								   "The march had room for fewer prizes than were asked for.");

	// The march goes dry, now that the rope is decided and before a single prize is placed.
	//
	// This is what the map is called after. Sand carries no building and no deposit and grows
	// nothing, so the march is not ground anyone can expand into - it is only ground to cross and to
	// hold. The homelands are therefore fixed for the whole game and the only thing that can move is
	// the rope. It also makes the map legible, which it was not before: as plain grass the march was
	// invisible between two farmed countries, and a player could not see the front they were
	// standing on.
	//
	// The prizes keep a clearing of grass around them, because a deposit needs grass to stand on:
	// each one reads as an oasis in the waste, which is exactly what it is worth.
	TerrainSketch dry = L.terrain;
	std::vector<unsigned char> clearing(t.size(), 0);
	for (const int site : rope.prize)
	{
		const int sx = t.remainderX(site), sy = site / t.w;
		for (int dy = -kPrizeClearing; dy <= kPrizeClearing; ++dy)
			for (int dx = -kPrizeClearing; dx <= kPrizeClearing; ++dx)
				if (dx * dx + dy * dy <= kPrizeClearing * kPrizeClearing)
					clearing[t.at(sx + dx, sy + dy)] = 1;
	}
	// Only a collar of it goes dry, not the whole commons. Sand carries no building and grows
	// nothing, so sanding every unowned tile was the same as saying "there is nowhere to expand" -
	// the map had a homeland each and a no-man's land nobody could ever use. A thin dry ring round
	// each homeland does the job the sand was actually for: a farm cannot creep out of its own
	// country. Past the collar the commons is living ground, to be settled if you can hold it.
	std::vector<unsigned char> owned(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		owned[i] = L.ownerOf[i] >= 0;
	const std::vector<unsigned char> collar = dilateRound(t, owned, kCollarWidth);
	int sanded = 0;
	for (int i = 0; i < t.size(); ++i)
		if (L.march[i] && collar[i] && !clearing[i] && dry[i] == GRASS)
		{
			dry[i] = DIRT;
			++sanded;
		}
	// An oasis is a pond, and a pond is terrain, so it goes in with the collar.
	for (size_t p = 0; p < rope.prize.size(); ++p)
	{
		if (rope.kind[p] != kOasis)
			continue;
		const int sx = t.remainderX(rope.prize[p]), sy = rope.prize[p] / t.w;
		const int reach = int(std::ceil(kOasisPond));
		for (int dy = -reach; dy <= reach + 1; ++dy)
			for (int dx = -reach; dx <= reach + 1; ++dx)
				if ((dx - 0.5) * (dx - 0.5) + (dy - 0.5) * (dy - 0.5) <= kOasisPond * kOasisPond)
					dry[t.at(sx + dx, sy + dy)] = WATER;
	}
	writeVertices(map, composeLooks(dry, looksOf(L, dry)));
	context.telemetry.measure("marchland.march.collar-tiles", sanded);

	// The prizes. Each kind is the same wherever it stands, so within a kind position is the only
	// thing that tells one prize from another, which is the thing the search just levelled.
	int strung[kPrizeKinds] = {0, 0, 0};
	for (size_t p = 0; p < rope.prize.size(); ++p)
	{
		const int site = rope.prize[p];
		const int sx = t.remainderX(site), sy = site / t.w;
		++strung[rope.kind[p]];
		if (rope.kind[p] == kGrove)
		{
			// The grove is planted open, every other tile, not as a solid clump. Fruit can never be
			// cleared, so a solid one would be a permanent wall standing exactly where the fighting
			// is meant to happen - and worse than that, a wall whose two sides are not the same walk
			// from everywhere, which quietly undoes the levelling the search just did. Planted solid
			// at this radius it moved one colony 43 steps out of step on seed 21.
			const int fruit = CHERRY + int(context.bounded("marchland-prizes", 3));
			plantPrize(map, t, sx, sy, fruit, int(scaledCount(kGroveFruit, o.fruit)), true);
		}
		else if (rope.kind[p] == kQuarry)
			plantPrize(map, t, sx, sy, STONE, int(scaledCount(kQuarryStone, o.stone)), false);
		else
		{
			// Wheat round the pond, open-planted like a grove so the field is not a wall; the pond
			// fills the gaps in over the game.
			const int pond = int(std::ceil(kOasisPond)) + 1;
			const int field = pond + scaledRadius(kOasisField, o.wheat);
			for (int dy = -field; dy <= field; ++dy)
				for (int dx = -field; dx <= field; ++dx)
				{
					const int i = t.at(sx + dx, sy + dy);
					const int d2 = dx * dx + dy * dy;
					if (d2 >= pond * pond && d2 <= field * field && (dx + dy) % 2 == 0 &&
						clearGround(map, t.remainderX(i), i / t.w) &&
						map.isResourceAllowed(t.remainderX(i), i / t.w, WHEAT))
						map.setResourceByIndex(t.remainderX(i), i / t.w, WHEAT, 1);
				}
		}
	}
	for (int kind = 0; kind < kPrizeKinds; ++kind)
		context.telemetry.measure(std::string("marchland.rope.strung.") + kPrizeNames[kind],
								  strung[kind]);

	// What the commons carries: enough crop and wood to be worth settling out into, thinner than a
	// homeland's so that leaving home is a decision and not an obvious upgrade. This is the
	// expansion ground the map was missing.
	std::vector<int> open2;
	for (int i = 0; i < t.size(); ++i)
		if (L.march[i] && !reserved[i] && clearGround(map, t.remainderX(i), i / t.w) &&
			map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, WHEAT))
			open2.push_back(i);
	context.telemetry.measure(
		"marchland.commons.wheat-tiles",
		plantCoverShare(map, t, open2, WHEAT, int(scaledCount(kCommonsWheat, o.wheat)),
						[&](int i) { return wheatGrain[i]; }));
	open2.clear();
	for (int i = 0; i < t.size(); ++i)
		if (L.march[i] && !reserved[i] && clearGround(map, t.remainderX(i), i / t.w) &&
			map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, WOOD))
			open2.push_back(i);
	context.telemetry.measure(
		"marchland.commons.wood-tiles",
		plantCoverShare(map, t, open2, WOOD, int(scaledCount(kCommonsWood, o.wood)),
						[&](int i) { return woodGrain[i]; }));

	context.stage = "marchland openings";
	secureStartingCrops(game, context, t);
	openColonyRoutes(map, context, t, kWalk);
	reopenCrampedStarts(game, context, {o.wheat, o.wood, o.stone, 100, o.fruit});
	return true;
}

/// Why a request cannot be a marchland, or "". A rope needs two ends: with a single colony
/// separateTerritories has nothing to part, there is no march, and the map has nothing to be about.
std::string requestFailure(const GenerationRequest &request)
{
	if (request.nbTeams < 2)
		return "A march needs a country on each side; use at least two colonies.";
	// Each homeland has to hold a town, a lake, a farm and a way out onto the march. Below about
	// this much ground per colony it holds none of them and every seed fails late instead of the
	// request failing early.
	const std::int64_t width = 1 << request.wDec, height = 1 << request.hDec;
	if (width * height / request.nbTeams < kLeastHomelandTiles)
		return "Too many colonies for this map to give each a homeland; use a bigger map or fewer "
			   "colonies.";
	// Long maps are not refused. Revision 4 needed six colonies on anything longer than 2:1,
	// because homelands grown by the walk strung out along the length; claimed by the straight
	// line they do not, and 512x128, 128x512, 256x64 and 64x512 with two to four colonies each
	// made a valid map on twelve seeds of twelve.
	return "";
}

/// The finished world against the promise. The rope's levelness is checked directly, from the
/// fruit standing on the map: fruit grows nowhere else on this map, so each connected grove is a
/// prize. Its two nearest colonies must arrive within contestTolerance, and the number of prizes
/// each colony can contest must differ by at most kFrontTolerance. This is
/// the same measurement the search minimised, taken again on the finished world with the prizes
/// themselves now standing in the way, which is why it is a tolerance and not an equality.
std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	const int teams = context.request.nbTeams;
	const Torus t(game.map);
	if (const std::string cut = walkFromFirstColony(game.map, teams, "the country", "").error;
		!cut.empty())
		return cut;
	if (const std::string hungry = startingAccessFailure(
			game.map, teams, {{MaterialId::Food, 24, "food"}, {MaterialId::Wood, 32, "wood"}, {MaterialId::Stone, 40, "stone"}});
		!hungry.empty())
		return hungry;
	// Every colony's own water. The engine regrows crops from the water beside them, so a homeland
	// with none has a larder that empties and never refills, however much wheat it started with.
	std::vector<unsigned char> wet(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
		wet[i] = terrainProvidesFertility(game.map.terrainPropertiesAt(t.remainderX(i), i / t.w));
	const std::vector<std::int64_t> toWater = distanceSquaredTo(t, wet);
	const std::vector<std::vector<int>> units = unitTilesByTeam(game.map, teams);
	for (int k = 0; k < teams; ++k)
	{
		std::int64_t nearest = -1;
		for (const int tile : units[k])
			if (nearest < 0 || toWater[tile] < nearest)
				nearest = toWater[tile];
		if (nearest < 0 || nearest > std::int64_t(kPondReach) * kPondReach)
			return "Colony " + std::to_string(k) + " has no water near its homeland to grow on.";
	}

	// The prizes, read back off the finished map. Fruit grows nowhere but on the rope; stone in the
	// march is a prize quarry, since a home's own quarry is on its homeland and a range carries
	// none; and water in the march that the design did not draw is an oasis pond. Each connected
	// patch of those is one prize, of the kind of what stands on it.
	const MarchlandOptions o(context.request);
	GenerationContext again(context.request, true);
	const Layout L = cachedDesign<Layout>(context.request, again, design);
	if (!L.failure.empty())
		return L.failure;
	std::vector<unsigned char> prizeTile(t.size(), 0);
	std::vector<int> kindAt(t.size(), -1);
	for (int i = 0; i < t.size(); ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		const int type = game.map.getResource(x, y).type;
		if (type >= CHERRY && type < CHERRY + 3)
			kindAt[i] = kGrove;
		else if (type == STONE && L.ownerOf[i] < 0)
			kindAt[i] = kQuarry;
		else if (L.ownerOf[i] < 0 && L.terrain[i] != WATER && game.map.isWater(x, y) &&
				 L.ground[i])
			kindAt[i] = kOasis;
		prizeTile[i] = kindAt[i] >= 0;
	}
	const std::vector<int> grove = connectedRegions(prizeTile, t.w, t.h, true, GridNeighbors::Eight);
	int groves = 0;
	for (const int label : grove)
		groves = std::max(groves, label + 1);
	std::vector<int> kindOf(groves, -1);
	int found[kPrizeKinds] = {0, 0, 0};
	for (int i = 0; i < t.size(); ++i)
		if (grove[i] >= 0 && kindOf[grove[i]] < 0)
			++found[kindOf[grove[i]] = kindAt[i]];
	if (groves == 0)
		return "The march carries no prize.";
	// The first bead of a mixed rope is a grove, and a rope of one kind is all that kind, so a map
	// without that kind has lost what it was built round.
	const int first = o.prizeMix ? o.prizeMix - 1 : int(kPrizeMix[0]);
	if (found[first] == 0)
		return std::string("The rope carries no ") + kPrizeNames[first] + ".";
	// What the rope is held to depends on what was asked of it. Levelling at zero is a request for a
	// rope dealt by chance, and a map that was never promised a level rope is not a broken one; the
	// telemetry still reports what the rope came out at, so the difference is on the record either
	// way. Every other promise on this map holds at every setting.
	//
	// The distinction is not academic. Measured over 16 seeds at 256x256 with four colonies, a rope
	// dealt and left alone misses the contest tolerance on every single seed - 16 out of 16 - with a
	// median contest of 30 steps against a tolerance of 28 and no seed close to it. The search is
	// not polish on this map; it is the thing that makes the map possible at all.
	if (context.request.option("levelling") <= 0)
		return "";

	const std::vector<std::vector<int>> cost = colonyCosts(game.map, t, teams);
	// A worker harvests from beside a deposit, never from on it, so the walk that matters to a
	// grove is the walk to the ground around it.
	std::vector<int> contenders(size_t(teams) * (kPrizeKinds + 1), 0);
	for (int g = 0; g < groves; ++g)
	{
		std::vector<int> reach(teams, -1);
		for (int i = 0; i < t.size(); ++i)
		{
			if (grove[i] != g)
				continue;
			const int x = t.remainderX(i), y = i / t.w;
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int next = t.at(x + dx, y + dy);
					for (int k = 0; k < teams; ++k)
						if (cost[k][next] >= 0 && (reach[k] < 0 || cost[k][next] < reach[k]))
							reach[k] = cost[k][next];
				}
		}
		for (int k = 0; k < teams; ++k)
			if (reach[k] < 0)
				return "A colony cannot reach a prize on the rope.";
		// Every prize is a front: the colony nearest it is barely nearer than the next one along,
		// and both of them count as contenders for it.
		std::vector<int> order(reach);
		std::sort(order.begin(), order.end());
		for (int k = 0; k < teams; ++k)
			if (reach[k] - order[0] <= contestTolerance(t))
			{
				++contenders[size_t(k)];
				++contenders[size_t(teams) * (1 + kindOf[g]) + k];
			}
		if (teams > 1 && order[1] - order[0] > contestTolerance(t))
			return std::string("A ") + kPrizeNames[kindOf[g]] + " on the rope at " +
				   std::to_string(t.remainderX(int(std::find(grove.begin(), grove.end(), g) - grove.begin()))) + "," +
				   std::to_string(int(std::find(grove.begin(), grove.end(), g) - grove.begin()) / t.w) +
				   " is not contested: colony " +
				   std::to_string(std::find(reach.begin(), reach.end(), order[0]) - reach.begin()) +
				   " reaches it " + std::to_string(order[1] - order[0]) +
				   " steps before anyone else (tolerance " + std::to_string(contestTolerance(t)) +
				   ").";
	}
	// And every colony is a contender for the same number of prizes: the stake each one has in the
	// rope, which is the thing a tug of war has to share out - for the rope as a whole, and for each
	// kind of prize on it.
	for (int group = 0; group <= kPrizeKinds; ++group)
	{
		const auto firstOf = contenders.begin() + std::ptrdiff_t(teams) * group;
		const auto [fewest, most] = std::minmax_element(firstOf, firstOf + teams);
		if (*most - *fewest > kFrontTolerance)
			return std::string("The rope is not shared out: one colony is a contender for ") +
				   std::to_string(*most) + " of its " +
				   (group ? std::string(kPrizeNames[group - 1]) + " prizes" : std::string("prizes")) +
				   " and another for " + std::to_string(*fewest) + " (tolerance " +
				   std::to_string(kFrontTolerance) + ").";
	}
	return "";
}
} // namespace

MarchlandOptions::MarchlandOptions(const GenerationRequest &r)
	: prizes(r.option("prizes")), march(r.option("march")), levelling(r.option("levelling")),
	  lakes(r.option("lakes")), landform(r.option("landform")), prizeMix(r.option("prize-mix")),
	  wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition marchlandDefinition()
{
	return {
		"marchland",
		61,
		"Marchland",
		5,
		false,
		// Levelling controls the search for contested, evenly shared prizes. Zero keeps
		// the initial random selection; telemetry records the result at every setting.
		{GeneratorControl{"prizes", "Prizes on the rope", 2, 12, 1, 6, ControlGroup::Layout}
			 .withSearchRange(4, 9),
		 GeneratorControl{"march", "March width", 8, 40, 4, 16, ControlGroup::Layout}
			 .withSearchRange(12, 24),
		 GeneratorControl{"levelling", "Levelling", 0, 100, 10, 100, ControlGroup::Layout}
			 .withSearchRange(70, 100),
		 GeneratorControl{"lakes", "Lakes", 0, 40, 5, 10, ControlGroup::Terrain}.withSearchRange(
			 5, 20),
		 GeneratorControl::choice("landform", "Landform",
								  {"Random", "River", "Mountain ranges", "Lake chain", "Woodland"}, 0,
								  ControlGroup::Terrain)
			 .withSearchValues({0}),
		 GeneratorControl::choice("prize-mix", "Prize mix", {"Mixed", "Groves", "Quarries", "Oases"},
								  0, ControlGroup::Layout)
			 .withSearchValues({0}),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		requestFailure,
		validateWorld,
		{"terrain:natural", "style:expansion", "water:moderate", "land:connected", "access:open",
		 "access:chokepoints", "homes:defined", "center:prize", "fruit:contested",
		 "vegetation:lush", "economy:rich-wheat", "economy:rich-wood", "layout:organic",
		 "feature:lakes", "feature:river", "feature:fords", "feature:oases", "feature:mountains",
		 "feature:forest", "feature:orchard", "feature:farmland", "fairness:solved-rope"}};
}
