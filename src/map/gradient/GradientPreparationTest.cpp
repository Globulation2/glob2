#include "field/OpenCLGradient.h"
#include <chrono>
#include "TerrainBuiltins.h"
#include "field/TerrainMovementCosts.h"
#include "field/PreparedTerrainCosts.h"
#include "ComputeTelemetry.h"
#include "gradient/MapRouting.h"
#include "field/GradientDeviceService.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "sim/snapshot/SnapshotStore.h"
#include "HeadlessGlobals.h"
#include "HeadlessGame.h"
#include "GradientFixture.h"
#include "LegacyPopulationOutput.h"
#include "MapInternal.h"
#include "gradient/GradientRuntime.h"
#include "gradient/DirectFlightDirection.h"
#include "gradient/GradientExecutionAudit.h"
#include "engine/sim/snapshot/WorldSnapshot.h"
#include <map>
#include <BinaryStream.h>
#include "Version.h"
#include <type_traits>
#include <nlohmann/json.hpp>
#include <TextStream.h>
#include <StreamBackend.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

namespace
{
// Deliberately retain the original scalar predicates as an independent oracle.
// In particular resource goals ignore terrain/buildings, and clearing goals
// also ignore immobile units. Reordering these predicates changes the game.
void scalarResource(Map &m, int team, int resource, int swim, Uint16 *out, bool markets)
{
	markets = markets && m.routing().marketsV2Enabled();
	const Uint32 mask = Team::teamNumberToMask(team);
    for (size_t i=0;i<m.size;++i)
    {
        if ((m.areaCells[i].forbidden&mask) || m.occupancyCells[i].immobileUnit!=IMMOBILE_UNIT_NONE)
            out[i]=GRADIENT_FORBIDDEN;
        else if (m.materialAmountAtSlot(i,resource)>0 && (!m.resourceVisibleToHarvest(i) || (m.fogOfWar[i]&mask)))
            out[i]=GRADIENT_AT_GOAL;
        else if (m.resourceBlocksGround(i)) out[i]=GRADIENT_FORBIDDEN;
        else if (m.occupancyCells[i].building!=NOGBID)
            out[i]=markets && m.routing().isStockedMarketTile(m.occupancyCells[i].building,team,resource) ? GRADIENT_AT_GOAL-5*GRADIENT_STEP : GRADIENT_FORBIDDEN;
        else if (swim==WATER_ONLY_CLASS ? !m.terrainPropertiesAt(i).swimmable : !m.terrainPropertiesAt(i).walkable && !(swim>0 && m.terrainPropertiesAt(i).swimmable))
            out[i]=GRADIENT_FORBIDDEN;
        else out[i]=GRADIENT_UNREACHABLE;
    }
}

void scalarClear(Map &m, int team, int swim, Uint16 *out)
{
	const Uint32 mask = Team::teamNumberToMask(team);
	for (size_t i = 0; i < m.size; ++i)
	{
				if (m.areaCells[i].forbidden & mask)
			out[i] = GRADIENT_FORBIDDEN;
		else if (m.isClearingTarget(i, mask, m.farmAreasEnabled()))
			out[i] = GRADIENT_AT_GOAL;
		else if (m.occupancyCells[i].immobileUnit != IMMOBILE_UNIT_NONE)
			out[i] = GRADIENT_FORBIDDEN;
		else if (m.resourceBlocksGround(i))
			out[i] = GRADIENT_FORBIDDEN;
		else if (m.occupancyCells[i].building != NOGBID)
			out[i] = GRADIENT_FORBIDDEN;
		else if ((swim==WATER_ONLY_CLASS ? !m.terrainPropertiesAt(i).swimmable : !m.terrainPropertiesAt(i).walkable && !(swim > 0 && m.terrainPropertiesAt(i).swimmable)))
			out[i] = GRADIENT_FORBIDDEN;
		else
			out[i] = GRADIENT_UNREACHABLE;
	}
}

void scalarGuard(Map &m, int team, int swim, Uint16 *out)
{
	const Uint32 mask = Team::teamNumberToMask(team);
	bool painted = false;
	for (size_t i = 0; i < m.size; ++i)
	{
				if (m.areaCells[i].forbidden & mask)
			out[i] = GRADIENT_FORBIDDEN;
		else if (m.occupancyCells[i].immobileUnit != IMMOBILE_UNIT_NONE)
			out[i] = GRADIENT_FORBIDDEN;
		else if (m.resourceBlocksGround(i))
			out[i] = GRADIENT_FORBIDDEN;
		else if (m.occupancyCells[i].building != NOGBID && ((1u << Building::GIDtoTeam(m.occupancyCells[i].building)) & m.game->teams[team]->allies))
			out[i] = GRADIENT_FORBIDDEN;
		else if ((swim==WATER_ONLY_CLASS ? !m.terrainPropertiesAt(i).swimmable : !m.terrainPropertiesAt(i).walkable && !(swim > 0 && m.terrainPropertiesAt(i).swimmable)))
			out[i] = GRADIENT_FORBIDDEN;
		else if (m.areaCells[i].guard & mask)
		{
			out[i] = GRADIENT_AT_GOAL;
			painted = true;
		}
		else
			out[i] = GRADIENT_UNREACHABLE;
	}
	// Crowding itself is unchanged: this oracle checks the seeded input and
	// whether crowding runs, while reusing the production crowding operation.
	if (painted && m.game->gameHeader.hasExperiment(ExperimentId::GuardAreaBalancing))
		m.routing().seedGuardAreaCrowding(team, out);
}

void requireSameField(const Map &map, const char *field,
	const std::vector<Uint16> &actual, const std::vector<Uint16> &expected)
{
	REQUIRE(actual.size() == expected.size());
	const auto mismatch = std::mismatch(actual.begin(), actual.end(), expected.begin());
	const size_t index = mismatch.first - actual.begin();
	// Report a cell and its two values instead of dumping an entire map buffer.
	if (index < actual.size())
	{
		INFO("Field: " << field);
		CAPTURE(index);
		const size_t x = index & map.wMask;
		const size_t y = index >> map.wDec;
		CAPTURE(x);
		CAPTURE(y);
		REQUIRE(actual[index] == expected[index]);
	}
}
}

static_assert(std::is_const_v<std::remove_reference_t<decltype(std::declval<Map &>().getTile(0, 0))>>);
static_assert(std::is_const_v<std::remove_reference_t<decltype(std::declval<Map &>().getResource(0, 0))>>);
static_assert(std::is_const_v<std::remove_reference_t<decltype(std::declval<Map &>().resourceState()[0])>>);

