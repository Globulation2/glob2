// SPDX-License-Identifier: GPL-3.0-or-later
#include "Glob2Test.h"
#include "GameMemory.h"
#include "HeadlessGame.h"
#include "HeadlessGlobals.h"
#include "Game.h"
#include "Team.h"
#include "Unit.h"
#include "Building.h"
#include "UnitConsts.h"
#include <PerformanceTelemetry.h>

namespace
{
using PerformanceTelemetry::Id;
PerformanceTelemetry::MemoryTally measured(const Game &game)
{
	PerformanceTelemetry::MemoryTally tally;
	GameMemory::measure(game, tally);
	return tally;
}
std::uint64_t bytes(const PerformanceTelemetry::MemoryTally &tally, Id id) { return tally.bytes[unsigned(id)]; }
} // namespace

TEST_SUITE("GameMemory")
{
	TEST_CASE("simulation memory owners are non-zero on a loaded game and grow with entities")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame fixture({.wDec = 6, .hDec = 6, .teams = 2, .loadDefaultRace = true, .header = true});
		const auto before = measured(fixture.game);
		const std::uint64_t cells = 64 * 64;
		// resource (12 B), occupancy (8 B) and area (16 B) cells at least
		CHECK(bytes(before, Id::MemoryMapCells) >= cells * 36);
		CHECK(bytes(before, Id::MemoryMapVisibility) >= cells * 4);
		CHECK(bytes(before, Id::MemoryTeamsObjects) > 0);
		CHECK(bytes(before, Id::MemoryTeamsStats) >= 2 * sizeof(TeamStats));
		for (unsigned i = 0; i < PerformanceTelemetry::ScopeCount; ++i)
			if (before.present[i])
			{
				CAPTURE(PerformanceTelemetry::descriptor(i).name);
				CHECK(PerformanceTelemetry::memoryRole(i) == PerformanceTelemetry::MemoryRole::Owner);
			}
		for (int i = 0; i < 12; ++i)
			REQUIRE(fixture.addUnit(WORKER, 10 + i, 10, 0));
		REQUIRE(fixture.addBuilding("inn", 30, 30, 0, 0));
		REQUIRE(fixture.addBuilding("inn", 40, 40, 0, 1));
		fixture.step(40);
		const auto after = measured(fixture.game);
		CHECK(bytes(after, Id::MemoryUnits) >= bytes(before, Id::MemoryUnits) + 12 * sizeof(Unit));
		CHECK(bytes(after, Id::MemoryBuildings) >= bytes(before, Id::MemoryBuildings) + 2 * sizeof(Building));
		CHECK(bytes(after, Id::MemoryMapCells) == bytes(before, Id::MemoryMapCells));
	}
	TEST_CASE("measuring memory every tick leaves the simulation unchanged")
	{
		glob2test::HeadlessGlobals globals;
		const auto run = [](bool measure)
		{
			glob2test::HeadlessGame fixture({.wDec = 6, .hDec = 6, .teams = 2, .loadDefaultRace = true, .header = true});
			for (int i = 0; i < 8; ++i)
				fixture.addUnit(WORKER, 12 + i, 12, i % 2);
			fixture.addBuilding("inn", 30, 30, 0, 0);
			std::vector<Uint32> checksums;
			for (int tick = 0; tick < 60; ++tick)
			{
				if (measure)
					(void)measured(fixture.game);
				fixture.step();
				checksums.push_back(fixture.checksum());
			}
			return checksums;
		};
		CHECK(run(false) == run(true));
	}
}
