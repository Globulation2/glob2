// SPDX-License-Identifier: GPL-3.0-or-later
#include "EmojiGenerator.h"
#include "EmojiGlyphs.h"
#include "Drawing.h"
#include "FertilityField.h"
#include "GenerationWorld.h"
#include "GenerationContext.h"
#include "Homes.h"
#include "LatticeNoise.h"
#include "Morphology.h"
#include "Pipeline.h"
#include "Planting.h"
#include "Room.h"
#include "Roads.h"
#include "Topology.h"
#include "Sketch.h"
#include "HeightFieldLooks.h"
#include "Climates.h"
#include "TerrainGroupTable.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
using namespace MapGeneration;

// Emoji 2.0: a full-colour character on an island in a round lagoon at the middle of the map, a
// paved ring road round the lagoon, boardwalk bridges onto the character, and identical homes in
// the country outside the ring. The character is drawn from the glyph table (EmojiGlyphs) in its
// own palette of terrain looks; each look is also a rule, so the design is drawn in the canonical
// terrain of each look's group, measured and settled there, and painted last.
namespace
{
constexpr int kMinimumBuildingOrigins = 32;
constexpr int kHomeWheat = 48, kHomeWood = 48;
// Shares of the map's width and of the character's radius. The lagoon leaves about ten tiles of
// water beyond a full-radius silhouette at 256; the bank is the lagoon's beach; the road rings both.
constexpr double kGlyphShare = 0.24, kLagoon = 1.22, kBank = 1.25, kRoad = 1.34;
// Prize islets: grass beside every bridge, fruit on its clockwise side and stone on the other, so
// every character is worth crossing to whatever its own ground can hold (barren, paved, sand and
// ice ground take no deposit). At least kIsletWater tiles of lagoon stay either side of an islet.
constexpr double kIsletLeast = 3, kIsletMost = 6, kIsletWater = 2.5;
constexpr int kIsletStone = 5;
// Wild ponds in the country between the homes, so the hinterland is not dry.
constexpr double kWildPond = 6;
// A home: open grass this far round the swarm, a paved core for the town, and a pond a short walk
// along the map's one facing, with the kit planted round it.
constexpr double kHomeRadius = 16, kHomeCore = 6, kHomePond = 4.5, kPondWalk = 10.5;

// The canonical terrain of a look's rule group: what every shared helper and check reads.
TerrainType mechanicOf(TerrainType look)
{
	switch (terrainGroup(look))
	{
	case TerrainGroup::Grass: return GRASS;
	case TerrainGroup::Sand: return SAND;
	case TerrainGroup::Barren: return DIRT;
	case TerrainGroup::Paths: return TRAIL;
	case TerrainGroup::Rough: return MUD;
	case TerrainGroup::Fertile: return LOAM;
	case TerrainGroup::Ice: return ICE;
	case TerrainGroup::Lava: return LAVA;
	case TerrainGroup::Ridges: return RIDGE_ROCK;
	case TerrainGroup::Obstacles: return CLIFFS;
	case TerrainGroup::DeepWater: return DEEP_WATER;
	default: return look;
	}
}
// The palette's look for a rule group, or `otherwise` when it draws nothing in that group: the
// bank, the road and the country take the character's own sand, paving and grass, so the map
// keeps one look per group.
TerrainType lookFor(const Emoji::Palette &p, TerrainGroup group, TerrainType otherwise)
{
	for (TerrainType look : {p.body, p.rim, p.ink, p.accent})
		if (terrainGroup(look) == group)
			return look;
	return otherwise;
}
struct Layout
{
	Torus t{1, 1};
	/// Canonical terrain per vertex, and the look painted over it (0 for none).
	TerrainSketch mechanics, looks;
	/// The home each tile belongs to, or -1.
	std::vector<int> homeOf;
	std::vector<ShapePoint> homes, ponds;
	std::vector<MapGeneratorPoint> swarms;
	/// Prize islets: their middles, and each tile's islet (index + 1; 0 for none). Even are fruit.
	std::vector<ShapePoint> islets;
	std::vector<int> isletOf;
	double axis = 0;
	std::string failure;
};

Layout design(const GenerationRequest &request, GenerationContext &context)
{
	const EmojiOptions o(request);
	Layout L;
	L.t = {1 << request.wDec, 1 << request.hDec};
	const Torus &t = L.t;
	const int teams = request.nbTeams;
	if (t.w != t.h || t.w < 256 || teams > 8)
	{
		L.failure = "Emoji needs a square map of at least 256 tiles and at most 8 colonies.";
		return L;
	}
	const double cx = t.w / 2.0, cy = t.h / 2.0, radius = kGlyphShare * t.w;
	const int character = o.character == 0
							  ? int(context.bounded("emoji-character", Emoji::glyphCount()))
							  : o.character - 1;
	const Emoji::Palette &palette = Emoji::glyph(character).palette;
	const TerrainType sandLook = lookFor(palette, TerrainGroup::Sand, PALE_SAND),
					  roadLook = lookFor(palette, TerrainGroup::Paths, SANDSTONE),
					  grassLook = lookFor(palette, TerrainGroup::Grass, GRASS);
	const auto layers = Emoji::glyphLayers(t, character, radius);
	const auto lookOf = [&](Emoji::GlyphLayer layer)
	{
		return layer == Emoji::GlyphLayer::Body	  ? palette.body
			   : layer == Emoji::GlyphLayer::Rim  ? palette.rim
			   : layer == Emoji::GlyphLayer::Ink  ? palette.ink
												  : palette.accent;
	};
	L.mechanics.assign(t.size(), GRASS);
	L.looks.assign(t.size(), 0);
	L.homeOf.assign(t.size(), -1);
	L.isletOf.assign(t.size(), 0);
	for (int i = 0; i < t.size(); ++i)
	{
		const double d = std::hypot(t.remainderX(i) - cx, i / t.w - cy);
		if (layers[i] != Emoji::GlyphLayer::None)
		{
			L.looks[i] = lookOf(layers[i]);
			L.mechanics[i] = mechanicOf(TerrainType(L.looks[i]));
		}
		else if (d <= kLagoon * radius)
			L.mechanics[i] = WATER;
		else if (d <= kBank * radius)
		{
			L.mechanics[i] = SAND;
			L.looks[i] = sandLook;
		}
	}
	// Homes stand evenly round the ring, halfway between the road and the map's seam along their
	// own ray, so the square's corners give the diagonal homes their extra depth.
	const double phase = (context.bounded("emoji-homes", 16) + 0.5) / 16 * 2 * kPi / teams;
	L.axis = context.bounded("emoji-facing", 4) * kPi / 2;
	const double roadRadius = kRoad * radius;
	std::vector<unsigned char> road(t.size(), 0), deck(t.size(), 0);
	strokePath(road, t, arcPath(cx, cy, roadRadius, 0, 2 * kPi, 1.5), 1, true);
	for (int k = 0; k < teams; ++k)
	{
		const double a = phase + 2 * kPi * k / teams;
		const double seam = (t.w / 2.0) / std::max(std::abs(std::cos(a)), std::abs(std::sin(a)));
		const ShapePoint site = polarPoint(cx, cy, (roadRadius + seam) / 2, a);
		if ((roadRadius + seam) / 2 - kHomeRadius < roadRadius + 4)
			L.failure = "Emoji has no room for homes outside its ring road; use a larger map.";
		for (const auto &other : L.homes)
			if (std::hypot(t.offsetX(int(other.x), int(site.x)), t.offsetY(int(other.y), int(site.y))) <
				2 * kHomeRadius + 4)
				L.failure = "Emoji cannot separate this many colonies; use fewer colonies or a larger map.";
		L.homes.push_back(site);
		L.ponds.push_back(polarPoint(site.x, site.y, kPondWalk, L.axis));
		L.swarms.push_back(MapGeneratorPoint(int(std::lround(site.x)) - 2, int(std::lround(site.y)) - 2));
		// A paved spur from the home's edge to the ring road.
		const ShapePoint from = polarPoint(cx, cy, (roadRadius + seam) / 2 - kHomeCore, a),
						 to = polarPoint(cx, cy, roadRadius, a);
		strokePath(road, t, {{from.x, from.y, 1.5}, {to.x, to.y, 1.5}});
	}
	if (!L.failure.empty())
		return L;
	// Bridges are keyed to the homes: every colony has one at its own spur, and the crossings
	// setting adds the same number between each pair of neighbours.
	const int perHome = std::max(1, int(std::lround(double(o.crossings) / teams)));
	int placed = 0;
	for (int j = 0; j < teams * perHome; ++j)
	{
		const double a = phase + 2 * kPi * j / (teams * perHome);
		// Inward from the road to the first of the character's ground a unit can stand on.
		double landing = -1;
		for (double r = roadRadius; r >= 0.15 * radius && landing < 0; r -= 0.5)
		{
			const ShapePoint p = polarPoint(cx, cy, r, a);
			const int i = t.at(int(std::lround(p.x)), int(std::lround(p.y)));
			if (layers[i] != Emoji::GlyphLayer::None &&
				terrainGroup(TerrainType(L.mechanics[i])) != TerrainGroup::Lava)
				landing = r;
		}
		if (landing < 0)
			continue;
		++placed;
		const ShapePoint from = polarPoint(cx, cy, roadRadius, a),
						 to = polarPoint(cx, cy, landing - 1, a);
		strokePath(deck, t, {{from.x, from.y, 2}, {to.x, to.y, 2}});
		// An islet either side, as big as the lagoon is wide there, touching the deck.
		for (int side : {1, -1})
		{
			double reach = kIsletMost, middle = 0;
			ShapePoint centre{};
			// The islet's ray depends on its size and its size on the water along its ray: settle
			// both in a few rounds.
			for (int round = 0; round < 3; ++round)
			{
				middle = (kLagoon * radius + landing) / 2;
				const double b = a + side * (reach + 2) / middle;
				double inner = 0.15 * radius;
				for (double r = kLagoon * radius; r >= inner; r -= 0.5)
				{
					const ShapePoint p = polarPoint(cx, cy, r, b);
					if (layers[t.at(int(std::lround(p.x)), int(std::lround(p.y)))] !=
						Emoji::GlyphLayer::None)
						inner = r;
				}
				middle = (kLagoon * radius + inner) / 2;
				reach = std::min(kIsletMost, (kLagoon * radius - inner) / 2 - kIsletWater);
				centre = polarPoint(cx, cy, middle, a + side * (reach + 2) / middle);
			}
			if (reach < kIsletLeast)
				continue;
			L.islets.push_back(centre);
			// Odd entries are the stone side: keep the pairing when one side has no room.
			if (side < 0 && L.islets.size() % 2)
				L.islets.push_back(centre);
			for (int dy = -int(reach) - 1; dy <= int(reach) + 1; ++dy)
				for (int dx = -int(reach) - 1; dx <= int(reach) + 1; ++dx)
				{
					const int x = int(std::lround(centre.x)) + dx, y = int(std::lround(centre.y)) + dy,
							  i = t.at(x, y);
					if (std::hypot(x - centre.x, y - centre.y) <= reach && L.mechanics[i] == WATER)
					{
						L.mechanics[i] = GRASS;
						L.isletOf[i] = int(L.islets.size());
					}
				}
		}
		// Keep fruit on even entries when the stone side had no room.
		if (L.islets.size() % 2)
			L.islets.push_back(L.islets.back());
	}
	for (int i = 0; i < t.size(); ++i)
	{
		if (layers[i] != Emoji::GlyphLayer::None || !(road[i] || deck[i]))
			continue;
		const bool wet = L.mechanics[i] == WATER;
		if (wet && !deck[i])
			continue;
		L.mechanics[i] = TRAIL;
		// One paving per map, a bridge excepted.
		L.looks[i] = wet ? BOARDWALK : roadLook;
	}
	for (int k = 0; k < teams; ++k)
	{
		const ShapePoint site = L.homes[k], pond = L.ponds[k];
		for (int dy = -int(kHomeRadius) - 1; dy <= int(kHomeRadius) + 1; ++dy)
			for (int dx = -int(kHomeRadius) - 1; dx <= int(kHomeRadius) + 1; ++dx)
			{
				const int x = int(std::lround(site.x)) + dx, y = int(std::lround(site.y)) + dy, i = t.at(x, y);
				if (std::hypot(x + 0.5 - site.x, y + 0.5 - site.y) <= kHomeRadius)
					L.homeOf[i] = k;
				if (std::hypot(x - pond.x, y - pond.y) <= kHomePond)
				{
					L.mechanics[i] = WATER;
					L.looks[i] = 0;
				}
			}
		paveCore(L.mechanics, t, site.x, site.y, kHomeCore, [&](int i) { return L.homeOf[i] == k; });
	}
	// Wild ponds between the homes, at least four round the ring.
	const int perGap = teams >= 4 ? 1 : teams == 3 ? 2 : 4 / teams;
	int wildPonds = 0;
	for (int j = 0; j < teams * perGap; ++j)
	{
		const double a = phase + 2 * kPi * (j + 0.5) / (teams * perGap);
		const double seam = (t.w / 2.0) / std::max(std::abs(std::cos(a)), std::abs(std::sin(a)));
		const ShapePoint pond = polarPoint(cx, cy, (roadRadius + seam) / 2, a);
		bool clear = true;
		for (const auto &home : L.homes)
			clear &= std::hypot(t.offsetX(int(home.x), int(pond.x)), t.offsetY(int(home.y), int(pond.y))) >=
					 kHomeRadius + kWildPond + 4;
		if (!clear)
			continue;
		++wildPonds;
		for (int dy = -int(kWildPond) - 1; dy <= int(kWildPond) + 1; ++dy)
			for (int dx = -int(kWildPond) - 1; dx <= int(kWildPond) + 1; ++dx)
			{
				const int x = int(std::lround(pond.x)) + dx, y = int(std::lround(pond.y)) + dy, i = t.at(x, y);
				if (std::hypot(x - pond.x, y - pond.y) <= kWildPond && L.mechanics[i] == GRASS)
					L.mechanics[i] = WATER;
			}
	}
	for (int i = 0; i < t.size(); ++i)
		if (!L.looks[i])
			L.looks[i] = L.mechanics[i] == TRAIL   ? roadLook
						 : L.mechanics[i] == GRASS ? (grassLook == GRASS ? 0 : grassLook)
												   : 0;
	context.telemetry.choice("emoji.character", Emoji::glyph(character).name);
	context.telemetry.choice("emoji.mode", "monument");
	context.telemetry.measure("emoji.radius-tiles", radius);
	context.telemetry.measure("emoji.crossings.requested", o.crossings);
	context.telemetry.measure("emoji.crossings.placed", placed);
	context.telemetry.measure("emoji.islets.placed", L.islets.size());
	context.telemetry.measure("emoji.country.ponds", wildPonds);
	context.telemetry.measure("emoji.homes.phase-radians", phase);
	context.telemetry.measure("emoji.homes.facing-radians", L.axis);
	return L;
}

bool generate(GenerationWorld &game, GenerationContext &context)
{
	context.stage = "emoji layout";
	const EmojiOptions o(context.request);
	const Layout L = design(context.request, context);
	if (!L.failure.empty())
	{
		context.detail = L.failure;
		return false;
	}
	const Torus &t = L.t;
	const int teams = context.request.nbTeams;
	GenerationMap &map = game.map;
	// Canonical terrain first: every placement and repair below reads the rules, not the looks.
	writeVertices(map, L.mechanics);
	const auto fertility = Fertility::forMap(map, false);
	context.stage = "emoji homes";
	for (int k = 0; k < teams; ++k)
		game.addTeam();
	const auto homeGround = [&](int k)
	{
		std::vector<unsigned char> ground(t.size(), 0);
		for (int i = 0; i < t.size(); ++i)
			ground[i] = L.homeOf[i] == k && map.terrainPropertiesAt(t.remainderX(i), i / t.w).buildable;
		return ground;
	};
	if (!settleColonies(game, context, "emoji-starts", homeGround, [&](int k) { return L.swarms[k]; }))
		return false;
	const auto reserved = swarmSurroundings(t, context);
	for (int k = 0; k < teams; ++k)
	{
		const auto eligible = [&](int i)
		{ return L.homeOf[i] == k && !reserved[i] && clearGround(map, t.remainderX(i), i / t.w); };
		// Wheat and wood either side of the pond, stone beyond it: the same kit in the same frame
		// at every home, since every home is a translation of the others.
		const KitFrame frame{int(std::lround(L.ponds[k].x)), int(std::lround(L.ponds[k].y)), L.axis};
		plantKit(map, t, context,
				 {frame.at(-2, -8, 8), frame.at(-2, 8, 8), frame.at(9, 0, 6), kHomeWheat, kHomeWood, 2},
				 eligible);
	}
	context.stage = "emoji country";
	const auto patch = periodicNoise(t.w, t.h, 10, context.stream("emoji-fields"));
	const auto split = periodicNoise(t.w, t.h, 6, context.stream("emoji-crops"));
	furnishGround(
		map, t, context, fertility,
		[&](int i)
		{ return L.homeOf[i] < 0 && !L.isletOf[i] && clearGround(map, t.remainderX(i), i / t.w); },
		[&](int i) { return float(patch[i]); }, [&](int i) { return split[i]; },
		[&](int area)
		{
			return GroundAmounts{
				int(scaledCount(area / 16, o.wheat)), int(scaledCount(area / 24, o.wood)),
				int(scaledCount(area / 900, o.stone)), int(scaledCount(area / 1100, o.fruit))};
		},
		"emoji-quarries", "emoji-orchards");
	// The prizes: a fruit grove on each bridge's clockwise islet, a stone heap on the other.
	int groves = 0, heaps = 0;
	for (int k = 0; k < int(L.islets.size()); ++k)
	{
		const int x = int(std::lround(L.islets[k].x)), y = int(std::lround(L.islets[k].y));
		const auto onIslet = [&](int i)
		{ return L.isletOf[i] == k + 1 && clearGround(map, t.remainderX(i), i / t.w); };
		const int seed = seedNear(t, x, y, int(kIsletMost), onIslet);
		if (seed < 0)
			continue;
		if (k % 2 == 0 && scaledCount(1, o.fruit) > 0)
			groves += placeResourceClump(map, context, {t.remainderX(seed), seed / t.w},
										 CHERRY + (k / 2) % 3, 1) > 0;
		if (k % 2 == 1 && scaledCount(1, o.stone) > 0)
			heaps += growPatch(map, t, seed, STONE, kIsletStone, onIslet) > 0;
	}
	context.telemetry.measure("emoji.islets.groves", groves);
	context.telemetry.measure("emoji.islets.stone-heaps", heaps);
	seedAlgae(map, context, t, "emoji-algae", o.algae, AlgaeBand::shallows(1, 6, 60));
	const auto units = unitTilesByTeam(map, teams);
	// Only deposits may be cleared. openRoad cannot paint a ford or edit any terrain corner.
	for (int k = 1; k < teams; ++k)
		if (!openRoad(map, t, units[0], tileMask(t, units[k])))
		{
			context.detail = "Colonies cannot connect over the emoji's roads.";
			return false;
		}
	secureStartingCrops(game, context, t);
	if (o.wheat != 100 || o.wood != 100 || o.stone != 100 || o.algae != 100 || o.fruit != 100)
		reopenCrampedStarts(game, context, {o.wheat, o.wood, o.stone, o.algae, o.fruit});
	// The looks last.
	writeLayeredTerrain(map, L.mechanics, L.looks);
	return true;
}

std::string validateWorld(const GenerationWorld &game, const GenerationContext &context)
{
	GenerationContext replay(context.request);
	const Layout L = design(context.request, replay);
	if (auto error = designMismatch(L, game.map, "emoji"); !error.empty())
		return error;
	const TerrainSketch designed = composeLooks(L.mechanics, L.looks);
	for (int i = 0; i < L.t.size(); ++i)
		if (game.map.vertexTerrainAt(L.t.remainderX(i), i / L.t.w) != designed[i])
			return "The emoji at (" + std::to_string(L.t.remainderX(i)) + ", " +
				   std::to_string(i / L.t.w) + ") is not as designed.";
	const auto anchors = buildAnchors(L.t, buildableTiles(game.map));
	const auto units = unitTilesByTeam(game.map, context.request.nbTeams);
	const auto open = walkableTiles(game.map);
	for (int k = 0; k < context.request.nbTeams; ++k)
	{
		const auto walk = floodFrom(L.t, tileMask(L.t, units[k]), open, 24);
		int room = 0;
		bool wheat = false, wood = false;
		for (int i : walk.visited)
		{
			room += anchors[i];
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					const int type =
						game.map.getResource(L.t.x(L.t.remainderX(i) + dx), L.t.y(i / L.t.w + dy)).type;
					wheat |= type == WHEAT;
					wood |= type == WOOD;
				}
		}
		if (room < kMinimumBuildingOrigins)
			return "Emoji home " + std::to_string(k) + " has only " + std::to_string(room) +
				   " building sites within 24 steps.";
		if (!wheat || !wood)
			return "Emoji home " + std::to_string(k) + " cannot reach both crops.";
	}
	return walkFromFirstColony(game.map, context.request.nbTeams, "emoji", "along the ring road")
		.error;
}
} // namespace
EmojiOptions::EmojiOptions(const GenerationRequest &r)
	: character(r.option("character")), outline(r.option("outline")), inverse(r.option("inverse")),
	  crossings(r.option("crossings")), wheat(r.option("wheat-amount")),
	  wood(r.option("wood-amount")), stone(r.option("stone-amount")),
	  algae(r.option("algae-amount")), fruit(r.option("fruit-amount"))
{
}
GeneratorDefinition emojiDefinition()
{
	// The choice lists follow the glyph table: Random, then every character in table order.
	std::vector<const char *> characterLabels{"Random"};
	std::vector<int> characterValues;
	for (int k = 0; k < Emoji::glyphCount(); ++k)
	{
		characterLabels.push_back(Emoji::glyph(k).label);
		characterValues.push_back(k + 1);
	}
	return {"emoji",
			34,
			"Emoji",
			14,
			false,
			{GeneratorControl::choice("character", "Emoji character", characterLabels, 0,
									  ControlGroup::Terrain)
				 .withSearchValues(characterValues),
			 GeneratorControl::choice("outline", "Emoji style", {"Random", "Outline", "Filled"}, 0,
									  ControlGroup::Terrain)
				 .withSearchValues({1, 2}),
			 GeneratorControl::choice("inverse", "Emoji terrain", {"Random", "Regular", "Inverse"},
									  0, ControlGroup::Terrain)
				 .withSearchValues({1, 2}),
			 GeneratorControl{"crossings", "Crossings", 2, 8, 2, 4, ControlGroup::Layout}
				 .withSearchRange(4, 8),
			 GeneratorControl::percentage("wheat-amount", "Wheat amount"),
			 GeneratorControl::percentage("wood-amount", "Wood amount"),
			 GeneratorControl::percentage("stone-amount", "Stone amount"),
			 GeneratorControl::percentage("algae-amount", "Algae amount"),
			 GeneratorControl::percentage("fruit-amount", "Fruit amount")},
			generate,
			true,
			designFailure<design>,
			validateWorld,
			{"terrain:novelty", "feature:novelty-shapes", "style:tight-building",
			 "fairness:repeated-wedge"}};
}
