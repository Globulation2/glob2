// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "BuildingRoute.h"
#include "MemorySize.h"
#include "sim/snapshot/WorldSnapshot.h"
#include "field/GradientWorkspace.h"
#include "field/GradientDestinations.h"
#include <vector>
#include <span>
#include <exception>
#include <stdexcept>
#include "TeamCapacity.h"
#include "BuildingGradientSearch.h"
class Building;
#include "SeedCells.h"

class ComputeExecutor;
namespace gradient_kernel { struct OwnedGradientField; }

namespace gradient_preparation
{
enum class Kind { Materials, Markets, Guard, Clear, Forbidden };
inline gradient_kernel::Family backendFamily(Kind kind)
{
    using gradient_kernel::Family;
    switch (kind) {
    case Kind::Materials: return Family::Materials;
    case Kind::Markets: return Family::Markets;
    case Kind::Guard: return Family::Guard;
    case Kind::Clear: return Family::Clear;
    case Kind::Forbidden: return Family::Forbidden;
    }
    throw std::invalid_argument("unknown gradient family");
}
struct Request
{
    Kind kind = Kind::Materials;
    int team = 0, material = 0, swim = 0;
    Uint32 allies = 0;
    bool crowding = false;
    unsigned terrainBuckets = 64;
    int consumer = -1;
    bool excludesShared = false;
    unsigned modes = 1;
    // Opt-in foundation; production material requests remain cost-only until
    // metadata backend equivalence, persistence and performance are validated.
    bool destinations = false;
};
// One executor thread owns each cache. Stamps identify immutable inputs, not ticks:
// jobs may arrive out of order and a pooled snapshot buffer may have been reused.
struct MaterialSeedCache
{
    using Bits = std::vector<Uint64>;
    size_t budget = 32 * 1024 * 1024;
    Uint64 world = 0, refreshedCells = 0;
    int width = 0, height = 0;
    std::shared_ptr<const TerrainRegistry> terrainRegistry;
    std::shared_ptr<const ResourceRegistry> resourceRegistry;
    std::array<std::vector<Uint16>, 3> base;
    std::vector<Uint16> signatures, airSignatures;
    std::vector<Uint32> resourceTraits;
    std::vector<Uint32> forbiddenMasks;
    std::array<Bits, MaterialCount> goals, airGoals;
    std::array<Bits, TEAM_MAX_COUNT> forbidden;
    Bits buildings, airBuildings;
    std::array<std::vector<Uint64>, 4> stamps;
    bool disabled = false;
    //! Retained bytes, reported after each seed for performance telemetry.
    MemorySize::Tracked<MaterialSeedCache> trackedBytes;
    std::size_t retainedBytes() const;
    bool seed(const SimulationSnapshot::Handle&, int team, int material, int swim,
        Uint16* output, const Uint16* suppliers, std::uint64_t* goalCount);
    bool trySeed(const SimulationSnapshot::Handle&, int team, int material, int swim,
        Uint16* output, const Uint16* suppliers, std::uint64_t* goalCount=nullptr);
};
struct CrowdingScratch
{
    MaterialSeedCache materials;
    std::vector<Uint16> warriors, paint, rows;
    std::vector<int> columnSums;
    std::vector<size_t> positions, seeds;
};
void boxSum(Uint16* grid, int width, int height, CrowdingScratch& scratch);
std::uint64_t seed(const Request& request, const SimulationSnapshot::Handle& snapshot, Uint16* output, CrowdingScratch& scratch);
void propagate(const Request& request, const SimulationSnapshot::Handle& snapshot, Uint16* output, GradientWorkspace& scratch);
void propagateCPU(const Request& request,const SimulationSnapshot::Handle& snapshot,Uint16* output,GradientWorkspace& scratch);
void propagateCPU(const Request&, const SimulationSnapshot::Handle&, Uint16*, GradientWorkspace&,
    gradient_kernel::DestinationPlanes);

// Worker-side ownership transfer for the asynchronous device service. Only
// terrain survives seed preparation; the DTO owns all inputs and original seeds.
std::shared_ptr<gradient_kernel::OwnedGradientField> ownPropagation(
    const Request&, const SimulationSnapshot::Handle&, std::unique_ptr<Uint16[]>&,
    std::shared_ptr<gradient_kernel::BackendSession>, gradient_kernel::PlanDecision, std::uint64_t due,
    std::shared_ptr<gradient_kernel::OwnedDestinations> destinations = {});
struct MinimalCostViewMetrics {
    Uint64 attempted=0,constructed=0,reused=0,declined=0,copiedBytes=0;
    Uint64 budgetDeclines=0,allocationDeclines=0,representationDeclines=0;
};
MinimalCostViewMetrics minimalCostViewMetrics() noexcept;

// Owner side, O(1) per field: the scalars a worker needs instead of the
// Building. route may be Automatic.
BuildingSeed captureBuildingSeed(const Building& building, int swim, BuildingRoute route);
// Worker side, reading only the standard building-gradient view.
BuildingSeedResult seedBuilding(const BuildingSeed& building, const SimulationSnapshot::Handle& snapshot, Uint16* output);
// Seeds the walking field and, unless it is locked, begins the search on it and
// settles cost layers up to depthTarget (COST_LIMIT or more finishes it).
BuildingSeedResult buildBuilding(const BuildingSeed& building, const SimulationSnapshot::Handle& snapshot,
    const BuildingGradientSearch::Inputs& inputs, Uint16* output, BuildingGradientSearch& search, int depthTarget);
}
