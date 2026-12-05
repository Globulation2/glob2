// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <list>
#include <math.h>
#include <sstream>
#include <Stream.h>
#include <stdlib.h>

#include "Building.h"
#include "BuildingType.h"
#include "EngineTiming.h"
#include "FileFormatVersions.h"
#include "Version.h"
#include <BinaryStream.h>
#include <limits>
#include <stdexcept>
#include <algorithm>
#include "GameHeader.h"
#include "AreaEffects.h"
#include "sim/SimServices.h"
#include "Map.h"
#include "gradient/MapRouting.h"
#include "Team.h"
#include "Unit.h"
#include "Utilities.h"
#include "EntityRandomIO.h"
#include "Bullet.h"
#include "BuildingGradientSearch.h"
#include "SharedBuildingGradient.h"

Building::Building(GAGCore::InputStream *stream, BuildingsTypes *types, Team *owner, Sint32 versionMinor)
{
	for (int i=0; i<BUILDING_GRADIENT_COUNT; ++i) globalGradient[i]=NULL;
	freeGradients();
	load(stream, types, owner, versionMinor);
}

void Building::setOwner(Team *team)
{
	owner = team;
	ownerReservedTeamMaterials = team ? team->reservedTeamMaterials : nullptr;
}

Building::Building(int x, int y, Uint16 gid, Sint32 typeNum, Team *team, BuildingsTypes *types, Sint32 unitWorking, Sint32 unitWorkingFuture)
{
	// identity
	this->gid=gid;
	setOwner(team);
	scriptIdentity=owner->ctx.services->allocateScriptIdentity(true,gid);
	entityRandom.initialize(owner->ctx.gameHeader->getRandomSeed(), EntityRandom::Kind::Building, gid, scriptIdentity);

	// type
	bindType(typeNum,types);
	owner->prestige+=type->prestige;

	// construction state
	buildingState=ALIVE;
	// We can only push on map level 0 building-sites !
	// If you want to add higher level building-sites, you have to change the "constructionResultState" to UPGRADE,
	// and set the "buildingState" correctly.
	if (type->isBuildingSite)
		constructionResultState=NEW_BUILDING;
	else
		constructionResultState=NO_CONSTRUCTION;


	if (type->isBuildingSite)
	{
		constructionBudget = type->semantics.constructionCost;
		siteCompletionPending = constructionBudget == BuildingMaterialCost{};
	}

	// units
	shortTypeNum = type->shortTypeNum;
	maxUnitInside = type->maxUnitInside;
	maxUnitWorking = unitWorking;
	maxUnitWorkingPreferred = maxUnitWorking;
	maxUnitWorkingFuture = unitWorkingFuture;
	maxUnitWorkingPrevious = 0;
	desiredMaxUnitWorking = maxUnitWorking;
	subscriptionWorkingTimer = 0;
	priority = 0;
	oldPriority = 0;

	// position
	posX=x;
	posY=y;

	underAttackTimer=0;
	canNotConvertUnitTimer=0;

	// flag useful :
	unitStayRange=type->defaultUnitStayRange;
	clearingMaterialMask=AllMaterials;
	// Clearance is gated by each deposit's clearable property, not its material.
	minLevelToFlag=0;
	minWorkerLevelToFlag=0;
	explorersRequireBombing=false;

	// building specific :
	for(int i=0; i<MaterialSlotCount; i++)
	{
		localMaterials[i]=0;
		wishedMaterials[i]=0;
	}
	updateMaterialsPointer();

	// quality parameters
	hp=getEffectiveInitHp(); // (Uint16)

	// preferred parameters

	configureProductionState();
	resetProduction();
	totalRatio = 0;
	for (unsigned i = 0; i < productionTypeCount(); ++i)
	{
		setProductionRatio(i, type->semantics.production.initialRatios[i]);
		totalRatio += productionRatio(i);
		productionUsed(i) = 0;
	}

	receiveMaterialMask=0;
	sendMaterialMask=0;

	shootingStep=0;
	shootingCooldown=SHOOTING_COOLDOWN_MAX;
	bullets=0;

	seenByMask=0;


	inCanFeedUnit=LS_UNKNOWN;
	inCanHealUnit=LS_UNKNOWN;
	callListState=0;

	for (int i=0; i<NB_ABILITY; i++)
		inUpgrade[i]=LS_UNKNOWN;

	for (int i=0; i<BUILDING_GRADIENT_COUNT; ++i) globalGradient[i]=NULL;
	freeGradients();

	verbose=false;

	lastShootStep = LAST_SHOOT_STEP_NEVER;
	lastShootSpeedX = 0;
	lastShootSpeedY = 0;

	for(int i=0; i<UnitCantWorkReasonSize; ++i)
	{
		unitsFailingRequirements[i]=0;
	}
	unitsHarvesting.clear();
}

Building::~Building()
{
	assert(!populationMembership && !populationPrevious && !populationNext);
    owner->ctx.services->forgetTurret(BuildingRef{gid, scriptIdentity});
	owner->ctx.areaEffects->changed(gid);
	freeGradients();
}