TEST_SUITE("GradientPreparation")
{
	TEST_CASE("map dimensions enforce power-of-two exponents before mutation")
    {
        glob2test::HeadlessGlobals globals;
        glob2test::HeadlessGame fixture({.wDec=6, .hDec=5, .teams=1, .discovered=true, .clearImmobile=true, .header=true});
        auto& map = fixture.game.map;
        CHECK(map.getW() == 64);
        CHECK(map.getH() == 32);
        for (auto dimensions : {std::pair{-1,5}, std::pair{6,-1}, std::pair{16,5}, std::pair{6,16}})
        {
            CHECK_THROWS_AS(map.setSize(dimensions.first, dimensions.second, GRASS), std::invalid_argument);
            CHECK(map.getW() == 64);
            CHECK(map.getH() == 32);
            CHECK(map.coordToIndex(-1,-1) == 64*32-1);
        }
    }

    TEST_CASE("material plane and cache keys retain legacy seven-class identity")
    {
        for (int team=0;team<Team::MAX_COUNT;++team)
            for (int material=0;material<int(MaterialSlotCount);++material)
                for (int swim=0;swim<LEGACY_SWIM_CLASS_COUNT;++swim)
                    for (bool market:{false,true}) {
                        const Uint16 legacy=((team*MaterialSlotCount+material)*LEGACY_SWIM_CLASS_COUNT+swim)*2+market;
                        CHECK(MapState::planeKey(team,material,swim,market)==legacy);
                        const auto decoded=MapState::decodePlaneKey(legacy);
                        CHECK(decoded.team==team); CHECK(decoded.resource==material); CHECK(decoded.swim==swim); CHECK(decoded.market==market);
                        if (material<int(MaterialCount))
                            for (int excluded:{-1,0,65534}) for (unsigned modes=0;modes<4;++modes) {
                                const Uint64 source=(Uint64(excluded+1)*Team::MAX_COUNT+team)*MaterialCount+material;
                                const auto oldKey=(source*LEGACY_SWIM_CLASS_COUNT+swim)*4+modes;
                                CHECK(MapState::materialFieldKey(excluded,team,material,swim,modes)==oldKey);
                                CHECK(MapState::materialFieldKey(excluded,team,material,WATER_ONLY_CLASS,modes)!=oldKey);
                            }
                    }
    }

	TEST_CASE("warm preparation keeps custom supplier unions exclusions penalties and overlays live")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=7, .hDec=7, .teams=2, .discovered=true, .clearImmobile=true, .loadDefaultRace=true, .header=true});
		auto& game=world.game; auto& m=game.map;
		auto catalog=nlohmann::json::parse(game.buildingsTypes.snapshotJson());
		const char* names[]={"inn","hospital","racetrack","swimmingpool"};
		for (int k=0;k<4;++k)
		{
			auto& spec=catalog["variants"][game.buildingsTypes.getFinishedTypeNum(names[k])];
			spec["properties"]["maxMaterial"][WHEAT]=20;
			auto& semantics=spec["semantics"];
			semantics["occupiesGround"]=k!=1;
			auto& market=semantics["market"];
			market["sharedStock"]=k>=2;
			market["suppliesStock"]=k!=1;
			market["suppliesDirectStock"]=k==1;
			market["suppliesStockExperiment"]="";
			market["suppliesStockMaterials"]={"food"};
			market["suppliesDirectStockMaterials"]={"food"};
			market["pickupPenalty"]=k+2;
		}
		game.buildingsTypes.loadSnapshotJson(catalog.dump()); game.configureBuildingCatalog();
		auto* unified=world.addBuilding(names[0],8,8);
		auto* direct=world.addBuilding(names[1],20,8);
		auto* shared=world.addBuilding(names[2],32,8);
		auto* consumer=world.addBuilding(names[3],44,8);
		REQUIRE(unified); REQUIRE(direct); REQUIRE(shared); REQUIRE(consumer);
		auto* foreign=world.addBuilding(names[0],56,8,0,1); REQUIRE(foreign);
		foreign->setMaterial(WHEAT, 10);
		unified->setMaterial(WHEAT, 10); direct->setMaterial(WHEAT, 10); shared->setMaterial(WHEAT, 10);
		auto& cache=m.routing().gradientRuntime->resourceSeeds;
		std::vector<Uint16> expected(m.size), actual(m.size);
		cache.allocationFailed=true;
		m.routing().seedMaterialGradient(0,WHEAT,0,expected.data(),true,consumer,3);
		cache.allocationFailed=false;
		for(int i=0;i<32;++i)m.routing().seedMaterialGradient(0,WHEAT,0,actual.data(),true,consumer,3);
		REQUIRE(cache.valid);
		requireSameField(m,"custom cached suppliers",actual,expected);
		CHECK(actual[m.coordToIndex(8,8)]==GRADIENT_AT_GOAL-2*GRADIENT_STEP);
		CHECK(actual[m.coordToIndex(20,8)]==GRADIENT_AT_GOAL-3*GRADIENT_STEP);
		CHECK(actual[m.coordToIndex(32,8)]==GRADIENT_FORBIDDEN);
		CHECK(actual[m.coordToIndex(44,8)]==GRADIENT_FORBIDDEN);
		CHECK(actual[m.coordToIndex(56,8)]==GRADIENT_FORBIDDEN);
		// Live stock changes must not wait for template invalidation.
		direct->setMaterial(WHEAT, 0);
		m.routing().seedMaterialGradient(0,WHEAT,0,actual.data(),true,consumer,3);
		CHECK(cache.valid);
		CHECK(actual[m.coordToIndex(20,8)]==GRADIENT_UNREACHABLE);
		direct->setMaterial(WHEAT, 10);
		m.addForbidden(20,8,0); m.markImmobileUnit(21,8,0);
		m.routing().seedMaterialGradient(0,WHEAT,0,actual.data(),true,consumer,3);
		CHECK(actual[m.coordToIndex(20,8)]==GRADIENT_FORBIDDEN);
		CHECK(actual[m.coordToIndex(21,8)]==GRADIENT_FORBIDDEN);
		m.routing().seedMaterialGradient(0,WOOD,0,actual.data(),true,consumer,3);
		CHECK(actual[m.coordToIndex(8,8)]==GRADIENT_FORBIDDEN);
		CHECK(actual[m.coordToIndex(20,9)]==GRADIENT_UNREACHABLE);
		// Mode selection remains independent, including overlay-only Direct mode.
		m.removeForbidden(20,8,0);
		m.routing().seedMaterialGradient(0,WHEAT,0,actual.data(),true,consumer,2);
		CHECK(actual[m.coordToIndex(8,8)]==GRADIENT_FORBIDDEN);
		CHECK(actual[m.coordToIndex(20,8)]==GRADIENT_AT_GOAL-3*GRADIENT_STEP);
	}


	TEST_CASE("supplier seed indexing rejects foreign and invalid building IDs in cached and direct fields")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=7, .hDec=7, .teams=Team::MAX_COUNT,
			.discovered=true, .clearImmobile=true, .header=true});
		auto& m=world.game.map;
		const int lastTeam=Team::MAX_COUNT-1;
		const std::array<Uint16,6> gids={Building::GIDfrom(0,0),
			Building::GIDfrom(Building::MAX_COUNT-1,0), Building::GIDfrom(0,lastTeam),
			Building::GIDfrom(Building::MAX_COUNT-1,lastTeam), Uint16(NOGBID-1), NOGBID};
		for (size_t i=0;i<gids.size();++i) m.setBuilding(4+int(i),4,1,1,gids[i]);
		std::array<Uint16,Building::MAX_COUNT> seeds{};
		seeds[0]=GRADIENT_AT_GOAL-2*GRADIENT_STEP;
		seeds.back()=GRADIENT_AT_GOAL-4*GRADIENT_STEP;
		std::vector<Uint16> direct(m.size),cached(m.size);
		for (int team:{0,lastTeam})
		{
			CAPTURE(team);
			m.routing().seedMaterialGradientDirect(team,WHEAT,0,direct.data(),seeds.data());
			for (int request=0;request<32;++request)
				m.routing().gradientRuntime->resourceSeeds.trySeed(m,team,WHEAT,0,cached.data(),seeds.data());
			REQUIRE(m.routing().gradientRuntime->resourceSeeds.valid);
			requireSameField(m,"supplier GID bounds",cached,direct);
			const int ownOffset=team==0 ? 0 : 2;
			const int otherOffset=team==0 ? 2 : 0;
			CHECK(cached[m.coordToIndex(4+ownOffset,4)]==seeds[0]);
			CHECK(cached[m.coordToIndex(5+ownOffset,4)]==seeds.back());
			CHECK(cached[m.coordToIndex(4+otherOffset,4)]==GRADIENT_FORBIDDEN);
			CHECK(cached[m.coordToIndex(5+otherOffset,4)]==GRADIENT_FORBIDDEN);
			CHECK(cached[m.coordToIndex(8,4)]==GRADIENT_FORBIDDEN);
			CHECK(cached[m.coordToIndex(9,4)]==GRADIENT_UNREACHABLE);
		}
	}

	TEST_CASE("resource cache tracks cell writes and falls back through mutation bursts")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=7, .hDec=7, .teams=Team::MAX_COUNT, .clearImmobile=true, .header=true});
		auto &m = world.game.map;
		auto &cache = m.routing().gradientRuntime->resourceSeeds;
		std::vector<Uint16> expected(m.size), actual(m.size);
		auto compare = [&](int phase) {
			for (int resource = 0; resource < int(MaterialCount); ++resource)
			{
				const int team = phase % Team::MAX_COUNT, swim = phase % SWIM_CLASS_COUNT;
				CAPTURE(team);
				CAPTURE(swim);
				CAPTURE(resource);
				scalarResource(m, team, resource, swim, expected.data(), false);
				m.routing().seedMaterialGradient(team, resource, swim, actual.data(), false);
				requireSameField(m, "tracked resource", actual, expected);
				m.routing().seedMaterialGradientDirect(team, resource, swim, actual.data(), nullptr);
				requireSameField(m, "direct resource", actual, expected);
			}
		};
		compare(0);
		compare(1);
		REQUIRE(cache.valid);
		CHECK(cache.allocatedBytes() <= 24 * m.size);
		CHECK(cache.allocatedBytes() <= 32 * 1024 * 1024);
		for (int phase = 0; phase < 160; ++phase)
		{
			CAPTURE(phase);
			const size_t index = (phase * 7919u) % m.size;
			const int x = index & m.wMask, y = index >> m.wDec;
			switch (phase % 10)
			{
			case 0: m.replaceResource(index, Resource{WHEAT, 0, 1, 0}); break;
			case 1: m.paintCell(index, WATER); break;
			case 2: m.setBuilding(x, y, 1, 1, 42); break;
			case 3: m.markImmobileUnit(x, y, 0); break;
			case 4: m.addForbidden(x, y, phase % Team::MAX_COUNT); break;
			case 5: m.replaceResource(index, Resource{WOOD, 0, 1, 0}); m.decResource(x, y); break;
			case 6: m.paintCell(index, GRASS); m.incResourceByIndex(x, y, WHEAT, 0); break;
			case 7: m.setResourceByIndex(x, y, WHEAT, 0); m.setNoResource(x, y, 0); break;
			case 8: m.clearImmobileUnit(x, y); m.removeForbidden(x, y, phase % Team::MAX_COUNT); break;
			case 9:
			{
				auto cell = m.getTile(index);
				cell.forbidden ^= Team::teamNumberToMask(phase % Team::MAX_COUNT);
				cell.resource = {STONE, 0, 1, 0};
				cell.building = NOGBID;
				m.replaceTile(index, cell);
				break;
			}
			}
			compare(phase);
		}
		// Publish each occupied state before removing it. Creating and deleting
		// between preparations alone would not detect a missing removal notice.
		const size_t at = m.coordToIndex(11, 11);
		m.replaceTile(at, Tile{});
		m.paintCell(at, GRASS);
		m.clearImmobileUnit(11, 11);
		m.replaceResource(at, Resource{WHEAT, 0, 1, 0});
		compare(0);
		m.decResource(11, 11);
		compare(0);
		m.incResourceByIndex(11, 11, WHEAT, 0);
		compare(0);
		m.setNoResource(11, 11, 0);
		compare(0);
		m.setBuilding(11, 11, 1, 1, 42);
		compare(0);
		m.setBuilding(11, 11, 1, 1, NOGBID);
		compare(0);
		m.markImmobileUnit(11, 11, 0);
		compare(0);
		m.clearImmobileUnit(11, 11);
		compare(0);
		m.addForbidden(11, 11, 0);
		compare(0);
		m.removeForbidden(11, 11, 0);
		compare(0);
		m.replaceResource(at, Resource{WHEAT, 0, 1, 0});
		compare(0);
		m.paintCell(at, WATER);
		compare(0);
		m.removeUnallowedResources(11, 11, 1, 1);
		compare(0);
		// Repeated edits to one cell must not fill the deduplicated queue.
		for (int i = 0; i < 1024; ++i)
			m.setAreaMask(0, &Tile::forbidden, i & 1);
		CHECK(cache.valid);
		compare(0);
		// Reads and amount-only changes are irrelevant to seed contents.
		(void)m.getTile(0);
		(void)m.getResource(0);
		(void)m.resourceState();
		m.setResourceAmount(0, 2);
		m.setResourcesGrow(0, 0, 255);
		CHECK(m.getTile(0).canResourcesGrow == 255);
		CHECK(cache.changes == 0);
		for (size_t i = 0; i <= m.size / 64; ++i)
			m.setAreaMask(i, &Tile::forbidden, m.getTile(i).forbidden ^ 1);
		CHECK_FALSE(cache.valid);
		for (int phase = 0; phase < 4; ++phase) compare(phase);
		CHECK(cache.valid);
		// Bulk reset frees the cache; enough subsequent requests rebuild it.
		m.setSize(8, 8, WATER);
		expected.resize(m.size);
		actual.resize(m.size);
		REQUIRE_FALSE(cache.storage);
		compare(0);
		compare(1);
		CHECK(cache.valid);
		m.setSize(6, 6, GRASS);
		expected.resize(m.size);
		actual.resize(m.size);
		for (int phase = 0; phase < 4; ++phase) compare(phase);
		CHECK_FALSE(cache.storage);
	}

	TEST_CASE("cached natural goals follow immobile occupancy and live overlays")
	{
		glob2test::HeadlessGlobals globals;
		int hiddenResource = -1;
		for (int resource = 0; resource < 8; ++resource)
			if (ResourceRegistry::builtins()->properties(static_cast<ResourceId>(resource)).visibleToHarvest)
			{
				hiddenResource = resource;
				break;
			}
		REQUIRE(hiddenResource >= 0);
		for (const int wDec : {5, 7})
		{
			CAPTURE(wDec);
			glob2test::HeadlessGame world({.wDec=wDec, .hDec=wDec, .teams=2, .clearImmobile=true, .header=true});
			auto &m = world.game.map;
			auto &cache = m.routing().gradientRuntime->resourceSeeds;
			const int x = 10, y = 10;
			const size_t at = m.coordToIndex(x, y);
			const Uint32 mask = Team::teamNumberToMask(0);
			std::vector<Uint16> expected(m.size), actual(m.size);
			m.replaceTile(at, Tile{});
			m.paintCell(at, GRASS);
			m.clearImmobileUnit(x, y);
			m.fogOfWar[at] = mask;
			m.replaceResource(at, Resource{WHEAT, 0, 1, 0});
			auto compare = [&](int checkedResource, Uint16 checkedValue) {
				for (const int swim : {0, 3})
					for (const int resource : {int(WHEAT), int(WOOD), hiddenResource})
					{
						CAPTURE(swim);
						CAPTURE(resource);
						scalarResource(m, 0, resource, swim, expected.data(), false);
						m.routing().seedMaterialGradient(0, resource, swim, actual.data(), false);
						requireSameField(m, "occupied natural goal", actual, expected);
						if (resource == checkedResource) CHECK(actual[at] == checkedValue);
						m.routing().seedMaterialGradientDirect(0, resource, swim, actual.data(), nullptr);
						requireSameField(m, "direct occupied natural goal", actual, expected);
					}
			};
			auto warm = [&] {
				for (int i = 0; i < 32; ++i)
					m.routing().seedMaterialGradient(0, WHEAT, 0, actual.data(), false);
				CHECK(cache.valid == (wDec == 7));
			};
			warm();
			const auto bytes = cache.allocatedBytes();
			compare(WHEAT, GRADIENT_AT_GOAL);
			m.markImmobileUnit(x, y, 0);
			compare(WHEAT, GRADIENT_FORBIDDEN);
			m.clearImmobileUnit(x, y);
			compare(WHEAT, GRADIENT_AT_GOAL);
			m.markImmobileUnit(x, y, 1);
			compare(WHEAT, GRADIENT_FORBIDDEN);
			m.replaceResource(at, Resource{WOOD, 0, 1, 0});
			compare(WOOD, GRADIENT_FORBIDDEN);
			m.clearImmobileUnit(x, y);
			compare(WOOD, GRADIENT_AT_GOAL);
			m.markImmobileUnit(x, y, 0);
			m.replaceResource(at, Resource{});
			compare(WOOD, GRADIENT_FORBIDDEN);
			m.clearImmobileUnit(x, y);
			compare(WOOD, GRADIENT_UNREACHABLE);
			// Coalesced resource/occupancy edits use the final effective goal type.
			m.replaceResource(at, Resource{WHEAT, 0, 1, 0});
			m.markImmobileUnit(x, y, 0);
			m.replaceResource(at, Resource{WOOD, 0, 1, 0});
			m.clearImmobileUnit(x, y);
			m.markImmobileUnit(x, y, 1);
			compare(WOOD, GRADIENT_FORBIDDEN);
			m.clearImmobileUnit(x, y);
			compare(WOOD, GRADIENT_AT_GOAL);
			// A coalesced removal must clear a previously published resource bit,
			// even when the final cell is empty and unoccupied again.
			m.replaceResource(at, Resource{});
			m.markImmobileUnit(x, y, 0);
			m.clearImmobileUnit(x, y);
			compare(WOOD, GRADIENT_UNREACHABLE);
			// Empty-cell occupancy still updates base passability without a goal.
			m.markImmobileUnit(x, y, 0);
			compare(WOOD, GRADIENT_FORBIDDEN);
			m.clearImmobileUnit(x, y);
			compare(WOOD, GRADIENT_UNREACHABLE);
			// Goals still override terrain/buildings, with fog live and paint last.
			m.replaceResource(at, Resource{static_cast<Uint8>(hiddenResource), 0, 1, 0});
			m.paintCell(at, WATER);
			m.setBuilding(x, y, 1, 1, 42);
			m.fogOfWar[at] = 0;
			compare(hiddenResource, GRADIENT_FORBIDDEN);
			m.fogOfWar[at] = mask;
			compare(hiddenResource, GRADIENT_AT_GOAL);
			m.addForbidden(x, y, 0);
			compare(hiddenResource, GRADIENT_FORBIDDEN);
			m.removeForbidden(x, y, 0);
			compare(hiddenResource, GRADIENT_AT_GOAL);
			m.markImmobileUnit(x, y, 0);
			compare(hiddenResource, GRADIENT_FORBIDDEN);
			cache.invalidate();
			warm();
			compare(hiddenResource, GRADIENT_FORBIDDEN);
			m.clearImmobileUnit(x, y);
			compare(hiddenResource, GRADIENT_AT_GOAL);
            // The first appearances of wood and the hidden material each add
            // lazy ground goal bitsets; air storage remains dormant until queried.
            // occupancy churn, invalidation and rebuild must allocate nothing.
            const auto warmedBytes=cache.allocatedBytes();
            const auto goalBytes=((m.size+63)/64)*sizeof(Uint64);
            CHECK(warmedBytes==bytes+(wDec==7 ? 2*goalBytes : 0));
			if (wDec == 7)
			{
				// A burst exceeds the existing dirty bound; fallback and rebuild
				// must both preserve blocked resource membership.
				for (size_t i = 0; i <= m.size / 64; ++i)
				{
					m.replaceResource(i, Resource{WHEAT, 0, 1, 0});
					m.markImmobileUnit(i & m.wMask, i >> m.wDec, 0);
				}
				REQUIRE_FALSE(cache.valid);
				compare(hiddenResource, GRADIENT_AT_GOAL);
				warm();
				compare(hiddenResource, GRADIENT_AT_GOAL);
				for (size_t i = 0; i <= m.size / 64; ++i)
					m.clearImmobileUnit(i & m.wMask, i >> m.wDec);
				REQUIRE_FALSE(cache.valid);
				compare(hiddenResource, GRADIENT_AT_GOAL);
				warm();
				compare(hiddenResource, GRADIENT_AT_GOAL);
				CHECK(cache.allocatedBytes() == warmedBytes);
			}
		}
	}

	TEST_CASE("concurrent preparation owns buffers and serializes dirty cache refresh")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=7, .hDec=7, .teams=2, .clearImmobile=true, .header=true});
		auto &m = world.game.map;
		std::vector<Uint16> expected(m.size);
		for (int pass = 0; pass < 16; ++pass)
			m.routing().seedMaterialGradient(0, WHEAT, 0, expected.data(), false);
		REQUIRE(m.routing().gradientRuntime->resourceSeeds.valid);
		m.replaceResource(0, Resource{WHEAT, 0, 1, 0});
		m.paintCell(1, WATER);
		m.addForbidden(0, 0, 1);
		std::vector<std::vector<Uint16>> outputs(16, std::vector<Uint16>(m.size));
		m.configureCompute(4);
		m.computeExecutor().run(outputs.size(), [&](size_t job) {
			m.routing().seedMaterialGradient(job % 2, job % MaterialCount, job % SWIM_CLASS_COUNT,
				outputs[job].data(), false);
		});
		for (size_t job = 0; job < outputs.size(); ++job)
		{
			CAPTURE(job);
			scalarResource(m, job % 2, job % MaterialCount, job % SWIM_CLASS_COUNT, expected.data(), false);
			requireSameField(m, "concurrent preparation", outputs[job], expected);
		}
	}

	TEST_CASE("custom terrain and registry replacement preserve cached and direct seeds")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=7, .hDec=7, .clearImmobile=true, .header=true});
		auto &m = world.game.map;
		auto importTerrain = [&](std::string_view definitions) {
			// Detached maps are the existing pre-match authoring interface.
			m.game = nullptr;
			m.importTerrainDefinitions(definitions);
			m.setGame(&world.game);
		};
		importTerrain(R"({"schemaVersion":1,"terrains":[{"key":"test:seed","name":"Seed terrain","base":"grass","appearance":"sand","properties":{"walkable":false,"swimmable":true}}]})");
		const auto terrain = *m.terrainRegistry().find("test:seed");
		m.paintCell(0, terrain);
		m.replaceResource(1, Resource{WHEAT, 0, 1, 0});
		m.paintCell(1, terrain);
		m.addFarmArea(1, 0, 0);
		world.game.gameHeader.getExperiments().set(ExperimentId::FarmAreas, true);
		std::vector<Uint16> expected(m.size), actual(m.size);
		for (int phase = 0; phase < 2; ++phase)
		{
			for (int pass = 0; pass < 24; ++pass)
			{
				const int swim = pass % SWIM_CLASS_COUNT, resource = pass % MaterialCount;
				scalarResource(m, 0, resource, swim, expected.data(), false);
				m.routing().seedMaterialGradient(0, resource, swim, actual.data(), false);
				requireSameField(m, "custom cached terrain", actual, expected);
				m.routing().seedMaterialGradientDirect(0, resource, swim, actual.data(), nullptr);
				requireSameField(m, "custom direct terrain", actual, expected);
				scalarClear(m, 0, swim, expected.data());
				m.routing().seedClearAreasGradient(0, swim, actual.data());
				requireSameField(m, "custom clearing terrain", actual, expected);
			}
			REQUIRE(m.routing().gradientRuntime->resourceSeeds.valid);
			if (!phase)
			{
				importTerrain(R"({"schemaVersion":1,"terrains":[{"key":"test:seed","name":"Seed terrain","base":"water","appearance":"sand","properties":{"walkable":true,"swimmable":false}}]})");
				CHECK_FALSE(m.routing().gradientRuntime->resourceSeeds.valid);
			}
		}
	}

	TEST_CASE("optional cache storage can be unavailable or over budget")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=7, .hDec=7, .clearImmobile=true, .header=true});
		auto &m = world.game.map;
		auto &cache = m.routing().gradientRuntime->resourceSeeds;
		// Exercise the permanent fallback state without exhausting process memory.
		cache.allocationFailed = true;
		m.replaceResource(0, Resource{WHEAT, 0, 1, 0});
		std::vector<Uint16> expected(m.size), actual(m.size);
		for (int pass = 0; pass < 24; ++pass)
		{
			scalarResource(m, 0, WHEAT, pass % SWIM_CLASS_COUNT, expected.data(), false);
			m.routing().seedMaterialGradient(0, WHEAT, pass % SWIM_CLASS_COUNT, actual.data(), false);
			requireSameField(m, "unavailable cache", actual, expected);
		}
		CHECK_FALSE(cache.storage);
		// A 2048-square map exceeds the conservative 16-byte/cell gate.
		m.setSize(11, 11, GRASS);
		actual.resize(m.size);
		m.routing().seedMaterialGradient(0, WHEAT, 0, actual.data(), false);
		CHECK_FALSE(cache.storage);
		CHECK(std::all_of(actual.begin(), actual.end(), [](Uint16 value) {
			return value == GRADIENT_UNREACHABLE;
		}));
	}

	TEST_CASE("seed cells match scalar predicates across policies and changing overlays")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=8, .hDec=8, .teams=2, .clearImmobile=true, .loadDefaultRace=true, .header=true});
		auto &m = world.game.map;
		auto *market0 = world.addBuilding("market", 2, 2);
		auto *market1 = world.addBuilding("market", 8, 8, 0, 1);
		REQUIRE(market0);
		REQUIRE(market1);
		REQUIRE(world.addUnit(WARRIOR, 32, 32));
		REQUIRE(world.addUnit(WARRIOR, 33, 33, 1));
		// Cartesian product, including deliberately overlapping goals/blockers.
		size_t i = 0;
		// One terrain per distinct property profile keeps the product inside the map;
		// group members share a profile and therefore the same seed policy.
		for (unsigned terrain=0; terrain<TERRAIN_COUNT; ++terrain)
		{
			bool firstOfProfile = true;
			for (unsigned earlier=0; earlier<terrain; ++earlier)
				if (m.terrainRegistry().propertyIndex(static_cast<TerrainType>(earlier)) == m.terrainRegistry().propertyIndex(static_cast<TerrainType>(terrain)))
					firstOfProfile = false;
			if (!firstOfProfile) continue;
				for (int resource=0; resource<=8; ++resource)
		for (unsigned forbidden=0; forbidden<4; ++forbidden)
		for (unsigned immobile=0; immobile<2; ++immobile)
		for (unsigned building=0; building<3; ++building)
		for (unsigned area=0; area<4; ++area)
		for (unsigned fog=0; fog<4; ++fog, ++i)
		{
			REQUIRE(i < m.size);

			m.paintCell(i, static_cast<TerrainType>(terrain));
			m.resourceCells[i].resource.type = resource == 8 ? NO_RES_TYPE : resource;
            m.resourceCells[i].resource.amount = resource == 8 ? 0 : 1;
			m.areaCells[i].forbidden = forbidden;
			m.occupancyCells[i].immobileUnit = immobile ? 0 : IMMOBILE_UNIT_NONE;
			m.occupancyCells[i].building = building == 0 ? NOGBID : building == 1 ? market0->gid : market1->gid;
			m.areaCells[i].clear = area;
			m.areaCells[i].farm = area ^ 3;
			m.areaCells[i].guard = area;
			m.fogOfWarA[i] = fog;
			m.fogOfWarB[i] = fog ^ 3;
		}
		}
		std::vector<Uint16> expected(m.size), actual(m.size);
		for (unsigned threads : {1, 2, 4})
		{
			m.configureCompute(threads);
			REQUIRE(m.computeExecutor().threadCount()==(GAGCore::ThreadSupport::available ? threads : 1u));
			for (int phase=0; phase<4; ++phase)
			{
				world.game.gameHeader.getExperiments().set(ExperimentId::FarmAreas, phase & 1);
				world.game.gameHeader.getExperiments().set(ExperimentId::MarketsV2, phase & 2);
				world.game.gameHeader.getExperiments().set(ExperimentId::GuardAreaBalancing, phase & 1);
				world.game.configureBuildingCatalog();
				m.fogOfWar = phase & 1 ? m.fogOfWarB.data() : m.fogOfWarA.data();
				world.game.teams[0]->allies = phase & 1 ? 3 : 1;
				for (int r=0; r<int(MaterialCount); ++r)
				{
					market0->setMaterial(r, phase & 1 ? 0 : 10);
					market1->setMaterial(r, phase & 1 ? 10 : 0);
				}
				for (int team=0; team<2; ++team)
				for (int swim=0; swim<SWIM_CLASS_COUNT; ++swim)
				{
					CAPTURE(threads);
					CAPTURE(phase);
					CAPTURE(team);
					CAPTURE(swim);
					for (int resource=0; resource<int(MaterialCount); ++resource)
					for (bool markets : {false, true})
					{
						CAPTURE(resource);
						CAPTURE(markets);
						scalarResource(m, team, resource, swim, expected.data(), markets);
						m.routing().seedMaterialGradient(team, resource, swim, actual.data(), markets);
						requireSameField(m, "resource", actual, expected);
						std::array<Uint16, Building::MAX_COUNT> supplierSeeds{};
						if (markets && m.routing().marketsV2Enabled())
							for (const auto* b : world.game.teams[team]->stockSuppliers)
								if (m.routing().isStockedMarketTile(b->gid, team, resource))
									supplierSeeds[Building::GIDtoID(b->gid)] = (GRADIENT_AT_GOAL - 5 * GRADIENT_STEP);
						m.routing().seedMaterialGradientDirect(team, resource, swim, actual.data(),
							markets && m.routing().marketsV2Enabled() ? supplierSeeds.data() : nullptr);
						requireSameField(m, "direct resource", actual, expected);
					}
					scalarClear(m, team, swim, expected.data());
					m.routing().seedClearAreasGradient(team, swim, actual.data());
					requireSameField(m, "clearing", actual, expected);
					scalarGuard(m, team, swim, expected.data());
					m.routing().seedGuardAreasGradient(team, swim, actual.data());
					requireSameField(m, "guard", actual, expected);
				}
			}
		}
	}

	TEST_CASE("all supported team masks match the scalar fields")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.teams=Team::MAX_COUNT, .clearImmobile=true, .header=true});
		auto &m = world.game.map;
		world.game.gameHeader.getExperiments().set(ExperimentId::FarmAreas, true);
		for (size_t i=0; i<m.size; ++i)
		{

			const Uint32 mask = Team::teamNumberToMask(i % Team::MAX_COUNT);
			m.paintCell(i, static_cast<TerrainType>(i % TERRAIN_COUNT));
			m.resourceCells[i].resource.type = i % (8 + 1) == 8 ? NO_RES_TYPE : i % (8 + 1);
            m.resourceCells[i].resource.amount = m.resourceCells[i].resource.type==NO_RES_TYPE ? 0 : 1;
			m.areaCells[i].forbidden = i & 1 ? mask : ~mask;
			m.areaCells[i].clear = i & 2 ? mask : 0;
			m.areaCells[i].farm = i & 4 ? mask : 0;
			m.fogOfWar[i] = i & 8 ? mask : ~mask;
		}
		std::vector<Uint16> expected(m.size), actual(m.size);
		for (int team=0; team<Team::MAX_COUNT; ++team)
		for (int swim=0; swim<SWIM_CLASS_COUNT; ++swim)
		{
			CAPTURE(team);
			CAPTURE(swim);
			for (int resource=0; resource<int(MaterialCount); ++resource)
			{
				CAPTURE(resource);
				scalarResource(m, team, resource, swim, expected.data(), false);
				m.routing().seedMaterialGradient(team, resource, swim, actual.data(), false);
				requireSameField(m, "resource", actual, expected);
			}
			scalarClear(m, team, swim, expected.data());
			m.routing().seedClearAreasGradient(team, swim, actual.data());
			requireSameField(m, "clearing", actual, expected);
		}
	}

	TEST_CASE("explicit clearing overrides farm crop protection but never forbidden paint")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.clearImmobile=true, .header=true});
		auto &m = world.game.map;
		const Uint32 teamMask = Team::teamNumberToMask(0);
		std::vector<Uint16> actual(m.size);
		for (TerrainType terrain : {GRASS, WATER})
		{
			CAPTURE(terrain);
			m.paintCell(0, terrain);
			m.resourceCells[0].resource.type = terrainProperties(terrain).farmMaterial;
			REQUIRE(m.resourcePropertiesByIndex(m.resourceCells[0].resource.type).clearable);
			m.areaCells[0].farm = teamMask;
			m.occupancyCells[0].building = 42;
			m.occupancyCells[0].immobileUnit = 0;
			for (bool farming : {false, true})
			{
				CAPTURE(farming);
				world.game.gameHeader.getExperiments().set(ExperimentId::FarmAreas, farming);
				m.areaCells[0].forbidden = 0;
				m.areaCells[0].clear = 0;
				m.routing().seedClearAreasGradient(0, 0, actual.data());
				REQUIRE(actual[0] == GRADIENT_FORBIDDEN);

				// Explicit clearing wins even on water and an occupied cell.
				m.areaCells[0].clear = teamMask;
				m.routing().seedClearAreasGradient(0, 0, actual.data());
				REQUIRE(actual[0] == GRADIENT_AT_GOAL);

				m.areaCells[0].forbidden = teamMask;
				m.routing().seedClearAreasGradient(0, 0, actual.data());
				REQUIRE(actual[0] == GRADIENT_FORBIDDEN);
			}
		}
	}

	TEST_CASE("mutation and reset boundaries use current state")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=6, .hDec=6, .teams=2, .clearImmobile=true, .header=true});
		auto &m = world.game.map;
		for (int phase=0; phase<12; ++phase)
		{
			CAPTURE(phase);
			if (phase == 8)
				m.setSize(7, 7, WATER);
			m.setResourceByIndex(20, 20, phase % MaterialCount, 0);
			if (phase & 1)
				m.replaceResource(20, 20, Resource{});
			m.setBuilding(21, 20, 1, 1, phase & 1 ? NOGBID : 42);
			if (phase & 1)
				m.markImmobileUnit(22, 20, 0);
			else
				m.clearImmobileUnit(22, 20);
			m.addClearArea(20, 20, phase % 2);
			m.addForbidden(22, 20, phase % 2);
			std::vector<Uint16> expected(m.size), actual(m.size);
			for (int swim=0; swim<SWIM_CLASS_COUNT; ++swim)
			{
				CAPTURE(swim);
				scalarResource(m, 0, WHEAT, swim, expected.data(), false);
				m.routing().seedMaterialGradient(0, WHEAT, swim, actual.data(), false);
				requireSameField(m, "resource", actual, expected);
				scalarClear(m, 0, swim, expected.data());
				m.routing().seedClearAreasGradient(0, swim, actual.data());
				requireSameField(m, "clearing", actual, expected);
			}
		}
	}

	TEST_CASE("concurrent lazy requests publish one complete resource field")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::HeadlessGame world({.wDec=7, .hDec=7, .teams=2, .clearImmobile=true, .header=true});
		auto &m = world.game.map;
		for (int resource=0; resource<3; ++resource)
			m.setResourceByIndex(20 + resource, 20, resource, 0);
		std::vector<Uint16> warmup(m.size);
		for (int i = 0; i < 16; ++i) m.routing().seedMaterialGradient(0, WHEAT, 0, warmup.data(), false);
		REQUIRE(m.routing().gradientRuntime->resourceSeeds.valid);
		for (unsigned workers : {0, 1, 2})
		{
			CAPTURE(workers);
			// Isolate this request's capture-to-publication delay from warm FIFO
			// refreshes left queued by the previous parameter iteration.
			m.routing().resetGradientPipeline();
			// Use an unallocated field for every worker count.
			const int resource = workers;
			REQUIRE(m.routing().materialGradients[0][resource][0] == nullptr);
			std::vector<Uint16> expected(m.size);
			scalarResource(m, 0, resource, 0, expected.data(), false);
			m.routing().propagateGradient(expected.data(), 0);
			m.routing().configureGradientPipeline(workers, 8);
			m.configureCompute(4);
			std::vector<const Uint16 *> requests(8);
			m.computeExecutor().run(requests.size(), [&](size_t j) {
				requests[j] = m.routing().getMaterialGradientSlot(0, resource, MovementAccess::Land);
			});
            for (const auto* field:requests) REQUIRE(field==nullptr);
            REQUIRE(m.routing().gradientRuntime->fieldRequests.empty());
            // Private worker reads cannot enroll owner requests. Demand enters at
            // the completed-world boundary and remains absent through K-1 advances.
            REQUIRE(m.routing().getMaterialGradientSlot(0,resource,MovementAccess::Land)==nullptr);
            REQUIRE(m.routing().gradientRuntime->fieldRequests.size()==1);
            m.routing().advanceGradientPipeline();
            m.routing().stagePeriodicGradientPreparation();
            m.game->snapshotStore().invalidateBoundary();
            m.routing().preparePendingGradient(m.game->snapshotStore().captureBoundary(*m.game));
            for (unsigned i=1;i<8;++i) {
                m.routing().advanceGradientPipeline();
                REQUIRE(m.routing().lookupMaterialGradientSlot(0,resource,MovementAccess::Land)==nullptr);
            }
            m.routing().advanceGradientPipeline();
            const auto* published=m.routing().lookupMaterialGradientSlot(0,resource,MovementAccess::Land);
            REQUIRE(published!=nullptr);
            requireSameField(m,"delayed resource",std::vector<Uint16>(published,published+m.size),expected);
		}
	}
}

