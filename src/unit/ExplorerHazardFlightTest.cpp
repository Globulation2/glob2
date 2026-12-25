// SPDX-License-Identifier: GPL-3.0-or-later
// Exploring fliers on maps with terrain that burns them: flag patrols and free exploration
// must keep travelling instead of rocking between two tiles, and cross the hazard only
// for ground they cannot see otherwise.
#include "HeadlessGlobals.h"
#include "HeadlessGame.h"
#include "Building.h"
#include "GameGUI.h"
#include "Map.h"
#include "Team.h"
#include "Unit.h"
#include <BinaryStream.h>
#include <StreamBackend.h>
#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <random>
#include <set>
#include <string>
#include <cmath>
#include <utility>
#include <vector>

namespace
{
constexpr int CENTRE = 32;
bool burning(const Unit& unit) { return unit.owner->map->terrainPropertiesAt(unit.posX, unit.posY).airHealthQ8 < 0; }

struct LavaWorld : glob2test::HeadlessGame
{
	explicit LavaWorld(Uint32 seed = 4921)
		: HeadlessGame({.wDec = 6, .hDec = 6, .clearImmobile = true, .header = true, .seed = seed}) {}
	template <class Lava> void paint(Lava lava)
	{
		for (int y = -20; y <= 20; ++y)
			for (int x = -20; x <= 20; ++x)
				if (lava(x, y)) game.map.paintCell(CENTRE + x, CENTRE + y, LAVA);
	}
	// The game deletes a dead unit within the tick, so only its team can tell.
	bool alive(const Unit* unit) const
	{
		const auto* units = game.teams[0]->myUnits;
		return std::find(units, units + Unit::MAX_COUNT, unit) != units + Unit::MAX_COUNT;
	}
	Unit* assign(Building* flag, int x, int y)
	{
		auto* unit = addUnit(EXPLORER, x, y);
		REQUIRE(unit);
		flag->unitsWorking.push_back(unit);
		unit->subscriptionSuccess(flag, false, true, UnitJobPurpose::Explore);
		return unit;
	}
	Building* explorationFlag(int range)
	{
		auto* flag = addBuilding("explorationflag", CENTRE, CENTRE);
		REQUIRE(flag);
		flag->unitStayRange = range;
		return flag;
	}
};

// Step until the unit has moved `count` times, returning the tiles it entered.
// Only a trip to otherwise unseen ground may burn it.
std::vector<int> route(LavaWorld& world, Unit* unit, int count, int maxTicks, bool mayBurn = false)
{
	std::vector<int> tiles;
	int x = unit->posX, y = unit->posY;
	for (int tick = 0; tick < maxTicks && int(tiles.size()) < count; ++tick)
	{
		world.step(1);
		REQUIRE(world.alive(unit));
		if (unit->posX == x && unit->posY == y) continue;
		x = unit->posX;
		y = unit->posY;
		tiles.push_back(y * 64 + x);
		if (!mayBurn) CHECK_FALSE(burning(*unit));
	}
	return tiles;
}

// The longest run of consecutive moves that stays within `few` tiles.
int longestPacing(const std::vector<int>& tiles, size_t few)
{
	int longest = 0;
	for (size_t from = 0, to = 0; from < tiles.size(); ++from)
	{
		std::set<int> seen;
		for (to = from; to < tiles.size(); ++to)
		{
			seen.insert(tiles[to]);
			if (seen.size() > few) break;
		}
		longest = std::max(longest, int(to - from));
	}
	return longest;
}

// The share of the flag's range, in percent, that the team never saw.
int unseenPercent(const LavaWorld& world, int range)
{
	int all = 0, unseen = 0;
	for (int y = -range; y <= range; ++y)
		for (int x = -range; x <= range; ++x)
			if (x * x + y * y <= range * range)
			{
				++all;
				unseen += world.game.map.getExplored(CENTRE + x, CENTRE + y, 0) == 0;
			}
	return 100 * unseen / all;
}
}