BuildingRoute Building::resolveRoute(BuildingRoute route) const
{
	if (route != BuildingRoute::Automatic) return route;
	if (!type->semantics.occupiesGround)
	{
		if (runtime->attractsRole(0)) return BuildingRoute::Clearing;
		if (runtime->attractsRole(2)) return BuildingRoute::Combat;
	}
	return BuildingRoute::Footprint;
}

void Building::dirtyGradients()
{
	for (int i=0; i<BUILDING_GRADIENT_COUNT; i++)
		dirtyGradient[i] = true;
	lockedMask=0;
}

// With scheduled building gradients, an edit elsewhere (a team-wide reset or a
// forbidden-area paint) leaves this building's goals in place: its walking
// fields keep serving, stale. A flag route then requests a scheduled refresh
// at its next use (the dirty throttle counts as spent); the building's own
// route ignores the edit until it comes due by age (requestBuildingField).
// Only a field without a usable old value (none, or locked) is dropped and
// rebuilt cold. The building's own changes (moves, types, ranges) still drop
// everything.
bool Building::keepsStaleGradients(GradientDrop cause) const
{
	return (cause == GradientDrop::Area || cause == GradientDrop::Team) && owner->map->routing().buildingGradientPipelineActive();
}

void Building::resetPathfindGradients(GradientDrop cause)
{
	const bool keep = keepsStaleGradients(cause);
	const Uint32 now = owner->ctx.tick();
	const Uint32 due = now >= GRADIENT_DIRTY_REBUILD_TICKS ? now - GRADIENT_DIRTY_REBUILD_TICKS : 0;
	std::bitset<BUILDING_GRADIENT_COUNT> kept;
	for (int i=0; i<BUILDING_GRADIENT_COUNT; i++)
		kept[i] = keep && ((!globalGradient[i] && refreshRequested.test(i)) ||
            (globalGradient[i] && !isLocked(routeAccess(i % MOVEMENT_CLASS_COUNT, BuildingRoute(i / MOVEMENT_CLASS_COUNT)))));
	dirtyGradients();
	for (int i=0; i<BUILDING_GRADIENT_COUNT; i++)
	{
		if (kept[i])
		{
			if (globalGradient[i]) supersedeGradient(i); // Preserve cold tickets through soft edits.
			lastGlobalGradientUpdateStepCounter[i] = std::min(lastGlobalGradientUpdateStepCounter[i], due);
			continue;
		}
		auto guard = SharedBuildingGradient::lock(sharedGradient[i]);
		dropGradientSlot(i, cause);
        owner->map->routing().recordFieldCost(globalGradient[i],-1);
		retireSharedGradient(i);
		recycleBuildingGradientSearch(std::move(globalGradientSearch[i]));
		owner->map->routing().recycleBuildingGradientBuffer(globalGradient[i]);
		globalGradient[i] = NULL;
		gradientGeneration[i] = 0;
	}
}

void Building::freeIdleGradients()
{
	// Units keep a gradient alive by reading it; 500 ticks after the last one, it goes.
	constexpr Uint32 IDLE_TICKS = 500;
	Uint32 now = owner->ctx.tick();
	for (int c=0; c<BUILDING_GRADIENT_COUNT; c++)
	{
		if (globalGradient[c] && globalGradientUsedStep[c]+IDLE_TICKS<now)
		{
			auto guard = SharedBuildingGradient::lock(sharedGradient[c]);
			dropGradientSlot(c, GradientDrop::Idle);
            owner->map->routing().recordFieldCost(globalGradient[c],-1);
			retireSharedGradient(c);
			recycleBuildingGradientSearch(std::move(globalGradientSearch[c]));
			owner->map->routing().recycleBuildingGradientBuffer(globalGradient[c]);
			globalGradient[c] = NULL;
		}
	}
}

void Building::freeGradients()
{
	// Construction, reload and teardown may have no usable owner/map, or the
	// map may have changed size. Only live invalidations recycle storage.
	dirtyGradients();
	for (int i=0; i<BUILDING_GRADIENT_COUNT; i++)
	{
		dropGradientSlot(i, GradientDrop::New);
        if(globalGradient[i] && owner && owner->game)owner->map->routing().recordFieldCost(globalGradient[i],-1);
		retireSharedGradient(i);
		globalGradientSearch[i].reset();
		delete[] globalGradient[i];
		globalGradient[i] = NULL;
		gradientGeneration[i] = 0;
	}
	for (int i=0; i<BUILDING_GRADIENT_COUNT; i++)
	{
		lastGlobalGradientUpdateStepCounter[i] = 0;
		globalGradientUsedStep[i] = 0;
	}
	for (int i=0; i<SWIM_VARIANT_COUNT; i++)
		anyResourceToClear[i] = 0;
}