TEST_SUITE("GradientPreparation")
{
TEST_CASE("compound passable material goals track depletion visibility and overlapping suppliers")
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=7,.hDec=7,.teams=2,.clearImmobile=true,.header=true});
    auto& map=world.game.map;
    using Json=nlohmann::json;
    auto source=Json::parse(map.resourceRegistry().serialize())["resources"][1];
    source["key"]="mixed-visible";
    source["properties"]["blocksGround"]=false;
    source["properties"]["visibleToHarvest"]=true;
    source["properties"]["persistsWhenEmpty"]=true;
    source["yields"]["wood"]={{"capacity",5},{"initial",2},{"growthRate",196608},{"consumption","one"}};
    auto hidden=source;
    hidden["key"]="mixed-always";
    hidden["properties"]["visibleToHarvest"]=false;
    map.installResourceDefinitions(Json{{"schemaVersion",1},{"resources",Json::array({source,hidden})}}.dump());
    const auto first=resourceIndex(*map.resourceRegistry().find("mixed-visible"));
    const auto second=resourceIndex(*map.resourceRegistry().find("mixed-always"));
    REQUIRE(map.incResourceByIndex(10,10,first,0));
    REQUIRE(map.incResourceByIndex(11,10,second,0));
    const auto a=map.coordToIndex(10,10), b=map.coordToIndex(11,10);
    map.fogOfWar[a]=map.fogOfWar[b]=0;
    std::vector<Uint16> direct(map.size),cached(map.size);
    gradient_preparation::MaterialSeedCache snapshotCache;
    auto compare=[&](int material) {
        // Seed membership, including visibility and depletion, must agree
        // across direct, cached and immutable-snapshot preparation paths.
        map.routing().seedMaterialGradientDirect(0,material,0,direct.data(),nullptr);
        for (int repeat=0;repeat<32;++repeat) map.routing().seedMaterialGradient(0,material,0,cached.data(),false);
        REQUIRE(map.routing().gradientRuntime->resourceSeeds.valid);
        requireSameField(map,"compound source",cached,direct);
        gradient_preparation::Request request{gradient_preparation::Kind::Materials,0,material,0};
        auto snapshot=SimulationSnapshot::capture(world.game,SimulationSnapshot::captureCatalog(world.game),SimulationSnapshot::Simulation);
        std::uint64_t goalCount=0;
        REQUIRE(snapshotCache.trySeed(snapshot,0,material,0,cached.data(),nullptr,&goalCount));
        CHECK(goalCount==std::uint64_t(std::count(direct.begin(),direct.end(),GRADIENT_AT_GOAL)));
        requireSameField(map,"compound snapshot cache",cached,direct);
    };
    compare(int(MaterialId::Food));
    CHECK(cached[a]==GRADIENT_UNREACHABLE);
    CHECK(cached[b]==GRADIENT_AT_GOAL);
    map.fogOfWar[a]=Team::teamNumberToMask(0);
    compare(int(MaterialId::Wood));
    CHECK(cached[a]==GRADIENT_AT_GOAL);
    map.setMaterialAmount(a,MaterialId::Wood,0);
    compare(int(MaterialId::Wood));
    CHECK(cached[a]==GRADIENT_UNREACHABLE);
    compare(int(MaterialId::Food));
    CHECK(cached[a]==GRADIENT_AT_GOAL);
    map.setMaterialAmount(a,MaterialId::Food,0);
    compare(int(MaterialId::Food));
    CHECK(cached[a]==GRADIENT_UNREACHABLE);
    REQUIRE(map.growResourceStock(a));
    compare(int(MaterialId::Food));
    CHECK(cached[a]==GRADIENT_AT_GOAL);
    // A passable natural source can overlap a building. Natural goals take
    // precedence over supplier prices in both kernels.
    const auto building=Building::GIDfrom(0,0);
    map.setBuilding(10,10,1,1,building);
    std::array<Uint16,Building::MAX_COUNT> supplierSeeds{};
    supplierSeeds[0]=GRADIENT_AT_GOAL-4*GRADIENT_STEP;
    map.routing().seedMaterialGradientDirect(0,int(MaterialId::Food),0,direct.data(),supplierSeeds.data());
    REQUIRE(map.routing().gradientRuntime->resourceSeeds.trySeed(map,0,int(MaterialId::Food),0,cached.data(),supplierSeeds.data()));
    requireSameField(map,"natural and building source overlap",cached,direct);
    CHECK(cached[a]==GRADIENT_AT_GOAL);
    map.addForbidden(10,10,0);
    REQUIRE(map.routing().gradientRuntime->resourceSeeds.trySeed(map,0,int(MaterialId::Food),0,cached.data(),supplierSeeds.data()));
    CHECK(cached[a]==GRADIENT_FORBIDDEN);
}
}

TEST_SUITE("RuntimeResources")
{
TEST_CASE("legacy pending natural publication can be saved before any movement query")
{
    glob2test::HeadlessGlobals globals;
    for (bool text : {false,true}) {
        glob2test::HeadlessGame original({.wDec=6,.hDec=6,.header=true});
        auto& map=original.game.map;
        map.setResourceByIndex(20,20,WHEAT,10);
        glob2test::LegacyPopulationOutput::primeMaterialGradient(map,0,WHEAT,0);
        const auto* field=map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land);
        REQUIRE(field);
        map.routing().configureGradientPipeline(0,2);
        auto data=std::make_unique<Uint16[]>(map.size);
        std::copy_n(field,map.size,data.get());
        // Legacy pending jobs retain their logical identity but have unknown
        // capture history. Publication must not fabricate known observations.
        map.routing().gradientRuntime->adaptive={};
        const GradientFieldKey key{GradientFieldFamily::Materials,0,0,WHEAT};
        map.routing().gradientRuntime->pipeline.restoreCompleted({
            &map.routing().materialGradients[0][WHEAT][0],0,1,false,std::move(data),key});
        map.routing().advanceGradientPipeline();
        REQUIRE(map.routing().gradientRuntime->adaptive.fields.size()==1);
        CHECK_FALSE(map.routing().gradientRuntime->adaptive.fields.at(key).serving.known);
        auto* memory=new GAGCore::MemoryStreamBackend;
        std::unique_ptr<GAGCore::OutputStream> out(text
            ? static_cast<GAGCore::OutputStream*>(new GAGCore::TextOutputStream(memory))
            : static_cast<GAGCore::OutputStream*>(new GAGCore::BinaryOutputStream(memory)));
        original.game.save(out.get(),false,"legacy pending publication"); out->flush();
        auto backend=std::make_unique<GAGCore::MemoryStreamBackend>(memory->getBuffer(),memory->getPosition());
        backend->seekFromStart(0);
        std::unique_ptr<GAGCore::InputStream> in(text
            ? static_cast<GAGCore::InputStream*>(new GAGCore::TextInputStream(backend.get()))
            : static_cast<GAGCore::InputStream*>(new GAGCore::BinaryInputStream(backend.release())));
        Game restored(nullptr);
        REQUIRE(restored.load(in.get()));
        CHECK(map.checkSum(true)==restored.map.checkSum(true));
    }
}

TEST_CASE("unused catalog definitions allocate no material gradients and schedule no extra work")
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame base({.wDec=7,.hDec=7,.header=true,.seed=7411});
    glob2test::HeadlessGame expanded({.wDec=7,.hDec=7,.header=true,.seed=7411});
    using Json=nlohmann::json;
    const auto prototype=Json::parse(base.game.map.resourceRegistry().serialize())["resources"][1];
    Json additions=Json::array();
    for (unsigned n=0;n<192;++n)
    {
        auto definition=prototype;
        definition["key"]="unused-"+std::to_string(1000+n);
        const auto material=MaterialKeys[8+n%4];
        definition["properties"]["primaryMaterial"]=material;
        definition["yields"]=Json{{material,{{"capacity",7},{"initial",1},{"growthRate",ResourceRateScale},{"consumption","one"}}}};
        additions.push_back(std::move(definition));
    }
    auto& original=base.game.map;
    auto& candidate=expanded.game.map;
    candidate.installResourceDefinitions(Json{{"schemaVersion",1},{"resources",additions}}.dump());
    for (Map* map:{&original,&candidate})
    {
        REQUIRE(map->incResourceByIndex(8,8,WHEAT,0));
        map->routing().configureGradientPipeline(1,3);
        for (unsigned material=0;material<MaterialCount;++material)
            for (int swim=0;swim<SWIM_CLASS_COUNT;++swim)
            {
                const auto* field=map->routing().getMaterialGradientSlot(0,material,movementAccessFromLegacy(swim));
                CHECK((field==nullptr)==map->hasMaterialSourceSlot(material));
                CHECK(map->routing().materialGradients[0][material][swim]==nullptr);
            }
    }
    expanded.game.syncRandom=base.game.syncRandom;
    for (unsigned tick=0;tick<64;++tick)
    {
        { auto random=base.game.bindRandom(); base.game.step(0); }
        { auto random=expanded.game.bindRandom(); expanded.game.step(0); }
        CHECK(base.game.syncRandom==expanded.game.syncRandom);
        CHECK(original.routing().gradientPipelineStatus().jobs==candidate.routing().gradientPipelineStatus().jobs);
        CHECK(original.routing().gradientPipelineStatus().pending==candidate.routing().gradientPipelineStatus().pending);
    }
    original.routing().finishGradientPipeline();
    candidate.routing().finishGradientPipeline();
    // Explicit cold reads above still receive their first complete generation.
    // Unused catalog definitions add no work to that admitted demand.
    CHECK(original.routing().gradientPipelineStatus().jobs>0);
    CHECK(original.routing().gradientPipelineStatus().published==candidate.routing().gradientPipelineStatus().published);
    CHECK(original.routing().gradientRuntime->resourceSeeds.allocatedBytes()==candidate.routing().gradientRuntime->resourceSeeds.allocatedBytes());
    for (unsigned material=0;material<MaterialCount;++material)
        for (int swim=0;swim<SWIM_CLASS_COUNT;++swim)
        {
            const auto* left=original.routing().materialGradients[0][material][swim];
            const auto* right=candidate.routing().materialGradients[0][material][swim];
            CHECK((left==nullptr)==(right==nullptr));
            if (left && right) CHECK(std::equal(left,left+original.size,right));
        }
}
}

