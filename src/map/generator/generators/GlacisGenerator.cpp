// SPDX-License-Identifier: GPL-3.0-or-later
#include "GlacisGenerator.h"
#include "Climates.h"
#include "ResourceSemantics.h"
#include "Contact.h"
#include "Drawing.h"
#include "FertilityField.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Geometry.h"
#include "Grid.h"
#include "Growth.h"
#include "Homes.h"
#include "LatticeNoise.h"
#include "Orbits.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Resources.h"
#include "Roads.h"
#include "Room.h"
#include "Routes.h"
#include "Settlements.h"
#include "Sketch.h"
#include "Towers.h"
#include "Walls.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
using namespace MapGeneration;

// The Glacis: star forts in open country.
//
// WHAT IT LOOKS LIKE. A bastioned star fort seen from the air, the way Vauban built them: an
// angular stone trace of arrowhead bastions joined by short curtains; a water moat following every
// salient and re-entrant of it; beyond the moat a pale covered way; and then the glacis itself, a
// broad ring of bare, cleared grass sloping away from the works, edged with a sand foot, that
// stands out against the woods and fields of the countryside around. Sand tracks leave the gates
// over causeways and cross the glacis to the country roads. Between the forts run meandering
// streams, and where a stream parts two forts' countryside the road crosses it at a ford. (The
// first version drew square compounds on a plain of bare grass with ruler-straight wadis, and
// nothing read as a fortress: the glacis cannot be seen without the country it is cleared from.)
//
// HOW IT PLAYS. Every colony starts with an ordinary swarm and workers in the courtyard of its
// own fort. Two bastions at the back are its gardens: pockets of grass inside the wall, watered by
// the moat a few tiles beyond it and closed off from the courtyard by a sand gorge line, so the
// opening wheat and wood regrow and never spread over the town. The courtyard holds a small town,
// not a city: growth means leaving through the gates. The glacis is buildable and nothing is
// planted on it, and the sand of the covered way and the foot keep the country's crops from ever
// growing onto it, so a forward inn or tower there is a deliberate move made in the open, next to
// the enemy's works. The country between the forts is where the wealth is - forests, fields, stone
// outcrops, and at every contested ford an orchard of the three fruits and a quarry on both banks -
// and the fords are where neighbours meet. The remaining bastions, those flanking the gates, are
// the tower positions; the starting-towers control puts completed towers there.
//
// FAIRNESS. The forts stand on a lattice (Orbits.h) and every fort is one stencil stamped by whole
// quarter turns, which carry tiles exactly onto tiles, so every colony's walls, moat, glacis,
// gardens and courtyard are identical. The country between them is noise, shared out by nearest
// fort; its streams follow the boundaries between neighbours and its fords are the midpoints of
// those boundaries, so every contested ford is about as far from both forts that share it. The
// lobby's best-of-five start scoring covers what the noise leaves uneven.
//
// FAILURE MODES this design watches for: a beach eating a wall tile (the berm between wall and
// moat is wide enough that it cannot, and design() proves it); crops spreading onto the glacis or
// out of a garden (validateWorld floods the finished grass to prove they cannot); a fort closed
// off (pieceLeak with the gates shut, then every colony walked to from the first); forts too
// close (the glacis narrows first, then the fort, then the map is refused).
namespace
{
// The trace, as shares of the bastion tip radius and of half a bastion's sector (pi / N): the
// curtain's corners (the flank bases), the shoulders where the faces meet the flanks, and the tip.
// Tuned on previews and a Nicowar game (2026-09-16): a slender trace (curtain at 0.56 of the tip)
// read best but left a courtyard too small to grow a town in (half Forts' wheat harvest in 30,000
// ticks); these fatter ones still read as bastions. Fewer bastions need a smaller curtain so the
// arrowheads still project.
struct TraceShape
{
	double curtain, shoulder, flankAngle, shoulderAngle;
};
TraceShape traceShape(int bastions)
{
	if (bastions <= 4)
		return {0.62, 0.82, 0.60, 0.42};
	if (bastions == 5)
		return {0.66, 0.84, 0.55, 0.40};
	return {0.68, 0.85, 0.52, 0.38};
}
// The works outwards from the trace, as distances from it in tiles: the wall (inside the trace),
// the berm of grass between wall and moat (wide enough that the moat's beach never reaches a wall
// tile, since stone stands on pure grass only), the moat's water, the covered way's sand, then the
// glacis of `glacis-width` tiles and its one-tile sand foot.
constexpr double kWall = 2.2, kBerm = 2.5, kMoat = 3, kCovered = 2, kFoot = 1;
// An irrigated outer bank, inside the sand covered way. Beaches consume its inner
// edge, so widths below three leave too little pure grass and are omitted.
constexpr int kMoatBank = 5, kLeastMoatBank = 3, kMoatCoverPercent = 65;
constexpr int kRiverBankReach = 7, kRiverCoverPercent = 30;
// Tiles beyond the foot that belong to the fort's zone: no stream, road or deposit, so a track
// meets the foot square and the country's crops start a few tiles out.
constexpr double kZoneMargin = 2;
// Gates are three tiles wide through the wall; the causeway over the moat five vertices; the track
// over the covered way, glacis and foot three.
constexpr double kGateHalf = 1.5, kCausewayHalf = 2.0, kTrackHalf = 1.0;
// The kitchen gardens: every courtyard tile behind a line this far back of the fort's middle is
// garden, closed off from the town in front by one row of sand corners, and split into a wheat half
// and a wood half by a sand lane as wide as the back gate running from it to the garden line (so
// the gate, too, opens on sand and not on garden). Each half has a cistern, a
// pond of water corners within this radius of its middle, so the gardens regrow (the moat alone,
// five tiles beyond the wall, left the first design's bastion gardens food-capped at 28 units in a
// 30,000-tick Nicowar game).
constexpr double kGardenFront = 1.5, kCisternRadius = 2.4;
// Negotiation floors: a glacis narrower than 4 no longer reads as one, and a fort under 20 has no
// courtyard left; the country between two forts' zones needs room for a stream and its banks.
constexpr int kLeastGlacis = 4, kLeastFort = 20, kCountryBetween = 16;
// The gardens' crops: the wheat half is planted to this share of its ground and the wood half to
// this, around the cisterns, scaled by the amounts, never below the unscaled floors that feed an
// opening. A half must keep this much pure grass once its sand and beaches are laid.
constexpr int kGardenWheatPercent = 75, kGardenWoodPercent = 45, kGardenWheatFloor = 40,
			  kGardenWoodFloor = 20, kLeastGardenTiles = 40, kLeastWoodGardenTiles = 24,
			  kDefaultFort = 30, kLeastThreeGardens = 26;
// The wood garden is the outer part of the second half (its bastion), beyond an arc of sand at this
// share of the curtain's inner radius; the rest of that half is a second wheat garden. (Equal wheat and wood halves
// fed 34 to 42 Nicowar colonists and then starved them; wood was never short.)
constexpr double kWoodArc = 0.98;
// Streams wander this far from the boundary between two forts' country, over a noise field; their
// water is a stroke three vertices wide. A stream boundary shorter than this is a corner where
// three forts meet, not a front, and gets no stream.
constexpr int kLeastBoundary = 24;
// A stream's course: the boundary walk displaced sideways by two sine waves along it, of a long
// and a short wavelength drawn per stream, tapered to nothing at its ends so streams still meet
// where three forts' country does. Its water is a stroke this wide.
constexpr double kMeanderLong = 6, kMeanderShort = 1.5, kStreamHalfWidth = 1.4;
// Ponds in the country, one per this many tiles of it, each this many water corners, well away
// from the forts and the streams: the water that makes fields out in the country.
constexpr int kCountryTilesPerPond = 1800, kPondCorners = 40, kPondClearance = 9;
// The contested ford is a 5x5 of sand at a stream's middle; its prizes stand this far out on both
// banks: three fruit groves along the bank, a quarry behind them.
constexpr int kFordHalf = 2, kPrizeOut = 8, kQuarryOut = 12, kGroveSpacing = 4, kGroveTiles = 4;
// The country: forest on the woodiest share of it, then fields, outcrops and groves.
constexpr int kForestPercent = 30, kFieldTilesPer = 16, kOutcropTilesPer = 700, kGroveTilesPer = 1100;
// Towers: two open pads per colony in its tower bastions, four tiles apart.
constexpr int kTowerPads = 2, kTowerSpacing = 4;

// What each stencil vertex is, for sketchTerrain's catalogue terrain: the sand of earlier revisions
// is now paving (covered way, causeways, tracks, garden lanes), barren ground (the wood garden's arc)
// or rough scree (the glacis and its foot).
enum VertexKind : unsigned char
{
	kPlainVertex,
	kCausewayVertex,
	kCoveredVertex,
	kGlacisVertex,
	kTrackVertex,
	kFootVertex,
	kLaneVertex,
	kArcVertex
};

enum TileKind : signed char
{
	kOutside,
	kCourt,
	kPocket, // inside a front bastion, beyond its chord: tower ground
	kGarden, // behind the garden line
	kWallTile,
	kGateTile,
	kBermTile,
	kMoatTile,
	kMoatBankTile,
	kCoveredTile,
	kGlacisTile,
	kFootTile
};

double segmentDistance(double px, double py, double ax, double ay, double bx, double by)
{
	const double dx = bx - ax, dy = by - ay;
	const double len2 = dx * dx + dy * dy;
	const double s = len2 > 0 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0, 1.0) : 0;
	return std::hypot(px - ax - s * dx, py - ay - s * dy);
}