void Building::load(GAGCore::InputStream *stream, BuildingsTypes *types, Team *owner, Sint32 versionMinor)
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	stream->readEnterSection("Building");

	// Validate raw file values before enum casts or table indexing: simulation
	// code assumes named states and identities belonging to the owning team.
	const Uint32 savedState = stream->readUint32("buildingState");
	const Uint32 savedResult = stream->readUint32("constructionResultState");
	if (savedState > WAITING_FOR_CONSTRUCTION_ROOM || savedResult > REPAIR)
		throw std::runtime_error("Invalid building construction state");
	buildingState = static_cast<BuildingState>(savedState);
	constructionResultState = static_cast<ConstructionResultState>(savedResult);

	// identity
	gid = stream->readUint16("gid");
	if (gid >= MAX_COUNT * Team::MAX_COUNT || GIDtoTeam(gid) != owner->teamNumber)
		throw std::runtime_error("Invalid building identity");
	scriptIdentity = versionMinor >= FILE_FORMAT_VERSION_JAVASCRIPT ? stream->readUint32("scriptIdentity") : owner->ctx.services->allocateScriptIdentity(true,gid);
	setOwner(owner);
	if (versionMinor >= FILE_FORMAT_VERSION_ENTITY_RANDOM)
		loadEntityRandom(stream, entityRandom);
	else
		entityRandom.initialize(owner->ctx.gameHeader->getRandomSeed(), EntityRandom::Kind::Building, gid, scriptIdentity);

	// position
	posX = stream->readSint32("posX");
	posY = stream->readSint32("posY");
	if (!Map::validSavedTileCoordinate(posX) || !Map::validSavedTileCoordinate(posY))
		throw std::runtime_error("Invalid saved entity position");

	if(versionMinor>=FILE_FORMAT_VERSION_UNDER_ATTACK_TIMER)
		underAttackTimer = stream->readUint8("underAttackTimer");
	else
		underAttackTimer = 0;
	if(versionMinor>=FILE_FORMAT_VERSION_CANNOT_CONVERT_TIMER)
		canNotConvertUnitTimer = stream->readUint8("canNotConvertUnitTimer");
	else
		canNotConvertUnitTimer = CANNOT_CONVERT_TIMER_INIT;

	// priority
	if(versionMinor>=FILE_FORMAT_VERSION_BUILDING_PRIORITY_FIELD)
	{
		priority = stream->readSint32("priority");
		if (priority < -1 || priority > 1) throw std::runtime_error("Invalid building priority");
		// Legacy "priorityLocal" slot — was a per-viewer GUI shadow that now
		// lives in BuildingGuiState. Read and discard to keep the on-disk
		// format byte-equivalent for replay-baseline determinism.
		(void)stream->readSint32("priorityLocal");
		oldPriority = priority;
	}
	else
	{
		priority = 0;
		oldPriority = 0;
	}

	// Flag specific
	const Uint32 savedStayRange = stream->readUint32("unitStayRange");
	if (savedStayRange > 32767) throw std::runtime_error("Invalid flag range");
	unitStayRange = Uint16(savedStayRange);

	clearingMaterialMask=0;
	const unsigned clearingSlots=versionMinor>=FILE_FORMAT_VERSION_RUNTIME_RESOURCES ? MaterialCount : BASIC_COUNT;
	for (unsigned i=0; i<clearingSlots; i++)
	{
		std::ostringstream oss;
		oss << "clearingRessources[" << i << "]";
		const auto enabled = stream->readSint32(oss.str().c_str());
        if (enabled != 0 && enabled != 1) throw std::runtime_error("Invalid clearing material switch");
        setClearsMaterial(i,enabled != 0);
	}


	const Sint32 savedMinLevelToFlag = stream->readSint32("minLevelToFlag");
	if (savedMinLevelToFlag < 0 || savedMinLevelToFlag >= NB_UNIT_LEVELS) throw std::runtime_error("Invalid flag level");
	minLevelToFlag = Uint8(savedMinLevelToFlag);

	// Preserve raw credits for pre-catalog repairs: those values were not stock.
	std::array<Sint32,MaterialSlotCount> savedPrivateStock{};
	privateStockClampedOnLoad = false;
	// Building Specific
	for (int i=0; i<MaterialSlotCount; i++)
	{
		std::ostringstream oss;
		oss << "localRessource[" << i << "]";
		savedPrivateStock[i] = stream->readSint32(oss.str().c_str());
	}

	// quality parameters
	hp = stream->readSint32("hp");

	// preferred parameters
	productionTimeout = stream->readSint32("productionTimeout");
	totalRatio = stream->readSint32("totalRatio");
	for (int i=0; i<NB_UNIT_TYPE; i++)
	{
		{
			std::ostringstream oss;
			oss << "ratio[" << i << "]";
			const Sint32 savedRatio = stream->readSint32(oss.str().c_str());
			if (savedRatio < 0 || savedRatio > 32767) throw std::runtime_error("Invalid swarm ratio");
			setProductionRatio(i, savedRatio);
		}
		{
			std::ostringstream oss;
			oss << "percentUsed[" << i << "]";
			percentUsed[i] = stream->readSint32(oss.str().c_str());
			if (percentUsed[i] < 0 || percentUsed[i] > 32767) throw std::runtime_error("Invalid swarm production state");
		}
	}

	receiveMaterialMask = stream->readUint32("receiveRessourceMask");
	sendMaterialMask = stream->readUint32("sendRessourceMask");

	shootingStep = stream->readUint32("shootingStep");
	shootingCooldown = stream->readSint32("shootingCooldown");
	bullets = stream->readSint32("bullets");

	// type
	const Sint32 savedTypeNum = stream->readSint32("typeNum");
	if (savedTypeNum < 0 || static_cast<size_t>(savedTypeNum) >= types->size())
		throw std::runtime_error("Invalid building type");
	bindType(savedTypeNum,types);
    if (versionMinor>=FILE_FORMAT_VERSION_TURRET_TARGETING && versionMinor<FILE_FORMAT_VERSION_LEAN_TURRET_TARGETING) stream->readUint32("targetingEpoch");
	configureProductionState();
	assert(type);
	// Types without an adjustable range still carry the historical 15-bit field.
	if (type->maxUnitStayRange > 0 && unitStayRange > type->maxUnitStayRange)
		throw std::runtime_error("Invalid flag range");
	updateMaterialsPointer();

	// reload data from type
	shortTypeNum = type->shortTypeNum;
	maxUnitInside = type->maxUnitInside;
	maxUnitWorking = type->maxUnitWorking;

	// init data not loaded
	maxUnitWorkingPreferred = 1;
	maxUnitWorkingFuture = 1;
	desiredMaxUnitWorking = maxUnitWorking;
	subscriptionWorkingTimer = 0;

	owner->prestige += type->prestige;

	minWorkerLevelToFlag = 0;
	explorersRequireBombing = runtime->attractsRole(1) && minLevelToFlag != 0;
	siteCompletionPending = false;
	productionUnit = -1;
	if (versionMinor >= FILE_FORMAT_VERSION_BUILDING_CATALOG)
	{
		const Sint32 savedMinWorkerLevelToFlag = stream->readSint32("minWorkerLevelToFlag");
		if (savedMinWorkerLevelToFlag < 0 || savedMinWorkerLevelToFlag >= NB_UNIT_LEVELS) throw std::runtime_error("Invalid worker flag qualification");
		minWorkerLevelToFlag = Uint8(savedMinWorkerLevelToFlag);
		explorersRequireBombing = stream->readUint8("explorersRequireBombing") != 0;
		siteCompletionPending = stream->readUint8("siteCompletionPending") != 0;
		for (int unit=0; unit<NB_UNIT_TYPE; ++unit) {
			const Sint32 savedOriginRatio=stream->readSint32(("constructionOriginRatio["+std::to_string(unit)+"]").c_str());
			if (savedOriginRatio<0 || savedOriginRatio>32767) throw std::runtime_error("Invalid saved construction production preference");
			setOriginProductionRatio(unit, savedOriginRatio);
		}
		const Sint32 savedOriginType = stream->readSint32("constructionOriginTypeNum");
		if (savedOriginType < -1 || savedOriginType >= int(types->size())) throw std::runtime_error("Invalid saved construction origin");
		constructionOriginTypeNum = Sint16(savedOriginType);
		const bool pending = buildingState==WAITING_FOR_CONSTRUCTION || buildingState==WAITING_FOR_CONSTRUCTION_ROOM;
		bool validOrigin=false;
		if (constructionResultState==NO_CONSTRUCTION)
			validOrigin=!type->isBuildingSite && !pending && constructionOriginTypeNum==-1;
		else if (constructionResultState==NEW_BUILDING)
			validOrigin=type->isBuildingSite && !pending && constructionOriginTypeNum==-1;
		else if (constructionOriginTypeNum>=0)
		{
			const BuildingType* origin=types->get(constructionOriginTypeNum);
			const int site=constructionResultState==REPAIR ? origin->prevLevel : origin->nextLevel;
			validOrigin=!origin->isBuildingSite && site>=0 && types->get(site)->isBuildingSite
				&& (constructionResultState!=REPAIR || origin->semantics.repairable)
				&& (type->isBuildingSite ? !pending && site==typeNum
					: (pending || buildingState==DEAD) && constructionOriginTypeNum==typeNum);
		}
		if (!validOrigin) throw std::runtime_error("Saved construction origin does not match its job and stage");
		repairInitialDeficit = stream->readSint32("repairInitialDeficit");
		repairHealthGranted = stream->readSint32("repairHealthGranted");
		if (repairInitialDeficit<0 || repairInitialDeficit>getEffectiveMaxHp() || repairHealthGranted<0 || repairHealthGranted>repairInitialDeficit)
			throw std::runtime_error("Invalid saved repair progress");
		for (int r=0; r<MaterialSlotCount; ++r)
		{
			constructionBudget[r] = stream->readSint32(("constructionBudget["+std::to_string(r)+"]").c_str());
			constructionReserved[r] = stream->readSint32(("constructionReserved["+std::to_string(r)+"]").c_str());
			if (constructionBudget[r]<0 || constructionBudget[r]>1000000 || constructionReserved[r]<0 || constructionReserved[r]>constructionBudget[r])
				throw std::runtime_error("Invalid saved construction budget");
		}
		productionUnit = stream->readSint32("productionUnit");
		if (productionUnit < -1 || (productionUnit >= 0 && unsigned(productionUnit) >= productionTypeCount()))
			throw std::runtime_error("Invalid saved production recipe");
	}
	if (versionMinor < FILE_FORMAT_VERSION_BUILDING_CATALOG && constructionResultState != NO_CONSTRUCTION)
	{
		std::copy_n(ratio,NB_UNIT_TYPE,constructionOriginRatios.begin());
		constructionOriginTypeNum = type->isBuildingSite ? (constructionResultState == UPGRADE ? type->prevLevel : constructionResultState == REPAIR ? type->nextLevel : -1) : typeNum;
		if (type->isBuildingSite)
		{
			constructionBudget = type->semantics.constructionCost;
			if (constructionResultState == REPAIR) repairInitialDeficit=std::max(0,getEffectiveMaxHp()-hp);
			for (int r=0; r<MaterialSlotCount; ++r)
				if (constructionResultState == REPAIR)
				{
					constructionBudget[r] = Sint32(std::max<Sint64>(0,Sint64(constructionBudget[r])-std::max(0,savedPrivateStock[r])));
					savedPrivateStock[r] = 0; // Old repair credits were never real inventory.
				}
				else constructionReserved[r] = std::min(constructionBudget[r], std::max(0,savedPrivateStock[r]));
		}
	}
    // Retain the signed 32-bit stream encoding; select bounded storage only
    // after historical credit migration. Demand and job budgets remain wide.
    for(int r=0;r<MaterialSlotCount;++r) {
        privateStockClampedOnLoad |= savedPrivateStock[r]<0 || savedPrivateStock[r]>PrivateBuildingStockLimit;
        setPrivateMaterial(r,savedPrivateStock[r]);
    }
	seenByMask = stream->readUint32("seenByMask");
	areaFunded=false; areaFundingType=-1; areaFundingTeam=-1; areaFundingTick=0;
	if (versionMinor>=FILE_FORMAT_VERSION_AREA_EFFECTS) {
		const auto funded=stream->readUint8("areaFunded");
		const Sint32 savedFundingType=stream->readSint32("areaFundingType");
		areaFundingTick=stream->readUint32("areaFundingTick");
		const auto fundingTeam=stream->readSint32("areaFundingTeam");
		if (funded>1 || savedFundingType < -1 || savedFundingType>=Sint32(types->size()) ||
			(funded && savedFundingType<0) || fundingTeam < -1 || fundingTeam>=Team::MAX_COUNT ||
			(savedFundingType>=0 && ((areaFundingTick&15) || fundingTeam<0)))
			throw std::runtime_error("Invalid area effect funding state");
		areaFundingType=Sint16(savedFundingType);
		areaFunded=funded;
		areaFundingTeam=Sint8(fundingTeam);
	}

    if (versionMinor>=FILE_FORMAT_VERSION_UNIT_CATALOG) {
        const unsigned count=stream->readUint32("additionalProductionTypes");
        if (count!=extraProductionRatios.size()) throw std::runtime_error("Building production state does not match unit catalog");
        for (unsigned i=0;i<count;++i) {
            stream->readEnterSection(i);
            extraProductionRatios[i]=stream->readSint32("ratio"); extraProductionUsed[i]=stream->readSint32("used");
            extraConstructionOriginRatios[i]=stream->readSint32("originRatio");
            if (extraProductionRatios[i]<0 || extraProductionRatios[i]>32767 || extraProductionUsed[i]<0 || extraProductionUsed[i]>32767 || extraConstructionOriginRatios[i]<0 || extraConstructionOriginRatios[i]>32767) throw std::runtime_error("Invalid additional production preference");
            stream->readLeaveSection();
        }
    }

	inCanFeedUnit=LS_UNKNOWN;
	inCanHealUnit=LS_UNKNOWN;
	callListState = 0;

	for (int i=0; i<NB_ABILITY; i++)
		inUpgrade[i] = LS_UNKNOWN;

	freeGradients();

	verbose = false;
	stream->readLeaveSection();

	lastShootStep = LAST_SHOOT_STEP_NEVER;
	lastShootSpeedX = 0;
	lastShootSpeedY = 0;


	for(int i=0; i<UnitCantWorkReasonSize; ++i)
	{
		unitsFailingRequirements[i]=0;
	}
}

