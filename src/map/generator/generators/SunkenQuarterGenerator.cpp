// SPDX-License-Identifier: GPL-3.0-or-later
#include "SunkenQuarterGenerator.h"
#include "GenerationWorld.h"
#include "Pipeline.h"
#include "Sketch.h"
#include "Topology.h"
#include <algorithm>
#include <vector>

namespace
{
using namespace MapGeneration;

std::string validateRequest(const GenerationRequest &r)
{
	if (r.nbTeams != 2 && r.nbTeams != 4 && r.nbTeams != 8)
		return "Invalid colony count.";
	if (std::min(r.wDec, r.hDec) < 7 || (r.nbTeams == 8 && r.wDec + r.hDec < 16))
		return "This map has no room for that many colonies; use a bigger map or fewer colonies.";
	return {};
}

struct Rect
{
	int x, y, w, h;
	int cx() const { return x + w / 2; }
	int cy() const { return y + h / 2; }
	Rect margin(int d) const { return {x - d, y - d, w + 2 * d, h + 2 * d}; }
	bool overlaps(Rect b) const
	{
		return x < b.x + b.w && b.x < x + w && y < b.y + b.h && b.y < y + h;
	}
};

struct Deposit
{
	int x, y, type;
};

// Work with the longer axis horizontal. Transpose the entire design, including the
// worker masks, for portrait maps. Rectangles describe vertices, not pure tiles.
struct City
{
	Torus t;
	bool transpose;
	TerrainSketch terrain;
	std::vector<Rect> homes, gardens;
	std::vector<Deposit> deposits;
	int bridges = 0, lost = 0, merged = 0;
	explicit City(const GenerationRequest &r)
		: t(1 << r.wDec, 1 << r.hDec), transpose(t.h > t.w), terrain(t.size(), WATER)
	{
	}

	int index(int x, int y) const { return transpose ? t.at(y, x) : t.at(x, y); }
	void fill(Rect b, TerrainType type)
	{
		for (int y = b.y; y < b.y + b.h; ++y)
			for (int x = b.x; x < b.x + b.w; ++x)
				terrain[index(x, y)] = type;
	}
	void stock(Rect b, int type)
	{
		for (int y = b.y; y < b.y + b.h; ++y)
			for (int x = b.x; x < b.x + b.w; ++x)
				deposits.push_back({x, y, type});
	}
	// A grass footing makes each permanent quarry legal on otherwise paved ground.
	void masonry(int x, int y)
	{
		fill({x, y, 4, 3}, GRASS);
		stock({x, y, 3, 2}, STONE);
	}

	// The two wings use the same plan. Broken masonry returns enclose a canal-side
	// field, with the entire inner frontage open for harvesting and a paved back lot.
	void home(Rect b)
	{
		homes.push_back(b);
		fill(b, SLATE_ASHLAR);
		const int x = b.x + 4, y = b.y + 1;
		fill({x - 3, y, 3, 9}, RIDGE_ROCK);
		fill({x + 19, y, 3, 9}, RIDGE_ROCK);
		fill({x, y, 13, 11}, GRASS);
		fill({x + 14, y, 5, 11}, GRASS);
		stock({x, y, 12, 9}, WHEAT);
		stock({x + 14, y, 4, 8}, WOOD);
		// A broken quay across the last lane gives each wing its own small
		// walkable block. Fruit beds have a permanent gathering edge.
		fill({b.x, b.y + 24, b.w, 3}, WATER);
		for (int offset : {5, 18})
			fill({b.x + offset, b.y + 24, 4, 3}, SLATE_ASHLAR);
		fill({b.x + 23, b.y + 10, 3, 7}, GRASS);
		for (int f = 0; f < 3; ++f)
			stock({b.x + 23, b.y + 10 + 2 * f, 2, 2}, CHERRY + f);
		masonry(b.x + 1, b.y + 13);
		masonry(b.x + 22, b.y + 28);
	}

