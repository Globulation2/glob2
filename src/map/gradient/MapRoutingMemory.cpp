// SPDX-License-Identifier: GPL-3.0-or-later
#include "MapRouting.h"
#include "GradientRuntime.h"
#include "MemorySize.h"
#include "field/astar/AStar.h"
#include <mutex>

// Telemetry only: counts which planes exist and container capacities. Worker-owned
// job outputs are counted from owner-side queue sizes, never dereferenced.
MapRouting::MemoryUsage MapRouting::memoryUsage() const
{
	using MemorySize::vector;
	MemoryUsage usage;
	const std::size_t plane = map.size * sizeof(Uint16);
	for (int team = 0; team < TEAM_MAX_COUNT; ++team)
	{
		for (int material = 0; material < MaterialSlotCount; ++material)
			for (int movement = 0; movement < MOVEMENT_CLASS_COUNT; ++movement)
			{
				usage.material += materialGradients[team][material][movement] ? plane : 0;
				usage.market += marketMaterialGradients[team][material][movement] ? plane : 0;
			}
		for (int movement = 0; movement < MOVEMENT_CLASS_COUNT; ++movement)
			usage.areas += (forbiddenGradient[team][movement] ? plane : 0) +
						   (guardAreasGradient[team][movement] ? plane : 0) +
						   (clearAreasGradient[team][movement] ? plane : 0);
	}
	{
		std::lock_guard lock(const_cast<std::mutex &>(gradientBufferPoolMutex));
		usage.pools += idleGradientBufferCount * plane;
	}
	usage.material += vector(publishedPlanes);
	usage.pathfind = vector(pointTargetCells) + vector(pointTargetResults) + (pointSearch ? pointSearch->retainedBytes() : 0);
	if (const auto *runtime = gradientRuntime.get())
	{
		{
			std::lock_guard lock(runtime->planeRecycler->mutex);
			usage.pools += runtime->planeRecycler->buffers.size() * runtime->planeRecycler->cells * sizeof(Uint16) +
						   vector(runtime->planeRecycler->buffers);
		}
		usage.runtimeCache = materialRoutingCacheBytes() + MemorySize::nodes(runtime->materialFields) +
							 MemorySize::nodes(runtime->materialLru);
		const auto destinations = runtime->pipeline.destinationMemory();
		usage.pipelines = runtime->pipeline.jobBytes() + destinations.publishedBytes +
						  destinations.pendingReservedBytes +
						  runtime->fieldRequests.size() * sizeof(GradientRuntime::FieldRequest) +
						  runtime->buildingRequests.size() * sizeof(GradientRuntime::BuildingRequest) +
						  vector(runtime->stagedBuildings) + vector(runtime->preparations);
		for (const auto &[kind, field] : runtime->safety.fields)
			usage.other += vector(field.costs);
		usage.other += MemorySize::nodes(runtime->safety.fields) + vector(runtime->absentMaterialField) +
					   MemorySize::hash(runtime->overlaySupplierLocations) +
					   MemorySize::nodes(runtime->fieldCosts);
		for (const auto &[cell, locations] : runtime->overlaySupplierLocations)
			usage.other += vector(locations);
	}
	return usage;
}