void Building::save(GAGCore::OutputStream *stream)
{
	stream->writeEnterSection("Building");

	// construction state
	stream->writeUint32((Uint32)buildingState, "buildingState");
	stream->writeUint32((Uint32)constructionResultState, "constructionResultState");

	// identity
	stream->writeUint16(gid, "gid");
	stream->writeUint32(scriptIdentity, "scriptIdentity");
	saveEntityRandom(stream, entityRandom);
	// we drop team

	// position
	stream->writeSint32(posX, "posX");
	stream->writeSint32(posY, "posY");

	stream->writeUint8(underAttackTimer, "underAttackTimer");
	stream->writeUint8(canNotConvertUnitTimer, "canNotConvertUnitTimer");

	// priority
	stream->writeSint32(priority, "priority");
	// Legacy "priorityLocal" slot, preserved for save-format compatibility.
	// The per-viewer GUI shadow lives in BuildingGuiState now; the slot is
	// filled with `priority` so on-disk bytes are unchanged during headless
	// determinism baselines (no GUI is ever attached, so the old value would
	// always have equalled `priority` anyway).
	stream->writeSint32(priority, "priorityLocal");

	// Flag specific
	stream->writeUint32(unitStayRange, "unitStayRange");
	for(int i=0; i<MaterialCount; i++)
	{
		std::ostringstream oss;
		oss << "clearingRessources[" << i << "]";
		stream->writeSint32(clearsMaterial(i), oss.str().c_str());
	}
	stream->writeSint32(minLevelToFlag, "minLevelToFlag");

	// Building Specific
	for (int i=0; i<MaterialSlotCount; i++)
	{
		std::ostringstream oss;
		oss << "localRessource[" << i << "]";
		stream->writeSint32(localMaterials[i], oss.str().c_str());
	}

	// quality parameters
	stream->writeSint32(hp, "hp");

	// preferred parameters
	stream->writeSint32(productionTimeout, "productionTimeout");
	stream->writeSint32(totalRatio, "totalRatio");
	for (int i=0; i<NB_UNIT_TYPE; i++)
	{
		{
			std::ostringstream oss;
			oss << "ratio[" << i << "]";
			stream->writeSint32(ratio[i], oss.str().c_str());
		}
		{
			std::ostringstream oss;
			oss << "percentUsed[" << i << "]";
			stream->writeSint32(percentUsed[i], oss.str().c_str());
		}
	}

	stream->writeUint32(receiveMaterialMask, "receiveRessourceMask");
	stream->writeUint32(sendMaterialMask, "sendRessourceMask");

	stream->writeUint32(shootingStep, "shootingStep");
	stream->writeSint32(shootingCooldown, "shootingCooldown");
	stream->writeSint32(bullets, "bullets");

	// type
	stream->writeUint32(typeNum, "typeNum");
	// we drop type

	stream->writeSint32(minWorkerLevelToFlag, "minWorkerLevelToFlag");
	stream->writeUint8(explorersRequireBombing, "explorersRequireBombing");
	stream->writeUint8(siteCompletionPending, "siteCompletionPending");
	for (int unit=0; unit<NB_UNIT_TYPE; ++unit)
		stream->writeSint32(constructionOriginRatios[unit],("constructionOriginRatio["+std::to_string(unit)+"]").c_str());
	stream->writeSint32(constructionOriginTypeNum, "constructionOriginTypeNum");
	stream->writeSint32(repairInitialDeficit, "repairInitialDeficit");
	stream->writeSint32(repairHealthGranted, "repairHealthGranted");
	for (int r=0; r<MaterialSlotCount; ++r)
	{
		stream->writeSint32(constructionBudget[r], ("constructionBudget["+std::to_string(r)+"]").c_str());
		stream->writeSint32(constructionReserved[r], ("constructionReserved["+std::to_string(r)+"]").c_str());
	}
	stream->writeSint32(productionUnit, "productionUnit");
	stream->writeUint32(seenByMask, "seenByMask");
	stream->writeUint8(areaFunded, "areaFunded");
	stream->writeSint32(areaFundingType, "areaFundingType");
	stream->writeUint32(areaFundingTick, "areaFundingTick");
	stream->writeSint32(areaFundingTeam, "areaFundingTeam");
    stream->writeUint32(extraProductionRatios.size(),"additionalProductionTypes");
    for (unsigned i=0;i<extraProductionRatios.size();++i) {
        stream->writeEnterSection(i);
        stream->writeSint32(extraProductionRatios[i],"ratio"); stream->writeSint32(extraProductionUsed[i],"used");
        stream->writeSint32(extraConstructionOriginRatios[i],"originRatio"); stream->writeLeaveSection();
    }


	stream->writeLeaveSection();
}

