// SPDX-License-Identifier: GPL-3.0-or-later
#include "SunkenQuarterGenerator.h"
#include "GenerationWorld.h"
#include "Pipeline.h"
#include "Sketch.h"
#include "Topology.h"
#include <algorithm>
#include <array>
#include <cstdlib>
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
	int bridges = 0, lost = 0, merged = 0, splits = 0;
	int homeStyle = 0;

	// Local tiles of a home. Reflecting tiles needs one fewer column than vertices.
	int homeTile(Rect b, int x, int y) const
	{
		return index(b.x + (homeStyle == 1 ? b.w - 2 - x : x),
					 b.y + (homeStyle == 2 ? b.h - 2 - y : y));
	}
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
		const auto first = deposits.size();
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
		if (homeStyle == 1)
			fill({b.x + 9, b.y + 24, 8, 3}, SLATE_ASHLAR);
		else
			for (int offset : {5, 18})
				fill({b.x + offset, b.y + 24, 4, 3}, SLATE_ASHLAR);
		bridges += homeStyle == 1 ? 1 : 2;
		if (homeStyle == 2)
		{
			// A slip between two short piers. Both keep their own bridge.
			fill({b.x + 10, b.y + 27, 4, 5}, WATER);
		}
		fill({b.x + 23, b.y + 10, 3, 7}, GRASS);
		for (int f = 0; f < 3; ++f)
			stock({b.x + 23, b.y + 10 + 2 * f, 2, 2}, CHERRY + f);
		masonry(b.x + 1, b.y + 13);
		masonry(b.x + 22, b.y + 28);
		if (homeStyle == 0)
			return;
		for (int v = 0; v < b.h; ++v)
			for (int u = 0; u < b.w; ++u)
			{
				int a = index(b.x + u, b.y + v);
				int other = index(b.x + (homeStyle == 1 ? b.w - 1 - u : u),
								  b.y + (homeStyle == 2 ? b.h - 1 - v : v));
				if (a < other)
					std::swap(terrain[a], terrain[other]);
			}
		for (size_t k = first; k < deposits.size(); ++k)
		{
			auto &d = deposits[k];
			if (homeStyle == 1)
				d.x = 2 * b.x + b.w - 2 - d.x;
			else
				d.y = 2 * b.y + b.h - 2 - d.y;
		}
	}

	// A rectangular market, a stepped square, terraces or uneven broken corners.
	// Keep continuous axial landings all the way from the water into the green.
	void plaza(Rect b, int style, GenerationContext &context)
	{
		for (int y = 0; y < b.h; ++y)
		{
			int edge = std::min(y, b.h - 1 - y);
			int inset = style == 1   ? std::max(0, 3 - edge / 4) * 3
						: style == 2 ? std::max(0, 2 - edge / 6) * 5
									 : 0;
			fill({b.x + inset, b.y + y, b.w - 2 * inset, 1}, SLATE_ASHLAR);
			if (edge >= 3)
				fill({b.x + inset + 3, b.y + y, b.w - 2 * inset - 6, 1}, GRASS);
		}
		for (int dx : {-1, 1})
			for (int dy : {-1, 1})
			{
				// Seed the green beside the landings, within reach of canal water.
				int x = b.cx() + dx * 5,
					y = b.cy() + dy * std::max(5, b.h / 2 - (b.w == 36 ? 9 : 8));
				if (style == 3)
				{
					const int cut = 4 + int(context.bounded("plaza-inlets", 5));
					fill({dx < 0 ? b.x : b.x + b.w - cut, dy < 0 ? b.y : b.y + b.h - cut, cut, cut},
						 WATER);
				}
				if (style == 2)
				{
					const int terrace = std::min(6, b.w / 2 - 13);
					fill({dx < 0 ? b.x + 3 : b.x + b.w - 3 - terrace, b.cy() + dy * 5, terrace, 2},
						 SLATE_ASHLAR);
				}
				stock({x - 1, y - 1, 3, 3}, WHEAT);
			}
		fill({b.cx() - 2, b.y, 5, b.h}, SCREE);
		fill({b.x, b.cy() - 2, b.w, 5}, SCREE);
	}

	// Size changes productive soil on a fixed island so a size change cannot
	// move the next garden, change the canal network or weaken a starting kit.
	int court(Rect b, int size, bool timber)
	{
		gardens.push_back(b);
		fill(b, SLATE_ASHLAR);
		fill({b.x, b.y, 3, b.h - 4}, RIDGE_ROCK);
		fill({b.x + b.w - 3, b.y + 4, 3, b.h - 4}, RIDGE_ROCK);
		const int depth = b.h - 4 - 2 * (3 - size);
		const int width = b.w - 6;
		Rect soil{b.x + 3, b.cy() - depth / 2, width, depth};
		fill(soil, GRASS);
		int wood = timber ? width / 3 : width / 4;
		stock({soil.x, soil.y, width - wood - 2, std::min(depth - 1, 3 + size)}, WHEAT);
		stock({soil.x + width - 1 - wood, soil.y + depth - 1 - std::min(depth - 1, 2 + size), wood,
			   std::min(depth - 1, 2 + size)},
			  WOOD);
		return (width - 1) * (depth - 1);
	}
};

