// SPDX-License-Identifier: GPL-3.0-or-later
#include "GameMemory.h"
#include "Building.h"
#include "Game.h"
#include "MemorySize.h"
#include "Team.h"
#include "Unit.h"
#include "UnitCargo.h"
#include "gradient/BuildingGradientSearch.h"
#include "gradient/MapRouting.h"
#include "gradient/SharedBuildingGradient.h"
#include "gradient/SnapshotGradient.h"
#include "sim/snapshot/SnapshotStore.h"
#include <PerformanceTelemetry.h>

namespace GameMemory
{
namespace
{
using PerformanceTelemetry::Id;
using MemorySize::nodes;
using MemorySize::vector;

std::size_t buildingGradients(const Building &building, std::size_t plane)
{
	std::size_t bytes = 0;
	for (int route = 0; route < BUILDING_GRADIENT_COUNT; ++route)
	{
		if (building.globalGradient[route])
			bytes += plane;
		if (const auto &search = building.globalGradientSearch[route])
			bytes += search->retainedBytes();
		// A live lease aliases the building's own buffers; only retired ones are its own.
		if (const auto &shared = building.sharedGradient[route])
		{
			const auto guard = SharedBuildingGradient::lock(shared);
			bytes += sizeof(SharedBuildingGradient);
			if (shared->retiredValues)
				bytes += std::size_t(shared->width) * std::size_t(shared->height) * sizeof(std::uint16_t);
			if (shared->retiredSearch)
				bytes += shared->retiredSearch->retainedBytes();
		}
	}
	return bytes;
}

std::size_t buildingContainers(const Building &building)
{
	std::size_t bytes = nodes(building.unitsWorking) + nodes(building.unitsInside) +
						vector(building.extraProductionRatios) + vector(building.extraProductionUsed) +
						vector(building.extraConstructionOriginRatios);
	for (const auto &failing : building.unitsFailingByReason)
		bytes += vector(failing);
	return bytes;
}

std::size_t teamContainers(const Team &team)
{
	std::size_t bytes = std::size_t(Unit::MAX_COUNT) * sizeof(Unit *) +
						std::size_t(Building::MAX_COUNT) * sizeof(Building *) + nodes(team.buildingsNeedingUnits);
	for (const auto &[priority, buildings] : team.buildingsNeedingUnits)
		bytes += vector(buildings);
	for (const auto &list : team.canUpgrade)
		bytes += nodes(list);
	for (const auto *list : {&team.canFeedUnit, &team.canHealUnit, &team.canExchange, &team.directStockSuppliers,
							 &team.combatFlags, &team.stockSuppliers, &team.buildingsWaitingForDestruction,
							 &team.buildingsToBeDestroyed, &team.buildingsTryToBuildingSiteRoom, &team.swarms,
							 &team.turrets, &team.clearingFlags, &team.virtualBuildings})
		bytes += nodes(*list);
	return bytes;
}
} // namespace

void measure(const Game &game, PerformanceTelemetry::MemoryTally &tally)
{
	PERF_SCOPE_TIME(MemoryGameWalk);
	const auto map = game.map.memoryUsage();
	tally.add(Id::MemoryMapCells, map.cells);
	tally.add(Id::MemoryMapVisibility, map.visibility);
	tally.add(Id::MemoryMapClaims, map.claims);
	tally.add(Id::MemoryMapGrowth, map.growth);
	tally.add(Id::MemoryMapStocksSectors, map.stocksSectors);
	const auto routing = game.map.routing().memoryUsage();
	tally.add(Id::MemoryGradientsMaterial, routing.material);
	tally.add(Id::MemoryGradientsMarket, routing.market);
	tally.add(Id::MemoryGradientsAreas, routing.areas);
	tally.add(Id::MemoryGradientsPools, routing.pools);
	tally.add(Id::MemoryGradientsRuntimeCache, routing.runtimeCache);
	tally.add(Id::MemoryGradientsPipelines, routing.pipelines);
	tally.add(Id::MemoryGradientsOther, routing.other);
	tally.add(Id::MemoryPathfind, routing.pathfind);

	const std::size_t plane = std::size_t(game.map.getW()) * std::size_t(game.map.getH()) * sizeof(Uint16);
	std::size_t units = game.unitCargo.capacityBytes(), buildings = 0, gradients = 0, teams = 0, stats = 0,
				history = 0;
	for (const auto *team : game.teams)
	{
		if (!team)
			continue;
		teams += sizeof(Team) - sizeof(TeamStats) + teamContainers(*team);
		stats += sizeof(TeamStats);
		history += team->stats.displayCapacityBytes();
		for (int i = 0; i < Unit::MAX_COUNT; ++i)
			if (team->myUnits[i])
				units += sizeof(Unit);
		for (int i = 0; i < Building::MAX_COUNT; ++i)
			if (const auto *building = team->myBuildings[i])
			{
				buildings += sizeof(Building) + buildingContainers(*building);
				gradients += buildingGradients(*building, plane);
			}
	}
	tally.add(Id::MemoryUnits, units);
	tally.add(Id::MemoryBuildings, buildings);
	tally.add(Id::MemoryGradientsBuilding, gradients);
	tally.add(Id::MemoryTeamsObjects, teams);
	tally.add(Id::MemoryTeamsStats, stats);
	tally.add(Id::MemoryTeamsStatsHistory, history);
	tally.add(Id::MemorySnapshots, game.snapshots().memoryMetrics().capacityBytes);
	// Owned by gradient workers; each cache publishes its size (MemorySize::Tracked).
	tally.add(Id::MemoryGradientsSeedCaches,
			  MemorySize::Tracked<gradient_preparation::MaterialSeedCache>::total().load(std::memory_order_relaxed));
}
} // namespace GameMemory