// One fort in its own frame, stamped at every colony by quarter turns. Vertices and tiles are
// stored separately: a vertex at offset (dx, dy) is the frame point (dx, dy), a tile the point
// (dx + 0.5, dy + 0.5), so a quarter turn about the origin vertex carries both grids onto
// themselves exactly.
struct FortStencil
{
	int extent = 0; // offsets run from -extent to extent
	int bastions = 5;
	double tip = 0, glacis = 0;
	std::vector<unsigned char> vertex; // TerrainType
	std::vector<unsigned char> vkind;  // VertexKind of each vertex
	std::vector<signed char> kind;     // TileKind of each tile
	std::vector<unsigned char> ridge;  // wall tiles of the bastions, beyond the curtains' line
	std::vector<signed char> half;     // for kGarden tiles, the garden: 0 and 2 wheat, 1 wood
	std::vector<unsigned char> zone;   // tiles within the fort's zone (no country features)
	std::vector<unsigned char> core;   // tiles out to the foot (roads keep off)
	// Gardens: 0 and 2 are wheat, 1 is wood.
	std::array<ShapePoint, 3> cisterns{};  // frame points, by garden (the wood garden's is a seed)
	std::array<int, 3> gardenTiles{};      // pure grass in each garden, beaches laid
	bool threeGardens = true;
	ShapePoint swarm{};                    // frame point
	std::vector<ShapePoint> gateEnds;      // frame points just beyond each gate's foot
	int side() const { return 2 * extent + 1; }
	int index(int dx, int dy) const { return (dy + extent) * side() + dx + extent; }
};

