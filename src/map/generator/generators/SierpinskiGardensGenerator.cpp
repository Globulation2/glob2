// SPDX-License-Identifier: GPL-3.0-or-later
#include "SierpinskiGardensGenerator.h"
#include "FractalMapSupport.h"
#include "Drawing.h"
#include "Pipeline.h"
#include "Resources.h"
#include "Orbits.h"
#include "Room.h"
#include <algorithm>
#include <array>
#include <limits>

namespace
{
using namespace MapGeneration;
using FractalMaps::Home;

enum Garden
{
	Random,
	Royal,
	Canals,
	Terraces,
	Orchard,
	Labyrinth,
	Sunken,
	Promenade,
	Mosaic
};
const std::vector<const char *> names{"Random",           "Royal Gardens",     "Water Gardens",
									  "Terraced Gardens", "Orchard Gardens",   "Labyrinth Gardens",
									  "Sunken Gardens",   "Promenade Gardens", "Mosaic Gardens"};

struct Plan
{
	Torus t;
	int garden, depth, water, width, density, walls, pairs, rx, ry;
	bool eastWest, turn;
	std::vector<Home> estates, starts;
	std::string failure;
};

// Keep whole estates even when some of them are vacant. The longer axis can fit a
// second pair of columns. A 128-square cannot fit eight such courts around the lake.
Plan plan(const GenerationRequest &r)
{
	Plan p{Torus(1, 1)};
	if (r.wDec < 7 || r.hDec < 7 || r.wDec > 9 || r.hDec > 9 || r.nbTeams < 2 || r.nbTeams > 8)
	{
		p.failure = "Gardens require 128–512 tiles per axis and 2–8 colonies.";
		return p;
	}
	p.t = Torus(1 << r.wDec, 1 << r.hDec);
	const int w = p.t.w, h = p.t.h;
	p.garden = r.option("garden-design");
	if (!p.garden)
		p.garden = GenerationContext::choiceFromSeed(
			r.seed, "gardens-layout",
			{Royal, Canals, Terraces, Orchard, Labyrinth, Sunken, Promenade, Mosaic});
	p.depth = r.option("fractal-complexity");
	p.water = r.option("water-abundance");
	p.width = r.option("avenue-width");
	p.density = r.option("garden-density");
	p.walls = r.option("fortification");
	p.pairs = r.option("major-crossing-pairs");
	p.eastWest = GenerationContext::deriveSeed(r.seed, "gardens-axis") % 2;
	p.turn = GenerationContext::deriveSeed(r.seed, "gardens-gates") % 2;
	const int size = r.option("sanctuary-size");
	p.rx = w * size / 200;
	p.ry = h * size / 200;
	const bool eight = r.nbTeams > 4;
	const bool columns = eight && w >= h;
	const bool rows = eight && !columns;
	if (eight && std::max(w, h) < 256)
	{
		p.failure = "Enlarge one axis to 256 tiles for more than four estates.";
		return p;
	}
	const int x = columns ? w / 8 : std::min(w / 5, w / 2 - p.rx - 21);
	const int y = rows ? h / 8 : std::min(h / 5, h / 2 - p.ry - 21);
	if (std::min(x, y) < 20)
	{
		p.failure = "Reduce sanctuary size or enlarge the map to leave room for the estate farms.";
		return p;
	}
	if (p.pairs == 3 && std::min(p.rx, p.ry) < 3 * p.width + 9)
	{
		p.failure = "Increase sanctuary size or reduce avenue width or crossing pairs.";
		return p;
	}
	for (int k = 0; k <= (eight ? 1 : 0); ++k)
	{
		int a = x + (columns ? k * w / 4 : 0), b = y + (rows ? k * h / 4 : 0);
		for (int u : {a, w - a})
			for (int v : {b, h - b})
				p.estates.push_back({u, v});
	}
	// Exhaust the at most 70 subsets. Balance wrapped separation against
	// the spread in squared distances to the nearest unused estate.
	int best = std::numeric_limits<int>::min();
	for (unsigned mask = 1; mask < (1u << p.estates.size()); ++mask)
	{
		std::vector<Home> sites;
		for (size_t i = 0; i < p.estates.size(); ++i)
			if (mask & (1u << i))
				sites.push_back(p.estates[i]);
		if (int(sites.size()) != r.nbTeams)
			continue;
		int separation = w * w + h * h, nearest = w * w + h * h, farthest = 0;
		for (auto a : sites)
		{
			int vacant = w * w + h * h;
			for (size_t i = 0; i < p.estates.size(); ++i)
			{
				auto b = p.estates[i];
				int d = p.t.dist2(a.x, a.y, b.x, b.y);
				if (!(mask & (1u << i)))
					vacant = std::min(vacant, d);
				else if (d)
					separation = std::min(separation, d);
			}
			nearest = std::min(nearest, vacant);
			farthest = std::max(farthest, vacant);
		}
		int score = separation - (farthest - nearest);
		if (score > best)
		{
			best = score;
			p.starts = sites;
		}
	}
	return p;
}

// Rectangles use inclusive vertex coordinates. Resources occupy cells, so their
// reflection is one index lower than that of the corresponding terrain vertex.
struct GardenMap
{
	const Plan &p;
	const Torus &t;
	TerrainSketch land;
	std::vector<int> beds;
	int layers = 0, carpetDepth = 0;
	explicit GardenMap(const Plan &plan)
		: p(plan), t(p.t), land(t.size(), GRASS), beds(t.size(), -1)
	{
	}
	void rect(int x, int y, int a, int b, TerrainType type)
	{
		for (int j = y - b; j <= y + b; ++j)
			for (int i = x - a; i <= x + a; ++i)
				land[t.at(i, j)] = type;
	}
	void bed(int x, int y, int a, int b, int type)
	{
		for (int j = y - b; j < y + b; ++j)
			for (int i = x - a; i < x + a; ++i)
				beds[t.at(i, j)] = type;
	}
	// Four irrigated strips outside a paved growth break. The 22-tile
	// central court reserves space for inns and full upgrades.
	void estate(Home h)
	{
		int x = h.x, y = h.y;
		rect(x, y, 19, 19, GRASS);
		bed(x, y, 19, 19, -1);
		rect(x, y, 18, 18, TRAIL);
		for (int s : {-1, 1})
		{
			rect(x, y + s * 15, 10, 2, LOAM);
			rect(x + s * 15, y, 2, 10, LOAM);
			bed(x, y + s * 15, 10, 2, WHEAT);
			bed(x + s * 15, y, 2, 10, WOOD);
			for (int q : {-1, 1})
			{
				int a = x + s * 15, b = y + q * 15;
				// At maximum complexity repeat the square pool in miniature
				// as a tiled border in the eight surrounding positions.
				if (p.depth == 4)
					for (int i : {-3, 0, 3})
						for (int j : {-3, 0, 3})
							if (i || j)
								rect(a + i, b + j, 1, 1, DIRT);
				rect(a, b, 2, 2, WATER);
			}
		}
		rect(x, y, 11, 11, GRASS);
		// Leave buildable grass directly against the grain for inns.
		// Paving keeps regrowth out of the inner court.
		rect(x, y - 10, 4, 3, GRASS);
		rect(x, y - 7, 4, 0, TRAIL);
		for (int s : {-1, 1})
			rect(x + s * 4, y - 10, 0, 2, TRAIL);
		bed(x + 9, y + 8, 1, 2, STONE);
	}
	// The same central-third opening reappears in the eight surrounding
	// districts. Small leaves become ornamental beds instead of more lakes.
	void carpet(int x, int y, int a, int b, int level, unsigned seed)
	{
		generationCheckpoint();
		int u = a / 3, v = b / 3;
		if (std::min(u, v) < 2)
			return;
		int cx = x + a, cy = y + b;
		const int m = std::min(u, v);
		carpetDepth = std::max(carpetDepth, level);
		// A leaf too small for a lake still has a central opening and
		// eight planted squares. Keep it walkable on crowded maps.
		if (m == 2)
		{
			rect(cx, cy, 2, 2, LOAM);
			rect(cx, cy, 1, 1, TRAIL);
			return;
		}
		int gate = std::max(3, m / 2 + 2 - p.walls);
		int gap = std::max(3, m / 3);
		for (int j = -v; j <= v; ++j)
			for (int i = -u; i <= u; ++i)
			{
				int dx = std::abs(i), dy = std::abs(j);
				int rim = std::min(u - dx, v - dy);
				bool open = dx <= gate || dy <= gate;
				auto &cell = land[t.at(cx + i, cy + j)];
				if (m >= 6 && rim < 3 && !open)
					cell = p.walls == 0 ? TRAIL : HEDGE;
				else if (rim >= 3 && rim <= 4)
					cell = TRAIL;
				if (m < 6)
					continue;
				switch (p.garden)
				{
				case Royal:
					if (dx <= p.width || dy <= p.width)
						cell = TRAIL;
					break;
				case Canals:
					if (rim < 2 + p.water && !open)
						cell = WATER;
					break;
				case Terraces:
					if (rim < 3 && !open)
						cell = RIDGE_ROCK;
					break;
				case Orchard:
					if (rim >= 5 && dx > 1 && dy > 1)
						cell = LOAM;
					break;
				case Labyrinth:
					if (rim < 3 && (dx > gate || dy < v - 2) && (dy > gate || dx < u - 2))
						cell = HEDGE;
					if (rim >= 6 && rim < 9 && (p.turn ? dx : dy) > gap)
						cell = HEDGE;
					break;
				case Sunken:
					if (rim < 3)
						cell = (p.turn ? dx : dy) <= gate ? TRAIL : THICKET;
					break;
				case Promenade:
					if (rim <= p.width || dx <= 1 || dy <= 1)
						cell = TRAIL;
					break;
				case Mosaic:
					if (rim >= 4 && (dx < 2 || dy < 2))
						cell = TRAIL;
					break;
				}
			}
		if (m >= 9 || (m >= 3 && (seed % 4) < unsigned(p.density)))
		{
			int r = m >= 9 ? std::max(2, m * p.water / 12) : 2;
			if (p.garden == Orchard || p.garden == Mosaic)
			{
				rect(cx, cy, r, r, LOAM);
				bed(cx, cy, r, r,
					p.garden == Orchard ? CHERRY + int(seed % 3)
										: std::array<int, 4>{WHEAT, WOOD, STONE, CHERRY}[seed % 4]);
			}
			else
			{
				rect(cx, cy, r, r, WATER);
			}
		}
		if (level >= p.depth || m < 6)
			return;
		for (int i = 0; i < 3; ++i)
			for (int j = 0; j < 3; ++j)
				if (i != 1 || j != 1)
					carpet(x + 2 * a * i / 3, y + 2 * b * j / 3, u, v, level + 1,
						   GenerationContext::deriveSeed(seed, std::to_string(i * 3 + j)));
	}
	void sanctuary()
	{
		int x = t.w / 2, y = t.h / 2;
		int a = p.rx, b = p.ry;
		bed(x, y, a, b, -1);
		const int moat = 3 + p.water;
		const int lane = p.width + 2;
		const int third = p.pairs == 3 ? 2 * lane : 0;
		for (;;)
		{
			rect(x, y, a, b, WATER);
			a -= moat;
			b -= moat;
			rect(x, y, a, b, GRASS);
			++layers;
			// Plant separated courts between the avenues. Reserve their outer
			// corners for quarries and leave the flanks free to build on.
			int d = std::min(a, b);
			int r = std::clamp(d / 7, 1, 5);
			if (d >= lane + 2 * r + 2)
			{
				rect(x - a + r + 2, y - b + r + 2, r + 1, r + 1, LOAM);
				bed(x - a + r + 2, y - b + r + 2, r, r, WHEAT);
				bed(x - a + 2, y - lane - 2, 1, 1, STONE);
				for (int k = 0; k < 3 && lane + 3 + 3 * k < d; ++k)
					bed(x - lane - 2 - 3 * k, y - b + 2, 1, 1, CHERRY + k);
			}
			int u = a / 2, v = b / 2;
			if (layers >= p.depth || std::min(u, v) < moat + third + lane + 3)
			{
				// Four small reflecting pools keep the avenues through the heart clear.
				if (d >= lane + 6 && p.depth >= 2)
					rect(x - lane - 2, y - lane - 2, 1, 1, WATER);
				break;
			}
			a = u;
			b = v;
		}
		auto avenue = [&](bool horizontal, int offset)
		{
			if (horizontal)
				rect(x, y - offset, p.rx + 2, p.width, TRAIL);
			else
				rect(x - offset, y, p.width, p.ry + 2, TRAIL);
		};
		if (p.pairs == 2)
		{
			avenue(true, 0);
			avenue(false, 0);
		}
		else
		{
			avenue(p.eastWest, 0);
			if (p.pairs == 3)
				avenue(!p.eastWest, third);
		}
	}
	// Each end of the main avenues has a pair of long side gardens.
	// Draw the north and west ones in local coordinates. Their gates
	// can move between seeds without moving the ceremonial crossing.
	void gallery(bool north, int length, int span, int shift)
	{
		int a = span - p.width - 4, b = length - 4;
		if (a < 9 || b < 16)
			return;
		const int gate = std::max(2, 6 - p.walls);
		const int entrance = b / 2 + (p.turn ? shift : -shift);
		for (int i = 0; i <= a; ++i)
			for (int j = 0; j <= b; ++j)
			{
				int x = north ? t.w / 2 - p.width - 2 - i : j + 3;
				int y = north ? j + 3 : t.h / 2 - p.width - 2 - i;
				auto &c = land[t.at(x, y)];
				int rim = std::min({i, a - i, j, b - j});
				bool side = std::abs(j - entrance) <= gate;
				bool end = std::abs(i - a / 2) <= gate;
				if (rim < 3)
				{
					bool door = (i < 3 || i > a - 3) ? side : end;
					if (door || p.garden == Promenade)
						c = TRAIL;
					else if (p.garden == Terraces)
						c = RIDGE_ROCK;
					else if (p.garden == Canals)
						c = WATER;
					else if (p.garden == Sunken)
						c = THICKET;
					else if (p.garden == Labyrinth || p.walls > 2)
						c = HEDGE;
					continue;
				}
				switch (p.garden)
				{
				case Royal:
					if (end || side)
						c = TRAIL;
					break;
				case Canals:
					if (!side && std::abs(i - a / 2) < p.water + 1)
						c = WATER;
					break;
				case Terraces:
					if (!end && std::abs(j - b / 2) <= 1)
						c = RIDGE_ROCK;
					break;
				case Orchard:
				case Mosaic:
					if (i % 9 < 2 || j % 9 < 2)
						c = TRAIL;
					else if (i % 9 < 8 && j % 9 < 8)
					{
						c = LOAM;
						if (i % 9 < 7 && j % 9 < 7)
						{
							int k = (i / 9 + 2 * (j / 9) + shift) % 4;
							beds[t.at(x, y)] =
								p.garden == Orchard
									? CHERRY + k % 3
									: std::array<int, 4>{WHEAT, WOOD, STONE, CHERRY}[k];
						}
					}
					break;
				case Labyrinth:
					if (j % 10 < 3 && !side && ((j / 10) % 2 ? i > gate + 2 : i < a - gate - 2))
						c = HEDGE;
					break;
				case Sunken:
					if (!end && j % 17 < 3)
						c = THICKET;
					break;
				case Promenade:
					if (end || side || rim == 3)
						c = TRAIL;
					break;
				}
			}
	}
	void draw(GenerationContext &context)
	{
		int x = t.w / 2, y = t.h / 2;
		carpet(0, 0, x, y, 1, context.request.seed);
		// Frame the eight districts and vary the gates in reflected pairs.
		// The perimeter road remains connected across both wrap seams.
		int dx = x - p.rx - 5, dy = y - p.ry - 5;
		int gate = std::max(4, 11 - 2 * p.walls);
		int shift = 2 + context.bounded("gardens-gate-position", 6);
		for (int j = 0; j <= y; ++j)
			for (int i = 0; i <= x; ++i)
			{
				int u = x - i, v = y - j;
				int a = std::abs(i - dx), b = std::abs(j - dy);
				auto &c = land[t.at(i, j)];
				if (i <= 1 || j <= 1)
					c = TRAIL;
				else if ((a <= 1 && j < dy) || (b <= 1 && i < dx))
				{
					int pos = a <= 1 ? j : i;
					int length = a <= 1 ? dy : dx;
					bool opening = std::abs(pos - (length / 2 + (p.turn ? shift : -shift))) <= gate;
					if (opening)
						c = TRAIL;
					else if (p.garden == Canals)
						c = WATER;
					else if (p.garden == Terraces)
						c = RIDGE_ROCK;
					else if (p.garden == Labyrinth || p.garden == Sunken || p.walls >= 2)
						c = HEDGE;
					else
						c = TRAIL;
				}
				if (p.garden == Promenade &&
					(a <= p.width || b <= p.width || i <= p.width || j <= p.width))
					c = TRAIL;
				if (p.garden == Labyrinth && ((a >= 8 && a <= 10 && j < dy - 6 && j > gate * 2) ||
											  (b >= 8 && b <= 10 && i < dx - 6 && i > gate * 2)))
					c = HEDGE;
				if (p.garden == Canals && ((a <= p.water && j < dy && j > gate * 2) ||
										   (b <= p.water && i < dx && i > gate * 2)))
					c = WATER;
				if (u <= p.width || v <= p.width)
					c = TRAIL;
			}
		gallery(true, dy, p.rx, shift);
		gallery(false, dx, p.ry, shift);
		sanctuary();
		for (auto h : p.estates)
			if (h.x < x && h.y < y)
				estate(h);
		for (int j = 0; j < t.h; ++j)
		{
			generationCheckpoint();
			for (int i = 0; i < t.w; ++i)
				land[t.at(i, j)] = land[t.at(std::min(i, t.w - i), std::min(j, t.h - j))];
		}
		layBeaches(land, t);
		TerrainSketch looks(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
		{
			if (land[i] == TRAIL)
				looks[i] = p.garden == Canals ? BOARDWALK : BRICK_PATH;
			if (land[i] == GRASS)
				looks[i] = LUSH_GRASS;
		}
		land = composeLooks(land, looks);
	}
	void plant(GenerationMap &map, GenerationContext &context)
	{
		const auto &r = context.request;
		const int amounts[] = {r.option("wheat-amount"), r.option("wood-amount"),
							   r.option("stone-amount"), r.option("algae-amount"),
							   r.option("fruit-amount")};
		for (int y = 0; y < t.h / 2; ++y)
		{
			generationCheckpoint();
			for (int x = 0; x < t.w / 2; ++x)
			{
				int i = t.at(x, y);
				int type = beds[i];
				bool starter = false;
				for (auto h : p.estates)
					if (x >= h.x - 19 && x < h.x + 19 && y >= h.y - 19 && y < h.y + 19)
						starter = true;
				if (!starter && type < 0)
				{
					if (map.terrainSupportsResourceAtByIndex(x, y, ALGA))
						type = ALGA;
					else if (x % 10 < p.density && y % 10 < p.density &&
							 (t.w / 2 - x > p.rx || t.h / 2 - y > p.ry))
					{
						int pattern = (x / 10 + 2 * (y / 10)) % 3;
						if (p.garden == Orchard)
							type = CHERRY + pattern;
						else if (p.garden == Mosaic)
							type = std::array<int, 3>{STONE, CHERRY, ORANGE}[pattern];
						else
							type = pattern == 0 ? STONE : CHERRY + pattern;
					}
				}
				if (type < 0 || !map.terrainSupportsResourceAtByIndex(x, y, type))
					continue;
				int amount = amounts[type == WHEAT   ? 0
									 : type == WOOD  ? 1
									 : type == STONE ? 2
									 : type == ALGA  ? 3
													 : 4];
				int chance = starter ? (type == STONE ? 100 : 55 + amount / 6)
									 : (type == ALGA ? amount * 23 / 100 : amount / 3);
				if (!starter && type >= CHERRY && type <= CHERRY + 2 && beds[i] != -1)
					chance = amount;
				// Algae is sparse enough to need a chance in thousandths; everything else is a percentage.
				if (int(context.bounded("garden-stock", type == ALGA ? 1000 : 100)) >= chance)
					continue;
				for (int u : {x, t.w - 1 - x})
					for (int v : {y, t.h - 1 - y})
						map.setResourceByIndex(u, v, type, 1);
			}
		}
	}
};

Symmetry reflections(const Torus &t)
{
	return {t.w, t.h, {{1, 0, 0, 1}, {-1, 0, 0, 1}, {-1, 0, 0, -1}, {1, 0, 0, -1}}};
}
Symmetry occupiedSymmetry(const Plan &p)
{
	return p.starts.size() == 2 ? pointSymmetry(p.t.w, p.t.h, 2) : reflections(p.t);
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	auto p = plan(context.request);
	if (!p.failure.empty())
	{
		context.detail = p.failure;
		return false;
	}
	context.stage = "formal gardens";
	GardenMap map(p);
	map.draw(context);
	writeVertices(game.map, map.land);
	map.plant(game.map, context);
	context.telemetry.choice("sierpinski.layout", names[p.garden]);
	context.telemetry.measure("sierpinski.depth.requested", p.depth);
	context.telemetry.measure("sierpinski.depth.achieved", map.carpetDepth);
	context.telemetry.measure("sierpinski.sanctuary.layers", map.layers);
	context.telemetry.measure("sierpinski.crossing-pairs.requested", p.pairs);
	if (map.layers < p.depth)
		context.telemetry.fallback("sierpinski.sanctuary", "No room for another usable island");
	context.telemetry.measure("sierpinski.estates", int(p.estates.size()));
	if (!equaliseDeposits(game.map, reflections(p.t), context.detail))
		return false;
	// Start within sight of the feeding apron on either reflected bank.
	for (auto &h : p.starts)
		h.y += h.y < p.t.h / 2 ? -3 : 3;
	dealStarts(context, p.starts);
	if (p.starts.size() == 2 || p.starts.size() == 4)
	{
		for (size_t i = 0; i < p.starts.size(); ++i)
			game.addTeam();
		return placeOrbitSettlements(game, context, occupiedSymmetry(p), p.starts[0].x,
									 p.starts[0].y);
	}
	for (int team = 0; team < context.request.nbTeams; ++team)
	{
		auto h = p.starts[team];
		game.addTeam();
		std::vector<unsigned char> court(p.t.size());
		fillRectangle(court, p.t, {h.x - 8, h.y - 8, h.x + 8, h.y + 8}, 1);
		if (!placeSettlement(game, context, team, court, {h.x - 2, h.y - 2}, "garden-settlements"))
			return false;
	}
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	const auto &m = game.map;
	auto p = plan(context.request);
	const auto &t = p.t;
	if (p.starts.size() == 2 || p.starts.size() == 4)
		if (auto error = orbitMismatch(game, occupiedSymmetry(p), context.request.nbTeams);
			!error.empty())
			return error;
	auto walk =
		walkFromFirstColony(m, context.request.nbTeams, "garden estates", "via the avenues");
	if (!walk.error.empty())
		return walk.error;
	if (walk.steps[t.at(t.w / 2, t.h / 2)] < 0)
		return "The sanctuary is cut off from the estates.";
	const auto open = groundUnitTiles(m);
	const auto sites = potentialBuildingTiles(m);
	for (auto h : p.estates)
	{
		int entrance = t.at(h.x - 5, h.y);
		if (walk.steps[entrance] < 0)
			return "An estate is cut off from the avenues.";
		// A free grass count cannot establish that upgrades fit after the
		// swarm and quarry have taken their places. Reserve aisles too.
		const BuildingGrid upgrades{{h.x - 12, h.y - 12, h.x + 12, h.y + 12}, 6, 6, 2, 1};
		const auto grid = arrangeBuildingGrid(t, sites, open, upgrades, {t.at(h.x - 12, h.y)});
		if (!grid.failure.empty() || grid.footprints.size() < 6)
			return "An estate lacks room for six upgrades and access lanes.";
	}
	for (const auto &workers : walk.workers)
	{
		auto access = floodFrom(t, tileMask(t, workers), open, 32);
		auto frontage = materialFrontages(m, access, 32, true);
		if (!frontage[MaterialId::Food].renewableEdges ||
			!frontage[MaterialId::Wood].renewableEdges)
			return "An estate lacks reachable renewable wheat or timber.";
	}
	return startingAccessFailure(m, context.request.nbTeams,
								 {{MaterialId::Food, 32, "wheat"},
								  {MaterialId::Wood, 32, "wood"},
								  {MaterialId::Stone, 32, "stone"}});
}
} // namespace

GeneratorDefinition sierpinskiGardensDefinition()
{
	std::vector<GeneratorControl> controls{
		GeneratorControl::choice("garden-design", "Garden design", names, 0)
			.withSearchValues({1, 2, 3, 4, 5, 6, 7, 8}),
		GeneratorControl{"fractal-complexity", "Fractal complexity", 1, 4, 1, 3,
						 ControlGroup::Layout}
			.withSearchRange(1, 4),
		GeneratorControl{"sanctuary-size", "Sanctuary size", 26, 42, 2, 34, ControlGroup::Layout}
			.withSearchRange(30, 36),
		GeneratorControl{"water-abundance", "Water abundance", 1, 4, 1, 2}.withSearchRange(1, 4),
		GeneratorControl{"avenue-width", "Avenue width", 2, 4, 1, 2}.withSearchRange(2, 4),
		GeneratorControl{"garden-density", "Garden density", 1, 4, 1, 3}.withSearchRange(1, 4),
		GeneratorControl{"fortification", "Fortification", 0, 4, 1, 2}.withSearchRange(0, 4),
		GeneratorControl{"major-crossing-pairs", "Major crossing pairs", 1, 3, 1, 2,
						 ControlGroup::Layout}
			.withSearchRange(1, 3)};
	const auto resources = FractalMaps::resourceControls();
	controls.insert(controls.end(), resources.begin(), resources.end());
	return {"sierpinski-gardens",
			49,
			"Sierpiński Gardens",
			12, // 12: about 25 algae tiles a colony
			false,
			controls,
			generate,
			true,
			[](const GenerationRequest &r) { return plan(r).failure; },
			validateWorld,
			{"terrain:urban", "style:expansion", "water:scarce", "land:connected", "access:open",
			 "homes:defined", "center:prize", "fruit:scattered", "fruit:central",
			 "vegetation:moderate", "economy:scarce-wheat", "layout:recursive", "feature:lakes",
			 "feature:canals", "feature:moats", "feature:orchard", "feature:hedges",
			 "feature:roads", "feature:causeways", "fairness:exact-symmetry"}};
}
