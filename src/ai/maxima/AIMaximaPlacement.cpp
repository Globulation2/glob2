#include "AIProfile.h"
#include "PowerOfTwo.h"
#include "Material.h"
#include "field/PriorityTraversal.h"
#include "field/UniformTraversal.h"
#include "FileFormatVersions.h"
#include "AIMaximaContinuation.h"
#include "AIMaximaPlacementContinuation.h"
/* Maxima deterministic development and placement planner. */

#include "AIMaximaPlacement.h"
#include "AIMaximaForwardSupport.h"
#include "AIMaximaFeedingDemand.h"
#include "Stream.h"

#include <algorithm>
#include <climits>
#include <deque>
#include <set>
#include <stdexcept>
#include <queue>
#include <sstream>
#include <mutex>
#include <type_traits>
#include "Unit.h"
#include "Building.h"

namespace AIMaximaPlacement
{

uint64_t Planner::retainedQueryVectorBytes() const noexcept
{
    // Private query payload only: exclude shared geometry and container node heaps.
    const auto bytes = [](const auto& values) -> uint64_t {
        return values.capacity() * sizeof(typename std::decay_t<decltype(values)>::value_type);
    };
    uint64_t total = 0;
    total += bytes(incrementalIntents);
    total += bytes(incrementalCandidates);
    total += bytes(footprintRefs);
    total += bytes(circulationRefs);
    total += bytes(waterMaskCache);
    total += bytes(materialSourceCache);
    total += bytes(foodOpportunitySourceCache);
    total += bytes(foodHaloMaximumCache);
    total += bytes(threatProtectionSourceCache);
    total += bytes(threatPrefixCache);
    total += bytes(protectionPrefixCache);
    total += bytes(buildingDistanceSourceCache);
    total += bytes(scoringReservedGeneration);
    total += bytes(scoringAffectedGeneration);
    total += bytes(scoringBlockedNeighbors);
    total += bytes(scoringReservedScratch);
    total += bytes(scoringAffectedScratch);
    total += bytes(colonyFoodClaims);
    total += bytes(colonyAnchors);
    total += bytes(foodBaselineConsumers);
    total += bytes(candidateFoodLedgers);
    total += bytes(incrementalWorld.tiles);
    total += bytes(incrementalWorld.buildings);
    total += bytes(incrementalWorld.feedingColonies);
    total += bytes(incrementalWorld.enemyStructures) + bytes(enemyStructureSourceCache);
    total += incrementalWorld.retainedProfileIndexBytes();
    total += bytes(foodInput.yield);
    total += bytes(foodInput.traversable);
    total += bytes(foodInput.consumers);
    for (const auto& candidate : incrementalCandidates)
        total += bytes(candidate.parcelTiles) + bytes(candidate.accessTiles) + bytes(candidate.arteryTiles);
    for (const auto* action : {&incrementalBestStrict, &incrementalBestFallback})
        total += bytes(action->parcelTiles) + bytes(action->accessTiles) + bytes(action->arteryTiles);
    total += bytes(incrementalWorld.profiles);
    for (const auto& profile : incrementalWorld.profiles) total += bytes(profile.levels);
    for (const auto& values : routeDistanceCache) total += bytes(values);
    for (const auto& values : routeParentCache) total += bytes(values);
    for (const auto& values : materialDistanceCache) total += bytes(values.storage());
    for (const auto* values : {&waterDistanceCache, &footprintDistanceCache,
            &completedBuildingDistanceCache, &towerBuildingDistanceCache,
            &structureDistanceCache, &enemyStructureDistanceCache})
        total += bytes(values->storage());
    for (const auto& frontier : distanceFrontiers) total += frontier.retainedBytes();
    total += foodLedger.retainedVectorBytes() + foodResult.retainedVectorBytes()
        + foodServiceBaseline.retainedVectorBytes();
    for (const auto& candidate : candidateFoodLedgers) total += candidate.result.retainedVectorBytes();
    for (const auto& memo : foodEvaluationMemo)
        total += bytes(memo.input.yield) + bytes(memo.input.traversable) + bytes(memo.input.consumers)
            + memo.result.retainedVectorBytes();
    return total;
}

namespace
{
	// Dimensions determine this immutable geometry. Weak entries share it across
	// teams without retaining former maps; wrapped order and duplicates matter.
	std::shared_ptr<const std::vector<int>> neighborhoodTable(int width,int height)
	{
		static std::mutex mutex;
		static std::map<std::pair<int,int>,std::weak_ptr<const std::vector<int>>> tables;
		std::lock_guard<std::mutex> lock(mutex);
		for(auto i=tables.begin();i!=tables.end();)
			if(i->second.expired()) i=tables.erase(i); else ++i;
		const auto key=std::make_pair(width,height);
		if(auto existing=tables[key].lock()) return existing;
		auto table=std::make_shared<std::vector<int>>(size_t(width)*height*9);
		for(int index=0;index<width*height;++index)
		{
			const int x=dimensionRemainder(index, width),y=index/width;
			int offset=0;
			for(int dy=-1;dy<=1;++dy) for(int dx=-1;dx<=1;++dx)
				(*table)[index*9+offset++]=(dimensionRemainder(y+dy+height, height))*width+dimensionRemainder(x+dx+width, width);
		}
		tables[key]=table;
		return table;
	}

	/// The engine's food material slot, as carried in WorldTile::materialType.
	const int FoodMaterialType=1;

	int clamp100(long long value) { return int(std::clamp<long long>(value,0,100)); }

	template<typename T> void sortUnique(std::vector<T>& values)
	{
		std::sort(values.begin(), values.end());
		values.erase(std::unique(values.begin(), values.end()), values.end());
	}

	bool contains(const std::vector<int>& values, int value)
	{
		return std::binary_search(values.begin(), values.end(), value);
	}

	bool activeState(ActionLifecycleState state)
	{
		return state==ParcelReserved || state==CreateIssued || state==SiteObserved;
	}

	void hashValue(uint32_t& hash, uint32_t value)
	{
		hash^=value;
		hash*=16777619u;
	}

	void writeIntVector(GAGCore::OutputStream* stream, const char* name,
		const std::vector<int>& values)
	{
		stream->writeEnterSection(name);
		stream->writeUint32(values.size(), "size");
		for(size_t i=0; i<values.size(); ++i)
		{
			stream->writeEnterSection(i);
			stream->writeSint32(values[i], "value");
			stream->writeLeaveSection();
		}
		stream->writeLeaveSection();
	}