FortStencil buildStencil(int bastions, double tip, double glacis, int gates, int moatBank)
{
	FortStencil s;
	s.bastions = bastions;
	s.tip = tip;
	s.glacis = glacis;
	const TraceShape shape = traceShape(bastions);
	const double half = kPi / bastions;
	std::vector<ShapePoint> trace;
	std::vector<double> bastionAngle;
	for (int b = 0; b < bastions; ++b)
	{
		const double a = half + 2 * kPi * b / bastions;
		bastionAngle.push_back(a);
		const double pts[5][2] = {{shape.curtain, -shape.flankAngle},
								  {shape.shoulder, -shape.shoulderAngle},
								  {1, 0},
								  {shape.shoulder, shape.shoulderAngle},
								  {shape.curtain, shape.flankAngle}};
		for (const auto &p : pts)
			trace.push_back(polarPoint(0, 0, p[0] * tip, a + p[1] * half));
	}
	const auto signedDistance = [&](double px, double py)
	{
		double nearest = 1e9;
		bool in = false;
		const size_t n = trace.size();
		for (size_t i = 0; i < n; ++i)
		{
			const ShapePoint &a = trace[i], &b = trace[(i + 1) % n];
			nearest = std::min(nearest, segmentDistance(px, py, a.x, a.y, b.x, b.y));
			if ((a.y > py) != (b.y > py) && px < a.x + (py - a.y) * (b.x - a.x) / (b.y - a.y))
				in = !in;
		}
		return in ? -nearest : nearest;
	};
	// Gates open in the curtains facing the four ways out, in the order front, back, left, right, as
	// many as asked: the country roads run to the fords between neighbouring forts, which lie along
	// the lattice's axes, so every road leaves its fort straight out of a gate.
	std::vector<double> gateAngles;
	std::vector<int> gateCurtains;
	for (double target : {0.0, kPi, kPi / 2, 3 * kPi / 2})
	{
		if (int(gateCurtains.size()) >= gates)
			break;
		int best = -1;
		double nearest = 1e9;
		for (int c = 0; c < bastions; ++c)
		{
			const double off = std::abs(std::remainder(2 * kPi * c / bastions - target, 2 * kPi));
			if (std::find(gateCurtains.begin(), gateCurtains.end(), c) == gateCurtains.end() &&
				off < nearest - 1e-9)
			{
				nearest = off;
				best = c;
			}
		}
		gateCurtains.push_back(best);
		gateAngles.push_back(2 * kPi * best / bastions);
	}
	// The garden lane splits the gardens in two on the fort's true symmetry axis, always exactly
	// kPi: bastion b's tip at half + 2*kPi*b/bastions always mirrors bastion (bastions-1-b)'s about
	// the front-back line, for any bastion count. A curtain sits exactly on that axis only for an
	// even bastion count (kPi is then also the back gate's curtain, so the lane still runs to its
	// gate); an odd count has no curtain there, and snapping the axis to the nearest one instead
	// (36 degrees off, for five bastions) threw the two rear gardens out of balance badly enough
	// that one fell under its floor on every roll: five-pointed forts failed to generate at all on
	// default settings (garden tiles 319/58/14 against a 40-tile floor).
	const double back = kPi;
	const double court = shape.curtain * tip - kWall;
	// The cisterns shrink with a fort shrunk to fit a crowded map, so their beaches leave it gardens.
	const double cistern = std::clamp(kCisternRadius * court / 18, 1.6, kCisternRadius);
	// A cistern in each wheat garden, towards the back curtain, off the lane to its own side (garden 0 lies on the lane's left, (-sin, cos) of the way back); the wood
	// garden's seed out beyond the arc.
	const auto backFrame = [&](double along, double across)
	{
		return ShapePoint{along * std::cos(back) - across * std::sin(back),
						  along * std::sin(back) + across * std::cos(back)};
	};
	// A fort shrunk below kLeastThreeGardens has no room for the arc: its whole second half is wood.
	s.threeGardens = tip >= kLeastThreeGardens;
	// The cisterns stand at the back of their gardens, so the wheat between the garden line and
	// the water is one unbroken block (see the planting below).
	s.cisterns = {backFrame(0.7 * court, 0.4 * court),
				  s.threeGardens ? backFrame(0.85 * court, -0.75 * court)
								 : backFrame(0.7 * court, -0.4 * court),
				  backFrame(0.7 * court, -0.4 * court)};
	s.swarm = {0.35 * court, 0};

	const double bankTo = kBerm + kMoat + moatBank;
	const double glacisFrom = bankTo + kCovered, footTo = glacisFrom + glacis + kFoot;
	s.extent = int(std::ceil(tip + footTo + kZoneMargin)) + 2;
	const int side = s.side();
	s.vertex.assign(size_t(side) * side, GRASS);
	s.vkind.assign(size_t(side) * side, kPlainVertex);
	s.ridge.assign(size_t(side) * side, 0);
	s.kind.assign(size_t(side) * side, kOutside);
	s.half.assign(size_t(side) * side, -1);
	s.zone.assign(size_t(side) * side, 0);
	s.core.assign(size_t(side) * side, 0);
	const auto nearGate = [&](double px, double py, double halfWidth)
	{
		for (double g : gateAngles)
		{
			const double along = px * std::cos(g) + py * std::sin(g);
			const double across = -px * std::sin(g) + py * std::cos(g);
			if (along > 0 && std::abs(across) <= halfWidth)
				return true;
		}
		return false;
	};
	// A front bastion's interior beyond the chord between its flank bases: where towers go.
	const auto inFrontBastion = [&](double px, double py)
	{
		for (int b = 0; b < bastions; ++b)
		{
			if (std::cos(bastionAngle[b]) < 0.2 ||
				std::abs(std::remainder(std::atan2(py, px) - bastionAngle[b], 2 * kPi)) >= half)
				continue;
			const ShapePoint a = polarPoint(0, 0, shape.curtain * tip, bastionAngle[b] - shape.flankAngle * half);
			const ShapePoint c = polarPoint(0, 0, shape.curtain * tip, bastionAngle[b] + shape.flankAngle * half);
			const double cross = (c.x - a.x) * (py - a.y) - (c.y - a.y) * (px - a.x);
			const double origin = (c.x - a.x) * (0 - a.y) - (c.y - a.y) * (0 - a.x);
			if ((cross > 0) != (origin > 0))
				return true;
		}
		return false;
	};
	const double backX = std::cos(back), backY = std::sin(back);
	std::vector<unsigned char> lines(size_t(side) * side, 0);
	for (int dy = -s.extent; dy <= s.extent; ++dy)
		for (int dx = -s.extent; dx <= s.extent; ++dx)
		{
			const int at = s.index(dx, dy);
			// The vertex.
			{
				const double px = dx, py = dy, d = signedDistance(px, py);
				unsigned char terrain = GRASS, vkind = kPlainVertex;
				const bool causeway = nearGate(px, py, kCausewayHalf),
						   track = nearGate(px, py, kTrackHalf);
				if (d > kBerm && d <= kBerm + kMoat)
				{
					terrain = causeway ? SAND : WATER;
					vkind = causeway ? kCausewayVertex : kPlainVertex;
				}
				else if (d > kBerm + kMoat && d <= bankTo)
				{
					terrain = causeway ? SAND : GRASS;
					vkind = causeway ? kCausewayVertex : kPlainVertex;
				}
				else if (d > bankTo && d <= glacisFrom)
				{
					terrain = SAND;
					vkind = kCoveredVertex;
				}
				else if (d > glacisFrom && d <= footTo - kFoot)
				{
					terrain = track ? SAND : GRASS;
					vkind = track ? kTrackVertex : kGlacisVertex;
				}
				else if (d > footTo - kFoot && d <= footTo)
				{
					terrain = track ? SAND : GRASS;
					vkind = track ? kTrackVertex : kFootVertex;
				}
				else if (d <= 0.3)
				{
					// The garden line across the courtyard, and the lane down the gardens' middle.
					const double along = px * backX + py * backY, across = -px * backY + py * backX;
					if (std::abs(px + kGardenFront) <= 0.6 ||
						(px < -kGardenFront && along > 0 && std::abs(across) <= kCausewayHalf))
						lines[at] = 1;
					if (s.threeGardens && px < -kGardenFront && across < -kCausewayHalf &&
						std::abs(std::hypot(px, py) - kWoodArc * court) <= 0.6 && !lines[at])
						lines[at] = 2;
					for (const int h : {0, s.threeGardens ? 2 : 0})
						if (std::hypot(px - s.cisterns[h].x, py - s.cisterns[h].y) <= cistern)
							terrain = WATER;
				}
				s.vertex[at] = terrain;
				s.vkind[at] = vkind;
			}
			// The tile.
			{
				const double px = dx + 0.5, py = dy + 0.5, d = signedDistance(px, py);
				TileKind kind = kOutside;
				if (d <= -kWall)
				{
					if (px < -kGardenFront)
					{
						kind = kGarden;
						const double across = -px * backY + py * backX;
						s.half[at] = across > 0 ? 0
									 : !s.threeGardens || std::hypot(px, py) > kWoodArc * court ? 1
																								: 2;
					}
					else
						kind = inFrontBastion(px, py) ? kPocket : kCourt;
				}
				else if (d <= 0)
				{
					kind = nearGate(px, py, kGateHalf) ? kGateTile : kWallTile;
					// The bastions' faces and flanks stand out beyond the curtains' line.
					s.ridge[at] = kind == kWallTile && std::hypot(px, py) > shape.curtain * tip + 0.5;
				}
				else if (d <= kBerm)
					kind = kBermTile;
				else if (d <= kBerm + kMoat)
					kind = kMoatTile;
				else if (d <= bankTo)
					kind = kMoatBankTile;
				else if (d <= glacisFrom)
					kind = kCoveredTile;
				else if (d <= footTo - kFoot)
					kind = kGlacisTile;
				else if (d <= footTo)
					kind = kFootTile;
				s.kind[at] = kind;
				s.zone[at] = d <= footTo + kZoneMargin;
				s.core[at] = d <= footTo;
			}
		}
	// Every line vertex is drawn (sketchTerrain paves the lanes and lays the arc as barren ground),
	// right up to the wall, whose rock takes over at its own vertices.
	for (int dy = -s.extent + 1; dy <= s.extent; ++dy)
		for (int dx = -s.extent + 1; dx <= s.extent; ++dx)
		{
			const int at = s.index(dx, dy);
			if (!lines[at] || s.vertex[at] != GRASS)
				continue;
			s.vertex[at] = SAND;
			s.vkind[at] = lines[at] == 2 ? kArcVertex : kLaneVertex;
		}
	// A cistern's pond stops short of the wall's inner face the same way: stone stands on pure grass
	// only, so a cistern whose circle reaches within beach range of a wall vertex would drown the
	// wall instead of just its own garden. layBeaches spreads sand to every corner within one step
	// (all eight neighbours) of a water corner, and a tile is pure only once all four of its own
	// corners are, so a water vertex at (dx, dy) can spoil any wall tile with a corner in the 4x4
	// block from (dx-2, dy-2) to (dx+1, dy+1), not just the four tiles it is a corner of itself. The
	// along/across offsets that place a cistern are tuned for the curtain directly behind it; a
	// bastion count whose curtains do not sit at even multiples of a quarter turn (five, for one) can
	// swing a cistern's sideways offset close enough to a neighbouring curtain's wall to reach it, so
	// every cistern vertex is checked here rather than trusted from its offset alone.
	for (int dy = -s.extent + 1; dy <= s.extent; ++dy)
		for (int dx = -s.extent + 1; dx <= s.extent; ++dx)
		{
			if (s.vertex[s.index(dx, dy)] != WATER)
				continue;
			bool spoils = false;
			for (int ty = std::max(-s.extent, dy - 2); ty <= std::min(s.extent, dy + 1) && !spoils; ++ty)
				for (int tx = std::max(-s.extent, dx - 2); tx <= std::min(s.extent, dx + 1) && !spoils; ++tx)
					spoils = s.kind[s.index(tx, ty)] == kWallTile;
			if (spoils)
				s.vertex[s.index(dx, dy)] = GRASS;
		}
	// Where the garden line meets the wall's inner face at a slant, the corners it could not take
	// can leave a diagonal of pure grass between the gardens and the courtyard. Any tile a crop in
	// the gardens could step onto that is not garden becomes wall, until none is left.
	const auto vertexAfterBeach = [&](int vx, int vy)
	{
		const unsigned char v = s.vertex[s.index(vx, vy)];
		if (v != GRASS)
			return v;
		for (int ny = vy - 1; ny <= vy + 1; ++ny)
			for (int nx = vx - 1; nx <= vx + 1; ++nx)
				if (nx >= -s.extent && nx <= s.extent && ny >= -s.extent && ny <= s.extent &&
					s.vertex[s.index(nx, ny)] == WATER)
					return static_cast<unsigned char>(SAND);
		return v;
	};
	const auto pureAt = [&](int dx, int dy)
	{
		return vertexAfterBeach(dx, dy) == GRASS && vertexAfterBeach(dx + 1, dy) == GRASS &&
			   vertexAfterBeach(dx, dy + 1) == GRASS && vertexAfterBeach(dx + 1, dy + 1) == GRASS;
	};
	for (bool sealed = false; !sealed;)
	{
		sealed = true;
		for (int dy = -s.extent + 1; dy < s.extent - 1; ++dy)
			for (int dx = -s.extent + 1; dx < s.extent - 1; ++dx)
			{
				const int at = s.index(dx, dy);
				if (s.kind[at] == kGarden || s.kind[at] == kWallTile || s.kind[at] == kOutside ||
					!pureAt(dx, dy))
					continue;
				bool touches = false;
				for (int ny = dy - 1; ny <= dy + 1 && !touches; ++ny)
					for (int nx = dx - 1; nx <= dx + 1 && !touches; ++nx)
						touches = s.kind[s.index(nx, ny)] == kGarden && pureAt(nx, ny);
				if (touches)
				{
					s.kind[at] = kWallTile;
					sealed = false;
				}
			}
	}
	// Each half's pure grass once the cisterns' beaches are laid: tiles whose four corners are grass
	// and with no water corner in the ring round them.
	for (int dy = -s.extent + 1; dy < s.extent - 1; ++dy)
		for (int dx = -s.extent + 1; dx < s.extent - 1; ++dx)
		{
			const int at = s.index(dx, dy);
			if (s.kind[at] != kGarden)
				continue;
			bool pure = true;
			for (int vy = dy - 1; vy <= dy + 2 && pure; ++vy)
				for (int vx = dx - 1; vx <= dx + 2 && pure; ++vx)
				{
					const bool corner = vx >= dx && vx <= dx + 1 && vy >= dy && vy <= dy + 1;
					const unsigned char v = s.vertex[s.index(vx, vy)];
					pure = corner ? v == GRASS : v != WATER;
				}
			s.gardenTiles[s.half[at]] += pure;
		}
	for (double g : gateAngles)
	{
		double r = 0;
		while (signedDistance(r * std::cos(g), r * std::sin(g)) <= footTo + 0.5)
			r += 0.5;
		s.gateEnds.push_back(polarPoint(0, 0, r + 1, g));
	}
	return s;
}

struct Ford
{
	int tile;
	ShapePoint along; // the stream's direction at the ford, a unit vector
	int a, b;         // the two forts whose country the stream parts
};

struct Layout
{
	Torus t{1, 1};
	FortStencil stencil;
	std::vector<ShapePoint> homes;
	std::vector<int> facings;
	TerrainSketch sketch; // terrain vertices
	std::vector<signed char> kind;
	std::vector<int> fortOf;    // colony of every tile in a fort's zone, else -1
	std::vector<int> gardenOf;  // colony * 3 + garden for garden tiles, else -1
	std::vector<unsigned char> core, zone, wall, gate, glacis, roads, river;
	// vkind: the stencil's VertexKind at every vertex; ridge: the bastion wall tiles; ford: road
	// vertices laid over water; outcrop: the rock outcrops at the fords that hold their quarries.
	std::vector<unsigned char> vkind, ridge, ford, outcrop;
	std::vector<int> outcropSeeds;
	std::vector<Ford> fords;
	int streams = 0;
	std::string failure;
};