TEST_SUITE("RuntimeResources")
{
TEST_CASE("seed cache allocates only live material bitsets and reuses them after depletion")
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame fixture({.wDec=7,.hDec=7,.clearImmobile=true,.header=true});
    auto& map=fixture.game.map;
    using Json=nlohmann::json;
    auto definition=Json::parse(map.resourceRegistry().serialize())["resources"][1];
    definition["key"]="lazy-stock-cache";
    definition["properties"]["persistsWhenEmpty"]=true;
    definition["yields"]["gold"]={{"capacity",2},{"initial",1},{"consumption","one"}};
    map.installResourceDefinitions(Json{{"schemaVersion",1},{"resources",Json::array({definition})}}.dump());
    auto& cache=map.routing().gradientRuntime->resourceSeeds;
    std::vector<Uint16> actual(map.size),expected(map.size);
    const auto verify=[&](unsigned material) {
        scalarResource(map,0,material,0,expected.data(),false);
        map.routing().seedMaterialGradient(0,material,0,actual.data(),false);
        requireSameField(map,"lazy material availability",actual,expected);
    };
    for (unsigned pass=0;pass<32;++pass) verify(materialIndex(MaterialId::Food));
    REQUIRE(cache.valid);
    const auto emptyBytes=cache.allocatedBytes();
    // Querying every absent material must not instantiate any goal bitset.
    for (unsigned material=0;material<MaterialCount;++material) verify(material);
    CHECK(cache.allocatedBytes()==emptyBytes);
    const auto id=*map.resourceRegistry().find("lazy-stock-cache");
    REQUIRE(map.incResource(8,8,id,0));
    verify(materialIndex(MaterialId::Food));
    verify(materialIndex(MaterialId::Gold));
    const auto stockedBytes=cache.allocatedBytes();
    CHECK(stockedBytes==emptyBytes+2*((map.size+63)/64)*sizeof(Uint64));
    for (unsigned cycle=0;cycle<8;++cycle)
    {
        const auto index=map.coordToIndex(8,8);
        map.setMaterialAmount(index,MaterialId::Food,0);
        map.setMaterialAmount(index,MaterialId::Gold,0);
        verify(materialIndex(MaterialId::Food));
        verify(materialIndex(MaterialId::Gold));
        CHECK(actual[index]!=GRADIENT_AT_GOAL);
        map.setMaterialAmount(index,MaterialId::Food,1);
        map.setMaterialAmount(index,MaterialId::Gold,1);
        verify(materialIndex(MaterialId::Food));
        verify(materialIndex(MaterialId::Gold));
        CHECK(actual[index]==GRADIENT_AT_GOAL);
        CHECK(cache.allocatedBytes()==stockedBytes);
    }
}
}

TEST_CASE("compact clearing traits preserve custom high-ID property combinations" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.teams=2,.clearImmobile=true,.header=true});
    auto& map=world.game.map;
    using Json=nlohmann::json;
    const auto prototype=Json::parse(map.resourceRegistry().serialize())["resources"][1];
    Json definitions=Json::array();
    for(unsigned n=0;n<272;++n) {
        auto definition=prototype;
        definition["key"]="clearing-traits-"+std::to_string(1000+n);
        definition["properties"]["persistsWhenEmpty"]=true;
        definition["properties"]["blocksGround"]=bool(n&1);
        definition["properties"]["clearable"]=bool(n&2);
        definition["properties"]["farmable"]=bool(n&4);
        definitions.push_back(std::move(definition));
    }
    map.installResourceDefinitions(Json{{"schemaVersion",1},{"resources",definitions}}.dump());
    std::vector<Uint16> actual(map.size),expected(map.size);
    for(unsigned n=264;n<272;++n) {
        const auto id=*map.resourceRegistry().find("clearing-traits-"+std::to_string(1000+n));
        REQUIRE(resourceIndex(id)>255);
        const auto index=map.coordToIndex(8+n-264,8);
        map.paintCell(index,GRASS);
        map.setResource(8+n-264,8,id,0);
        // Empty persistent stocks remain clearable according to properties.
        map.resourceCells[index].resource.amount=0;
        for(bool farms:{false,true}) for(unsigned paint=0;paint<8;++paint) {
            CAPTURE(n);CAPTURE(farms);CAPTURE(paint);
            world.game.gameHeader.getExperiments().set(ExperimentId::FarmAreas,farms);
            map.areaCells[index].clear=paint&1 ? 1:0;
            map.areaCells[index].farm=paint&2 ? 1:0;
            map.areaCells[index].forbidden=paint&4 ? 1:0;
            map.occupancyCells[index].building=42;map.occupancyCells[index].immobileUnit=0;
            scalarClear(map,0,0,expected.data());
            map.routing().seedClearAreasGradient(0,0,actual.data());
            CHECK(actual==expected);
            const bool goal=!(paint&4) && (n&2) && ((paint&1) || (farms && (paint&2) && !(n&4)));
            CHECK(actual[index]==(goal ? GRADIENT_AT_GOAL : GRADIENT_FORBIDDEN));
            map.occupancyCells[index].building=NOGBID;map.occupancyCells[index].immobileUnit=IMMOBILE_UNIT_NONE;
            map.areaCells[index].clear=map.areaCells[index].farm=map.areaCells[index].forbidden=0;
        }
        // Reuse the high-ID definitions through both other area kernels.
        map.areaCells[index].guard=1;
        for(int swim=0;swim<SWIM_CLASS_COUNT;++swim) {
            scalarGuard(map,0,swim,expected.data());
            map.routing().seedGuardAreasGradient(0,swim,actual.data());
            CHECK(actual==expected);
            const auto* previous=map.routing().forbiddenGradient[0][accessClass(movementAccessFromLegacy(swim))];
            map.routing().updateForbiddenGradient(0,movementAccessFromLegacy(swim));
            const auto* forbidden=glob2test::awaitGradient(world.game,[&] {
                const auto* field=map.routing().getForbiddenGradient(0,movementAccessFromLegacy(swim));
                return field!=previous ? field : nullptr;
            });
            CHECK(forbidden[index]==((n&1) || swim==WATER_ONLY_CLASS ? GRADIENT_FORBIDDEN : GRADIENT_AT_GOAL));
        }
    }
}

TEST_CASE("published plane registry matches a sweep of live material fields" * doctest::test_suite("GradientPreparation"))
{
	glob2test::HeadlessGlobals globals;
	glob2test::HeadlessGame world({.wDec=5, .hDec=5, .teams=2, .clearImmobile=true, .header=true});
	auto& m = world.game.map;
	const auto sweep = [&] {
		std::map<Uint16, Uint16* const*> live;
		for (int t=0; t<Team::MAX_COUNT; ++t) for (int r=0; r<MaterialSlotCount; ++r) for (int s=0; s<SWIM_CLASS_COUNT; ++s)
		{
			if (m.routing().materialGradients[t][r][s]) live.emplace(MapState::planeKey(t, r, s, false), &m.routing().materialGradients[t][r][s]);
			if (m.routing().marketMaterialGradients[t][r][s]) live.emplace(MapState::planeKey(t, r, s, true), &m.routing().marketMaterialGradients[t][r][s]);
		}
		return live;
	};
	std::map<Uint16, Uint64> seen;
	const auto check = [&] {
		const auto live = sweep();
		const auto planes = m.routing().publishedResourceFields();
		REQUIRE(planes.size() == live.size());
		for (const auto& plane : planes)
		{
			const auto found = live.find(plane.key);
			REQUIRE(found != live.end());
			CHECK(found->second == plane.slot);
			const auto id = MapState::decodePlaneKey(plane.key);
			CHECK(MapState::planeKey(id.team, id.resource, id.swim, id.market) == plane.key);
			CHECK(plane.generation > 0);
			auto [it, inserted] = seen.try_emplace(plane.key, plane.generation);
			if (!inserted) { CHECK(plane.generation >= it->second); it->second = plane.generation; }
		}
	};
	for (int resource : {WOOD, WHEAT, STONE}) m.setResourceByIndex(10 + resource, 10, resource, 0);
	m.setMapDiscovered();
	check(); CHECK(m.routing().publishedResourceFields().empty());
	CHECK(m.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land)==nullptr); check();
	CHECK(m.routing().publishedResourceFields().empty()); // Enrollment does not publish a placeholder.
	glob2test::awaitGradient(world.game,[&] { return m.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land); }); check();
	REQUIRE(m.routing().publishedResourceFields().size() == 1);
	const auto first = m.routing().publishedResourceFields()[0].generation;
	m.routing().updateMaterialGradient(0, WHEAT, MovementAccess::Land, false); check();
	CHECK(m.routing().publishedResourceFields()[0].generation==first);
	glob2test::awaitGradient(world.game,[&] {
		const auto* field=m.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land);
		return m.routing().publishedResourceFields()[0].generation>first ? field : nullptr;
	}); check();
	CHECK(m.routing().publishedResourceFields()[0].generation > first);
	glob2test::awaitGradient(world.game,[&] { return m.routing().getMaterialGradientSlot(1,WOOD,movementAccessFromLegacy(2)); }); check();
	auto* liveStone=glob2test::awaitGradient(world.game,[&] { return m.routing().getMaterialGradientSlot(1,STONE,movementAccessFromLegacy(1)); }); check();

	CHECK(m.routing().publishedResourceFields().size() == 3);
	// Bulk slot changes re-register every live plane with a newer generation.
	std::map<Uint16, Uint64> before;
	for (const auto& plane : m.routing().publishedResourceFields()) before[plane.key] = plane.generation;
	m.routing().rebuildPlaneRegistry(); check();
	for (const auto& plane : m.routing().publishedResourceFields()) CHECK(plane.generation > before.at(plane.key));
	// A captured snapshot sees exactly the registry, keyed the same way.
	const auto handle = SimulationSnapshot::capture(world.game, SimulationSnapshot::captureCatalog(world.game));
	REQUIRE(handle.resourceFields);
	CHECK(handle.resourceFields->planes.size() == 3);
	const auto* stone = handle.resourceFields->find(MapState::planeKey(1, STONE, int(MovementAccess::Amphibious), false));
	REQUIRE(stone);
	CHECK(std::ranges::equal(stone->span(), std::span<const Uint16>(liveStone, stone->cells)));
	const std::vector<Uint16> frozen(stone->span().begin(), stone->span().end());
	// Published fields are immutable. Replace the live generation through its
	// normal delayed refresh and retain the captured snapshot across publication.
	m.replaceResource(10 + STONE, 10, Resource{});
	m.routing().updateMaterialGradient(1, STONE, movementAccessFromLegacy(1), false);
	const auto* replacement = glob2test::awaitGradient(world.game, [&]() -> const Uint16* {
		const auto* field = m.routing().getMaterialGradientSlot(1, STONE, movementAccessFromLegacy(1));
		return field && !std::equal(frozen.begin(), frozen.end(), field) ? field : nullptr;
	});
	check();
	CHECK(std::ranges::equal(stone->span(), frozen));
	CHECK_FALSE(std::equal(stone->span().begin(), stone->span().end(), replacement));
	CHECK_FALSE(handle.resourceFields->find(MapState::planeKey(0, WOOD, 0, false)));
}

TEST_CASE("snapshot seeds preserve every periodic kind after the live world changes" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=6, .hDec=6, .teams=2, .discovered=true, .clearImmobile=true, .loadDefaultRace=true, .header=true});
    auto& game=world.game; auto& m=game.map;
    game.gameHeader.getExperiments().set(ExperimentId::MarketsV2, true);
    game.gameHeader.getExperiments().set(ExperimentId::GuardAreaBalancing, true);
    game.gameHeader.getExperiments().set(ExperimentId::FarmAreas, true);
    game.configureBuildingCatalog();
    for (size_t i=0; i<m.size; ++i) {
        m.paintCell(i, static_cast<TerrainType>(i%TERRAIN_COUNT));
        m.resourceCells[i].resource=Resource{Uint16(i%3==0 ? WHEAT : NO_RES_TYPE),0,1,0};
        m.areaCells[i].forbidden=i%7==0?1:0;
        m.areaCells[i].guard=i%5==0?3:0;
        m.areaCells[i].clear=i%3==0?3:0;
        m.areaCells[i].farm=i%2==0?3:0;
        m.occupancyCells[i].immobileUnit=i%11==0?0:IMMOBILE_UNIT_NONE;
        m.fogOfWar[i]=i%2?1:3;
    }
    for (int pos : {32,33}) {
        m.paintCell(pos,pos,GRASS); m.resourceCells[m.coordToIndex(pos,pos)].resource=Resource{}; m.clearImmobileUnit(pos,pos);
    }
    REQUIRE(world.addUnit(WARRIOR,32,32));
    REQUIRE(world.addUnit(WARRIOR,33,33,1));
    using namespace gradient_preparation;
    for (auto kind : {Kind::Materials, Kind::Markets, Kind::Guard, Kind::Clear})
    for (int swim=0; swim<SWIM_CLASS_COUNT; ++swim) {
        Request request{kind,0,WHEAT,swim,game.teams[0]->allies,true,m.terrainQueueBuckets()};
        auto snapshot=SimulationSnapshot::capture(game, SimulationSnapshot::captureCatalog(game), SimulationSnapshot::Simulation);
        std::vector<Uint16> expected(m.size), actual(m.size);
        if(kind==Kind::Materials || kind==Kind::Markets) scalarResource(m,0,WHEAT,swim,expected.data(),kind==Kind::Markets);
        else if(kind==Kind::Clear) scalarClear(m,0,swim,expected.data());
        else scalarGuard(m,0,swim,expected.data());
        CrowdingScratch scratch;
        seed(request,snapshot,actual.data(),scratch);
        requireSameField(m,"snapshot seed",actual,expected);
        m.routing().propagateGradient(expected.data(),swim);
        // All worker input comes from the lease, even after these live writes.
        const auto old=m.areaCells[1].forbidden;
        m.areaCells[1].forbidden=~old;
        seed(request,snapshot,actual.data(),scratch);
        GradientWorkspace propagation;
        propagate(request,snapshot,actual.data(),propagation);
        requireSameField(m,"frozen propagation",actual,expected);
        m.areaCells[1].forbidden=old;
    }
}

TEST_CASE("periodic supplier snapshots subtract reservations and retain overlay seeds" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=7, .hDec=7, .teams=2, .discovered=true, .clearImmobile=true, .loadDefaultRace=true, .header=true});
    auto& game=world.game; auto& m=game.map;
    auto catalog=nlohmann::json::parse(game.buildingsTypes.snapshotJson());
    auto& spec=catalog["variants"][game.buildingsTypes.getFinishedTypeNum("inn")];
    spec["properties"]["maxMaterial"][WHEAT]=20;
    spec["semantics"]["occupiesGround"]=false;
    auto& market=spec["semantics"]["market"];
    market["suppliesStock"]=true; market["suppliesStockExperiment"]="";
    market["suppliesStockMaterials"]={"food"}; market["pickupPenalty"]=7;
    game.buildingsTypes.loadSnapshotJson(catalog.dump());
    game.gameHeader.getExperiments().set(ExperimentId::MarketsV2,true);
    game.configureBuildingCatalog();
    auto* supplier=world.addBuilding("inn",8,8); REQUIRE(supplier);
    supplier->setMaterial(WHEAT, 10);
    using namespace gradient_preparation;
    Request request{Kind::Markets,0,WHEAT,0};
    CrowdingScratch scratch;
    for (int reserved : {0,10}) {
        supplier->reservedMaterials[WHEAT]=reserved;
        auto snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
        std::vector<Uint16> expected(m.size),actual(m.size);
        m.routing().seedMaterialGradient(0,WHEAT,0,expected.data(),true);
        supplier->setMaterial(WHEAT, 0);
        seed(request,snapshot,actual.data(),scratch);
        requireSameField(m,"supplier snapshot",actual,expected);
        supplier->setMaterial(WHEAT, 10);
    }
}

TEST_CASE("snapshot material templates refresh changed chunks and accept older snapshots" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=7,.hDec=7,.teams=2,.discovered=true,.clearImmobile=true,.header=true});
    auto& game=world.game; auto& map=game.map;
    for (size_t i=0;i<map.size;++i) {
        map.paintCell(i,static_cast<TerrainType>(i%TERRAIN_COUNT));
        map.replaceResource(i,Resource{Uint16(i%3==0?WHEAT:i%5==0?WOOD:NO_RES_TYPE),0,1,0});
    }
    using namespace gradient_preparation;
    Request request{Kind::Materials,0,WHEAT,0};
    SimulationSnapshot::Store store;
    auto before=store.captureBoundary(game);
    CrowdingScratch scratch;
    std::vector<Uint16> actual(map.size),expected(map.size);
    auto check=[&](const auto& snapshot) {
        for (int team : {0,1}) for (int material : {WHEAT,WOOD,STONE})
        for (int swim=0;swim<SWIM_CLASS_COUNT;++swim) {
            request.team=team;request.material=material;request.swim=swim;
            CrowdingScratch direct; direct.materials.budget=0;
            seed(request,snapshot,expected.data(),direct);
            seed(request,snapshot,actual.data(),scratch);
            requireSameField(map,"cached snapshot",actual,expected);
        }
    };
    check(before);
    const auto initial=scratch.materials.refreshedCells;
    CHECK(initial==size_t(map.size));
    check(before); CHECK(scratch.materials.refreshedCells==initial);
    map.replaceResource(0,Resource{});
    map.setVertexTerrain(1,1,WATER); // cells (0..1,0..1), all in the first chunk
    map.areaCells[2].forbidden=3; map.markArea(2);
    map.areaCells[5].guard=1; map.markArea(5);
    map.areaCells[6].clear=1; map.markArea(6);
    map.occupancyCells[3].immobileUnit=0; map.markOccupancy(3);
    map.fogOfWar[6]=0; map.markVisibility(6);
    ++game.stepCounter;
    auto after=store.captureBoundary(game);
    check(after);
    CHECK(scratch.materials.refreshedCells-initial==256);
    check(before); // Worker scheduling need not visit snapshot ticks in order.
    check(after);
    // A reused cache must discard templates after registry/world replacement.
    glob2test::HeadlessGame replacement({.wDec=7,.hDec=7,.teams=2,.discovered=true,.clearImmobile=true,.header=true});
    auto other=SimulationSnapshot::capture(replacement.game,SimulationSnapshot::captureCatalog(replacement.game),SimulationSnapshot::Simulation);
    check(other);
}