struct Planner
{
	City &city;
	GenerationContext &context;
	int flood, ruin, complexity;
	int breachX, breachY;
	int distance(Rect b) const
	{
		const auto &t = city.t;
		int i = city.index(b.cx(), b.cy());
		return std::abs(t.offsetX(breachX, t.remainderX(i))) +
			   std::abs(t.offsetY(breachY, i / t.w));
	}
	std::vector<Rect> lots, blocks;
	// Split each surviving district in quarters. Leave occasional whole blocks,
	// or lose a corner to the sea. Only bridge the finest lanes.
	void divide(Rect b, int width)
	{
		if (width < 3 || std::min(b.w, b.h) < width + 7)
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
		++city.splits;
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
		// The flood breach leaves neighbouring quays in worse repair.
		const int risk =
			(distance(b) < std::min(city.t.w, city.t.h) / 3 ? ruin * 3 / 2 : ruin * 3 / 4) /
			(width >= 12 ? 3 : 1);
		const int missing = context.bounded("collapse", 100) < unsigned(risk)
								? int(context.bounded("collapse", 4))
								: -1;
		const bool merge =
			width <= 4 && missing < 0 &&
			context.bounded("merge", 100) < unsigned((3 - complexity) * 35 + ruin / 5);
		const bool avenue = width <= 4 && complexity == 1 && context.bounded("avenues", 2) == 0;
		if (avenue)
		{
			// Two longer blocks with a single crossing.
			divide({b.x, b.y, b.w, c}, 0);
			divide({b.x, b.y + c + lane, b.w, b.h - c - lane}, 0);
			city.fill({b.cx() - 1, b.y + c, 3, lane}, SLATE_ASHLAR);
			++city.bridges;
			city.merged += 2;
			return;
		}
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
		// Lose connected stretches of waterfront first. Keep the tie break seeded.
		context.shuffle(blocks.begin(), blocks.end(), "subsidence");
		std::stable_sort(blocks.begin(), blocks.end(),
						 [&](Rect a, Rect b) { return distance(a) < distance(b); });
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
									[&](Rect area)
									{
										return area.overlaps(
											{x % std::max(t.w, t.h), y % std::min(t.w, t.h), 1, 1});
									}))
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
		if (sunk || std::min(t.w, t.h) == 128)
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