	void plaza(Rect b)
	{
		fill(b, SLATE_ASHLAR);
		fill(b.margin(-3), GRASS);
		// Four broad, unbuildable landings meet. Keep grass beside each
		// approach rather than carpeting the entrance in crops.
		fill({b.cx() - 2, b.y, 5, b.h}, SCREE);
		fill({b.x, b.cy() - 2, b.w, 5}, SCREE);
		for (int dx : {-1, 1})
			for (int dy : {-1, 1})
			{
				int x = b.cx() + dx * (b.w / 2 - 7), y = b.cy() + dy * (b.h / 2 - 7);
				stock({x - 1, y - 1, 3, 3}, WHEAT);
			}
	}
};

struct Planner
{
	City &city;
	GenerationContext &context;
	int flood, ruin;
	std::vector<Rect> lots, blocks;
	// Split each surviving district in quarters. Leave occasional whole blocks,
	// or lose a corner to the sea. Only bridge the finest lanes.
	void divide(Rect b, int width)
	{
		if (width < 3)
		{
			blocks.push_back(b);
			city.fill(b, SLATE_ASHLAR);
			if (b.w >= 7 && b.h >= 7 && context.bounded("masonry", 100) < 55)
			{
				const int x = b.x + 1 + int(context.bounded("rubble", b.w - 4));
				const int y = b.y + 1 + int(context.bounded("rubble", b.h - 3));
				city.masonry(x, y);
			}
			return;
		}
		const int lane = width + flood * width / 4;
		const int jitter = std::max(1, width / 2);
		auto split = [&](int n)
		{ return (n - lane) / 2 + int(context.bounded("quays", 2 * jitter + 1)) - jitter; };
		const int a = split(b.w), c = split(b.h);
		const Rect parts[] = {{b.x, b.y, a, c},
							  {b.x + a + lane, b.y, b.w - a - lane, c},
							  {b.x, b.y + c + lane, a, b.h - c - lane},
							  {b.x + a + lane, b.y + c + lane, b.w - a - lane, b.h - c - lane}};
		// At the largest scale losing a quarter removes a whole neighbourhood.
		const int risk = width >= 12 ? ruin / 3 : ruin;
		const int missing = context.bounded("collapse", 100) < unsigned(risk)
								? int(context.bounded("collapse", 4))
								: -1;
		const bool merge =
			width <= 4 && missing < 0 && context.bounded("merge", 100) < unsigned(ruin);
		for (int i = 0; i < 4; ++i)
		{
			if (i == missing)
			{
				++city.lost;
				continue;
			}
			if (merge && i == 1)
				continue;
			Rect part = parts[i];
			if (merge && i == 0)
			{
				part.w = b.w;
				++city.merged;
			}
			divide(part, width / 2);
		}
		if (width <= 4)
		{
			// Connect the surviving blocks around the cut, avoiding the lost corner.
			for (int i = 0; i < 2; ++i)
			{
				if (missing != 2 * i && missing != 2 * i + 1 && !(merge && i == 0))
				{
					city.fill({b.x + a, parts[2 * i].cy() - 1, lane, 3}, SLATE_ASHLAR);
					++city.bridges;
				}
				if (missing != i && missing != i + 2 && !(merge && i == 1))
				{
					city.fill({parts[i].cx() - 1, b.y + c, 3, lane}, SLATE_ASHLAR);
					++city.bridges;
				}
			}
		}
	}
	void floodBlocks(const std::vector<Rect> &reserved)
	{
		// Count pure water, including across the wrap. On small maps the fixed
		// home and plaza footprints take a large share. Sink whole unclaimed
		// blocks until the channels still cover a majority even at low flood.
		const Torus &t = city.t;
		const auto wet = pureTiles(city.terrain, t, WATER);
		int water = std::count(wet.begin(), wet.end(), 1);
		const int minimum = (51 + 2 * (flood + 1)) * t.size() / 100;
		context.shuffle(blocks.begin(), blocks.end(), "subsidence");
		int sunk = 0;
		for (Rect b : blocks)
		{
			if (water >= minimum)
				break;
			bool changed = false;
			for (int y = b.y; y < b.y + b.h; ++y)
				for (int x = b.x; x < b.x + b.w; ++x)
				{
					const int i = city.index(x, y);
					if (city.terrain[i] == WATER ||
						std::any_of(reserved.begin(), reserved.end(),
									[&](Rect area) { return area.overlaps({x, y, 1, 1}); }))
						continue;
					changed = true;
					city.terrain[i] = WATER;
					for (int a : {-1, 1})
						for (int c : {-1, 1})
							if (city.terrain[city.index(x + a, y)] == WATER &&
								city.terrain[city.index(x, y + c)] == WATER &&
								city.terrain[city.index(x + a, y + c)] == WATER)
								++water;
				}
			sunk += changed;
		}
		context.telemetry.measure("sunken-quarter.blocks.submerged", sunk);
		// On compact maps a submerged block can leave only the middle of
		// a bridge. Clear isolated fragments smaller than a building plot.
		if (std::min(t.w, t.h) == 128)
		{
			std::vector<unsigned char> dry(t.size());
			for (int i = 0; i < t.size(); ++i)
				dry[i] = city.terrain[i] != WATER;
			const auto regions = connectedRegions(dry, t.w, t.h, true, GridNeighbors::Cardinal);
			std::vector<int> sizes(t.size());
			for (int region : regions)
				if (region >= 0)
					++sizes[region];
			for (int i = 0; i < t.size(); ++i)
				if (regions[i] >= 0 && sizes[regions[i]] < 25)
					city.terrain[i] = WATER;
		}
	}
};

// The long axis takes more districts on a rectangle. The short axis governs
// the number of cuts, so the narrowest streets stay legible at every size.
City design(GenerationContext &context)
{
	const auto &r = context.request;
	City city(r);
	const int w = std::max(city.t.w, city.t.h), h = std::min(city.t.w, city.t.h);
	const int levels = std::min(r.wDec, r.hDec) - 5;
	const SunkenQuarterOptions options(r);
	const int flood = options.flood;
	const int pitch = 1 << (levels + 3);
	const int mainWidth = levels == 2 ? 8 : 3 << (levels - 1);
	const int gap = mainWidth + flood * mainWidth / 4;
	const int court = levels == 2 ? 14 : 18;
	const int side = levels == 2 ? 36 : levels == 3 ? 48 : 72;
	Rect plaza{(w - side) / 2, (h - side) / 2, side, side};
	std::vector<Rect> pairs;
	auto pairAt = [&](int x, int y) { pairs.push_back({x - 29, y - 16, 58, 32}); };
	if (r.nbTeams == 8)
	{
		for (int dx : {-1, 1})
			for (int dy : {-1, 1})
				pairAt(w / 2 + dx * std::min(w / 4, h / 2 + 16), h / 2 + dy * h / 4);
	}
	else if (w > h)
	{
		int dx = std::min(w / 4, h / 2 + 16);
		pairAt(w / 2 - dx, h / 2);
		if (r.nbTeams == 4)
			pairAt(w / 2 + dx, h / 2);
	}
	else
	{
		int dy = std::max(40, h / 4);
		pairAt(w / 2, h / 2 - dy);
		if (r.nbTeams == 4)
			pairAt(w / 2, h / 2 + dy);
	}

	Planner plan{city, context, flood, options.ruin, {}, {}};
	// Reserve a moat around each special site before placing neutral gardens.
	std::vector<Rect> reserved{plaza.margin(5)};
	for (Rect b : pairs)
		reserved.push_back(b.margin(5));
	for (int y = 0; y < h; y += pitch)
		for (int x = 0; x < w; x += pitch)
		{
			int sx = int(context.bounded("districts", 3)) - 1;
			int sy = int(context.bounded("districts", 3)) - 1;
			Rect b{x + gap / 2 + sx, y + gap / 2 + sy, pitch - gap, pitch - gap};
			plan.divide(b, mainWidth / 2);
			const int size = court;
			int gx = b.x + 1 + int(context.bounded("courts", b.w - size - 1));
			int gy = b.y + 1 + int(context.bounded("courts", b.h - size - 1));
			Rect lot{gx, gy, size, size};
			if (std::none_of(reserved.begin(), reserved.end(),
							 [&](Rect a) { return a.overlaps(lot); }))
				plan.lots.push_back(lot);
		}
	// Keep a short first swim available. Each pair faces a neutral island
	// across a canal, with more distant courts drawn from the remaining lots.
	std::vector<Rect> near;
	for (Rect b : pairs)
	{
		for (int sign : {-1, 1})
		{
			Rect island{b.cx() + sign * 16 - court / 2, b.y - court - 5, court, court};
			if (island.y < 2 ||
				std::any_of(
					reserved.begin(), reserved.end(), [&](Rect a) { return a.overlaps(island); }))
				island = {b.cx() + sign * 45 - court / 2, b.cy() - court / 2, court, court};
			if (island.x < 2 || island.x + court + 2 > w ||
				std::any_of(reserved.begin(), reserved.end(),
							[&](Rect a) { return a.overlaps(island); }))
				continue;
			near.push_back(island);
			std::erase_if(plan.lots, [&](Rect lot) { return island.margin(4).overlaps(lot); });
		}
	}
	context.shuffle(plan.lots.begin(), plan.lots.end(), "garden-sites");
	plan.lots.insert(plan.lots.begin(), near.begin(), near.end());
	const int count =
		int(near.size()) + (int(plan.lots.size() - near.size()) * options.gardens + 50) / 100;
	// Erase deposits with their lots. Otherwise a stone footing overwritten
	// with garden grass would silently become a quarry in the new field.
	for (int k = 0; k < count; ++k)
		reserved.push_back(plan.lots[k].margin(2));
	std::erase_if(city.deposits,
				  [&](Deposit d)
				  {
					  return std::any_of(reserved.begin(), reserved.end(),
										 [&](Rect b) { return b.overlaps({d.x, d.y, 2, 2}); });
				  });
	for (Rect b : reserved)
		city.fill(b, WATER);
	for (int k = 0; k < count; ++k)
	{
		Rect b = plan.lots[k];
		city.gardens.push_back(b);
		city.fill(b, SLATE_ASHLAR);
		city.fill(b.margin(-2), GRASS);
		city.fill({b.x, b.y, 3, b.h - 4}, RIDGE_ROCK);
		city.fill({b.x + b.w - 3, b.y + 4, 3, b.h - 4}, RIDGE_ROCK);
		city.stock({b.x + 4, b.y + 3, court == 14 ? 3 : 6, 6}, WHEAT);
		city.stock({b.x + b.w - 7, b.y + 4, 3, 5}, WOOD);
	}

	city.plaza(plaza);
	for (Rect b : pairs)
	{
		city.home({b.x, b.y, 27, b.h});
		city.home({b.x + 31, b.y, 27, b.h});
		for (int dy : {6, 15})
			city.fill({b.x + 27, b.y + dy, 4, 4}, SLATE_ASHLAR);
	}
	plan.floodBlocks(reserved);
	dealStarts(context, city.homes);
	context.telemetry.measure("sunken-quarter.levels", levels);
	context.telemetry.measure("sunken-quarter.canal.width", gap);
	context.telemetry.measure("sunken-quarter.gardens.nearby", near.size());
	context.telemetry.measure("sunken-quarter.gardens.available", plan.lots.size());
	context.telemetry.measure("sunken-quarter.gardens.actual", count);
	context.telemetry.measure("sunken-quarter.blocks.lost", city.lost);
	context.telemetry.measure("sunken-quarter.blocks.merged", city.merged);
	context.telemetry.measure("sunken-quarter.bridges.drawn", city.bridges + 6 * pairs.size());
	return city;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.detail = validateRequest(context.request);
	if (!context.detail.empty())
		return false;
	context.stage = "sunken quarter layout";
	const City city = design(context);
	auto &map = game.map;
	writeVertices(map, city.terrain);
	for (int i = 0; i < context.request.nbTeams; ++i)
		game.addTeam();
	auto mask = [&](int k)
	{
		std::vector<unsigned char> tiles(city.t.size(), 0);
		Rect b = city.homes[k];
		for (int y = b.y + 12; y < b.y + 23; ++y)
			for (int x = b.x + 5; x < b.x + 21; ++x)
				tiles[city.index(x, y)] = 1;
		return tiles;
	};
	auto anchor = [&](int k)
	{
		Rect b = city.homes[k];
		int i = city.index(b.x + 10, b.y + 13);
		return MapGeneratorPoint(city.t.remainderX(i), i / city.t.w);
	};
	if (!settleColonies(game, context, "quarter-starts", mask, anchor))
		return false;
	context.stage = "sunken quarter gardens";
	for (const auto &d : city.deposits)
	{
		int i = city.index(d.x, d.y), x = city.t.remainderX(i), y = i / city.t.w;
		// A sunken footing cannot carry stone. All garden plots are protected.
		if (map.isResourceAllowed(x, y, d.type) && !map.isResource(x, y))
			map.setResourceByIndex(x, y, d.type, 1);
		else if (d.type != STONE)
		{
			context.detail = "A courtyard lost a crop bed.";
			return false;
		}
	}
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	const auto &map = game.map;
	const int teams = context.request.nbTeams;
	if (map.getW() != (1 << context.request.wDec) || map.getH() != (1 << context.request.hDec))
		return "The city has the wrong dimensions.";
	if (auto error = startingFloorFailure(map, teams); !error.empty())
		return error;
	GenerationContext replay(context.request);
	const City city = design(replay);
	const Torus &t = city.t;
	const auto workers = unitTilesByTeam(map, teams);
	const auto walk = connectedRegions(groundUnitTiles(map), t.w, t.h, true, GridNeighbors::Eight);
	const auto swim =
		connectedRegions(groundUnitTiles(map, true), t.w, t.h, true, GridNeighbors::Eight);
	const int centre = t.at(t.w / 2, t.h / 2);
	// A building on any arm would let one player close that approach.
	for (int i = 0; i < t.size(); ++i)
		if (map.terrainTypeAt(i) == SCREE &&
			(walk[i] != walk[centre] || walk[i] < 0 || map.terrainPropertiesAt(i).buildable))
			return "A plaza avenue is blocked or buildable.";
	for (int k = 0; k < teams; ++k)
	{
		int start = workers[k].front(), neighbours = 0;
		for (int j = 0; j < teams; ++j)
			if (j != k && walk[start] == walk[workers[j].front()])
				++neighbours;
		const Rect home = city.homes[k];
		if (walk[city.index(home.cx(), home.y + 28)] != walk[start])
			return "The colony cannot walk to its rear quay.";
		// Test this colony's own frontage, not the rival's across the bridge.
		for (int type : {int(WHEAT), int(WOOD), int(CHERRY), int(CHERRY) + 1, int(CHERRY) + 2})
		{
			bool access = false;
			for (int y = home.y; y < home.y + home.h; ++y)
				for (int x = home.x; x < home.x + home.w; ++x)
					if (map.getResource(city.index(x, y)).type == type)
						for (int dy = -1; dy <= 1; ++dy)
							for (int dx = -1; dx <= 1; ++dx)
								if (walk[city.index(x + dx, y + dy)] == walk[start])
									access = true;
			if (!access)
				return "A home cannot harvest its own garden.";
		}
		if (walk[start] < 0 || neighbours != 1 || walk[start] == walk[centre])
			return "Each home must share its walking routes with exactly one rival.";
		if (swim[start] < 0 || swim[start] != swim[centre])
			return "A colony cannot swim to the plaza.";
		for (Rect b : city.gardens)
		{
			int quay = city.index(b.cx(), b.y);
			if (walk[quay] < 0 || walk[quay] == walk[start] || swim[quay] != swim[start])
				return "An extra courtyard must be reached by swimming.";
		}
	}
	int water = 0;
	for (int i = 0; i < t.size(); ++i)
	{
		water += map.isWater(unsigned(i));
		if (map.vertexTerrainAt(t.remainderX(i), i / t.w) != city.terrain[i])
			return "The canals, avenues or quays differ from their design.";
	}
	if (water <= t.size() / 2)
		return "Less than half the city is flooded.";
	return {};
}
} // namespace

GeneratorDefinition sunkenQuarterDefinition()
{
	return {
		"sunken-quarter",
		72,
		"Sunken Quarter",
		1,
		false,
		{GeneratorControl{"flood-level", "Flood level", 1, 3, 1, 2, ControlGroup::Terrain}
			 .withSearchRange(1, 3),
		 GeneratorControl{"garden-density", "Garden density", 25, 100, 25, 50, ControlGroup::Layout}
			 .withSearchRange(25, 75),
		 GeneratorControl{"ruin-density", "Ruin density", 0, 80, 10, 40, ControlGroup::Layout}
			 .withSearchRange(20, 60)},
		generate,
		true,
		validateRequest,
		validateWorld,
		{"terrain:urban", "style:expansion", "water:dominant", "land:shared-islands",
		 "access:swimming", "homes:open", "center:open-ground", "fruit:home", "vegetation:barren",
		 "economy:scarce-wheat", "economy:scarce-wood", "layout:recursive", "feature:canals",
		 "feature:bridges", "feature:farmland", "feature:roads"}};
}