TEST_CASE("GradientPreparation/modified terrain costs remain exact when field obstacles change")
{
    using namespace gradient_kernel;
    const auto previous=backend();struct Restore {Backend value;~Restore(){setBackend(value);}} restore{previous};
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=6,.hDec=6,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
    auto& map=world.game.map;
    map.game=nullptr;
    map.importTerrainDefinitions(R"({"schemaVersion":1,"terrains":[{"key":"test:gpu-cost","name":"Slow ground","base":"grass","appearance":"grass","properties":{"groundSpeedQ8":192}}]})");
    map.setGame(&world.game);
    map.paintCell(3,*map.terrainRegistry().find("test:gpu-cost"));
    const auto snapshot=SimulationSnapshot::capture(world.game,SimulationSnapshot::captureCatalog(world.game),SimulationSnapshot::Simulation);
    REQUIRE(snapshot.terrain->movementModifiers);
    gradient_preparation::Request request;
    GradientWorkspace scratch;
    setBackend(Backend::OpenCL);
    map.configureCompute(3); // one eligible maintenance worker plus presentation
    if constexpr(GAGCore::ThreadSupport::available) {
        REQUIRE(map.computeExecutor().threadCount() == 3);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while(initializationState.load()!=2 && std::chrono::steady_clock::now()<deadline) std::this_thread::yield();
        REQUIRE(initializationState.load()==2);
    }

    for (unsigned entry=0;entry<2;++entry) {
        for(unsigned phase=0;phase<2;++phase) {
            CAPTURE(entry); CAPTURE(phase);
            std::vector<Uint16> output(map.size,1);output[0]=65535;output[phase?37:13]=0;
            const auto seeds=output;
            auto expected=output;
            setBackend(Backend::CPU);map.routing().propagateGradient(expected.data(),0);
            setBackend(Backend::OpenCL);
            const auto before = openCLStatus();
            const auto completed=before.committedFields;
            std::size_t executionSlot = 0;
            const bool deviceReady=readyPlans.load()&(1u<<unsigned(Plan::Frozen8));
            std::function<void()> work=[&] {
                executionSlot = ComputeExecutor::workerSlot();
                if(entry==0) gradient_preparation::propagate(request,snapshot,output.data(),scratch);
                else map.routing().propagateGradient(output.data(),0);
            };
            const ComputeExecutor::Group group{1,{[](void* p,std::size_t){(*static_cast<std::function<void()>*>(p))();},&work}};
            auto batch=map.computeExecutor().submit(std::span(&group,1)); map.computeExecutor().join(batch);
            const auto after = openCLStatus();
            CAPTURE(executionSlot); CAPTURE(deviceReady);
            CAPTURE(before.available); CAPTURE(after.available); CAPTURE(after.error);
            CAPTURE(before.budgetDeclines); CAPTURE(after.budgetDeclines);
            CAPTURE(before.cpuSelections); CAPTURE(after.cpuSelections);
            if constexpr(GAGCore::ThreadSupport::available)
                REQUIRE(executionSlot != 0);
            CHECK(output==expected);
            if (deviceReady) {
                if (after.error.empty()) {
                    CHECK(after.committedFields == completed + 1);
                } else {
                    // Readiness permits a device attempt, not a successful
                    // execution. A reported failure must retire the backend and
                    // recover this exact field on CPU without a false GPU commit.
                    REQUIRE_FALSE(after.available);
                    CHECK(after.committedFields == completed);
                    CHECK(after.cpuSelections == before.cpuSelections + 1);
                }
            }
        }
    }
}

TEST_CASE("GradientPreparation/minimal GPU views release source graphs and recover exact CPU fields")
{
    using namespace gradient_kernel;
    const auto previous=backend();struct Restore {Backend value;~Restore(){setBackend(value);}} restore{previous};
    setBackend(Backend::CPU);
    glob2test::HeadlessGlobals globals;
    const auto* activation=std::getenv("GLOB2_TEST_OPENCL_MINIMAL_COSTS");
    const bool nativeRequired=activation && !std::strcmp(activation,"1");
    ComputeExecutor nativeExecutor;
    if(nativeRequired) {
        REQUIRE(GAGCore::ThreadSupport::available);
        nativeExecutor.configure(2,[](auto work){return GAGCore::ThreadSupport::launch(std::move(work));});
    }
    for(bool modified:{false,true})for(int swim:{0,1,3,6,WATER_ONLY_CLASS})for(unsigned ring:{64u,128u,256u}) {
        CAPTURE(modified);CAPTURE(swim);CAPTURE(ring);
        glob2test::HeadlessGame world({.wDec=4,.hDec=4,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
        auto& map=world.game.map;
        if(modified) {
            map.game=nullptr;
            map.importTerrainDefinitions(R"({"schemaVersion":1,"terrains":[{"key":"test:minimal-cost","name":"Slow ground","base":"grass","appearance":"grass","properties":{"groundSpeedQ8":192}}]})");
            map.setGame(&world.game);map.paintCell(3,*map.terrainRegistry().find("test:minimal-cost"));
        }
        map.setVertexTerrain(5,5,WATER);
        auto snapshot=SimulationSnapshot::capture(world.game,SimulationSnapshot::captureCatalog(world.game),SimulationSnapshot::Simulation);
        // Distinct owners let expiry prove that the view did not retain the
        // Terrain or its table even though the live map has its own catalog.
        auto terrain=std::make_shared<SimulationSnapshot::Terrain>(*snapshot.terrain);
        auto rules=std::make_shared<CellRuleTable>(*terrain->rules);terrain->rules=rules;snapshot.terrain=terrain;
        std::weak_ptr<const SimulationSnapshot::Terrain> source=terrain;
        std::weak_ptr<const CellRuleTable> table=rules;
        gradient_preparation::Request request;request.swim=swim;request.terrainBuckets=ring;
        std::vector<Uint16> original(map.size,1);original[0]=65535;original[13]=0;original[21]=65000;
        auto expected=original;GradientWorkspace reference;
        gradient_preparation::propagateCPU(request,snapshot,expected.data(),reference);
        auto make=[&]{auto data=std::make_unique<Uint16[]>(map.size);std::copy(original.begin(),original.end(),data.get());return data;};
        auto data=make();auto session=std::make_shared<BackendSession>();
        auto owned=gradient_preparation::ownPropagation(request,snapshot,data,session,{Plan::Frozen8,session->currentGeneration()},17);
        REQUIRE(bool(owned));CHECK_FALSE(data);CHECK(owned->identity.owner==owned->inputs);
        CHECK(owned->identity.retainedBytes>0);CHECK(owned->retainedInputBytes==0);
        const auto before=gradient_preparation::minimalCostViewMetrics();
        auto otherData=make();auto other=gradient_preparation::ownPropagation(request,snapshot,otherData,session,{},17);
        REQUIRE(bool(other));CHECK(other->identity.owner==owned->identity.owner);
        CHECK(gradient_preparation::minimalCostViewMetrics().reused==before.reused+1);
        auto replacement=std::make_shared<SimulationSnapshot::Terrain>(*terrain);snapshot.terrain=replacement;
        auto replacedData=make();auto replaced=gradient_preparation::ownPropagation(request,snapshot,replacedData,session,{},17);
        REQUIRE(bool(replaced));CHECK(replaced->identity.owner!=owned->identity.owner); // Same revision, different control identity.
        replacement.reset();snapshot={};terrain.reset();rules.reset();
        CHECK(source.expired());CHECK(table.expired());
        // Original seeds have remained untouched throughout view construction.
        CHECK(std::equal(original.begin(),original.end(),owned->data.get()));
        owned->cpu(*owned);CHECK(std::vector<Uint16>(owned->data.get(),owned->data.get()+map.size)==expected);
        if(nativeRequired) {
            // The simulation/catalog owners are already gone. Exercise both
            // distinct cost owners at the same revision on a background worker,
            // with explicit proof that a real device result was committed.
            for(const auto& candidate:{owned,replaced}) {
                std::copy(original.begin(),original.end(),candidate->data.get());
                bool handled=false,executed=false,observed=false;
                std::function<void()> work=[&] {
                    REQUIRE(ComputeExecutor::workerSlot()!=0);
                    REQUIRE(initializeOpenCL());
                    REQUIRE((readyPlans.load()&(1u<<unsigned(Plan::Frozen8)))!=0);
                    BackendRequest native{candidate->data.get(),COST_LIMIT,candidate->grid,*session,candidate.get(),
                        [](void* context,std::size_t cell){auto& field=*static_cast<OwnedGradientField*>(context);return field.costAt(field,cell);},
                        [](void* context,Uint16*){auto& field=*static_cast<OwnedGradientField*>(context);field.cpu(field);},candidate->identity};
                    native.family=candidate->family;native.cpuBuckets=ring;
                    native.executedOnDevice=&executed;native.deviceExecutionObserved=&observed;
                    native.requiredControl=candidate->requiredControl;
                    handled=executeOpenCLDevice(std::span(&native,1),Plan::Frozen8);
                };
                const ComputeExecutor::Group group{1,{[](void* context,std::size_t){(*static_cast<std::function<void()>*>(context))();},&work}};
                auto ticket=nativeExecutor.submit(std::span(&group,1));nativeExecutor.join(ticket);
                REQUIRE(handled);REQUIRE(executed);REQUIRE(observed);
                CHECK(std::vector<Uint16>(candidate->data.get(),candidate->data.get()+map.size)==expected);
                CHECK(openCLStatus().hostBytes<=OpenCLHostBudget);
                CHECK(openCLStatus().deviceBytes<=OpenCLDeviceBudget);
            }
        }
    }
}

TEST_CASE("GradientPreparation/minimal view pressure declines without moving original seeds")
{
    using namespace gradient_kernel;
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=4,.hDec=4,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
    auto snapshot=SimulationSnapshot::capture(world.game,SimulationSnapshot::captureCatalog(world.game),SimulationSnapshot::Simulation);
    auto data=std::make_unique<Uint16[]>(world.game.map.size);std::fill_n(data.get(),world.game.map.size,Uint16(77));
    const auto original=data.get();auto session=std::make_shared<BackendSession>();gradient_preparation::Request request;
    const auto current=openCLStatus().hostBytes;
    REQUIRE(current<=OpenCLHostBudget);
    const std::size_t pressure=OpenCLHostBudget-static_cast<std::size_t>(current);
    REQUIRE(reserveOpenCLHostBytes(pressure));
    {
        struct Release {std::size_t bytes;~Release(){releaseOpenCLHostBytes(bytes);}} release{pressure};
        const auto before=gradient_preparation::minimalCostViewMetrics();
        CHECK_FALSE(gradient_preparation::ownPropagation(request,snapshot,data,session,{},17));
        CHECK(gradient_preparation::minimalCostViewMetrics().budgetDeclines==before.budgetDeclines+1);
    }
    CHECK(data.get()==original);CHECK(data[0]==77);CHECK(data[world.game.map.size-1]==77);
    auto malformed=std::make_shared<SimulationSnapshot::Terrain>(*snapshot.terrain);
    malformed->cellRules.pop_back();snapshot.terrain=malformed;
    const auto before=gradient_preparation::minimalCostViewMetrics();
    CHECK_FALSE(gradient_preparation::ownPropagation(request,snapshot,data,session,{},17));
    CHECK(gradient_preparation::minimalCostViewMetrics().representationDeclines==before.representationDeclines+1);
    CHECK(data.get()==original);CHECK(data[0]==77);
}

TEST_CASE("compiled preparation tables preserve rule and catalog interpretation" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=2,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
    auto& map=world.game.map;
    for(std::size_t i=0;i<map.size;++i)map.paintCell(i,static_cast<TerrainType>(i%TERRAIN_COUNT));
    const auto snapshot=world.game.captureReadBoundary().gradientView();
    const auto& rules=*snapshot.terrain->rules;
    REQUIRE(rules.gradientPreparation().size()==rules.size());
    for(std::size_t id=0;id<rules.size();++id)for(unsigned swim=0;swim<8;++swim){
        const auto& original=rules[Uint16(id)];const auto& compact=rules.gradientPreparation()[id];
        CHECK(bool(compact.accessibility&(1u<<swim))==gradient_kernel::terrainAllowsGround(original.properties,swim));
        CHECK((compact.costs[swim]&65535)==original.ground[swim].cardinal);
        CHECK((compact.costs[swim]>>16)==original.ground[swim].diagonal);
        const auto& cpu=rules.openTerrainSeeds(swimAccessVariant(swim));
        REQUIRE(cpu.size()==rules.size());
        CHECK(cpu[id]==(gradient_kernel::terrainAllowsGround(original.properties,swim)
            ? GRADIENT_UNREACHABLE : GRADIENT_FORBIDDEN));
    }
    const auto& resources=*snapshot.catalogs->resources;
    REQUIRE(resources.gradientPreparation().size()==resources.size());
    for(std::size_t id=0;id<resources.size();++id){
        const auto& original=resources.properties(static_cast<ResourceId>(id));
        const auto compact=resources.gradientPreparation()[id];
        CHECK((compact&AllMaterials)==original.materialMask);
        CHECK(bool(compact&(1u<<16))==original.blocksGround);
        CHECK(bool(compact&(1u<<17))==original.visibleToHarvest);
        CHECK(bool(compact&(1u<<18))==original.clearable);
        CHECK(bool(compact&(1u<<19))==original.farmable);
    }
}

TEST_CASE("rejected corner identities preserve all compiled gradient tables" *
		  doctest::test_suite("GradientPreparation"))
{
	glob2test::HeadlessGlobals globals;
	CellRuleTable table(TerrainRegistry::builtins(), ResourceRegistry::builtins());
	table.intern(GRASS, SAND, GRASS, SAND);
	const auto original = table;
	const auto invalid = static_cast<TerrainType>(TerrainRegistry::builtins()->size());
	CHECK_THROWS_AS(table.intern(GRASS, SAND, GRASS, invalid), std::invalid_argument);
	REQUIRE(table.size() == original.size());
	CHECK(table.gradientPreparation().size() == original.gradientPreparation().size());
	for (unsigned swim = 0; swim < 8; ++swim)
	{
		CHECK(table.openTerrainSeeds(swimAccessVariant(swim)) ==
			  original.openTerrainSeeds(swimAccessVariant(swim)));
		const auto &actual = table.movement(swim);
		const auto &expected = original.movement(swim);
		CHECK(actual.entries.size() == expected.entries.size());
		CHECK(actual.profiles.size() == expected.profiles.size());
		CHECK(actual.profileIds == expected.profileIds);
		CHECK(actual.steps == expected.steps);
		CHECK(actual.minimum == expected.minimum);
	}
	// A subsequent valid insertion still issues the next stable rule identity.
	CHECK(table.intern(GRASS, GRASS, GRASS, SAND) == original.size());
	CHECK(table.gradientPreparation().size() == table.size());
	for (unsigned variant = 0; variant < CellRuleTable::OpenTerrainClasses.size(); ++variant)
		CHECK(table.openTerrainSeeds(variant).size() == table.size());
}

TEST_CASE("movement profile rejection rolls back previously appended swim classes" *
		  doctest::test_suite("GradientPreparation"))
{
	glob2test::HeadlessGlobals globals;
	for (const auto count : {8u, 9u})
	{
		CAPTURE(count);
		CellRuleTable table(TerrainRegistry::builtins(), ResourceRegistry::builtins());
		// The first class gains a new cost before the last class rejects. Exercise
		// rollback both across the 8/256 alternative transition and within 256.
		auto &changed = const_cast<TerrainRegistry::Movement &>(table.movement(0));
		changed.profiles.assign(count, gradient_kernel::EntrySteps{1, 1});
		changed.prepare();
		// Force the final class's documented profile limit. Earlier classes have
		// already appended entries when this rejection occurs; rollback must cover
		// their prepared metadata as well as the unpublished derived record.
		auto &capped = const_cast<TerrainRegistry::Movement &>(table.movement(7));
		capped.profiles.assign(256, gradient_kernel::EntrySteps{1, 1});
		const auto original = table;
		const auto corners = CellRuleTable::key(GRASS, SAND, GRASS, SAND);
		CHECK_THROWS_AS(table.intern(corners), std::length_error);
		CHECK_FALSE(table.find(corners).has_value());
		CHECK(table.size() == original.size());
		CHECK(table.gradientPreparation().size() == original.gradientPreparation().size());
		for (unsigned swim = 0; swim < 8; ++swim)
		{
			CHECK(table.openTerrainSeeds(swimAccessVariant(swim)) ==
				  original.openTerrainSeeds(swimAccessVariant(swim)));
			const auto &actual = table.movement(swim);
			const auto &expected = original.movement(swim);
			REQUIRE(actual.entries.size() == expected.entries.size());
			REQUIRE(actual.profiles.size() == expected.profiles.size());
			CHECK(actual.profileIds == expected.profileIds);
			CHECK(actual.steps == expected.steps);
			CHECK(actual.minimum == expected.minimum);
			REQUIRE(bool(actual.prepared) == bool(expected.prepared));
			if (actual.prepared)
				std::visit(
					[&](const auto &profile)
					{
						using Profile = std::remove_cvref_t<decltype(profile)>;
						const auto *previous = std::get_if<Profile>(&*expected.prepared);
						REQUIRE(previous != nullptr);
						CHECK(profile.terrainClasses == previous->terrainClasses);
						CHECK(profile.cardinalSlots == previous->cardinalSlots);
						CHECK(profile.diagonalSlots == previous->diagonalSlots);
						CHECK(profile.steps == previous->steps);
						CHECK(profile.maxAppends == previous->maxAppends);
						CHECK(profile.classCount == previous->classCount);
						CHECK(profile.stepCount == previous->stepCount);
						for (std::size_t i = 0; i < profile.classes.size(); ++i) {
							CHECK(profile.classes[i].cardinal == previous->classes[i].cardinal);
							CHECK(profile.classes[i].diagonal == previous->classes[i].diagonal);
						}
					},
					*actual.prepared);
			for (std::size_t i = 0; i < actual.entries.size(); ++i)
			{
				CHECK(actual.entries[i].cardinal == expected.entries[i].cardinal);
				CHECK(actual.entries[i].diagonal == expected.entries[i].diagonal);
			}
		}
	}
}

TEST_CASE("CPU snapshot dispatch preserves trivial fields and validates before its shortcut" *
          doctest::test_suite("GradientPreparation"))
{
    using namespace gradient_kernel;
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame fixture({.wDec=4,.hDec=4,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
    auto& game=fixture.game;auto& map=game.map;
    auto snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
    gradient_preparation::Request request;request.swim=0;request.terrainBuckets=64;
    GradientWorkspace scratch;
    // Unchanged scratch proves this is the trivial shortcut, rather than a
    // full solve that happens to return an identical field.
    scratch.buckets[0].push(17);
    for (const auto value : {GRADIENT_FORBIDDEN, GRADIENT_AT_GOAL}) {
        std::vector<Uint16> output(map.size,value);
        gradient_preparation::propagateCPU(request,snapshot,output.data(),scratch);
        CHECK(std::all_of(output.begin(),output.end(),[&](auto cell){return cell==value;}));
        CHECK(scratch.buckets[0].size==1);
    }
    std::vector<Uint16> output(map.size,GRADIENT_AT_GOAL);
    request.terrainBuckets=65;
    CHECK_THROWS_AS(gradient_preparation::propagateCPU(request,snapshot,output.data(),scratch),std::invalid_argument);
    map.game=nullptr;
    map.importTerrainDefinitions(R"({"schemaVersion":1,"terrains":[{"key":"test:cpu-audit-slow","name":"Slow water","base":"water","appearance":"water","properties":{"groundSpeedQ8":64}}]})");
    map.setGame(&game);map.paintCell(0,*map.terrainRegistry().find("test:cpu-audit-slow"));
    snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
    request.terrainBuckets=64;request.swim=6;
    CHECK_THROWS_AS(gradient_preparation::propagateCPU(request,snapshot,output.data(),scratch),std::invalid_argument);
    CHECK(std::all_of(output.begin(),output.end(),[](auto cell){return cell==GRADIENT_AT_GOAL;}));
}

TEST_CASE("air shares preparation and lazy building fields while ignoring ground blockers" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=7,.hDec=7,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
    auto& game=world.game;auto& map=game.map;
    auto* building=world.addBuilding("inn",8,8);REQUIRE(building);
    auto* flyer=world.addUnit(EXPLORER,4,4);REQUIRE(flyer);
    REQUIRE(accessClass(flyer->movementAccess())==AIR_MOVEMENT_CLASS);
    CHECK(swimAccessVariant(AIR_MOVEMENT_CLASS)==3);
    for(int ground=0;ground<SWIM_CLASS_COUNT;++ground)
        CHECK(building->routeAccess(ground,BuildingRoute::Footprint)!=building->routeAccess(AIR_MOVEMENT_CLASS,BuildingRoute::Footprint));
    map.setResourceByIndex(10,10,WHEAT,1);
    map.setResourceByIndex(11,10,WOOD,1);
    map.markImmobileUnit(10,10,0);
    map.addForbidden(12,8,0); // Keep this paint probe clear of the void tile's blended edges.
    map.paintCell(13,10,VOID_HOLE);
    for(auto kind:{gradient_preparation::Kind::Materials,gradient_preparation::Kind::Clear,gradient_preparation::Kind::Guard}) {
        using namespace gradient_preparation;
        Request request{kind,0,WHEAT,AIR_MOVEMENT_CLASS,game.teams[0]->allies,false,map.movementQueueBuckets(AIR_MOVEMENT_CLASS)};
        const auto snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
        std::vector<Uint16> owner(map.size),worker(map.size);
        auto run=[&](auto fn){fn(0,map.size);};
        if(kind==Kind::Materials)materialCells(map.stateView(),map.fogOfWar,0,WHEAT,AIR_MOVEMENT_CLASS,owner.data(),nullptr,run);
        else if(kind==Kind::Clear)clearCells(map.stateView(),false,0,AIR_MOVEMENT_CLASS,owner.data(),run);
        else guardCells(map.stateView(),game.teams[0]->allies,0,AIR_MOVEMENT_CLASS,owner.data(),run);
        CrowdingScratch scratch;
        seed(request,snapshot,worker.data(),scratch);
        REQUIRE(owner==worker);
        if(kind==Kind::Materials) {
            CHECK(owner[map.coordToIndex(10,10)]==GRADIENT_AT_GOAL);
            CHECK(owner[map.coordToIndex(11,10)]==GRADIENT_UNREACHABLE);
            CHECK(owner[map.coordToIndex(8,8)]==GRADIENT_UNREACHABLE);
            CHECK(owner[map.coordToIndex(12,8)]==GRADIENT_UNREACHABLE);
            CHECK(owner[map.coordToIndex(13,10)]==GRADIENT_FORBIDDEN);
            // Both template caches must preserve the air plane's independent
            // goal membership when an immobile ground unit occupies a deposit.
            MaterialSeedCache cache;
            std::vector<Uint16> cached(map.size);
            REQUIRE(cache.trySeed(snapshot,0,WHEAT,0,cached.data(),nullptr));
            CHECK(cache.airSignatures.empty());
            REQUIRE(cache.trySeed(snapshot,0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),nullptr));
            CHECK_FALSE(cache.airSignatures.empty());
            CHECK(cached==owner);
            for(int repeat=0;repeat<20;++repeat)
                map.routing().gradientRuntime->resourceSeeds.trySeed(map,0,WHEAT,0,cached.data(),nullptr);
            REQUIRE(map.routing().gradientRuntime->resourceSeeds.trySeed(map,0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),nullptr));
            CHECK(cached==owner);
        }
        map.routing().propagateGradient(owner.data(),AIR_MOVEMENT_CLASS);
        GradientWorkspace workspace;
        propagate(request,snapshot,worker.data(),workspace);
        REQUIRE(owner==worker);
    }
    int distance=0;
    glob2test::awaitBuildingGradient(game,building,AIR_MOVEMENT_CLASS,BuildingRoute::Footprint);
    REQUIRE(map.routing().buildingAvailable(building,MovementAccess::Air,4,4,&distance));
    const auto slot=building->routeSlot(AIR_MOVEMENT_CLASS,BuildingRoute::Footprint);
    const auto lease=map.routing().leaseBuildingRoute(building,MovementAccess::Air,BuildingRoute::Footprint);
    REQUIRE(lease);
    CHECK(building->globalGradientSearch[slot]);
    flyer->performance[FLY]*=2;
    CHECK(accessClass(flyer->movementAccess())==AIR_MOVEMENT_CLASS);
    CHECK(map.routing().leaseBuildingRoute(building,flyer->movementAccess(),BuildingRoute::Footprint)==lease);
}

TEST_CASE("air material planes and cache keys occupy an independent namespace" * doctest::test_suite("GradientPreparation"))
{
    std::vector<bool> seen(MapState::PlaneCount,false);
    for(int team=0;team<Team::MAX_COUNT;++team)
        for(int material=0;material<int(MaterialSlotCount);++material)
            for(int movement=0;movement<MOVEMENT_CLASS_COUNT;++movement)
                for(bool market:{false,true}) {
                    const auto key=MapState::planeKey(team,material,movement,market);
                    REQUIRE(key<seen.size());CHECK_FALSE(seen[key]);seen[key]=true;
                    const auto decoded=MapState::decodePlaneKey(key);
                    CHECK(decoded.team==team);CHECK(decoded.resource==material);
                    CHECK(decoded.swim==movement);CHECK(decoded.market==market);
                    if(material<int(MaterialCount))for(int ground=0;ground<SWIM_CLASS_COUNT;++ground)
                        CHECK(MapState::materialFieldKey(-1,team,material,AIR_MOVEMENT_CLASS,market)
                            !=MapState::materialFieldKey(-1,team,material,ground,market));
                }
    CHECK(std::all_of(seen.begin(),seen.end(),[](bool v){return v;}));
}

TEST_CASE("authored air blockers constrain the common point router while forbidden paint only blocks ground" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.discovered=true,.clearImmobile=true,.header=true});
    auto& map=world.game.map;
    using Json=nlohmann::json;
    auto blocker=Json::parse(map.resourceRegistry().serialize())["resources"][1];
    blocker["key"]="test:air-wall";
    blocker["properties"]["blocksAir"]=true;
    blocker["properties"]["blocksGround"]=false;
    map.installResourceDefinitions(Json{{"schemaVersion",1},{"resources",Json::array({blocker})}}.dump());
    const auto resource=*map.resourceRegistry().find("test:air-wall");
    for(int y=0;y<32;++y) {
        if(y!=20)map.setResourceByIndex(8,y,resourceIndex(resource),1);
        map.setResourceByIndex(24,y,resourceIndex(resource),1);
    }
    int dx=0,dy=0;
    REQUIRE(map.routing().pathfindPointToPoint(4,4,12,4,&dx,&dy,MovementAccess::Air,1,1000));
    CHECK(dy!=0);
    REQUIRE(map.routing().pathfindPointToPoint(4,4,12,4,&dx,&dy,MovementAccess::Land,1,1000));
    CHECK(dx==1);CHECK(dy==0);
    // A blocked task goal can be approached, while steering never enters it.
    REQUIRE(map.routing().pathfindPointToPoint(7,4,8,4,&dx,&dy,MovementAccess::Air,1,1000));
    CHECK(dx==0);CHECK(dy==0);
    map.addForbidden(8,20,0);
    CHECK(map.routing().pathfindPointToPoint(4,4,12,4,&dx,&dy,MovementAccess::Air,1,1000));
    CHECK(dy!=0);
    for(int y=0;y<map.getH();++y) { map.addForbidden(6,y,0); map.addForbidden(24,y,0); }
    CHECK_FALSE(map.routing().pathfindPointToPoint(4,4,12,4,&dx,&dy,MovementAccess::Land,1,1000));
    CHECK(dx==0);CHECK(dy==0);
}

