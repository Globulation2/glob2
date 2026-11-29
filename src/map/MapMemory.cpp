// SPDX-License-Identifier: GPL-3.0-or-later
#include "Map.h"
#include "Bullet.h"
#include "MemorySize.h"
#include "Sector.h"

// Telemetry only: reads sizes and capacities of the map's containers.
Map::MemoryUsage Map::memoryUsage() const
{
	using MemorySize::vector;
	MemoryUsage usage;
	const std::size_t cellsCount = std::size_t(w > 0 ? w : 0) * std::size_t(h > 0 ? h : 0);
	usage.cells = vector(resourceCells) + vector(occupancyCells) + vector(areaCells) +
				  vector(scriptAreaCells) + vector(vertexTerrain) + vector(cellRules) +
				  vector(terrainCounts) + vector(cellRuleCounts) + vector(areaNames) +
				  (listedAddr ? size * sizeof(Uint8 *) : 0);
	usage.visibility = vector(mapDiscovered) + vector(fogOfWarA) + vector(fogOfWarB) +
					   displayedForbiddenView.getByteLength() + displayedGuardAreaView.getByteLength() +
					   displayedClearAreaView.getByteLength() + displayedFarmAreaView.getByteLength();
	usage.claims = materialClaims.memoryBytes();
	for (int team = 0; team < TEAM_MAX_COUNT; ++team)
	{
		if (exploredArea[team])
			usage.visibility += cellsCount * sizeof(Uint8);
		if (clearingAreaClaims[team])
			usage.claims += cellsCount * sizeof(Uint16);
		usage.growth += vector(growthCoverageBuildings[team]);
	}
	usage.growth += vector(growthCoverage);
	for (const auto &counts : growthCoverageCounts)
		usage.growth += vector(counts);
	{
		std::lock_guard lock(growthCacheMutex);
		const auto capacities = growthCache.storageCapacities();
		usage.growth += capacities[0] * sizeof(std::uint32_t) + capacities[1] * sizeof(std::uint32_t) +
						capacities[2] * sizeof(std::uint16_t);
	}
	usage.stocksSectors = vector(resourceStockIndices) + vector(resourceStocks) +
						  vector(freeResourceStocks) + vector(farmFloodStamps) + vector(farmFloodQueue);
	if (sectors)
	{
		const std::size_t count = std::size_t(wSector) * std::size_t(hSector);
		usage.stocksSectors += count * sizeof(Sector);
		for (std::size_t i = 0; i < count; ++i)
			usage.stocksSectors += sectors[i].bullets.size() * (sizeof(Bullet) + sizeof(Bullet *) + 2 * sizeof(void *));
	}
	return usage;
}
