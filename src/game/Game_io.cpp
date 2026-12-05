// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <PerformanceTelemetry.h>
#include "Map.h"
#include <iostream>
#include <sstream>
#include <locale>
#include <stdexcept>
#include <set>
#include <charconv>

#include <BuildFeatures.h>
#if GLOB2_HAS_AI_MAXIMA
#include "AIMaximaStrategy.h"
#endif
#include "Player.h"

#include <assert.h>
#include <string.h>

#include <string>
#include <algorithm>

#include <BinaryStream.h>
#include <TextStream.h>
#include <StreamBackend.h>
#include <ChunkedStreamBackend.h>

#include "BuildingType.h"
#include "BuildingArtwork.h"
#include <Toolkit.h>
#include <AssetLoader.h>
#include "DatasetWriter.h"
#include "FileFormatVersions.h"
#include "Version.h"
#include "Game.h"
#include "ChecksumSchedule.h"
#include "TurretTargeting.h"
#include "EntityRandomIO.h"
#include <DeferredStream.h>
#include "GameUtilities.h"
#include "GlobalContainer.h"
#include "Order.h"
#include "Unit.h"
#include "Integrity.h"
#include "Utilities.h"
#include <SDL3/SDL.h>


#include "Brush.h"
#include "Bullet.h"
#include "FertilityCalculator.h"

#include "ReplayWriter.h"
#include "Team.h"
#include "Building.h"
#include "SGSL.h"
#include "MapScript.h"
#include "GameObjectives.h"
#include "GameHints.h"

#define BULLET_IMGID 0

// Save/load, integrity, checksum. Split out of Game.cpp.

// Pending sites have already reserved their footprint but are waiting for units
// to move. Preserve their order and staffing requests across a saved-game load.
void Game::saveBuildProjects(GAGCore::OutputStream* stream) const
{
    stream->writeEnterSection("buildProjects");
    stream->writeUint32(buildProjects.size(), "count");
    unsigned index = 0;
    for (const auto& project : buildProjects)
    {
        stream->writeEnterSection(index++);
        stream->writeSint32(project.posX, "posX");
        stream->writeSint32(project.posY, "posY");
        stream->writeSint32(project.teamNumber, "teamNumber");
        stream->writeSint32(project.typeNum, "typeNum");
        stream->writeSint32(project.unitWorking, "unitWorking");
        stream->writeSint32(project.unitWorkingFuture, "unitWorkingFuture");
        stream->writeLeaveSection();
    }
    stream->writeLeaveSection();
}

void Game::loadBuildProjects(GAGCore::InputStream* stream)
{
    stream->readEnterSection("buildProjects");
    const Uint32 count = stream->readUint32("count");
    // Bound allocation and reject corrupt references before the scheduler uses them.
    if (count > 65536) throw std::runtime_error("Invalid pending construction count");
    std::list<BuildProject> restored;
    for (Uint32 index = 0; index < count; ++index)
    {
        stream->readEnterSection(index);
        BuildProject project;
        project.posX = stream->readSint32("posX");
        project.posY = stream->readSint32("posY");
        project.teamNumber = stream->readSint32("teamNumber");
        project.typeNum = stream->readSint32("typeNum");
        project.unitWorking = stream->readSint32("unitWorking");
        project.unitWorkingFuture = stream->readSint32("unitWorkingFuture");
        if (project.posX < 0 || project.posX >= map.getW()
            || project.posY < 0 || project.posY >= map.getH()
            || project.teamNumber < 0 || project.teamNumber >= mapHeader.getNumberOfTeams()
            || project.typeNum < 0 || static_cast<size_t>(project.typeNum) >= buildingsTypes.size()
            || project.unitWorking < 0 || project.unitWorking > Unit::MAX_COUNT
            || project.unitWorkingFuture < 0 || project.unitWorkingFuture > Unit::MAX_COUNT)
            throw std::runtime_error("Invalid pending construction project");
        restored.push_back(project);
        stream->readLeaveSection();
    }
    stream->readLeaveSection();
    buildProjects.swap(restored);
}




namespace
{
	// RAII guard: enters a stream section on construction, leaves it on
	// destruction unless commit() was called. Lets failure paths just
	// `return false;` without remembering to call readLeaveSection().
	// Note: readLeaveSection is a no-op for BinaryStream (the format used
	// for save files); it only affects TextStream nesting.
	class ReadSectionGuard
	{
		GAGCore::InputStream *stream;
		bool committed = false;
	public:
		ReadSectionGuard(GAGCore::InputStream *s, const char *name) : stream(s)
		{
			stream->readEnterSection(name);
		}
		ReadSectionGuard(const ReadSectionGuard &) = delete;
		ReadSectionGuard &operator=(const ReadSectionGuard &) = delete;
		void commit()
		{
			stream->readLeaveSection();
			committed = true;
		}
		~ReadSectionGuard()
		{
			if (!committed)
				stream->readLeaveSection();
		}
	};

	// Read a 4-byte signature and check it equals `expected`. Signatures are
	// basic corruption tests scattered through the save format.
	bool readMatchingSignature(GAGCore::InputStream *stream,
	                           const char *expected,
	                           const char *fieldName)
	{
		char signature[FILE_SIG_LEN];
		stream->read(signature, FILE_SIG_LEN, fieldName);
		return memcmp(signature, expected, FILE_SIG_LEN) == 0;
	}

	// Note: the rotr1 helper used below now lives in Utilities.h so all
	// checksum mixers in the codebase share one definition.
}