TEST_CASE("unreleased routing draft formats are rejected before reading runtime state" * doctest::test_suite("GradientPreparation"))
{
    for(Sint32 version:{170,VERSION_MINOR+1}) {
        auto* bytes=new GAGCore::MemoryStreamBackend;
        GAGCore::BinaryOutputStream output(bytes);
        output.writeText("draft routing","mapName");
        output.writeSint32(VERSION_MAJOR,"versionMajor");
        output.writeSint32(version,"versionMinor");
        const std::string data(bytes->getBuffer(),bytes->getPosition());
        GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(data.data(),data.size()));
        input.seekFromStart(0);
        MapHeader header;
        CHECK_FALSE(header.load(&input));
    }
}

TEST_CASE("map body seeks validate the position and signed stream range [save-format]" * doctest::test_suite("GradientPreparation"))
{
    GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(std::string(16, '\0')));
    input.seekFromStart(4);
    MapHeader header;
    for (const Uint32 offset : {0u, 3u, 17u, std::numeric_limits<Uint32>::max()})
    {
        header.setMapOffset(offset);
        CHECK_FALSE(header.seekToMap(&input));
        CHECK(input.getPosition() == 4);
    }
    header.setMapOffset(12);
    REQUIRE(header.seekToMap(&input));
    CHECK(input.getPosition() == 12);
}

TEST_CASE("saved gradient metadata is validated before replacing costs [save-format]" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world;
    auto& routing = world.game.map.routing();
    routing.gradientRuntime->loadingGradientVersion = VERSION_MINOR;
    const Uint16 costs[] = {1, 2};
    auto* backend = new GAGCore::MemoryStreamBackend;
    GAGCore::BinaryOutputStream output(backend);
    routing.saveGradient(&output, costs, 2, std::numeric_limits<Uint8>::max());
    GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(backend->takeContents()));

    Uint16* existing = new Uint16[2]{3, 4};
    const auto* original = existing;
    routing.recordFieldCost(existing, Map::SWIM_CLASS_EVEN);
    CHECK_THROWS_AS(routing.loadGradient(&input, existing, 2, true, Map::SWIM_CLASS_EVEN), std::runtime_error);
    const std::unique_ptr<Uint16[]> cleanup(existing);
    CHECK(existing == original);
    CHECK(existing[0] == 3);
    CHECK(routing.publishedCostClass(existing, -1) == Map::SWIM_CLASS_EVEN);
    routing.recordFieldCost(existing, -1);
}

TEST_CASE("forbidden paint permits air traversal and services but denies natural harvesting" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    for(bool constrained:{false,true}) {
        CAPTURE(constrained);
        glob2test::HeadlessGame world({.wDec=7,.hDec=7,.discovered=true,.clearImmobile=true,.header=true});
        auto& game=world.game;auto& map=game.map;
        auto* inn=world.addBuilding("inn",20,12);REQUIRE(inn);
        auto* flag=world.addBuilding("explorationflag",20,20);REQUIRE(flag);
        flag->unitStayRange=8;
        map.setResourceByIndex(18,12,WHEAT,1);
        map.setResourceByIndex(18,20,WOOD,1);map.addClearArea(18,20,0);
        map.addGuardArea(18,16,0);
        REQUIRE_FALSE(map.hasAirRoutingConstraints());
        for(int y=0;y<map.getH();++y) for(int x=0;x<map.getW();++x) map.addForbidden(x,y,0);
        CHECK_FALSE(map.hasAirRoutingConstraints());
        if(constrained) map.paintCell(60,60,VOID_HOLE);
        CHECK(map.hasAirRoutingConstraints()==constrained);
        CHECK(map.isFreeForMovement(9,8,AIR_MOVEMENT_CLASS,1));
        CHECK_FALSE(map.isFreeForMovement(9,8,0,1));
        int distance=-1,dx=0,dy=0;
        glob2test::awaitBuildingGradient(game,inn,AIR_MOVEMENT_CLASS,BuildingRoute::Footprint);
        glob2test::awaitBuildingGradient(game,flag,AIR_MOVEMENT_CLASS,BuildingRoute::Clearing);
        CHECK(map.routing().buildingAvailable(inn,MovementAccess::Air,8,8,&distance,BuildingRoute::Footprint));
        CHECK(distance>0);
        CHECK_FALSE(map.routing().buildingAvailable(inn,MovementAccess::Land,8,8,&distance,BuildingRoute::Footprint));
        CHECK(map.routing().buildingAvailable(flag,MovementAccess::Air,8,8,&distance,BuildingRoute::Clearing));
        // AIR shared fields follow the same cold asynchronous contract as
        // ground; availability/seed assertions require actual publication.
        glob2test::awaitGradient(game,[&]{return map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Air,false);});
        glob2test::awaitGradient(game,[&]{return map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false);});
        CHECK_FALSE(map.routing().materialAvailable(0,MaterialId::Food,MovementAccess::Air,8,8));
        CHECK_FALSE(map.routing().materialAvailable(0,MaterialId::Food,MovementAccess::Land,8,8));
        CHECK(glob2test::awaitGradient(game,[&]{return map.routing().getClearAreasGradient(0,MovementAccess::Air);})[map.coordToIndex(18,20)]==GRADIENT_AT_GOAL);
        CHECK(glob2test::awaitGradient(world.game,[&] { return map.routing().getClearAreasGradient(0,MovementAccess::Land); })[map.coordToIndex(18,20)]==GRADIENT_FORBIDDEN);
        CHECK(glob2test::awaitGradient(game,[&]{return map.routing().getGuardAreasGradient(0,MovementAccess::Air);})[map.coordToIndex(18,16)]==GRADIENT_AT_GOAL);
        CHECK(glob2test::awaitGradient(world.game,[&] { return map.routing().getGuardAreasGradient(0,MovementAccess::Land); })[map.coordToIndex(18,16)]==GRADIENT_FORBIDDEN);
        CHECK(map.routing().pathfindPointToPoint(8,8,12,8,&dx,&dy,MovementAccess::Air,1,100));
        CHECK(dx==1);CHECK(dy==0);
        CHECK_FALSE(map.routing().pathfindPointToPoint(8,8,12,8,&dx,&dy,MovementAccess::Land,1,100));
        // Warm both owner and immutable worker templates before repainting.
        auto snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
        gradient_preparation::MaterialSeedCache cache;
        std::vector<Uint16> output(map.size);
        REQUIRE(cache.trySeed(snapshot,0,WHEAT,AIR_MOVEMENT_CLASS,output.data(),nullptr));
        CHECK(output[map.coordToIndex(18,12)]==GRADIENT_UNREACHABLE);
        map.removeForbidden(18,12,0);
        snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
        REQUIRE(cache.trySeed(snapshot,0,WHEAT,AIR_MOVEMENT_CLASS,output.data(),nullptr));
        CHECK(output[map.coordToIndex(18,12)]==GRADIENT_AT_GOAL);
        map.addForbidden(18,12,0);
        map.routing().updateMaterialGradient(0,WHEAT,MovementAccess::Air,false);
        CHECK_FALSE(map.routing().materialAvailable(0,MaterialId::Food,MovementAccess::Air,8,8));
    }
}