TEST_SUITE("ExplorerHazardFlight")
{
	TEST_CASE("an explorer keeps touring the safe side of a flag cut by lava")
	{
		glob2test::HeadlessGlobals globals;
		struct Layout { const char* name; bool (*lava)(int, int); int distinct, extent; };
		// The fewest distinct tiles and the widest axis extent a patrol must cover.
		const Layout layouts[] = {
			{"shore beside the flag", [](int x, int) { return x >= 1; }, 20, 10},
			{"flag just inside", [](int x, int) { return x >= -2; }, 16, 8},
			{"river under the flag", [](int x, int) { return x >= -1 && x < 2; }, 20, 10},
			{"pool on the orbit", [](int x, int y) { return (x - 5) * (x - 5) + y * y <= 10; }, 24, 12},
			{"quadrant", [](int x, int y) { return x >= 0 && y >= 0; }, 24, 12},
		};
		for (const auto& layout : layouts)
			for (const int range : {8, 12})
			{
				CAPTURE(layout.name);
				CAPTURE(range);
				LavaWorld world;
				world.paint(layout.lava);
				auto* flag = world.explorationFlag(range);
				auto* unit = world.assign(flag, 14, 14);
				// The first look around crosses the lava for whatever no safe tile overlooks.
				for (int tick = 0; tick < 4000 || burning(*unit); ++tick)
				{
					world.step(1);
					REQUIRE(world.alive(unit));
					unit->hungry = unit->HUNGRY_MAX;
					unit->hp = unit->performance[HP];
				}
				CHECK(unseenPercent(world, range) <= 10);
				REQUIRE(unit->displacement == Unit::DIS_REMOVING_BLACK_AROUND);
				const auto tiles = route(world, unit, 120, 2400);
				REQUIRE(tiles.size() == 120);
				CHECK(unit->activity == Unit::ACT_FLAG);
				int minX = 64, maxX = 0, minY = 64, maxY = 0;
				for (const int tile : tiles)
				{
					const int x = tile % 64, y = tile / 64;
					CHECK(world.game.map.warpDistSquare(x, y, CENTRE, CENTRE) <= range * range);
					minX = std::min(minX, x); maxX = std::max(maxX, x);
					minY = std::min(minY, y); maxY = std::max(maxY, y);
				}
				CHECK(int(std::set<int>(tiles.begin(), tiles.end()).size()) >= layout.distinct);
				CHECK(std::max(maxX - minX, maxY - minY) >= layout.extent);
			}
	}

	TEST_CASE("lava elsewhere on the map leaves a flag's explorers circling it")
	{
		glob2test::HeadlessGlobals globals;
		for (const int range : {4, 8, 12})
			for (const auto& [startX, startY] : {std::pair{14, 14}, {50, 14}, {32, 50}, {12, 33}})
			{
				CAPTURE(range);
				CAPTURE(startX);
				CAPTURE(startY);
				LavaWorld world;
				world.game.map.paintCell(1, 1, LAVA);
				REQUIRE(world.game.map.hasAirRoutingConstraints());
				auto* unit = world.assign(world.explorationFlag(range), startX, startY);
				world.step(700);
				const auto tiles = route(world, unit, 120, 2400);
				REQUIRE(tiles.size() == 120);
				CHECK(unit->activity == Unit::ACT_FLAG);
				CHECK(std::set<int>(tiles.begin(), tiles.end()).size() >= 14);
				// Seen from the flag, it passes through all four quadrants.
				bool quadrants[4] = {};
				for (const int tile : tiles) quadrants[(tile % 64 > CENTRE) + 2 * (tile / 64 > CENTRE)] = true;
				CHECK(std::all_of(std::begin(quadrants), std::end(quadrants), [](bool seen) { return seen; }));
			}
	}

	TEST_CASE("a small flag inside a lava pool is circled from its shore")
	{
		glob2test::HeadlessGlobals globals;
		LavaWorld world;
		world.paint([](int x, int y) { return x * x + y * y <= 17; });
		auto* unit = world.assign(world.explorationFlag(4), 14, 14);
		world.step(1200); // Including one look into the pool.
		const auto tiles = route(world, unit, 120, 2400);
		REQUIRE(tiles.size() == 120);
		CHECK(unit->activity == Unit::ACT_FLAG);
		CHECK(unit->medical == Unit::MED_FREE);
		bool quadrants[4] = {};
		for (const int tile : tiles) quadrants[(tile % 64 > CENTRE) + 2 * (tile / 64 > CENTRE)] = true;
		CHECK(std::all_of(std::begin(quadrants), std::end(quadrants), [](bool seen) { return seen; }));
	}

	TEST_CASE("an explorer reaches its patrol from every side without rocking at the edge")
	{
		glob2test::HeadlessGlobals globals;
		bool (*const layouts[])(int, int) = {
			[](int x, int y) { return x >= -8 && x <= -2 && std::abs(y) < 8; },
			[](int x, int y) { return x * x + y * y >= 32 && x * x + y * y <= 64; },
			[](int x, int y) { return std::abs(x) <= 8 && std::abs(y) <= 8; },
			// No explorer could reach this flag's range and return, so none tries.
			[](int, int) { return true; },
		};
		const std::pair<int, int> starts[] = {{20, 0}, {18, 8}, {14, 14}, {8, 18}, {0, 20}, {-8, 18}, {-14, 14}, {-18, 8},
			{-20, 0}, {-18, -8}, {-14, -14}, {-8, -18}, {0, -20}, {8, -18}, {14, -14}, {18, -8}};
		for (size_t layout = 0; layout < std::size(layouts); ++layout)
			for (const auto& [x, y] : starts)
			{
				CAPTURE(layout);
				CAPTURE(x);
				CAPTURE(y);
				LavaWorld world;
				world.paint(layouts[layout]);
				auto* unit = world.assign(world.explorationFlag(8), CENTRE + x, CENTRE + y);
				std::vector<int> tiles;
				int burnt = 0;
				for (int tick = 0; tick < 1500; ++tick)
				{
					world.step(1);
					REQUIRE(world.alive(unit));
					burnt += tick >= 500 && burning(*unit); // Some start over the lava.
					unit->hungry = unit->HUNGRY_MAX;
					unit->hp = unit->performance[HP];
					const int tile = unit->posY * 64 + unit->posX;
					if (tiles.empty() || tiles.back() != tile) tiles.push_back(tile);
				}
				CHECK(tiles.size() > 100);
				CHECK(longestPacing(tiles, 4) <= 12);
				if (layout < 3) CHECK(unseenPercent(world, 8) <= 10);
				else CHECK(burnt == 0);
			}
	}

	// Health is never refilled here, so every needless burn shows.
	TEST_CASE("an explorer goes round a hazard whenever there is a way")
	{
		glob2test::HeadlessGlobals globals;
		// A slab across half the range, and a river whose only ford lies outside it.
		const auto slab = [](int x, int y) { return x >= -8 && x <= -2 && std::abs(y) < 8; };
		const auto river = [](int x, int y) { return (x >= 1 && x <= 5 && std::abs(y + 14) > 2) || x == 20; };
		for (const int layout : {0, 1})
			for (const bool seen : {true, false})
				for (int angle = 0; angle < 16; ++angle)
				{
					if (layout == 0 && !seen) continue; // The middle of the slab is worth a trip.
					CAPTURE(layout);
					CAPTURE(seen);
					CAPTURE(angle);
					LavaWorld world(4921 + angle);
					world.paint([&](int x, int y) { return layout ? river(x, y) : slab(x, y); });
					if (seen) world.game.map.setMapExploredByUnit(0, 0, 64, 64, 0);
					const double turn = angle * 0.3927;
					auto* unit = world.assign(world.explorationFlag(8), CENTRE + int(std::lround(18 * std::cos(turn))),
						CENTRE + int(std::lround(18 * std::sin(turn))));
					if (burning(*unit)) continue; // Started over the bank.
					const int before = unit->hp;
					for (int tick = 0; tick < 2500; ++tick)
					{
						world.step(1);
						REQUIRE(world.alive(unit));
						unit->hungry = unit->HUNGRY_MAX;
					}
					// Unseen lava too wide to overlook from its banks costs one short look.
					if (seen) CHECK(unit->hp == before);
					else CHECK(before - unit->hp <= 14);
				}
	}

	TEST_CASE("a free explorer does not cross a hazard for ground it has just seen")
	{
		glob2test::HeadlessGlobals globals;
		LavaWorld world;
		for (int y = 0; y < 64; ++y)
			for (int x = 0; x < 64; ++x)
				if ((x >= 33 && x <= 37) || x == 1) world.game.map.paintCell(x, y, LAVA);
		world.game.map.setMapExploredByUnit(0, 0, 64, 64, 0);
		auto* unit = world.addUnit(EXPLORER, 15, 32);
		REQUIRE(unit);
		for (int tick = 0; tick < 4000; ++tick)
		{
			world.step(1);
			REQUIRE(world.alive(unit));
			unit->hungry = unit->HUNGRY_MAX;
			CHECK_FALSE(burning(*unit));
		}
	}

	TEST_CASE("an explorer never starts a crossing it would not survive")
	{
		glob2test::HeadlessGlobals globals;
		for (const int width : {2, 5, 9})
		{
			CAPTURE(width);
			LavaWorld world;
			// Beyond the river lies most of the flag's far side; the widest is out of reach.
			for (int y = 0; y < 64; ++y)
				for (int x = 0; x < width; ++x) world.game.map.paintCell(CENTRE + x, y, LAVA);
			auto* unit = world.assign(world.explorationFlag(12), 14, 32);
			unit->hp = unit->trigHP + 4;
			const int before = unit->hp;
			for (int tick = 0; tick < 3000 && unit->activity == Unit::ACT_FLAG; ++tick)
			{
				world.step(1);
				REQUIRE(world.alive(unit));
				unit->hungry = unit->HUNGRY_MAX;
			}
			CHECK(unit->hp > 0);
			if (width == 9) CHECK(unit->hp >= before / 2);
		}
	}

	TEST_CASE("explorers keep moving in random hazards")
	{
		glob2test::HeadlessGlobals globals;
		int explorers = 0, pacing = 0;
		for (Uint32 seed = 1; seed <= 40; ++seed)
		{
			std::mt19937 random(seed);
			const auto pick = [&](int low, int high) { return low + int(random() % unsigned(high - low + 1)); };
			LavaWorld world(seed);
			auto& map = world.game.map;
			for (int hazard = pick(1, 5); hazard > 0; --hazard)
			{
				const int cx = pick(0, 63), cy = pick(0, 63), radius = pick(1, 12), shape = pick(0, 2);
				for (int y = -radius - 2; y <= radius + 2; ++y)
					for (int x = -radius - 2; x <= radius + 2; ++x)
					{
						const int distance = x * x + y * y;
						if (shape == 0 ? distance <= radius * radius
							: shape == 1 ? distance >= radius * radius && distance <= (radius + 2) * (radius + 2)
							: std::abs(x) <= 1)
							map.paintCell((cx + x) & 63, (cy + y) & 63, LAVA);
					}
			}
			auto* flag = seed % 4 ? world.explorationFlag(pick(0, 16)) : nullptr;
			std::vector<Unit*> units;
			std::vector<std::vector<int>> tiles;
			for (int attempt = 0; attempt < 100 && units.size() < 3; ++attempt)
			{
				const int x = pick(0, 63), y = pick(0, 63);
				if (map.terrainPropertiesAt(x, y).airHealthQ8 < 0 || !map.isFreeForAirUnit(x, y)) continue;
				units.push_back(flag ? world.assign(flag, x, y) : world.addUnit(EXPLORER, x, y));
				REQUIRE(units.back());
				tiles.emplace_back();
			}
			for (int tick = 0; tick < 2500; ++tick)
			{
				world.step(1);
				for (size_t i = 0; i < units.size(); ++i)
				{
					REQUIRE(world.alive(units[i]));
					units[i]->hungry = units[i]->HUNGRY_MAX;
					units[i]->hp = units[i]->performance[HP];
					const int tile = units[i]->posY * 64 + units[i]->posX;
					if (tiles[i].empty() || tiles[i].back() != tile) tiles[i].push_back(tile);
				}
			}
			for (const auto& path : tiles)
			{
				++explorers;
				pacing += path.size() < 100 || longestPacing(path, 5) > 40;
			}
		}
		CHECK(explorers > 100);
		CHECK(pacing == 0);
	}

	TEST_CASE("a free explorer finds its way out of a lava pocket")
	{
		glob2test::HeadlessGlobals globals;
		for (const Uint32 seed : {4921u, 77u, 1234u})
		{
			CAPTURE(seed);
			LavaWorld world(seed);
			// A bay open only to the west; the unexplored ground lies past its east end.
			world.paint([](int x, int y) { return std::abs(x) <= 12 && std::abs(y) <= 12 && !(std::abs(y) <= 6 && x <= 8); });
			auto& map = world.game.map;
			for (int y = 0; y < 64; ++y)
				for (int x = 0; x < CENTRE; ++x) map.setMapExploredByUnit(x, y, 1, 1, 0);
			auto* unit = world.addUnit(EXPLORER, CENTRE + 5, CENTRE);
			REQUIRE(unit);
			const auto tiles = route(world, unit, 200, 4000, true);
			REQUIRE(tiles.size() == 200);
			CHECK(std::any_of(tiles.begin(), tiles.end(), [](int tile) { return tile % 64 > CENTRE + 13; }));
			CHECK(std::set<int>(tiles.begin(), tiles.end()).size() > 100);
		}
	}

	TEST_CASE("committed goals survive a save and continue identically")
	{
		glob2test::HeadlessGlobals globals;
		for (const bool flagged : {false, true})
		{
			CAPTURE(flagged);
			LavaWorld world;
			world.paint([](int x, int y) { return std::abs(x) <= 12 && std::abs(y) <= 12 && !(std::abs(y) <= 6 && x <= 8); });
			Unit* unit = flagged ? world.assign(world.explorationFlag(8), CENTRE + 2, CENTRE) : world.addUnit(EXPLORER, CENTRE + 5, CENTRE);
			REQUIRE(unit);
			for (int tick = 0; tick < 2000 && !(unit->validTarget() && unit->displacement == Unit::DIS_REMOVING_BLACK_AROUND); ++tick) world.step(1);
			REQUIRE(unit->validTarget());
			REQUIRE(unit->displacement == Unit::DIS_REMOVING_BLACK_AROUND);
			auto* storage = new GAGCore::MemoryStreamBackend;
			GAGCore::BinaryOutputStream output(storage);
			world.game.save(&output, false, "explorer goal");
			const std::string bytes(storage->getBuffer(), storage->getPosition());
			std::vector<Uint32> expected;
			for (int tick = 0; tick < 400; ++tick) { world.game.step(0); expected.push_back(world.game.checkSum()); }
			GameGUI restored;
			GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(bytes.data(), bytes.size()));
			input.seekFromStart(0);
			REQUIRE(restored.game.load(&input));
			restored.game.setWaitingOnMask(0);
			for (int tick = 0; tick < 400; ++tick)
			{
				restored.game.step(0);
				CAPTURE(tick);
				REQUIRE(restored.game.checkSum() == expected[tick]);
			}
		}
	}
}