Layout design(const GenerationRequest &request, GenerationContext &context)
{
	const GlacisOptions o(request);
	Layout L;
	L.t = {1 << request.wDec, 1 << request.hDec};
	const Torus &t = L.t;
	const int n = t.size(), teams = std::max(1, request.nbTeams);

	// Sequence named-stream draws in separate statements: argument evaluation order differs
	// between compilers.
	const int bastions =
		o.bastions == 0 ? 4 + int(context.bounded("glacis-bastions", 3)) : o.bastions + 3;
	const int offsetX = int(context.bounded("glacis-layout", std::uint32_t(t.w)));
	const int offsetY = int(context.bounded("glacis-layout", std::uint32_t(t.h)));
	L.homes = latticeSites(t.w, t.h, teams, offsetX, offsetY).sites;
	dealStarts(context, L.homes);
	// One facing for every colony, drawn once per map. A home stencil turned by different quarter
	// turns covers identical tiles, but the AIs scan along the map's axes: with a facing per colony,
	// Numbi colonies on The Glacis grew to 60 in one facing and 20 to 30 in the others (rotation
	// tournaments, 2026-09-16). The same facing makes every home an exact translation of the others.
	const int facing = int(context.bounded("glacis-facing", 4));
	L.facings.assign(teams, facing);
	context.telemetry.measure("glacis.fort.facing", facing);
	context.telemetry.measure("glacis.bastions", bastions);

	// Negotiate the fort into the lattice: the glacis narrows first, then the fort.
	double nearest = std::min(t.w, t.h);
	for (int a = 0; a < teams; ++a)
		for (int b = a + 1; b < teams; ++b)
			nearest = std::min(nearest, siteDistance(t, L.homes[a], L.homes[b]));
	int tip = o.fortSize, glacis = o.glacisWidth;
	const auto reach = [&]
	{ return tip + kBerm + kMoat + kCovered + glacis + kFoot + kZoneMargin; };
	while (2 * reach() + kCountryBetween > nearest)
	{
		if (glacis > kLeastGlacis)
		{
			glacis -= 2;
			context.telemetry.fallback("glacis.glacis.narrowed", "Forts too close for the glacis");
		}
		else if (tip > kLeastFort)
		{
			tip -= 2;
			context.telemetry.fallback("glacis.fort.shrunk", "Forts too close for their size");
		}
		else
		{
			L.failure = "Too many colonies for this map; use a bigger map or fewer colonies.";
			return L;
		}
	}
	context.telemetry.measure("glacis.fort.tip", tip);
	context.telemetry.measure("glacis.glacis.width", glacis);
	// Spend only the space left after the ordinary fort/glacis negotiation.
	// Optional outer farmland must not shrink an existing courtyard or crowd a stream.
	int moatBank = std::min(kMoatBank, int(std::floor((nearest - kCountryBetween) / 2 - reach())));
	if (moatBank < kLeastMoatBank)
		moatBank = 0;
	context.telemetry.measure("glacis.moat.bank-width", moatBank);
	if (moatBank < kMoatBank)
		context.telemetry.fallback("glacis.moat.bank-reduced", "Limited spare room outside the moat");
	L.stencil = buildStencil(bastions, tip, glacis, o.gates, moatBank);
	context.telemetry.measure("glacis.garden.wheat-tiles",
							  L.stencil.gardenTiles[0] + L.stencil.gardenTiles[2]);
	context.telemetry.measure("glacis.garden.wood-tiles", L.stencil.gardenTiles[1]);
	// The floors are for the default fort; a fort shrunk to fit a crowded map keeps gardens in
	// proportion to its courtyard, never below a quarter of them.
	const double scale = std::max(0.3, double(tip * tip) / (kDefaultFort * kDefaultFort));
	if (L.stencil.gardenTiles[0] < kLeastGardenTiles * scale ||
		(L.stencil.threeGardens && L.stencil.gardenTiles[2] < kLeastGardenTiles * scale) ||
		L.stencil.gardenTiles[1] < kLeastWoodGardenTiles * scale)
	{
		L.failure = "The fort is too small for its gardens; raise Fort size.";
		return L;
	}
	const FortStencil &s = L.stencil;
	context.telemetry.measure("glacis.bastions.actual", s.bastions);

	// Stamp every fort.
	L.sketch.assign(n, GRASS);
	L.kind.assign(n, kOutside);
	L.fortOf.assign(n, -1);
	L.gardenOf.assign(n, -1);
	L.core.assign(n, 0);
	L.zone.assign(n, 0);
	L.wall.assign(n, 0);
	L.gate.assign(n, 0);
	L.glacis.assign(n, 0);
	L.roads.assign(n, 0);
	L.river.assign(n, 0);
	for (auto *mask : {&L.vkind, &L.ridge, &L.ford, &L.outcrop})
		mask->assign(n, 0);
	for (int k = 0; k < teams; ++k)
	{
		const int cx = int(std::lround(L.homes[k].x)), cy = int(std::lround(L.homes[k].y));
		for (int dy = -s.extent; dy <= s.extent; ++dy)
			for (int dx = -s.extent; dx <= s.extent; ++dx)
			{
				const int at = s.index(dx, dy);
				const auto [vx, vy] = turnStencilVertex(L.facings[k], dx, dy);
				const int v = t.at(cx + vx, cy + vy);
				if (s.vertex[at] != GRASS)
					L.sketch[v] = TerrainType(s.vertex[at]);
				if (s.vkind[at] != kPlainVertex)
					L.vkind[v] = s.vkind[at];
				const auto [tx, ty] = turnStencilTile(L.facings[k], dx, dy);
				const int i = t.at(cx + tx, cy + ty);
				if (!s.zone[at])
					continue;
				if (L.fortOf[i] >= 0 && L.fortOf[i] != k)
				{
					L.failure = "Too many colonies for this map; use a bigger map or fewer colonies.";
					return L;
				}
				L.fortOf[i] = k;
				L.zone[i] = 1;
				L.core[i] = s.core[at];
				L.kind[i] = s.kind[at];
				L.wall[i] = s.kind[at] == kWallTile;
				L.ridge[i] = s.ridge[at];
				L.gate[i] = s.kind[at] == kGateTile;
				L.glacis[i] = s.kind[at] == kGlacisTile;
				if (s.kind[at] == kGarden)
					L.gardenOf[i] = k * 3 + s.half[at];
			}
	}

	// The country: every tile belongs to its nearest fort, and a stream follows every long
	// boundary between two forts' country, wandering over a noise field.
	const std::vector<int> meander = fractalNoise(t.w, t.h, 32, 3, context.stream("glacis-streams"));
	const std::vector<int> uplands = fractalNoise(t.w, t.h, 64, 3, context.stream("glacis-uplands"));
	std::vector<unsigned char> water(n, 0);
	if (teams > 1)
	{
		std::vector<int> owner(n, 0);
		for (int i = 0; i < n; ++i)
		{
			int best = INT_MAX;
			for (int k = 0; k < teams; ++k)
			{
				const int d = t.dist2(t.remainderX(i), i / t.w, int(std::lround(L.homes[k].x)),
									  int(std::lround(L.homes[k].y)));
				if (d < best)
				{
					best = d;
					owner[i] = k;
				}
			}
		}
		std::vector<int> pairKey(n, -1);
		for (int i = 0; i < n; ++i)
		{
			const int x = t.remainderX(i), y = i / t.w;
			for (const int j : {t.at(x + 1, y), t.at(x, y + 1)})
				if (owner[j] != owner[i])
				{
					const int a = std::min(owner[i], owner[j]), b = std::max(owner[i], owner[j]);
					pairKey[i] = a * teams + b;
				}
		}
		std::vector<unsigned char> seen(n, 0);
		std::vector<unsigned char> blocked(n, 0);
		for (int i = 0; i < n; ++i)
			blocked[i] = L.zone[i];
		const std::vector<int> fromZone = stepsFrom(t, blocked);
		for (int start = 0; start < n; ++start)
		{
			if (pairKey[start] < 0 || seen[start])
				continue;
			// One boundary: its tiles, eight-connected, with the same pair of forts.
			std::vector<int> component{start};
			seen[start] = 1;
			for (size_t q = 0; q < component.size(); ++q)
			{
				const int x = t.remainderX(component[q]), y = component[q] / t.w;
				for (int ddy = -1; ddy <= 1; ++ddy)
					for (int ddx = -1; ddx <= 1; ++ddx)
					{
						const int j = t.at(x + ddx, y + ddy);
						if (!seen[j] && pairKey[j] == pairKey[start])
						{
							seen[j] = 1;
							component.push_back(j);
						}
					}
			}
			if (int(component.size()) < kLeastBoundary)
				continue;
			const std::vector<unsigned char> mask = tileMask(t, component);
			const auto farthest = [&](int from)
			{
				const std::vector<int> steps = stepsFrom(t, tileMask(t, {from}), mask);
				int best = from;
				for (int i : component)
					if (steps[i] > steps[best])
						best = i;
				return best;
			};
			const int end1 = farthest(component.front()), end2 = farthest(end1);
			const std::vector<int> fromBoundary = stepsFrom(t, mask);
			std::vector<int> path = cheapestWalk(
				t, GridNeighbors::Cardinal, {end1}, tileMask(t, {end2}),
				[&](int, int to, int, int)
				{
					if (fromBoundary[to] > 2 || (fromZone[to] >= 0 && fromZone[to] <= 3))
						return -1;
					return 10 + 4 * fromBoundary[to];
				});
			if (path.size() < 8)
				continue;
			// Unwrap the walk and displace it.
			const int m = int(path.size());
			std::vector<ShapePoint> base(m);
			base[0] = {double(t.remainderX(path[0])), double(path[0] / t.w)};
			for (int j = 1; j < m; ++j)
				base[j] = {base[j - 1].x + t.offsetX(t.remainderX(path[j - 1]), t.remainderX(path[j])),
						   base[j - 1].y + t.offsetY(path[j - 1] / t.w, path[j] / t.w)};
			const double longWave = 40 + context.bounded("glacis-meander", 32);
			const double shortWave = 14 + context.bounded("glacis-meander", 10);
			const double longPhase = context.bounded("glacis-meander", 628) / 100.0;
			const double shortPhase = context.bounded("glacis-meander", 628) / 100.0;
			std::vector<StrokePoint> course(m);
			std::vector<ShapePoint> tangent(m);
			for (int j = 0; j < m; ++j)
			{
				const ShapePoint &a = base[std::max(0, j - 5)], &b = base[std::min(m - 1, j + 5)];
				const double len = std::max(1e-9, std::hypot(b.x - a.x, b.y - a.y));
				tangent[j] = {(b.x - a.x) / len, (b.y - a.y) / len};
				const double along = double(j) / (m - 1);
				const double taper = std::sqrt(std::sin(kPi * along));
				const double side =
					taper * (kMeanderLong * std::sin(2 * kPi * j / longWave + longPhase) +
							 kMeanderShort * std::sin(2 * kPi * j / shortWave + shortPhase));
				course[j] = {base[j].x - tangent[j].y * side, base[j].y + tangent[j].x * side,
							 kStreamHalfWidth};
			}
			std::vector<unsigned char> stream(n, 0);
			strokePath(stream, t, course);
			for (int i = 0; i < n; ++i)
				if (stream[i] && (fromZone[i] < 0 || fromZone[i] > 2))
					water[i] = L.river[i] = 1;
			++L.streams;
			const int mid = m / 2;
			const double ax = tangent[mid].x, ay = tangent[mid].y, len = 1;
			path[mid] = t.at(int(std::lround(course[mid].x)), int(std::lround(course[mid].y)));
			L.fords.push_back({path[mid], {ax / len, ay / len}, pairKey[start] / teams,
							   pairKey[start] % teams});
		}
	}
	// Ponds out in the country.
	{
		std::vector<unsigned char> keepOff(n, 0);
		int country = 0;
		for (int i = 0; i < n; ++i)
		{
			keepOff[i] = L.zone[i] || water[i];
			country += !L.zone[i];
		}
		const std::vector<int> clearance = stepsFrom(t, keepOff);
		std::vector<int> queued(n, 0);
		const int ponds = country / kCountryTilesPerPond;
		int placed = 0;
		for (int p = 0; p < ponds; ++p)
			for (int attempt = 0; attempt < 40; ++attempt)
			{
				const int seed = int(context.bounded("glacis-ponds", std::uint32_t(n)));
				if (clearance[seed] < kPondClearance || water[seed])
					continue;
				bool apart = true;
				for (int i = 0; i < n && apart; ++i)
					apart = !(queued[i] && t.chebyshev(t.remainderX(i), i / t.w, t.remainderX(seed), seed / t.w) < 2 * kPondClearance);
				if (!apart)
					continue;
				growWater(
					t, water, seed, kPondCorners, [&](int i) { return clearance[i] >= 4; },
					[&](int i)
					{
						const long long dx = t.offsetX(t.remainderX(seed), t.remainderX(i)),
										dy = t.offsetY(seed / t.w, i / t.w);
						return dx * dx + dy * dy + meander[i] / 512;
					},
					queued, p + 1);
				++placed;
				break;
			}
		context.telemetry.measure("glacis.country.ponds", placed);
	}
	for (int i = 0; i < n; ++i)
		if (water[i])
			L.sketch[i] = WATER;
	// Every contested ford is sand, and a country road runs from it to the nearest gate of each
	// fort it lies between, over the cheapest ground (roads share their way where they can).
	for (const Ford &ford : L.fords)
		for (int ddy = -kFordHalf; ddy <= kFordHalf; ++ddy)
			for (int ddx = -kFordHalf; ddx <= kFordHalf; ++ddx)
			{
				const int j = t.at(t.remainderX(ford.tile) + ddx, ford.tile / t.w + ddy);
				L.sketch[j] = SAND;
				L.roads[j] = 1;
				L.ford[j] = 1;
			}
	const std::vector<int> fromCore = stepsFrom(t, L.core);
	for (const Ford &ford : L.fords)
		for (const int k : {ford.a, ford.b})
		{
			const int cx = int(std::lround(L.homes[k].x)), cy = int(std::lround(L.homes[k].y));
			int end = -1, best = INT_MAX;
			for (const ShapePoint &e : s.gateEnds)
			{
				const ShapePoint p = turnStencilPoint(L.facings[k], e);
				const int tile = t.at(cx + int(std::lround(p.x)), cy + int(std::lround(p.y)));
				const int d = t.dist2(t.remainderX(tile), tile / t.w, t.remainderX(ford.tile), ford.tile / t.w);
				if (d < best)
				{
					best = d;
					end = tile;
				}
			}
			const std::vector<int> path = cheapestWalk(
				t, GridNeighbors::Eight, {end}, tileMask(t, {ford.tile}),
				[&](int, int to, int ddx, int ddy)
				{
					if (L.core[to])
						return -1;
					if (L.roads[to])
						return ddx && ddy ? 4 : 3;
					// Keep off the foot of the glacis, so tracks come in square to the gate.
					const int nearFoot = fromCore[to] >= 0 ? std::max(0, 8 - fromCore[to]) : 0;
					return (ddx && ddy ? 14 : 10) + uplands[to] / 4096 + (water[to] ? 200 : 0) +
						   8 * nearFoot;
				});
			if (path.empty())
			{
				L.failure = "A fort cannot reach its ford; use a bigger map or fewer colonies.";
				return L;
			}
			for (int i : path)
				for (int ddy = -1; ddy <= 1; ++ddy)
					for (int ddx = -1; ddx <= 1; ++ddx)
					{
						const int j = t.at(t.remainderX(i) + ddx, i / t.w + ddy);
						if (!L.core[j])
						{
							if (L.sketch[j] == WATER)
								L.ford[j] = 1;
							L.roads[j] = 1;
							L.sketch[j] = SAND;
						}
					}
		}
	context.telemetry.measure("glacis.streams", L.streams);
	context.telemetry.measure("glacis.fords", int(L.fords.size()));

	// A rock outcrop on each bank of every contested ford, kQuarryOut out, holding the ford's quarry
	// face: the ford quarries were bare stone on grass, like the walls. Nudged along the bank's
	// normal until it stands clear of water, roads and the forts' zones.
	{
		std::vector<unsigned char> busy(n, 0);
		for (int i = 0; i < n; ++i)
			busy[i] = L.zone[i] || L.roads[i] || L.sketch[i] == WATER;
		const std::vector<int> clearance = stepsFrom(t, busy);
		for (const Ford &ford : L.fords)
		{
			const int fx = t.remainderX(ford.tile), fy = ford.tile / t.w;
			const double nx = -ford.along.y, ny = ford.along.x;
			for (const int bank : {-1, 1})
				for (int out = kQuarryOut; out <= kQuarryOut + 6; ++out)
				{
					const int c = t.at(fx + int(std::lround(bank * out * nx)),
									   fy + int(std::lround(bank * out * ny)));
					if (clearance[c] < 4)
						continue;
					for (int ddy = -1; ddy <= 1; ++ddy)
						for (int ddx = -1; ddx <= 1; ++ddx)
							L.outcrop[t.at(t.remainderX(c) + ddx, c / t.w + ddy)] = 1;
					L.outcropSeeds.push_back(c);
					break;
				}
		}
		context.telemetry.measure("glacis.fords.outcrops", int(L.outcropSeeds.size()));
	}
	return L;
}