	void readIntVector(GAGCore::InputStream* stream, const char* name,
		std::vector<int>& values)
	{
		values.clear();
		stream->readEnterSection(name);
		const uint32_t size=stream->readCount("size");
		for(uint32_t i=0; i<size; ++i)
		{
			stream->readEnterSection(i);
			values.push_back(stream->readSint32("value"));
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
	}

	void writeUtility(GAGCore::OutputStream* stream, const UtilityComponents& u)
	{
#define WRITE_UTILITY(field) stream->writeSint32(u.field, #field)
		WRITE_UTILITY(unmetDemand); WRITE_UTILITY(serviceGain);
		WRITE_UTILITY(capabilityGain); WRITE_UTILITY(parallelismGain);
		WRITE_UTILITY(redundancyGain); WRITE_UTILITY(roleLocationQuality);
		WRITE_UTILITY(defendedness); WRITE_UTILITY(compactness);
		WRITE_UTILITY(projectedFarmLoss); WRITE_UTILITY(foodZonePressure);
		WRITE_UTILITY(newlyReservedLand);
		stream->writeSint32(u.materialScarcity,"resourceScarcity"); WRITE_UTILITY(constructionLabor);
		WRITE_UTILITY(serviceDowntime); WRITE_UTILITY(threatExposure);
		WRITE_UTILITY(newArteryLength); WRITE_UTILITY(frontierGain);
		WRITE_UTILITY(conqueredGain); WRITE_UTILITY(friendlyDistance);
		WRITE_UTILITY(cornDistance); WRITE_UTILITY(total);
#undef WRITE_UTILITY
	}

	void readUtility(GAGCore::InputStream* stream, UtilityComponents& u)
	{
#define READ_UTILITY(field) u.field=stream->readSint32(#field)
		READ_UTILITY(unmetDemand); READ_UTILITY(serviceGain);
		READ_UTILITY(capabilityGain); READ_UTILITY(parallelismGain);
		READ_UTILITY(redundancyGain); READ_UTILITY(roleLocationQuality);
		READ_UTILITY(defendedness); READ_UTILITY(compactness);
		READ_UTILITY(projectedFarmLoss); READ_UTILITY(foodZonePressure);
		READ_UTILITY(newlyReservedLand);
		u.materialScarcity=stream->readSint32("resourceScarcity"); READ_UTILITY(constructionLabor);
		READ_UTILITY(serviceDowntime); READ_UTILITY(threatExposure);
		READ_UTILITY(newArteryLength);
		READ_UTILITY(frontierGain); READ_UTILITY(conqueredGain);
		READ_UTILITY(friendlyDistance); READ_UTILITY(cornDistance);
		READ_UTILITY(total);
#undef READ_UTILITY
	}
}

Footprint::Footprint() : left(0), top(0), width(0), height(0) {}
Footprint::Footprint(int l, int t, int w, int h)
	: left(l), top(t), width(w), height(h) {}
int Footprint::area() const { return width*height; }
bool Footprint::empty() const { return width<=0 || height<=0; }

TileMask::TileMask() : width(0), height(0) {}
TileMask::TileMask(int w, int h) { reset(w, h); }
void TileMask::reset(int w, int h)
{ width=w; height=h; cells.assign(std::max(0, w*h), 0); }
bool TileMask::get(int x, int y) const
{ return x>=0 && y>=0 && x<width && y<height && cells[y*width+x]!=0; }
void TileMask::set(int x, int y, bool value)
{ if(x>=0 && y>=0 && x<width && y<height) cells[y*width+x]=value ? 1 : 0; }
int TileMask::count() const
{ return int(std::count(cells.begin(), cells.end(), uint8_t(1))); }

PlannedSlot::PlannedSlot()
	: index(-1), centerX(0), centerY(0), initialLevel(1), maximumLevel(1) {}
DevelopmentTemplate::DevelopmentTemplate()
	: id(NoTemplate), style(NoTemplate), buildingType(-1), compact(false) {}
CampusSlotState::CampusSlotState()
	: buildingId(-1), actionId(-1), currentLevel(0), unusable(false) {}
Campus::Campus()
	: id(-1), templateId(NoTemplate), originX(0), originY(0),
	  fallbackWaterTier(false) {}
BuildingLevelProfile::BuildingLevelProfile()
	: level(0), engineType(-1), serviceThroughput(0), durability(0), capability(0)
{ std::fill(constructionMaterials, constructionMaterials+MaterialCount, 0); }
BuildingProfile::BuildingProfile() : buildingType(-1) {}
const BuildingLevelProfile* BuildingProfile::atLevel(int requested) const
{
    // Compiled explicit-edge lineages have dense one-based positions. Preserve
    // sparse authored planner fixtures without slowing the normal query path.
    if(requested>0 && size_t(requested)<=levels.size() && levels[requested-1].level==requested)
    {
        return &levels[requested-1];
    }
	for(size_t i=0; i<levels.size(); ++i)
		if(levels[i].level==requested) return &levels[i];
	return NULL;
}
int BuildingProfile::maximumLevel() const
{
	int result=0;
	for(size_t i=0; i<levels.size(); ++i) result=std::max(result, levels[i].level);
	return result;
}

Footprint BuildingProfile::envelope(int throughLevel) const
{
 bool first=true;int left=0,top=0,right=0,bottom=0;
 for(const auto& v:levels)if(v.level<=throughLevel){const auto& f=v.footprint;
  if(first){left=f.left;top=f.top;right=f.left+f.width;bottom=f.top+f.height;first=false;}
  else{left=std::min(left,f.left);top=std::min(top,f.top);right=std::max(right,f.left+f.width);bottom=std::max(bottom,f.top+f.height);}
 }return Footprint(left,top,right-left,bottom-top);
}

WorldTile::WorldTile()
	: discovered(false), foodTraversable(true), buildable(false), swimmable(false), growthInhibiting(false), walkable(true), fertilitySource(false),
	  permanentResource(false), woodReserve(false), clearableResource(false), occupied(false),
	  ownOccupied(false), materialType(-1), materialAmount(0), fertility(0),
	  farmCapacity(0), foodOpportunity(0), protectedYield(0), threat(0),
	  protectedness(50), conqueredOpportunity(0) {}
WorldBuilding::WorldBuilding()
	: id(-1), gid(-1), buildingType(-1), level(0), centerX(0), centerY(0),
	  hp(0), hpMax(0), age(0), site(false), upgrading(false) {}
WorldState::WorldState() : width(0), height(0), tick(0), swimmingBuilders(0)
{ std::fill(accessibleSupplies, accessibleSupplies+MaterialCount, 0); }
void WorldState::reset(int w, int h)
{
	width=w; height=h; tick=0; swimmingBuilders=0;
	std::fill(accessibleSupplies, accessibleSupplies+MaterialCount, 0);
	feedingColonies.clear(); enemyStructures.clear(); contestedBuildings.clear();
	tiles.assign(std::max(0, w*h), WorldTile()); buildings.clear(); profiles.clear(); invalidateProfileIndex();
}
namespace
{
int normalizeCoordinate(int coordinate, int dimension)
{
	if(dimension<=0)return 0;
	// Engine maps are powers of two; unsigned masking also wraps negative coordinates.
	const unsigned mask=static_cast<unsigned>(dimension)-1;
	if((static_cast<unsigned>(dimension)&mask)==0)
		return static_cast<unsigned>(coordinate)&mask;
	const int remainder=coordinate%dimension;
	return remainder<0?remainder+dimension:remainder;
}
}
int WorldState::normalizeX(int x) const
{ return normalizeCoordinate(x,width); }
int WorldState::normalizeY(int y) const
{ return normalizeCoordinate(y,height); }
int WorldState::index(int x, int y) const
{ return normalizeY(y)*width+normalizeX(x); }
int WorldState::wrappedManhattan(int ax, int ay, int bx, int by) const
{
	int dx=std::abs(normalizeX(ax)-normalizeX(bx));
	int dy=std::abs(normalizeY(ay)-normalizeY(by));
	dx=std::min(dx, width-dx); dy=std::min(dy, height-dy);
	return dx+dy;
}
const WorldTile& WorldState::tile(int x, int y) const { return tiles[index(x,y)]; }
WorldTile& WorldState::tile(int x, int y) { return tiles[index(x,y)]; }
const BuildingProfile* WorldState::profile(int type) const
{
	if(indexedProfiles!=profiles.data() || indexedProfileCount!=profiles.size())
	{
		int maxType=-1;
		for(const auto& p:profiles)maxType=std::max(maxType,p.buildingType);
		profileIndexes.assign(maxType+1,-1);
		for(size_t i=0;i<profiles.size();++i)
			if(profiles[i].buildingType>=0)profileIndexes[profiles[i].buildingType]=int(i);
		indexedProfiles=profiles.data();indexedProfileCount=profiles.size();
	}
	if(type<0 || size_t(type)>=profileIndexes.size() || profileIndexes[type]<0)return NULL;
	return &profiles[profileIndexes[type]];
}
void WorldState::invalidateProfileIndex() const
{ indexedProfiles=nullptr;indexedProfileCount=0;profileIndexes.clear(); }
const WorldBuilding* WorldState::building(int id) const
{
	for(size_t i=0; i<buildings.size(); ++i) if(buildings[i].id==id) return &buildings[i];
	return NULL;
}
int WorldState::feedingColonyAt(int x,int y) const
{
    int closest=-1,distance=INT_MAX;
    for(size_t i=0;i<feedingColonies.size();++i) {
        const int d=wrappedManhattan(x,y,feedingColonies[i].x,feedingColonies[i].y);
        if(d<distance){closest=int(i);distance=d;}
    }
    return closest;
}

uint32_t WorldState::computeSignature() const
{
	uint32_t result=2166136261u;
	hashValue(result, uint32_t(width)); hashValue(result, uint32_t(height));
	for(size_t i=0; i<tiles.size(); ++i)
	{
		const WorldTile& t=tiles[i];
		uint32_t flags=(t.discovered?1u:0u)|(t.buildable?2u:0u)|(t.swimmable?4u:0u)
			|(t.growthInhibiting?8u:0u)|(t.permanentResource?16u:0u)
			|(t.clearableResource?32u:0u)|(t.occupied?64u:0u)|(t.foodTraversable?128u:0u)|(t.woodReserve?256u:0u)|(t.walkable?512u:0u)|(t.fertilitySource?1024u:0u)|(t.resourceBlocksGround?2048u:0u);
		hashValue(result, flags); hashValue(result, uint32_t(t.materialType+1)); hashValue(result,t.sources());
	}
	for(size_t i=0; i<buildings.size(); ++i)
	{
		const WorldBuilding& b=buildings[i];
		hashValue(result, uint32_t(b.id)); hashValue(result, uint32_t(b.buildingType));
        hashValue(result,uint32_t(b.plannedCarriers));
        for(int ratio:b.productionRatios)hashValue(result,uint32_t(ratio));
		hashValue(result, uint32_t(index(b.centerX,b.centerY)));
	}
    for(const auto& colony:feedingColonies) {
        hashValue(result,colony.x);hashValue(result,colony.y);
        for(int demand:colony.demand)hashValue(result,demand);
    }
	return result;
}

DevelopmentIntent::DevelopmentIntent()
	: buildingType(-1), purpose(CoreCapacity), unmetCount(0), priority(0), workers(1),
	  requiredMaterialType(-1), emergency(false), replacesBuildingId(-1) {}
DevelopmentLimits::DevelopmentLimits()
	: newConstruction(0), level1Upgrades(0), level2Upgrades(0),
	  activeNewConstruction(0), activeLevel1Upgrades(0), activeLevel2Upgrades(0),
	  allowUpgrades(false), allowLevel2Upgrades(false), allowRepairs(true) {}
int DevelopmentLimits::upgradePriority(int buildingType, int fromLevel) const
{
	const auto priority=upgradePriorities.find(std::make_pair(buildingType,fromLevel));
	return priority==upgradePriorities.end() ? -1 : priority->second;
}
UtilityComponents::UtilityComponents()
	: unmetDemand(0), serviceGain(0), capabilityGain(0), parallelismGain(0),
	  redundancyGain(0), roleLocationQuality(0), defendedness(0), compactness(0),
	  projectedFarmLoss(0), foodZonePressure(0), newlyReservedLand(0),
	  materialScarcity(0),
	  constructionLabor(0), serviceDowntime(0), threatExposure(0),
	  newArteryLength(0), frontierGain(0), conqueredGain(0),
	  friendlyDistance(-1), cornDistance(-1), total(0) {}
PlacementPolicy::PlacementPolicy()
	: arteryRoutingEnabled(true), unmetDemandWeight(12), serviceGainWeight(10), capabilityGainWeight(8),
	  parallelismGainWeight(4), redundancyGainWeight(4), roleLocationQualityWeight(6),
	  defendednessWeight(6), compactnessWeight(5), spacingTargetTiles(2),
	  spacingWeight(6), projectedFarmLossWeight(12),
	  foodZonePenaltyWeight(12), newlyReservedLandWeight(4),
	  materialScarcityWeight(8),
	  constructionLaborWeight(4), serviceDowntimeWeight(6),
	  threatExposureWeight(8), newArteryLengthWeight(2), upgradeLevel1Workers(4),
	  upgradeLevel2Workers(8), unmetCountWeight(10), unmetCountCap(40),
	  upgradeUnmetDemand(25), serviceGainScale(5), capabilityGainScale(10),
	  parallelServiceBase(30), parallelBuildBonus(20), parallelNoService(10),
	  duplicateFirstScore(100), duplicateScoreScale(50), materialDistanceWeight(8),
	  foodZoneRadius(2), innerFoodZoneMultiplier(100),
	  hospitalFoodZoneMultiplier(50), towerFoodZoneMultiplier(25),
	  towerBorderPercent(50), towerInteriorPercent(25), towerBorderEnemyRatio(2),
	  towerRoleDistanceFalloff(4), towerSpreadSaturationTiles(12), towerSpreadPercent(35),
	  towerRepairHealthPercent(100), foodUpgradeRetryTicks(0),
	  laborScale(10),
	  downtimeWorkerScale(2), arteryLengthScale(5), repairBaseDemand(20),
	  actionTimeoutTicks(300), routeClearableResourceCost(25), routeFarmCost(12),
	  routeFertilityCost(2), colonyMinimumAnchorDistance(24),
	  colonySupplyRadius(12), colonyMinimumFood(8), colonyMinimumValue(5),
	  colonyMaximumThreat(35), foodLedgerEnabled(false), foodSupplyRadius(12),
	  foodMarginPercent(120), foodQualityBandTiles(2),
	  foodUnreachablePenaltyTiles(8), foodSwarmDemand(0),
	  relocationEnabled(false), relocationMinGainTiles(3),
	  relocationMinCoverageGainPercent(25), relocationPaybackHorizonTicks(15000),
	  relocationCostMarginPercent(125), carrierTicksPerTile(23),
	  carrierFixedTicksPerTrip(105), builderTicksPerStep(32),
	  relocationDistanceRealisationPercent(155)
{ std::fill(foodInnDemand, foodInnDemand+3, 0); }
Planner::RelocationAppraisal::RelocationAppraisal()
	: viable(false), oldQuality(0), newQuality(0), oldCoverage(0), newCoverage(0),
	  savingPerTick(0), cost(0), paybackTicks(0) {}

int PlacementPolicy::score(const UtilityComponents& c,
	DevelopmentPurpose purpose, int spacingQuality) const
{
	// Colony value already accounts for new food and establishment cost.
	// No distance bonus: farther is useful only when it unlocks additional food.
	if(purpose==ColonySeed) return int(std::min<long long>(INT_MAX,
		static_cast<long long>(c.conqueredGain)*unmetDemandWeight));
	const int defendedWeight=defendednessWeight;
	const int compactWeight=compactnessWeight;
	const int arteryWeight=newArteryLengthWeight;
	return unmetDemandWeight*c.unmetDemand + serviceGainWeight*c.serviceGain
		+capabilityGainWeight*c.capabilityGain + parallelismGainWeight*c.parallelismGain
		+redundancyGainWeight*c.redundancyGain
		+roleLocationQualityWeight*c.roleLocationQuality
		+defendedWeight*c.defendedness + compactWeight*c.compactness
		-projectedFarmLossWeight*c.projectedFarmLoss
		-foodZonePenaltyWeight*c.foodZonePressure
		-newlyReservedLandWeight*c.newlyReservedLand
		-materialScarcityWeight*c.materialScarcity
		-constructionLaborWeight*c.constructionLabor
		-serviceDowntimeWeight*c.serviceDowntime
		-threatExposureWeight*c.threatExposure
		-arteryWeight*c.newArteryLength
		+(purpose==ColonySeed ? 0 : spacingWeight*clamp100(spacingQuality));
}
DevelopmentAction::DevelopmentAction()
	: id(-1), type(BuildStandalone), purpose(CoreCapacity), state(QueuedIntent), templateId(NoTemplate),
	  campusId(-1), slotId(-1), buildingId(-1), buildingType(-1), fromLevel(0),
	  targetLevel(1), centerX(0), centerY(0), workers(1), fallbackWaterTier(false),
	  requiresSwimmingBuilders(false), reservationId(-1), issuedTick(-1), worldSignature(0), replacesBuildingId(-1) {}
PlacementDiagnostics::PlacementDiagnostics() { clear(); }
void PlacementDiagnostics::clear()
{
	candidateCount=0; strictCandidateCount=0; fallbackCandidateCount=0;
	waterTier=0; reservationId=-1; selectedActionId=-1;
	std::fill(rejected, rejected+RejectionReasonCount, 0);
	selectedUtility=UtilityComponents();
}
Reservation::Reservation()
	: id(-1), campusId(-1), buildingId(-1), actionId(-1), permanent(false) {}
StandaloneContract::StandaloneContract()
	: buildingId(-1), buildingType(-1), centerX(0), centerY(0), maximumLevel(1),
	  reservationId(-1), preexisting(false) {}

struct Planner::Candidate
{
	Candidate() : newCampus(false) {}
	DevelopmentAction action;
	bool newCampus;
	// A food-managed upgrade whose food check is deferred: its utility is the
	// optimistic bound (best food quality) until resolveLazyCandidate runs.
	bool lazyFood=false;
	int lazyPriority=0;
	// Set by preferUpgrades when it scaled upgrades; a resolved lazy
	// candidate re-applies the same scaling to its exact utility.
	bool upgradePreferred=false;
};

Planner::Planner() { reset(); }
void Planner::clearIncrementalSelection()
{
	incrementalSelectionActive=false;
	incrementalIntentIndex=0;
	incrementalWorld=WorldState();
	incrementalIntents.clear();
	incrementalLimits=DevelopmentLimits();
	incrementalSignature=0;
	incrementalOccupancySignature=0;
	incrementalHasNetwork=false;
	incrementalCachesPrepared=false;
	incrementalRoutePreparation=0;
	incrementalCandidates.clear();
	incrementalBuildOriginCursor=0;
	incrementalBestStrict=DevelopmentAction();
	incrementalBestFallback=DevelopmentAction();
	incrementalHasStrict=false;
	incrementalHasFallback=false;
	incrementalStrictCount=0;
	incrementalFallbackCount=0;
}
void Planner::reset()
{
	clearIncrementalSelection();
	lastDiagnostics.clear(); configuredProfiles.clear(); templateList.clear();
	campusList.clear(); standaloneList.clear(); reservationMap.clear(); actionMap.clear();
	blockedIntentSignatures.clear(); coordinateQuarantines.clear(); refusedRelocations.clear();
	retryInputSignature=0;
	footprintRefs.clear(); circulationRefs.clear();
	circulationReservedTileCount=0;
	routeCacheSignature=0;routeDistanceCache[0].clear();routeDistanceCache[1].clear();
	routeParentCache[0].clear();routeParentCache[1].clear();
	waterMaskCache.clear();waterDistanceCache.clear();
	footprintDistanceCache.clear();footprintDistanceCacheSignature=0;
	materialSourceCache.clear();
	for(int resource=0;resource<MaterialCount;++resource)
	{materialDistanceCache[resource].clear();materialDistanceCacheValid[resource]=false;}
	maximumFarmCapacityCache=1;maximumFoodOpportunityCache=1;
	foodInput=AIMaximaFoodLedger::Input();
	foodResult=AIMaximaFoodLedger::Result();
	foodLedgerExcludedAction=-1;foodLedgerExcludedBuilding=-1;foodLedgerPrepared=false;
    foodCandidateType=-1;foodCandidateLevel=1;foodCandidateColony=-1;foodCandidateDemand=0;
    activeFoodCandidate=nullptr;foodQueryValid=false;candidateFoodLedgers.clear();foodLedgerEpoch=candidateSetEpoch=0;candidateSetType=-1;
	foodBaselineConsumers.clear();foodBaselineValid=false;foodServiceBaseline.clear();
	foodOpportunitySourceCache.clear();foodHaloMaximumCache.clear();
	foodHaloRadiusCache=-1;
	threatProtectionSourceCache.clear();threatPrefixCache.clear();
	protectionPrefixCache.clear();
	buildingDistanceSourceCache.clear();
	completedBuildingDistanceCache.clear();
	towerBuildingDistanceCache.clear();completedBuildingCountCache.clear();
	structureDistanceCache.clear();enemyStructureDistanceCache.clear();
	enemyStructureSourceCache.clear();enemyStructureGapCache=INT_MAX;
	foodUpgradeRetryTick.clear();
	towerRoleByBuilding.clear();towerRoleByAction.clear();
	scanOrderCache.clear();
	foodEvaluationMemo.clear();
	scoringReservedGeneration.clear();scoringAffectedGeneration.clear();
	scoringBlockedNeighbors.clear();scoringNeighborhoodCache.reset();
	scoringNeighborhoodWidth=scoringNeighborhoodHeight=0;
	scoringReservedScratch.clear();scoringAffectedScratch.clear();
	scoringGeneration=0;
	footprintReferenceRevision=1;
	configuredInnType=configuredHospitalType=configuredSchoolType=-1;
	configuredBarracksType=configuredTowerType=configuredSwarmType=-1;
	nextCampusId=1; nextReservationId=1; nextActionId=1;
}

void Planner::configure(const std::vector<BuildingProfile>& profiles,
	int innType, int hospitalType, int schoolType, int barracksType, int towerType,
	int swarmType)
{
	configuredProfiles=profiles;
	int maxType=-1;for(const auto& p:profiles)maxType=std::max(maxType,p.buildingType);
	profileIndexes.assign(maxType+1,-1);foodManagedTypes.assign(maxType+1,0);
    for(size_t i=0;i<profiles.size();++i)if(profiles[i].buildingType>=0) {
        profileIndexes[profiles[i].buildingType]=int(i);
        for(const auto& v:profiles[i].levels)if(v.feedingRate>0 || v.operatingMaterials[FoodMaterialType]>0)
            foodManagedTypes[profiles[i].buildingType]=1;
    }
    foodLedgerPrepared=false;activeFoodCandidate=nullptr;foodQueryValid=false;candidateFoodLedgers.clear();foodServiceBaseline.clear();
	configuredInnType=innType;
	configuredHospitalType=hospitalType; configuredSchoolType=schoolType;
	configuredBarracksType=barracksType; configuredTowerType=towerType;
	configuredSwarmType=swarmType;
	buildTemplates();
}

const BuildingProfile* Planner::configuredProfile(int type) const
{
	return type>=0 && size_t(type)<profileIndexes.size() && profileIndexes[type]>=0 ? &configuredProfiles[profileIndexes[type]] : nullptr;
}
bool Planner::serves(int type,int role,int level) const
{
	const auto* profile=configuredProfile(type);const auto* variant=profile?profile->atLevel(level):nullptr;
	return variant && (variant->roles&AIMaximaBuildings::roleBit(role));
}

void Planner::buildTemplates()
{
	templateList.clear();
	for(size_t p=0; p<configuredProfiles.size(); ++p)
	{
		const BuildingProfile& profile=configuredProfiles[p];
		const BuildingLevelProfile* initial=profile.atLevel(1);
		const BuildingLevelProfile* terminal=profile.atLevel(profile.maximumLevel());
		if(!initial || !terminal) continue;

		std::vector<std::pair<TemplateId,int> > descriptions;
		if(serves(profile.buildingType,configuredInnType))
		{
			descriptions.push_back(std::make_pair(InnCompact, 4));
			descriptions.push_back(std::make_pair(InnExpandable, 1));
		}
		else if(serves(profile.buildingType,configuredHospitalType))
		{
			descriptions.push_back(std::make_pair(HospitalCompact, 4));
			descriptions.push_back(std::make_pair(HospitalDispersed, 1));
		}
		else if(serves(profile.buildingType,configuredSchoolType))
			descriptions.push_back(std::make_pair(SchoolProtectedCampus, 4));
		else if(serves(profile.buildingType,configuredBarracksType))
			descriptions.push_back(std::make_pair(BarracksDefended, 1));
		else if(serves(profile.buildingType,configuredTowerType))
			descriptions.push_back(std::make_pair(TowerDefended, 1));
		else
			descriptions.push_back(std::make_pair(StandaloneReserved, 1));

		for(size_t d=0; d<descriptions.size(); ++d)
		{
			DevelopmentTemplate t; t.style=descriptions[d].first;t.id=t.style;
			if(findTemplate(t.id))t.id=static_cast<TemplateId>(TowerDefended+1+templateList.size());
			t.buildingType=profile.buildingType; t.compact=descriptions[d].second==4;
			const int maximum=(t.style==InnCompact) ? std::min(2,profile.maximumLevel())
				: profile.maximumLevel();
			const BuildingLevelProfile* slotTerminal=profile.atLevel(maximum);
			if(!slotTerminal) slotTerminal=initial;
			const Footprint envelope=profile.envelope(maximum);
			if(t.compact)
			{
				const int cellW=envelope.width;
				const int cellH=envelope.height;
				t.parcel=Footprint(0,0,cellW*2,cellH*2);
				for(int sy=0; sy<2; ++sy) for(int sx=0; sx<2; ++sx)
				{
					PlannedSlot slot; slot.index=sy*2+sx;
					slot.centerX=sx*cellW-envelope.left;
					slot.centerY=sy*cellH-envelope.top;
					slot.initialLevel=1; slot.maximumLevel=maximum;
					slot.initialFootprint=initial->footprint;
					slot.terminalFootprint=envelope;
					t.slots.push_back(slot);
				}
			}
			else
			{
				t.parcel=Footprint(0,0,envelope.width,
					envelope.height);
				PlannedSlot slot; slot.index=0;
				slot.centerX=-envelope.left;
				slot.centerY=-envelope.top;
				slot.maximumLevel=maximum; slot.initialFootprint=initial->footprint;
				slot.terminalFootprint=envelope;
				t.slots.push_back(slot);
			}
			t.accessRing.reset(t.parcel.width+2,t.parcel.height+2);
			for(int y=0; y<t.accessRing.height; ++y)
				for(int x=0; x<t.accessRing.width; ++x)
					if(x==0 || y==0 || x==t.accessRing.width-1 || y==t.accessRing.height-1)
						t.accessRing.set(x,y);
			templateList.push_back(t);
		}
	}
}

bool Planner::validateTemplates(std::string* error) const
{
	for(size_t t=0; t<templateList.size(); ++t)
	{
		const DevelopmentTemplate& item=templateList[t];
		if(item.slots.empty() || item.parcel.empty())
		{ if(error) *error="empty template"; return false; }
		std::set<int> occupied;
		const BuildingProfile* profile=configuredProfile(item.buildingType);
		if(!profile){if(error)*error="missing building profile";return false;}
		for(size_t s=0; s<item.slots.size(); ++s)
		{
			const PlannedSlot& slot=item.slots[s];
			if(slot.maximumLevel<slot.initialLevel || slot.terminalFootprint.empty())
			{ if(error) *error="invalid slot levels"; return false; }
			bool exposed=false;
			for(int dy=0; dy<slot.terminalFootprint.height; ++dy)
				for(int dx=0; dx<slot.terminalFootprint.width; ++dx)
				{
					const int x=slot.centerX+slot.terminalFootprint.left+dx;
					const int y=slot.centerY+slot.terminalFootprint.top+dy;
					if(x<0 || y<0 || x>=item.parcel.width || y>=item.parcel.height)
					{ if(error) *error="slot outside parcel"; return false; }
					const int key=y*item.parcel.width+x;
					if(!occupied.insert(key).second)
					{ if(error) *error="overlapping slots"; return false; }
					if(x==0 || y==0 || x==item.parcel.width-1 || y==item.parcel.height-1)
						exposed=true;
				}
			if(item.compact && !exposed)
			{ if(error) *error="campus member lacks outer-ring edge"; return false; }
			for(int level=slot.initialLevel;level<=slot.maximumLevel;++level)
			{
				const BuildingLevelProfile* geometry=profile->atLevel(level);
				if(!geometry){if(error)*error="missing reachable level geometry";return false;}
				for(int dy=0;dy<geometry->footprint.height;++dy)
					for(int dx=0;dx<geometry->footprint.width;++dx)
					{
						const int x=slot.centerX+geometry->footprint.left+dx;
						const int y=slot.centerY+geometry->footprint.top+dy;
						if(x<0||y<0||x>=item.parcel.width||y>=item.parcel.height)
						{if(error)*error="reachable level escapes terminal parcel";return false;}
					}
			}
		}
		if(item.style==InnCompact)
			for(size_t s=0; s<item.slots.size(); ++s)
				if(item.slots[s].maximumLevel>2)
				{ if(error) *error="compact inn reaches level 3"; return false; }
	}
	return true;
}

const DevelopmentTemplate* Planner::findTemplate(TemplateId id) const
{
	for(size_t i=0; i<templateList.size(); ++i) if(templateList[i].id==id) return &templateList[i];
	return NULL;
}

std::vector<int> Planner::footprintTiles(const WorldState& world, int centerX,
	int centerY, const Footprint& footprint) const
{
	std::vector<int> result;result.reserve(std::max(0,footprint.area()));
	for(int dy=0; dy<footprint.height; ++dy)
		for(int dx=0; dx<footprint.width; ++dx)
			result.push_back(world.index(centerX+footprint.left+dx,
				centerY+footprint.top+dy));
	sortUnique(result); return result;
}

std::vector<int> Planner::parcelTiles(const WorldState& world, int originX,
	int originY, const DevelopmentTemplate& t) const
{
	std::vector<int> result;result.reserve(std::max(0,t.parcel.area()));
	for(int dy=0; dy<t.parcel.height; ++dy)
		for(int dx=0; dx<t.parcel.width; ++dx)
			result.push_back(world.index(originX+dx,originY+dy));
	// Row-major generation is already sorted unless the rectangle wraps around
	// an edge. Avoid sorting the common non-wrapping candidate while preserving
	// the ordering required by binary-search consumers.
	if(originX<0 || originY<0 || originX+t.parcel.width>world.width
	   ||originY+t.parcel.height>world.height)
		sortUnique(result);
	return result;
}

std::vector<int> Planner::parcelRingTiles(const WorldState& world, int originX,
	int originY, const DevelopmentTemplate& t) const
{
	// Templates are rectangles.  Build their four outside edges directly instead
	// of rediscovering the perimeter from every parcel tile.
	if(t.parcel.width>=world.width||t.parcel.height>=world.height)
		return ringTiles(world,parcelTiles(world,originX,originY,t));
	std::vector<int> result;
	result.reserve(2*t.parcel.width+2*t.parcel.height);
	for(int dx=0;dx<t.parcel.width;++dx)
	{
		result.push_back(world.index(originX+dx,originY-1));
		result.push_back(world.index(originX+dx,originY+t.parcel.height));
	}
	for(int dy=0;dy<t.parcel.height;++dy)
	{
		result.push_back(world.index(originX-1,originY+dy));
		result.push_back(world.index(originX+t.parcel.width,originY+dy));
	}
	sortUnique(result);return result;
}

std::vector<int> Planner::ringTiles(const WorldState& world,
	const std::vector<int>& parcel) const
{
	std::vector<int> sorted=parcel; sortUnique(sorted);
	std::vector<int> result;
	for(size_t i=0; i<parcel.size(); ++i)
	{
		const int x=world.normalizeX(parcel[i]), y=parcel[i]/world.width;
		const int n[4]={world.index(x-1,y),world.index(x+1,y),
			world.index(x,y-1),world.index(x,y+1)};
		for(int d=0; d<4; ++d) if(!contains(sorted,n[d])) result.push_back(n[d]);
	}
	sortUnique(result); return result;
}

void Planner::ensureMaskSize(int size)
{
	if(int(footprintRefs.size())!=size)
	{
		footprintRefs.assign(size,0);
		if(++footprintReferenceRevision==0)footprintReferenceRevision=1;
		footprintDistanceCache.clear();footprintDistanceCacheSignature=0;
	}
	if(int(circulationRefs.size())!=size)
	{circulationRefs.assign(size,0);circulationReservedTileCount=0;}
	if(int(scoringReservedGeneration.size())!=size)
	{
		scoringReservedGeneration.assign(size,0);
		scoringAffectedGeneration.assign(size,0);
		scoringBlockedNeighbors.assign(size,0);
		scoringGeneration=0;
	}
}
bool Planner::isFootprintReserved(int index) const
{ return index>=0 && index<int(footprintRefs.size()) && footprintRefs[index]!=0; }
bool Planner::isCirculationReserved(int index) const
{ return index>=0 && index<int(circulationRefs.size()) && circulationRefs[index]!=0; }

bool Planner::legalTiles(const WorldState& world, const std::vector<int>& tiles,
	bool allowClearable, RejectionReason& reason, int ignoredBuildingId,
	int ignoredReservationId) const
{
	const auto existing=reservationMap.find(ignoredReservationId);
	std::set<int> ignored;
	if(ignoredBuildingId>=0)
	{
		const WorldBuilding* b=world.building(ignoredBuildingId);
		const BuildingProfile* p=b ? world.profile(b->buildingType) : NULL;
		const BuildingLevelProfile* l=(p&&b) ? p->atLevel(b->level) : NULL;
		if(l)
		{
			std::vector<int> own=footprintTiles(world,b->centerX,b->centerY,l->footprint);
			ignored.insert(own.begin(),own.end());
		}
	}
	for(size_t i=0; i<tiles.size(); ++i)
	{
		const int index=tiles[i]; const WorldTile& t=world.tiles[index];
		if(!t.discovered){reason=RejectedUndiscovered;return false;}
		if(!t.buildable){reason=RejectedTerrain;return false;}
		if(t.occupied && ignored.count(index)==0){reason=RejectedBuilding;return false;}
		if(t.blocksConstruction()){reason=t.woodReserve?RejectedReservation:RejectedPermanentResource;return false;}
		if(t.clearableResource && !allowClearable){reason=RejectedClearableResource;return false;}
		const bool ownFootprint=existing!=reservationMap.end()
			&&contains(existing->second.footprintTiles,index);
		const bool ownCirculation=existing!=reservationMap.end()
			&&contains(existing->second.circulationTiles,index);
		if(isFootprintReserved(index)&&footprintRefs[index]>unsigned(ownFootprint))
		{reason=RejectedReservation;return false;}
		if(isCirculationReserved(index)&&circulationRefs[index]>unsigned(ownCirculation))
		{reason=RejectedCirculation;return false;}
	}
	return true;
}

bool Planner::waterTierPasses(const WorldState& world,
	const std::vector<int>& parcel, int minimumDistance) const
{
	for(size_t p=0; p<parcel.size(); ++p)
		if(waterDistanceCache[parcel[p]]<minimumDistance)return false;
	return true;
}

void Planner::prepareWaterDistanceCache(const WorldState& world) const
{
	const int size=world.width*world.height;
	bool changed=int(waterMaskCache.size())!=size;
	if(!changed)
		for(int i=0;i<size;++i)
			if((waterMaskCache[i]!=0)!=world.tiles[i].irrigatingWater()){changed=true;break;}
	if(!changed&&int(waterDistanceCache.size())==size)return;

	waterMaskCache.assign(size,0);waterDistanceCache.assign(size,INT_MAX);
	auto& queue=distanceFrontiers[0];queue.clear();
	for(int i=0;i<size;++i)if(world.tiles[i].irrigatingWater())
	{
		waterMaskCache[i]=1;waterDistanceCache[i]=0;queue.push_back(i);
	}
	field::expandDistances(waterDistanceCache,queue,{world.width,world.height},field::Cardinal,INT_MAX);
}

void Planner::prepareMaterialSources(const WorldState& world) const
{
    const int size=world.width*world.height;
    bool changed=int(materialSourceCache.size())!=size;
    const auto sourceMask=[](const WorldTile& tile) -> MaterialMask {
        if(!tile.discovered) return 0;
        MaterialMask result=tile.sources();
        if(tile.foodOpportunity>0) result|=materialBit(MaterialId::Food);
        return result;
    };
    for(int i=0;i<size&&!changed;++i) changed=materialSourceCache[i]!=sourceMask(world.tiles[i]);
    if(!changed)return;
    materialSourceCache.resize(size);
    for(int i=0;i<size;++i) materialSourceCache[i]=sourceMask(world.tiles[i]);
    for(int resource=0;resource<MaterialCount;++resource) {
        materialDistanceCache[resource].clear();materialDistanceCacheValid[resource]=false;
    }
}

void Planner::prepareScoringCaches(const WorldState& world) const
{
    AIProfile::Scope profileScope(AIProfile::Phase::ScoringCaches);
    prepareMaterialSources(world);
	prepareColonyClaims(world);
	prepareFoodLedger(world);
	const int size=world.width*world.height;
	if(scoringNeighborhoodWidth!=world.width
	   ||scoringNeighborhoodHeight!=world.height)
	{
		scoringNeighborhoodWidth=world.width;
		scoringNeighborhoodHeight=world.height;
		scoringNeighborhoodCache=neighborhoodTable(world.width,world.height);

	}
	// Compare complete building source data rather than a hash: an unchanged
	// value is therefore an exact cache hit, not a probabilistic one.  Upgrading
	// is retained as an invalidation boundary even when the current coordinates
	// match; planner observation can change the represented footprint at that
	// lifecycle edge, and preserving the old rebuild point keeps match checksums
	// identical.
	std::vector<int> buildingSources;buildingSources.reserve(world.buildings.size()*5);
	completedBuildingCountCache.clear();
	for(size_t i=0;i<world.buildings.size();++i)
	{
		const WorldBuilding& building=world.buildings[i];
		buildingSources.push_back(building.id);
		buildingSources.push_back(building.buildingType);
		buildingSources.push_back(world.index(building.centerX,building.centerY));
		buildingSources.push_back(building.site?1:0);
		buildingSources.push_back(building.upgrading?1:0);
		if(!building.site)++completedBuildingCountCache[building.buildingType];
	}
	if(buildingSources!=buildingDistanceSourceCache
	   ||int(completedBuildingDistanceCache.size())!=size)
	{
		buildingDistanceSourceCache.swap(buildingSources);
		completedBuildingDistanceCache.assign(size,INT_MAX);
		towerBuildingDistanceCache.assign(size,INT_MAX);
		structureDistanceCache.assign(size,INT_MAX);
		auto& queues=distanceFrontiers;
		for(auto& queue:queues)queue.clear();
		for(size_t i=0;i<world.buildings.size();++i)
		{
			const WorldBuilding& building=world.buildings[i];
			const int index=world.index(building.centerX,building.centerY);
			if(!building.site&&completedBuildingDistanceCache[index]==INT_MAX)
			{completedBuildingDistanceCache[index]=0;queues[0].push_back(index);}
			const bool tower=serves(building.buildingType,configuredTowerType,building.level);
			DistanceField& source=tower?towerBuildingDistanceCache:structureDistanceCache;
			if(source[index]==INT_MAX){source[index]=0;queues[tower?1:2].push_back(index);}
		}
		scanOrderCache.clear(); // derived from completedBuildingDistanceCache
		DistanceField* fields[3]={&completedBuildingDistanceCache,
			&towerBuildingDistanceCache,&structureDistanceCache};
		// A four-neighbour multi-source BFS is exactly wrapped Manhattan distance,
		// which replaces a full building scan at every candidate coordinate.
		enemyStructureSourceCache.clear(); // the gap below depends on own buildings too
		for(int field=0;field<3;++field)
			field::expandDistances(*fields[field],queues[field],{world.width,world.height},field::Cardinal,INT_MAX);
	}
	// Role-sited towers measure the frontier from remembered enemy buildings.
	if(world.enemyStructures!=enemyStructureSourceCache
	   ||int(enemyStructureDistanceCache.size())!=size)
	{
		enemyStructureSourceCache=world.enemyStructures;
		enemyStructureDistanceCache.assign(size,INT_MAX);
		auto& queue=distanceFrontiers[0];queue.clear();
		for(int index:world.enemyStructures)
			if(index>=0&&index<size&&enemyStructureDistanceCache[index]==INT_MAX)
			{enemyStructureDistanceCache[index]=0;queue.push_back(index);}
		field::expandDistances(enemyStructureDistanceCache,queue,{world.width,world.height},field::Cardinal,INT_MAX);
		enemyStructureGapCache=INT_MAX;
		for(const WorldBuilding& building:world.buildings)
			if(!serves(building.buildingType,configuredTowerType,building.level))
				enemyStructureGapCache=std::min<int>(enemyStructureGapCache,
					enemyStructureDistanceCache[world.index(building.centerX,building.centerY)]);
	}
	// Footprint spacing changes only when a reservation or a building footprint
	// changes. Most placement reviews see the same sources, so retain the
	// multi-source field instead of rebuilding a complete-map BFS every time.
	uint32_t footprintSignature=2166136261u;
	hashValue(footprintSignature,uint32_t(world.width));
	hashValue(footprintSignature,uint32_t(world.height));
	hashValue(footprintSignature,footprintReferenceRevision);
	for(size_t i=0;i<world.buildings.size();++i)
	{
		const WorldBuilding& building=world.buildings[i];
		hashValue(footprintSignature,uint32_t(building.id));
		hashValue(footprintSignature,uint32_t(building.buildingType));
		hashValue(footprintSignature,uint32_t(building.level));
		hashValue(footprintSignature,uint32_t(world.index(
			building.centerX,building.centerY)));
	}
	if(int(footprintDistanceCache.size())!=size
	   ||footprintDistanceCacheSignature!=footprintSignature)
	{
		footprintDistanceCache.assign(size,INT_MAX);
		auto& footprintQueue=distanceFrontiers[0];footprintQueue.clear();
		auto addFootprintSource=[&](int index)
		{
			if(index>=0&&index<size&&footprintDistanceCache[index]==INT_MAX)
			{footprintDistanceCache[index]=0;footprintQueue.push_back(index);}
		};
		for(int i=0;i<size;++i)
			if(i<int(footprintRefs.size())&&footprintRefs[i])addFootprintSource(i);
		for(size_t i=0;i<world.buildings.size();++i)
		{
			const WorldBuilding& building=world.buildings[i];
			const BuildingProfile* profile=world.profile(building.buildingType);
			const BuildingLevelProfile* level=profile
				?profile->atLevel(std::max(1,building.level)):NULL;
			if(!level)
			{
				addFootprintSource(world.index(building.centerX,building.centerY));
				continue;
			}
			const std::vector<int> tiles=footprintTiles(world,building.centerX,
				building.centerY,level->footprint);
			for(size_t tile=0;tile<tiles.size();++tile)addFootprintSource(tiles[tile]);
		}
		field::expandDistances(footprintDistanceCache,footprintQueue,{world.width,world.height},field::Cardinal,INT_MAX);
		footprintDistanceCacheSignature=footprintSignature;
	}
	bool foodChanged=int(foodOpportunitySourceCache.size())!=size
		||foodHaloRadiusCache!=placementPolicy.foodZoneRadius;
	bool threatProtectionChanged=
		int(threatProtectionSourceCache.size())!=size*2;
	maximumFarmCapacityCache=1;maximumFoodOpportunityCache=1;
	for(int i=0;i<size;++i)
	{
		const WorldTile& tile=world.tiles[i];
		if(!foodChanged&&foodOpportunitySourceCache[i]!=tile.foodOpportunity)
			foodChanged=true;
		if(!threatProtectionChanged
		   &&(threatProtectionSourceCache[i*2]!=tile.threat
		      ||threatProtectionSourceCache[i*2+1]!=tile.protectedness))
			threatProtectionChanged=true;
		maximumFarmCapacityCache=std::max<uint64_t>(maximumFarmCapacityCache,
			tile.farmCapacity);
		maximumFoodOpportunityCache=std::max<uint64_t>(maximumFoodOpportunityCache,
			tile.foodOpportunity);
	}
	if(foodChanged)
	{
		foodHaloRadiusCache=placementPolicy.foodZoneRadius;
		foodOpportunitySourceCache.resize(size);
		foodHaloMaximumCache.assign(size,0);
		for(int i=0;i<size;++i)
			foodOpportunitySourceCache[i]=world.tiles[i].foodOpportunity;
		// Scoring asks for the strongest weighted food opportunity in the same
		// diamond around every reserved tile.  Precomputing that dilation once
		// preserves the max and integer operations while removing it per candidate.
		const int radius=foodHaloRadiusCache;
		for(int index=0;index<size;++index)
		{
			const int x=world.normalizeX(index),y=index/world.width;
			uint64_t strongest=0;
			for(int dy=-radius;dy<=radius;++dy)
				for(int dx=-(radius-std::abs(dy));
					dx<=radius-std::abs(dy);++dx)
				{
					const int distance=std::abs(dx)+std::abs(dy);
					const uint64_t opportunity=world.tile(x+dx,y+dy).foodOpportunity;
					strongest=std::max(strongest,
						opportunity*uint64_t(radius+1-distance));
				}
			foodHaloMaximumCache[index]=strongest;
		}
	}
	if(threatProtectionChanged)
	{
		threatProtectionSourceCache.resize(size*2);
		const int stride=world.width+1;
		threatPrefixCache.assign((world.height+1)*stride,0);
		protectionPrefixCache.assign((world.height+1)*stride,0);
		// Both location metrics are rectangular sums.  Summed-area tables retain
		// the exact integer totals while replacing a footprint scan with at most
		// four queries when the rectangle crosses a wrapped map edge.
		for(int y=0;y<world.height;++y)
		{
			int threatRow=0,protectionRow=0;
			for(int x=0;x<world.width;++x)
			{
				const int index=y*world.width+x;
				const WorldTile& tile=world.tiles[index];
				threatProtectionSourceCache[index*2]=tile.threat;
				threatProtectionSourceCache[index*2+1]=tile.protectedness;
				threatRow+=tile.threat;protectionRow+=tile.protectedness;
				threatPrefixCache[(y+1)*stride+x+1]=
					threatPrefixCache[y*stride+x+1]+threatRow;
				protectionPrefixCache[(y+1)*stride+x+1]=
					protectionPrefixCache[y*stride+x+1]+protectionRow;
			}
		}
	}
}

int Planner::materialDistanceAt(const WorldState& world,int materialType,
	int index) const
{
	if(materialType<0||materialType>=MaterialCount)return INT_MAX;
	if(!materialDistanceCacheValid[materialType])
	{
		const int size=world.width*world.height;
		DistanceField& distances=materialDistanceCache[materialType];
		distances.assign(size,INT_MAX);
		auto& queue=distanceFrontiers[0];queue.clear();
		for(int i=0;i<size;++i)if((materialSourceCache[i] & (1u<<materialType))!=0)
		{distances[i]=0;queue.push_back(i);}
		field::expandDistances(distances,queue,{world.width,world.height},field::Cardinal,INT_MAX);
		materialDistanceCacheValid[materialType]=true;
	}
	return materialDistanceCache[materialType][index];
}

bool Planner::requiredSourcePresent(const WorldState& world,
	const DevelopmentIntent& intent) const
{
	if(intent.requiredMaterialType<0) return true;
	for(size_t i=0; i<world.tiles.size(); ++i)
		if(world.tiles[i].discovered
		   && (intent.requiredMaterialType==1 ? world.tiles[i].foodOpportunity>0
			: (world.tiles[i].sources() & (1u<<intent.requiredMaterialType))!=0)) return true;
	return false;
}

int Planner::nearestCompletedBuildingDistance(const WorldState& world,
	int x, int y) const
{
	if(int(completedBuildingDistanceCache.size())==world.width*world.height)
		return completedBuildingDistanceCache[world.index(x,y)];
	int result=INT_MAX;
	for(size_t i=0;i<world.buildings.size();++i)
	{
		const WorldBuilding& building=world.buildings[i];
		if(building.site)continue;
		result=std::min(result,world.wrappedManhattan(x,y,
			building.centerX,building.centerY));
	}
	return result;
}

// Match production's food reach: eight-neighbor paths from the building edge,
// bounded by the same supply radius. Only discovered Food sources contribute.
std::vector<int> Planner::colonyFoodTiles(const WorldState& world, int x, int y,
	const Footprint& footprint) const
{
	// Per-thread generation-stamped depths: an unstamped cell reads as unvisited
	// (-1), replacing a full-map allocation and fill per candidate colony site.
	struct Scratch { std::vector<int> depth; std::vector<uint32_t> stamp; uint32_t generation=0; };
	thread_local Scratch scratch;
	if(scratch.stamp.size()!=world.tiles.size())
	{scratch.depth.assign(world.tiles.size(),-1);scratch.stamp.assign(world.tiles.size(),0);scratch.generation=0;}
	if(++scratch.generation==0){std::fill(scratch.stamp.begin(),scratch.stamp.end(),0);scratch.generation=1;}
	const uint32_t generation=scratch.generation;
	struct Distance
	{
		Scratch& s;uint32_t g;
		int operator[](int index) const {return s.stamp[index]==g?s.depth[index]:-1;}
		void set(int index,int value) {s.stamp[index]=g;s.depth[index]=value;}
	} distance{scratch,generation};
	std::vector<int> queue, food;
	const field::Grid grid(world.width,world.height);
	const int width=world.width, height=world.height;
	const int maskX=grid.maskX(), maskY=grid.maskY(), cellMask=int(grid.cells())-1;
	const int widthShift=maskX>=0 ? grid.widthShift() : 0;
	const int footprintX=grid.wrapX(x+footprint.left), footprintY=grid.wrapY(y+footprint.top);
	const bool swimming=world.swimmingBuilders>0;
	// Select toroidal addressing once per search. Admission and FIFO/stencil
	// order remain identical, including aliased neighbors on one-cell-wide maps.
	const auto run=[&](auto masked) {
		const auto visit=[&](int index,int depth) {
			const WorldTile& tile=world.tiles[index];
			if(distance[index]>=0 || !tile.discovered || !tile.foodTraversable
			   || tile.occupied || !tile.canTravel(swimming)
			   || (tile.resourceBlocksGround && !(tile.sources() & materialBit(MaterialId::Food)))) return;
			int relativeX,relativeY;
			if constexpr(decltype(masked)::value)
			{
				relativeX=((index&maskX)-footprintX)&maskX;
				relativeY=((index>>widthShift)-footprintY)&maskY;
			}
			else
			{
				relativeX=dimensionRemainder(index, width)-footprintX;
				relativeY=index/width-footprintY;
				if(relativeX<0) relativeX+=width;
				if(relativeY<0) relativeY+=height;
			}
			// A hypothetical building must not offer a shortcut through its footprint.
			if(relativeX<footprint.width && relativeY<footprint.height) return;
			distance.set(index,depth);queue.push_back(index);
		};
		for(int dy=-1;dy<=footprint.height;++dy)
			for(int dx=-1;dx<=footprint.width;++dx)
				if(dx==-1||dy==-1||dx==footprint.width||dy==footprint.height)
					visit(grid.index(x+footprint.left+dx,y+footprint.top+dy),0);
		field::breadthFirst(queue,[&](int index) {
			if(world.tiles[index].foodOpportunity>0) food.push_back(index);
			return distance[index]>=placementPolicy.colonySupplyRadius
				?field::Visit::Skip:field::Visit::Expand;
		},[&](int index) {
			const int depth=distance[index]+1;
			if constexpr(decltype(masked)::value)
			{
				const int column=index&maskX, row=index&~maskX;
				for(const auto offset:field::Surrounding)
					visit(((row+offset.y*width)&cellMask)+((column+offset.x)&maskX),depth);
			}
			else
				grid.neighborIndices(index,field::Surrounding,[&](int next) { visit(next,depth); });
			return field::Visit::Expand;
		});
	};
	if(grid.powerOfTwo()) run(std::true_type{});
	else run(std::false_type{});
	return food;
}

void Planner::prepareColonyClaims(const WorldState& world,int excludeAction) const
{
	++colonyClaimsEpoch;
	colonyFoodClaims.assign(world.tiles.size(),0);colonyAnchors.clear();
	const auto claim=[&](int x,int y,const Footprint& footprint) {
		colonyAnchors.push_back(std::make_pair(x,y));
		for(int index:colonyFoodTiles(world,x,y,footprint))colonyFoodClaims[index]=1;
	};
	for(const WorldBuilding& building:world.buildings)
	{
		if(!serves(building.buildingType,configuredSwarmType,building.level)
		   && !serves(building.buildingType,configuredInnType,building.level))continue;
		const BuildingProfile* profile=world.profile(building.buildingType);
		const BuildingLevelProfile* level=profile?profile->atLevel(std::max(1,building.level)):NULL;
		if(level)claim(building.centerX,building.centerY,level->footprint);
	}
	for(const auto& entry:actionMap)
	{
		const DevelopmentAction& action=entry.second;
		if(action.id==excludeAction || (!serves(action.buildingType,configuredSwarmType,action.targetLevel)
		   && !serves(action.buildingType,configuredInnType,action.targetLevel)))continue;
		if(action.state==ParcelReserved||action.state==CreateIssued||action.state==SiteObserved)
			claim(action.centerX,action.centerY,action.initialFootprint);
	}
}

uint64_t Planner::colonyUnclaimedFoodInWindow(const WorldState& world,int left,int top,
	int width,int height) const
{
	// Summed-area table of unclaimed food opportunity, a pure function of the
	// current claims and this world; rebuilt when either changes (and after load).
	const int W=world.width,H=world.height,stride=W+1;
	if(colonyPrefixEpoch!=colonyClaimsEpoch||colonyPrefixWorld!=&world||colonyPrefixTick!=world.tick
	   ||int(colonyFoodPrefix.size())!=(W+1)*(H+1))
	{
		colonyFoodPrefix.assign(size_t(W+1)*(H+1),0);
		for(int y=0;y<H;++y)
		{
			uint64_t row=0;
			for(int x=0;x<W;++x)
			{
				const int index=y*W+x;
				if(!(index<int(colonyFoodClaims.size())&&colonyFoodClaims[index]))
					row+=world.tiles[index].foodOpportunity;
				colonyFoodPrefix[(y+1)*stride+x+1]=colonyFoodPrefix[y*stride+x+1]+row;
			}
		}
		colonyPrefixEpoch=colonyClaimsEpoch;colonyPrefixWorld=&world;colonyPrefixTick=world.tick;
	}
	const auto sum=[&](int x,int y,int w,int h)->uint64_t
	{
		return colonyFoodPrefix[(y+h)*stride+x+w]-colonyFoodPrefix[y*stride+x+w]
			-colonyFoodPrefix[(y+h)*stride+x]+colonyFoodPrefix[y*stride+x];
	};
	if(width>=W){left=0;width=W;}
	if(height>=H){top=0;height=H;}
	const int x=world.normalizeX(left),y=world.normalizeY(top);
	const int firstWidth=std::min(width,W-x),secondWidth=width-firstWidth;
	const int firstHeight=std::min(height,H-y),secondHeight=height-firstHeight;
	uint64_t total=sum(x,y,firstWidth,firstHeight);
	if(secondWidth)total+=sum(0,y,secondWidth,firstHeight);
	if(secondHeight)
	{
		total+=sum(x,0,firstWidth,secondHeight);
		if(secondWidth)total+=sum(0,0,secondWidth,secondHeight);
	}
	return total;
}

std::pair<int,int> Planner::colonyBenefitUpperBound(const WorldState& world,
	const DevelopmentAction& action) const
{
	// colonyFoodTiles reaches at most radius+1 tiles beyond the footprint, so the
	// unclaimed food in that window bounds the food colonyBenefit can count.
	const Footprint& f=action.initialFootprint;
	const int reach=placementPolicy.colonySupplyRadius+1;
	const uint64_t food=colonyUnclaimedFoodInWindow(world,action.centerX+f.left-reach,
		action.centerY+f.top-reach,f.width+2*reach,f.height+2*reach);
	const int capacity=int(std::min<uint64_t>(1000000,food/65536));
	return colonyBenefitFrom(world,action,capacity);
}

int Planner::colonyAnchorDistance(const WorldState& world,int x,int y) const
{
	int distance=INT_MAX;
	for(const auto& anchor:colonyAnchors)
		distance=std::min(distance,world.wrappedManhattan(x,y,anchor.first,anchor.second));
	return distance;
}

std::pair<int,int> Planner::colonyBenefit(const WorldState& world,
	const DevelopmentAction& action) const
{
	// Within one scan slice the world and claims are fixed, and a colony site is
	// checked, bounded and scored in turn: reuse its flood fill.
	const std::array<int,7> key{action.centerX,action.centerY,action.initialFootprint.left,
		action.initialFootprint.top,action.initialFootprint.width,action.initialFootprint.height,action.workers};
	if(colonyBenefitMemoActive&&colonyBenefitMemoValid&&colonyBenefitMemoKey==key&&colonyBenefitMemoType==action.buildingType)
		return colonyBenefitMemo;
	const auto result=computeColonyBenefit(world,action);
	if(colonyBenefitMemoActive)
	{colonyBenefitMemoKey=key;colonyBenefitMemoType=action.buildingType;colonyBenefitMemo=result;colonyBenefitMemoValid=true;}
	return result;
}

std::pair<int,int> Planner::computeColonyBenefit(const WorldState& world,
	const DevelopmentAction& action) const
{
	long long food=0;
	for(int index:colonyFoodTiles(world,action.centerX,action.centerY,action.initialFootprint))
		if(!colonyFoodClaims[index])food+=world.tiles[index].foodOpportunity;
	const int capacity=int(std::min(1000000LL,food/65536));
	return colonyBenefitFrom(world,action,capacity);
}

std::pair<int,int> Planner::colonyBenefitFrom(const WorldState& world,
	const DevelopmentAction& action,int capacity) const
{
	const int distance=colonyAnchorDistance(world,action.centerX,action.centerY);
	if(distance==INT_MAX)return std::make_pair(0,0);
	// A transparent cost proxy, not an invented precise completion-time estimate:
	// material deliveries + builder-distance. More distant sites must earn their cost.
	long long cost=1+static_cast<long long>(distance)*std::max(1,action.workers);
	const BuildingProfile* profile=world.profile(action.buildingType);
	const BuildingLevelProfile* level=profile?profile->atLevel(1):NULL;
	if(level)for(int amount:level->constructionMaterials)cost+=amount;
	return std::make_pair(capacity,int(capacity*100LL/cost));
}

bool Planner::colonyCandidatePasses(const WorldState& world,
	const DevelopmentIntent& intent,const DevelopmentAction& action,
	RejectionReason& reason) const
{
	if(intent.purpose!=ColonySeed)return true;
	const int distance=colonyAnchorDistance(world,action.centerX,action.centerY);
	if(distance==INT_MAX||distance<placementPolicy.colonyMinimumAnchorDistance)
	{reason=RejectedColonyDistance;return false;}
	for(int index:action.parcelTiles)
		if(world.tiles[index].threat>placementPolicy.colonyMaximumThreat)
		{reason=RejectedColonyThreat;return false;}
	// Too little food even in the whole reachable window: reject without the flood fill.
	if(colonyBenefitUpperBound(world,action).first<placementPolicy.colonyMinimumFood)
	{reason=RejectedColonyCorn;return false;}
	const auto benefit=colonyBenefit(world,action);
	if(benefit.first<placementPolicy.colonyMinimumFood)
	{reason=RejectedColonyCorn;return false;}
	if(benefit.second<placementPolicy.colonyMinimumValue)
	{reason=RejectedNegativeUtility;return false;}
	return true;
}

bool Planner::foodManagedType(int buildingType) const
{
    return placementPolicy.foodLedgerEnabled && buildingType>=0
        && size_t(buildingType)<foodManagedTypes.size() && foodManagedTypes[buildingType];
}

int Planner::foodDemandFor(int buildingType, int level) const
{
	const auto* p=configuredProfile(buildingType);const auto* v=p?p->atLevel(level):nullptr;
	return v ? v->operatingMaterials[FoodMaterialType] : 0;
}

std::array<int,MaterialCount> Planner::operatingTrips(const WorldState& world,int x,int y,
    const std::array<int,MaterialCount>& independent,const std::array<int,MaterialCount>& production) const
{
    std::array<int,MaterialCount> trips{};
    for(int r=0;r<MaterialCount;++r)if(independent[r]>0 || production[r]>0) {
        int distance=materialDistanceAt(world,r,world.index(x,y));
        if(distance==INT_MAX)distance=placementPolicy.foodSupplyRadius+placementPolicy.foodUnreachablePenaltyTiles;
        trips[r]=int(std::min<long long>(INT_MAX,std::max(1LL,
            static_cast<long long>(placementPolicy.carrierFixedTicksPerTrip)+2LL*placementPolicy.carrierTicksPerTile*distance)));
    }
    return trips;
}

void Planner::prepareFoodLedger(const WorldState& world, int excludeAction,
	int excludeBuilding,int candidateType,int candidateLevel,int candidateColony) const
{
    AIProfile::Scope profileScope(AIProfile::Phase::FoodLedger);
	using namespace AIMaximaFoodLedger;
	// An appraisal reads the replaced building's standing from the full ledger
	// of the same world, so refresh that baseline before excluding anything.
	const bool batch=foodBaselineBatch && foodBaselineBatch->world==&world;
	if(excludeBuilding>=0 && !(batch && foodBaselineBatch->ready
		&& foodBaselineBatch->excludeAction==excludeAction))
		prepareFoodLedger(world,excludeAction,-1);
	foodResult.clear();foodInput.consumers.clear();
	foodLedgerExcludedAction=excludeAction;foodLedgerExcludedBuilding=excludeBuilding;
	foodLedgerPrepared=true;activeFoodCandidate=nullptr;foodQueryValid=false;
    if(candidateType<0)++foodLedgerEpoch;
    foodCandidateType=candidateType;foodCandidateLevel=candidateLevel;foodCandidateColony=candidateColony;foodCandidateDemand=0;
    std::vector<const BuildingLevelProfile*> profiles;
    std::vector<int> colonies;
    std::vector<const WorldBuilding*> buildings;
    foodCandidateIndependent={};foodCandidateProduction={};foodCandidateFeeding=0;
	if(!placementPolicy.foodLedgerEnabled)return;
    if(candidateType<0)prepareMaterialSources(world);
	const int size=world.width*world.height;
	if(size<=0)return;
	foodInput.setDimensions(world.width,world.height);
	foodInput.policy.supplyRadius=placementPolicy.foodSupplyRadius;
	foodInput.policy.qualityBandTiles=placementPolicy.foodQualityBandTiles;
	foodInput.policy.unreachablePenaltyTiles=
		placementPolicy.foodUnreachablePenaltyTiles;
    int queryWidth=1,queryHeight=1;
    for(const auto& profile:world.profiles)for(const auto& level:profile.levels) {
        queryWidth=std::max(queryWidth,level.footprint.width);
        queryHeight=std::max(queryHeight,level.footprint.height);
    }
    foodLedger.reserveQueryFootprint(foodInput,queryWidth,queryHeight);
	foodInput.yield.resize(size);foodInput.traversable.resize(size);
	for(int i=0;i<size;++i)
	{
		const WorldTile& tile=world.tiles[i];
		foodInput.yield[i]=tile.protectedYield;
		// The same reach rule production harvesting uses: wheat may be walked
		// through, anything else solid may not.
		foodInput.traversable[i]=(tile.discovered&&tile.foodTraversable
			&&!tile.occupied&&tile.canTravel(world.swimmingBuilders>0)
			&&(!tile.resourceBlocksGround || (tile.sources() & materialBit(MaterialId::Food))))?1:0;
	}
	// An authorized upgrade already owns its larger demand: it claims at the
	// level it is becoming, or the ledger would hand that wheat to someone else
	// and take it back again on the next pass.
	std::map<int,int> pendingLevel;
	std::map<int,bool> colonyBuilding;
	for(std::map<int,DevelopmentAction>::const_iterator i=actionMap.begin();
		i!=actionMap.end();++i)
	{
		const DevelopmentAction& action=i->second;
		if(action.id==excludeAction||!activeState(action.state))continue;
		if(action.buildingId>=0&&action.purpose==ColonySeed)
			colonyBuilding[action.buildingId]=true;
		if(action.type==UpgradeBuilding&&action.buildingId>=0
		   &&foodManagedType(action.buildingType))
			pendingLevel[action.buildingId]=std::max(pendingLevel[action.buildingId],
				action.targetLevel);
	}
	for(size_t b=0;b<world.buildings.size();++b)
	{
		const WorldBuilding& building=world.buildings[b];
		if(!foodManagedType(building.buildingType))continue;
		// A relocation is judged as if the building it replaces were gone.
		if(building.id==excludeBuilding)continue;
		const BuildingProfile* profile=world.profile(building.buildingType);
		if(!profile)continue;
		int level=std::max(1,building.level);
		const std::map<int,int>::const_iterator pending=pendingLevel.find(building.id);
		if(pending!=pendingLevel.end())level=std::max(level,pending->second);
		const BuildingLevelProfile* shape=profile->atLevel(level);
		if(!shape)continue;
		ConsumerInput consumer;
		consumer.key=building.id;
		consumer.kind=serves(building.buildingType,configuredInnType,building.level)
			?InnConsumer:SwarmConsumer;
		consumer.stage=building.site?SiteStage:CompletedStage;
		consumer.level=level;
		consumer.demand=foodDemandFor(building.buildingType,level);
		consumer.centerX=building.centerX;consumer.centerY=building.centerY;
		consumer.left=shape->footprint.left;consumer.top=shape->footprint.top;
		consumer.width=shape->footprint.width;consumer.height=shape->footprint.height;
		consumer.colony=colonyBuilding.count(building.id)>0;
		consumer.retirable=!building.site && shape->foodRetirable && (shape->roles==AIMaximaBuildings::roleBit(AIMaximaBuildings::Feeding) || shape->roles==AIMaximaBuildings::roleBit(AIMaximaBuildings::Production));
		foodInput.consumers.push_back(consumer);
        profiles.push_back(shape);colonies.push_back(world.feedingColonyAt(consumer.centerX,consumer.centerY));buildings.push_back(&building);
	}
	// Planned inns and swarms claim as soon as their parcel is reserved, so a
	// second one cannot be placed against wheat the first already needs.
	for(std::map<int,DevelopmentAction>::const_iterator i=actionMap.begin();
		i!=actionMap.end();++i)
	{
		const DevelopmentAction& action=i->second;
		if(action.id==excludeAction||!activeState(action.state))continue;
		if(action.type!=BuildCampusMember&&action.type!=BuildStandalone)continue;
		if(!foodManagedType(action.buildingType))continue;
		if(action.buildingId>=0&&world.building(action.buildingId))continue;
		ConsumerInput consumer;
		// Planned actions cannot collide with building ids in the same ledger.
		consumer.key=-(action.id+1);
		consumer.kind=serves(action.buildingType,configuredInnType,action.targetLevel)
			?InnConsumer:SwarmConsumer;
		consumer.stage=ReservedStage;
		consumer.level=1;
		consumer.demand=foodDemandFor(action.buildingType,1);
		consumer.centerX=action.centerX;consumer.centerY=action.centerY;
		consumer.left=action.initialFootprint.left;
		consumer.top=action.initialFootprint.top;
		consumer.width=action.initialFootprint.width;
		consumer.height=action.initialFootprint.height;
		consumer.colony=action.purpose==ColonySeed;
		consumer.retirable=false;
		foodInput.consumers.push_back(consumer);
        const auto* profile=world.profile(action.buildingType);
        profiles.push_back(profile?profile->atLevel(1):nullptr);
        colonies.push_back(world.feedingColonyAt(consumer.centerX,consumer.centerY));buildings.push_back(nullptr);
	}
    const auto* candidateProfile=world.profile(candidateType);
    const auto* candidate=candidateProfile?candidateProfile->atLevel(candidateLevel):nullptr;
    if(candidate) {profiles.push_back(candidate);colonies.push_back(candidateColony);buildings.push_back(nullptr);}
    std::vector<std::vector<int>> demand;
    for(const auto& colony:world.feedingColonies)demand.push_back(colony.demand);
    std::vector<AIMaxima::FeedingProvider> providers;
    for(size_t i=0;i<profiles.size();++i) {
        const auto* profile=profiles[i];
        providers.push_back({colonies[i],profile?profile->feedingRate:0,profile?profile->feedingMask:0,profile?profile->feedingRecipients:std::vector<Uint8>{}});
    }
    const auto meals=AIMaxima::allocateFeedingDemand(demand,providers);
    for(size_t i=0;i<profiles.size();++i) {
        const auto* profile=profiles[i];if(!profile)continue;
        const auto* building=buildings[i];
        std::array<int,MaterialCount> independent{},production{};
        int feedingPackets=0;
        const long long feeding=world.feedingColonies.empty()?profile->feedingRate:meals[i];
        const bool livePlan=building && !building->site && building->level==profile->level && building->plannedCarriers>=0;
        if(livePlan) {
            production=AIMaxima::productionPacketCeiling(profile->productionRecipes,building->productionRatios);
            production[FoodMaterialType]=int(std::min<long long>(INT_MAX,
                static_cast<long long>(production[FoodMaterialType])*profile->productionDemandPercent/100));
        } else std::copy_n(profile->productionMaterials,MaterialCount,production.begin());
        for(int r=0;r<MaterialCount;++r) {
            const long long mealCost=profile->feedingRate>0?
                (static_cast<long long>(profile->feedingMaterials[r])*feeding+profile->feedingRate-1)/profile->feedingRate:0;
            // Explicit independent components avoid subtracting saturated sums.
            // Unknown planner-only profiles retain their historical projection.
            const int other=profile->initialCarriers<0?
                std::max(0,profile->operatingMaterials[r]-profile->feedingMaterials[r]-profile->productionMaterials[r]):profile->independentMaterials[r];
            independent[r]=int(std::min<long long>(INT_MAX,other+mealCost));
            if(r==FoodMaterialType)feedingPackets=int(std::min<long long>(INT_MAX,mealCost));
        }
        const int requested=livePlan?building->plannedCarriers:profile->initialCarriers;
        const int carriers=requested<0?-1:std::min(requested,profile->operatingAssignmentLimit);
        const bool real=i<foodInput.consumers.size();
        const bool located=candidateColony>=0 && size_t(candidateColony)<world.feedingColonies.size();
        const int x=real?foodInput.consumers[i].centerX:located?world.feedingColonies[candidateColony].x:0;
        const int y=real?foodInput.consumers[i].centerY:located?world.feedingColonies[candidateColony].y:0;
        // Initializing distance fields happens here, outside all candidate loops.
        const auto claim=AIMaxima::operatingClaim(independent,production,carriers,operatingTrips(world,x,y,independent,production));
        if(real) {
            foodInput.consumers[i].demand=claim.total[FoodMaterialType];
            foodInput.consumers[i].productionDemand=claim.production[FoodMaterialType];
            auto& plan=foodInput.consumers[i].operating;
            plan.carriers=carriers;plan.independent=independent;plan.production=production;
            plan.trips=operatingTrips(world,x,y,independent,production);
            plan.fixedTicks=placementPolicy.carrierFixedTicksPerTrip;
            plan.ticksPerTile=placementPolicy.carrierTicksPerTile;
        } else {
            foodCandidateDemand=claim.total[FoodMaterialType];
            foodCandidateIndependent=independent;foodCandidateProduction=production;foodCandidateFeeding=feedingPackets;
        }
    }
	// Upgrade appraisals read claims and service reach, never the all-map best
	// new-site result. Keep that expensive result for complete director ledgers.
	evaluateFoodLedgerMemo(candidateType>=0 || batch
        ?AIMaximaFoodLedger::EvaluationMode::CandidateQuery:AIMaximaFoodLedger::EvaluationMode::Full);
	if(excludeBuilding<0 && candidateType<0)
	{
		foodBaselineConsumers=foodResult.consumers;
        foodServiceBaseline.serviceResidual=foodResult.serviceResidual;
        foodServiceBaseline.independentClaimed=foodResult.independentClaimed;
		foodBaselineValid=true;
		if(batch)
		{
			foodBaselineBatch->excludeAction=excludeAction;
			foodBaselineBatch->ready=true;
		}
	}
}

bool Planner::relocationCandidatePasses(const WorldState& world,
	const DevelopmentIntent& intent,const DevelopmentAction& action,
	RejectionReason& reason) const
{
	if(intent.purpose!=Relocation)return true;
	if(!appraiseRelocation(world,action,intent.replacesBuildingId).viable)
	{reason=RejectedNegativeUtility;return false;}
	return true;
}

Planner::RelocationAppraisal Planner::appraiseRelocation(const WorldState& world,
	const DevelopmentAction& action,int replacesBuildingId) const
{
	RelocationAppraisal appraisal;
	const PlacementPolicy& p=placementPolicy;
	if(!p.relocationEnabled||!p.foodLedgerEnabled)return appraisal;
	const WorldBuilding* old=world.building(replacesBuildingId);
	if(!old||old->site||old->buildingType!=action.buildingType
	   ||!foodManagedType(action.buildingType))return appraisal;
	// The old building's standing comes from a ledger that still contains it;
	// preparing the excluded ledger below refreshes that baseline first.
	if(!foodLedgerPrepared||foodCandidateType>=0||foodLedgerExcludedBuilding!=replacesBuildingId
	   ||!foodBaselineValid)
		prepareFoodLedger(world,action.id,replacesBuildingId);
    const int replacementDemand=prepareFeedingCandidate(world,action);
    if(replacementDemand<=0)return appraisal;
	const AIMaximaFoodLedger::ConsumerResult* current=NULL;
	for(size_t i=0;i<foodBaselineConsumers.size();++i)
		if(foodBaselineConsumers[i].key==replacesBuildingId)
		{current=&foodBaselineConsumers[i];break;}
	if(!current||current->demand<=0)return appraisal;
	appraisal.oldQuality=current->quality;
	appraisal.oldCoverage=current->coveragePercent;
	const long long demand=replacementDemand;
	const long long claimed=current->claimed;
	// The candidate's standing among everyone else once the old one is gone.
    appraisal.newQuality=foodQuery.quality;
    const long long newClaimed=std::min(demand,foodQuery.residual);
	appraisal.newCoverage=int(newClaimed*100/demand);
	// Savings per tick, in worker-ticks scaled by the ledger's RateScale.
	// Distance saves a shorter round trip on every unit that keeps flowing;
	// coverage stops paying the unreachable penalty on units that did not.
	const long long qualityGain=static_cast<long long>(
		appraisal.oldQuality-appraisal.newQuality)
		*p.relocationDistanceRealisationPercent/100;
	const long long flowing=std::min(claimed,newClaimed);
	const long long distanceSaving=flowing*2*p.carrierTicksPerTile*qualityGain/100;
	const long long penaltyTicks=p.carrierFixedTicksPerTrip
		+2LL*p.carrierTicksPerTile*(p.foodSupplyRadius+p.foodUnreachablePenaltyTiles);
	const long long coverageSaving=(newClaimed-claimed)*penaltyTicks;
	appraisal.savingPerTick=distanceSaving+coverageSaving;
	// Cost: every level up to the current one is rebuilt, and each delivered
	// unit is one carrier trip from its nearest source plus one build step.
	const BuildingProfile* profile=world.profile(action.buildingType);
	const int index=world.index(action.centerX,action.centerY);
	long long cost=0;
	for(int level=1;level<=std::max(1,old->level);++level)
	{
		const BuildingLevelProfile* rebuilt=profile?profile->atLevel(level):NULL;
		if(!rebuilt)continue;
		for(int r=0;r<MaterialCount;++r)
		{
			const int units=rebuilt->constructionMaterials[r];
			if(units<=0)continue;
			int distance=materialDistanceAt(world,r,index);
			if(distance==INT_MAX)
				distance=p.foodSupplyRadius+p.foodUnreachablePenaltyTiles;
			cost+=units*(p.carrierFixedTicksPerTrip+2LL*p.carrierTicksPerTile*distance
				+p.builderTicksPerStep);
		}
	}
	appraisal.cost=cost*p.relocationCostMarginPercent/100;
	if(appraisal.savingPerTick<=0)return appraisal;
	appraisal.paybackTicks=appraisal.cost*AIMaximaFoodLedger::RateScale
		/appraisal.savingPerTick;
	const bool distanceGain=qualityGain
		>=static_cast<long long>(p.relocationMinGainTiles)*100;
	const bool coverageGain=appraisal.newCoverage-appraisal.oldCoverage
		>=p.relocationMinCoverageGainPercent;
	appraisal.viable=(distanceGain||coverageGain)
		&&appraisal.paybackTicks<=p.relocationPaybackHorizonTicks;
	return appraisal;
}

void Planner::evaluateFoodLedgerMemo(AIMaximaFoodLedger::EvaluationMode mode) const
{
	// Ledger::evaluate is a pure function of its input and mode (the ledger keeps
	// only per-query scratch), and the same ledger is rebuilt several times per
	// development cycle: reuse a recent identical evaluation.
	for(size_t i=0;i<foodEvaluationMemo.size();++i)
	{
		auto& entry=foodEvaluationMemo[i];
		if(entry.mode!=mode || !entry.input.sameEvaluationInput(foodInput))continue;
		foodResult=entry.result;
		std::rotate(foodEvaluationMemo.begin(),foodEvaluationMemo.begin()+i,foodEvaluationMemo.begin()+i+1);
		return;
	}
	foodLedger.evaluate(foodInput,foodResult,mode);
	if(foodEvaluationMemo.size()<3)foodEvaluationMemo.emplace_back();
	std::rotate(foodEvaluationMemo.rbegin(),foodEvaluationMemo.rbegin()+1,foodEvaluationMemo.rend());
	foodEvaluationMemo.front().mode=mode;
	foodEvaluationMemo.front().input=foodInput;
	foodEvaluationMemo.front().result=foodResult;
}

const AIMaximaFoodLedger::Result& Planner::evaluateFoodLedger(
	const WorldState& world) const
{
	prepareFoodLedger(world);
	return foodResult;
}

void Planner::prepareFeedingCandidateSet(const WorldState& world,int type,int level,int excludedAction,int excludedBuilding,int onlyColony) const
{
    AIProfile::Scope profileScope(AIProfile::Phase::FeedingCandidates);
    if(world.feedingColonies.empty())return;
    if(candidateSetEpoch==foodLedgerEpoch && candidateSetType==type && candidateSetLevel==level
        && candidateSetExcludedAction==excludedAction && candidateSetExcludedBuilding==excludedBuilding
        && (candidateSetColony<0 || candidateSetColony==onlyColony)
        && candidateFoodLedgers.size()==world.feedingColonies.size())return;
    if(!foodLedgerPrepared || foodLedgerExcludedAction!=excludedAction || foodLedgerExcludedBuilding!=excludedBuilding)
        prepareFoodLedger(world,excludedAction,excludedBuilding);
    // Spatial scans need every colony; a fixed-position upgrade needs only one.
    // Querying another colony selects a result; it never copies a map grid.
    auto baseline=std::move(foodResult);
    auto baselineConsumers=std::move(foodInput.consumers);
    activeFoodCandidate=nullptr;
    candidateFoodLedgers.clear();candidateFoodLedgers.resize(world.feedingColonies.size());
    const size_t begin=onlyColony<0?0:size_t(onlyColony);
    const size_t end=onlyColony<0?world.feedingColonies.size():begin+1;
    AIProfile::work(AIProfile::Work::CandidateColonies,end-begin);
    for(size_t colony=begin;colony<end;++colony) {
        prepareFoodLedger(world,excludedAction,excludedBuilding,type,level,int(colony));
        candidateFoodLedgers[colony].result=std::move(foodResult);
        candidateFoodLedgers[colony].demand=foodCandidateDemand;
        candidateFoodLedgers[colony].feeding=foodCandidateFeeding;
        candidateFoodLedgers[colony].independent=foodCandidateIndependent;
        candidateFoodLedgers[colony].production=foodCandidateProduction;
    }
    foodResult=std::move(baseline);foodInput.consumers=std::move(baselineConsumers);
    foodLedgerExcludedAction=excludedAction;foodLedgerExcludedBuilding=excludedBuilding;
    foodCandidateType=-1;foodCandidateColony=-1;
    candidateSetType=type;candidateSetLevel=level;candidateSetExcludedAction=excludedAction;
    candidateSetExcludedBuilding=excludedBuilding;candidateSetEpoch=foodLedgerEpoch;
    candidateSetColony=onlyColony;
}

int Planner::prepareFeedingCandidate(const WorldState& world,const DevelopmentAction& action) const
{
    const int level=std::max(1,action.targetLevel);
    const auto* profile=configuredProfile(action.buildingType);
    const auto* variant=profile?profile->atLevel(level):nullptr;
    if(!variant)return 0;
    const int replaced=action.replacesBuildingId>=0?action.replacesBuildingId:action.type==UpgradeBuilding?action.buildingId:-1;
    const int excludeAction=actionMap.count(action.id)?action.id:-1;
    std::array<int,MaterialCount> independent{},production{};
    int colony=-1,feedingTransferLimit=0;
    if(world.feedingColonies.empty()) {
        if(!foodLedgerPrepared || foodLedgerExcludedAction!=excludeAction || foodLedgerExcludedBuilding!=replaced)
            prepareFoodLedger(world,excludeAction,replaced);
        activeFoodCandidate=nullptr;
        std::copy_n(variant->productionMaterials,MaterialCount,production.begin());
        for(int r=0;r<MaterialCount;++r)independent[r]=variant->initialCarriers<0?
            std::max(0,variant->operatingMaterials[r]-variant->productionMaterials[r]):
            int(std::min<long long>(INT_MAX,static_cast<long long>(variant->independentMaterials[r])+variant->feedingMaterials[r]));
    } else {
        colony=world.feedingColonyAt(action.centerX,action.centerY);
        prepareFeedingCandidateSet(world,action.buildingType,level,excludeAction,replaced,
            action.type==UpgradeBuilding?colony:-1);
        activeFoodCandidate=&candidateFoodLedgers[colony];
        independent=activeFoodCandidate->independent;production=activeFoodCandidate->production;
        feedingTransferLimit=activeFoodCandidate->feeding;
    }
    const auto& shape=action.initialFootprint;
    const std::array<int,12> key{action.buildingType,level,action.centerX,action.centerY,
        shape.left,shape.top,shape.width,shape.height,excludeAction,replaced,colony,placementPolicy.foodMarginPercent};
    if(foodQueryValid && foodQueryEpoch==foodLedgerEpoch && foodQueryKey==key)
        return foodCandidateDemand=foodQuery.demand;
    AIMaximaFoodLedger::ConsumerInput candidate;
    candidate.centerX=action.centerX;candidate.centerY=action.centerY;
    candidate.left=shape.left;candidate.top=shape.top;candidate.width=shape.width;candidate.height=shape.height;
    auto& plan=candidate.operating;plan.independent=independent;plan.production=production;
    plan.carriers=variant->initialCarriers;
    plan.fixedTicks=placementPolicy.carrierFixedTicksPerTrip;plan.ticksPerTile=placementPolicy.carrierTicksPerTile;
    plan.trips=operatingTrips(world,action.centerX,action.centerY,independent,production);
    auto pessimisticTrips=plan.trips;
    pessimisticTrips[FoodMaterialType]=int(std::min<long long>(INT_MAX,std::max(1,plan.fixedTicks)+
        2LL*plan.ticksPerTile*(placementPolicy.foodSupplyRadius+placementPolicy.foodUnreachablePenaltyTiles)));
    const auto minimum=AIMaxima::operatingClaim(independent,production,plan.carriers,pessimisticTrips);
    const auto bound=foodLedger.residualUpperBound(foodInput,selectedFoodResult(),action.centerX,
        action.centerY,shape.left,shape.top,shape.width,shape.height,true);
    if(independent[FoodMaterialType]==0 && production[FoodMaterialType]==0)foodQuery={};
    else if(bound<minimum.total[FoodMaterialType]) {
        foodQuery={minimum.total[FoodMaterialType],minimum.production[FoodMaterialType],
            (placementPolicy.foodSupplyRadius+placementPolicy.foodUnreachablePenaltyTiles)*100,bound,0,false};
    } else foodQuery=foodLedger.operatingQuery(foodInput,selectedFoodResult(),candidate,placementPolicy.foodMarginPercent,
        &foodServiceBaseline,feedingTransferLimit);
    foodQueryValid=true;foodQueryEpoch=foodLedgerEpoch;foodQueryKey=key;
    return foodCandidateDemand=foodQuery.demand;
}

bool Planner::foodCandidatePasses(const WorldState& world,
	const DevelopmentIntent* intent, const DevelopmentAction& action,
	RejectionReason& reason) const
{
	if(!foodManagedType(action.buildingType))return true;
	if(action.type!=BuildCampusMember&&action.type!=BuildStandalone)return true;
	// Colonies settle land that has no protected farm yet, so they keep their
	// own new-food rule. They still claim in the ledger like any other building.
	const DevelopmentPurpose purpose=intent?intent->purpose:action.purpose;
	if(purpose==ColonySeed)return true;
	const int demand=prepareFeedingCandidate(world,action);
	if(demand<=0)return true;
	// The first inn and the first swarm have nothing to be measured against and
	// would otherwise deadlock a settlement that has not started farming.
	const AIMaximaFoodLedger::ConsumerKind kind=
		serves(action.buildingType,configuredInnType,action.targetLevel)
			?AIMaximaFoodLedger::InnConsumer:AIMaximaFoodLedger::SwarmConsumer;
	size_t existing=0;
	for(size_t i=0;i<selectedFoodResult().consumers.size();++i)
		if(selectedFoodResult().consumers[i].kind==kind)++existing;
	if(existing==0)return true;
    if(!foodQuery.feasible)
    {reason=RejectedFoodCapacity;return false;}

	return true;
}

bool Planner::foodUpgradePasses(const WorldState& world,
	const DevelopmentAction& action, RejectionReason& reason) const
{
    AIProfile::Scope profileScope(AIProfile::Phase::FoodUpgrade);
	if(!foodManagedType(action.buildingType))return true;
	if(action.type!=UpgradeBuilding)return true;
    const int demand=prepareFeedingCandidate(world,action);
    if(demand<=0)return true;
    if(!foodQuery.feasible) {reason=RejectedFoodCapacity;return false;}
	return true;
}

int Planner::foodLocationQuality(const WorldState& world,
	const DevelopmentAction& action) const
{
    if(!foodManagedType(action.buildingType))return 0;
    if(foodQualityCeiling>=0)return foodQualityCeiling; // bound pass: no walk
	const int demand=prepareFeedingCandidate(world,action);
	if(demand<=0)return 0;
    const long long reach=foodQuery.residual;
	const int capacity=int(std::clamp(reach*100/demand,0LL,100LL));
	if(capacity<=0)return 0;
	// Capacity says whether the wheat is there; the route says what carrying it
	// costs. Most sites reach twice their demand, so capacity alone ties them
	// all at a hundred and siting goes distance-blind: measured, Maxima's inns
	// cut wheat nineteen tiles out where Cabino's cut at nine, and by the
	// carrier constants that is twice the worker-ticks for the same wheat.
	// Price the round trip against a reference site, so this is throughput per
	// worker-tick rather than an arbitrary distance penalty.
    const int tiles=std::max(0,foodQuery.quality/100);
	const int trip=placementPolicy.carrierFixedTicksPerTrip
		+2*placementPolicy.carrierTicksPerTile*tiles;
	const int reference=placementPolicy.carrierFixedTicksPerTrip
		+2*placementPolicy.carrierTicksPerTile*8;
	const int nearness=clamp100(int(100LL*reference/std::max(1,trip)));
	return clamp100((capacity+2*nearness)/3);
}

uint32_t Planner::stateSignature(const WorldState& world) const
{
	return stateSignature(world.computeSignature());
}

uint32_t Planner::stateSignature(uint32_t worldSignature) const
{
	uint32_t signature=worldSignature;
	for(size_t i=0;i<footprintRefs.size();++i)if(footprintRefs[i])
	{hashValue(signature,uint32_t(i)^0x46505249u);hashValue(signature,footprintRefs[i]);}
	for(size_t i=0;i<circulationRefs.size();++i)if(circulationRefs[i])
	{hashValue(signature,uint32_t(i)^0x43495243u);hashValue(signature,circulationRefs[i]);}
	for(size_t i=0;i<campusList.size();++i)
	{hashValue(signature,uint32_t(campusList[i].id));hashValue(signature,uint32_t(campusList[i].templateId));}
	return signature;
}

void Planner::prepareRouteCache(const WorldState& world,int orientation) const
{
    AIProfile::Scope profileScope(AIProfile::Phase::RouteCache);
	const int size=world.width*world.height;
	std::vector<int>& distance=routeDistanceCache[orientation];
	std::vector<int>& parent=routeParentCache[orientation];
	distance.assign(size,INT_MAX);parent.assign(size,-1);
	typedef std::pair<int,int> QueueEntry;
	std::priority_queue<QueueEntry,std::vector<QueueEntry>,
		std::greater<QueueEntry> > queue;
	for(int index=0; index<size; ++index)
	{
		const int x=world.normalizeX(index),y=index/world.width;
		const int other=orientation==0?world.index(x+1,y):world.index(x,y+1);
		if(isCirculationReserved(index)&&isCirculationReserved(other))
		{distance[index]=0;queue.push(QueueEntry(0,index));}
	}
	field::traversePriority(queue,{world.width,world.height},field::Cardinal,
		[](const QueueEntry& entry){return entry.second;},
		[&](const QueueEntry& entry){return entry.first==distance[entry.second]
			?field::Visit::Expand:field::Visit::Skip;},
		[&](const QueueEntry& entry,int px,int py) {
			const int cost=entry.first,current=entry.second;
			const int next=world.index(px,py);
			const int nx=world.normalizeX(next),ny=next/world.width;
			const int other=orientation==0?world.index(nx+1,ny):world.index(nx,ny+1);
			const int pair[2]={next,other}; bool pass=true,pairAlreadyNetwork=true;
			int stepCost=1;
			for(int k=0;k<2;++k)
			{
				const WorldTile& tile=world.tiles[pair[k]];
				// Circulation needs walkable land, not a buildable grass tile.
				if(!tile.discovered||!tile.canWalk()||tile.occupied||tile.blocksConstruction()
				   ||isFootprintReserved(pair[k])) {pass=false;break;}
				pairAlreadyNetwork=pairAlreadyNetwork&&isCirculationReserved(pair[k]);
				if(!isCirculationReserved(pair[k]))
				{
					stepCost+=tile.clearableResource
						? placementPolicy.routeClearableResourceCost : 0;
					stepCost+=tile.farmCapacity
						? placementPolicy.routeFarmCost : 0;
					stepCost+=tile.fertility
						? placementPolicy.routeFertilityCost : 0;
				}
			}
			if(!pass)return;
			if(pairAlreadyNetwork)stepCost=0;
			const int nextCost=cost+stepCost;
			if(nextCost<distance[next]
			   ||(distance[next]>0&&nextCost==distance[next]
			      &&(parent[next]<0||current<parent[next])))
			{
				distance[next]=nextCost;parent[next]=current;
				queue.push(QueueEntry(nextCost,next));
			}
		});
}

bool Planner::routeArtery(const WorldState& world, const std::vector<int>& ring,
	int workers, bool hasNetwork, uint32_t cacheSignature,
	std::vector<int>& route,
	RejectionReason& reason) const
{
	route.clear();
	// Reused per thread: routing runs for every candidate that reaches it.
	thread_local std::vector<int> targets[2];
	targets[0].clear();targets[1].clear();
	for(size_t i=0;i<ring.size();++i)
	{
		const int x=world.normalizeX(ring[i]),y=ring[i]/world.width;
		if(std::binary_search(ring.begin(),ring.end(),world.index(x+1,y)))
			targets[0].push_back(ring[i]);
		if(std::binary_search(ring.begin(),ring.end(),world.index(x,y+1)))
			targets[1].push_back(ring[i]);
	}
	if(targets[0].empty() && targets[1].empty()) {reason=RejectedAccess;return false;}

	if(!hasNetwork)
	{
		if(!world.buildings.empty() && world.swimmingBuilders<workers)
		{
			// A land-connected preexisting ring is installed during adoption. Reaching
			// this branch with buildings present therefore means a new island.
			reason=RejectedIslandBuilders; return false;
		}
		return true;
	}

	const int size=world.width*world.height;
	int selectedCost=INT_MAX,selectedOrientation=-1,selectedTarget=-1;
	if(routeCacheSignature!=cacheSignature
	   ||int(routeDistanceCache[0].size())!=size)
	{
		for(int orientation=0;orientation<2;++orientation)
			prepareRouteCache(world,orientation);
		routeCacheSignature=cacheSignature;
	}
	for(int orientation=0; orientation<2; ++orientation)
	{
		const std::vector<int>& distance=routeDistanceCache[orientation];
		int best=-1;
		for(size_t i=0;i<targets[orientation].size();++i)
		{
			const int target=targets[orientation][i];
			if(distance[target]!=INT_MAX && (best<0 || distance[target]<distance[best]
			   || (distance[target]==distance[best]&&target<best))) best=target;
		}
		if(best>=0&&(distance[best]<selectedCost
		   ||(distance[best]==selectedCost&&(selectedOrientation<0
		      ||orientation<selectedOrientation
		      ||(orientation==selectedOrientation&&best<selectedTarget)))))
		{selectedCost=distance[best];selectedOrientation=orientation;
		 selectedTarget=best;}
	}
	if(selectedTarget>=0)
	{
		const std::vector<int>& selectedParent=routeParentCache[selectedOrientation];
		for(int at=selectedTarget;at>=0;at=selectedParent[at])
		{
			const int x=world.normalizeX(at),y=at/world.width;
			const int other=selectedOrientation==0?world.index(x+1,y):world.index(x,y+1);
			if(!isCirculationReserved(at))route.push_back(at);
			if(!isCirculationReserved(other))route.push_back(other);
			if(selectedParent[at]<0)break;
		}
		sortUnique(route);return true;
	}
	if(world.swimmingBuilders>=workers) return true; // root a new land component
	reason=RejectedIslandBuilders; return false;
}

bool Planner::addBuildCandidatesRange(const WorldState& world,
	const DevelopmentIntent& intent, uint32_t signature,
	bool hasNetwork, std::vector<Candidate>& candidates,
	size_t& originCursor, size_t originBudget,
	DevelopmentAction& bestStrictAction, bool& hasStrict, size_t& strictCount,
	DevelopmentAction& bestFallbackAction, bool& hasFallback, size_t& fallbackCount)
{
	const size_t mapArea=size_t(world.width)*size_t(world.height);
	const size_t totalOrigins=templateList.size()*mapArea;
	if(intent.unmetCount<=0) { originCursor=totalOrigins; return true; }
	// A relocation is judged, scored and capacity-checked with the building it
	// replaces removed from the ledger; every other intent sees the full one.
	const int excludeBuilding=intent.purpose==Relocation?intent.replacesBuildingId:-1;
	if(!foodLedgerPrepared||foodCandidateType>=0||foodLedgerExcludedBuilding!=excludeBuilding
	   ||foodLedgerExcludedAction!=-1)
		prepareFoodLedger(world,-1,excludeBuilding);
    if(foodManagedType(intent.buildingType))prepareFeedingCandidateSet(world,intent.buildingType,1,-1,excludeBuilding);
	const std::pair<int,int> key(intent.buildingType,int(intent.purpose));
	std::map<std::pair<int,int>,uint32_t>::const_iterator blocked=
		blockedIntentSignatures.find(key);
	if(blocked!=blockedIntentSignatures.end() && blocked->second==retrySignature(intent,signature))
	{ originCursor=totalOrigins; return true; }
	if(originCursor==0&&!requiredSourcePresent(world,intent))
	{
		lastDiagnostics.rejected[RejectedRequiredSource]++;
		blockedIntentSignatures[key]=retrySignature(intent,signature);
		DevelopmentAction missing;missing.id=nextActionId++;
		missing.state=RequiredSourceMissing;missing.buildingType=intent.buildingType;
		missing.purpose=intent.purpose;
		missing.replacesBuildingId=intent.replacesBuildingId;
		missing.workers=intent.workers;missing.worldSignature=signature;
		actionMap[missing.id]=missing;
		originCursor=totalOrigins;return true;
	}

	// The selector only needs the best candidate from each intent.  Retaining
	// every legal parcel duplicates several tile vectors thousands of times on
	// large maps, even though all but one are discarded immediately afterwards.
	// Stream the same total ordering into one strict and one fallback winner.
	Candidate bestStrict, bestFallback;
	if(hasStrict)bestStrict.action=bestStrictAction;
	if(hasFallback)bestFallback.action=bestFallbackAction;
	auto retainCandidate=[&](const Candidate& candidate, bool fallbackTier)
	{
		Candidate& best=fallbackTier ? bestFallback : bestStrict;
		bool& present=fallbackTier ? hasFallback : hasStrict;
		size_t& count=fallbackTier ? fallbackCount : strictCount;
		++count;
		if(!present || candidateBetter(candidate,best))
		{
			best=candidate;
			present=true;
		}
	};
	// Existing campuses are always considered before consuming more land, but
	// only on the first slice of this intent.
	if(originCursor==0 && intent.purpose!=ForwardSupport)for(size_t c=0;c<campusList.size();++c)
	{
		Campus& campus=campusList[c]; const DevelopmentTemplate* t=findTemplate(campus.templateId);
		if(!t)continue;
		for(size_t s=0;s<campus.slots.size();++s)
		{
			if(campus.slots[s].unusable||campus.slots[s].buildingId>=0
			   ||campus.slots[s].actionId>=0)continue;
			PlannedSlot slot;
			if(!campusMemberSlot(*t,s,intent.buildingType,slot))continue;
			Candidate candidate;
			candidate.action.type=BuildCampusMember;candidate.action.templateId=t->id;
			candidate.action.purpose=intent.purpose;
			candidate.action.replacesBuildingId=intent.replacesBuildingId;
			candidate.action.campusId=campus.id;candidate.action.slotId=int(s);
			candidate.action.buildingType=intent.buildingType;
			candidate.action.centerX=world.normalizeX(campus.originX+slot.centerX);
			candidate.action.centerY=world.normalizeY(campus.originY+slot.centerY);
			candidate.action.workers=intent.workers;candidate.action.targetLevel=1;
			candidate.action.initialFootprint=slot.initialFootprint;
			candidate.action.terminalFootprint=slot.terminalFootprint;
			candidate.action.parcelTiles=footprintTiles(world,candidate.action.centerX,
				candidate.action.centerY,slot.terminalFootprint);
			RejectionReason reason=RejectedTerrain;
			if(!colonyCandidatePasses(world,intent,candidate.action,reason))
			{lastDiagnostics.rejected[reason]++;continue;}
			if(!foodCandidatePasses(world,&intent,candidate.action,reason))
			{lastDiagnostics.rejected[reason]++;continue;}
			if(!relocationCandidatePasses(world,intent,candidate.action,reason))
			{lastDiagnostics.rejected[reason]++;continue;}
			const std::vector<int> initialTiles=footprintTiles(world,
				candidate.action.centerX,candidate.action.centerY,
				slot.initialFootprint);
			const int coordinateKey=world.index(candidate.action.centerX,
				candidate.action.centerY);
			std::map<int,uint32_t>::const_iterator quarantine=
				coordinateQuarantines.find(coordinateKey);
			// A failed engine coordinate is a local fact. Unrelated discovery and
			// resource changes elsewhere continually alter the world signature, so
			// do not let those changes reactivate the same broken campus slot.
			if(quarantine!=coordinateQuarantines.end())
			{lastDiagnostics.rejected[RejectedQuarantine]++;continue;}
			reason=RejectedTerrain; bool legal=true;
			for(size_t i=0;i<candidate.action.parcelTiles.size();++i)
			{
				const WorldTile& tile=world.tiles[candidate.action.parcelTiles[i]];
				if(!tile.discovered){reason=RejectedUndiscovered;legal=false;break;}
				if(!tile.buildable){reason=RejectedTerrain;legal=false;break;}
				if(tile.occupied){reason=RejectedBuilding;legal=false;break;}
				if(tile.blocksConstruction()){reason=tile.woodReserve?RejectedReservation:RejectedPermanentResource;legal=false;break;}
				bool conflict=false;
				for(std::map<int,Reservation>::const_iterator reservation=
					reservationMap.begin(); reservation!=reservationMap.end(); ++reservation)
					if(reservation->second.campusId!=candidate.action.campusId
					   &&contains(reservation->second.footprintTiles,
						candidate.action.parcelTiles[i]))
					{conflict=true;break;}
				if(conflict){reason=RejectedReservation;legal=false;break;}
				// Resources outside the immediate footprint may remain inside the
				// long-lived upgrade reservation; reservations never request clearing.
			}
			for(size_t i=0;i<initialTiles.size()&&legal;++i)
				if(world.tiles[initialTiles[i]].clearableResource)
				{reason=RejectedClearableResource;legal=false;}
			if(!legal){lastDiagnostics.rejected[reason]++;continue;}
			candidate.action.fallbackWaterTier=campus.fallbackWaterTier;
			candidate.action.utility=scoreCandidate(world,&intent,candidate);
			retainCandidate(candidate,campus.fallbackWaterTier);
		}
	}

	size_t processed=0;
	colonyBenefitMemoActive=true;colonyBenefitMemoValid=false;
	struct MemoScope{bool& active;~MemoScope(){active=false;}} memoScope{colonyBenefitMemoActive};
	while(originCursor<totalOrigins&&processed<std::max<size_t>(1,originBudget))
	{
		const size_t ti=originCursor/mapArea;
		const DevelopmentTemplate& t=templateList[ti];
		if(t.buildingType!=intent.buildingType || (intent.purpose==ForwardSupport && t.compact))
		{
			originCursor=(ti+1)*mapArea;
			continue;
		}
		const size_t origin=size_t(scanOrder(world)[originCursor++%mapArea]);
		++processed;
		const int originY=int(origin/size_t(world.width));
		const int originX=int(size_t(world.normalizeX(int(origin))));
		{
				Candidate candidate;candidate.newCampus=t.compact;
				candidate.action.type=t.compact?BuildCampusMember:BuildStandalone;
				candidate.action.purpose=intent.purpose;
				candidate.action.replacesBuildingId=intent.replacesBuildingId;
				candidate.action.templateId=t.id;candidate.action.slotId=0;
				candidate.action.buildingType=intent.buildingType;
				candidate.action.centerX=world.normalizeX(originX+t.slots[0].centerX);
				candidate.action.centerY=world.normalizeY(originY+t.slots[0].centerY);
				candidate.action.workers=intent.workers;candidate.action.targetLevel=1;
				candidate.action.initialFootprint=t.slots[0].initialFootprint;
				candidate.action.terminalFootprint=t.slots[0].terminalFootprint;
                if(intent.purpose==ForwardSupport && !AIMaxima::ForwardSupport::accepts(world,
                    AIMaxima::ForwardSupport::front(intent),candidate.action.centerX,candidate.action.centerY))
                {++lastDiagnostics.rejected[RejectedAuthorization];continue;}
				std::vector<int> sharedEdge,neighborFootprint;
				const int adjoining=adjoiningBarracks(world,candidate.action,
					sharedEdge,neighborFootprint);
				RejectionReason reason=RejectedTerrain;
				// Reject illegal rectangles before allocating their parcel vector.
				// Most origins fail this inexpensive pass, so materialize tile lists
				// only for candidates that can reach the scoring stages.
				bool parcelLegal=true;
				for(int dy=0;dy<t.parcel.height&&parcelLegal;++dy)
					for(int dx=0;dx<t.parcel.width;++dx)
					{
						const int index=world.index(originX+dx,originY+dy);
						const WorldTile& tile=world.tiles[index];
						if(!tile.discovered)
						{reason=RejectedUndiscovered;parcelLegal=false;break;}
						if(!tile.buildable)
						{reason=RejectedTerrain;parcelLegal=false;break;}
						if(tile.occupied)
						{reason=RejectedBuilding;parcelLegal=false;break;}
                        if(intent.purpose==ForwardSupport && tile.threat>0)
                        {reason=RejectedAuthorization;parcelLegal=false;break;}
						if(tile.blocksConstruction())
						{reason=tile.woodReserve?RejectedReservation:RejectedPermanentResource;parcelLegal=false;break;}
						if(isFootprintReserved(index))
						{reason=RejectedReservation;parcelLegal=false;break;}
						if(isCirculationReserved(index)&&!contains(sharedEdge,index))
						{reason=RejectedCirculation;parcelLegal=false;break;}
					}
				if(!parcelLegal)
				{lastDiagnostics.rejected[reason]++;continue;}
				candidate.action.parcelTiles=parcelTiles(world,originX,originY,t);
				// Once a strict-tier site exists no fallback-tier site can be chosen, so
				// a colony whose optimistic benefit cannot beat it skips the flood fill.
				if(intent.purpose==ColonySeed&&hasStrict)
				{
					Candidate probe=candidate;probe.action.fallbackWaterTier=false;
					probe.action.utility=UtilityComponents();
					probe.action.utility.conqueredGain=colonyBenefitUpperBound(world,candidate.action).second;
					probe.action.utility.total=placementPolicy.score(probe.action.utility,ColonySeed,100);
					if(!candidateBetter(probe,bestStrict))continue;
				}
				if(!colonyCandidatePasses(world,intent,candidate.action,reason))
				{lastDiagnostics.rejected[reason]++;continue;}
				// The food check walks the map, so it runs last: after every cheap
				// rejection and only for candidates that could still win.
				if(!relocationCandidatePasses(world,intent,candidate.action,reason))
				{lastDiagnostics.rejected[reason]++;continue;}
				const std::vector<int> initialTiles=footprintTiles(world,
					candidate.action.centerX,candidate.action.centerY,
					candidate.action.initialFootprint);
				bool initialClear=true;
				for(size_t i=0;i<initialTiles.size();++i)
					if(world.tiles[initialTiles[i]].clearableResource)
					{initialClear=false;break;}
				if(!initialClear)
				{lastDiagnostics.rejected[RejectedClearableResource]++;continue;}
				candidate.action.accessTiles=parcelRingTiles(world,originX,originY,t);
				if(adjoining>=0)
					candidate.action.accessTiles.erase(std::remove_if(
						candidate.action.accessTiles.begin(),candidate.action.accessTiles.end(),
						[&](int index){return contains(neighborFootprint,index);}),
						candidate.action.accessTiles.end());
				bool ringLegal=true;
				for(size_t i=0;i<candidate.action.accessTiles.size();++i)
				{
					const int index=candidate.action.accessTiles[i];const WorldTile& tile=world.tiles[index];
					if(!tile.discovered){reason=RejectedUndiscovered;ringLegal=false;break;}
					if(!tile.buildable||tile.occupied||tile.blocksConstruction()
					   ||isFootprintReserved(index)){reason=RejectedAccess;ringLegal=false;break;}
				}
				if(!ringLegal){lastDiagnostics.rejected[reason]++;continue;}
				// Checks that read only the parcel run before routing.
				const int coordinateKey=world.index(candidate.action.centerX,candidate.action.centerY);
				std::map<int,uint32_t>::const_iterator quarantine=coordinateQuarantines.find(coordinateKey);
				if(quarantine!=coordinateQuarantines.end())
				{lastDiagnostics.rejected[RejectedQuarantine]++;continue;}
				bool fallbackTier=false;
				if(waterTierPasses(world,candidate.action.parcelTiles,6))fallbackTier=false;
				else if(waterTierPasses(world,candidate.action.parcelTiles,5))fallbackTier=true;
				else {lastDiagnostics.rejected[RejectedWaterTier]++;continue;}
				// The fallback tier is used only when no strict site exists at all.
				if(fallbackTier&&hasStrict)continue;
				candidate.action.fallbackWaterTier=fallbackTier;
				const bool walksFood=foodManagedType(candidate.action.buildingType)&&intent.purpose!=ColonySeed;
				const Candidate& best=fallbackTier ? bestFallback : bestStrict;
				const bool contested=fallbackTier ? hasFallback : hasStrict;
				// Branch and bound. Utility only falls as the route, farm loss and a
				// worse food supply are added, so a score with no artery, no farm loss
				// and the best food quality bounds the candidate. One that cannot beat
				// the tier's current best cannot win: skip its routing, walk and score.
				if(contested)
				{
					optimisticScoring=true;foodQualityCeiling=walksFood?100:0;
					candidate.action.utility=scoreCandidate(world,&intent,candidate);
					optimisticScoring=false;foodQualityCeiling=-1;
					if(!candidateBetter(candidate,best))continue;
				}
				if(placementPolicy.arteryRoutingEnabled
				   && !routeArtery(world,candidate.action.accessTiles,intent.workers,
					hasNetwork,signature,candidate.action.arteryTiles,reason))
				{lastDiagnostics.rejected[reason]++;continue;}
				// Origins rejected by the rectangle checks are cheap; origins reaching
				// routing and scoring are not. Charge a deterministic extra weight so
				// the per-update budget tracks CPU work without using wall-clock timing,
				// which would make networked matches hardware-dependent.
				processed+=63;
				bool ringConnected=false;
				for(size_t n=0;n<candidate.action.accessTiles.size()&&!ringConnected;++n)
				{
					const int index=candidate.action.accessTiles[n];
					const int x=world.normalizeX(index),y=index/world.width;
					ringConnected=isCirculationReserved(index)
						&&(isCirculationReserved(world.index(x+1,y))
						   ||isCirculationReserved(world.index(x,y+1)));
				}
				candidate.action.requiresSwimmingBuilders=placementPolicy.arteryRoutingEnabled
					&&hasNetwork
					&&candidate.action.arteryTiles.empty()&&!ringConnected;
				bool routeCrossesParcel=false;
				for(size_t r=0;r<candidate.action.arteryTiles.size();++r)
					if(contains(candidate.action.parcelTiles,candidate.action.arteryTiles[r]))
					{routeCrossesParcel=true;break;}
				if(routeCrossesParcel){lastDiagnostics.rejected[RejectedCirculation]++;continue;}
				if(walksFood)
				{
					// With the route known, bound again before the food walk.
					if(contested)
					{
						foodQualityCeiling=100;
						candidate.action.utility=scoreCandidate(world,&intent,candidate);
						foodQualityCeiling=-1;
						if(!candidateBetter(candidate,best))continue;
					}
					if(!foodCandidatePasses(world,&intent,candidate.action,reason))
					{lastDiagnostics.rejected[reason]++;continue;}
				}
				// A colony's score is its food benefit alone (PlacementPolicy::score),
				// so its role-location food walk would be discarded: skip it.
				if(intent.purpose==ColonySeed)foodQualityCeiling=0;
				candidate.action.utility=scoreCandidate(world,&intent,candidate);
				foodQualityCeiling=-1;
				retainCandidate(candidate,fallbackTier);
		}
	}
	bestStrictAction=bestStrict.action;
	bestFallbackAction=bestFallback.action;
	if(originCursor<totalOrigins)return false;
	lastDiagnostics.strictCandidateCount+=strictCount;
	lastDiagnostics.fallbackCandidateCount+=fallbackCount;
	// A relocation scanned to the end with nothing acceptable is refused; the
	// executor reads this rather than waiting for its offer to expire.
	if(intent.purpose==Relocation&&!hasStrict&&!hasFallback)
		refusedRelocations.insert(intent.replacesBuildingId);
	// The fallback tier is searched only when no strict legal candidate exists.
	if(hasStrict)
	{
		candidates.push_back(bestStrict);
		lastDiagnostics.candidateCount+=strictCount;
	}
	else if(hasFallback)
	{
		candidates.push_back(bestFallback);
		lastDiagnostics.candidateCount+=fallbackCount;
	}
	return true;
}

void Planner::addBuildCandidates(const WorldState& world,
	const DevelopmentIntent& intent, uint32_t signature,
	bool hasNetwork, std::vector<Candidate>& candidates)
{
	size_t cursor=0,strictCount=0,fallbackCount=0;
	DevelopmentAction bestStrict,bestFallback;
	bool hasStrict=false,hasFallback=false;
	while(!addBuildCandidatesRange(world,intent,signature,hasNetwork,candidates,
		cursor,size_t(-1),bestStrict,hasStrict,strictCount,
		bestFallback,hasFallback,fallbackCount)) {}
}

int Planner::findCampusIndex(int id) const
{ for(size_t i=0;i<campusList.size();++i)if(campusList[i].id==id)return int(i);return -1; }
int Planner::findStandaloneIndex(int buildingId) const
{ for(size_t i=0;i<standaloneList.size();++i)if(standaloneList[i].buildingId==buildingId)return int(i);return -1; }
int Planner::adjoiningBarracks(const WorldState& world,const DevelopmentAction& action,
	std::vector<int>& sharedEdge,std::vector<int>& neighborFootprint) const
{
	sharedEdge.clear();neighborFootprint.clear();
	if(action.type!=BuildStandalone||!serves(action.buildingType,configuredBarracksType,action.targetLevel))
		return -1;
	const Footprint& f=action.terminalFootprint;
	const BuildingProfile* profile=configuredProfile(action.buildingType);
	if(!profile||f.empty())return -1;
	// Only fixed-size barracks can share an edge without sacrificing upgrades.
	for(const auto& level:profile->levels)
		if(level.footprint.left!=f.left||level.footprint.top!=f.top
		   ||level.footprint.width!=f.width||level.footprint.height!=f.height)return -1;
	for(const auto& contract:standaloneList)
	{
		if(!serves(contract.buildingType,configuredBarracksType))continue;
		const WorldBuilding* building=world.building(contract.buildingId);
		if(!building||building->site||building->upgrading)continue;
		const bool horizontal=world.normalizeY(action.centerY)==world.normalizeY(building->centerY)
			&&(world.normalizeX(action.centerX-building->centerX)==f.width
			   ||world.normalizeX(building->centerX-action.centerX)==f.width);
		const bool vertical=world.normalizeX(action.centerX)==world.normalizeX(building->centerX)
			&&(world.normalizeY(action.centerY-building->centerY)==f.height
			   ||world.normalizeY(building->centerY-action.centerY)==f.height);
		if(!horizontal&&!vertical)continue;
		const auto reservation=reservationMap.find(contract.reservationId);
		if(reservation==reservationMap.end())continue;
		const auto footprint=footprintTiles(world,building->centerX,building->centerY,f);
		if(footprint!=reservation->second.footprintTiles)continue;
		const auto parcel=footprintTiles(world,action.centerX,action.centerY,f);
		const auto ring=ringTiles(world,footprint);
		std::vector<int> edge;bool legal=true;
		for(int index:ring)
		{
			if(contains(parcel,index))
			{
				// Never consume another building's access or a shared artery.
				if(!contains(reservation->second.circulationTiles,index)
				   ||circulationRefs[index]!=1){legal=false;break;}
				edge.push_back(index);
			}
			else
			{
				const auto& tile=world.tiles[index];
				// Preserve three complete sides of access on the older barracks.
				if(!contains(reservation->second.circulationTiles,index)
				   ||!tile.discovered||!tile.buildable||tile.occupied||tile.blocksConstruction()
				   ||isFootprintReserved(index)){legal=false;break;}
			}
		}
		if(!legal||edge.size()!=size_t(horizontal?f.height:f.width))continue;
		sharedEdge=edge;neighborFootprint=footprint;return contract.reservationId;
	}
	return -1;
}
bool Planner::campusMemberSlot(const DevelopmentTemplate& campus, size_t slotIndex,
	int buildingType, PlannedSlot& slot) const
{
	if(slotIndex>=campus.slots.size())return false;
	slot=campus.slots[slotIndex];
	if(campus.buildingType==buildingType)return true;
	// The saved template owns the parcel geometry; each member keeps its own
	// upgrade limits and location scoring regardless of who founded the campus.
	if(campus.style!=InnCompact&&campus.style!=HospitalCompact
	   &&campus.style!=SchoolProtectedCampus)return false;
	if(!serves(buildingType,configuredInnType)&&!serves(buildingType,configuredHospitalType)
	   &&!serves(buildingType,configuredTowerType)&&!serves(buildingType,configuredSchoolType))return false;
	const BuildingProfile* profile=configuredProfile(buildingType);
	if(!profile)return false;
	const int maximum=serves(buildingType,configuredInnType)
		?std::min(2,profile->maximumLevel()):profile->maximumLevel();
	const Footprint reserved=slot.terminalFootprint;
	for(int level=1;level<=maximum;++level)
	{
		const BuildingLevelProfile* geometry=profile->atLevel(level);
		if(!geometry)return false;
		const Footprint& footprint=geometry->footprint;
		if(footprint.empty()||footprint.left<reserved.left||footprint.top<reserved.top
		   ||footprint.left+footprint.width>reserved.left+reserved.width
		   ||footprint.top+footprint.height>reserved.top+reserved.height)return false;
	}
	if(maximum<1)return false;
	slot.initialLevel=1;slot.maximumLevel=maximum;
	slot.initialFootprint=profile->atLevel(1)->footprint;
	slot.terminalFootprint=profile->envelope(maximum);
	return true;
}
int Planner::contractMaximumLevel(int buildingId, int buildingType) const
{
	const int standalone=findStandaloneIndex(buildingId);
	if(standalone>=0)return standaloneList[standalone].maximumLevel;
	for(size_t c=0;c<campusList.size();++c)
	{
		const DevelopmentTemplate* t=findTemplate(campusList[c].templateId);
		if(!t)continue;
		for(size_t s=0;s<campusList[c].slots.size();++s)
			if(campusList[c].slots[s].buildingId==buildingId)
			{
				PlannedSlot slot;
				return campusMemberSlot(*t,s,buildingType,slot)?slot.maximumLevel:0;
			}
	}
	return 0;
}
int Planner::contractReservationId(int buildingId, int buildingType) const
{
	const int standalone=findStandaloneIndex(buildingId);
	if(standalone>=0)return standaloneList[standalone].reservationId;
	for(size_t c=0;c<campusList.size();++c)
	{
		const DevelopmentTemplate* t=findTemplate(campusList[c].templateId);
		if(!t)continue;
		for(size_t s=0;s<campusList[c].slots.size();++s)
			if(campusList[c].slots[s].buildingId==buildingId)
			{
				PlannedSlot slot;
				if(!campusMemberSlot(*t,s,buildingType,slot))continue;
				for(std::map<int,Reservation>::const_iterator r=reservationMap.begin();r!=reservationMap.end();++r)
					if(r->second.campusId==campusList[c].id&&r->second.permanent)return r->first;
			}
	}
	return -1;
}

void Planner::addUpgradeAndRepairCandidates(const WorldState& world,
	const DevelopmentLimits& limits, std::vector<Candidate>& candidates)
{
    AIProfile::Scope profileScope(AIProfile::Phase::UpgradeCandidates); AIProfile::work(AIProfile::Work::UpgradeBuildings,world.buildings.size());
	FoodBaselineBatch baselineBatch(world,foodBaselineBatch);
	for(size_t b=0;b<world.buildings.size();++b)
	{
		const WorldBuilding& building=world.buildings[b];
		if(building.site||building.upgrading)continue;
		bool alreadyActive=false;
		for(std::map<int,DevelopmentAction>::const_iterator a=actionMap.begin();a!=actionMap.end();++a)
			if(activeState(a->second.state)&&a->second.buildingId==building.id)
			{alreadyActive=true;break;}
		if(alreadyActive)continue;
		const BuildingProfile* profile=world.profile(building.buildingType);
		if(!profile)continue;

		if(building.hp<building.hpMax)
		{
			if(!limits.repairAllowed(building.buildingType) || !profile->atLevel(building.level)->repairable
			   || !repairWanted(world,building))
				continue;
			Candidate candidate;candidate.action.type=RepairBuilding;
			candidate.action.buildingId=building.id;candidate.action.buildingType=building.buildingType;
			candidate.action.fromLevel=building.level;candidate.action.targetLevel=building.level;
			candidate.action.centerX=building.centerX;candidate.action.centerY=building.centerY;
			candidate.action.workers=1;RejectionReason reason=RejectedUpgradeContract;
			if(!revalidate(world,candidate.action,&reason))
			{lastDiagnostics.rejected[reason]++;continue;}
			candidate.action.utility=scoreCandidate(world,NULL,candidate);
			candidates.push_back(candidate);
			continue;
		}
		if(!limits.allowUpgrades)continue;
		const auto* nextVariant=profile->atLevel(building.level+1);if(!nextVariant || !nextVariant->available)continue;
		const int priority=limits.upgradePriority(building.buildingType,building.level);
		if(priority==0)continue;
		if(building.level==1 && limits.activeLevel1Upgrades>=limits.level1Upgrades)continue;
		if(building.level>=2 && (!limits.allowLevel2Upgrades
		   ||limits.activeLevel2Upgrades>=limits.level2Upgrades))continue;
		if(building.level<1||building.level>=profile->maximumLevel())continue;
		const int maximum=contractMaximumLevel(building.id,building.buildingType);
		if(maximum<=building.level){lastDiagnostics.rejected[RejectedUpgradeContract]++;continue;}
		if(serves(building.buildingType,configuredSchoolType,building.level)&&building.level==2)
		{
			bool specialistActive=false;
			for(std::map<int,DevelopmentAction>::const_iterator a=actionMap.begin();
				a!=actionMap.end();++a)
				if(activeState(a->second.state)&&a->second.type==UpgradeBuilding
				   &&serves(a->second.buildingType,configuredSchoolType)
				   &&a->second.targetLevel==3){specialistActive=true;break;}
			if(specialistActive)continue;
		}
		Candidate candidate;candidate.action.type=UpgradeBuilding;
		candidate.action.buildingId=building.id;candidate.action.buildingType=building.buildingType;
		candidate.action.fromLevel=building.level;candidate.action.targetLevel=building.level+1;
		candidate.action.centerX=building.centerX;candidate.action.centerY=building.centerY;
		candidate.action.workers=building.level==1
			? placementPolicy.upgradeLevel1Workers
			: placementPolicy.upgradeLevel2Workers;
		RejectionReason reason=RejectedUpgradeContract;
		if(!revalidate(world,candidate.action,&reason))
		{lastDiagnostics.rejected[reason]++;continue;}
		// A larger inn must be backed by wheat it can actually reach, so badly
		// sited inns stop collecting upgrades that starve their neighbours. That
		// check rebuilds the food ledger without this building, so it is deferred:
		// the candidate competes on its best-food bound and is checked only if
		// it could win (resolveLazyCandidate).
		candidate.lazyFood=foodManagedType(candidate.action.buildingType);
		if(candidate.lazyFood)
		{
			const auto retry=foodUpgradeRetryTick.find(building.id);
			if(retry!=foodUpgradeRetryTick.end() && world.tick<retry->second)
			{lastDiagnostics.rejected[RejectedFoodCapacity]++;continue;}
		}
		candidate.lazyPriority=priority;
		if(candidate.lazyFood)foodQualityCeiling=100;
		candidate.action.utility=scoreCandidate(world,NULL,candidate);
		foodQualityCeiling=-1;
		applyUpgradePriority(candidate,priority);
		candidates.push_back(candidate);
	}
}

const std::vector<int>& Planner::scanOrder(const WorldState& world) const
{
	// Origins nearest our completed buildings first. The winner is the maximum
	// of a strict total order, so visiting order never changes it; finding a
	// strong site early lets branch and bound skip most of the map. The order
	// is a pure function of completedBuildingDistanceCache, which saves restore.
	const int size=world.width*world.height;
	if(int(scanOrderCache.size())==size)return scanOrderCache;
	scanOrderCache.resize(size);
	if(int(completedBuildingDistanceCache.size())!=size)
	{
		for(int i=0;i<size;++i)scanOrderCache[i]=i;
		return scanOrderCache;
	}
	// Stable counting sort by distance; unreached cells (INT_MAX) come last.
	const auto& distances=completedBuildingDistanceCache.storage();
	std::vector<int> counts(UINT16_MAX+2,0);
	for(int i=0;i<size;++i)++counts[size_t(distances[i])+1];
	for(size_t d=1;d<counts.size();++d)counts[d]+=counts[d-1];
	for(int i=0;i<size;++i)scanOrderCache[counts[distances[i]]++]=i;
	return scanOrderCache;
}

TowerRole Planner::towerRole(const WorldState& world,int ordinal) const
{
	// A golden-ratio sequence over the tower's ordinal: deterministic, and every
	// prefix of it holds the configured shares closely even with few towers.
	// The colony's first building salts it, so seats and maps differ.
	uint32_t salt=0;
	if(!world.buildings.empty())
	{
		salt=2166136261u;
		hashValue(salt,uint32_t(world.index(world.buildings.front().centerX,
			world.buildings.front().centerY)));
	}
	const uint32_t position=(salt+uint32_t(ordinal)*40503u)&0xFFFFu;
	const int percent=int(position*100u>>16);
	if(percent<placementPolicy.towerBorderPercent)return TowerBorder;
	if(percent<placementPolicy.towerBorderPercent+placementPolicy.towerInteriorPercent)
		return TowerInterior;
	return TowerFruit;
}

bool Planner::towerRebalances(const WorldState& world,int ordinal) const
{
	// Alternate, starting from a salted parity so seats and maps differ.
	uint32_t salt=0;
	if(!world.buildings.empty())
	{
		salt=2166136261u;
		hashValue(salt,uint32_t(world.index(world.buildings.front().centerX,
			world.buildings.front().centerY)));
		hashValue(salt,0x7e57u);
	}
	return ((uint32_t(ordinal)+(salt>>16))&1u)!=0;
}

TowerRole Planner::rebalancingTowerRole(const int (&counts)[3],TowerRole preferred) const
{
	const int border=std::clamp(placementPolicy.towerBorderPercent,0,100);
	const int interior=std::clamp(placementPolicy.towerInteriorPercent,0,100-border);
	const long long target[3]={border,interior,100-border-interior};
	const long long total=counts[0]+counts[1]+counts[2]+1;
	// Squared distance of the resulting shares from the targets, in percent
	// times the tower count so it stays exact in integers.
	auto error=[&](int added)
	{
		long long sum=0;
		for(int role=0;role<3;++role)
		{
			const long long d=(counts[role]+(role==added))*100LL-target[role]*total;
			sum+=d*d;
		}
		return sum;
	};
	TowerRole best=preferred;long long bestError=error(preferred);
	for(int role=0;role<3;++role)
		if(error(role)<bestError){best=TowerRole(role);bestError=error(role);}
	return best;
}

int Planner::towerRoleCounts(const WorldState& world,int buildingType,int (&counts)[3]) const
{
	counts[0]=counts[1]=counts[2]=0;
	auto count=[&](const std::map<int,int>& roles,int key)
	{
		const auto role=roles.find(key);
		if(role!=roles.end()&&role->second>=0&&role->second<3)++counts[role->second];
	};
	int ordinal=0;
	for(const WorldBuilding& building:world.buildings)
		if(building.buildingType==buildingType)
		{++ordinal;count(towerRoleByBuilding,building.id);}
	// Mirrors committedBuildingCount: an unobserved build is one commitment,
	// and a relocation counts once, as the building it replaces.
	for(const auto& [id,action]:actionMap)
	{
		if((action.type!=BuildCampusMember&&action.type!=BuildStandalone)
		   ||action.buildingType!=buildingType||!activeState(action.state))
			continue;
		const bool replacing=action.purpose==Relocation
			&&world.building(action.replacesBuildingId)!=NULL;
		if(!world.building(action.buildingId))
		{
			if(replacing)continue;
			++ordinal;
			if(action.buildingId>=0)count(towerRoleByBuilding,action.buildingId);
			else count(towerRoleByAction,id);
		}
		else if(replacing)--ordinal;
	}
	return ordinal;
}

TowerRole Planner::plannedTowerRole(const WorldState& world,int buildingType) const
{
	int counts[3];
	const int ordinal=towerRoleCounts(world,buildingType,counts);
	const TowerRole sequenced=towerRole(world,ordinal);
	return towerRebalances(world,ordinal) ? rebalancingTowerRole(counts,sequenced) : sequenced;
}

TowerRole Planner::effectiveTowerRole(const WorldState& world,TowerRole role,int index) const
{
	if(role==TowerFruit)
	{
		int fruit=INT_MAX;
		for(int material=5;material<=7;++material)
			fruit=std::min(fruit,materialDistanceAt(world,material,index));
		if(fruit==INT_MAX)return TowerInterior; // no known fruit: guard the colony
	}
	const int enemy=enemyStructureDistanceCache.empty()?INT_MAX
		:enemyStructureDistanceCache[index];
	if(role==TowerBorder&&(enemy==INT_MAX||enemyStructureGapCache==INT_MAX))
		return TowerInterior; // no known enemy: guard the colony
	return role;
}

void Planner::restoreTowerRoles(std::map<int,int> byBuilding,std::map<int,int> byAction)
{
	for(const auto* roles:{&byBuilding,&byAction})
		for(const auto& [id,role]:*roles)
			if(role<0||role>2)throw std::runtime_error("Invalid saved Maxima tower role");
	towerRoleByBuilding=std::move(byBuilding);towerRoleByAction=std::move(byAction);
}

void Planner::pruneTowerRoles(const WorldState& world)
{
	// Keep a role while its tower stands or its build is still active.
	std::set<int> liveBuildings,liveActions;
	for(const WorldBuilding& building:world.buildings)liveBuildings.insert(building.id);
	for(const auto& [id,action]:actionMap)
		if(activeState(action.state))
		{
			if(action.buildingId>=0)liveBuildings.insert(action.buildingId);
			else liveActions.insert(id);
		}
	std::erase_if(towerRoleByBuilding,[&](const auto& e){return !liveBuildings.count(e.first);});
	std::erase_if(towerRoleByAction,[&](const auto& e){return !liveActions.count(e.first);});
}

int Planner::towerRoleLocationQuality(const WorldState& world,
	const DevelopmentAction& action) const
{
	// An existing tower keeps its site; upgrades and repairs are not resited.
	if(action.buildingId>=0||structureDistanceCache.empty())return 50;
	const int index=world.index(action.centerX,action.centerY);
	const int falloff=placementPolicy.towerRoleDistanceFalloff;
	const int own=structureDistanceCache[index];
	auto nearness=[falloff](int distance)
	{return distance==INT_MAX?0:clamp100(100-distance*falloff);};
	const TowerRole role=effectiveTowerRole(world,
		plannedTowerRole(world,action.buildingType),index);
	int fruit=INT_MAX;
	if(role==TowerFruit)
		for(int material=5;material<=7;++material)
			fruit=std::min(fruit,materialDistanceAt(world,material,index));
	const int enemy=enemyStructureDistanceCache.empty()?INT_MAX
		:enemyStructureDistanceCache[index];
	int quality=0;
	if(role==TowerBorder)
	{
		// Prefer the point on the way to the nearest enemy buildings that is
		// ratio times farther from them than from our own: with ratio 2, a third
		// of the way out. Both distances must match to sit on that point.
		const int ratio=placementPolicy.towerBorderEnemyRatio;
		const int ownTarget=enemyStructureGapCache/(ratio+1);
		const int enemyTarget=enemyStructureGapCache-ownTarget;
		quality=nearness(std::abs(own-ownTarget)+std::abs(enemy-enemyTarget));
	}
	else if(role==TowerFruit)quality=nearness(fruit);
	else quality=nearness(own);
	const int towers=towerBuildingDistanceCache.empty()?INT_MAX
		:towerBuildingDistanceCache[index];
	const int spread=towers==INT_MAX?100
		:clamp100(towers*100/std::max(1,placementPolicy.towerSpreadSaturationTiles));
	const int share=placementPolicy.towerSpreadPercent;
	return clamp100((quality*(100-share)+spread*share)/100);
}

UtilityComponents Planner::scoreCandidate(const WorldState& world,
	const DevelopmentIntent* intent, const Candidate& candidate) const
{
	UtilityComponents u; const DevelopmentAction& action=candidate.action;
	const DevelopmentPurpose purpose=intent?intent->purpose:CoreCapacity;
	u.unmetDemand=intent?clamp100(intent->priority+std::min(
		placementPolicy.unmetCountCap,
		intent->unmetCount*placementPolicy.unmetCountWeight))
		:placementPolicy.upgradeUnmetDemand;
	const BuildingProfile* profile=world.profile(action.buildingType);
	const BuildingLevelProfile* from=profile?profile->atLevel(action.fromLevel):NULL;
	const BuildingLevelProfile* target=profile?profile->atLevel(action.targetLevel):NULL;
	const int fromService=(action.type==UpgradeBuilding&&from)?from->serviceThroughput:0;
	const int targetService=target?target->serviceThroughput:0;
	u.serviceGain=clamp100(static_cast<long long>(targetService-fromService)*placementPolicy.serviceGainScale);
	u.capabilityGain=clamp100(target
		?(target->capability-(from?from->capability:0))
			*placementPolicy.capabilityGainScale:0);
	u.parallelismGain=clamp100(targetService>0
		?placementPolicy.parallelServiceBase
			+(action.type<=BuildStandalone?placementPolicy.parallelBuildBonus:0)
		:placementPolicy.parallelNoService);
	int same=0;
	std::map<int,int>::const_iterator sameType=
		completedBuildingCountCache.find(action.buildingType);
	if(sameType!=completedBuildingCountCache.end())same=sameType->second;
	u.redundancyGain=clamp100(same==0?placementPolicy.duplicateFirstScore
		:placementPolicy.duplicateScoreScale/same);

	// Most build actions already own their location vector.  Borrow it instead of
	// copying it for every score; upgrades use this one fallback scratch vector.
	std::vector<int> footprintLocationTiles;
	const std::vector<int>* locationTiles=&action.parcelTiles;
	if(locationTiles->empty()&&target)
	{
		footprintLocationTiles=footprintTiles(world,action.centerX,
			action.centerY,target->footprint);
		locationTiles=&footprintLocationTiles;
	}
	int threat=0,protection=0;
	const DevelopmentTemplate* t=findTemplate(action.templateId);
	Footprint locationRectangle;
	int locationOriginX=0,locationOriginY=0;
	if(candidate.newCampus&&t&&!t->slots.empty())
	{
		locationRectangle=t->parcel;
		locationOriginX=action.centerX-t->slots[0].centerX;
		locationOriginY=action.centerY-t->slots[0].centerY;
	}
	else if(!action.parcelTiles.empty())
	{
		locationRectangle=action.terminalFootprint;
		locationOriginX=action.centerX+locationRectangle.left;
		locationOriginY=action.centerY+locationRectangle.top;
	}
	else if(target)
	{
		locationRectangle=target->footprint;
		locationOriginX=action.centerX+locationRectangle.left;
		locationOriginY=action.centerY+locationRectangle.top;
	}
	if(!locationRectangle.empty()
	   &&locationRectangle.width<=world.width
	   &&locationRectangle.height<=world.height
	   &&int(threatPrefixCache.size())==(world.width+1)*(world.height+1))
	{
		const int stride=world.width+1;
		auto rectangleSum=[stride](const std::vector<int>& prefix,
			int x,int y,int width,int height)->int
		{
			const int right=x+width,bottom=y+height;
			return prefix[bottom*stride+right]-prefix[y*stride+right]
				-prefix[bottom*stride+x]+prefix[y*stride+x];
		};
		const int x=world.normalizeX(locationOriginX);
		const int y=world.normalizeY(locationOriginY);
		const int firstWidth=std::min(locationRectangle.width,world.width-x);
		const int secondWidth=locationRectangle.width-firstWidth;
		const int firstHeight=std::min(locationRectangle.height,world.height-y);
		const int secondHeight=locationRectangle.height-firstHeight;
		threat=rectangleSum(threatPrefixCache,x,y,firstWidth,firstHeight);
		protection=rectangleSum(protectionPrefixCache,x,y,firstWidth,firstHeight);
		if(secondWidth)
		{
			threat+=rectangleSum(threatPrefixCache,0,y,secondWidth,firstHeight);
			protection+=rectangleSum(protectionPrefixCache,0,y,secondWidth,firstHeight);
		}
		if(secondHeight)
		{
			threat+=rectangleSum(threatPrefixCache,x,0,firstWidth,secondHeight);
			protection+=rectangleSum(protectionPrefixCache,x,0,firstWidth,secondHeight);
			if(secondWidth)
			{
				threat+=rectangleSum(threatPrefixCache,0,0,secondWidth,secondHeight);
				protection+=rectangleSum(protectionPrefixCache,0,0,
					secondWidth,secondHeight);
			}
		}
	}
	else for(size_t i=0;i<locationTiles->size();++i)
	{
		threat+=world.tiles[(*locationTiles)[i]].threat;
		protection+=world.tiles[(*locationTiles)[i]].protectedness;
	}
	if(!locationTiles->empty())
	{threat/=locationTiles->size();protection/=locationTiles->size();}
	u.threatExposure=clamp100(threat);u.defendedness=clamp100(protection-threat/2);
	// Towers are sited only by their role and spread (towerRoleLocationQuality):
	// no threat facing, defendedness, building spacing or stone distance.
	const bool tower=serves(action.buildingType,configuredTowerType,action.targetLevel);
	if(tower){u.threatExposure=0;u.defendedness=0;}
	int spacingQuality=100;
	const int barracksRing=2*action.terminalFootprint.width+2*action.terminalFootprint.height;
	const bool packedBarracks=action.type==BuildStandalone
		&&serves(action.buildingType,configuredBarracksType,action.targetLevel)
		&&!action.accessTiles.empty()&&int(action.accessTiles.size())<barracksRing;
	const bool opensNewParcel=(candidate.newCampus
		||action.type==BuildStandalone)&&purpose!=ColonySeed&&!packedBarracks;
	if(opensNewParcel&&!tower&&!locationTiles->empty()&&!footprintDistanceCache.empty())
	{
		int distance=INT_MAX;
		for(size_t i=0;i<locationTiles->size();++i)
			distance=std::min(distance,
				int(footprintDistanceCache[(*locationTiles)[i]]));
		const int gap=distance==INT_MAX ? placementPolicy.spacingTargetTiles
			:std::max(0,distance-1);
		u.friendlyDistance=gap;
		spacingQuality=placementPolicy.spacingTargetTiles<=0 ? 100
			:clamp100(gap*100/placementPolicy.spacingTargetTiles);
	}
	if(serves(action.buildingType,configuredSchoolType,action.targetLevel))
		u.threatExposure=clamp100(threat+threat/2);

	auto materialQualityAt=[this,&world,&action](int materialType)->int
	{
		const int best=materialDistanceAt(world,materialType,
			world.index(action.centerX,action.centerY));
		return best==INT_MAX?0:clamp100(100-best*placementPolicy.materialDistanceWeight);
	};
	int materialType=-1,materialNeed=0;
	if(target)for(int resource=0;resource<MaterialCount;++resource)
		if(target->constructionMaterials[resource]>materialNeed)
		{materialNeed=target->constructionMaterials[resource];materialType=resource;}
	const int materialQuality=materialType>=0?materialQualityAt(materialType):0;
	int operatingQuality=0,operatingKinds=0;
	if(target)for(int resource=0;resource<MaterialCount;++resource)if(target->operatingMaterials[resource]>0){operatingQuality+=materialQualityAt(resource);++operatingKinds;}
	if(serves(action.buildingType,configuredInnType,action.targetLevel))
	{
		int fruitQuality=0;
		for(int fruit=5;fruit<=7;++fruit)fruitQuality=std::max(fruitQuality,materialQualityAt(fruit));
		// With the ledger on, food siting is unclaimed capacity rather than
		// distance to the nearest wheat, which spreads settlements out on its
		// own: claimed wheat stops attracting further buildings.
		const int foodQuality=foodManagedType(action.buildingType)
			?foodLocationQuality(world,action):materialQualityAt(FoodMaterialType);
		u.roleLocationQuality=clamp100((foodQuality*3+fruitQuality)/4);
	}
	else if(serves(action.buildingType,configuredSwarmType,action.targetLevel))
	{
		const int foodQuality=foodManagedType(action.buildingType)
			?foodLocationQuality(world,action):materialQualityAt(FoodMaterialType);
		u.roleLocationQuality=clamp100((foodQuality*3+protection)/4);
	}
	else if(serves(action.buildingType,configuredSchoolType,action.targetLevel))
		u.roleLocationQuality=clamp100(protection-threat);
	else if(serves(action.buildingType,configuredHospitalType,action.targetLevel))
	{
		u.roleLocationQuality=clamp100(protection-threat/2);
		if(t&&t->style==HospitalDispersed)
			u.roleLocationQuality=clamp100(u.roleLocationQuality+threat/2);
	}
	else if(serves(action.buildingType,configuredBarracksType,action.targetLevel))
		u.roleLocationQuality=clamp100(protection-threat); // no deployment reward
	else if(tower)
		u.roleLocationQuality=towerRoleLocationQuality(world,action);
	else
		// Training institutions stay inside the settlement while favoring the
		// material that dominates their actual construction-site requirements.
		u.roleLocationQuality=clamp100((materialQuality*3+protection*2)/5);
    if(purpose==ForwardSupport && intent)
        u.roleLocationQuality=AIMaxima::ForwardSupport::locationQuality(world,
            AIMaxima::ForwardSupport::front(*intent),action.centerX,action.centerY);
	if(purpose==ColonySeed)
	{
		u.friendlyDistance=colonyAnchorDistance(world,action.centerX,action.centerY);
		u.cornDistance=materialDistanceAt(world,1,world.index(action.centerX,action.centerY));
		const auto benefit=colonyBenefit(world,action);
		// Colony utility measures new food capacity and food gained per cost.
		u.frontierGain=benefit.first;
		u.conqueredGain=benefit.second;
	}

	if(t&&t->compact)
	{
		const int standalone=(t->slots[0].terminalFootprint.area()+
			2*t->slots[0].terminalFootprint.width+2*t->slots[0].terminalFootprint.height+4)
			*int(t->slots.size());
		const int campus=t->parcel.area()+t->accessRing.count();
		u.compactness=clamp100((standalone-campus)*100/std::max(1,standalone));
	}
	else if(packedBarracks)
		// Reward the access land saved, with no promise of future buildings.
		u.compactness=clamp100((barracksRing-int(action.accessTiles.size()))*100
			/std::max(1,action.terminalFootprint.area()+barracksRing));

	// These buffers are temporary working sets and never escape scoreCandidate.
	// Reusing their capacity avoids thousands of allocator calls during a map scan.
	std::vector<int>& reserved=scoringReservedScratch;reserved.clear();
	reserved.reserve(action.parcelTiles.size()+action.accessTiles.size()
		+action.arteryTiles.size());
	reserved.insert(reserved.end(),action.parcelTiles.begin(),action.parcelTiles.end());
	reserved.insert(reserved.end(),action.accessTiles.begin(),action.accessTiles.end());
	reserved.insert(reserved.end(),action.arteryTiles.begin(),action.arteryTiles.end());
	if(action.type==BuildCampusMember&&action.campusId>=0)
		reserved.clear();
	if(++scoringGeneration==0)
	{
		std::fill(scoringReservedGeneration.begin(),scoringReservedGeneration.end(),0);
		std::fill(scoringAffectedGeneration.begin(),scoringAffectedGeneration.end(),0);
		scoringGeneration=1;
	}
	// Candidate parcels, rings and arteries are individually sorted, but their
	// concatenation can overlap.  The scorer needs uniqueness, not ordering, so
	// use the existing generation mask as an O(n) set instead of sorting every
	// candidate's complete reservation.
	size_t uniqueReserved=0;
	for(size_t i=0;i<reserved.size();++i)
		if(scoringReservedGeneration[reserved[i]]!=scoringGeneration)
		{
			scoringReservedGeneration[reserved[i]]=scoringGeneration;
			reserved[uniqueReserved++]=reserved[i];
		}
	reserved.resize(uniqueReserved);
	// The optimistic bound omits farm loss, a penalty that is never negative.
	u.projectedFarmLoss=0;
	if(!optimisticScoring)
	{
		uint64_t farmLoss=0;const uint64_t maxFarm=maximumFarmCapacityCache;
		std::vector<int>& affected=scoringAffectedScratch;affected.clear();
		affected.reserve(reserved.size()*9);
		for(size_t i=0;i<reserved.size();++i)
		{
			const int* neighborhood=&(*scoringNeighborhoodCache)[reserved[i]*9];
			for(int offset=0;offset<9;++offset)
			{
				const int index=neighborhood[offset];
				if(scoringAffectedGeneration[index]!=scoringGeneration)
				{
					scoringAffectedGeneration[index]=scoringGeneration;
					scoringBlockedNeighbors[index]=0;
					affected.push_back(index);
				}
				if(offset!=4)++scoringBlockedNeighbors[index];
			}
		}
		// Count blocked neighbours while expanding the reservation above.  This is
		// the reverse of asking every affected tile about its eight neighbours; the
		// counts (and the per-tile integer division below) are exactly identical.
		for(size_t i=0;i<affected.size();++i)
		{
			const int index=affected[i];
			const int blockedNeighbors=scoringBlockedNeighbors[index];
			farmLoss+=scoringReservedGeneration[index]==scoringGeneration
				?world.tiles[index].farmCapacity
				:world.tiles[index].farmCapacity*blockedNeighbors/8;
		}
		u.projectedFarmLoss=clamp100(int(farmLoss*100/(maxFarm*std::max<size_t>(1,affected.size()))));
	}
	// Reserve the high-value food halo for food infrastructure.  This is a
	// proximity opportunity cost, distinct from projectedFarmLoss: the latter
	// prevents every role from paving over productive cells, while this term
	// discourages new inner-settlement parcels from claiming the nearby sites
	// where inns and swarms are most useful.
	if((action.type==BuildCampusMember||action.type==BuildStandalone)
	   && !reserved.empty() && !serves(action.buildingType,configuredInnType,action.targetLevel)
	   && !serves(action.buildingType,configuredSwarmType,action.targetLevel))
	{
		uint64_t strongest=0;
		for(size_t i=0;i<reserved.size();++i)
			strongest=std::max(strongest,foodHaloMaximumCache[reserved[i]]);
		const int radius=placementPolicy.foodZoneRadius;
		const uint64_t maximum=maximumFoodOpportunityCache*uint64_t(radius+1);
		int multiplier=placementPolicy.innerFoodZoneMultiplier;
		if(serves(action.buildingType,configuredHospitalType,action.targetLevel))
			multiplier=placementPolicy.hospitalFoodZoneMultiplier;
		else if(serves(action.buildingType,configuredTowerType,action.targetLevel))
			multiplier=placementPolicy.towerFoodZoneMultiplier;
		u.foodZonePressure=clamp100(int(strongest*100
			/std::max<uint64_t>(1,maximum)));
		u.foodZonePressure=clamp100(u.foodZonePressure*multiplier/100);
	}
	u.newlyReservedLand=clamp100(int(reserved.size()*100/std::max(1,world.width*world.height/8)));
	if(target)
	{
		int scarcity=0,needed=0;
		for(int r=0;r<MaterialCount;++r)if(target->constructionMaterials[r]>0)
		{needed+=target->constructionMaterials[r];scarcity+=std::max(0,target->constructionMaterials[r]-world.accessibleSupplies[r]);}
		u.materialScarcity=needed?clamp100(scarcity*100/needed):0;
	}
	if(operatingKinds&&!tower)u.roleLocationQuality=(u.roleLocationQuality+operatingQuality/operatingKinds)/2;
	u.constructionLabor=clamp100(action.workers*placementPolicy.laborScale);
	if((action.type==UpgradeBuilding||action.type==RepairBuilding)&&from)
	{
		int constructionWork=1;
		if(target)for(int resource=0;resource<MaterialCount;++resource)
			constructionWork+=target->constructionMaterials[resource];
		u.serviceDowntime=clamp100(static_cast<long long>(from->serviceThroughput)*constructionWork
			/std::max(1,action.workers*placementPolicy.downtimeWorkerScale));
	}
	u.newArteryLength=clamp100(int(action.arteryTiles.size())
		*placementPolicy.arteryLengthScale);
	if(action.type==RepairBuilding)
	{
		const WorldBuilding* b=world.building(action.buildingId);
		const int damage=b&&b->hpMax?100-(b->hp*100/b->hpMax):0;
		u.unmetDemand=clamp100(placementPolicy.repairBaseDemand+damage);
		u.redundancyGain=clamp100(damage);
		u.serviceGain=clamp100(damage+(from?from->serviceThroughput:0));
	}
	u.total=placementPolicy.score(u,purpose,spacingQuality); return u;
}

void Planner::applyUpgradePriority(Candidate& candidate,int priority) const
{
	if(priority<=0)return;
	// Replace only demand; retain the location's original spacing score.
	const int demand=clamp100(priority);
	candidate.action.utility.total+=placementPolicy.unmetDemandWeight
		*(demand-candidate.action.utility.unmetDemand);
	candidate.action.utility.unmetDemand=demand;
}

bool Planner::resolveLazyCandidate(const WorldState& world,Candidate& candidate)
{
	if(!candidate.lazyFood)return true;
	candidate.lazyFood=false;
	RejectionReason reason=RejectedUpgradeContract;
	if(!foodUpgradePasses(world,candidate.action,reason))
	{
		lastDiagnostics.rejected[reason]++;
		if(placementPolicy.foodUpgradeRetryTicks>0)
		{
			std::erase_if(foodUpgradeRetryTick,[&](const auto& entry){return entry.second<=world.tick;});
			foodUpgradeRetryTick[candidate.action.buildingId]=world.tick+placementPolicy.foodUpgradeRetryTicks;
		}
		return false;
	}
	candidate.action.utility=scoreCandidate(world,NULL,candidate);
	applyUpgradePriority(candidate,candidate.lazyPriority);
	if(candidate.upgradePreferred && candidate.action.utility.total>0)
		candidate.action.utility.total=int(std::min<long long>(INT_MAX,
			static_cast<long long>(candidate.action.utility.total)*125/100));
	return true;
}

size_t Planner::bestCandidate(const WorldState& world,std::vector<Candidate>& candidates)
{
	// Exact argmax: a lazy candidate's bound is at least its utility, so once the
	// leader is resolved no unresolved candidate can overtake it.
	FoodBaselineBatch baselineBatch(world,foodBaselineBatch);
	for(;;)
	{
		if(candidates.empty())return size_t(-1);
		size_t best=0;
		for(size_t i=1;i<candidates.size();++i)
			if(candidateBetter(candidates[i],candidates[best]))best=i;
		if(!candidates[best].lazyFood)return best;
		if(!resolveLazyCandidate(world,candidates[best]))
			candidates.erase(candidates.begin()+best);
	}
}

bool Planner::anyViableCandidate(const WorldState& world,std::vector<Candidate>& candidates)
{
	FoodBaselineBatch baselineBatch(world,foodBaselineBatch);
	for(size_t i=0;i<candidates.size();)
	{
		if(candidates[i].action.utility.total<0){++i;continue;}
		if(!resolveLazyCandidate(world,candidates[i])){candidates.erase(candidates.begin()+i);continue;}
		if(candidates[i].action.utility.total>=0)return true;
		++i;
	}
	return false;
}

void Planner::preferUpgrades(std::vector<Candidate>& candidates,
	const std::vector<DevelopmentIntent>& intents)
{
	// Ordinary development should improve existing capacity before opening
	// another parcel. Keep the original comparison when a viable emergency
	// construction bid is competing, so this preference cannot delay relief.
	for(const Candidate& candidate:candidates)
		if(candidate.action.type<=BuildStandalone && candidate.action.utility.total>=0)
			for(const DevelopmentIntent& intent:intents)
				if(intent.emergency && intent.buildingType==candidate.action.buildingType
				   && intent.purpose==candidate.action.purpose)return;
	const int upgradePreferencePercent=125;
	for(Candidate& candidate:candidates)
	{
		if(candidate.action.type==UpgradeBuilding)candidate.upgradePreferred=true;
		if(candidate.action.type==UpgradeBuilding && candidate.action.utility.total>0)
			candidate.action.utility.total=int(std::min<long long>(INT_MAX,
				static_cast<long long>(candidate.action.utility.total)
				*upgradePreferencePercent/100));
	}
}

bool Planner::candidateBetter(const Candidate& lhs, const Candidate& rhs) const
{
	const DevelopmentAction& a=lhs.action;const DevelopmentAction& b=rhs.action;
	if((a.utility.total>=0)!=(b.utility.total>=0))return a.utility.total>=0;
	if((a.purpose==Fortification)!=(b.purpose==Fortification))
		return b.purpose==Fortification;
	if(a.utility.total!=b.utility.total)return a.utility.total>b.utility.total;
	if(a.fallbackWaterTier!=b.fallbackWaterTier)return !a.fallbackWaterTier;
	if(a.type!=b.type)return a.type<b.type;
	if(a.templateId!=b.templateId)return a.templateId<b.templateId;
	if(a.campusId!=b.campusId)return a.campusId<b.campusId;
	if(a.slotId!=b.slotId)return a.slotId<b.slotId;
	if(a.buildingId!=b.buildingId)return a.buildingId<b.buildingId;
	if(a.centerY!=b.centerY)return a.centerY<b.centerY;
	return a.centerX<b.centerX;
}

void Planner::prepareRetrySignature(const WorldState& world)
{
	// Geometry caches use the occupancy signature. Failed selections also depend
	// on live demand, mobility, resources and utility, so use a separate key.
	uint32_t signature=2166136261u;
	hashValue(signature,world.swimmingBuilders);
	for(int r=0;r<MaterialCount;++r)hashValue(signature,world.accessibleSupplies[r]);
    for(const auto& colony:world.feedingColonies) {
        hashValue(signature,colony.x);hashValue(signature,colony.y);
        for(int demand:colony.demand)hashValue(signature,demand);
    }
	for(const WorldTile& tile:world.tiles)
	{
		hashValue(signature,tile.fertility);hashValue(signature,tile.farmCapacity);
		// Farm capacity that grew, burned or was harvested away must reopen a
		// food intent that was previously refused for want of it.
		hashValue(signature,tile.protectedYield);
		hashValue(signature,tile.foodOpportunity);hashValue(signature,tile.threat);
		hashValue(signature,tile.protectedness);hashValue(signature,tile.conqueredOpportunity);
	}
	for(const WorldBuilding& building:world.buildings)
	{
		hashValue(signature,building.level);hashValue(signature,building.site);
        hashValue(signature,building.plannedCarriers);for(int ratio:building.productionRatios)hashValue(signature,ratio);
		hashValue(signature,building.upgrading);hashValue(signature,building.hp);
		hashValue(signature,building.hpMax);
	}
	for(const BuildingProfile& profile:world.profiles)
	{
		hashValue(signature,profile.buildingType);
		for(const BuildingLevelProfile& level:profile.levels)
		{
			hashValue(signature,level.level);hashValue(signature,level.serviceThroughput);
			hashValue(signature,level.capability);
			hashValue(signature,level.operatingAssignmentLimit);hashValue(signature,level.initialCarriers);hashValue(signature,level.productionDemandPercent);
            for(int unit=0;unit<3;++unit)hashValue(signature,level.productionRecipes.ticks[unit]);
            hashValue(signature,level.feedingRate);hashValue(signature,level.feedingMask);hashValue(signature,level.foodRetirable);
            for(int r=0;r<MaterialCount;++r) {
                hashValue(signature,level.constructionMaterials[r]);
                hashValue(signature,level.operatingMaterials[r]);hashValue(signature,level.feedingMaterials[r]);hashValue(signature,level.productionMaterials[r]);hashValue(signature,level.independentMaterials[r]);
                hashValue(signature,level.productionRecipes.packetSize[r]);for(int unit=0;unit<3;++unit)hashValue(signature,level.productionRecipes.costs[unit][r]);
            }
		}
	}
	hashValue(signature,placementPolicy.arteryRoutingEnabled);
	hashValue(signature,placementPolicy.unmetDemandWeight);
	hashValue(signature,placementPolicy.serviceGainWeight);
	hashValue(signature,placementPolicy.capabilityGainWeight);
	hashValue(signature,placementPolicy.parallelismGainWeight);
	hashValue(signature,placementPolicy.redundancyGainWeight);
	hashValue(signature,placementPolicy.roleLocationQualityWeight);
	hashValue(signature,placementPolicy.defendednessWeight);
	hashValue(signature,placementPolicy.compactnessWeight);
	hashValue(signature,placementPolicy.spacingTargetTiles);
	hashValue(signature,placementPolicy.spacingWeight);
	hashValue(signature,placementPolicy.projectedFarmLossWeight);
	hashValue(signature,placementPolicy.foodZonePenaltyWeight);
	hashValue(signature,placementPolicy.newlyReservedLandWeight);
	hashValue(signature,placementPolicy.materialScarcityWeight);
	hashValue(signature,placementPolicy.constructionLaborWeight);
	hashValue(signature,placementPolicy.serviceDowntimeWeight);
	hashValue(signature,placementPolicy.threatExposureWeight);
	hashValue(signature,placementPolicy.newArteryLengthWeight);
	hashValue(signature,placementPolicy.upgradeLevel1Workers);
	hashValue(signature,placementPolicy.upgradeLevel2Workers);
	hashValue(signature,placementPolicy.unmetCountWeight);
	hashValue(signature,placementPolicy.unmetCountCap);
	hashValue(signature,placementPolicy.upgradeUnmetDemand);
	hashValue(signature,placementPolicy.serviceGainScale);
	hashValue(signature,placementPolicy.capabilityGainScale);
	hashValue(signature,placementPolicy.parallelServiceBase);
	hashValue(signature,placementPolicy.parallelBuildBonus);
	hashValue(signature,placementPolicy.parallelNoService);
	hashValue(signature,placementPolicy.duplicateFirstScore);
	hashValue(signature,placementPolicy.duplicateScoreScale);
	hashValue(signature,placementPolicy.materialDistanceWeight);
	hashValue(signature,placementPolicy.foodZoneRadius);
	hashValue(signature,placementPolicy.innerFoodZoneMultiplier);
	hashValue(signature,placementPolicy.hospitalFoodZoneMultiplier);
	hashValue(signature,placementPolicy.towerFoodZoneMultiplier);
	hashValue(signature,placementPolicy.towerBorderPercent);
	hashValue(signature,placementPolicy.towerInteriorPercent);
	hashValue(signature,placementPolicy.towerBorderEnemyRatio);
	hashValue(signature,placementPolicy.towerRoleDistanceFalloff);
	hashValue(signature,placementPolicy.towerSpreadSaturationTiles);
	hashValue(signature,placementPolicy.towerSpreadPercent);
	hashValue(signature,placementPolicy.towerRepairHealthPercent);
	hashValue(signature,placementPolicy.foodUpgradeRetryTicks);
	hashValue(signature,placementPolicy.laborScale);
	hashValue(signature,placementPolicy.downtimeWorkerScale);
	hashValue(signature,placementPolicy.arteryLengthScale);
	hashValue(signature,placementPolicy.repairBaseDemand);
	hashValue(signature,placementPolicy.actionTimeoutTicks);
	hashValue(signature,placementPolicy.routeClearableResourceCost);
	hashValue(signature,placementPolicy.routeFarmCost);
	hashValue(signature,placementPolicy.routeFertilityCost);
	hashValue(signature,placementPolicy.colonyMinimumAnchorDistance);
	hashValue(signature,placementPolicy.colonyMaximumThreat);
	hashValue(signature,placementPolicy.colonyMinimumFood);
	hashValue(signature,placementPolicy.colonyMinimumValue);
	hashValue(signature,placementPolicy.colonySupplyRadius);
	hashValue(signature,placementPolicy.foodLedgerEnabled);
	hashValue(signature,placementPolicy.foodSupplyRadius);
	hashValue(signature,placementPolicy.foodMarginPercent);
	hashValue(signature,placementPolicy.foodQualityBandTiles);
	hashValue(signature,placementPolicy.foodUnreachablePenaltyTiles);
	for(int level=0;level<3;++level)
		hashValue(signature,placementPolicy.foodInnDemand[level]);
	hashValue(signature,placementPolicy.foodSwarmDemand);
	hashValue(signature,placementPolicy.relocationEnabled);
	hashValue(signature,placementPolicy.relocationMinGainTiles);
	hashValue(signature,placementPolicy.relocationMinCoverageGainPercent);
	hashValue(signature,placementPolicy.relocationPaybackHorizonTicks);
	hashValue(signature,placementPolicy.relocationCostMarginPercent);
	hashValue(signature,placementPolicy.carrierTicksPerTile);
	hashValue(signature,placementPolicy.carrierFixedTicksPerTrip);
	hashValue(signature,placementPolicy.builderTicksPerStep);
	hashValue(signature,placementPolicy.relocationDistanceRealisationPercent);
	retryInputSignature=signature;
}

uint32_t Planner::retrySignature(const DevelopmentIntent& intent,uint32_t spatialSignature) const
{
	uint32_t signature=spatialSignature;
	hashValue(signature,retryInputSignature);
	hashValue(signature,intent.buildingType);hashValue(signature,intent.purpose);
	hashValue(signature,intent.unmetCount);hashValue(signature,intent.priority);
	hashValue(signature,intent.workers);hashValue(signature,intent.requiredMaterialType);
	hashValue(signature,intent.emergency);
    if(intent.purpose==ForwardSupport)
    {
        hashValue(signature,intent.supportX);hashValue(signature,intent.supportY);
        hashValue(signature,intent.supportDistance);
    }
	return signature;
}

void Planner::recordBlocked(const std::vector<DevelopmentIntent>& intents,uint32_t signature)
{
	for(size_t i=0;i<intents.size();++i)if(intents[i].unmetCount>0)
		blockedIntentSignatures[std::make_pair(intents[i].buildingType,
			int(intents[i].purpose))]=retrySignature(intents[i],signature);
}

bool Planner::selectAction(const WorldState& world,
	const std::vector<DevelopmentIntent>& intents,const DevelopmentLimits& limits,
	DevelopmentAction& selected)
{
	return selectAction(world,intents,limits,selected,world.computeSignature());
}

bool Planner::selectAction(const WorldState& world,
	const std::vector<DevelopmentIntent>& intents,const DevelopmentLimits& limits,
	DevelopmentAction& selected,uint32_t occupancySignature)
{
	clearIncrementalSelection();
	lastDiagnostics.clear();ensureMaskSize(world.width*world.height);
	prepareScoringCaches(world);
	prepareRetrySignature(world);
	const uint32_t signature=stateSignature(occupancySignature);
	const bool hasNetwork=circulationReservedTileCount!=0;
	std::vector<Candidate> candidates;
	if(limits.activeNewConstruction<limits.newConstruction)
	{
		prepareWaterDistanceCache(world);
		for(size_t i=0;i<intents.size();++i)
			if(intents[i].purpose!=Fortification && intents[i].purpose!=ForwardSupport)
				addBuildCandidates(world,intents[i],signature,hasNetwork,candidates);
	}
	const size_t buildWinners=candidates.size();
	addUpgradeAndRepairCandidates(world,limits,candidates);
	lastDiagnostics.candidateCount+=candidates.size()-buildWinners;
	if(limits.activeNewConstruction<limits.newConstruction
	   && !anyViableCandidate(world,candidates))
		for(const DevelopmentIntent& intent:intents)
			if(intent.purpose==ForwardSupport)
				addBuildCandidates(world,intent,signature,hasNetwork,candidates);
	if(limits.activeNewConstruction<limits.newConstruction
	   && !anyViableCandidate(world,candidates))
		for(const DevelopmentIntent& intent:intents)
			if(intent.purpose==Fortification)
				addBuildCandidates(world,intent,signature,hasNetwork,candidates);
	preferUpgrades(candidates,intents);
	const size_t bestIndex=bestCandidate(world,candidates);
	if(bestIndex==size_t(-1))
	{
		if(limits.activeNewConstruction<limits.newConstruction)
			recordBlocked(intents,signature);
		return false;
	}
	const Candidate best=candidates[bestIndex];
	if(best.action.utility.total<0)
	{
		lastDiagnostics.rejected[RejectedNegativeUtility]++;
		if(limits.activeNewConstruction<limits.newConstruction)
			recordBlocked(intents,signature);
		return false;
	}
	selected=best.action; selected.id=nextActionId++;selected.worldSignature=signature;
	lastDiagnostics.waterTier=selected.fallbackWaterTier?5:6;
	lastDiagnostics.selectedActionId=selected.id;lastDiagnostics.selectedUtility=selected.utility;
	return true;
}

SelectionProgress Planner::selectActionIncremental(const WorldState& world,
	const std::vector<DevelopmentIntent>& intents,const DevelopmentLimits& limits,
	DevelopmentAction& selected,uint32_t occupancySignature,int originBudget)
{
    AIProfile::Scope profileScope(AIProfile::Phase::SelectAction);
	if(!incrementalSelectionActive)
	{
		lastDiagnostics.clear();ensureMaskSize(world.width*world.height);
		// Snapshotting is intentional: spreading a selector over several engine
		// updates must not mix candidate scores from different world states.
		incrementalWorld=world;
		incrementalIntents=intents;
		const auto fortifications=std::stable_partition(incrementalIntents.begin(),incrementalIntents.end(),
			[](const DevelopmentIntent& intent){return intent.purpose!=Fortification;});
		std::stable_partition(incrementalIntents.begin(),fortifications,
			[](const DevelopmentIntent& intent){return intent.purpose!=ForwardSupport;});
		incrementalLimits=limits;
		incrementalOccupancySignature=occupancySignature;
		incrementalSignature=stateSignature(occupancySignature);
		incrementalHasNetwork=circulationReservedTileCount!=0;
		incrementalCachesPrepared=false;
		incrementalRoutePreparation=0;
		incrementalIntentIndex=0;
		incrementalCandidates.clear();
		incrementalBuildOriginCursor=0;
		incrementalHasStrict=false;
		incrementalHasFallback=false;
		incrementalStrictCount=0;
		incrementalFallbackCount=0;
		incrementalSelectionActive=true;
		// World collection and snapshot copying are enough work for this update.
		// Cache construction gets the next update, and origin scans start after it.
		return SelectionPending;
	}
	if(!incrementalCachesPrepared)
	{
		prepareScoringCaches(incrementalWorld);
		prepareRetrySignature(incrementalWorld);
		if(incrementalLimits.activeNewConstruction
		   <incrementalLimits.newConstruction)
			prepareWaterDistanceCache(incrementalWorld);
		else
			incrementalIntentIndex=incrementalIntents.size();
		incrementalCachesPrepared=true;
		return SelectionPending;
	}
	if(incrementalHasNetwork
	   &&(routeCacheSignature!=incrementalSignature
	      ||int(routeDistanceCache[0].size())
	         !=incrementalWorld.width*incrementalWorld.height)
	   &&incrementalRoutePreparation<2)
	{
		// Horizontal and vertical two-tile arteries are independent shortest-path
		// fields. Build one per update so a new road network cannot monopolize a
		// frame; routeArtery will consume the identical cached distances later.
		prepareRouteCache(incrementalWorld,incrementalRoutePreparation++);
		if(incrementalRoutePreparation==2)
			routeCacheSignature=incrementalSignature;
		return SelectionPending;
	}

	// Optional forward bases must not delay ordinary development even when no
	// feasible forward site exists. Probe them only after ordinary construction
	// and maintenance; fortification remains the final fallback.
	std::vector<Candidate> maintenance;
	PlacementDiagnostics maintenanceDiagnostics;
	bool reuseMaintenance=false;
	const auto ordinaryAvailable=[&]() {
		for(const DevelopmentAction& action:incrementalCandidates)
			if(action.purpose!=Fortification && action.utility.total>=0)return true;
		const PlacementDiagnostics saved=lastDiagnostics;
		maintenance.clear();
		addUpgradeAndRepairCandidates(incrementalWorld,incrementalLimits,maintenance);
		maintenanceDiagnostics=lastDiagnostics;
		lastDiagnostics=saved;
		reuseMaintenance=anyViableCandidate(incrementalWorld,maintenance);
		return reuseMaintenance;
	};
	size_t remaining=size_t(std::max(1,originBudget));
	while(incrementalIntentIndex<incrementalIntents.size())
	{
		const auto purpose=incrementalIntents[incrementalIntentIndex].purpose;
		const bool beginsForward=purpose==ForwardSupport
			&& (incrementalIntentIndex==0
				|| incrementalIntents[incrementalIntentIndex-1].purpose!=ForwardSupport);
		if((purpose==Fortification || beginsForward)
		   && incrementalBuildOriginCursor==0 && ordinaryAvailable())
		{
			incrementalIntentIndex=incrementalIntents.size();
			break;
		}
		if(!remaining)break;
		const size_t before=incrementalBuildOriginCursor;
		std::vector<Candidate> winners;
		const bool complete=addBuildCandidatesRange(incrementalWorld,
			incrementalIntents[incrementalIntentIndex],incrementalSignature,
			incrementalHasNetwork,winners,incrementalBuildOriginCursor,remaining,
			incrementalBestStrict,incrementalHasStrict,incrementalStrictCount,
			incrementalBestFallback,incrementalHasFallback,incrementalFallbackCount);
		const size_t consumed=incrementalBuildOriginCursor-before;
		remaining=consumed>=remaining?0:remaining-consumed;
		if(!complete)return SelectionPending;
		for(size_t candidate=0;candidate<winners.size();++candidate)
			incrementalCandidates.push_back(winners[candidate].action);
		++incrementalIntentIndex;
		incrementalBuildOriginCursor=0;
		incrementalBestStrict=DevelopmentAction();
		incrementalBestFallback=DevelopmentAction();
		incrementalHasStrict=false;
		incrementalHasFallback=false;
		incrementalStrictCount=0;
		incrementalFallbackCount=0;
	}
	if(incrementalIntentIndex<incrementalIntents.size())
		return SelectionPending;

	std::vector<Candidate> candidates;
	for(size_t candidate=0;candidate<incrementalCandidates.size();++candidate)
	{
		Candidate value;value.action=incrementalCandidates[candidate];
		candidates.push_back(value);
	}
	const size_t buildWinners=candidates.size();
	if(reuseMaintenance)
	{
		// The successful probe ended the scan in this call. Reuse its candidates
		// and diagnostics before any other placement work can change the caches.
		candidates.insert(candidates.end(),maintenance.begin(),maintenance.end());
		lastDiagnostics=maintenanceDiagnostics;
	}
	else addUpgradeAndRepairCandidates(incrementalWorld,incrementalLimits,candidates);
	lastDiagnostics.candidateCount+=candidates.size()-buildWinners;
	preferUpgrades(candidates,incrementalIntents);
	const size_t bestIndex=bestCandidate(incrementalWorld,candidates);
	if(bestIndex==size_t(-1))
	{
		if(incrementalLimits.activeNewConstruction<incrementalLimits.newConstruction)
			recordBlocked(incrementalIntents,incrementalSignature);
		// The caller still needs the captured world for diagnostics and final
		// revalidation after this method returns. Mark the scan complete but retain
		// its snapshot until the next selection replaces it.
		incrementalSelectionActive=false;
		incrementalCandidates.clear();return SelectionEmpty;
	}
	const Candidate best=candidates[bestIndex];
	if(best.action.utility.total<0)
	{
		lastDiagnostics.rejected[RejectedNegativeUtility]++;
		if(incrementalLimits.activeNewConstruction<incrementalLimits.newConstruction)
			recordBlocked(incrementalIntents,incrementalSignature);
		incrementalSelectionActive=false;
		incrementalCandidates.clear();return SelectionEmpty;
	}
	selected=best.action;selected.id=nextActionId++;
	selected.worldSignature=incrementalSignature;
	lastDiagnostics.waterTier=selected.fallbackWaterTier?5:6;
	lastDiagnostics.selectedActionId=selected.id;
	lastDiagnostics.selectedUtility=selected.utility;
	incrementalSelectionActive=false;
	incrementalCandidates.clear();return SelectionFound;
}

void Planner::finishRelocation(int replacesBuildingId)
{
	for(auto& entry:actionMap)
		if(entry.second.purpose==Relocation
		   &&entry.second.replacesBuildingId==replacesBuildingId)
			entry.second.replacesBuildingId=-1;
	clearRelocationRefusal(replacesBuildingId);
}

int Planner::committedRoleCount(const WorldState& world,int role,unsigned productionMask) const
{
 auto matches=[&](int type,int level) {
  const auto* p=world.profile(type);const auto* v=p?p->atLevel(level):nullptr;
  return v && (v->roles&AIMaximaBuildings::roleBit(role)) &&
   (!productionMask || (v->productionUnitMask&productionMask)==productionMask);
 };
 int count=0;std::map<int,const WorldBuilding*> known;
 for(const auto& b:world.buildings){known[b.id]=&b;if(matches(b.buildingType,b.level))++count;}
 for(const auto& [id,a]:actionMap)if(activeState(a.state)&&(a.type==BuildCampusMember||a.type==BuildStandalone)&&matches(a.buildingType,a.targetLevel)) {
  const auto old=known.find(a.replacesBuildingId);
  const bool replacing=a.purpose==Relocation && old!=known.end() && matches(old->second->buildingType,old->second->level);
  if(!known.count(a.buildingId)){if(!replacing)++count;}else if(replacing)--count;
 }
 return count;
}
int Planner::activeRoleBuildCount(int role,DevelopmentPurpose purpose) const
{
 int count=0;for(const auto& [id,a]:actionMap)if(activeState(a.state)&&a.purpose==purpose&&(a.type==BuildCampusMember||a.type==BuildStandalone)&&serves(a.buildingType,role,a.targetLevel))++count;return count;
}
int Planner::committedBuildingCount(const WorldState& world,int buildingType) const
{
	int count=0;
	for(size_t i=0;i<world.buildings.size();++i)
		if(world.buildings[i].buildingType==buildingType)
			++count;
	for(std::map<int,DevelopmentAction>::const_iterator i=actionMap.begin();
		i!=actionMap.end();++i)
	{
		const DevelopmentAction& action=i->second;
		if((action.type!=BuildCampusMember&&action.type!=BuildStandalone)
		   ||action.buildingType!=buildingType||!activeState(action.state))
			continue;
		// A relocation replaces a building that still stands: the pair is one
		// commitment until the executor destroys the old one.
		const bool replacing=action.purpose==Relocation
			&&world.building(action.replacesBuildingId)!=NULL;
		// Once the register observes the building, it is already represented in
		// world.buildings. Before then, its active planner action is the commitment.
		if(!world.building(action.buildingId))
		{
			if(!replacing)++count;
		}
		else if(replacing)--count;
	}
	return count;
}

int Planner::activeBuildCount(int buildingType,DevelopmentPurpose purpose) const
{
	int count=0;
	for(std::map<int,DevelopmentAction>::const_iterator i=actionMap.begin();
		i!=actionMap.end();++i)
		if(i->second.buildingType==buildingType
		   &&i->second.purpose==purpose
		   &&(i->second.type==BuildCampusMember
		      ||i->second.type==BuildStandalone)
		   &&activeState(i->second.state))
			++count;
	return count;
}

void Planner::addReservationReferences(const Reservation& reservation)
{
	if(!reservation.footprintTiles.empty())
	{
		if(++footprintReferenceRevision==0)footprintReferenceRevision=1;
		footprintDistanceCacheSignature=0;
	}
	for(size_t i=0;i<reservation.footprintTiles.size();++i)
		if(reservation.footprintTiles[i]>=0&&reservation.footprintTiles[i]<int(footprintRefs.size()))
			++footprintRefs[reservation.footprintTiles[i]];
	for(size_t i=0;i<reservation.circulationTiles.size();++i)
		if(reservation.circulationTiles[i]>=0&&reservation.circulationTiles[i]<int(circulationRefs.size()))
		{
			if(circulationRefs[reservation.circulationTiles[i]]==0)
				++circulationReservedTileCount;
			++circulationRefs[reservation.circulationTiles[i]];
		}
}

int DevelopmentLimits::totalCapacity() const
{
	// An upgrade already underway cannot be undone when its quota shrinks.
	// Keep that commitment in its own category rather than charging it against
	// the separately authorized slots for new buildings.
	return newConstruction+std::max(level1Upgrades,activeLevel1Upgrades)
		+std::max(level2Upgrades,activeLevel2Upgrades);
}

bool Planner::revalidateSelection(const WorldState& world,
	const std::vector<DevelopmentIntent>& intents,
	const DevelopmentLimits& suppliedLimits, const DevelopmentAction& action,
	RejectionReason* rejected)
{
	DevelopmentLimits limits=suppliedLimits;
	const auto pending=actionMap.find(action.id);
	if(pending!=actionMap.end()&&pending->second.state==ParcelReserved
	   &&action.type==UpgradeBuilding)
	{
		// A waiting upgrade already owns one quota slot. Recheck its authority
		// against the other commitments, without counting it against itself.
		if(action.fromLevel==1)limits.activeLevel1Upgrades=std::max(0,limits.activeLevel1Upgrades-1);
		else if(action.fromLevel==2)limits.activeLevel2Upgrades=std::max(0,limits.activeLevel2Upgrades-1);
	}
	RejectionReason reason=RejectedAuthorization;
	bool authorized=false;
	const DevelopmentIntent* intent=NULL;
	int active=0;
	for(std::map<int,DevelopmentAction>::const_iterator i=actionMap.begin();
		i!=actionMap.end(); ++i)
		if(activeState(i->second.state)&&i->first!=action.id)++active;
	active=std::max(active,limits.activeNewConstruction
		+limits.activeLevel1Upgrades+limits.activeLevel2Upgrades);
	if(active<limits.totalCapacity())
	{
		if(action.type==BuildCampusMember || action.type==BuildStandalone)
		{
			for(size_t i=0; i<intents.size(); ++i)
				if(intents[i].buildingType==action.buildingType
				   && intents[i].purpose==action.purpose && intents[i].unmetCount>0)
				{intent=&intents[i];break;}
			authorized=intent && limits.activeNewConstruction<limits.newConstruction;
		}
		else if(action.type==RepairBuilding)
			authorized=limits.repairAllowed(action.buildingType);
		else if(action.type==UpgradeBuilding)
			authorized=limits.allowUpgrades
				&& limits.upgradePriority(action.buildingType,action.fromLevel)!=0
				&& ((action.fromLevel==1 && limits.activeLevel1Upgrades<limits.level1Upgrades)
					||(action.fromLevel==2 && limits.allowLevel2Upgrades
						&& limits.activeLevel2Upgrades<limits.level2Upgrades));
	}
	if(!authorized){if(rejected)*rejected=reason;return false;}
	if(intent)
	{
        if(intent->purpose==ForwardSupport && !AIMaxima::ForwardSupport::accepts(world,
            AIMaxima::ForwardSupport::front(*intent),action.centerX,action.centerY))
        {if(rejected)*rejected=RejectedAuthorization;return false;}
		if(!requiredSourcePresent(world,*intent))
		{if(rejected)*rejected=RejectedRequiredSource;return false;}
		if(intent->purpose==ColonySeed)
		{
			// These distance caches may still describe the selection snapshot.
			prepareScoringCaches(world);
			prepareColonyClaims(world,action.id);
			if(!colonyCandidatePasses(world,*intent,action,reason))
			{if(rejected)*rejected=reason;return false;}
		}
		else if(foodManagedType(action.buildingType))
		{
			// Capacity may have been claimed, burned or harvested away while
			// this selection was waiting. The action never claims against itself.
			prepareFoodLedger(world,action.id,
				intent->purpose==Relocation?intent->replacesBuildingId:-1);
			if(!foodCandidatePasses(world,intent,action,reason))
			{if(rejected)*rejected=reason;return false;}
			if(!relocationCandidatePasses(world,*intent,action,reason))
			{if(rejected)*rejected=reason;return false;}
		}
	}
	else
	{
		const WorldBuilding* building=world.building(action.buildingId);
		if(!building || building->buildingType!=action.buildingType
		   || building->level!=action.fromLevel)
		{if(rejected)*rejected=RejectedUpgradeContract;return false;}
		if(foodManagedType(action.buildingType))
		{
			prepareFoodLedger(world,action.id);
			if(!foodUpgradePasses(world,action,reason))
			{if(rejected)*rejected=reason;return false;}
		}
	}
	// An authorized upgrade may first need its reserved expansion cleared.
	// The separate before-issue check still requires an empty engine footprint.
	return revalidate(world,action,rejected,action.type!=UpgradeBuilding);
}

bool Planner::reserve(const WorldState& world, DevelopmentAction& action)
{
	ensureMaskSize(world.width*world.height);RejectionReason reason;
	if(!revalidate(world,action,&reason))
	{action.state=action.type==UpgradeBuilding?UpgradeBlocked:InvalidatedBeforeIssue;
	 actionMap[action.id]=action;
	 if(action.type==BuildCampusMember||action.type==BuildStandalone)
		blockedIntentSignatures[std::make_pair(action.buildingType,
			int(action.purpose))]=stateSignature(world);
	 lastDiagnostics.rejected[reason]++;return false;}
	// Remember the role a new tower is sited for, before this action counts
	// toward the next tower's ordinal.
	if((action.type==BuildStandalone||action.type==BuildCampusMember)
	   &&action.buildingId<0&&serves(action.buildingType,configuredTowerType,action.targetLevel))
		towerRoleByAction[action.id]=effectiveTowerRole(world,
			plannedTowerRole(world,action.buildingType),
			world.index(action.centerX,action.centerY));
	if(action.type==BuildStandalone&&serves(action.buildingType,configuredBarracksType,action.targetLevel)
	   &&action.reservationId<0)
	{
		std::vector<int> edge,neighbor;
		const int adjoining=adjoiningBarracks(world,action,edge,neighbor);
		if(adjoining>=0)
		{
			Reservation adjusted=reservationMap.at(adjoining);
			removeReservation(adjoining);
			adjusted.circulationTiles.erase(std::remove_if(adjusted.circulationTiles.begin(),
				adjusted.circulationTiles.end(),[&](int index){return contains(edge,index);}),
				adjusted.circulationTiles.end());
			reservationMap[adjoining]=adjusted;addReservationReferences(adjusted);
		}
	}
	Reservation reservation;reservation.id=nextReservationId++;reservation.actionId=action.id;
	reservation.footprintTiles=action.parcelTiles;
	if(action.type==UpgradeBuilding)
	{
		const BuildingLevelProfile* target=world.profile(action.buildingType)
			->atLevel(action.targetLevel);
		reservation.footprintTiles=footprintTiles(world,action.centerX,
			action.centerY,target->footprint);
	}
	reservation.circulationTiles=action.accessTiles;
	reservation.circulationTiles.insert(reservation.circulationTiles.end(),
		action.arteryTiles.begin(),action.arteryTiles.end());sortUnique(reservation.circulationTiles);
	if(action.type==BuildCampusMember&&action.campusId<0)
	{
		const DevelopmentTemplate* t=findTemplate(action.templateId);if(!t)return false;
		Campus campus;campus.id=nextCampusId++;campus.templateId=t->id;
		campus.originX=world.normalizeX(action.centerX-t->slots[action.slotId].centerX);
		campus.originY=world.normalizeY(action.centerY-t->slots[action.slotId].centerY);
		campus.slots.assign(t->slots.size(),CampusSlotState());campus.fallbackWaterTier=action.fallbackWaterTier;
		action.campusId=campus.id;campus.slots[action.slotId].actionId=action.id;
		campusList.push_back(campus);reservation.campusId=campus.id;reservation.permanent=true;
	}
	else if(action.type==BuildCampusMember)
	{
		const int c=findCampusIndex(action.campusId);if(c<0)return false;
		campusList[c].slots[action.slotId].actionId=action.id;
		// The original campus reservation already owns parcel and ring.
		reservation.footprintTiles.clear();reservation.circulationTiles.clear();
		reservation.campusId=action.campusId;reservation.permanent=false;
	}
	else if(action.type==BuildStandalone) reservation.permanent=true;
	action.reservationId=reservation.id;action.state=ParcelReserved;
	if(action.purpose==Relocation)refusedRelocations.erase(action.replacesBuildingId);
	reservationMap[reservation.id]=reservation;addReservationReferences(reservation);
	actionMap[action.id]=action;lastDiagnostics.reservationId=reservation.id;return true;
}

bool Planner::revalidate(const WorldState& world,const DevelopmentAction& action,
	RejectionReason* rejected,bool beforeIssue) const
{
	RejectionReason reason=RejectedTerrain;
	if(action.type==UpgradeBuilding||action.type==RepairBuilding)
	{
		const WorldBuilding* b=world.building(action.buildingId);
		if(!b||b->site||b->upgrading){reason=RejectedUpgradeContract;if(rejected)*rejected=reason;return false;}
		if(action.type==UpgradeBuilding&&(b->hp<b->hpMax
		   ||contractMaximumLevel(b->id,b->buildingType)<action.targetLevel))
		{reason=RejectedUpgradeContract;if(rejected)*rejected=reason;return false;}
		if(action.type==UpgradeBuilding)
		{
			const BuildingProfile* p=world.profile(b->buildingType);
			const BuildingLevelProfile* current=p?p->atLevel(b->level):NULL;
			const BuildingLevelProfile* target=p?p->atLevel(action.targetLevel):NULL;
			const int reservationId=contractReservationId(b->id,b->buildingType);
			std::map<int,Reservation>::const_iterator reservation=reservationMap.find(reservationId);
			if(!current||!target||reservation==reservationMap.end())
			{reason=RejectedUpgradeContract;if(rejected)*rejected=reason;return false;}
			std::vector<int> own=footprintTiles(world,b->centerX,b->centerY,current->footprint);
			std::vector<int> promised=footprintTiles(world,b->centerX,b->centerY,target->footprint);
			for(size_t i=0;i<promised.size();++i)
			{
				const WorldTile& tile=world.tiles[promised[i]];
				if(!contains(reservation->second.footprintTiles,promised[i])
				   ||(tile.occupied&&!contains(own,promised[i]))
				   ||!tile.discovered||!tile.buildable||tile.blocksConstruction())
				{reason=RejectedUpgradeContract;if(rejected)*rejected=reason;return false;}
				if(tile.clearableResource&&beforeIssue)
				{if(rejected)*rejected=RejectedClearableResource;return false;}
			}
		}
		if(beforeIssue && action.type==UpgradeBuilding && foodManagedType(action.buildingType)) {
            prepareFoodLedger(world,action.id,action.buildingId);
            if(!foodUpgradePasses(world,action,reason)) {if(rejected)*rejected=reason;return false;}
        }
		if(action.type==RepairBuilding&&!repairWanted(world,*b))
		{reason=RejectedUpgradeContract;if(rejected)*rejected=reason;return false;}
		return true;
	}
	// Reserved sites may wait for clearing. Recheck new-food ownership when
	// they finally issue too, not only when the original candidate was selected.
	if(beforeIssue && action.purpose==ColonySeed)
	{
		prepareColonyClaims(world,action.id);
		DevelopmentIntent colony;colony.purpose=ColonySeed;
		if(!colonyCandidatePasses(world,colony,action,reason))
		{if(rejected)*rejected=reason;return false;}
	}
	else if(beforeIssue && foodManagedType(action.buildingType))
	{
		// Reserved parcels can wait for clearing. Recheck the capacity that
		// justified this site when it finally issues, not only when it won.
		prepareFoodLedger(world,action.id,
			action.purpose==Relocation?action.replacesBuildingId:-1);
		if(!foodCandidatePasses(world,NULL,action,reason))
		{if(rejected)*rejected=reason;return false;}
		DevelopmentIntent relocation;relocation.purpose=action.purpose;
		relocation.replacesBuildingId=action.replacesBuildingId;
		if(!relocationCandidatePasses(world,relocation,action,reason))
		{if(rejected)*rejected=reason;return false;}
	}
	const std::vector<int> initial=footprintTiles(world,action.centerX,action.centerY,
		action.initialFootprint);
	const bool fillsExistingCampus=action.type==BuildCampusMember
		&&action.campusId>=0;
	if(beforeIssue&&action.requiresSwimmingBuilders&&world.swimmingBuilders<action.workers)
	{reason=RejectedIslandBuilders;if(rejected)*rejected=reason;return false;}
	bool valid=true;
	for(size_t i=0;i<initial.size();++i)
	{
		const WorldTile& t=world.tiles[initial[i]];
		if(!t.discovered){reason=RejectedUndiscovered;valid=false;break;}
        if(action.purpose==ForwardSupport && t.threat>0)
        {reason=RejectedAuthorization;valid=false;break;}
		if(!t.buildable){reason=RejectedTerrain;valid=false;break;}
		if(t.occupied){reason=RejectedBuilding;valid=false;break;}
		if(t.blocksConstruction()){reason=t.woodReserve?RejectedReservation:RejectedPermanentResource;valid=false;break;}
		if(t.clearableResource&&beforeIssue){reason=RejectedClearableResource;valid=false;break;}
		bool conflict=false;
		for(std::map<int,Reservation>::const_iterator r=reservationMap.begin();r!=reservationMap.end();++r)
			if(r->first!=action.reservationId
			   &&(action.campusId<0||r->second.campusId!=action.campusId)
			   &&contains(r->second.footprintTiles,initial[i])){conflict=true;break;}
		if(conflict){reason=RejectedReservation;valid=false;break;}
	}
	if(!valid){if(rejected)*rejected=reason;return false;}
	// The permanent reservation of an existing compact campus covers its whole
	// parcel and outer access ring.  Other completed campus members therefore
	// legitimately occupy parcel tiles when a later slot is issued.  Revalidate
	// the new member's own initial footprint above and the durable reservation
	// contract below; applying the new-campus whole-parcel test here caused the
	// same valid slot to be selected, rejected and retried every eight ticks.
	if(!fillsExistingCampus)
	{
		std::vector<int> sharedEdge,neighbor;
		if(action.type==BuildStandalone&&serves(action.buildingType,configuredBarracksType,action.targetLevel))
		{
			auto expected=ringTiles(world,action.parcelTiles);
			if(action.reservationId<0)
			{
				adjoiningBarracks(world,action,sharedEdge,neighbor);
				expected.erase(std::remove_if(expected.begin(),expected.end(),
					[&](int index){return contains(neighbor,index);}),expected.end());
				if(expected!=action.accessTiles)
				{if(rejected)*rejected=RejectedAccess;return false;}
			}
			for(int index:action.parcelTiles)
				if(isCirculationReserved(index)&&!contains(sharedEdge,index))
				{if(rejected)*rejected=RejectedCirculation;return false;}
		}
		for(size_t i=0;i<action.parcelTiles.size();++i)
		{
			const WorldTile& t=world.tiles[action.parcelTiles[i]];
			if(!t.discovered||!t.buildable||t.occupied||t.blocksConstruction())
			{reason=t.occupied?RejectedBuilding:RejectedTerrain;if(rejected)*rejected=reason;return false;}
		}
		for(size_t i=0;i<action.accessTiles.size();++i)
		{
			const WorldTile& t=world.tiles[action.accessTiles[i]];
			if(!t.discovered||!t.buildable||t.occupied||t.blocksConstruction())
			{reason=RejectedAccess;if(rejected)*rejected=reason;return false;}
		}
		for(size_t i=0;i<action.arteryTiles.size();++i)
		{
			const int index=action.arteryTiles[i];const WorldTile& tile=world.tiles[index];
			if(!tile.discovered||!tile.canWalk()||tile.occupied||tile.blocksConstruction()
			   ||isFootprintReserved(index))
			{
				reason=RejectedCirculation;
				if(rejected)*rejected=reason;return false;
			}
		}
	}
	if(action.reservationId>=0)
	{
		std::map<int,Reservation>::const_iterator reservation=reservationMap.find(action.reservationId);
		if(reservation==reservationMap.end())
		{reason=RejectedReservation;if(rejected)*rejected=reason;return false;}
		// A campus-fill action uses the permanent campus reservation; its own
		// transient reservation is intentionally empty.
		const Reservation* promised=&reservation->second;
		if(action.campusId>=0&&promised->footprintTiles.empty())
			for(std::map<int,Reservation>::const_iterator r=reservationMap.begin();r!=reservationMap.end();++r)
				if(r->second.campusId==action.campusId&&r->second.permanent){promised=&r->second;break;}
		for(size_t i=0;i<action.parcelTiles.size();++i)
			if(!contains(promised->footprintTiles,action.parcelTiles[i]))
			{reason=RejectedReservation;if(rejected)*rejected=reason;return false;}
		for(size_t i=0;i<action.accessTiles.size();++i)
			if(!contains(promised->circulationTiles,action.accessTiles[i]))
			{reason=RejectedAccess;if(rejected)*rejected=reason;return false;}
	}
	return true;
}

void Planner::markIssued(int actionId,int buildingId,int tick)
{
	std::map<int,DevelopmentAction>::iterator action=actionMap.find(actionId);
	if(action==actionMap.end())return;
	action->second.buildingId=buildingId;action->second.issuedTick=tick;
	action->second.state=CreateIssued;
	const auto towerRole=towerRoleByAction.find(actionId);
	if(towerRole!=towerRoleByAction.end())
	{
		if(buildingId>=0)towerRoleByBuilding[buildingId]=towerRole->second;
		towerRoleByAction.erase(towerRole);
	}
	std::map<int,Reservation>::iterator reservation=reservationMap.find(action->second.reservationId);
	if(reservation!=reservationMap.end())reservation->second.buildingId=buildingId;
}

void Planner::markInvalidated(int actionId,ActionLifecycleState state,uint32_t signature,
	int coordinateKey)
{
	std::map<int,DevelopmentAction>::iterator action=actionMap.find(actionId);
	if(action==actionMap.end())return;action->second.state=state;
	if(action->second.type==BuildCampusMember||action->second.type==BuildStandalone)
		blockedIntentSignatures[std::make_pair(action->second.buildingType,
			int(action->second.purpose))]=signature;
	if((state==EngineRejected||state==InvalidatedBeforeIssue)
	   &&coordinateKey>=0&&(action->second.type==BuildCampusMember
	   ||action->second.type==BuildStandalone))
		coordinateQuarantines[coordinateKey]=signature;
	const auto reservation=reservationMap.find(action->second.reservationId);
	// The first member owns the shared campus contract. Its failure cannot
	// release space still promised to another live or pending member.
	if(reservation!=reservationMap.end()
	   &&(reservation->second.campusId<0||!reservation->second.permanent))
		removeReservation(reservation->first);
	const int campusIndex=findCampusIndex(action->second.campusId);
	if(campusIndex>=0)
	{
		Campus& campus=campusList[campusIndex];
		if(action->second.slotId>=0&&action->second.slotId<int(campus.slots.size()))
			campus.slots[action->second.slotId].actionId=-1;
		bool occupied=false,pending=false;
		for(size_t slot=0;slot<campus.slots.size();++slot)
		{occupied=occupied||campus.slots[slot].buildingId>=0;
		 pending=pending||campus.slots[slot].actionId>=0;}
		if(!occupied&&!pending)
		{
			std::vector<int> reservations;
			for(std::map<int,Reservation>::const_iterator r=reservationMap.begin();
				r!=reservationMap.end();++r)
				if(r->second.campusId==campus.id)reservations.push_back(r->first);
			for(size_t r=0;r<reservations.size();++r)removeReservation(reservations[r]);
			campusList.erase(campusList.begin()+campusIndex);
		}
	}
}

void Planner::removeReservation(int id)
{
	std::map<int,Reservation>::iterator found=reservationMap.find(id);if(found==reservationMap.end())return;
	const Reservation& r=found->second;
	if(!r.footprintTiles.empty())
	{
		if(++footprintReferenceRevision==0)footprintReferenceRevision=1;
		footprintDistanceCacheSignature=0;
	}
	for(size_t i=0;i<r.footprintTiles.size();++i)if(footprintRefs[r.footprintTiles[i]])--footprintRefs[r.footprintTiles[i]];
	for(size_t i=0;i<r.circulationTiles.size();++i)
		if(circulationRefs[r.circulationTiles[i]])
		{
			--circulationRefs[r.circulationTiles[i]];
			if(circulationRefs[r.circulationTiles[i]]==0)
				--circulationReservedTileCount;
		}
	reservationMap.erase(found);
}

void Planner::adoptStartingBuildings(const WorldState& world)
{
	ensureMaskSize(world.width*world.height);
	std::vector<const WorldBuilding*> ordered;
	for(size_t b=0;b<world.buildings.size();++b)ordered.push_back(&world.buildings[b]);
	std::sort(ordered.begin(),ordered.end(),[this](const WorldBuilding* a,
		const WorldBuilding* b)
	{
		const bool aSwarm=serves(a->buildingType,configuredSwarmType);
		const bool bSwarm=serves(b->buildingType,configuredSwarmType);
		if(aSwarm!=bSwarm)return aSwarm;
		if(a->age!=b->age)return a->age>b->age;
		return a->id<b->id;
	});
	for(size_t index=0;index<ordered.size();++index)
	{
		const WorldBuilding& building=*ordered[index];
		const int existingIndex=findStandaloneIndex(building.id);
		if(building.site||building.upgrading
		   ||(existingIndex>=0&&!standaloneList[existingIndex].preexisting))continue;
		bool plannerOwned=false;
		for(size_t c=0;c<campusList.size()&&!plannerOwned;++c)
			for(size_t s=0;s<campusList[c].slots.size();++s)
				if(campusList[c].slots[s].buildingId==building.id)
				{plannerOwned=true;break;}
		for(std::map<int,DevelopmentAction>::const_iterator action=actionMap.begin();
			action!=actionMap.end()&&!plannerOwned;++action)
			if(action->second.buildingId==building.id)
				plannerOwned=true;
		if(plannerOwned&&existingIndex<0)continue;
		const BuildingProfile* profile=world.profile(building.buildingType);if(!profile)continue;
		if(existingIndex>=0&&standaloneList[existingIndex].maximumLevel>=profile->maximumLevel())continue;
		StandaloneContract contract;contract.buildingId=building.id;contract.buildingType=building.buildingType;
		contract.centerX=building.centerX;contract.centerY=building.centerY;contract.preexisting=true;
		contract.maximumLevel=building.level;
		if(existingIndex>=0)contract=standaloneList[existingIndex];
		const BuildingLevelProfile* currentLevel=profile->atLevel(building.level);
		if(!currentLevel)continue;
		std::vector<int> promised=footprintTiles(world,building.centerX,
			building.centerY,currentLevel->footprint);
		RejectionReason currentReason=RejectedTerrain;
		if(!legalTiles(world,promised,false,currentReason,building.id,contract.reservationId))
			continue;
		std::vector<int> access=ringTiles(world,promised);
		// Retain the highest legal intermediate level, and reconsider capped
		// preexisting contracts after discovery or an obstruction changes.
		const int previousMaximum=contract.maximumLevel;
		for(int level=profile->maximumLevel();level>previousMaximum;--level)
		{
			const BuildingLevelProfile* terminal=profile->atLevel(level);
			if(!terminal)continue;
			std::vector<int> footprint=footprintTiles(world,building.centerX,building.centerY,profile->envelope(level));
			std::vector<int> terminalRing=ringTiles(world,footprint);
			RejectionReason reason=RejectedTerrain;
			bool ringLegal=true;
			for(size_t i=0;i<terminalRing.size();++i)
			{
				const WorldTile& tile=world.tiles[terminalRing[i]];
				const auto own=reservationMap.find(contract.reservationId);
				const bool ownFootprint=own!=reservationMap.end()
					&&contains(own->second.footprintTiles,terminalRing[i]);
				if(!tile.discovered||!tile.buildable||tile.occupied||tile.blocksConstruction()
				   ||(isFootprintReserved(terminalRing[i])
				      &&footprintRefs[terminalRing[i]]>unsigned(ownFootprint)))
				{ringLegal=false;break;}
			}
			if(legalTiles(world,footprint,false,reason,building.id,contract.reservationId)&&ringLegal)
			{contract.maximumLevel=level;promised=footprint;access=terminalRing;break;}
		}
		if(existingIndex>=0&&contract.maximumLevel==previousMaximum)continue;
		// Preexisting buildings are allowed to retain only the access that is
		// currently usable, but every retained tile is protected from new parcels.
		std::vector<int> usableAccess;
		for(size_t i=0;i<access.size();++i)
		{
			const WorldTile& tile=world.tiles[access[i]];
			if(tile.discovered&&tile.buildable&&!tile.occupied&&!tile.blocksConstruction()
			   &&!contains(promised,access[i])&&!isFootprintReserved(access[i]))
				usableAccess.push_back(access[i]);
		}
		Reservation reservation;reservation.id=existingIndex>=0
			?contract.reservationId:nextReservationId++;
		if(existingIndex>=0)removeReservation(reservation.id);
		reservation.buildingId=building.id;reservation.footprintTiles=promised;
		reservation.circulationTiles=usableAccess;reservation.permanent=true;
		contract.reservationId=reservation.id;reservationMap[reservation.id]=reservation;
		addReservationReferences(reservation);
		if(existingIndex>=0)standaloneList[existingIndex]=contract;
		else standaloneList.push_back(contract);
	}
}

void Planner::observe(const WorldState& world)

{
	observe(world,world.computeSignature());
}

void Planner::observe(const WorldState& world,uint32_t occupancySignature)
{
	ensureMaskSize(world.width*world.height);
	const uint32_t signature=stateSignature(occupancySignature);
	for(std::map<int,DevelopmentAction>::iterator i=actionMap.begin();i!=actionMap.end();++i)
	{
		DevelopmentAction& action=i->second;if(!activeState(action.state)||action.state==ParcelReserved)continue;
		const WorldBuilding* building=world.building(action.buildingId);
		if(action.type==BuildCampusMember||action.type==BuildStandalone)
		{
			if(building)
			{
				if(building->site){action.state=SiteObserved;continue;}
				action.state=Completed;
				if(action.type==BuildStandalone&&findStandaloneIndex(building->id)<0)
				{
					StandaloneContract c;c.buildingId=building->id;c.buildingType=building->buildingType;
					c.centerX=building->centerX;c.centerY=building->centerY;
					const BuildingProfile* p=world.profile(building->buildingType);
					c.maximumLevel=p?p->maximumLevel():building->level;c.reservationId=action.reservationId;
					standaloneList.push_back(c);
				}
				const int c=findCampusIndex(action.campusId);
				if(c>=0&&action.slotId>=0&&action.slotId<int(campusList[c].slots.size()))
				{CampusSlotState& s=campusList[c].slots[action.slotId];s.buildingId=building->id;s.actionId=-1;s.currentLevel=building->level;}
				if(action.type==BuildCampusMember)
				{
					std::map<int,Reservation>::const_iterator r=reservationMap.find(action.reservationId);
					if(r!=reservationMap.end()&&!r->second.permanent)removeReservation(action.reservationId);
				}
			}
			else if(action.state==SiteObserved)
			{
				action.state=DestroyedDuringConstruction;
				blockedIntentSignatures[std::make_pair(action.buildingType,
					int(action.purpose))]=signature;
				std::map<int,Reservation>::const_iterator reservation=
					reservationMap.find(action.reservationId);
				if(action.type==BuildStandalone
				   ||(reservation!=reservationMap.end()&&!reservation->second.permanent))
					removeReservation(action.reservationId);
			}
			else if(action.issuedTick>=0
				&&world.tick-action.issuedTick>placementPolicy.actionTimeoutTicks)
			{
				coordinateQuarantines[world.index(action.centerX,action.centerY)]=occupancySignature;
				markInvalidated(action.id,CreateTimedOut,signature);
			}
		}
		else
		{
			if(!building)
			{action.state=DestroyedDuringConstruction;removeReservation(action.reservationId);continue;}
			if(building->site||building->upgrading){action.state=SiteObserved;continue;}
			if(action.type==RepairBuilding&&building->hp>=building->hpMax)
			{action.state=Completed;removeReservation(action.reservationId);}
			else if(action.type==UpgradeBuilding&&building->level>=action.targetLevel)
			{action.state=Completed;removeReservation(action.reservationId);}
			else if(action.issuedTick>=0
				&&world.tick-action.issuedTick>placementPolicy.actionTimeoutTicks)
			{action.state=UpgradeBlocked;removeReservation(action.reservationId);}
		}
	}
	releaseDestroyedCampuses(world);
	pruneTowerRoles(world);
}

void Planner::releaseDestroyedCampuses(const WorldState& world)
{
	for(size_t c=0;c<campusList.size();)
	{
		Campus& campus=campusList[c];const DevelopmentTemplate* t=findTemplate(campus.templateId);
		bool member=false,pending=false;
		for(size_t s=0;s<campus.slots.size();++s)
		{
			CampusSlotState& slot=campus.slots[s];
			if(slot.buildingId>=0)
			{
				const WorldBuilding* b=world.building(slot.buildingId);
				if(b){member=true;slot.currentLevel=b->level;}else slot.buildingId=-1;
			}
			if(slot.actionId>=0)
			{
				std::map<int,DevelopmentAction>::const_iterator a=actionMap.find(slot.actionId);
				if(a!=actionMap.end()&&activeState(a->second.state))pending=true;else slot.actionId=-1;
			}
			if(!slot.unusable&&slot.buildingId<0&&slot.actionId<0&&t)
			{
				const std::vector<int> tiles=footprintTiles(world,
					campus.originX+t->slots[s].centerX,campus.originY+t->slots[s].centerY,
					t->slots[s].initialFootprint);
				for(size_t k=0;k<tiles.size();++k)if(world.tiles[tiles[k]].occupied)
				{slot.unusable=true;break;}
			}
		}
		if(member||pending){++c;continue;}
		std::vector<int> remove;
		for(std::map<int,Reservation>::const_iterator r=reservationMap.begin();r!=reservationMap.end();++r)
			if(r->second.campusId==campus.id)remove.push_back(r->first);
		for(size_t r=0;r<remove.size();++r)removeReservation(remove[r]);
		campusList.erase(campusList.begin()+c);
	}
	for(size_t i=0;i<standaloneList.size();)
	{
		if(world.building(standaloneList[i].buildingId)){++i;continue;}
		removeReservation(standaloneList[i].reservationId);standaloneList.erase(standaloneList.begin()+i);
	}
}

uint32_t Planner::blockedSignature(int type,DevelopmentPurpose purpose) const
{
	std::map<std::pair<int,int>,uint32_t>::const_iterator i=
		blockedIntentSignatures.find(std::make_pair(type,int(purpose)));
	return i==blockedIntentSignatures.end()?0:i->second;
}

template<class Archive> void Planner::executionState(Archive& a)
{
	a("retryInputSignature",retryInputSignature);
	a("incrementalSelectionActive",incrementalSelectionActive);
	a.index("incrementalIntentIndex",incrementalIntentIndex);
	a("incrementalWorld",incrementalWorld);
	a("incrementalIntents",incrementalIntents);
    for(const auto& intent:incrementalIntents)
        if(intent.purpose==ForwardSupport && (intent.supportX>=incrementalWorld.width
            || intent.supportY>=incrementalWorld.height))
            throw std::runtime_error("Maxima forward-support anchor outside selection world");
	a("incrementalLimits",incrementalLimits);
	a("incrementalSignature",incrementalSignature);
	a("incrementalOccupancySignature",incrementalOccupancySignature);
	a("incrementalHasNetwork",incrementalHasNetwork);
	a("incrementalCachesPrepared",incrementalCachesPrepared);
	a("incrementalRoutePreparation",incrementalRoutePreparation);
	a("incrementalCandidates",incrementalCandidates);
	a.index("incrementalBuildOriginCursor",incrementalBuildOriginCursor);
	a("incrementalBestStrict",incrementalBestStrict);
	a("incrementalBestFallback",incrementalBestFallback);
	a("incrementalHasStrict",incrementalHasStrict);
	a("incrementalHasFallback",incrementalHasFallback);
	a.index("incrementalStrictCount",incrementalStrictCount);
	a.index("incrementalFallbackCount",incrementalFallbackCount);
	a("lastDiagnostics",lastDiagnostics);
	a("circulationReservedTileCount",circulationReservedTileCount);
	a("routeCacheSignature",routeCacheSignature);
	a("routeDistanceCache",routeDistanceCache);
	a("routeParentCache",routeParentCache);
	a("waterMaskCache",waterMaskCache);
	a("waterDistanceCache",waterDistanceCache);
	a("footprintDistanceCache",footprintDistanceCache);
	a("footprintDistanceCacheSignature",footprintDistanceCacheSignature);
    if(a.version()>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES) {
        a("materialSourceCache",materialSourceCache);
        a("materialDistanceCache",materialDistanceCache);
        a("materialDistanceCacheValid",materialDistanceCacheValid);
    } else {
        std::vector<int8_t> oldSources; a("materialSourceCache",oldSources);
        materialSourceCache.clear(); materialSourceCache.reserve(oldSources.size());
        for(int source:oldSources) {
            if(source < -1 || source>=8) throw std::runtime_error("Invalid legacy material source");
            materialSourceCache.push_back(source<0 ? 0 : MaterialMask(1u<<source));
        }
        DistanceField oldDistances[8]; bool oldValid[8]{};
        a("materialDistanceCache",oldDistances);a("materialDistanceCacheValid",oldValid);
        for(unsigned m=0;m<MaterialCount;++m) {
            materialDistanceCache[m]=m<8 ? std::move(oldDistances[m]) : DistanceField{};
            materialDistanceCacheValid[m]=m<8 && oldValid[m];
        }
    }
	a("maximumFarmCapacityCache",maximumFarmCapacityCache);
	a("maximumFoodOpportunityCache",maximumFoodOpportunityCache);
	a.template legacyVector<uint64_t>("foodOpportunitySourceCache",foodOpportunitySourceCache,
		[](uint32_t x){return uint64_t(x);},[](uint64_t x){
			if(x>UINT32_MAX) throw std::runtime_error("Invalid food opportunity source");
			return uint32_t(x);
		});
	a("foodHaloMaximumCache",foodHaloMaximumCache);
	a("foodHaloRadiusCache",foodHaloRadiusCache);
	a("threatProtectionSourceCache",threatProtectionSourceCache);
	a("threatPrefixCache",threatPrefixCache);
	a("protectionPrefixCache",protectionPrefixCache);
	a("buildingDistanceSourceCache",buildingDistanceSourceCache);
	a("completedBuildingDistanceCache",completedBuildingDistanceCache);
	{
		// A retired cache keeps its slot in the saved layout: written empty
		// since role-sited towers, and any saved contents are discarded.
		DistanceField retired;
		a("criticalBuildingDistanceCache",retired);
	}
	a("towerBuildingDistanceCache",towerBuildingDistanceCache);
	a("completedBuildingCountCache",completedBuildingCountCache);
	a("scoringReservedGeneration",scoringReservedGeneration);
	a("scoringAffectedGeneration",scoringAffectedGeneration);
	a("scoringBlockedNeighbors",scoringBlockedNeighbors);
    if(a.compact())
    {
        a("scoringNeighborhoodWidth",scoringNeighborhoodWidth);
        a("scoringNeighborhoodHeight",scoringNeighborhoodHeight);
        const bool dimensions=scoringNeighborhoodWidth>0 && scoringNeighborhoodHeight>0 &&
            uint64_t(scoringNeighborhoodWidth)*scoringNeighborhoodHeight<=16777216u/9;
        // Wire tags: 0 absent, 1 exact canonical geometry, 2 explicit contents.
        // Only exact equality permits reconstruction; stale/custom tables survive.
        unsigned mode=0;
        if constexpr(std::is_same_v<Archive,AIMaximaContinuation::Writer>)
        {
            if(scoringNeighborhoodCache)
            {
                mode=2;
                if(dimensions && scoringNeighborhoodCache->size()==size_t(scoringNeighborhoodWidth)*scoringNeighborhoodHeight*9 &&
                   *scoringNeighborhoodCache==*neighborhoodTable(scoringNeighborhoodWidth,scoringNeighborhoodHeight)) mode=1;
            }
        }
        a("neighborhoodEncoding",mode);
        if(mode>2 || (mode==1 && !dimensions)) throw std::runtime_error("Invalid neighborhood table");
        if constexpr(std::is_same_v<Archive,AIMaximaContinuation::Reader>)
        {
            if(mode==0) scoringNeighborhoodCache.reset();
            else if(mode==1) scoringNeighborhoodCache=neighborhoodTable(scoringNeighborhoodWidth,scoringNeighborhoodHeight);
            else
            {
                std::vector<int> table; a("scoringNeighborhoodCache",table);
                scoringNeighborhoodCache=std::make_shared<const std::vector<int>>(std::move(table));
            }
        }
        else if(mode==2) a("scoringNeighborhoodCache",*scoringNeighborhoodCache);
    }
    else
    {
	// Retain the legacy vector encoding, including empty/uninitialized state.
	std::vector<int> emptyNeighborhood;
	if constexpr(std::is_same_v<Archive,AIMaximaContinuation::Reader>)
	{
		a("scoringNeighborhoodCache",emptyNeighborhood);
		scoringNeighborhoodCache=std::make_shared<const std::vector<int>>(std::move(emptyNeighborhood));
	}
	else a("scoringNeighborhoodCache",scoringNeighborhoodCache ? *scoringNeighborhoodCache : emptyNeighborhood);
	a("scoringNeighborhoodWidth",scoringNeighborhoodWidth);
	a("scoringNeighborhoodHeight",scoringNeighborhoodHeight);
    }
	a("scoringReservedScratch",scoringReservedScratch);
	a("scoringAffectedScratch",scoringAffectedScratch);
	a("scoringGeneration",scoringGeneration);
	a("footprintReferenceRevision",footprintReferenceRevision);
	a("colonyFoodClaims",colonyFoodClaims);
	a("colonyAnchors",colonyAnchors);
	a("refusedRelocations",refusedRelocations);
	{
		std::map<int,int> links;
		for(const auto& entry:actionMap)
			links[entry.first]=entry.second.replacesBuildingId;
		a("relocationLinks",links);
		if(links.size()!=actionMap.size())
			throw std::runtime_error("Incomplete Maxima relocation relationships");
		for(auto& entry:actionMap)
		{
			const auto link=links.find(entry.first);
			if(link==links.end())
				throw std::runtime_error("Unknown Maxima relocation action");
			entry.second.replacesBuildingId=link->second;
		}
	}
}

void Planner::saveExecutionState(GAGCore::OutputStream* stream) const
{
    stream->writeEnterSection("PlacementExecution95");
    AIMaximaContinuation::Writer archive(stream,true);
    const_cast<Planner*>(this)->executionState(archive);
    stream->writeLeaveSection();
}
bool Planner::repairWanted(const WorldState& world,const WorldBuilding& building) const
{
	if(building.hp>=building.hpMax)return false;
	if(!serves(building.buildingType,configuredTowerType,building.level))return true;
	if(static_cast<long long>(building.hp)*100
	   >=static_cast<long long>(building.hpMax)*placementPolicy.towerRepairHealthPercent)
		return false;
	return !std::binary_search(world.contestedBuildings.begin(),
		world.contestedBuildings.end(),building.id);
}

void Planner::restoreFoodUpgradeRetries(std::map<int,int> retries,int tick)
{
	for(const auto& [building,retry]:retries)
		if(building<0||retry<0||retry>tick+100000)
			throw std::runtime_error("Invalid saved food upgrade retry");
	foodUpgradeRetryTick=std::move(retries);
}

Planner::TowerState Planner::towerState() const
{
	TowerState state;
	state.pendingEnemyStructures=incrementalWorld.enemyStructures;
	state.pendingContestedBuildings=incrementalWorld.contestedBuildings;
	state.structureDistance=structureDistanceCache;
	state.enemyStructureDistance=enemyStructureDistanceCache;
	state.enemyStructureSource=enemyStructureSourceCache;
	state.enemyStructureGap=enemyStructureGapCache;
	return state;
}
void Planner::restoreTowerState(TowerState state)
{
	auto sortedIndexes=[](const std::vector<int>& values,int size)
	{
		for(int index:values)if(index<0||index>=size)return false;
		return std::is_sorted(values.begin(),values.end())
			&&std::adjacent_find(values.begin(),values.end())==values.end();
	};
	if(!sortedIndexes(state.pendingEnemyStructures,incrementalWorld.width*incrementalWorld.height))
		throw std::runtime_error("Invalid saved enemy structures");
	if(!std::is_sorted(state.pendingContestedBuildings.begin(),state.pendingContestedBuildings.end())
	   ||std::adjacent_find(state.pendingContestedBuildings.begin(),state.pendingContestedBuildings.end())
		!=state.pendingContestedBuildings.end()
	   ||state.pendingContestedBuildings.size()>incrementalWorld.buildings.size())
		throw std::runtime_error("Invalid saved contested buildings");
	for(int id:state.pendingContestedBuildings)
		if(!incrementalWorld.building(id))throw std::runtime_error("Invalid saved contested building");
	// The derived fields share the saved building caches' map size, or are empty.
	const size_t size=completedBuildingDistanceCache.size();
	for(const DistanceField* field:{&state.structureDistance,&state.enemyStructureDistance})
		if(!field->empty()&&field->size()!=size)
			throw std::runtime_error("Invalid saved tower siting cache");
	if(!sortedIndexes(state.enemyStructureSource,int(std::max(size,state.enemyStructureDistance.size())))
	   ||state.enemyStructureGap<0)
		throw std::runtime_error("Invalid saved tower siting cache");
	incrementalWorld.enemyStructures=std::move(state.pendingEnemyStructures);
	incrementalWorld.contestedBuildings=std::move(state.pendingContestedBuildings);
	structureDistanceCache=std::move(state.structureDistance);
	enemyStructureDistanceCache=std::move(state.enemyStructureDistance);
	enemyStructureSourceCache=std::move(state.enemyStructureSource);
	enemyStructureGapCache=state.enemyStructureGap;
}
void Planner::loadExecutionState(GAGCore::InputStream* stream,int versionMinor)
{
    stream->readEnterSection("PlacementExecution95");
    AIMaximaContinuation::Reader archive(stream,versionMinor>=FILE_FORMAT_VERSION_COMPACT_STATE,versionMinor);
    executionState(archive);
    scanOrderCache.clear(); // rebuilt from the restored distance cache
    colonyFoodPrefix.clear(); // rebuilt from the restored claims
    if(scoringNeighborhoodCache && !scoringNeighborhoodCache->empty()
       && scoringNeighborhoodWidth>0 && scoringNeighborhoodHeight>0
       && uint64_t(scoringNeighborhoodWidth)*scoringNeighborhoodHeight*9==scoringNeighborhoodCache->size())
    {
        auto shared=neighborhoodTable(scoringNeighborhoodWidth,scoringNeighborhoodHeight);
        // Share only exact canonical content: unusual saved tables must retain
        // their original bytes and continuation behavior.
        if(*shared==*scoringNeighborhoodCache) scoringNeighborhoodCache=std::move(shared);
    }
    stream->readLeaveSection();
}

void Planner::save(GAGCore::OutputStream* stream) const
{
	stream->writeEnterSection("V3PlacementPlanner");
	stream->writeSint32(nextCampusId,"next_campus_id");stream->writeSint32(nextReservationId,"next_reservation_id");stream->writeSint32(nextActionId,"next_action_id");
	stream->writeEnterSection("campuses");stream->writeUint32(campusList.size(),"size");
	for(size_t i=0;i<campusList.size();++i){stream->writeEnterSection(i);const Campus& c=campusList[i];stream->writeSint32(c.id,"id");stream->writeSint32(c.templateId,"template_id");stream->writeSint32(c.originX,"origin_x");stream->writeSint32(c.originY,"origin_y");stream->writeUint8(c.fallbackWaterTier,"fallback");stream->writeUint32(c.slots.size(),"slot_size");for(size_t s=0;s<c.slots.size();++s){stream->writeEnterSection(s);stream->writeSint32(c.slots[s].buildingId,"building_id");stream->writeSint32(c.slots[s].actionId,"action_id");stream->writeSint32(c.slots[s].currentLevel,"level");stream->writeUint8(c.slots[s].unusable,"unusable");stream->writeLeaveSection();}stream->writeLeaveSection();}stream->writeLeaveSection();
	stream->writeEnterSection("standalone");stream->writeUint32(standaloneList.size(),"size");for(size_t i=0;i<standaloneList.size();++i){stream->writeEnterSection(i);const StandaloneContract& c=standaloneList[i];stream->writeSint32(c.buildingId,"building_id");stream->writeSint32(c.buildingType,"building_type");stream->writeSint32(c.centerX,"x");stream->writeSint32(c.centerY,"y");stream->writeSint32(c.maximumLevel,"maximum_level");stream->writeSint32(c.reservationId,"reservation_id");stream->writeUint8(c.preexisting,"preexisting");stream->writeLeaveSection();}stream->writeLeaveSection();
	stream->writeEnterSection("reservations");stream->writeUint32(reservationMap.size(),"size");size_t n=0;for(std::map<int,Reservation>::const_iterator i=reservationMap.begin();i!=reservationMap.end();++i,++n){stream->writeEnterSection(n);const Reservation& r=i->second;stream->writeSint32(r.id,"id");stream->writeSint32(r.campusId,"campus_id");stream->writeSint32(r.buildingId,"building_id");stream->writeSint32(r.actionId,"action_id");stream->writeUint8(r.permanent,"permanent");writeIntVector(stream,"footprint",r.footprintTiles);writeIntVector(stream,"circulation",r.circulationTiles);stream->writeLeaveSection();}stream->writeLeaveSection();
	stream->writeEnterSection("reference_masks");stream->writeUint32(footprintRefs.size(),"size");for(size_t i=0;i<footprintRefs.size();++i){stream->writeEnterSection(i);stream->writeUint16(footprintRefs[i],"footprint");stream->writeUint16(circulationRefs[i],"circulation");stream->writeLeaveSection();}stream->writeLeaveSection();
	stream->writeEnterSection("blocked");stream->writeUint32(blockedIntentSignatures.size(),"size");n=0;for(std::map<std::pair<int,int>,uint32_t>::const_iterator i=blockedIntentSignatures.begin();i!=blockedIntentSignatures.end();++i,++n){stream->writeEnterSection(n);stream->writeSint32(i->first.first,"type");stream->writeSint32(i->first.second,"purpose");stream->writeUint32(i->second,"signature");stream->writeLeaveSection();}stream->writeLeaveSection();
	stream->writeEnterSection("quarantines");stream->writeUint32(coordinateQuarantines.size(),"size");n=0;for(std::map<int,uint32_t>::const_iterator i=coordinateQuarantines.begin();i!=coordinateQuarantines.end();++i,++n){stream->writeEnterSection(n);stream->writeSint32(i->first,"coordinate");stream->writeUint32(i->second,"signature");stream->writeLeaveSection();}stream->writeLeaveSection();
	stream->writeEnterSection("actions");stream->writeUint32(actionMap.size(),"size");n=0;for(std::map<int,DevelopmentAction>::const_iterator i=actionMap.begin();i!=actionMap.end();++i,++n){stream->writeEnterSection(n);const DevelopmentAction& a=i->second;stream->writeSint32(a.id,"id");stream->writeSint32(a.type,"type");stream->writeSint32(a.purpose,"purpose");stream->writeSint32(a.state,"state");stream->writeSint32(a.templateId,"template_id");stream->writeSint32(a.campusId,"campus_id");stream->writeSint32(a.slotId,"slot_id");stream->writeSint32(a.buildingId,"building_id");stream->writeSint32(a.buildingType,"building_type");stream->writeSint32(a.fromLevel,"from_level");stream->writeSint32(a.targetLevel,"target_level");stream->writeSint32(a.centerX,"x");stream->writeSint32(a.centerY,"y");stream->writeSint32(a.workers,"workers");stream->writeUint8(a.fallbackWaterTier,"fallback");stream->writeUint8(a.requiresSwimmingBuilders,"requires_swimming_builders");stream->writeSint32(a.reservationId,"reservation_id");stream->writeSint32(a.issuedTick,"issued_tick");stream->writeUint32(a.worldSignature,"signature");stream->writeSint32(a.initialFootprint.left,"initial_left");stream->writeSint32(a.initialFootprint.top,"initial_top");stream->writeSint32(a.initialFootprint.width,"initial_width");stream->writeSint32(a.initialFootprint.height,"initial_height");stream->writeSint32(a.terminalFootprint.left,"terminal_left");stream->writeSint32(a.terminalFootprint.top,"terminal_top");stream->writeSint32(a.terminalFootprint.width,"terminal_width");stream->writeSint32(a.terminalFootprint.height,"terminal_height");writeIntVector(stream,"parcel",a.parcelTiles);writeIntVector(stream,"access",a.accessTiles);writeIntVector(stream,"artery",a.arteryTiles);stream->writeEnterSection("utility");writeUtility(stream,a.utility);stream->writeLeaveSection();stream->writeLeaveSection();}stream->writeLeaveSection();stream->writeLeaveSection();
}

bool Planner::load(GAGCore::InputStream* stream,int versionMinor)
{
    foodQueryValid=false;foodLedgerPrepared=false;activeFoodCandidate=nullptr;candidateFoodLedgers.clear();foodServiceBaseline.clear();
	auto readEnum = [stream](const char* name, int maximum) {
		const int value=stream->readSint32(name);
		if (value<0 || value>maximum) throw std::runtime_error("Invalid saved placement enum");
		return value;
	};
	campusList.clear();standaloneList.clear();reservationMap.clear();actionMap.clear();blockedIntentSignatures.clear();coordinateQuarantines.clear();refusedRelocations.clear();footprintRefs.clear();circulationRefs.clear();
	circulationReservedTileCount=0;
	routeCacheSignature=0;routeDistanceCache[0].clear();routeDistanceCache[1].clear();
	routeParentCache[0].clear();routeParentCache[1].clear();
	waterMaskCache.clear();waterDistanceCache.clear();
	footprintDistanceCache.clear();footprintDistanceCacheSignature=0;
	materialSourceCache.clear();
	for(int resource=0;resource<MaterialCount;++resource)
	{materialDistanceCache[resource].clear();materialDistanceCacheValid[resource]=false;}
	maximumFarmCapacityCache=1;maximumFoodOpportunityCache=1;
	scoringReservedGeneration.clear();scoringAffectedGeneration.clear();
	scoringGeneration=0;
	footprintReferenceRevision=1;
	stream->readEnterSection("V3PlacementPlanner");nextCampusId=stream->readSint32("next_campus_id");nextReservationId=stream->readSint32("next_reservation_id");nextActionId=stream->readSint32("next_action_id");uint32_t size;
	stream->readEnterSection("campuses");size=stream->readCount("size");for(uint32_t i=0;i<size;++i){stream->readEnterSection(i);Campus c;c.id=stream->readSint32("id");c.templateId=static_cast<TemplateId>(readEnum("template_id", versionMinor>=FILE_FORMAT_VERSION_BUILDING_CATALOG ? 100000 : TowerDefended));c.originX=stream->readSint32("origin_x");c.originY=stream->readSint32("origin_y");c.fallbackWaterTier=stream->readUint8("fallback");uint32_t slots=stream->readCount("slot_size");const auto* definition=findTemplate(c.templateId);if(!definition || slots!=definition->slots.size()) throw std::runtime_error("Invalid saved campus slots");c.slots.assign(slots,CampusSlotState());for(uint32_t s=0;s<slots;++s){stream->readEnterSection(s);c.slots[s].buildingId=stream->readSint32("building_id");c.slots[s].actionId=stream->readSint32("action_id");c.slots[s].currentLevel=stream->readSint32("level");if(c.slots[s].currentLevel<0||c.slots[s].currentLevel>255)throw std::runtime_error("Invalid saved campus level");c.slots[s].unusable=stream->readUint8("unusable");stream->readLeaveSection();}campusList.push_back(c);stream->readLeaveSection();}stream->readLeaveSection();
	stream->readEnterSection("standalone");size=stream->readCount("size");for(uint32_t i=0;i<size;++i){stream->readEnterSection(i);StandaloneContract c;c.buildingId=stream->readSint32("building_id");c.buildingType=stream->readSint32("building_type");c.centerX=stream->readSint32("x");c.centerY=stream->readSint32("y");c.maximumLevel=stream->readSint32("maximum_level");c.reservationId=stream->readSint32("reservation_id");c.preexisting=stream->readUint8("preexisting");standaloneList.push_back(c);stream->readLeaveSection();}stream->readLeaveSection();
	stream->readEnterSection("reservations");size=stream->readCount("size");for(uint32_t i=0;i<size;++i){stream->readEnterSection(i);Reservation r;r.id=stream->readSint32("id");r.campusId=stream->readSint32("campus_id");r.buildingId=stream->readSint32("building_id");r.actionId=stream->readSint32("action_id");r.permanent=stream->readUint8("permanent");readIntVector(stream,"footprint",r.footprintTiles);readIntVector(stream,"circulation",r.circulationTiles);reservationMap[r.id]=r;stream->readLeaveSection();}stream->readLeaveSection();
	stream->readEnterSection("reference_masks");size=stream->readCount("size");footprintRefs.resize(size);circulationRefs.resize(size);for(uint32_t i=0;i<size;++i){stream->readEnterSection(i);footprintRefs[i]=stream->readUint16("footprint");circulationRefs[i]=stream->readUint16("circulation");if(circulationRefs[i])++circulationReservedTileCount;stream->readLeaveSection();}stream->readLeaveSection();
	stream->readEnterSection("blocked");size=stream->readCount("size");for(uint32_t i=0;i<size;++i){stream->readEnterSection(i);int type=stream->readSint32("type");int purpose=stream->readSint32("purpose");blockedIntentSignatures[std::make_pair(type,purpose)]=stream->readUint32("signature");stream->readLeaveSection();}stream->readLeaveSection();
	stream->readEnterSection("quarantines");size=stream->readCount("size");for(uint32_t i=0;i<size;++i){stream->readEnterSection(i);int coordinate=stream->readSint32("coordinate");coordinateQuarantines[coordinate]=stream->readUint32("signature");stream->readLeaveSection();}stream->readLeaveSection();
	stream->readEnterSection("actions");size=stream->readCount("size");for(uint32_t i=0;i<size;++i){stream->readEnterSection(i);DevelopmentAction a;a.id=stream->readSint32("id");a.type=static_cast<DevelopmentActionType>(readEnum("type", RepairBuilding));a.purpose=static_cast<DevelopmentPurpose>(readEnum("purpose", versionMinor>=FILE_FORMAT_VERSION_MAXIMA_FORWARD_SUPPORT ? ForwardSupport : Fortification));a.state=static_cast<ActionLifecycleState>(readEnum("state", EngineRejected));a.templateId=static_cast<TemplateId>(readEnum("template_id", versionMinor>=FILE_FORMAT_VERSION_BUILDING_CATALOG ? 100000 : TowerDefended));a.campusId=stream->readSint32("campus_id");a.slotId=stream->readSint32("slot_id");a.buildingId=stream->readSint32("building_id");a.buildingType=stream->readSint32("building_type");a.fromLevel=stream->readSint32("from_level");a.targetLevel=stream->readSint32("target_level");a.centerX=stream->readSint32("x");a.centerY=stream->readSint32("y");a.workers=stream->readSint32("workers");a.fallbackWaterTier=stream->readUint8("fallback");a.requiresSwimmingBuilders=stream->readUint8("requires_swimming_builders");a.reservationId=stream->readSint32("reservation_id");a.issuedTick=stream->readSint32("issued_tick");a.worldSignature=stream->readUint32("signature");a.initialFootprint.left=stream->readSint32("initial_left");a.initialFootprint.top=stream->readSint32("initial_top");a.initialFootprint.width=stream->readSint32("initial_width");a.initialFootprint.height=stream->readSint32("initial_height");a.terminalFootprint.left=stream->readSint32("terminal_left");a.terminalFootprint.top=stream->readSint32("terminal_top");a.terminalFootprint.width=stream->readSint32("terminal_width");a.terminalFootprint.height=stream->readSint32("terminal_height");readIntVector(stream,"parcel",a.parcelTiles);readIntVector(stream,"access",a.accessTiles);readIntVector(stream,"artery",a.arteryTiles);stream->readEnterSection("utility");readUtility(stream,a.utility);stream->readLeaveSection();actionMap[a.id]=a;stream->readLeaveSection();}stream->readLeaveSection();stream->readLeaveSection();
	auto validTiles = [this](const std::vector<int>& tiles) {
		for (int tile : tiles) if (tile<0 || size_t(tile)>=footprintRefs.size()) return false;
		return true;
	};
	for (const auto& [id, reservation] : reservationMap)
		if (!validTiles(reservation.footprintTiles) || !validTiles(reservation.circulationTiles))
			throw std::runtime_error("Invalid saved reservation tile");
	for (const auto& [id, action] : actionMap)
	{
		if (!validTiles(action.parcelTiles) || !validTiles(action.accessTiles) || !validTiles(action.arteryTiles))
			throw std::runtime_error("Invalid saved action tile");
		if (action.type==BuildCampusMember)
		{
			const auto* definition=findTemplate(action.templateId);
			if (!definition || action.slotId<0 || size_t(action.slotId)>=definition->slots.size())
				throw std::runtime_error("Invalid saved action slot");
		}
	}
	return true;
}

const char* lifecycleName(ActionLifecycleState state)
{
	switch(state){case QueuedIntent:return "QueuedIntent";case ParcelReserved:return "ParcelReserved";case CreateIssued:return "CreateIssued";case SiteObserved:return "SiteObserved";case Completed:return "Completed";case InvalidatedBeforeIssue:return "InvalidatedBeforeIssue";case CreateTimedOut:return "CreateTimedOut";case DestroyedDuringConstruction:return "DestroyedDuringConstruction";case UpgradeBlocked:return "UpgradeBlocked";case RequiredSourceMissing:return "RequiredSourceMissing";case EngineRejected:return "EngineRejected";}return "Unknown";
}
const char* rejectionName(RejectionReason reason)
{
	static const char* names[RejectionReasonCount]={"undiscovered","terrain",
		"building","permanent_resource","clearable_resource","reservation",
		"circulation","water_tier","access","island_builders","quarantine",
		"upgrade_contract","required_source","colony_distance","colony_corn",
		"colony_threat","negative_utility","authorization","food_capacity"};
	return reason>=0&&reason<RejectionReasonCount?names[reason]:"unknown";
}

}