TEST_CASE("ordinary air service choices keep geometric ranking without allocating fields" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    for (int purpose : {FEED, HEAL, WALK}) {
        CAPTURE(purpose);
        glob2test::HeadlessGame world({.wDec=7,.hDec=7,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
        auto& map=world.game.map;
        auto* unit=world.addUnit(purpose==WALK ? WORKER : EXPLORER,8,8);
        REQUIRE(unit);
        // Exercise a flying worker's training using its normal learnable skills.
        if (purpose==WALK) unit->performance[FLY]=32;
        const char* kind=purpose==FEED ? "inn" : purpose==HEAL ? "hospital" : "racetrack";
        auto* nearbyBuilding=world.addBuilding(kind,20,8);
        auto* distantBuilding=world.addBuilding(kind,18,18);
        REQUIRE(nearbyBuilding); REQUIRE(distantBuilding);
        for (auto* building : {nearbyBuilding,distantBuilding}) {
            building->setMaterial(WHEAT,20);
            building->updateCallLists();
            REQUIRE(building->canOfferService(unit,purpose));
        }
        const auto select=[&] {
            if (purpose==FEED) return world.team->findNearestFood(unit);
            if (purpose==HEAL) return world.team->findNearestHeal(unit);
            return world.team->findBestUpgrade(unit);
        };
        for (bool painted : {false,true}) {
            if (painted) for (int y=0;y<map.getH();++y) map.addForbidden(15,y,0);
            REQUIRE_FALSE(map.hasAirRoutingConstraints());
            CHECK(select()==nearbyBuilding);
            for (auto* building : {nearbyBuilding,distantBuilding}) {
                const auto slot=building->routeSlot(AIR_MOVEMENT_CLASS,BuildingRoute::Footprint);
                CHECK(building->globalGradient[slot]==nullptr);
            }
        }
        // A real terrain edit must switch selection to the shared route policy.
        map.paintCell(60,60,VOID_HOLE);
        REQUIRE(map.hasAirRoutingConstraints());
        for (auto* building : {nearbyBuilding,distantBuilding})
            glob2test::awaitBuildingGradient(world.game,building,AIR_MOVEMENT_CLASS,BuildingRoute::Footprint);
        REQUIRE(select()!=nullptr);
        for (auto* building : {nearbyBuilding,distantBuilding}) {
            const auto slot=building->routeSlot(AIR_MOVEMENT_CLASS,BuildingRoute::Footprint);
            CHECK(building->globalGradient[slot]!=nullptr);
        }
    }
}

TEST_CASE("pending escape guidance preserves a material assignment without consuming RNG" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
    auto& map=world.game.map;
    map.setResourceByIndex(12,12,WHEAT,1);
    REQUIRE(map.routing().materialGradients[0][WHEAT][0]==nullptr);
    map.routing().materialGradients[0][WHEAT][0]=new Uint16[map.size];
    std::fill_n(map.routing().materialGradients[0][WHEAT][0],map.size,GRADIENT_FORBIDDEN);
    EntityRandom random;
    random.seed(42,54);
    const auto before=random.exportState();
    int dx=9,dy=9;
    bool stopWork=true;
    CHECK(map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,4,4,&dx,&dy,&stopWork,nullptr)==StepResult::Pending);
    CHECK_FALSE(stopWork);
    CHECK(random.exportState()==before);
    CHECK(dx==9);
    CHECK(dy==9);
    CHECK(map.routing().lookupForbiddenGradient(0,MovementAccess::Land)==nullptr);
    REQUIRE(map.routing().gradientRuntime->fieldRequests.size()==1);
    CHECK(map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,4,4,&dx,&dy,&stopWork,nullptr)==StepResult::Pending);
    CHECK(map.routing().gradientRuntime->fieldRequests.size()==1);
}

TEST_CASE("material LRU retains a published result until its waiting reader observes it" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    for (bool abandoned : {false,true}) {
        CAPTURE(abandoned);
        glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
        auto& map=world.game.map;
        auto* consumer=world.addBuilding("inn",8,8);
        REQUIRE(consumer);
        map.routing().configureGradientPipeline(0,3);
        map.routing().setMaterialRoutingCacheBudget(map.size*sizeof(Uint16));
        const auto publish=[&] {
            map.routing().advanceGradientPipeline();
            map.routing().stagePeriodicGradientPreparation();
            map.game->snapshotStore().invalidateBoundary();
            map.routing().preparePendingGradient(map.game->snapshotStore().captureBoundary(*map.game));
            for (unsigned i=0;i<3;++i) map.routing().advanceGradientPipeline();
        };
        CHECK(map.routing().cachedMaterialGradientSlot(consumer,WHEAT,MovementAccess::Land,2)==nullptr);
        publish();
        REQUIRE(map.routing().cachedMaterialGradientSlot(consumer,WHEAT,MovementAccess::Land,2)!=nullptr);
        CHECK(map.routing().cachedMaterialGradientSlot(consumer,WOOD,MovementAccess::Land,2)==nullptr);
        publish();
        if (!abandoned) {
            CHECK(map.routing().cachedMaterialGradientSlot(consumer,WHEAT,MovementAccess::Land,2)==nullptr);
            REQUIRE(map.routing().cachedMaterialGradientSlot(consumer,WOOD,MovementAccess::Land,2)!=nullptr);
            CHECK(map.routing().cachedMaterialGradientSlot(consumer,WHEAT,MovementAccess::Land,2)==nullptr);
            CHECK(map.routing().gradientRuntime->fieldRequests.size()==1);
        } else {
            world.game.stepCounter+=GradientRuntime::MaterialReadHoldTicks-1;
            CHECK(map.routing().cachedMaterialGradientSlot(consumer,WHEAT,MovementAccess::Land,2)==nullptr);
            CHECK(map.routing().gradientRuntime->fieldRequests.empty());
            ++world.game.stepCounter;
            CHECK(map.routing().cachedMaterialGradientSlot(consumer,WHEAT,MovementAccess::Land,2)==nullptr);
            // A live building whose task changed no longer pins its old result.
            // The replacement request can now enter, even though no reader consumed Wood.
            REQUIRE(map.routing().gradientRuntime->fieldRequests.size()==1);
            CHECK(map.routing().gradientRuntime->fieldRequests.front().request.material==WHEAT);

        }
    }
}

TEST_CASE("ground refreshes preserve warm air material seeds across edits" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=7,.hDec=7,.discovered=true,.clearImmobile=true,.header=true});
    auto& game=world.game;auto& map=game.map;
    gradient_preparation::MaterialSeedCache cache;
    std::vector<Uint16> cached(map.size),reference(map.size);
    CHECK_FALSE(cache.trySeed({},0,WHEAT,WATER_ONLY_CLASS,cached.data(),nullptr));
    auto snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
    REQUIRE(cache.trySeed(snapshot,0,WHEAT,0,cached.data(),nullptr));
    CHECK(cache.airSignatures.empty());
    REQUIRE(cache.trySeed(snapshot,0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),nullptr));
    REQUIRE_FALSE(cache.airSignatures.empty());
    map.setResourceByIndex(18,12,WHEAT,1);
    map.markImmobileUnit(18,12,0);
    map.addForbidden(18,12,0);
    snapshot=SimulationSnapshot::capture(game,SimulationSnapshot::captureCatalog(game),SimulationSnapshot::Simulation);
    REQUIRE(cache.trySeed(snapshot,0,WHEAT,0,cached.data(),nullptr));
    CHECK(cached[map.coordToIndex(18,12)]==GRADIENT_FORBIDDEN);
    REQUIRE(cache.trySeed(snapshot,0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),nullptr));
    const auto run=[](auto fn) { fn(0,size_t(128*128)); };
    gradient_preparation::materialCells(map.stateView(),map.fogOfWar,0,WHEAT,AIR_MOVEMENT_CLASS,reference.data(),nullptr,run);
    CHECK(cached==reference);
    CHECK(cached[map.coordToIndex(18,12)]==GRADIENT_UNREACHABLE);
    // Device submissions consume this same prepared seed plane. The owner
    // optimization must agree too, including warm forbidden-only updates.
    for(int repeat=0;repeat<32;++repeat) map.routing().seedMaterialGradient(0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),false);
    REQUIRE(map.routing().gradientRuntime->resourceSeeds.valid);
    CHECK(cached==reference);
    map.removeForbidden(18,12,0);
    REQUIRE(map.routing().gradientRuntime->resourceSeeds.trySeed(map,0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),nullptr));
    CHECK(cached[map.coordToIndex(18,12)]==GRADIENT_AT_GOAL);
    map.addForbidden(18,12,0);
    REQUIRE(map.routing().gradientRuntime->resourceSeeds.trySeed(map,0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),nullptr));
    CHECK(cached==reference);
    // Reusing the cache for another world must discard the old air template.
    glob2test::HeadlessGame other({.wDec=7,.hDec=7,.discovered=true,.clearImmobile=true,.header=true});
    auto next=SimulationSnapshot::capture(other.game,SimulationSnapshot::captureCatalog(other.game),SimulationSnapshot::Simulation);
    REQUIRE(cache.trySeed(next,0,WHEAT,0,cached.data(),nullptr));
    CHECK(cache.airSignatures.empty());
    CHECK(cached[other.game.map.coordToIndex(18,12)]==GRADIENT_UNREACHABLE);
    // An unused air plane must not consume the ground-only cache budget.
    gradient_preparation::MaterialSeedCache limited;
    limited.budget=300*1024;
    REQUIRE(limited.trySeed(next,0,WHEAT,0,cached.data(),nullptr));
    CHECK_FALSE(limited.trySeed(next,0,WHEAT,AIR_MOVEMENT_CLASS,cached.data(),nullptr));
    CHECK(limited.airSignatures.empty());
    CHECK(limited.trySeed(next,0,WHEAT,0,cached.data(),nullptr));

}

TEST_CASE("ordinary air explorer recruitment does not create a combat field" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=7,.hDec=7,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
    auto& map=world.game.map;
    auto* flyer=world.addUnit(EXPLORER,8,8);
    auto* flag=world.addBuilding("explorationflag",20,8);
    REQUIRE(flyer); REQUIRE(flag);
    flag->unitStayRange=8;
    const int slot=flag->routeSlot(AIR_MOVEMENT_CLASS,BuildingRoute::Combat);
    for (bool painted : {false,true}) {
        if (painted) for(int y=0;y<map.getH();++y) map.addForbidden(15,y,0);
        REQUIRE_FALSE(map.hasAirRoutingConstraints());
        int distance=-1;
        REQUIRE(flag->considerUnitForExplorerFlag(flyer,&distance));
        CHECK(distance==map.warpDistSquare(8,8,20,8));
        CHECK(flag->globalGradient[slot]==nullptr);
    }
    map.paintCell(60,60,VOID_HOLE);
    REQUIRE(map.hasAirRoutingConstraints());
    glob2test::awaitBuildingGradient(world.game,flag,AIR_MOVEMENT_CLASS,BuildingRoute::Combat);
    int distance=-1;
    REQUIRE(flag->considerUnitForExplorerFlag(flyer,&distance));
    CHECK(flag->globalGradient[slot]!=nullptr);
}

TEST_CASE("ordinary flying building jobs and warrior recruitment avoid route fields" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    for (bool warrior : {false,true}) {
        CAPTURE(warrior);
        glob2test::HeadlessGame world({.wDec=7,.hDec=7,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
        auto& map=world.game.map;
        auto* unit=world.addUnit(warrior ? WARRIOR : WORKER,8,8);
        auto* building=world.addBuilding(warrior ? "warflag" : "inn",20,8);
        REQUIRE(unit); REQUIRE(building);
        unit->performance[FLY]=32;
        building->maxUnitWorking=building->desiredMaxUnitWorking=1;
        const auto route=warrior ? BuildingRoute::Combat : BuildingRoute::Footprint;
        const auto slot=building->routeSlot(AIR_MOVEMENT_CLASS,route);
        const auto eligible=[&](int* distance) {
            return warrior ? building->considerUnitForWarriorFlag(unit,distance)
                           : building->considerUnitForBuilding(unit,distance);
        };
        for (bool painted : {false,true}) {
            if (painted) for(int y=0;y<map.getH();++y) map.addForbidden(15,y,0);
            REQUIRE_FALSE(map.hasAirRoutingConstraints());
            int distance=-1;
            REQUIRE(eligible(&distance));
            CHECK(distance==map.warpDistMax(8,8,20,8));
            CHECK(building->globalGradient[slot]==nullptr);
        }
        map.paintCell(60,60,VOID_HOLE);
        REQUIRE(map.hasAirRoutingConstraints());
        glob2test::awaitBuildingGradient(world.game,building,AIR_MOVEMENT_CLASS,route);
        int distance=-1;
        REQUIRE(eligible(&distance));
        CHECK(building->globalGradient[slot]!=nullptr);
    }
}

TEST_CASE("absent natural sources return shared negative guidance without enrolling rebuilds" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    for (unsigned participants:{1u,2u,4u}) {
        CAPTURE(participants);
        glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
        auto& game=world.game; auto& map=game.map;
        map.configureCompute(participants); map.routing().configureGradientPipeline(participants-1,3);
        map.setResourceByIndex(8,8,WHEAT,1);
        const auto boundary=[&] {
            ++game.stepCounter; map.routing().advanceGradientPipeline();
            map.routing().stagePeriodicGradientPreparation();
            map.game->snapshotStore().invalidateBoundary();
            map.routing().preparePendingGradient(map.game->snapshotStore().captureBoundary(*map.game));
        };
        REQUIRE(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,8,8)==RouteResult::Pending);
        for (unsigned i=0;i<16 && !map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land);++i) boundary();
        REQUIRE(map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land)!=nullptr);
        REQUIRE(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,8,8)==RouteResult::Reachable);
        REQUIRE(map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land)[map.coordToIndex(8,8)]==GRADIENT_AT_GOAL);
        map.replaceResource(8,8,Resource{});
        REQUIRE_FALSE(map.hasMaterialSourceSlot(WHEAT));
        // Global source counts are an authoritative cheap negative answer, not
        // a cold cache miss. Depletion retains master's immediate behavior.
        REQUIRE(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,8,8)==RouteResult::Unreachable);
        const auto* field=map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land);
        REQUIRE(field!=nullptr);
        CHECK(std::all_of(field,field+map.size,[](Uint16 value){return value==GRADIENT_UNREACHABLE;}));
        // Neither repeated queries across movement classes nor periodic rounds
        // may turn absent materials into an endless stream of full-map work.
        for (unsigned i=0;i<32;++i) boundary();
        const auto jobs=map.routing().gradientPipelineStatus().jobs;
        for (unsigned i=0;i<32;++i) {
            for (int swim=0;swim<SWIM_CLASS_COUNT;++swim)
                CHECK(map.routing().getMaterialGradientSlot(0,WHEAT,movementAccessFromLegacy(swim))==field);
            boundary();
        }
        CHECK(map.routing().gradientPipelineStatus().jobs==jobs);
        CHECK(map.routing().gradientRuntime->fieldRequests.empty());
        EntityRandom random; int dx=0,dy=0; bool stopWork=false;
        CHECK(map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,8,8,&dx,&dy,&stopWork,nullptr)==StepResult::Blocked);
        CHECK(stopWork);
        // Reintroducing a source resumes the ordinary delayed refresh schedule,
        // including for a previously published generation retained at depletion.
        map.setResourceByIndex(12,12,WHEAT,1);
        REQUIRE(map.hasMaterialSourceSlot(WHEAT));
        // Warm adaptive refreshes are driven by movement demand, rather than
        // cache inspection. The demanded age cap bounds eventual replacement.
        for (unsigned i=0;i<128+map.routing().gradientPipelineStatus().delay
             && map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land)[map.coordToIndex(12,12)]!=GRADIENT_AT_GOAL;++i) {
            map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,8,8,&dx,&dy,&stopWork,nullptr);
            boundary();
        }
        REQUIRE(map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land)[map.coordToIndex(12,12)]==GRADIENT_AT_GOAL);
    }
}

TEST_CASE("stock changes during shared market work retain dirty demand through its fixed deadline" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
    auto& game=world.game; auto& map=game.map;
    auto catalog=nlohmann::json::parse(game.buildingsTypes.snapshotJson());
    auto& spec=catalog["variants"][game.buildingsTypes.getFinishedTypeNum("inn")];
    spec["properties"]["maxMaterial"][WHEAT]=20;
    spec["semantics"]["occupiesGround"]=false;
    auto& market=spec["semantics"]["market"];
    market["suppliesStock"]=true; market["suppliesStockExperiment"]="";
    market["suppliesStockMaterials"]={"food"}; market["pickupPenalty"]=7;
    game.buildingsTypes.loadSnapshotJson(catalog.dump());
    game.gameHeader.getExperiments().set(ExperimentId::MarketsV2,true);
    game.configureBuildingCatalog();
    map.configureCompute(2); map.routing().configureGradientPipeline(1,8);
    auto* supplier=world.addBuilding("inn",8,8); REQUIRE(supplier);
    supplier->setMaterial(WHEAT,10);
    const auto boundary=[&] {
        ++game.stepCounter; map.routing().advanceGradientPipeline();
        map.routing().stagePeriodicGradientPreparation();
        map.game->snapshotStore().invalidateBoundary();
        map.routing().preparePendingGradient(map.game->snapshotStore().captureBoundary(*map.game));
    };
    CHECK(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,12,8,nullptr,true)==RouteResult::Pending);
    for (unsigned i=0;i<16 && !map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land,true);++i) boundary();
    REQUIRE(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,12,8,nullptr,true)==RouteResult::Reachable);
    // An explicit refresh captures old stock; passage of time alone does not
    // reserve a replacement. Complete its output without advancing publication.
    game.stepCounter+=AdaptiveGradientState::MinimumInterval;
    map.routing().updateMaterialGradient(0,WHEAT,MovementAccess::Land,true);
    boundary();
    bool pending=false;
    map.routing().gradientRuntime->pipeline.forEachDestination([&](auto* slot) {
        if (slot==&map.routing().marketMaterialGradients[0][WHEAT][0]) pending=true;
    });
    REQUIRE(pending);
    map.routing().finishGradientPipeline();
    const auto jobs=map.routing().gradientPipelineStatus().jobs;
    supplier->setMaterial(WHEAT,0);
    map.routing().dirtyMarketGradientsSlot(0,WHEAT);
    // A real explicit recovery request during flight must coalesce while
    // retaining the changed-world recovery requirement.
    map.routing().updateMaterialGradient(0,WHEAT,MovementAccess::Land,true);
    const GradientFieldKey key{GradientFieldFamily::Markets,0,0,WHEAT};
    for (unsigned i=1;i<8;++i) {
        boundary();
        CHECK(map.routing().gradientRuntime->adaptive.fields.at(key).reactive);
        CHECK(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,12,8,nullptr,true)==RouteResult::Reachable);
    }
    boundary(); // Original captured stock still publishes exactly at its deadline.
    CHECK(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,12,8,nullptr,true)==RouteResult::Reachable);
    CHECK(map.routing().gradientPipelineStatus().jobs==jobs);
    for (unsigned i=8;i<AdaptiveGradientState::MinimumInterval;++i) boundary();
    CHECK(map.routing().gradientPipelineStatus().jobs==jobs+1); // Dirty follow-up captured after publication.
    CHECK_FALSE(map.routing().gradientRuntime->adaptive.fields.at(key).reactive);
    for (unsigned i=0;i<8;++i) boundary();
    CHECK(map.routing().queryMaterialDistance(0,WHEAT,MovementAccess::Land,12,8,nullptr,true)==RouteResult::Unreachable);
}