void Building::loadCrossRef(GAGCore::InputStream *stream, BuildingsTypes *types, Team *owner, Sint32 versionMinor)
{
	GAGCore::BinaryInputStream::CheckedReads checked(stream);
	stream->readEnterSection("Building");

	// units
	const Sint32 savedMaxUnitInside = stream->readSint32("maxUnitInside");
	if (savedMaxUnitInside < 0 || savedMaxUnitInside >= MAX_UNIT_INSIDE_LIMIT)
		throw std::runtime_error("Invalid building capacity");
	maxUnitInside = Uint16(savedMaxUnitInside);

	unsigned nbWorking = stream->readUint32("nbWorking");
	if (nbWorking > Unit::MAX_COUNT) throw std::runtime_error("Invalid building unit list size");
	unitsWorking.clear();
	for (unsigned i=0; i<nbWorking; i++)
	{
		std::ostringstream oss;
		oss << "unitsWorking[" << i << "]";
		const Uint16 unitGid = stream->readUint16(oss.str().c_str());
		if (unitGid >= Unit::MAX_COUNT * Team::MAX_COUNT || Unit::GIDtoTeam(unitGid) != owner->teamNumber || !owner->myUnits[Unit::GIDtoID(unitGid)])
			throw std::runtime_error("Invalid building unit reference");
		Unit *unit = owner->myUnits[Unit::GIDtoID(unitGid)];
		if (versionMinor >= FILE_FORMAT_VERSION_SIMULATION_CONTINUATION) unitsWorking.push_back(unit);
		else unitsWorking.push_front(unit);
	}

	subscriptionWorkingTimer = stream->readSint32("subscriptionWorkingTimer");
	if (subscriptionWorkingTimer < 0 || subscriptionWorkingTimer == std::numeric_limits<Sint32>::max())
		throw std::runtime_error("Invalid saved recruitment timer");
	const auto readStaffing = [&](const char* field) {
		const auto value = stream->readSint32(field);
		if (value < 0 || value > Unit::MAX_COUNT)
			throw std::runtime_error("Invalid saved staffing count");
		return value;
	};
	maxUnitWorking = readStaffing("maxUnitWorking");
	maxUnitWorkingPreferred = readStaffing("maxUnitWorkingPreferred");
	if(versionMinor>=FILE_FORMAT_VERSION_MAX_UNIT_WORKING_PREVIOUS)
		maxUnitWorkingPrevious = readStaffing("maxUnitWorkingPrevious");
	else
		maxUnitWorkingPrevious = maxUnitWorkingPreferred;
	if(versionMinor>=FILE_FORMAT_VERSION_MAX_UNIT_WORKING_FUTURE)
		maxUnitWorkingFuture = readStaffing("maxUnitWorkingFuture");
	desiredMaxUnitWorking = maxUnitWorking;

	if(versionMinor>=FILE_FORMAT_VERSION_UNITS_FAILING_REQUIREMENTS_INT && versionMinor<FILE_FORMAT_VERSION_UNITS_FAILING_REQUIREMENTS_ARRAY)
	{
		stream->readSint32("unitsFailingRequirements");
	}
	else if(versionMinor>=FILE_FORMAT_VERSION_UNITS_FAILING_REQUIREMENTS_ARRAY)
	{
		stream->readEnterSection("unitsFailingRequirements");
		for(int i=0; i<UnitCantWorkReasonSize; ++i)
		{
			stream->readEnterSection(i);
			unitsFailingRequirements[i]=stream->readUint32("unitsFailingRequirements");
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
	}

	unsigned nbInside = stream->readUint32("nbInside");
	if (nbInside > Unit::MAX_COUNT) throw std::runtime_error("Invalid building unit list size");
	unitsInside.clear();
	for (unsigned i=0; i<nbInside; i++)
	{
		std::ostringstream oss;
		oss << "unitsInside[" << i << "]";
		const Uint16 unitGid = stream->readUint16(oss.str().c_str());
		if (unitGid >= Unit::MAX_COUNT * Team::MAX_COUNT || Unit::GIDtoTeam(unitGid) != owner->teamNumber || !owner->myUnits[Unit::GIDtoID(unitGid)])
			throw std::runtime_error("Invalid building unit reference");
		Unit *unit = owner->myUnits[Unit::GIDtoID(unitGid)];
		if (versionMinor >= FILE_FORMAT_VERSION_SIMULATION_CONTINUATION) unitsInside.push_back(unit);
		else unitsInside.push_front(unit);
	}
	
	if (versionMinor>=FILE_FORMAT_VERSION_UNITS_HARVESTING_LIST)
	{
		unsigned nbHarvesting = stream->readUint32("nbHarvesting");
		if (nbHarvesting > Unit::MAX_COUNT) throw std::runtime_error("Invalid building unit list size");
		unitsHarvesting.clear();
		for (unsigned i=0; i<nbHarvesting; i++)
		{
			std::ostringstream oss;
			oss << "unitsHarvesting[" << i << "]";
			const Uint16 unitGid = stream->readUint16(oss.str().c_str());
			if (unitGid >= Unit::MAX_COUNT * Team::MAX_COUNT || Unit::GIDtoTeam(unitGid) != owner->teamNumber || !owner->myUnits[Unit::GIDtoID(unitGid)])
				throw std::runtime_error("Invalid building unit reference");
			Unit *unit = owner->myUnits[Unit::GIDtoID(unitGid)];
			if (versionMinor >= FILE_FORMAT_VERSION_SIMULATION_CONTINUATION) unitsHarvesting.push_back(unit);
			else unitsHarvesting.push_front(unit);
		}
	}

	if (versionMinor >= FILE_FORMAT_VERSION_SIMULATION_CONTINUATION)
	{
		desiredMaxUnitWorking = readStaffing("desiredMaxUnitWorking");
		oldPriority = stream->readSint32("oldPriority");
		callListState = stream->readUint8("callListState");
		if (callListState > 1) throw std::runtime_error("Invalid building call list state");
		auto readListState = [&](const char* name) {
			const Uint8 value = stream->readUint8(name);
			if (value > LS_OUT) throw std::runtime_error("Invalid building service list state");
			return static_cast<InListState>(value);
		};
		inCanFeedUnit = readListState("inCanFeedUnit");
		inCanHealUnit = readListState("inCanHealUnit");
		for (int i=0; i<NB_ABILITY; ++i)
		{
			stream->readEnterSection(i);
			inUpgrade[i] = readListState("inUpgrade");
			stream->readLeaveSection();
		}
		Sint64 totalWished = 0;
		for (int i=0; i<MaterialSlotCount; ++i)
		{
			stream->readEnterSection(i);
			wishedMaterials[i] = stream->readSint32("wishedResource");
			totalWished += wishedMaterials[i];
			if (totalWished < std::numeric_limits<Sint32>::min() || totalWished > std::numeric_limits<Sint32>::max())
				throw std::runtime_error("Invalid saved material demand total");
			stream->readLeaveSection();
		}
	}

	stream->readLeaveSection();
}

void Building::saveCrossRef(GAGCore::OutputStream *stream)
{
	unsigned i;

	stream->writeEnterSection("Building");

	// units
	stream->writeSint32(maxUnitInside, "maxUnitInside");
	//TODO: std::list::size() is O(n). We should investigate
	//if our intense use of this has an impact on overall performance.
	//steph and nuage suggested to store and update size in a variable
	//what is faster but also more error prone.
	stream->writeUint32(unitsWorking.size(), "nbWorking");
	i = 0;
	for (std::list<Unit *>::iterator it=unitsWorking.begin(); it!=unitsWorking.end(); ++it)
	{
		assert(*it);
		assert(owner->myUnits[Unit::GIDtoID((*it)->gid)]);
		std::ostringstream oss;
		oss << "unitsWorking[" << i++ << "]";
		stream->writeUint16((*it)->gid, oss.str().c_str());
	}

	stream->writeSint32(subscriptionWorkingTimer, "subscriptionWorkingTimer");
	stream->writeSint32(maxUnitWorking, "maxUnitWorking");
	stream->writeSint32(maxUnitWorkingPreferred, "maxUnitWorkingPreferred");
	stream->writeSint32(maxUnitWorkingPrevious, "maxUnitWorkingPrevious");
	stream->writeSint32(maxUnitWorkingFuture, "maxUnitWorkingFuture");

	stream->writeEnterSection("unitsFailingRequirements");
	for(int i=0; i<UnitCantWorkReasonSize; ++i)
	{
		stream->writeEnterSection(i);
		stream->writeUint32(unitsFailingRequirements[i], "unitsFailingRequirements");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();


	stream->writeUint32(unitsInside.size(), "nbInside");
	i = 0;
	for (std::list<Unit *>::iterator  it=unitsInside.begin(); it!=unitsInside.end(); ++it)
	{
		assert(*it);
		assert(owner->myUnits[Unit::GIDtoID((*it)->gid)]);
		std::ostringstream oss;
		oss << "unitsInside[" << i++ << "]";
		stream->writeUint16((*it)->gid, oss.str().c_str());
	}
	
	stream->writeUint32(unitsHarvesting.size(), "nbHarvesting");
	i = 0;
	for (std::list<Unit *>::iterator  it=unitsHarvesting.begin(); it!=unitsHarvesting.end(); ++it)
	{
		assert(*it);
		std::ostringstream oss;
		oss << "unitsHarvesting[" << i++ << "]";
		stream->writeUint16((*it)->gid, oss.str().c_str());
	}

	stream->writeSint32(desiredMaxUnitWorking, "desiredMaxUnitWorking");
	stream->writeSint32(oldPriority, "oldPriority");
	stream->writeUint8(callListState, "callListState");
	stream->writeUint8(inCanFeedUnit, "inCanFeedUnit");
	stream->writeUint8(inCanHealUnit, "inCanHealUnit");
	for (int i=0; i<NB_ABILITY; ++i)
	{
		stream->writeEnterSection(i);
		stream->writeUint8(inUpgrade[i], "inUpgrade");
		stream->writeLeaveSection();
	}
	for (int i=0; i<MaterialSlotCount; ++i)
	{
		stream->writeEnterSection(i);
		stream->writeSint32(wishedMaterials[i], "wishedResource");
		stream->writeLeaveSection();
	}

	stream->writeLeaveSection();
}



void Building::bindType(Sint32 id, BuildingsTypes* catalog)
{
    if (!catalog) catalog=owner->ctx.buildingsTypes;
    type=catalog->get(id);
    runtime=catalog->getRuntime(id);
    typeNum=Uint16(id);
    owner->ctx.areaEffects->changed(gid);
}

void Building::configureProductionState()
{
    const auto count=type->semantics.production.recipes.size()-NB_UNIT_TYPE;
    extraProductionRatios.resize(count); extraProductionUsed.resize(count); extraConstructionOriginRatios.resize(count);
}

std::shared_ptr<SharedBuildingGradient> Building::leaseGradient(int slot)
{
    if (!globalGradient[slot]) return {};
    auto& lease=sharedGradient[slot];
    if (!lease) {
        lease=std::make_shared<SharedBuildingGradient>();
        lease->values=globalGradient[slot];lease->search=globalGradientSearch[slot].get();
        lease->width=owner->map->getW();lease->height=owner->map->getH();
    }
    return lease;
}
void Building::retireSharedGradient(int slot)
{
    auto lease=sharedGradient[slot];
    if (!lease) return;
    auto guard=SharedBuildingGradient::lock(lease);
    lease->retiredValues.reset(globalGradient[slot]);
    lease->retiredSearch=std::move(globalGradientSearch[slot]);
    globalGradient[slot]=nullptr;sharedGradient[slot].reset();
}