// The one look of the Glacis (see the header): grey cut stone against woods. A cliffed scarp, ridge
// rock on the bastions, slate paving on the covered way, tracks and roads, scree on the glacis, clay
// on the wood garden's arc, boardwalk over the fords, outcrops at the ford quarries.
constexpr ClimateLook kGlacisLook = {"glacis", CLIFFS,       RIDGE_ROCK,   GRASS,        GRASS,
									 PALE_SAND, SLATE_ASHLAR, SLATE_ASHLAR, SLATE_ASHLAR, SLATE_ASHLAR,
									 BOARDWALK, CLAY,        DEEP_WATER,   SCREE,        LOAM,
									 OUTCROP,  GRASS};
constexpr double kSquare = 3.5; // the paved square round each swarm
constexpr int kVerge = 3;       // grass kept at the wall's foot for towers and quarry faces
constexpr int kQuarryFace = 12; // stone tiles in one of a courtyard's two quarry faces
constexpr int kFordFace = 8;    // stone tiles in a ford outcrop's face, at 100% stone

// THE GROUND, as the finished world must hold it: a pure function of the design, so validateWorld
// rebuilds it and compares every vertex. Revision 6 draws it from the terrain catalogue where
// earlier revisions stood stone on grass and drew every line in sand:
//  - the trace is a wall on vertices (wallVertices): ridge rock on the bastions, so the towers in
//    them shoot out over the glacis, and a cliffed scarp along the curtains; the outcrops at the
//    fords are ridge rock too;
//  - the glacis and its foot are scree (Rough): slow to cross under the bastions' towers, nothing
//    can be built on it and nothing grows there, so no crop ever reaches it;
//  - the covered way, causeways, tracks, garden lanes and roads are paved, the fords boardwalk;
//  - the wood garden's arc is barren ground, which holds the wheat and wood apart;
//  - a paved square round every swarm, kept off the verge at the wall's foot.
TerrainSketch sketchTerrain(const Layout &L)
{
	const Torus &t = L.t;
	const int n = t.size();
	TerrainSketch s = L.sketch;
	layBeaches(s, t);
	for (int i = 0; i < n; ++i)
	{
		switch (L.vkind[i])
		{
		case kGlacisVertex:
		case kFootVertex:
			s[i] = MUD;
			break;
		case kArcVertex:
			s[i] = DIRT;
			break;
		case kCausewayVertex:
		case kCoveredVertex:
		case kTrackVertex:
		case kLaneVertex:
			s[i] = TRAIL;
			break;
		default:
			if (L.roads[i])
				s[i] = TRAIL;
			break;
		}
	}
	std::vector<unsigned char> open(n, 0), ridgeTiles(n, 0), cliffTiles(n, 0);
	for (int i = 0; i < n; ++i)
	{
		open[i] = L.gate[i] || L.roads[i];
		ridgeTiles[i] = (L.wall[i] && L.ridge[i]) || L.outcrop[i];
		cliffTiles[i] = L.wall[i] && !L.ridge[i];
	}
	const std::vector<unsigned char> ridges = wallVertices(t, ridgeTiles, &open, &L.gate),
									 cliffs = wallVertices(t, cliffTiles, &open, &L.gate);
	for (int i = 0; i < n; ++i)
		if (s[i] != WATER && (ridges[i] || cliffs[i]))
			s[i] = ridges[i] ? RIDGE_ROCK : CLIFFS;
	const auto canGrow = [&](int i) { return s[i] == GRASS && !cornerOf(t, open, i); };
	thickenRidges(s, t, canGrow);
	thickenRidges(s, t, canGrow, nullptr, CLIFFS);
	std::vector<unsigned char> rock(n, 0);
	for (int i = 0; i < n; ++i)
		rock[i] = s[i] == CLIFFS || s[i] == RIDGE_ROCK;
	const std::vector<int> fromRock = stepsFrom(t, rock);
	for (int k = 0; k < int(L.homes.size()); ++k)
	{
		const ShapePoint p = turnStencilPoint(L.facings[k], L.stencil.swarm);
		paveCore(s, t, L.homes[k].x + p.x, L.homes[k].y + p.y, kSquare,
				 [&](int i)
				 {
					 return L.fortOf[i] == k && L.kind[i] == kCourt &&
							(fromRock[i] < 0 || fromRock[i] > kVerge);
				 });
	}
	std::vector<unsigned char> outcropNear(n, 0);
	for (int i = 0; i < n; ++i)
		outcropNear[i] = L.outcrop[i];
	const std::vector<int> fromOutcrop = stepsFrom(t, outcropNear);
	LookRoles roles;
	roles.path = [&](int i) { return L.ford[i] ? PathLook::Bridge : PathLook::Road; };
	roles.rockAccent = [&](int i) { return fromOutcrop[i] >= 0 && fromOutcrop[i] <= 2; };
	paintClimate(s, t, kGlacisLook, roles);
	return s;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "glacis layout";
	const GlacisOptions o(context.request);
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.telemetry.fallback("glacis.layout.failure", L.failure);
		context.detail = L.failure;
		return false;
	}
	GenerationMap &map = game.map;
	const Torus &t = L.t;
	const FortStencil &s = L.stencil;
	const int n = t.size(), teams = context.request.nbTeams;
	for (int k = 0; k < teams; ++k)
		game.addTeam();

	context.stage = "glacis terrain";
	const TerrainSketch terrain = sketchTerrain(L);
	writeVertices(map, terrain);

	context.stage = "glacis colonies";
	std::vector<int> courtOf(n, -1);
	for (int i = 0; i < n; ++i)
		if (L.kind[i] == kCourt)
			courtOf[i] = L.fortOf[i];
	if (!settleColonies(
			game, context, "glacis-starts",
			[&](int k) { return homeGrassMask(map, t, courtOf, k); },
			[&](int k)
			{
				const ShapePoint p = turnStencilPoint(L.facings[k], L.stencil.swarm);
				return MapGeneratorPoint(int(std::lround(L.homes[k].x + p.x)) - 2,
										 int(std::lround(L.homes[k].y + p.y)) - 2);
			}))
		return false;
	std::vector<unsigned char> reserved = swarmSurroundings(t, context);

	// Towers in the bastions that flank the gates, against the wall, scored by the ground they
	// cover outside it.
	context.stage = "glacis towers";
	{
		std::vector<int> owner(n, -1);
		std::vector<unsigned char> buildable(n, 0), target(n, 0);
		for (int i = 0; i < n; ++i)
		{
			const int x = t.remainderX(i), y = i / t.w;
			owner[i] = L.fortOf[i];
			const bool towerBastion = L.kind[i] == kPocket;
			buildable[i] = towerBastion && map.terrainPropertiesAt(x, y).buildable && !map.isResource(x, y) &&
						   map.getBuilding(x, y) == NOGBID && !reserved[i];
			target[i] = L.fortOf[i] >= 0 && L.kind[i] != kCourt && L.kind[i] != kPocket &&
						L.kind[i] != kGarden &&
						!L.wall[i] && map.terrainPropertiesAt(x, y).walkable;
		}
		TowerRequest request = startingTowerRequest(o.towerLevel, o.towerLevel > 0 ? 2 : 0,
													kTowerPads, kTowerSpacing);
		request.otherWeight = 0;
		request.ownWeight = 1;
		request.against = &L.wall;
		TowerPlan towers = chooseTowerSites(t, owner, buildable, target,
											swarmSurroundings(t, context, 0), teams, request);
		if (!settleStartingTowers(game, context, towers, o.towerLevel, o.towerLevel > 0, &L.gate))
			return false;
		const std::vector<unsigned char> pads = towerFootprints(t, towers);
		for (int i = 0; i < n; ++i)
			reserved[i] = reserved[i] || pads[i];
	}

	// The walls were the forts' quarry when they were stone: two quarry faces at the foot of each
	// courtyard's wall, as far from its gates and from each other as the courtyard allows, at every
	// stone setting. Every fort is a translation of the first, so the choice is made in the fort's
	// own frame and ties go to the same offset in every fort.
	context.stage = "glacis quarries";
	for (int k = 0; k < teams; ++k)
	{
		const int cx = int(std::lround(L.homes[k].x)), cy = int(std::lround(L.homes[k].y));
		const auto free = [&](int i)
		{
			return L.fortOf[i] == k && (L.kind[i] == kCourt || L.kind[i] == kPocket) && !reserved[i] &&
				   clearGround(map, t.remainderX(i), i / t.w);
		};
		std::vector<int> foot;
		std::vector<unsigned char> gates(n, 0);
		for (int i = 0; i < n; ++i)
		{
			gates[i] = L.gate[i] && L.fortOf[i] == k;
			if (!free(i))
				continue;
			bool walled = false;
			for (int dy = -1; dy <= 1 && !walled; ++dy)
				for (int dx = -1; dx <= 1 && !walled; ++dx)
				{
					const TerrainProperties &p =
						map.terrainPropertiesAt(t.x(t.remainderX(i) + dx), t.y(i / t.w + dy));
					walled = !p.walkable && !p.swimmable;
				}
			if (walled)
				foot.push_back(i);
		}
		const std::vector<int> fromGate = stepsFrom(t, gates);
		const auto offset = [&](int i)
		{ return std::pair{t.offsetY(cy, i / t.w), t.offsetX(cx, t.remainderX(i))}; };
		const auto better = [&](int a, int b, int va, int vb)
		{ return va != vb ? va > vb : offset(a) < offset(b); };
		int first = -1;
		for (int i : foot)
			if (first < 0 || better(i, first, fromGate[i], fromGate[first]))
				first = i;
		int second = -1;
		const auto spread = [&](int i)
		{
			return std::min(fromGate[i], t.chebyshev(t.remainderX(i), i / t.w, t.remainderX(first),
													 first / t.w));
		};
		for (int i : foot)
			if (first >= 0 && (second < 0 || better(i, second, spread(i), spread(second))))
				second = i;
		std::vector<KitSeed> seeds;
		for (const int seed : {first, second})
			if (seed >= 0)
				seeds.push_back({t.remainderX(seed), seed / t.w, 6});
		const int placed = plantQuarryFaces(map, t, seeds, kQuarryFace, free);
		context.telemetry.measure("glacis.court.quarry-tiles", placed, k);
		if (placed < kQuarryFace)
		{
			context.detail = "A fort has no room for its quarry; raise Fort size.";
			return false;
		}
	}

	context.stage = "glacis gardens";
	std::vector<unsigned char> topup(n, 0);
	for (int i = 0; i < n; ++i)
		topup[i] = L.gardenOf[i] >= 0;
	for (int k = 0; k < teams; ++k)
	{
		const int cx = int(std::lround(L.homes[k].x)), cy = int(std::lround(L.homes[k].y));
		for (int h = 0; h < (s.threeGardens ? 3 : 2); ++h)
		{
			const ShapePoint c = turnStencilPoint(L.facings[k], s.cisterns[h]);
			const bool wood = h == 1;
			const int wanted =
				wood ? std::max(kGardenWoodFloor,
								int(scaledCount(s.gardenTiles[h] * kGardenWoodPercent / 100, o.wood)))
					 : std::max(kGardenWheatFloor / 2,
								int(scaledCount(s.gardenTiles[h] * kGardenWheatPercent / 100, o.wheat)));
			const auto eligible = [&](int i)
			{
				return L.gardenOf[i] == k * 3 + h &&
					map.terrainSupportsResourceAtByIndex(t.remainderX(i), i / t.w, (wood ? WOOD : WHEAT)) && !reserved[i] &&
					   clearGround(map, t.remainderX(i), i / t.w);
			};
			int placed = 0;
			if (wood)
				placed = plantPatchNear(map, t, {cx + int(std::lround(c.x)), cy + int(std::lround(c.y)), 10},
										WOOD, std::min(wanted, s.gardenTiles[h]), eligible);
			else
			{
				// Wheat in a solid band from the garden line back, nearest the swarm: a patch grown
				// round the cistern left Numbi's scan of its food (estimateFood, one contiguous
				// rectangle from the nearest wheat) running into the cistern's water in two of the
				// four facings, and those forts' colonies stalled at 15 in a Numbi tournament
				// while the other two facings reached 60 (2026-09-16).
				const int sx = game.teamStart(k).x + 2, sy = game.teamStart(k).y + 2;
				std::vector<std::pair<int, int>> garden;
				for (int i = 0; i < n; ++i)
					if (eligible(i))
						garden.push_back({t.dist2(t.remainderX(i), i / t.w, sx, sy), i});
				std::stable_sort(garden.begin(), garden.end());
				for (const auto &[d, i] : garden)
					if (placed < std::min(wanted, s.gardenTiles[h]))
					{
						map.setResourceByIndex(t.remainderX(i), i / t.w, WHEAT, 1);
						++placed;
					}
			}
			context.telemetry.measure(wood ? "glacis.garden.wood-planted" : "glacis.garden.wheat-planted",
									  placed, k * 3 + h);
		}
	}

	// Moat-side farms use one noise pattern in the fort's own frame, so every
	// colony gets identical frontage. The covered way and gate causeways stay sand.
	context.stage = "glacis moat crops";
	const PeriodicNoise moatKinds(t.w, t.h, 8, context.stream("glacis-moat-kinds"));
	const PeriodicNoise moatCover(t.w, t.h, 5, context.stream("glacis-moat-cover"));
	std::vector<int> moatRank(n, 0);
	for (int k = 0; k < teams; ++k)
	{
		std::array<std::vector<int>, 2> candidates;
		const int cx = int(std::lround(L.homes[k].x)), cy = int(std::lround(L.homes[k].y));
		for (int dy = -s.extent; dy < s.extent; ++dy)
			for (int dx = -s.extent; dx < s.extent; ++dx)
			{
				if (s.kind[s.index(dx, dy)] != kMoatBankTile)
					continue;
				const auto [tx, ty] = turnStencilTile(L.facings[k], dx, dy);
				const int i = t.at(cx + tx, cy + ty);
				if (!map.isGrass(t.remainderX(i), i / t.w) ||
					!clearGround(map, t.remainderX(i), i / t.w) || reserved[i])
					continue;
				candidates[moatKinds.at(dx, dy) >= 0.5].push_back(i);
				moatRank[i] = int(65536 * moatCover.at(dx, dy));
			}
		for (int crop = 0; crop < 2; ++crop)
		{
			const int placed = plantCoverShare(map, t, candidates[crop], crop ? WOOD : WHEAT,
				int(scaledCount(kMoatCoverPercent, crop ? o.wood : o.wheat)),
				[&](int i) { return moatRank[i]; });
			context.telemetry.measure(crop ? "glacis.moat.wood-planted" : "glacis.moat.wheat-planted", placed, k);
		}
	}

	context.stage = "glacis country";
	const Fertility::Field fertility = cropGrowthField(terrain, t);
	const std::vector<int> woods = fractalNoise(t.w, t.h, 48, 3, context.stream("glacis-woods"));
	const PeriodicNoise fields(t.w, t.h, 12, context.stream("glacis-fields"));
	const auto country = [&](int i)
	{ return !L.zone[i] && !L.roads[i] && clearGround(map, t.remainderX(i), i / t.w); };
	std::vector<int> open;
	for (int i = 0; i < n; ++i)
		if (country(i))
			open.push_back(i);
	// Woods crowd up to the foot of every glacis, the ground its builders cleared, so the ring reads
	// against them; further out the noise alone decides.
	const std::vector<int> fromZone = stepsFrom(t, L.zone);
	const auto woodiness = [&](int i)
	{ return woods[i] + (fromZone[i] >= 0 ? std::max(0, 10 - fromZone[i]) * 3000 : 0); };
	std::stable_sort(open.begin(), open.end(),
					 [&](int a, int b) { return woodiness(a) > woodiness(b); });
	const int forest =
		std::min(int(open.size()), int(scaledCount(int(open.size()) * kForestPercent / 100, o.wood)));
	for (int j = 0; j < forest; ++j)
		map.setResourceByIndex(t.remainderX(open[j]), open[j] / t.w, WOOD, 1);
	context.telemetry.measure("glacis.country.forest-tiles", forest);
	// The contested fords' prizes, before the fields take the banks.
	for (size_t f = 0; f < L.fords.size(); ++f)
	{
		const Ford &ford = L.fords[f];
		const int fx = t.remainderX(ford.tile), fy = ford.tile / t.w;
		const double nx = -ford.along.y, ny = ford.along.x;
		for (const int bank : {-1, 1})
		{
			for (int fruit = 0; fruit < 3; ++fruit)
			{
				const double along = (fruit - 1) * kGroveSpacing;
				const int seed = seedNear(
					t, fx + int(std::lround(bank * kPrizeOut * nx + along * ford.along.x)),
					fy + int(std::lround(bank * kPrizeOut * ny + along * ford.along.y)), 3,
					[&](int i) { return country(i); });
				if (seed >= 0)
					growPatch(map, t, seed, CHERRY + fruit, int(scaledCount(kGroveTiles, o.fruit)),
							  [&](int i) { return country(i); });
			}
		}
	}
	// Each ford's outcrops hold its quarries: a face at the foot of every one.
	{
		int fordStone = 0;
		const int face = int(scaledCount(kFordFace, o.stone));
		for (const int seed : L.outcropSeeds)
			if (face > 0)
				fordStone += plantQuarryFaces(map, t, {KitSeed{t.remainderX(seed), seed / t.w, 4}}, face,
											  [&](int i) { return country(i); });
		context.telemetry.measure("glacis.fords.quarry-tiles", fordStone);
	}
	// Extra compact patches on the actual stream banks, after the ford prizes.
	// Moats and country ponds are deliberately excluded from this mask.
	const auto riverDistance = stepsFrom(t, L.river);
	const PeriodicNoise riverKinds(t.w, t.h, 10, context.stream("glacis-river-kinds"));
	const PeriodicNoise riverCover(t.w, t.h, 5, context.stream("glacis-river-cover"));
	std::array<std::vector<int>, 2> riverCandidates;
	for (int i = 0; i < n; ++i)
		if (riverDistance[i] > 0 && riverDistance[i] <= kRiverBankReach && country(i) &&
			fertility.values()[i] > 0)
			riverCandidates[riverKinds.at(t.remainderX(i), i / t.w) >= 0.5].push_back(i);
	for (int crop = 0; crop < 2; ++crop)
	{
		const int placed = plantCoverShare(map, t, riverCandidates[crop], crop ? WOOD : WHEAT,
			int(scaledCount(kRiverCoverPercent, crop ? o.wood : o.wheat)),
			[&](int i) { return int(65536 * riverCover.at(t.remainderX(i), i / t.w)); });
		context.telemetry.measure(crop ? "glacis.rivers.wood-planted" : "glacis.rivers.wheat-planted", placed);
	}
	furnishGround(
		map, t, context, fertility, country, [&](int i) { return fields.at(t.remainderX(i), i / t.w); },
		[&](int i) { return fields.at(t.remainderX(i) + 7919, i / t.w + 104729); },
		[&](int area)
		{
			return GroundAmounts{int(scaledCount(area / kFieldTilesPer, o.wheat)), 0,
								 int(scaledCount(area / kOutcropTilesPer, o.stone)),
								 int(scaledCount(area / kGroveTilesPer, o.fruit))};
		},
		"glacis-outcrops", "glacis-groves");
	seedAlgae(map, context, t, "glacis-algae", o.algae, AlgaeBand::anyWater(95));

	secureStartingCrops(game, context, t, 24, 32, 0, &L.wall, &topup);
	reopenCrampedStarts(game, context, {o.wheat, o.wood, o.stone, o.algae, o.fruit}, 24, 32, 0,
						&L.wall);
	context.stage = "glacis routes";
	openColonyRoutes(map, context, t, StepCosts{1, 3, -1, -1, -1}, 0, &L.wall);
	return true;
}