// Put the same paired district on opposing sides of the plaza. On a square
// the entire scheme can turn a quarter turn. A sideways offset skews the
// approaches without pulling one pair closer to the green than its opposite.
std::vector<Rect> districts(GenerationContext &context, int w, int h, int side, int spacing)
{
	const int teams = context.request.nbTeams;
	std::vector<Rect> pairs;
	auto pairAt = [&](int x, int y) { pairs.push_back({w / 2 + x - 29, h / 2 + y - 16, 58, 32}); };
	auto range = [&](int lo, int hi)
	{
		int step = (hi - lo + 1) / 3;
		// Favour a shorter swim to the central fields on the normal setting.
		int offset = spacing == 2 ? step / 2 : (spacing - 1) * step;
		return lo + offset + int(context.bounded("setback", step));
	};
	int sign = context.bounded("facing", 2) ? 1 : -1;
	if (teams == 8)
	{
		const int dx = range(side / 2 + 35, std::min(w / 2 - 33, h));
		if (h >= 256 && context.bounded("compass", 2))
		{
			int dy = range(side / 2 + 22, h / 2 - 21);
			pairAt(dx, 0);
			pairAt(-dx, 0);
			pairAt(0, dy);
			pairAt(0, -dy);
		}
		else
		{
			int dy = range(23, h / 2 - 21);
			for (int sx : {-1, 1})
				for (int sy : {-1, 1})
					pairAt(sx * dx, sy * dy);
		}
	}
	else
	{
		int dx, dy;
		if (w > h)
		{
			dx = range(side / 2 + 35, std::min(w / 2 - 33, h));
			dy = int(context.bounded("skew", std::min(side / 2 + 35, h / 2 - 19))) * sign;
		}
		else
		{
			dy = range(side / 2 + 20, h / 2 - 19);
			dx = int(context.bounded("skew", std::min(side / 2 + 20, w / 2 - 32))) * sign;
		}
		pairAt(dx * sign, dy * sign);
		if (teams == 4)
			pairAt(-dx * sign, -dy * sign);
	}
	return pairs;
}

// Stagger the rows independently of the garden sites.
// The row offset wraps on the city grid.
void streets(Planner &plan, int w, int h, int pitch, int gap, int mainWidth, int pattern)
{
	auto &context = plan.context;
	int phase = int(context.bounded("grid-phase", pitch));
	int shift = int(context.bounded("grid-shift", pitch));
	for (int y = 0; y < h; y += pitch)
	{
		int row = y / pitch;
		int offset = pattern == 1 ? row % 2 * pitch / 2 : pattern == 2 ? row * pitch / 4 : 0;
		for (int x = 0; x < w; x += pitch)
		{
			// Alternating long wharves and narrow alleys in the dockyards.
			int extra = pattern == 2 && pitch >= 64 ? pitch / 4 : 0;
			int column = x / pitch;
			int left = x + phase + offset + (column % 2 ? extra : 0);
			int width = pitch + (column % 2 ? -extra : extra);
			int sx = int(context.bounded("districts", 5)) - 2;
			int sy = int(context.bounded("districts", 5)) - 2;
			plan.divide({left + gap / 2 + sx, y + shift + gap / 2 + sy, width - gap, pitch - gap},
						mainWidth / 2);
		}
	}
	// The old city has a rectangular belt canal around its inner wards.
	if (pattern == 3)
	{
		const int radius = h * 3 / 8;
		const int lane = gap / 2;
		for (int side : {-1, 1})
		{
			plan.city.fill({w / 2 - radius, h / 2 + side * radius - lane / 2, 2 * radius, lane},
						   WATER);
			plan.city.fill({w / 2 + side * radius - lane / 2, h / 2 - radius, lane, 2 * radius},
						   WATER);
		}
	}
}

