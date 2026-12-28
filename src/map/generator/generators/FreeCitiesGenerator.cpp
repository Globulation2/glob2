// SPDX-License-Identifier: GPL-3.0-or-later
#include "FreeCitiesGenerator.h"
#include "GenerationContext.h"
#include "GenerationWorld.h"
#include "Growth.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Room.h"
#include "Topology.h"
#include "Walls.h"
#include <algorithm>
#include <array>
#include <cmath>

using namespace MapGeneration;

// The keep holds a dry ration. Renewable fields and all the room to grow are
// beyond the gates, with a broad approach to every side of every town.
namespace
{
struct Point
{
	int x, y;
};
struct Gate
{
	Point at, normal;
	int index(const Torus &t, int along, int across) const
	{
		return t.at(at.x + along * normal.x - across * normal.y,
					at.y + along * normal.y + across * normal.x);
	}
};
struct Deposit
{
	int tile, type;
	int stock = 0;
};
struct Layout
{
	Torus t;
	TerrainSketch terrain;
	std::vector<Point> towns;
	std::vector<Gate> gates;
	std::vector<Deposit> deposits;
	std::vector<unsigned char> inside, shut;
	int reach = 0;
	bool market = false;
	std::string failure;
	explicit Layout(const GenerationRequest &r)
		: t(1 << r.wDec, 1 << r.hDec), terrain(t.size(), GRASS), inside(t.size()), shut(t.size())
	{
	}
};

std::string validateRequest(const GenerationRequest &r)
{
	if (r.wDec < 7 || r.hDec < 7 || r.wDec > 9 || r.hDec > 9 || r.nbTeams < 2 ||
		r.nbTeams > TEAM_MAX_COUNT || (std::min(r.wDec, r.hDec) == 7 && r.nbTeams > 4))
		return "Too many colonies for this map; use a bigger map or fewer colonies.";
	return denseColonySizeFailure(r);
}

// Pick the roomiest rectangular subdivision. The boundaries cross at the
// centre of the map so the market is never a player's private backyard.
std::vector<Point> sites(const Torus &t, int teams, GenerationContext &c, int &reach)
{
	int cols = 1, rows = 1, best = 0;
	for (int x = 1; x <= teams; ++x)
	{
		int y = (teams + x - 1) / x;
		int span = std::min(t.w / x, t.h / y);
		if (span > best || (span == best && c.bounded("free-cities.axis", 2)))
		{
			best = span;
			cols = x;
			rows = y;
		}
	}
	std::vector<Point> out;
	for (int y = 0; y < rows; ++y)
		for (int x = 0; x < cols; ++x)
			out.push_back({t.x(t.w / 2 + (2 * x + 1) * t.w / (2 * cols)),
						   t.y(t.h / 2 + (2 * y + 1) * t.h / (2 * rows))});
	dealStarts(c, out, "free-cities.seats");
	out.resize(teams);
	// Spare room in each cell allows off-axis approaches without moving the first
	// fields closer to a rival than to their owner.
	const int jitter = std::min(15, (best - 64) / 4);
	reach = std::min(47, best / 2 - jitter - 1);
	// Slide whole rows or columns along the torus. Towns in a row keep
	// their spacing. Different rows are separated on the other axis.
	const bool horizontal = c.bounded("free-cities.stagger", 2);
	const int span = horizontal ? t.w / cols : t.h / rows;
	const int across = horizontal ? t.h / rows : t.w / cols;
	// Some seeds trade independent jitter for a much deeper stagger.
	// Keep at least one axis clear of the central landmark and its banks.
	const int crossJitter = across >= 128 && c.bounded("free-cities.offset-rows", 2) ? 0 : jitter;
	const int margin = best >= 96 ? 41 : 31;
	// Rows just 64 tiles apart need aligned gaps between opposing fields.
	const int limit = across == 64 ? 1
					  : across / 2 - crossJitter >= 64 ? span / 3
													  : std::max(0, span / 2 - jitter - margin);
	std::vector<int> shifts(horizontal ? t.h : t.w);
	auto offset = [&](int range) { return int(c.bounded("free-cities.offset-town", 2 * range + 1)) - range; };
	for (auto &p : out)
	{
		int &shift = shifts[horizontal ? p.y : p.x];
		if (!shift && limit)
			shift = (1 + int(c.bounded("free-cities.shear", limit))) *
					(c.bounded("free-cities.sign", 2) ? 1 : -1);
		p.x = t.x(p.x + (horizontal ? shift + offset(jitter) : offset(crossJitter)));
		p.y = t.y(p.y + (horizontal ? offset(crossJitter) : shift + offset(jitter)));
	}
	return out;
}

constexpr Point directions[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
void town(Layout &L, Point p, const FreeCitiesOptions &o, int count, int facing, int cut, int shift, Point empty)
{
	const auto &t = L.t;
	const int r = o.radius;
	auto at = [&](int x, int y) { return t.at(p.x + x, p.y + y); };
	// A chamfered wall three vertices deep. The courtyard is divided into
	// individual lots by strips of walkable, unbuildable cobble rubble.
	for (int y = -r; y <= r; ++y)
		for (int x = -r; x <= r; ++x)
		{
			int a = std::abs(x), b = std::abs(y), d = std::max(a, b);
			// Alternate a square shoulder with a sloping one on paired corners.
			const int bevel = (x * y < 0 && (facing & 1)) ? 1 : cut;
			if (x < r && y < r)
				L.inside[at(x, y)] = 1;
			if (a + b > 2 * r - bevel)
				continue;
			if (d >= r - 2 || a + b > 2 * r - bevel - 5)
				L.terrain[at(x, y)] = BOULDERS;
			else if (d <= 3)
				L.terrain[at(x, y)] = TRAIL;
			else
				L.terrain[at(x, y)] = SCREE;
		}
	// Leave one corner free for the first inn, even in a small town. The medium
	// town adds two empty lots, the largest adds four.
	int step = r - 7;
	for (int sy : {-1, 1})
		for (int sx : {-1, 1})
		{
			for (int y = step - 3; y <= step + 3; ++y)
				for (int x = step - 3; x <= step + 3; ++x)
					L.terrain[at(sx * x, sy * y)] = GRASS;
			if (sx == empty.x && sy == empty.y)
				continue;
			for (int y = step - 3; y < step + 3; ++y)
				for (int x = step - 3; x < step + 3; ++x)
					L.deposits.push_back(
						{at(sx > 0 ? x : -x - 1, sy > 0 ? y : -y - 1), sx == -empty.x && sy == -empty.y ? WOOD : WHEAT});
		}
	for (int side = 0; side < 4; ++side)
	{
		Point n = directions[side];
		if (r == 17 || (r == 15 && (side + facing) % 2 == 0))
		{
			for (int a = step - 2; a <= step + 2; ++a)
				for (int b = -2; b <= 2; ++b)
					L.terrain[at(a * n.x - b * n.y, a * n.y + b * n.x)] = TRAIL;
		}
		const bool pair = side == facing ? count >= 5 : count == 6 && side == (facing + 2) % 4;
		for (int door = 0; door < (pair ? 2 : 1); ++door)
		{
			const int offset = pair ? (door ? 5 : -5) : shift;
			const int start = offset - o.width / 2;
			// Coordinates here name vertices. A gap of width+1 vertices exposes
			// exactly width tiles. Reverse-facing edges start one tile earlier.
			Gate g{{p.x + r * n.x - start * n.y, p.y + r * n.y + start * n.x}, n};
			for (int a = -3; a <= 2; ++a)
				for (int b = 0; b <= o.width; ++b)
					L.terrain[g.index(t, a, b)] = a == -1 ? SAND : TRAIL;
			g.at.x -= n.x < 0 || n.y > 0;
			g.at.y -= n.y < 0 || n.x < 0;
			for (int a = -3; a <= 0; ++a)
				for (int b = 0; b < o.width; ++b)
					L.shut[g.index(t, a, b)] = 1;
			L.gates.push_back(g);
		}
	}
}

// The outer gardens leave the middle of each face and the lanes between
// neighbouring districts clear. Even the closest pair of centres is 64 apart.
// Wind a watercourse or a fertile hollow along one bank. Fit the
// feature to the available land. On compact maps the stream contracts
// to a spring, with the extra moisture supplied by loam.
void farm(Layout &L, Point p, Point n, const FreeCitiesOptions &o, int kind,
		  const PeriodicNoise &noise, GenerationContext &c)
{
	const bool food = kind % 2 == 0;
	const bool spring = kind < 2;
	const int end = L.reach;
	const int side = 11 + c.bounded("free-cities.bank", 8);
	const int mid = 28 + (end - 28) / 2;
	const int turn = int(c.bounded("free-cities.turn", 5)) - 2;
	auto at = [&](int a, int b)
	{ return L.t.at(p.x + a * n.x - b * n.y, p.y + a * n.y + b * n.x); };
	const double scale = spring ? o.pondSize / 100.0 : 1.;
	const double length = (9 + c.bounded("free-cities.length", 6)) * scale;
	const double width = (end - 28) * (.20 + .035 * c.bounded("free-cities.width", 5)) + 1;
	for (int b = end < 40 ? 6 : -6; b <= (end < 40 ? 23 : 24); ++b)
		for (int a = 28; a <= end; ++a)
		{
			int i = at(a, b);
			// A curving spine, pinched at one end, with smaller inlets.
			double v = double(b - side) / length;
			double spine = mid + (end - 28) * (.18 * std::sin(v * 4 + turn) + v * .12 * turn);
			double u = (a - spine) / (width * scale);
			double edge = noise.at(i % L.t.w, i / L.t.w) - .5;
			double f = u * u + v * v + .35 * u * v + 1.48 * edge;
			if (f < .98)
				L.terrain[i] = spring ? WATER : LOAM;
			else if (f < 1.53 && (b < side || !spring))
				L.terrain[i] = LOAM;
		}
	// A broad planting can consume an entire narrow hollow. Retain a
	// fertile strip between the two ends of the crop on crowded maps.
	const bool narrow = !spring && end < 40;
	if (narrow)
		for (int b = 11; b <= 15; ++b)
			for (int a = 28; a <= end; ++a)
				L.terrain[at(a, b)] = LOAM;

	// The inner bank faces the gate. Prefer the nearest lobes of the field,
	// leaving the threshold and a full circuit of the walls clear.
	std::vector<std::pair<int, int>> order;
	for (int b = end < 40 ? 6 : 3; b <= (end < 40 ? 23 : 25); ++b)
		for (int a = 27; a < end; ++a)
		{
			if (narrow && b >= 10 && b <= 15)
				continue;
			int i = at(a + (n.x < 0 || n.y < 0), b + (n.y > 0 || n.x < 0));
			int x = i % L.t.w, y = i / L.t.w;
			bool shore = false;
			for (int dy = -1; dy <= 2; ++dy)
				for (int dx = -1; dx <= 2; ++dx)
					if (L.terrain[L.t.at(x + dx, y + dy)] == WATER)
						shore = true;
			if (shore)
				continue;
			int da = a - 29, db = b - side + 4;
			int cost = da * da + db * db + int(110 * noise.at(x + 17, y - 9));
			order.emplace_back(cost, i);
		}
	// On a narrow bank the pond may take the entire near field. Use
	// the opposite shoulder, keeping the nine-wide lane and the small
	// orchard/stone patch free. The same stock fits on fewer tiles.
	const int wanted = 18 + scaledCount(30, food ? o.wheat : o.wood);
	if (int(order.size()) < wanted)
		for (int b = -23; b <= (end < 40 ? -6 : -10); ++b)
			for (int a = 27; a < end; ++a)
			{
				if (b >= -18 && b <= -12)
					continue;
				int i = at(a + (n.x < 0 || n.y < 0), b + (n.y > 0 || n.x < 0));
				int x = i % L.t.w, y = i / L.t.w;
				order.emplace_back(10000 + b * b + int(110 * noise.at(x, y)), i);
			}
	std::sort(order.begin(), order.end());
	const int count = std::min(wanted, int(order.size()));
	// Match the mean stock of a normal deposit (one to four units).
	const int stock = wanted * 5 / 2;
	for (int j = 0; j < count; ++j)
	{
		int i = order[j].second;
		// Keep crop tiles on a single terrain group including their four
		// vertices. The fertile bank waters them from alongside.
		for (int y = 0; y <= 1; ++y)
			for (int x = 0; x <= 1; ++x)
				L.terrain[L.t.at(i % L.t.w + x, i / L.t.w + y)] = GRASS;
		L.deposits.push_back({i, food ? WHEAT : WOOD, stock / count + (j < stock % count)});
	}
	int size = scaledCount(food ? 8 : 6, food ? o.stone : o.fruit);
	int fruit = CHERRY + c.bounded("free-cities.orchard", 3);
	for (int j = 0; j < size; ++j)
		L.deposits.push_back({at(28 + j % 3, -12 - j / 3), food ? STONE : fruit});
}

void countryside(Layout &L, const FreeCitiesOptions &o, GenerationContext &c)
{
	const auto &t = L.t;
	const int landmark = o.landmark ? o.landmark : 1 + c.bounded("free-cities.green", 3);
	const bool market = landmark == 1;
	c.telemetry.measure("free-cities.landmark", landmark);
	L.market = market;
	c.telemetry.measure("free-cities.market", market);
	// Keep remote patches apart by a full walking lane. Reserving the
	// bounding boxes also leaves room to flank a ruin on either side.
	std::vector<unsigned char> taken(t.size());
	auto reserve = [&](Point p, int radius)
	{
		for (int y = -radius; y <= radius; ++y)
			for (int x = -radius; x <= radius; ++x)
				taken[t.at(p.x + x, p.y + y)] = 1;
	};
	for (Point p : L.towns)
		reserve(p, L.reach + 13);
	Point centre{t.w / 2, t.h / 2};
	reserve(centre, 24);
	// A full village reaches 15 vertices from the centre. Allow a
	// transition tile before the nearest farm (up to 25 across).
	const bool compact = std::any_of(L.towns.begin(), L.towns.end(), [&](Point p)
	{
		int x = std::abs(t.offsetX(p.x, centre.x)), y = std::abs(t.offsetY(p.y, centre.y));
		return std::max(x, y) < L.reach + 17 && std::min(x, y) <= 41;
	});
	const int spread = compact ? 3 : 7;
	const int plaza = compact ? 1 : 4;
	if (market)
	{
		for (int y = -plaza; y <= plaza; ++y)
			for (int x = -plaza; x <= plaza; ++x)
				if (std::abs(x) + std::abs(y) <= plaza + 1)
					L.terrain[t.at(centre.x + x, centre.y + y)] = TRAIL;
		for (int k = 0; k < 3; ++k)
		{
			auto n = directions[k];
			for (int i = 0; i < scaledCount(6, o.fruit); ++i)
			{
				int a = spread + i % 3 - 1, b = i / 3 - 2;
				L.deposits.push_back({t.at(centre.x + a * n.x - b * n.y - (n.x < 0),
										   centre.y + a * n.y + b * n.x - (n.y < 0)),
									  CHERRY + k});
			}
		}
	}
	else if (landmark == 3)
	{
		// Abandoned village. Short paved lanes, offset foundations and
		// crumbling corners leave crossings through the middle.
		const int radius = compact ? 4 : 15;
		for (int y = -radius; y <= radius; ++y)
			for (int x = -radius; x <= radius; ++x)
				if (std::abs(x) <= 1 || std::abs(y) <= 1)
					L.terrain[t.at(centre.x + x, centre.y + y)] = TRAIL;
		for (int sx : {-1, 1})
			for (int sy : {-1, 1})
			{
				int edge = compact ? 4 : 9 + c.bounded("free-cities.houses", 6);
				for (int y = compact ? 3 : 5; y <= edge; ++y)
					for (int x = compact ? 3 : 5; x <= edge; ++x)
						L.terrain[t.at(centre.x + sx * x, centre.y + sy * y)] =
							(x >= edge - 1 || y >= edge - 1) && sx != sy ? BOULDERS : TRAIL;
			}
	}
	else
	{
		// A broken corner and its old paved floor fit even on the busiest plain.
		const int wing = compact ? 4 : 13;
		for (int y = -wing; y < wing; ++y)
			for (int x = -wing; x < wing; ++x)
			{
				if ((x <= -wing + 2 && y < wing - 2 && (compact || std::abs(y) > 2)) ||
					(y <= -wing + 2 && x < wing - 1 && (compact || x < -3 || x > 3)) ||
					(!compact && y >= wing - 3 && x > wing / 2))
					L.terrain[t.at(centre.x + x, centre.y + y)] = BOULDERS;
				else if (x >= 0 && y >= 0 && x + y <= wing && (x <= 2 || y <= 2))
					L.terrain[t.at(centre.x + x, centre.y + y)] = TRAIL;
			}
	}
	PeriodicNoise detail(t.w, t.h, 3, c.stream("free-cities.fringe"));
	PeriodicNoise canopy(t.w, t.h, 8, c.stream("free-cities.canopy"));
	int placed = 0;
	for (int j = 0; j < t.size() / 16; ++j)
	{
		generationCheckpoint();
		Point p{int(c.bounded("free-cities.places", t.w)),
				int(c.bounded("free-cities.places", t.h))};
		if (taken[t.at(p.x, p.y)])
			continue;
		reserve(p, 26);
		int kind = placed++ % 10;
		int type = kind < 4    ? WOOD
				   : kind < 7  ? WHEAT
				   : kind == 7 ? STONE
							   : CHERRY + int(c.bounded("free-cities.fruit", 3));
		int amount = type == WHEAT   ? o.wheat
					 : type == WOOD  ? o.wood
					 : type == STONE ? o.stone
									 : o.fruit;
		bool ruin = kind == 9 && !market;
		bool village = ruin && c.bounded("free-cities.village", 2);
		int lean = int(c.bounded("free-cities.lean", 7)) - 3;
		int rx = 7 + c.bounded("free-cities.grove", 6);
		int ry = 6 + c.bounded("free-cities.grove", 7);
		for (int y = -11; y <= 11; ++y)
			for (int x = -11; x <= 11; ++x)
			{
				int i = t.at(p.x + x, p.y + y);
				if (ruin && ((x <= -3 && x >= -5 && y >= -6 && y <= 3) ||
							 (y >= 1 && y <= 3 && x >= -3 && x <= 2)))
					L.terrain[i] = village ? TRAIL : BOULDERS;
				else if (ruin && x < 2)
					continue;
				else
				{
					double u = double(x + lean * y / 4) / rx, v = double(y) / ry;
					double shape = u * u + v * v;
					double edge = detail.at(p.x + x, p.y + y) - .5;
					double crown = canopy.at(p.x + x, p.y + y) - .5;
					if ((type == WHEAT || type == WOOD) && shape + edge + 2 * crown < .36)
						L.terrain[i] = LOAM;
					if (amount > 0 && shape + 1.65 * edge + 1.4 * crown <
										  amount * (type == STONE                   ? .001
													: type == WOOD || type == WHEAT ? .008
																					: .0015))
						L.deposits.push_back({i, type});
				}
			}
	}
	c.telemetry.measure("free-cities.remote-patches", placed);
}

Layout design(const GenerationRequest &r, GenerationContext &c)
{
	Layout L(r);
	const FreeCitiesOptions o(r);
	L.towns = sites(L.t, r.nbTeams, c, L.reach);
	int count = o.gates ? o.gates : 4 + c.bounded("free-cities.gates", 3);
	int facing = c.bounded("free-cities.facing", 4);
	int cut = 1 + c.bounded("free-cities.outline", o.radius == 13 ? 3 : 5);
	int shift = int(c.bounded("free-cities.offset", 5)) - 2;
	c.telemetry.measure("free-cities.gates", count);
	c.telemetry.measure("free-cities.chamfer", cut);
	c.telemetry.measure("free-cities.facing", facing);
	PeriodicNoise banks(L.t.w, L.t.h, 5, c.stream("free-cities.banks"));
	const Point empty{c.bounded("free-cities.kit", 2) ? 1 : -1,
					  c.bounded("free-cities.kit", 2) ? 1 : -1};
	for (auto p : L.towns)
	{
		town(L, p, o, count, facing, cut, shift, empty);
		int angle = c.bounded("free-cities.water-side", 4);
		for (int k = 0; k < 4; ++k)
			farm(L, p, directions[(angle + k) % 4], o, k, banks, c);
	}
	countryside(L, o, c);
	layBeaches(L.terrain, L.t);
	return L;
}

bool generate(GenerationWorld &game, GenerationContext &c)
{
	c.stage = "free-cities layout";
	const Layout L = design(c.request, c);
	auto &map = game.map;
	const auto &t = L.t;
	writeVertices(map, L.terrain);
	for (int k = 0; k < c.request.nbTeams; ++k)
		game.addTeam();
	if (!settleColonies(
			game, c, "free-cities.starts",
			[&](int k)
			{
				auto p = L.towns[k];
				std::vector<unsigned char> mask(t.size());
				for (int y = -3; y < 3; ++y)
					for (int x = -3; x < 3; ++x)
						mask[t.at(p.x + x, p.y + y)] = 1;
				return mask;
			},
			[&](int k)
			{
				Point p = L.towns[k];
				return MapGeneratorPoint(t.x(p.x - 2), t.y(p.y - 2));
			}))
		return false;

	c.stage = "free-cities fields";
	int planted = 0;
	for (auto [i, type, stock] : L.deposits)
	{
		int x = t.remainderX(i), y = i / t.w;
		if (!map.isResourceAllowed(x, y, type) || map.isResource(x, y))
			continue;
		map.setResourceByIndex(x, y, type, 1);
		if (L.inside[i] && (type == WHEAT || type == WOOD))
			map.setResourceAmount(i, 5);
		else if (stock)
			map.setResourceAmount(i, stock);
		++planted;
	}
	c.telemetry.measure("free-cities.requested", L.deposits.size());
	c.telemetry.measure("free-cities.planted", planted);
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &c)
{
	GenerationContext replay(c.request);
	const Layout L = design(c.request, replay);
	const auto &t = L.t;
	const auto &map = game.map;
	const FreeCitiesOptions o(c.request);
	if (auto error = designMismatch(L, map, "free cities"); !error.empty())
		return error;
	auto walk = walkableTiles(map);
	auto plain = walk;
	const auto fertility = cropGrowthField(L.terrain, t);
	int ration = 0, timber = 0;
	for (int i = 0; i < t.size(); ++i)
	{
		generationCheckpoint();
		int x = t.remainderX(i), y = i / t.w;
		if (map.vertexTerrainAt(x, y) != L.terrain[i])
			return "Town terrain changed.";
		if (!L.inside[i])
			continue;
		if (map.getResource(x, y).type == WOOD)
			++timber;
		plain[i] = 0;
		if (map.getResource(x, y).type == WHEAT)
		{
			if (fertility.values()[i])
				return "The keep can grow wheat.";
			++ration;
		}
	}
	if (ration != 72 * c.request.nbTeams || timber != 36 * c.request.nbTeams)
		return "Incomplete opening ration.";
	for (auto [i, type, stock] : L.deposits)
		if (stock && (map.getResource(i).type != type || map.getResource(i).amount != stock))
			return "An outer field lost its stock.";
	if (L.market)
	{
		int fruit = 0;
		for (int y = -9; y <= 9; ++y)
			for (int x = -9; x <= 9; ++x)
			{
				int type = map.getResource(t.w / 2 + x, t.h / 2 + y).type;
				fruit += type >= CHERRY && type < CHERRY + 3;
			}
		if (fruit < 3 * scaledCount(6, o.fruit))
			return "The market lost its fruit.";
	}
	// A nine-wide square can slide around every town without using its
	// courtyard as a shortcut. Also check both directions around the torus.
	auto wide = erode(t, plain, 4);
	auto regions = connectedRegions(wide, t.w, t.h, true);
	int main = -1;
	for (auto g : L.gates)
	{
		for (int u = -3; u <= 2; ++u)
			for (int v = 0; v < o.width; ++v)
				if (!walk[g.index(t, u, v)])
					return "Gate obstructed.";
		for (int v : {-1, o.width})
			if (walk[g.index(t, -1, v)])
				return "Gate wider than requested.";
		int apron = g.index(t, 5, o.width / 2);
		if (regions[apron] < 0 || (main >= 0 && regions[apron] != main))
			return "Missing nine-tile approach.";
		main = regions[apron];
	}

	// Certify both flanks independently. The full loop of square centres
	// around each town must be clear, and every gate must join that loop.
	for (auto p : L.towns)
	{
		int ring = o.radius + 5;
		for (int a = -ring - 1; a <= ring; ++a)
			for (int b : {-ring - 1, ring})
				if (regions[t.at(p.x + a, p.y + b)] != main ||
					regions[t.at(p.x + b, p.y + a)] != main)
					return "A flank is blocked.";
	}
	auto initial = potentialBuildingTiles(map);
	auto harvested = walk;
	std::vector<unsigned char> build(t.size());
	for (int i = 0; i < t.size(); ++i)
		if (L.inside[i])
		{
			int x = t.remainderX(i), y = i / t.w;
			if (map.getBuilding(x, y) == NOGBID)
			{
				harvested[i] = map.terrainPropertiesAt(i).walkable;
				build[i] = map.terrainPropertiesAt(i).buildable;
			}
		}
	for (Point p : L.towns)
	{
		// An opening ration cannot stand in for a renewable outer economy.
		int grain = 0, forest = 0;
		for (int y = -L.reach; y <= L.reach; ++y)
			for (int x = -L.reach; x <= L.reach; ++x)
			{
				int i = t.at(p.x + x, p.y + y);
				if (L.inside[i] || !fertility.values()[i])
					continue;
				int type = map.getResource(t.remainderX(i), i / t.w).type;
				grain += type == WHEAT;
				forest += type == WOOD;
			}
		if (grain < 8 || forest < 8)
			return "Missing renewable outer crops.";
		int d = o.radius - 7;
		int entrance = t.at(p.x - 3, p.y);
		if (leakWithShut(map, t, {entrance}, L.shut, true, [&](int i) { return L.inside[i]; }) >= 0)
			return "An unintended entrance bypasses the gates.";
		BuildingGrid grid{{p.x - d - 3, p.y - d - 3, p.x + d + 3, p.y + d + 3}, 4, 4, d - 4, 1};
		auto opening = arrangeBuildingGrid(t, initial, walk, grid, {entrance});
		if (!opening.failure.empty() || int(opening.footprints.size()) != o.radius - 12)
			return "Missing opening lot.";
		auto lots = arrangeBuildingGrid(t, build, harvested, grid, {entrance});
		if (!lots.failure.empty())
			return lots.failure;
		if (int(lots.footprints.size()) != o.radius - 9)
			return "Missing courtyard lot.";
	}
	if (auto err = startingAccessFailure(
			map, c.request.nbTeams,
			{{MaterialId::Food, 12, "wheat"}, {MaterialId::Wood, 16, "wood"}}, 32, 40);
		!err.empty())
		return err;
	return walkFromFirstColony(map, c.request.nbTeams, "the plain", "through the gates").error;
}
} // namespace
FreeCitiesOptions::FreeCitiesOptions(const GenerationRequest &r)
	: radius(r.option("town-diameter") / 2), gates(r.option("gates") ? 3 + r.option("gates") : 0),
	  width(r.option("gate-width")), pondSize(r.option("pond-size")),
	  landmark(r.option("landmark")), wheat(r.option("wheat-amount")), wood(r.option("wood-amount")),
	  stone(r.option("stone-amount")), fruit(r.option("fruit-amount"))
{
}
GeneratorDefinition freeCitiesDefinition()
{
	return {"free-cities",
			74,
			"Free Cities",
			1,
			false,
			{GeneratorControl{"town-diameter", "Home size", 26, 34, 4, 30, ControlGroup::Layout}
				 .withSearchRange(26, 34),
			 GeneratorControl::choice("gates", "Gates", {"Automatic", "4", "5", "6"}, 0)
				 .withSearchValues({0, 1, 2, 3}),
			 GeneratorControl{"gate-width", "Gate width", 4, 6, 1, 5, ControlGroup::Layout}
				 .withSearchRange(4, 6),
			 GeneratorControl{"pond-size", "Pond size", 75, 125, 25, 100, ControlGroup::Terrain}
				 .withSearchRange(75, 125),
			 GeneratorControl::choice("landmark", "Commons centre", {"Automatic", "market", "Ruins", "Village"}, 0)
				 .withSearchValues({0, 1, 2, 3}),
			 GeneratorControl::percentage("wheat-amount", "Wheat amount", 200),
			 GeneratorControl::percentage("wood-amount", "Wood amount", 200),
			 GeneratorControl::percentage("stone-amount", "Stone amount", 200),
			 GeneratorControl::percentage("fruit-amount", "Fruit amount", 200)},
			generate,
			true,
			validateRequest,
			validateWorld,
			{"terrain:stronghold", "style:wide-open", "style:expansion", "water:scarce",
			 "land:connected", "access:open", "homes:walled", "center:open-ground",
			 "fruit:scattered", "vegetation:moderate", "economy:balanced", "layout:organic",
			 "feature:stone-walls", "feature:lakes", "feature:plains", "feature:farmland"}};
}