// Every pure-grass tile a crop on `from` could ever spread to, eight-connected, never onto stone.
std::vector<int> grassReach(const GenerationMap &map, const Torus &t,
							const std::vector<unsigned char> &from)
{
	const int n = t.size();
	std::vector<unsigned char> open(n, 0);
	for (int i = 0; i < n; ++i)
	{
		const int x = t.remainderX(i), y = i / t.w;
		open[i] = (map.canResourcesGrow(x, y) && (map.terrainSupportsResourceAtByIndex(x, y, WHEAT) ||
			map.terrainSupportsResourceAtByIndex(x, y, WOOD))) &&
				  !permanentResourceBarrier(map, i);
	}
	std::vector<unsigned char> source(n, 0);
	for (int i = 0; i < n; ++i)
		source[i] = from[i] && open[i];
	return stepsFrom(t, source, open);
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	const GlacisOptions o(context.request);
	const GenerationMap &map = game.map;
	const Torus &t = L.t;
	const int n = t.size(), teams = context.request.nbTeams;
	if (const std::string mismatch = designMismatch(L, map, "glacis"); !mismatch.empty())
		return mismatch;
	const auto where = [&](int i)
	{ return "(" + std::to_string(t.remainderX(i)) + ", " + std::to_string(i / t.w) + ")"; };
	// Every wall, glacis, lane and road stands as designed, vertex for vertex.
	const TerrainSketch designed = sketchTerrain(L);
	for (int i = 0; i < n; ++i)
		if (map.vertexTerrainAt(t.remainderX(i), i / t.w) != designed[i])
			return "The ground at " + where(i) + " is not as designed.";
	// With its gates shut, nothing walks or swims into or out of a fort.
	for (int k = 0; k < teams; ++k)
	{
		const auto inFort = [&](int i)
		{
			return L.fortOf[i] == k && (L.kind[i] == kCourt || L.kind[i] == kPocket ||
										L.kind[i] == kGarden || L.wall[i] || L.gate[i]);
		};
		std::vector<int> inside;
		for (int i = 0; i < n; ++i)
			if (inFort(i) && !L.wall[i] && !L.gate[i])
				inside.push_back(i);
		if (const int leak = leakWithShut(map, t, inside, L.gate, true, inFort); leak >= 0)
			return "A fort can be entered other than by its gates, at " + where(leak) + ".";
	}
	// The glacis stays bare: nothing planted on it, and none of it holds a crop.
	const std::vector<int> fromGlacis = grassReach(map, t, L.glacis);
	for (int i = 0; i < n; ++i)
	{
		if (L.glacis[i] && map.isResource(t.remainderX(i), i / t.w))
			return "Something was planted on a glacis.";
		if (fromGlacis[i] >= 0)
			return "A glacis holds ground a crop could grow on, at " + where(i) + ".";
	}
	// The gardens keep their crops off the town.
	{
		std::vector<unsigned char> gardens(n, 0);
		for (int i = 0; i < n; ++i)
			gardens[i] = L.gardenOf[i] >= 0;
		const std::vector<int> reach = grassReach(map, t, gardens);
		for (int i = 0; i < n; ++i)
			if (reach[i] >= 0 && !gardens[i])
				return "A fort's gardens are open to its courtyard.";
	}
	// Moat-bank grass is physically contained by the moat, sand-covered way and causeways.
	std::vector<unsigned char> moatBanks(n, 0);
	std::vector<std::array<int, 2>> moatCrops(teams);
	std::vector<int> moatRoom(teams, 0);
	for (int i = 0; i < n; ++i)
		if (L.kind[i] == kMoatBankTile && map.isGrass(t.remainderX(i), i / t.w))
		{
			moatBanks[i] = 1;
			const int owner = L.fortOf[i];
			++moatRoom[owner];
			const int type = map.getResource(t.remainderX(i), i / t.w).type;
			if (type == WHEAT || type == WOOD)
				++moatCrops[owner][type == WOOD];
		}
	const auto fromMoat = grassReach(map, t, moatBanks);
	for (int i = 0; i < n; ++i)
		if (fromMoat[i] >= 0 && !moatBanks[i])
			return "A moat bank is open to grass outside its sand boundary.";
	for (int k = 0; k < teams; ++k)
		if (moatRoom[k] && ((o.wheat > 0 && !moatCrops[k][0]) || (o.wood > 0 && !moatCrops[k][1])))
			return "A moat bank has lost its wheat or wood.";
	int fewest = INT_MAX, most = 0;
	for (int k = 0; k < teams; ++k)
	{
		int towers = 0;
		for (const GenerationBuilding &b : game.teamBuildings(k))
			if (b.type.shootingRange && !b.type.isBuildingSite)
				++towers;
		fewest = std::min(fewest, towers);
		most = std::max(most, towers);
	}
	if (teams > 0 && (fewest != most || (o.towerLevel > 0 && fewest < 1)))
		return "The colonies do not start with the same towers.";
	if (const ColonyWalk walk = walkFromFirstColony(map, teams, "the country", "over the fords");
		!walk.error.empty())
		return walk.error;
	return startingAccessFailure(map, teams, {{MaterialId::Food, 24, "food"}, {MaterialId::Wood, 32, "wood"}}, 16, 24);
}
} // namespace