// Draw a new expansion route for each wing. Try the waterfront, behind
// the rear quay and the outside flank in seed order. All courts have a
// moat, even where a reserved plot straddles a previous street.
void gardens(Planner &plan, const std::vector<Rect> &pairs, std::vector<Rect> &reserved, int w,
			 int h, int pitch, int court, const SunkenQuarterOptions &options)
{
	auto &context = plan.context;
	auto &city = plan.city;
	auto free = [&](Rect b)
	{
		return b.x >= 2 && b.y >= 2 && b.x + b.w <= w - 2 && b.y + b.h <= h - 2 &&
			   std::none_of(reserved.begin(), reserved.end(),
							[&](Rect a) { return a.overlaps(b); }) &&
			   std::none_of(plan.lots.begin(), plan.lots.end(),
							[&](Rect a) { return a.margin(4).overlaps(b); });
	};
	for (Rect b : pairs)
		for (int sign : {-1, 1})
		{
			int gap = 5 + int(context.bounded("crossing", 9));
			int skew = int(context.bounded("landing", 11)) - 5;
			int x = b.cx() + sign * 16 + skew - court / 2;
			std::array<Rect, 3> choices = {{{x, b.y - court - gap, court, court},
											{x, b.y + b.h + gap, court, court},
											{b.cx() + sign * (29 + gap + court / 2) - court / 2,
											 b.cy() + skew - court / 2, court, court}}};
			context.shuffle(choices.begin(), choices.end(), "routes");
			for (Rect c : choices)
				if (free(c))
				{
					plan.lots.push_back(c);
					break;
				}
		}
	const int nearby = int(plan.lots.size());
	std::vector<Rect> plots;
	for (int y = 0; y < h; y += pitch)
		for (int x = 0; x < w; x += pitch)
			plots.push_back({x, y, pitch, pitch});
	context.shuffle(plots.begin(), plots.end(), "garden-sites");
	for (Rect plot : plots)
		for (int attempt = 0; attempt < 6; ++attempt)
		{
			int x = plot.x + 2 + int(context.bounded("courts", pitch - court - 3));
			int y = plot.y + 2 + int(context.bounded("courts", pitch - court - 3));
			Rect lot{x, y, court, court};
			if (free(lot))
			{
				plan.lots.push_back(lot);
				break;
			}
		}
	const int optional = int(plan.lots.size()) - nearby;
	const int count = nearby + (optional * options.gardens + 50) / 100;
	for (int k = 0; k < count; ++k)
		reserved.push_back(plan.lots[k].margin(2));
	// Remove masonry before overpainting its footprint with crop land.
	std::erase_if(city.deposits,
				  [&](Deposit d)
				  {
					  return std::any_of(reserved.begin(), reserved.end(), [&](Rect b)
										 { return b.overlaps({d.x % w, d.y % h, 2, 2}); });
				  });
	for (Rect b : reserved)
		city.fill(b, WATER);
	int soil = 0;
	for (int k = 0; k < count; ++k)
		soil += city.court(plan.lots[k], options.size, context.bounded("garden-crop", 3) == 0);
	context.telemetry.measure("sunken-quarter.gardens.nearby", nearby);
	context.telemetry.measure("sunken-quarter.gardens.available", plan.lots.size());
	context.telemetry.measure("sunken-quarter.gardens.actual", count);
	context.telemetry.measure("sunken-quarter.gardens.soil", soil);
}