bool Game::load(GAGCore::InputStream *stream,SaveLoadProfile profile,MapLoadInitialization initialization)
{
	PERF_SCOPE_TIME(Load);
    return loadTask(stream,profile,initialization).run();
}

GAGCore::CooperativeTask Game::loadTask(GAGCore::InputStream *stream,SaveLoadProfile profile,MapLoadInitialization initialization)
{
	assert(stream);
	GAGCore::BinaryInputStream::CheckedReads checkedInput(stream);
    co_await GAGCore::CooperativeTask::checkpoint("[Loading headers]");

	ReadSectionGuard gameSection(stream, "Game");

	///Clears any previous game
	clearGame();
	mapscript.reset();
	mapHeader.reset();
	gameHeader.reset();

	// We load the map header
	MapHeader tempMapHeader;
	if (verbose)
		printf("Loading map header\n");
	if (!tempMapHeader.load(stream))
		co_return false;
	tempMapHeader.applyLoadProfile(profile);
	mapHeader=tempMapHeader;
	mapHeader.resolveGrowthLayout(stream);
	Sint32 versionMinor=mapHeader.loadingVersion();


	// We load the game header
	GameHeader tempGameHeader;
	if (verbose)
		printf("Loading game header\n");
	if (!tempGameHeader.load(stream, versionMinor, mapHeader.historicalGrowthLayout ? mapHeader.getVersionMinor() : 0))
		co_return false;
	gameHeader=tempGameHeader;
	// The header is resolved by controller constructors, before their own saved
	// execution state is read. Migrate with the actual source format here so an
	// old embedded strategy is not mistaken for an incomplete current one.
#if GLOB2_HAS_AI_MAXIMA
	std::string strategyError;
	if (!AIMaxima::StrategyResolver::upgradeSavedConfigurations(
			gameHeader, versionMinor, strategyError))
		throw std::runtime_error("Maxima strategy error: " + strategyError);
#endif
	// Resolve before any entity takes a descriptor pointer. Older files must
	// never inherit edited repository definitions.
	if (gameHeader.getBuildingCatalogSnapshot().empty()) buildingsTypes.initLegacy();
	else buildingsTypes.loadSnapshotJson(gameHeader.getBuildingCatalogSnapshot());
	if (!globalContainer->runNoX) {
        Toolkit::assets().setCommunityFiles(gameHeader.getBuildingArtwork() ? gameHeader.getBuildingArtwork()->files() : GAGCore::AssetLoader::CommunityFiles{});
        buildingsTypes.loadSprites();
    }
	gameHeader.setBuildingCatalogSnapshot(buildingsTypes.snapshotJson());
	configureBuildingCatalog();

	if (!readMatchingSignature(stream, FILE_SIG_GAME_BEGIN, "signatureStart"))
		co_return false;

	///Load the step counter
	stepCounter = stream->readUint32("stepCounter");

	if(versionMinor < FILE_FORMAT_VERSION_UNIFIED_SEED)
	{
		///Load random seeds, these are no longer used
		stream->readUint32("SyncRandSeedA");
		stream->readUint32("SyncRandSeedB");
		stream->readUint32("SyncRandSeedC");

		if (!readMatchingSignature(stream, FILE_SIG_GAME_SYNC, "signatureAfterSyncRand"))
			co_return false;
	}
	else
	{
		if (!readMatchingSignature(stream, FILE_SIG_GAME_BUILT, "signatureBeforeTeams"))
			co_return false;
	}

	///Load teams
	stream->readEnterSection("teams");
	for (int i=0; i<mapHeader.getNumberOfTeams(); ++i)
	{
		stream->readEnterSection(i);
        co_await GAGCore::CooperativeTask::checkpoint("[Loading teams]");
		teams[i]=new Team(this, simContext());
        if (!(co_await teams[i]->loadTask(stream, &buildingsTypes, versionMinor)))
            co_return false;
		if (teams[i]->teamNumber != i) co_return false;
		for (const Building* b : teams[i]->liveBuildings.entries())
			if (!isBuildingTypeAvailable(b->typeNum)) co_return false;
        if (versionMinor >= FILE_FORMAT_VERSION_UNIT_CATALOG)
            for (const Unit* unit : teams[i]->liveUnits.entries())
                if (!isUnitTypeAvailable(unit->typeNum))
                    co_return false;
		stream->readLeaveSection();
	}
	stream->readLeaveSection();

	if (!readMatchingSignature(stream, FILE_SIG_GAME_TEAM, "signatureAfterTeams"))
		co_return false;

    // Historical Race tables were global: the final team's saved table won.
    // Adopt that authoritative snapshot within this game, then bind every team
    // before configuring readers. Cached unit performance remains exactly loaded.
    if(versionMinor < FILE_FORMAT_VERSION_UNIT_CATALOG && mapHeader.getNumberOfTeams()>0)
    {
        gameHeader.setUnitCatalog(teams[mapHeader.getNumberOfTeams()-1]->race.getCatalog());
        for(int team=0;team<mapHeader.getNumberOfTeams();++team)
        {
            teams[team]->race.setCatalog(gameHeader.getUnitCatalog());
            for (auto* unit : teams[team]->liveUnits.entries())
                {
                    const auto &traits = teams[team]->race.getRuntime(unit->typeNum);
                    unit->capabilityFlags = traits.flags;
                    unit->configuredFoodCapacity = traits.foodCapacity;
                    unit->configuredVisionRadius = Uint8(traits.visionRadius);
                }
        }
        configureBuildingCatalog();
    }

	// Load the map. Team has to be saved and loaded first.
	if(!(co_await map.loadTask(stream, mapHeader, this)))
		co_return false;

	if (versionMinor >= FILE_FORMAT_VERSION_RUNTIME_RESOURCES &&
		(map.requiredResourceExperiments() != mapHeader.requiredResourceExperiments ||
		 map.resourceRegistry().experiments() != mapHeader.resourceExperimentDefinitions ||
		 gameHeader.resourceExperiments() != mapHeader.resourceExperimentDefinitions)) co_return false;
	gameHeader.setResourceExperiments(map.resourceRegistry().experiments());
	for (const auto& key : map.requiredResourceExperiments().keys())
	{
		if (mapHeader.getIsSavedGame() && !gameHeader.getExperiments().has(key)) co_return false;
		gameHeader.getExperiments().set(key, true, gameHeader.catalogExperimentKeys());
	}

	if (!readMatchingSignature(stream, FILE_SIG_GAME_MAP, "signatureAfterMap"))
		co_return false;

	// Load the players. Both Map and Team must be loaded first.
	stream->readEnterSection("players");
	for (int i=0; i<gameHeader.getNumberOfPlayers(); ++i)
	{
		stream->readEnterSection(i);
        co_await GAGCore::CooperativeTask::checkpoint("[Loading players]");
		players[i]=new Player();
		if (!players[i]->load(stream, teams, versionMinor)) co_return false;
		stream->readLeaveSection();
	}
	stream->readLeaveSection();

	if (!readMatchingSignature(stream, FILE_SIG_GAME_PLAYER, "signatureAfterPlayers"))
		co_return false;
	if (versionMinor >= FILE_FORMAT_VERSION_AI_PIPELINE && mapHeader.getIsSavedGame())
		if (!loadAI(stream)) co_return false;
    // Earlier saves have no cache record. Leave the new pipeline empty and
    // let ordinary admission/publication populate it without stepping on load.
    if (versionMinor >= FILE_FORMAT_VERSION_TURRET_TARGETING && mapHeader.getIsSavedGame()) {
        ensureTurretTargeting();
        if (!turretTargetingPipeline->load(*this,stream,versionMinor)) co_return false;
    }

	if(versionMinor >= FILE_FORMAT_VERSION_TEAM_STATS_PIPELINE && mapHeader.getIsSavedGame()) loadTeamStats(stream,versionMinor);
    if(versionMinor>=FILE_FORMAT_VERSION_CACHED_HIRING && mapHeader.getIsSavedGame())loadHiring(stream,versionMinor);

	// Legacy saves reconstruct service lists by running building updates. That
	// changes tie-breaking order and can even advance construction. New saved
	// games carry the live lists and bookkeeping instead.
    // Migration must not initialize a map twice (once while converting, then
    // again when playing it). Modern maps already encode service/call lists.
    // Legacy reconstruction and ordinary gameplay retain their existing path.
    const bool preserveEncodedMap=initialization==MapLoadInitialization::PreserveEncoded
        && !mapHeader.getIsSavedGame() && versionMinor>=FILE_FORMAT_VERSION_SIMULATION_CONTINUATION;
	if (!preserveEncodedMap && (versionMinor < FILE_FORMAT_VERSION_SIMULATION_CONTINUATION || !mapHeader.getIsSavedGame()))
		for (int i=0; i<mapHeader.getNumberOfTeams(); i++)
			teams[i]->update();

	// Check integrity of loaded game
	if (!integrity())
		co_return false;

    co_await GAGCore::CooperativeTask::checkpoint("[Loading scripts]");
	// Now load the old map script
	if (!sgslScript.load(stream, this))
		co_return false;

	if(versionMinor >= FILE_FORMAT_VERSION_USL_MAPSCRIPT)
	{
		// This is the new map script system
		if (!mapscript.decodeData(stream, versionMinor))
			co_return false;
	}

	///Load the campaign text for the game.
	if(versionMinor < FILE_FORMAT_VERSION_CAMPAIGN_TEXT_OBJECTIVES)
		stream->readText("campaignText");

	// default prestige calculation
	prestigeToReach = std::max(MIN_MAX_PRESTIGE, mapHeader.getNumberOfTeams()*TEAM_MAX_PRESTIGE);

	if(mapHeader.getVersionMinor() >= FILE_FORMAT_VERSION_CAMPAIGN_TEXT_OBJECTIVES)
	{
		objectives.decodeData(stream, mapHeader.getVersionMinor());
	}

	if(mapHeader.getVersionMinor() >= FILE_FORMAT_VERSION_BRIEFING_HINTS_OBJ_FAILED)
	{
		missionBriefing = stream->readText("briefing");
		gameHints.decodeData(stream, mapHeader.getVersionMinor());
	}

	if (versionMinor >= FILE_FORMAT_VERSION_PENDING_CONSTRUCTION) loadBuildProjects(stream);
	if (versionMinor >= FILE_FORMAT_VERSION_PRIVATE_RANDOM)
	{
		stream->readEnterSection("worldRandom");
		for (unsigned i = 0; i < WorldRandomStreams::Count; ++i)
		{
			stream->readEnterSection(i);
			loadEntityRandom(stream, map.worldRandom.streams[i]);
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
		map.worldRandom.initialized = true;
	}
	else
		map.worldRandom.initialize(gameHeader.getRandomSeed());
	MersenneTwister savedRandom;
	if (versionMinor >= FILE_FORMAT_VERSION_CONTINUATION_STATE && mapHeader.getIsSavedGame())
	{
		GAGCore::BinaryInputStream::CheckedReads checked(stream);
		// The canonical text state is exactly 624 uint32 words.
		// Store fixed-width words, not locale-dependent text or a raw object.
		std::ostringstream state;
		state.imbue(std::locale::classic());
		stream->readEnterSection("randomState");
		for (unsigned i=0; i<MersenneTwister::state_size; ++i)
		{
			stream->readEnterSection(i);
			state << stream->readUint32("word") << ' ';
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
		std::istringstream input(state.str());
		input.imbue(std::locale::classic());
		if (!(input >> savedRandom)) co_return false;
		map.loadRuntimeState(stream, versionMinor);
	}
	for (int t = 0; t < mapHeader.getNumberOfTeams(); ++t)
		if (teams[t]->stats.needsMeasurementInitialization)
		{
			teams[t]->stats.initializeMeasurements(stepCounter);
			teams[t]->stats.refreshMeasurements(teams[t]);
		}
	std::set<std::pair<int, Uint32>> diagnosticIdentities;
	for (int t = 0; t < mapHeader.getNumberOfTeams(); ++t)
	{
		const auto &probability = teams[t]->stats.getWinProbabilityHistory();
		if (!probability.empty() && probability.back().tick > stepCounter)
			throw std::runtime_error("Invalid win probability game tick");
		for (const auto &record : teams[t]->stats.aiTelemetry)
			if (record->current.tick > stepCounter || record->coverage > stepCounter ||
				!diagnosticIdentities.emplace(record->player, record->generation).second)
				throw std::runtime_error("Invalid AI telemetry identity or game tick");
	}
	for (int p = 0; p < gameHeader.getNumberOfPlayers(); ++p)
		if (players[p] && players[p]->ai)
			players[p]->ai->bindTelemetry();
	if(versionMinor >= FILE_FORMAT_VERSION_JAVASCRIPT)
	{
		GAGCore::BinaryInputStream::CheckedReads checked(stream);
		stream->readEnterSection("scriptGenerations");
		const bool text = dynamic_cast<GAGCore::TextInputStream *>(stream) != nullptr;
		// Formats 125/126 wrote two uncounted planes of twelve teams. Never use
		// the current capacity to infer those historical lengths or plane offsets.
		constexpr unsigned legacyTeamSlots = 12;
		const unsigned savedTeamSlots = versionMinor >= FILE_FORMAT_VERSION_COUNTED_TEAM_STATE
			? stream->readUint32("teamSlots") : legacyTeamSlots;
		if (savedTeamSlots == 0 || savedTeamSlots < unsigned(mapHeader.getNumberOfTeams()) || savedTeamSlots > Team::MAX_COUNT)
			throw std::runtime_error("Invalid script generation team-slot count");
		const unsigned savedPlaneSize = savedTeamSlots * SCRIPT_ENTITY_SLOTS_PER_TEAM;
		scriptGenerations.fill(0);
        if(versionMinor>=FILE_FORMAT_VERSION_COMPACT_STATE && !text)
        {
            const auto count=stream->readCount("nonzero",SCRIPT_ENTITY_KINDS*savedPlaneSize);
            Uint32 previous=0;
            for(Uint32 n=0;n<count;++n)
            {
                const auto i=stream->readUint32("index");
                const auto value=stream->readUint32("value");
                if(i>=SCRIPT_ENTITY_KINDS*savedPlaneSize || (n && i<=previous) || !value)
                    throw std::runtime_error("Invalid sparse script generations");
                previous=i;
                const unsigned inPlane=i%savedPlaneSize;
                scriptGenerations[scriptGenerationIndex(i>=savedPlaneSize,
                    inPlane/SCRIPT_ENTITY_SLOTS_PER_TEAM,inPlane%SCRIPT_ENTITY_SLOTS_PER_TEAM)]=value;
            }
        }
        else for (unsigned i = 0; i < SCRIPT_ENTITY_KINDS * savedPlaneSize; ++i)
		{
			const unsigned inPlane = i % savedPlaneSize;
			const unsigned destination = scriptGenerationIndex(i >= savedPlaneSize,
				inPlane / SCRIPT_ENTITY_SLOTS_PER_TEAM, inPlane % SCRIPT_ENTITY_SLOTS_PER_TEAM);
			stream->readEnterSection(i);
			if (text)
			{
				const auto encoded = stream->readText("value");
				Uint32 generation = 0;
				const auto parsed = std::from_chars(encoded.data(), encoded.data() + encoded.size(), generation);
				if (parsed.ec != std::errc{} || parsed.ptr != encoded.data() + encoded.size())
					throw std::runtime_error("Invalid or missing script generation counter");
				scriptGenerations[destination] = generation;
			}
			else scriptGenerations[destination] = stream->readUint32("value");
			stream->readLeaveSection();
		}
		stream->readLeaveSection();
		for (int t=0; t<mapHeader.getNumberOfTeams(); ++t) {
			for (const Unit* unit : teams[t]->liveUnits.entries())
				if (!unit->scriptIdentity || unit->scriptIdentity!=scriptGenerations[scriptGenerationIndex(false,t,Unit::GIDtoID(unit->gid))])
					throw std::runtime_error("Invalid unit script identity");
			for (const Building* building : teams[t]->liveBuildings.entries())
				if (!building->scriptIdentity || building->scriptIdentity!=scriptGenerations[scriptGenerationIndex(true,t,Building::GIDtoID(building->gid))])
					throw std::runtime_error("Invalid building script identity");
		}

	}
	gameSection.commit();
    // Every game started from a map uses resource claims; saved games restore
    // their own setting (none before format 213). Conversions keep the map as is.
    if (!mapHeader.getIsSavedGame() && initialization==MapLoadInitialization::Normal)
        map.enableResourceClaims();
    map.rebuildActiveMaterialClaims();

	///versions less than 63 did not have fertility computed with the map, but computed it live.
	///compute it now
	if(mapHeader.getVersionMinor() < FILE_FORMAT_VERSION_PRE_FERTILITY)
	{
        FertilityCalculator::Job fertility(map);
        while (!fertility.advance(65536))
            co_await GAGCore::CooperativeTask::checkpoint("[Computing Fertility]");
        fertility.commit();
	}

	if (versionMinor >= FILE_FORMAT_VERSION_CONTINUATION_STATE && mapHeader.getIsSavedGame())
	{
		syncRandom = savedRandom;
		hasSavedRandomState = true;
	}

	areaEffects.beginTick(*this,false);
	co_return true;
}

// Known gap, deliberately out of scope here: this writes into the building tile
// grid directly rather than through Map::setBuilding, so it does not bump
// Map::topologyGeneration, and moving the bump here would not help - integrity()
// runs before Map::loadRuntimeState, which then restores the saved generation and
// the per-field stamps over anything set while healing. A save whose grid was
// already inconsistent therefore gets healed and its restored fields treated as
// current against a map the heal changed. It predates the generation (fields were
// restored after the heal without being dirtied before it too) and only fires for
// saves that were already inconsistent. A fix has to record that the heal touched
// a cell and bump after loadRuntimeState.
bool Game::checkBuildingsDoNotOverlapAndHealMissing() {
	std::vector<Uint16> buildings(map.getW()*map.getH(), NOGBID);
	for (int ti=0; ti<mapHeader.getNumberOfTeams(); ti++)
	{
		Team *team = teams[ti];
		for (const Building* building : team->liveBuildings.entries())
		{
			if (building->buildingState==Building::DEAD)  // kill() cleared its footprint
				continue;
			const auto x = building->posX;
			const auto y = building->posY;
			const auto type = building->type;
			const auto w = type->width;
			const auto h = type->height;
			const auto gid = building->gid;
			for (int yi=y; yi<y+h; yi++)
				for (int xi=x; xi<x+w; xi++)
				{
					// virtual buildings (flags) do not participate in this check
					if (type->isVirtual)
						continue;
					// check for overlap
					const auto index = map.coordToIndex(xi, yi);
					checkInvariant(buildings[index]==NOGBID);
					buildings[index] = gid;
					// heal missing cells
					if (map.getTile(xi, yi).building != gid)
					{
						std::cerr << "Missing map cell GBID at " << xi << "," << yi
							<< " for team " << ti
							<< " building " << Building::GIDtoID(gid)
							<< " (" << building->type->type << "), healing!"
							<< std::endl;
						auto cell = map.getTile(xi, yi);
						cell.building = gid;
						map.replaceTile(xi, yi, cell);
					}
				}
		}
	}
	return true;
}

bool Game::integrity(void)
{
	// Teams are stored ahead of the map, so their coordinates can be checked
	// only here, once the saved width and height exist.
	for (int i=0; i<mapHeader.getNumberOfTeams(); i++)
	{
		for (const Unit* unit : teams[i]->liveUnits.entries())
		{
			if (unit->posX < 0 || unit->posY < 0 || unit->posX >= map.getW() || unit->posY >= map.getH())
				throw std::runtime_error("Invalid unit position");
			if (!map.nearX(unit->targetX) || !map.nearY(unit->targetY))
				throw std::runtime_error("Invalid unit target");
		}
		for (const Building* building : teams[i]->liveBuildings.entries())
			if (building->posX < 0 || building->posY < 0 || building->posX >= map.getW() || building->posY >= map.getH())
				throw std::runtime_error("Invalid building position");
	}

	///Check teams integrity
	for (int i=0; i<mapHeader.getNumberOfTeams(); i++)
		checkInvariant(teams[i]->integrity());

	///Check that buildings do not overlap, as a pre-condition for healing
	checkInvariant(checkBuildingsDoNotOverlapAndHealMissing());

	///Check that all ID do point to existing objects
	for (int y=0; y<map.getH(); y++)
		for (int x=0; x<map.getW(); x++)
		{
			const Tile& c = map.getTile(x, y);
			if (c.building != NOGBID)
			{
				int tid = Building::GIDtoTeam(c.building);
				checkInvariant(teams[tid]);
				int bid = Building::GIDtoID(c.building);
				const auto building = teams[tid]->myBuildings[bid];
				checkInvariant(building);

				// If a cell points at a building whose footprint doesn't
				// actually cover this cell, log it and clear the bad GBID.
				auto healOutsideCoord = [&](bool predicate, const char *coordName,
				                            int coordValue, int posValue, int endValue)
				{
					if (!predicate)
					{
						std::cerr << "Invalid coordinate " << coordName << "=" << coordValue
							<< " for team " << tid
							<< " building " << bid
							<< " (" << building->type->type << ")"
							<< " with " << coordName
							<< " span [" << posValue << ":" << endValue << "[, healing!"
							<< std::endl;
						auto cell = map.getTile(x, y);
						cell.building = NOGBID;
						map.replaceTile(x, y, cell);
					}
				};

				// Footprints may straddle the map edge (posX can be -1), so
				// measure the cell's offset from the building with wrap-around.
				const auto buildingEndX = building->posX + building->type->width;
				healOutsideCoord(((x - building->posX) & map.wMask) < building->type->width,
				                 "X", x, building->posX, buildingEndX);
				const auto buildingEndY = building->posY + building->type->height;
				healOutsideCoord(((y - building->posY) & map.hMask) < building->type->height,
				                 "Y", y, building->posY, buildingEndY);
			}
			if (c.groundUnit != NOGUID)
			{
				int tid = Unit::GIDtoTeam(c.groundUnit);
				checkInvariant(teams[tid]);
				const auto unit = teams[tid]->myUnits[Unit::GIDtoID(c.groundUnit)];
				checkInvariant(unit);
				// checkInvariantText(unit->posX == x, ", unit " << unit->typeNum << " at " << x << "," << y << " has instead posX=" << unit->posX);
				// checkInvariantText(unit->posY == y, ", unit " << unit->typeNum << " at " << x << "," << y << " has instead posY=" << unit->posY);
			}
			if (c.airUnit != NOGUID)
			{
				int tid = Unit::GIDtoTeam(c.airUnit);
				checkInvariant(teams[tid]);
				const auto unit = teams[tid]->myUnits[Unit::GIDtoID(c.airUnit)];
				checkInvariant(unit);
				// A unit on its final step into a building (DIS_ENTERING_BUILDING)
				// already has the building's position but stays registered on the
				// cell it came from until it is inside (see UnitDisplacement.cpp).
				const bool entering = unit->displacement == Unit::DIS_ENTERING_BUILDING;
				const int expectedX = entering ? ((unit->posX - unit->dx) & map.wMask) : unit->posX;
				const int expectedY = entering ? ((unit->posY - unit->dy) & map.hMask) : unit->posY;
				checkInvariant(expectedX == x);
				checkInvariant(expectedY == y);
			}
		}
	return true;
}

// The legacy hash sees the header captured before backpatching. Hashing its
// final serialized form instead would change save bytes, even with the same body.
// Both storage adapters substitute initialHeader, then patch only the digest.
void DeferredGameSHA1::apply(std::string& contents) const
{
	assert(start <= headerOffset && headerOffset + initialHeader.size() <= end && end <= contents.size());
	assert(sha1Offset + SHA1_BYTE_LEN <= headerOffset + initialHeader.size());
	const unsigned char* bytes = reinterpret_cast<const unsigned char*>(contents.data());
	const size_t afterHeader = headerOffset + initialHeader.size();
	SHA1_CTX context;
	SHA1Init(&context);
	SHA1Update(&context, bytes + start, headerOffset - start);
	SHA1Update(&context, reinterpret_cast<const unsigned char*>(initialHeader.data()), initialHeader.size());
	SHA1Update(&context, bytes + afterHeader, end - afterHeader);
	unsigned char sha1[SHA1_BYTE_LEN];
	SHA1Final(sha1, &context);
	std::copy(sha1, sha1 + SHA1_BYTE_LEN, contents.begin() + sha1Offset);
}

void DeferredGameSHA1::apply(GAGCore::ChunkedBuffer& contents) const
{
    assert(start <= headerOffset && headerOffset + initialHeader.size() <= end && end <= contents.size());
    assert(sha1Offset + SHA1_BYTE_LEN <= headerOffset + initialHeader.size());
    SHA1_CTX context;
    SHA1Init(&context);
    const auto hash = [&context](const unsigned char* data, size_t size) { SHA1Update(&context, data, size); };
    contents.forEachRange(start, headerOffset - start, hash);
    SHA1Update(&context, reinterpret_cast<const unsigned char*>(initialHeader.data()), initialHeader.size());
    const size_t afterHeader = headerOffset + initialHeader.size();
    contents.forEachRange(afterHeader, end - afterHeader, hash);
    unsigned char sha1[SHA1_BYTE_LEN];
    SHA1Final(sha1, &context);
    contents.writeAt(sha1Offset, sha1, SHA1_BYTE_LEN);
}

void Game::save(GAGCore::OutputStream *stream, bool fileIsAMap, const std::string& name, DeferredGameSHA1* deferredSHA1)
{
	PERF_SCOPE_TIME(Serialize);
	assert(stream);
	drainTeamStats();
	drainAI(); // Freeze submissions and finish private state, without delivering future orders.
	for (int t = 0; t < mapHeader.getNumberOfTeams(); ++t)
		if (teams[t])
			AITelemetry::capture(teams[t], false, false);
	stream->writeEnterSection("Game");
	const bool binary = dynamic_cast<GAGCore::BinaryOutputStream*>(stream) != nullptr;
	assert(!deferredSHA1 || (binary && stream->canSeek()));
	const bool hashing = binary && !deferredSHA1;
	if (hashing)
	{
		dynamic_cast<GAGCore::BinaryOutputStream*>(stream)->enableSHA1();
	}
	if (deferredSHA1)
		deferredSHA1->start = stream->getPosition();

	///Save the two headers, record the position in the file because mapHeader will
	///will need to be overwritten with the mapOffset known.
	///
	/// We mutate mapHeader briefly to shape the on-disk record (mapName,
	/// isSavedGame), then restore it on scope exit via the RAII guard
	/// below. Without the restore, every in-game save (the ReplayWriter's
	/// initial state dump with name="replayHeader" and the periodic GameGUI
	/// auto-save with name="Auto save") would permanently overwrite
	/// the live mapHeader.mapName — observable later in things like the
	/// GLOB2_GAME_END "map=" field, which would read "Auto save" instead
	/// of the actual map. Map-editor "Save As" still wants the new name
	/// to persist; MapEdit::save() explicitly re-sets it after the call.
	struct MapHeaderRestoreGuard
	{
		MapHeader &header;
		std::string savedMapName;
		bool savedIsSavedGame;
        Uint32 savedMapOffset;
        bool restoreOffset;
		MapHeaderRestoreGuard(MapHeader &h,bool restoreOffset)
			: header(h), savedMapName(h.getMapName()), savedIsSavedGame(h.getIsSavedGame()), savedMapOffset(h.getMapOffset()), restoreOffset(restoreOffset) {}
		MapHeaderRestoreGuard(const MapHeaderRestoreGuard &) = delete;
		MapHeaderRestoreGuard &operator=(const MapHeaderRestoreGuard &) = delete;
		~MapHeaderRestoreGuard()
		{
			header.setMapName(savedMapName);
			header.setIsSavedGame(savedIsSavedGame);
            if(restoreOffset) header.setMapOffset(savedMapOffset);
		}
	} mapHeaderRestore(mapHeader,dynamic_cast<GAGCore::DeferredStream*>(stream)!=nullptr);

	Uint32 mapHeaderOffset = stream->getPosition();
	mapHeader.setMapName(name);
	mapHeader.setIsSavedGame(!fileIsAMap);
	mapHeader.requiredResourceExperiments = map.requiredResourceExperiments();
	mapHeader.resourceExperimentDefinitions = map.resourceRegistry().experiments();
	gameHeader.setResourceExperiments(map.resourceRegistry().experiments());
	for (const auto& key : mapHeader.requiredResourceExperiments.keys())
		gameHeader.getExperiments().set(key, true, gameHeader.catalogExperimentKeys());
	mapHeader.resetGameSHA1();

	for (int i=0; i<mapHeader.getNumberOfTeams(); ++i)
	{
		mapHeader.getBaseTeam(i)=*teams[i];
		mapHeader.getBaseTeam(i).disableRecursiveDestruction=true;
	}

	for (int i=0; i<gameHeader.getNumberOfPlayers(); ++i)
	{
		gameHeader.getBasePlayer(i)=*players[i];
		gameHeader.getBasePlayer(i).disableRecursiveDestruction=true;
	}

	if (deferredSHA1)
	{
		// The backpatch below rewrites these bytes, but the hash covers them as written now.
		auto* header = new GAGCore::MemoryStreamBackend();
		GAGCore::BinaryOutputStream headerStream(header);
		size_t sha1Position = 0;
		mapHeader.save(&headerStream, &sha1Position);
		deferredSHA1->headerOffset = mapHeaderOffset;
		deferredSHA1->sha1Offset = mapHeaderOffset + sha1Position;
		deferredSHA1->initialHeader = header->takeContents();
		stream->write(deferredSHA1->initialHeader.data(), deferredSHA1->initialHeader.size(), "MapHeader");
	}
	else
		mapHeader.save(stream);
	gameHeader.setBuildingCatalogSnapshot(buildingsTypes.snapshotJson());
	gameHeader.save(stream);

	///Save basic informations
	stream->write(FILE_SIG_GAME_BEGIN, FILE_SIG_LEN, "signatureStart");
	stream->writeUint32(stepCounter, "stepCounter");
	stream->write(FILE_SIG_GAME_BUILT, FILE_SIG_LEN, "signatureBeforeTeams");

	///Save teams
	stream->writeEnterSection("teams");
	for (int i=0; i<mapHeader.getNumberOfTeams(); ++i)
	{
		stream->writeEnterSection(i);
		teams[i]->save(stream);
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	stream->write(FILE_SIG_GAME_TEAM, FILE_SIG_LEN, "signatureAfterTeams");


	///Save the map offset to the header, before we save the map
	///Then, save the map
	mapHeader.setMapOffset(stream->getPosition());
	map.save(stream);
	stream->write(FILE_SIG_GAME_MAP, FILE_SIG_LEN, "signatureAfterMap");

	///Save the players
	stream->writeEnterSection("players");
	for (int i=0; i<gameHeader.getNumberOfPlayers(); ++i)
	{
		stream->writeEnterSection(i);
		players[i]->save(stream);
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	stream->write(FILE_SIG_GAME_PLAYER, FILE_SIG_LEN, "signatureAfterPlayers");
	if (!fileIsAMap) {saveAI(stream);turretTargeting()->save(*this,stream);saveTeamStats(stream);saveHiring(stream);}

	// Save the old map script state
	sgslScript.save(stream, this);

	// This is the new map script system
	mapscript.encodeData(stream);

	///Save game objectives
	objectives.encodeData(stream);
	stream->writeText(missionBriefing, "briefing");
	gameHints.encodeData(stream);

	saveBuildProjects(stream);
	privateRandom(RandomDomain::GrowthJobs); // Initialize without drawing.
	stream->writeEnterSection("worldRandom");
	for (unsigned i = 0; i < WorldRandomStreams::Count; ++i)
	{
		stream->writeEnterSection(i);
		saveEntityRandom(stream, map.worldRandom.streams[i]);
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();
	if (!fileIsAMap)
	{
		std::ostringstream randomState;
		randomState.imbue(std::locale::classic());
		randomState << syncRandom;
		std::istringstream state(randomState.str());
		state.imbue(std::locale::classic());
		stream->writeEnterSection("randomState");
		for (unsigned i=0; i<MersenneTwister::state_size; ++i)
		{
			stream->writeEnterSection(i);
			Uint32 word;
			if (!(state >> word)) throw std::runtime_error("Invalid RNG state while saving");
			stream->writeUint32(word, "word");
			stream->writeLeaveSection();
		}

		stream->writeLeaveSection();
		map.saveRuntimeState(stream);
	}

	stream->writeEnterSection("scriptGenerations");
	stream->writeUint32(Team::MAX_COUNT, "teamSlots");
    if(binary)
    {
        Uint32 count=0;
        for(auto value:scriptGenerations) if(value) ++count;
        stream->writeUint32(count,"nonzero");
        for(unsigned i=0;i<scriptGenerations.size();++i) if(scriptGenerations[i])
        {
            stream->writeUint32(i,"index");
            stream->writeUint32(scriptGenerations[i],"value");
        }
    }
    else for (unsigned i = 0; i < scriptGenerations.size(); ++i)
	{
		stream->writeEnterSection(i);
		stream->writeUint32(scriptGenerations[i], "value");
		stream->writeLeaveSection();
	}
	stream->writeLeaveSection();

	Uint8 sha1[SHA1_BYTE_LEN];
	for(int i=0; i<SHA1_BYTE_LEN; ++i)
		sha1[i]=0;
	if (hashing)
	{
		dynamic_cast<GAGCore::BinaryOutputStream*>(stream)->finishSHA1(sha1);
	}
	if (deferredSHA1)
		deferredSHA1->end = stream->getPosition();
	mapHeader.setGameSHA1(sha1);

	///Overwrite the MapHeader. This is done after the map
	///offset has been set.
	if (stream->canSeek())
	{
		Uint32 position = stream->getPosition();
		stream->seekFromStart(mapHeaderOffset);
		mapHeader.save(stream);
		stream->seekFromStart(position);
	}

	stream->writeLeaveSection();

	// mapHeaderRestore's destructor restores the pre-save mapName and
	// isSavedGame on scope exit.
}

Uint32 Game::checkSum(std::vector<Uint32> *checkSumsVector, std::vector<Uint32> *checkSumsVectorForBuildings, std::vector<Uint32> *checkSumsVectorForUnits, bool heavy, ChecksumScheme scheme)
{
    const bool legacy152 = scheme == ChecksumScheme::Legacy152;
    // Explicit verification may join future work. Network checksums retain
    // their full live-map coverage without shortening worker deadlines.
    const bool includePending = heavy;
	Uint32 cs=0;

	Uint32 headerCs=mapHeader.checkSum(scheme);
	cs^=headerCs;
	if (checkSumsVector)
		checkSumsVector->push_back(headerCs);// [0]

	cs=rotr1(cs);

	Uint32 teamsCs=0;
	for (int i=0; i<mapHeader.getNumberOfTeams(); i++)
	{
		teamsCs^=teams[i]->checkSum(checkSumsVector, checkSumsVectorForBuildings, checkSumsVectorForUnits, scheme);
		teamsCs=rotr1(teamsCs);
		cs=rotr1(cs);
	}
	cs^=teamsCs;
	if (checkSumsVector)
		checkSumsVector->push_back(teamsCs);// [1+t*20]

	cs=rotr1(cs);

	Uint32 playersCs=0;
	for (int i=0; i<gameHeader.getNumberOfPlayers(); i++)
	{
		playersCs^=players[i]->checkSum(checkSumsVector);
		playersCs=rotr1(playersCs);
		cs=rotr1(cs);
	}
	cs^=playersCs;
	if (checkSumsVector)
		checkSumsVector->push_back(playersCs);// [2+t*20+p*2]

	cs=rotr1(cs);

	for (int i=0; i<gameHeader.getNumberOfPlayers(); i++)
	{
		if (players[i]->type==BasePlayer::P_IP)
		{
            // Full verification remains exhaustive. Remote clients add the
            // map-cell sweep periodically, rather than on every normal tick.
            heavy = heavy || legacy152 || SimulationChecksum::secondaryDue(stepCounter);
			break;
		}
	}
	Uint32 mapCs=map.checkSum(heavy, includePending, scheme);
	cs^=mapCs;
	if (checkSumsVector)
		checkSumsVector->push_back(mapCs);// [3+t*20+p*2]

	cs=rotr1(cs);

	Uint32 scriptCs=sgslScript.checkSum();
	if(mapscript.getMapScriptMode()==MapScript::JavaScript)
 {
  scriptCs ^= mapscript.checkSum();
  for(auto generation:scriptGenerations)scriptCs=(scriptCs^generation)*16777619u;
 }
	cs^=scriptCs;
	if (checkSumsVector)
		checkSumsVector->push_back(scriptCs);// [4+t*20+p*2]

    // Current protocol covers immutable behavior as well as mutable entities.
    // The explicit adapter exists only for pre-refactor replay/equivalence checks.
    if(!legacy152)
    {
        const auto catalogCs=unitCatalog().checksum();
        cs=rotr1(cs)^catalogCs;
        const auto statsCs=teamStatsChecksum(heavy && includePending);
        cs=rotr1(cs)^statsCs;
        if(checkSumsVector)checkSumsVector->push_back(statsCs);
        if(checkSumsVector)checkSumsVector->push_back(catalogCs);
    }
	return cs;
}