GlacisOptions::GlacisOptions(const GenerationRequest &r)
	: fortSize(r.option("fort-size")), bastions(r.option("bastions")),
	  glacisWidth(r.option("glacis-width")), gates(r.option("gates")),
	  towerLevel(r.option("starting-towers")), wheat(r.option("wheat-amount")),
	  wood(r.option("wood-amount")), stone(r.option("stone-amount")),
	  algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}

GeneratorDefinition glacisDefinition()
{
	return {
		"glacis",
		39,
		"The Glacis",
		// Revision 6: the terrain catalogue - a cliffed scarp and ridge-rock bastions, a scree glacis,
		// slate paving, clay arcs, ford outcrops and quarry faces where the walls were stone.
		// Revision 7: every starting tower opens with full bullets and a full stone reserve.
		8, // 8: about 25 algae tiles a colony
		false,
		// Fort size is the bastion tip radius: 28 holds a small town and three gardens; 20 is
		// the least with a courtyard. Bastions Mixed deals four, five or six per map. A glacis of
		// 10 reads as a cleared ring against the country; under 6 it does not. Starting towers
		// off by default.
		{GeneratorControl{"fort-size", "Fort size", 20, 36, 2, 30, ControlGroup::Layout}
			 .withSearchRange(28, 36),
		 GeneratorControl::choice("bastions", "Bastions",
								  {"Mixed", "Four-pointed", "Five-pointed", "Six-pointed"}, 0)
			 .withSearchValues({0, 1, 2, 3}),
		 GeneratorControl{"glacis-width", "Glacis width", 6, 14, 2, 10, ControlGroup::Layout}
			 .withSearchRange(8, 12),
		 GeneratorControl{"gates", "Gates", 1, 4, 1, 4, ControlGroup::Layout}.withSearchRange(2, 4),
		 GeneratorControl{"starting-towers", "Starting tower level", 0, 3, 1, 0,
						  ControlGroup::Layout}
			 .withSearchRange(0, 1),
		 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
		 GeneratorControl::percentage("wood-amount", "Wood amount"),
		 GeneratorControl::percentage("stone-amount", "Stone amount"),
		 GeneratorControl::percentage("algae-amount", "Algae amount"),
		 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
		generate,
		true,
		designFailure<design>,
		validateWorld,
		{"terrain:arena", "style:siege", "style:fortified", "water:moderate", "land:connected",
		 "access:chokepoints", "homes:walled", "center:none", "fruit:contested", "vegetation:lush",
		 "economy:rich-wood", "layout:grid", "feature:river", "feature:moats", "feature:fords",
		 "feature:forest", "feature:orchard", "feature:stone-walls", "feature:roads",
		 "feature:causeways", "fairness:stamped-lattice"}};
}