City design(GenerationContext &context)
{
	const auto &r = context.request;
	City city(r);
	const int w = std::max(city.t.w, city.t.h), h = std::min(city.t.w, city.t.h);
	const int levels = std::min(r.wDec, r.hDec) - 5;
	const SunkenQuarterOptions options(r);
	const int pitch = 1 << (levels + 3);
	const int mainWidth = levels == 2 ? 8 : 3 << (levels - 1);
	const int gap = mainWidth + options.flood * mainWidth / 4;
	const int court = levels == 2 ? 14 : 18;
	const int side = levels == 2 ? 36 : levels == 3 ? 48 : 72;
	const int pattern = context.bounded("plan", 4);
	const int plazaStyle = context.bounded("plaza", 4);
	city.homeStyle = context.bounded("house", 3);
	if (w == h)
		city.transpose = context.bounded("axis", 2) != 0;
	const int trim = plazaStyle == 0 ? side / 6 : 0;
	Rect plaza{(w - side) / 2, (h - side) / 2 + trim, side, side - 2 * trim};
	const auto pairs = districts(context, w, h, side, options.spacing);
	std::vector<Rect> reserved{plaza.margin(4)};
	for (Rect b : pairs)
		reserved.push_back(b.margin(5));
	int breachX = context.bounded("breach", city.t.w);
	int breachY = context.bounded("breach", city.t.h);
	Planner plan{city, context, options.flood, options.ruin, options.complexity, breachX, breachY,
				 {},   {}};
	streets(plan, w, h, pitch, gap, mainWidth, pattern);
	gardens(plan, pairs, reserved, w, h, pitch, court, options);
	city.plaza(plaza, plazaStyle, context);
	for (Rect b : pairs)
	{
		city.home({b.x, b.y, 27, b.h});
		city.home({b.x + 31, b.y, 27, b.h});
		for (int dy : {6, 15})
			city.fill({b.x + 27, b.y + dy, 4, 4}, SLATE_ASHLAR);
		city.bridges += 2;
	}
	plan.floodBlocks(reserved);
	dealStarts(context, city.homes);
	context.telemetry.measure("sunken-quarter.plan", pattern);
	context.telemetry.measure("sunken-quarter.plaza", plazaStyle);
	context.telemetry.measure("sunken-quarter.home", city.homeStyle);
	context.telemetry.measure("sunken-quarter.setback", std::max(std::abs(pairs[0].cx() - w / 2),
																 std::abs(pairs[0].cy() - h / 2)));
	context.telemetry.measure("sunken-quarter.levels", levels);
	context.telemetry.measure("sunken-quarter.canal.width", gap);
	context.telemetry.measure("sunken-quarter.blocks.split", city.splits);
	context.telemetry.measure("sunken-quarter.blocks.lost", city.lost);
	context.telemetry.measure("sunken-quarter.blocks.merged", city.merged);
	context.telemetry.measure("sunken-quarter.bridges.drawn", city.bridges);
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
				tiles[city.homeTile(b, x - b.x, y - b.y)] = 1;
		return tiles;
	};
	auto anchor = [&](int k)
	{
		Rect b = city.homes[k];
		int i = city.homeTile(b, city.homeStyle == 1 ? 14 : 10, city.homeStyle == 2 ? 17 : 13);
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
		if (walk[city.homeTile(home, 6, 28)] != walk[start])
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
		2,
		false,
		{GeneratorControl{"flood-level", "Flood level", 1, 3, 1, 2, ControlGroup::Terrain}
			 .withSearchRange(1, 3),
		 GeneratorControl{"garden-density", "Garden density", 25, 100, 25, 50, ControlGroup::Layout}
			 .withSearchRange(25, 75),
		 GeneratorControl{"ruin-density", "Ruin density", 0, 80, 10, 40, ControlGroup::Layout}
			 .withSearchRange(20, 60),
		 GeneratorControl{"canal-complexity", "Canal complexity", 1, 3, 1, 2, ControlGroup::Terrain}
			 .withSearchRange(1, 3),
		 GeneratorControl{"district-spacing", "District spacing", 1, 3, 1, 2, ControlGroup::Layout}
			 .withSearchRange(1, 3),
		 GeneratorControl{"garden-size", "Garden size", 1, 3, 1, 2, ControlGroup::Layout}
			 .withSearchRange(1, 3)},
		generate,
		true,
		validateRequest,
		validateWorld,
		{"terrain:urban", "style:expansion", "water:dominant", "land:shared-islands",
		 "access:swimming", "homes:open", "center:open-ground", "fruit:home", "vegetation:barren",
		 "economy:scarce-wheat", "economy:scarce-wood", "layout:recursive", "feature:canals",
		 "feature:bridges", "feature:farmland", "feature:roads"}};
}