TEST_CASE("blocked live guidance and removed material goals deduplicate delayed refresh demand" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    for (unsigned scenario=0;scenario<4;++scenario) {
        CAPTURE(scenario);
        glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
        auto& map=world.game.map;
        map.setResourceByIndex(20,20,WHEAT,1); // Keep a real source beyond the stale local goal.
        map.configureCompute(2); map.routing().configureGradientPipeline(1,3);
        // These hand-installed warm fields represent a prior capture at0.
        // Recovery deduplication is tested at the next eligible minimum8 age.
        world.game.stepCounter=AdaptiveGradientState::MinimumInterval;
        EntityRandom random; random.seed(42,54);
        int dx=0,dy=0; bool stopWork=false;
        const auto blockNeighbors=[&] {
            for (int direction=0;direction<8;++direction)
                map.setResourceByIndex(8+tabClose[direction][0],8+tabClose[direction][1],WHEAT,1);
        };
        if (scenario==0) { // a removed material goal requests a refresh without consuming RNG.
            map.routing().materialGradients[0][WHEAT][0]=new Uint16[map.size];
            std::fill_n(map.routing().materialGradients[0][WHEAT][0],map.size,GRADIENT_AT_GOAL);
            const auto before=random.exportState();
            GradientExecutionAudit audit;
            for (unsigned i=0;i<16;++i)
                CHECK(map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,8,8,&dx,&dy,&stopWork,nullptr)==StepResult::AtGoal);
            CHECK(random.exportState()==before);
            CHECK_FALSE(stopWork);
            REQUIRE(map.routing().gradientRuntime->fieldRequests.size()==1);
            CHECK(map.routing().gradientRuntime->fieldRequests.front().slot==&map.routing().materialGradients[0][WHEAT][0]);
            CHECK(audit.totals().owner==0);
        }
        if (scenario==1) { // a locally blocked material route requests its own field.
            map.routing().materialGradients[0][WHEAT][0]=new Uint16[map.size];
            std::fill_n(map.routing().materialGradients[0][WHEAT][0],map.size,GRADIENT_AT_GOAL-32);
            blockNeighbors();
            GradientExecutionAudit audit;
            for (unsigned i=0;i<16;++i)
                CHECK(map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,8,8,&dx,&dy,&stopWork,nullptr)==StepResult::Blocked);
            REQUIRE(map.routing().gradientRuntime->fieldRequests.size()==1);
            CHECK(map.routing().gradientRuntime->fieldRequests.front().slot==&map.routing().materialGradients[0][WHEAT][0]);
            CHECK(audit.totals().owner==0);
        }
        if (scenario==2) { // local escape blockage requests an earlier forbidden field.
            // Escape is required only inside a forbidden area. An outside tile
            // is a valid arrival and must not count as a stalled escape query.
            map.addForbidden(8,8,0);
            map.routing().forbiddenGradient[0][0]=new Uint16[map.size];
            std::fill_n(map.routing().forbiddenGradient[0][0],map.size,GRADIENT_AT_GOAL);
            blockNeighbors();
            GradientExecutionAudit audit;
            for (unsigned i=0;i<16;++i)
                CHECK(map.routing().queryForbiddenStep(nullptr,0,MovementAccess::Land,8,8,&dx,&dy)==StepResult::Blocked);
            REQUIRE(map.routing().gradientRuntime->fieldRequests.size()==1);
            CHECK(map.routing().gradientRuntime->fieldRequests.front().slot==&map.routing().forbiddenGradient[0][0]);
            CHECK(audit.totals().owner==0);
        }
        if (scenario==3) { // complete unreachable material and escape fields do not create urgent requests.
            map.routing().materialGradients[0][WHEAT][0]=new Uint16[map.size];
            map.routing().forbiddenGradient[0][0]=new Uint16[map.size];
            std::fill_n(map.routing().materialGradients[0][WHEAT][0],map.size,GRADIENT_UNREACHABLE);
            std::fill_n(map.routing().forbiddenGradient[0][0],map.size,GRADIENT_UNREACHABLE);
            CHECK(map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,8,8,&dx,&dy,&stopWork,nullptr)==StepResult::Blocked);
            CHECK(stopWork);
            CHECK(map.routing().queryForbiddenStep(nullptr,0,MovementAccess::Land,8,8,&dx,&dy)==StepResult::Blocked);
            CHECK(map.routing().gradientRuntime->fieldRequests.empty());
        }
    }
}

TEST_CASE("a locally blocked consumer field refreshes its stable supplier-cache destination" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
    auto& game=world.game; auto& map=game.map;
    auto catalog=nlohmann::json::parse(game.buildingsTypes.snapshotJson());
    auto& buyer=catalog["variants"][game.buildingsTypes.getFinishedTypeNum("inn")];
    buyer["properties"]["maxMaterial"][WHEAT]=20;
    buyer["semantics"]["market"]["fetchesDirectStock"]=true;
    buyer["semantics"]["market"]["fetchesDirectStockMaterials"]={"food"};
    auto& source=catalog["variants"][game.buildingsTypes.getFinishedTypeNum("hospital")];
    source["properties"]["maxMaterial"][WHEAT]=20;
    source["semantics"]["market"]["suppliesStock"]=false;
    source["semantics"]["market"]["suppliesDirectStock"]=true;
    source["semantics"]["market"]["suppliesDirectStockMaterials"]={"food"};
    game.buildingsTypes.loadSnapshotJson(catalog.dump()); game.configureBuildingCatalog();
    map.configureCompute(2); map.routing().configureGradientPipeline(1,3);
    auto* consumer=world.addBuilding("inn",4,4); auto* supplier=world.addBuilding("hospital",20,20);
    REQUIRE(consumer); REQUIRE(supplier); supplier->setMaterial(WHEAT,10);
    REQUIRE(map.routing().materialSupplyModesSlot(consumer,WHEAT)==2);
    CHECK(map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer)==nullptr);
    for (unsigned i=0;i<16 && !map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer);++i) {
        ++game.stepCounter; map.routing().advanceGradientPipeline();
        map.routing().stagePeriodicGradientPreparation();
        map.game->snapshotStore().invalidateBoundary();
        map.routing().preparePendingGradient(map.game->snapshotStore().captureBoundary(*map.game));
    }
    const auto* field=map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer);
    REQUIRE(field!=nullptr);
    REQUIRE(field[map.coordToIndex(12,12)]>GRADIENT_UNREACHABLE);
    REQUIRE(field[map.coordToIndex(12,12)]<GRADIENT_AT_GOAL);
    REQUIRE(map.routing().gradientRuntime->materialFields.size()==1);
    auto& entry=map.routing().gradientRuntime->materialFields.begin()->second;
    for (int direction=0;direction<8;++direction)
        map.setResourceByIndex(12+tabClose[direction][0],12+tabClose[direction][1],WHEAT,1);
    // Isolate local blockage from the cache's independent age/topology refresh.
    entry.topology=map.topologyGeneration; entry.builtStep=game.stepCounter;
    REQUIRE(map.routing().gradientRuntime->fieldRequests.empty());
    EntityRandom random; int dx=0,dy=0; bool stopWork=false;
    GradientExecutionAudit audit;
    for (unsigned i=0;i<16;++i)
        CHECK(map.routing().queryMaterialStep(random,0,WHEAT,MovementAccess::Land,12,12,&dx,&dy,&stopWork,consumer)==StepResult::Blocked);
    REQUIRE(map.routing().gradientRuntime->fieldRequests.size()==1);
    const auto& request=map.routing().gradientRuntime->fieldRequests.front();
    CHECK(request.slot==&entry.published);
    CHECK(request.request.modes==entry.modes);
    CHECK(request.request.consumer==entry.consumer);
    CHECK(audit.totals().owner==0);
}

TEST_CASE("the version-152 checksum adapter excludes newly introduced publication state" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.header=true});
    auto& map=world.game.map;
    map.setResourceByIndex(12,12,WHEAT,1);
    const auto legacy=map.checkSum(true,false,ChecksumScheme::Legacy152);
    const auto current=map.checkSum(true,false,ChecksumScheme::Current);
    REQUIRE(map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land)==nullptr);
    CHECK(map.checkSum(true,false,ChecksumScheme::Legacy152)==legacy);
    CHECK(map.checkSum(true,false,ChecksumScheme::Current)!=current);
}

TEST_CASE("consumer pool changes hard-supersede ground supplier fields at a stable identity" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    for (bool publishFirst : {false,true}) {
        CAPTURE(publishFirst);
        glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
        auto& game=world.game; auto& map=game.map;
        auto catalog=nlohmann::json::parse(game.buildingsTypes.snapshotJson());
        for (const auto* name : {"inn","hospital"}) {
            auto& variant=catalog["variants"][game.buildingsTypes.getFinishedTypeNum(name)];
            variant["properties"]["maxMaterial"][WHEAT]=20;
            auto& market=variant["semantics"]["market"];
            market["suppliesStock"]=false;
            market["suppliesDirectStock"]=true;
            market["suppliesDirectStockMaterials"]={"food"};
            market["fetchesDirectStock"]=true;
            market["fetchesDirectStockMaterials"]={"food"};
        }
        game.buildingsTypes.loadSnapshotJson(catalog.dump()); game.configureBuildingCatalog();
        map.configureCompute(2); map.routing().configureGradientPipeline(1,3);
        auto* consumer=world.addBuilding("inn",4,4);
        auto* supplier=world.addBuilding("hospital",20,20);
        REQUIRE(consumer); REQUIRE(supplier);
        // Exercise pool membership independently of slot/type/script identity.
        // Both configurations have the same supply modes and private cache key.
        consumer->sharedMaterials=nullptr;
        supplier->sharedMaterials=world.team->teamMaterials;
        supplier->setMaterial(WHEAT,10);
        const auto identity=consumer->scriptIdentity;
        const auto type=consumer->typeNum;
        const auto boundary=[&] {
            ++game.stepCounter; map.routing().advanceGradientPipeline();
            map.routing().stagePeriodicGradientPreparation();
            map.game->snapshotStore().invalidateBoundary();
            map.routing().preparePendingGradient(map.game->snapshotStore().captureBoundary(*map.game));
        };
        REQUIRE(map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer)==nullptr);
        if (publishFirst) {
            for (unsigned i=0;i<16 && !map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer);++i) boundary();
            const auto* field=map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer);
            REQUIRE(field!=nullptr);
            REQUIRE(field[map.coordToIndex(12,12)]>GRADIENT_UNREACHABLE);
        } else {
            boundary(); // An admitted private output holds the old pool policy.
            map.routing().finishGradientPipeline(); // Completion must not publish it early.
        }
        consumer->sharedMaterials=world.team->teamMaterials;
        REQUIRE(consumer->scriptIdentity==identity); REQUIRE(consumer->typeNum==type);
        CHECK(map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer)==nullptr);
        CHECK(map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer)==nullptr);
        REQUIRE(map.routing().gradientRuntime->materialFields.size()==1);
        CHECK(map.routing().gradientRuntime->materialFields.begin()->second.excludesShared);
        for (unsigned i=0;i<16 && !map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer);++i) boundary();
        const auto* field=map.routing().lookupMaterialGradientSlot(0,WHEAT,MovementAccess::Land,false,consumer);
        REQUIRE(field!=nullptr);
        CHECK(field[map.coordToIndex(12,12)]==GRADIENT_UNREACHABLE);
        // The shared supplier remains stocked: exclusion, not depletion, removed it.
        CHECK(supplier->material(WHEAT)==10);
        map.routing().finishGradientPipeline();

    }
}

TEST_CASE("released ground and air draft routing layouts remain independent" * doctest::test_suite("GradientPreparation"))
{
    CHECK(hasSnapshotChecksumMetadata(168));
    CHECK(hasSnapshotChecksumMetadata(169));
    CHECK_FALSE(hasSnapshotChecksumMetadata(171));
    CHECK(hasSnapshotChecksumMetadata(172));
    CHECK(hasSnapshotChecksumMetadata(173));
    CHECK(hasDelayedGradientState(169));
    CHECK_FALSE(hasDelayedGradientState(171));
    CHECK_FALSE(hasDelayedGradientState(172));
    CHECK(hasDelayedGradientState(173));
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=2,.header=true});
    auto& map=world.game.map;
    for (int team=0;team<2;++team) for (int movement=0;movement<SWIM_CLASS_COUNT;++movement) {
        const unsigned oldMaterial=(team*(MaterialSlotCount+2)+WHEAT)*SWIM_CLASS_COUNT+movement;
        CHECK(map.routing().gradientDestination(oldMaterial,SWIM_CLASS_COUNT)==&map.routing().materialGradients[team][WHEAT][movement]);
        CHECK(map.routing().gradientDestination(5000+team*SWIM_CLASS_COUNT+movement,SWIM_CLASS_COUNT)==&map.routing().forbiddenGradient[team][movement]);
        auto* slot=&map.routing().materialGradients[team][WHEAT][movement];
        CHECK(map.routing().gradientDestination(map.routing().gradientDestination(slot))==slot);
    }
    auto* air=&map.routing().materialGradients[1][WHEAT][AIR_MOVEMENT_CLASS];
    CHECK(map.routing().gradientDestination(map.routing().gradientDestination(air))==air);
}

TEST_CASE("weighted AIR market oracle follows live pickup and uses AIR cost buckets" * doctest::test_suite("GradientPreparation"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::HeadlessGame world({.wDec=5,.hDec=5,.teams=1,.discovered=true,.clearImmobile=true,.loadDefaultRace=true,.header=true});
    auto& game=world.game;auto& map=game.map;
    auto catalog=nlohmann::json::parse(game.buildingsTypes.snapshotJson());
    auto& spec=catalog["variants"][game.buildingsTypes.getFinishedTypeNum("inn")];
    spec["properties"]["maxMaterial"][WHEAT]=20;spec["semantics"]["occupiesGround"]=false;
    auto& market=spec["semantics"]["market"];market["suppliesStock"]=true;market["suppliesStockExperiment"]="";
    market["suppliesStockMaterials"]={"food"};market["pickupPenalty"]=7;
    game.buildingsTypes.loadSnapshotJson(catalog.dump());game.gameHeader.getExperiments().set(ExperimentId::MarketsV2,true);game.configureBuildingCatalog();
    map.game=nullptr;
    map.importTerrainDefinitions(R"({"schemaVersion":1,"terrains":[{"key":"test:air-oracle-hazard","name":"Air hazard","base":"grass","properties":{"airHealthQ8":-256},"appearance":"grass"}]})");
    map.setGame(&game);map.paintCell(12,8,*map.terrainRegistry().find("test:air-oracle-hazard"));
    CHECK(map.terrainQueueBuckets()==64);CHECK(map.movementQueueBuckets(AIR_MOVEMENT_CLASS)==256);
    auto* supplier=world.addBuilding("inn",20,20);REQUIRE(supplier);supplier->setMaterial(WHEAT,10);
    map.routing().configureGradientPipeline(0,3);
    const auto* live=glob2test::awaitGradient(game,[&](){return map.routing().getMaterialGradientSlot(0,WHEAT,MovementAccess::Air,true);});REQUIRE(live);
    CHECK(*std::max_element(live,live+map.size)<GRADIENT_AT_GOAL);
    Sint32 tx=0,ty=0;int distance=0;
    REQUIRE(glob2test::materialPlanningTarget(map,0,WHEAT,MovementAccess::Air,8,8,&tx,&ty,&distance,true,nullptr));
    Sint32 px=0,py=0;CHECK_FALSE(map.routing().getGlobalGradientDestination(live,8,8,&px,&py));CHECK(px==tx);CHECK(py==ty);
    const GradientFieldKey key{GradientFieldFamily::Markets,0,AIR_MOVEMENT_CLASS,WHEAT};EntityRandom random;random.seed(42,54);
    GradientQueryContext context{key,8,8,random};context.mode=GradientQueryContext::Mode::DirectFlight;
    const auto expected=direct_flight::select(8,8,tx,ty,map.getW(),map.getH(),[&](int x,int y){return map.isFreeForMovement(x,y,AIR_MOVEMENT_CLASS,1);});
    const auto result=map.routing().selectGradientQuery(context,live);CHECK(result.moved);CHECK(result.goalValid);CHECK(result.dx==expected.dx);CHECK(result.dy==expected.dy);
    const auto path=(glob2test::artifactDir()/"weighted-air-oracle.csv").string();ResourceGradientProbe probe(path.c_str());std::vector<Uint16> fresh;
    const auto checksum=game.checkSum();CHECK_NOTHROW(probe.rebuildFresh(map,key,fresh));CHECK(fresh==std::vector<Uint16>(live,live+map.size));CHECK(game.checkSum()==checksum);
    CHECK_NOTHROW(probe.observe(map,context,live));CHECK(game.checkSum()==checksum);
}
