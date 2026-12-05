// SPDX-License-Identifier: GPL-3.0-or-later
#include "HeadlessGlobals.h"
#include "Map.h"
#include "ProfileNeeds.h"
#include "HeadlessGame.h"
#include "GameFixtures.h"
#include "Continuation.h"
#include <PerformanceTelemetry.h>
#include "ComputeTelemetry.h"
#include <vector>
#include <cmath>
#include <algorithm>
#include "GlobalContainer.h"
#include "Game.h"
#include "GameGUI.h"
#include "GameGUIKeyActions.h"
#include "MapEditKeyActions.h"
#include "FileManager.h"
#include "Version.h"
#include <SDL3/SDL.h>
#include <fstream>
#include <string>
#include <utility>
#include <initializer_list>
#include <stdexcept>
#include "TextStream.h"
#include "Unit.h"
#include "scripting/javascript/ScriptObservations.h"
#include "Bullet.h"
#include "Sector.h"
#include "EndGameScreen.h"
#include "UIRecordingCanvas.h"
#include "ReplayReader.h"
#include "ReplayTelemetry.h"
#include "FileFormatVersions.h"
#include "OrderMessages.h"
#include "Order.h"
#include "Player.h"
#include "Utilities.h"
#include "AIImplementation.h"
#include <set>
#include "Toolkit.h"
#include "StringTable.h"
#include <SDL3_image/SDL_image.h>
#include <filesystem>
#include "BinaryStream.h"
#include "StreamBackend.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <nlohmann/json.hpp>
#include "Building.h"
#include "SGSL.h"

static void require(bool ok, const char* message)
{
	GLOB2_REQUIRE(ok, message);
}

// Totals as the metric catalog shows them: every unit born, and every new
// building completed (the first band of "construction").
static double birthsCounted(const GameplayMeasurements &m)
{
	return Stats::metricById("births").value(m);
}
static double buildingsCompleted(const GameplayMeasurements &m)
{
	return Stats::metricById("construction").bands[GameplayMeasurements::NEW_BUILDING].value(m);
}

// Named in friend declarations (Unit.h, Building.h), so it stays outside the anonymous namespace.
struct TeamStatsMeasurementFixture
{
	static void allowConversion(Building *b) { b->canNotConvertUnitTimer = 0; }
	static void fire(Building *b)
	{
		b->shootingCooldown = 0;
		b->bullets = 1;
		glob2test::prepareTurretTargets(*b);
		b->turretStep(0);
	}
	static void medical(Unit *u) { u->handleMedical(); }
	static void activity(Unit *u) { u->handleActivity(); }
	static void magic(Unit *u) { u->handleMagic(); }
	static void displacement(Unit *u) { u->handleDisplacement(); }
	static void clear(Unit *u) { u->tryClaimClearingAreaForHarvesting(); }
	static void clearForBuilding(Unit *u) { u->handleMovementClearingResources(); }
	static void partial(Unit *u) { u->applyPartialInsideBenefit(); }
	static void ammunition(Building *b) { b->convertStoneToBullet(); }

	GameGUI gui;
	Game &game = gui.game;
	glob2test::BoundGameRandom random{game};
	TeamStatsMeasurementFixture()
	{
        game.gameHeader.setRandomSeed(19);
        if (glob2test::currentTestSuite() == "JavaScriptLifecycle")
        {
            // Both the serialized game seed and live simulation stream must
            // be explicit; defaults otherwise depend on time and test order.
            setSyncRandSeed(19);
        }
		game.map.setSize(5, 5, GRASS);
		game.map.setGame(&game);
		for (int t = 0; t < 2; ++t)
		{
			game.addTeam(t);
			game.teams[t]->race.loadDefault();
		}
        if (glob2test::currentTestSuite() == "JavaScriptLifecycle")
            require(game.sgslScript.compileScript(&game, "").type == ErrorReport::ET_OK,
                    "initialize the empty legacy scripting backend before saving");
	}
	Building *building(const char *name, int x = 8, int y = 8, int team = 0, bool site = false,
					   int level = 0)
	{
		int type = globalContainer->buildingsTypes.getTypeNum(name, level, site);
		require(type >= 0, "scenario building type exists");
		auto *b = game.addBuilding(x, y, type, team);
		require(b != nullptr, "scenario building exists");
		game.map.setBuilding(x, y, b->type->width, b->type->height, b->gid);
		return b;
	}
	Unit *unit(int type = WORKER, int x = 20, int y = 20, int team = 0)
	{
		auto *u = game.addUnit(x, y, team, type, 0, 0, 0, 0);
		require(u != nullptr, "scenario unit exists");
		return u;
	}
	void inside(Unit *u, Building *b, int purpose, int timeout = 0)
	{
		u->clearOccupiedMapSlot();
		u->posX = b->getMidX();
		u->posY = b->getMidY();
		u->attachedBuilding = b;
		u->setTargetBuilding(b);
		u->activity = Unit::ACT_UPGRADING;
		u->displacement = Unit::DIS_INSIDE;
		u->movement = Unit::MOV_INSIDE;
		u->destinationPurpose = purpose;
		u->insideTimeout = timeout;
		b->unitsInside.push_back(u);
	}
};

namespace
{

static void compare(TeamStats& expected, TeamStats& actual)
{
	require(expected.measurements() == actual.measurements(),
			"new measurement totals and snapshots survive loading");
	require(expected.coverageStartTick == actual.coverageStartTick &&
				expected.extendedCoverageStartTick == actual.extendedCoverageStartTick &&
				expected.labourCoverageStartTick == actual.labourCoverageStartTick &&
				expected.coverageBuildingTick == actual.coverageBuildingTick &&
				expected.coverageBuildingGeneration == actual.coverageBuildingGeneration &&
				expected.coverageBuildings == actual.coverageBuildings &&
				expected.measurementHistory == actual.measurementHistory,
			"timestamped measurement coverage and history survive loading");
	const auto &a = *expected.getLatestStat();
	const auto& b = *actual.getLatestStat();
    require(a.totalUnit == b.totalUnit && a.totalHP == b.totalHP,
            "latest population and health survive loading and sampling");
    require(a.needFood == b.needFood && a.needFoodCritical == b.needFoodCritical &&
            a.needFoodNoInns == b.needFoodNoInns && a.needHeal == b.needHeal &&
            a.needNothing == b.needNothing, "Numbi medical-demand snapshot is unchanged");
    require(a.totalFree == b.totalFree && a.totalNeeded == b.totalNeeded,
            "smoothed labor totals are unchanged");
    for (int type = 0; type < NB_UNIT_TYPE; ++type)
        require(expected.getTotalUnits(type) == actual.getTotalUnits(type) &&
                expected.getFreeUnits(type) == actual.getFreeUnits(type), "per-type population and smoothing match");
    for (int level = 0; level < NB_UNIT_LEVELS; ++level)
        require(expected.getWorkersLevel(level) == actual.getWorkersLevel(level) &&
                a.totalNeededPerLevel[level] == b.totalNeededPerLevel[level], "per-level labor matches");
    require(expected.getWorkersBalance() == actual.getWorkersBalance(), "labor balance matches");
    const auto& historyA = expected.getEndOfGameStats();
    const auto& historyB = actual.getEndOfGameStats();
    require(historyA.size() == historyB.size(), "loading does not append an end-game sample");
    for (size_t i = 0; i < historyA.size(); ++i)
        for (int field = 0; field < EndOfGameStat::TYPE_NB_STATS; ++field)
            require(historyA[i].value[field] == historyB[i].value[field], "end-game history matches");
}

static void sample(Game& game, unsigned tick)
{
    auto* unit = game.teams[0]->myUnits[0];
    unit->hungry = (tick % 11 < 5) ? 0 : unit->trigHungry + 100;
    unit->medical = (tick % 17 < 8) ? Unit::MED_DAMAGED : Unit::MED_FREE;
    game.stepCounter = tick;
    game.teams[0]->stats.step(game.teams[0]);
}

static std::unique_ptr<GameGUI> roundTrip(Game& game)
{
    const auto bytes = glob2test::saveGameBytes(game, "team statistics regression");
    if (glob2test::currentTestSuite()=="JavaScriptLifecycle")
        glob2test::writeFile(glob2test::artifactDir()/"lifecycle.game",bytes);
    return glob2test::loadGameGUI(bytes);
}

class LocatedOutput : public GAGCore::BinaryOutputStream
{
public:
  using BinaryOutputStream::writeEnterSection;
  size_t statsPosition = 0, smoothingPosition = 0, coveragePosition = 0,
		 measurementCountPosition = 0, probabilityPosition = 0;
  void writeEnterSection(std::string_view name) override
  {
      if (name == "winProbability") probabilityPosition = getPosition();
      BinaryOutputStream::writeEnterSection(name);
  }
  void writeUint32(Uint32 value, std::string_view name) override
  {
	  if (name == "coverageStartTick")
		  coveragePosition = getPosition();
	  if (name == "measurementCount")
		  measurementCountPosition = getPosition();
	  BinaryOutputStream::writeUint32(value, name);
  }
  explicit LocatedOutput(GAGCore::StreamBackend *backend) : BinaryOutputStream(backend) {}
  void writeSint32(Sint32 value, std::string_view name) override
  {
	  if (name == "statsIndex")
		  statsPosition = getPosition();
	  if (name == "smoothedIndex")
		  smoothingPosition = getPosition();
	  BinaryOutputStream::writeSint32(value, name);
  }
};

static void malformedStats(Game& game)
{
    auto* bytes = new GAGCore::MemoryStreamBackend;
    LocatedOutput writer(bytes);
    game.save(&writer, false, "invalid statistics regression");
    require(writer.statsPosition && writer.smoothingPosition, "new statistics indices are in the save");
    bytes->seekFromEnd(0);
    const std::string original(bytes->getBuffer(), bytes->getPosition());
    const std::pair<size_t, int> cases[] = {{writer.statsPosition, -1}, {writer.statsPosition, 128},
        {writer.smoothingPosition, -1}, {writer.smoothingPosition, 32}};
    for (const auto& entry : cases)
    {
        auto* corrupt = new GAGCore::MemoryStreamBackend(original.data(), original.size());
        GAGCore::BinaryOutputStream patch(corrupt);
        patch.seekFromStart(entry.first);
        patch.writeSint32(entry.second, "invalidIndex");
        auto* copy = new GAGCore::MemoryStreamBackend(*corrupt);
        copy->seekFromStart(0);
        GAGCore::BinaryInputStream reader(copy);
        GameGUI loaded;
        bool rejected = false;
        try { loaded.game.load(&reader); }
        catch (const std::runtime_error& error)
        { rejected = std::string(error.what()) == "Invalid team statistics sampling index"; }
        require(rejected, "invalid sampling index reaches the statistics validator");
    }
	for (size_t position : {writer.coveragePosition, writer.measurementCountPosition})
	{
		auto *corrupt = new GAGCore::MemoryStreamBackend(original.data(), original.size());
		GAGCore::BinaryOutputStream patch(corrupt);
		patch.seekFromStart(position);
		patch.writeUint32(0xffffffff, "invalidMeasurement");
		auto *copy = new GAGCore::MemoryStreamBackend(*corrupt);
		copy->seekFromStart(0);
		GAGCore::BinaryInputStream reader(copy);
		GameGUI loaded;
		bool rejected = false;
		try
		{
			loaded.game.load(&reader);
		}
		catch (const std::runtime_error &error)
		{
			rejected = std::string(error.what()) == "Invalid gameplay statistics coverage";
		}
		require(rejected, "malformed measurement coverage/count is rejected");
	}
	for (const size_t length :
		 {writer.statsPosition + 2, writer.smoothingPosition + 2, writer.smoothingPosition + 6,
		  writer.coveragePosition + 2, writer.measurementCountPosition + 2,
		  writer.measurementCountPosition + 12})
	{
		GAGCore::BinaryInputStream reader(new GAGCore::MemoryStreamBackend(original.data(), length));
        reader.seekFromStart(0);
        GameGUI loaded;
        bool rejected = false;
        try { loaded.game.load(&reader); }
        catch (const std::runtime_error& error)
        { rejected = std::string(error.what()).find("Incomplete binary field:") == 0; }
        require(rejected, "truncated statistics reach the checked field reader");
	}
}

static void textRoundTrip()
{
    // Exercise the new named fields independently of the legacy end-game text labels.
    GameGUI gui;
    Game& game = gui.game;
    game.map.setSize(5, 5, GRASS);
    game.map.setGame(&game);
    game.addTeam();
    game.teams[0]->race.loadDefault();
    require(game.addUnit(5, 5, 0, WORKER, 0, 0, 0, 0) != nullptr, "text fixture worker exists");
    for (unsigned tick = 1; tick <= 77; ++tick) sample(game, tick);
    game.teams[0]->stats.recordWinProbability(0, 400, "text-model");
    game.teams[0]->stats.recordWinProbability(77, 600, "text-model");
    auto* bytes = new GAGCore::MemoryStreamBackend;
    GAGCore::TextOutputStream writer(bytes);
    game.teams[0]->save(&writer);
    writer.flush();
    auto copy = std::make_unique<GAGCore::MemoryStreamBackend>(*bytes);
    copy->seekFromStart(0);
    GAGCore::TextInputStream reader(copy.get());
    GameGUI loaded;
    loaded.game.map.setSize(5, 5, GRASS);
    loaded.game.map.setGame(&loaded.game);
    loaded.game.addTeam();
    require(loaded.game.teams[0]->load(&reader, &globalContainer->buildingsTypes, VERSION_MINOR), "text team save loads");
    require(loaded.game.teams[0]->stats.getWinProbabilityModel() == "text-model" &&
            loaded.game.teams[0]->stats.getWinProbabilityHistory().size() == 2 &&
            loaded.game.teams[0]->stats.winProbabilityAreaTwice() == 77000,
            "text saves retain probability model, explicit ticks and integral");
    compare(game.teams[0]->stats, loaded.game.teams[0]->stats);
    const unsigned start = game.stepCounter;
    for (unsigned i = 1; i <= 65; ++i)
    {
        sample(game, start + i);
        sample(loaded.game, start + i);
        compare(game.teams[0]->stats, loaded.game.teams[0]->stats);
    }
}

using Measurements = GameplayMeasurements;


static void measurementScenarios()
{
	{
		TeamStatsMeasurementFixture w;
		auto *u = w.unit(WORKER,20,20);
		u->hp = u->performance[HP] / 4;
		u->hungry = Unit::HUNGRY_MAX / 2;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
				if (dx || dy) w.game.map.setGroundUnit(20+dx,20+dy,u->gid);
		auto &stats = w.game.teams[0]->stats;
		stats.sampleTraps(w.game.teams[0]);
		require(stats.measurements().trappedUnits[0][WORKER] == 0 &&
			stats.measurements().trappedUnits[1][WORKER] == 1,
			"temporary occupancy is separate from structural blockage");
		require(stats.measurements().lowHP[0][WORKER] == 1 &&
			stats.measurements().lowFood[1][WORKER] == 1 &&
			stats.measurements().lowFood[0][WORKER] == 0,
			"health and food cutoffs are inclusive and independent");
	}
	{
		TeamStatsMeasurementFixture w;
		Building *b = w.building("inn",8,8);
		auto &stats = w.game.teams[0]->stats;
		stats.sampleTraps(w.game.teams[0]);
		w.game.map.rebuildGrowthCoverage();
		for (int distance : {8,9})
		{
			const int x = b->posX + b->type->width - 1 + distance;
			require(w.game.map.incResourceByIndex(x,8,WHEAT,0), "fixture resource seeded");
			w.game.map.recordNaturalGrowth(x,8,WHEAT,NO_RES_TYPE,0);
		}
		require(stats.measurements().growthGlobal[0][WHEAT] == 2 &&
			stats.measurements().growthAmount[0][WHEAT] == 1 &&
			stats.measurements().growthAmount[1][WHEAT] == 2 &&
			stats.measurements().growthAmount[2][WHEAT] == 2,
			"growth distance boundary is inclusive and global events remain exact");
		w.game.stepCounter = 77;
		auto loaded = roundTrip(w.game);
		require(stats.coverageBuildings == loaded->game.teams[0]->stats.coverageBuildings &&
			stats.coverageBuildingGeneration == loaded->game.teams[0]->stats.coverageBuildingGeneration,
			"mid-interval building coverage anchors survive save/load");
		const int nextX = b->posX + b->type->width + 8;
		for (Game *g : {&w.game, &loaded->game})
		{
			g->map.rebuildGrowthCoverage();
			require(g->map.incResourceByIndex(nextX,8,WHEAT,0), "continuation resource seeded");
			g->map.recordNaturalGrowth(nextX,8,WHEAT,NO_RES_TYPE,0);
		}
		require(stats.measurements() == loaded->game.teams[0]->stats.measurements(),
			"mid-interval growth telemetry continues identically after load");
	}
	{
		TeamStatsMeasurementFixture w;
		auto &stats = w.game.teams[0]->stats;
		const TeamStats::CoverageBuilding anchor{8,8,2,2};
		stats.coverageBuildings = {anchor,anchor};
		++stats.coverageBuildingGeneration;
		w.game.map.rebuildGrowthCoverage();
		const size_t tile = size_t(8) * w.game.map.getW() + 8;
		require((w.game.map.growthCoverage[tile] & 1) != 0,
			"overlapping anchors mark their shared tile");
		stats.coverageBuildings.pop_back();
		++stats.coverageBuildingGeneration;
		w.game.map.rebuildGrowthCoverage();
		require((w.game.map.growthCoverage[tile] & 1) != 0,
			"removing one overlapping anchor preserves coverage");
		stats.coverageBuildings.clear();
		++stats.coverageBuildingGeneration;
		w.game.map.rebuildGrowthCoverage();
		require((w.game.map.growthCoverage[tile] & 1) == 0,
			"removing the last anchor clears coverage");
	}
	for (int heightShift : {4,5})
	{
		TeamStatsMeasurementFixture w;
		w.game.map.setSize(4,heightShift,GRASS); w.game.map.setGame(&w.game);
		auto &stats=w.game.teams[0]->stats;
		stats.coverageBuildings.assign(Building::MAX_COUNT,{8,8,32,32});
		++stats.coverageBuildingGeneration; w.game.map.rebuildGrowthCoverage();
		for (int replacement=0;replacement<3;++replacement)
		{
			stats.coverageBuildings.assign(Building::MAX_COUNT,{replacement,0,32,32});
			++stats.coverageBuildingGeneration; w.game.map.rebuildGrowthCoverage();
			// Independent wide-counter oracle, including repeated toroidal visits.
			for (int band=0;band<3;++band)
			{
				const int radius=8<<band, width=16, height=1<<heightShift;
				std::vector<uint32_t> expected(width*height,0);
				for (int y=-32;y<64;++y) for (int x=replacement-32;x<replacement+64;++x)
				{
					const int dx=std::max({replacement-x,0,x-(replacement+31)});
					const int dy=std::max({-y,0,y-31});
					if(std::max(dx,dy)<=radius) expected[(y&(height-1))*width+(x&15)]+=Building::MAX_COUNT;
				}
				for(size_t i=0;i<expected.size();++i) require(w.game.map.growthCoverageCounts[band][i]==expected[i],"compact coverage matches wide wrapped oracle");
			}
		}
		stats.coverageBuildings.clear(); ++stats.coverageBuildingGeneration; w.game.map.rebuildGrowthCoverage();
		for(auto mask:w.game.map.growthCoverage) require(mask==0,"final coverage removal clears all wrapped cells");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *swarm = w.building("swarm");
		auto *t = w.game.teams[0];
		for (int i = 0; i < NB_UNIT_TYPE; ++i)
			w.unit(i, 20 + i, 20);
		require(birthsCounted(t->stats.measurements()) == 0,
				"starting/editor units are not births");
		require(buildingsCompleted(t->stats.measurements()) == 0,
				"starting/editor buildings are not completions");
		swarm->ratio[0] = 1;
		swarm->ratio[1] = swarm->ratio[2] = 0;
		swarm->setMaterial(WHEAT, swarm->type->foodPerUnit);
		swarm->productionTimeout = -1;
		swarm->swarmStep();
		require(t->stats.measurements().births[WORKER] == 1, "successful swarm birth");
		require(t->stats.measurements().consumed[Measurements::SPAWNING][WHEAT] ==
					Uint64(swarm->type->foodPerUnit),
				"spawning wheat cost");
		for (int y = 0; y < 32; ++y)
			for (int x = 0; x < 32; ++x)
				w.game.map.setGroundUnit(x, y, 0);
		swarm->setMaterial(WHEAT, swarm->type->foodPerUnit);
		swarm->productionTimeout = -1;
		swarm->swarmStep();
		require(t->stats.measurements().births[WORKER] == 1, "blocked birth produces no event");
		require(swarm->material(WHEAT) == swarm->type->foodPerUnit,
				"blocked birth consumes nothing");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *inn = w.building("inn");
		auto &m = w.game.teams[0]->stats.editMeasurements();
		inn->setMaterial(WHEAT, inn->type->maxMaterial[WHEAT] - 1);
		inn->addMaterialIntoBuilding(WHEAT);
		inn->addMaterialIntoBuilding(WHEAT);
		require(m.delivered[WHEAT] == 1, "delivery uses accepted capacity-clamped amount");
		inn->setMaterial(CHERRY, 1);
		inn->eatOnce(nullptr);
		require(m.meals == 1 && m.consumed[Measurements::MEAL][WHEAT] == 1 &&
					m.consumed[Measurements::MEAL][CHERRY] == 1,
				"meal wheat and fruit consumed");
		auto *market = w.building("market", 14, 8);
		w.building("market", 20, 8);
		market->setMaterial(CHERRY, 7);
		w.game.teams[0]->stats.refreshMeasurements(w.game.teams[0]);
		require(m.stock[CHERRY] == 7, "shared storage counted once across two markets");
		market->removeMaterialFromBuilding(CHERRY);
		require(m.withdrawn[CHERRY] ==
					Uint64(std::min(7, market->type->materialMultiplier[CHERRY])),
				"market withdrawal in resource units");
		require(m.withdrawn[CHERRY] == m.transferredOut[CHERRY] && m.harvested[CHERRY] == 0,
				"withdrawal is transfer, not harvest");
		auto *tower = w.building("defencetower", 8, 16);
		tower->setMaterial(STONE, 1);
		tower->bullets = 0;
		TeamStatsMeasurementFixture::ammunition(tower);
		require(m.consumed[Measurements::AMMUNITION][STONE] == 1,
				"ammunition counts stone conversion");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *worker = w.unit();
		auto *inn = w.building("inn");
		auto &m = w.game.teams[0]->stats.editMeasurements();
		w.game.map.incResourceByIndex(21, 20, WHEAT, 0);
		worker->attachedBuilding = inn;
		worker->setTargetBuilding(inn);
		worker->activity = Unit::ACT_FILLING;
		worker->displacement = Unit::DIS_HARVESTING;
		worker->movement = Unit::MOV_HARVESTING;
		worker->destinationPurpose = WHEAT;
		worker->dx = 1;
		worker->dy = 0;
		TeamStatsMeasurementFixture::displacement(worker);
		require(m.harvested[WHEAT] == 1 && worker->carriedMaterial == WHEAT,
				"harvest completion counts a load");
		worker->standardRandomActivity();
		worker->carriedMaterial = -1;
		w.game.map.incResourceByIndex(21, 20, WOOD, 0);
		worker->movement = Unit::MOV_HARVESTING;
		worker->medical = Unit::MED_FREE;
		const auto primaryMaterial = w.game.map.resourcePropertiesByIndex(
			w.game.map.getResource(21, 20).type).primaryMaterial;
		TeamStatsMeasurementFixture::clear(worker);
		require(m.cleared[materialIndex(primaryMaterial)] == 1, "clearing completion counts an operation");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *attacker = w.unit(WARRIOR, 20, 20, 0);
		auto *victim = w.unit(WORKER, 21, 20, 1);
		attacker->action = ATTACK_SPEED;
		attacker->speed = 1;
		attacker->delta = UNIT_ATTACK_HIT_DELTA;
		attacker->dx = 1;
		attacker->dy = 0;
		victim->hp = 1;
		attacker->setPerformance(ATTACK_STRENGTH,1000);
		attacker->syncStep();
		require(w.game.teams[0]->stats.measurements().damageDealt[Measurements::MELEE]
															   [Measurements::UNIT] == 1,
				"melee overkill is capped to HP removed");
		require(victim->diagnosticDeathCause == Measurements::COMBAT,
				"first lethal transition attributed to combat");
		attacker->delta = UNIT_ATTACK_HIT_DELTA;
		attacker->syncStep();
		require(w.game.teams[0]->stats.measurements().damageDealt[Measurements::MELEE]
															   [Measurements::UNIT] == 1,
				"repeated damage before death removes zero HP");
		victim->hungry = 0;
		TeamStatsMeasurementFixture::medical(victim);
		TeamStatsMeasurementFixture::medical(victim);
		require(w.game.teams[1]->stats.measurements().deaths[WORKER][Measurements::COMBAT] == 1,
				"death counted once and starvation cannot overwrite cause");
		require(w.game.teams[1]->stats.measurements().combatDeathPlace[WORKER][Measurements::FIELD] == 1 &&
					w.game.teams[1]->stats.measurements().combatDeathAssignment[WORKER][Measurements::UNASSIGNED] == 1,
				"a real combat death is attributed once by place and assignment");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *explorer = w.unit(EXPLORER, 20, 20, 0);
		auto *victim = w.unit(WORKER, 21, 20, 1);
		victim->hp = 3;
		explorer->setPerformance(MAGIC_ATTACK_GROUND,1000);
		explorer->magicActionTimeout = 0;
		TeamStatsMeasurementFixture::magic(explorer);
		require(w.game.teams[0]->stats.measurements().damageDealt[Measurements::MAGIC]
															   [Measurements::UNIT] == 3,
				"magic damage excludes overkill");
		require(w.game.teams[1]->stats.measurements().damageReceived[Measurements::MAGIC]
																  [Measurements::UNIT] == 3,
				"magic received damage");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *victim = w.unit(WORKER, 20, 20, 1);
		auto *bullet = new Bullet(0, 0, 1, 1, 0, 1000, 20, 20, 0, 0, 0, 0);
		bullet->sourceTeam = 0;
		auto *sector = w.game.map.getSector(20, 20);
		sector->bullets.push_front(bullet);
		victim->hp = 2;
		sector->step();
		require(w.game.teams[0]->stats.measurements().damageDealt[Measurements::TOWER]
															   [Measurements::UNIT] == 2,
				"tower projectile source attribution");
		require(victim->diagnosticDeathCause == Measurements::COMBAT, "tower lethal attribution");
		auto *target = w.building("inn", 8, 8, 1);
		target->hp = 2;
		bullet = new Bullet(0, 0, 1, 1, 0, 1000, 8, 8, 0, 0, 0, 0);
		bullet->sourceTeam = 0;
		sector->bullets.push_front(bullet);
		sector->step();
		require(w.game.teams[0]->stats.measurements().damageDealt[Measurements::TOWER]
															   [Measurements::BUILDING] == 2,
				"tower building overkill excluded");
		require(w.game.teams[1]->stats.measurements().removed[Measurements::DESTROYED]
														   [target->type->shortTypeNum]
														   [target->getLongLevel()] == 1,
				"combat building removal");
		target->kill();
		require(w.game.teams[1]->stats.measurements().removed[Measurements::OTHER]
														   [target->type->shortTypeNum]
														   [target->getLongLevel()] == 0,
				"repeated kill does not count removal twice");
	}
	for (int cause : {Measurements::STARVATION, Measurements::CLEARING, Measurements::UNKNOWN})
	{
		TeamStatsMeasurementFixture w;
		auto *u = w.unit();
		u->hp = 0;
		if (cause == Measurements::STARVATION)
			u->hungry = 0;
		else if (cause == Measurements::CLEARING)
		{
			w.game.map.incResourceByIndex(21, 20, WOOD, 0);
			u->dx = 1;
			u->dy = 0;
			u->movement = Unit::MOV_HARVESTING;
			u->medical = Unit::MED_FREE;
			TeamStatsMeasurementFixture::clear(u);
		}
		else
			u->hp = -1;
		TeamStatsMeasurementFixture::medical(u);
		require(w.game.teams[0]->stats.measurements().deaths[WORKER][cause] == 1,
				"noncombat death cause");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *hospital = w.building("hospital");
		auto *patient = w.unit();
		w.inside(patient, hospital, HEAL, -hospital->type->timeToHealUnit / 2);
		patient->hp = patient->performance[HP] - 20;
		TeamStatsMeasurementFixture::partial(patient);
		auto &m = w.game.teams[0]->stats.editMeasurements();
		require(m.hpRestored == 10 && m.healingVisits == 0,
				"partial healing credits actual restored HP, not a completed visit");
		patient->insideTimeout = 0;
		TeamStatsMeasurementFixture::displacement(patient);
		require(m.hpRestored == 20 && m.healingVisits == 1,
				"completed healing credits remaining HP");
		TeamStatsMeasurementFixture::displacement(patient);
		require(m.healingVisits == 1, "exit polling does not count another healing");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *school = w.building("school");
		auto *student = w.unit();
		w.inside(student, school, BUILD);
		auto &m = w.game.teams[0]->stats.editMeasurements();
		TeamStatsMeasurementFixture::displacement(student);
		require(m.trainingVisits[WORKER] == 1 && m.abilityGains[WORKER][BUILD] == 1 &&
					m.abilityGains[WORKER][HARVEST] == 1,
				"one training visit upgrades both worker abilities");
		TeamStatsMeasurementFixture::displacement(student);
		require(m.trainingVisits[WORKER] == 1, "training completion counted once");
	}
	for (int kind : {Measurements::NEW_BUILDING, Measurements::UPGRADED, Measurements::REPAIRED})
	{
		TeamStatsMeasurementFixture w;
		auto *site = w.building("inn", 8, 8, 0, true, kind == Measurements::UPGRADED ? 1 : 0);
		site->constructionResultState = kind == Measurements::NEW_BUILDING ? Building::NEW_BUILDING
										: kind == Measurements::UPGRADED   ? Building::UPGRADE
																		   : Building::REPAIR;
        // Seed a fully paid construction ledger. Storage capacity is independent
        // of the construction budget; repair deliveries are reserved as they arrive.
        for (int r = 0; r < MaterialCount; ++r) site->setMaterial(r, site->constructionBudget[r]);
        require(site->reserveMaterials(site->constructionBudget),"fixture construction resources reserve");
        site->constructionReserved=site->constructionBudget;
		int level = site->type->level, shortType = site->type->shortTypeNum;
		const int wheatCost = site->constructionBudget[WHEAT];
		site->update();
		site->update();
		auto &m = w.game.teams[0]->stats.editMeasurements();
		require(m.completed[kind][shortType][level] == 1,
				"construction/upgrade/repair completion counted once");
		if (kind != Measurements::REPAIRED)
			require(
				m.consumed[kind == Measurements::UPGRADED ? Measurements::UPGRADE
														  : Measurements::CONSTRUCTION][WHEAT] ==
					Uint64(wheatCost),
				"completed construction resource purpose");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *inn = w.building("inn", 8, 8, 1);
		inn->setMaterial(WHEAT, 10);
		inn->setMaterial(CHERRY, 10);
		inn->updateCallLists();
		TeamStatsMeasurementFixture::allowConversion(inn);
		w.game.teams[1]->sharedVisionFood |= w.game.teams[0]->me;
		w.game.teams[1]->allies &= ~w.game.teams[0]->me;
		auto *u = w.unit(EXPLORER, 12, 8);
		u->hungry = u->trigHungry;
		u->medical = Unit::MED_HUNGRY;
		u->setNeedToRecheckMedical(true);
		TeamStatsMeasurementFixture::activity(u);
		require(u->owner == w.game.teams[1], "foreign inn converts hungry explorer");
		require(w.game.teams[0]->stats.measurements().conversionsOut[EXPLORER] == 1 &&
					w.game.teams[1]->stats.measurements().conversionsIn[EXPLORER] == 1,
				"successful conversion tracked separately");
		require(birthsCounted(w.game.teams[1]->stats.measurements()) == 0,
				"conversion is not a birth");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *inn = w.building("inn");
		auto *u = w.unit();
		w.inside(u, inn, FEED, -10);
		for (int y = 0; y < 32; ++y)
			for (int x = 0; x < 32; ++x)
				w.game.map.setGroundUnit(x, y, u->gid);
		inn->kill(Measurements::DESTROYED);
		require(u->isDead &&
					w.game.teams[0]->stats.measurements().deaths[WORKER][Measurements::TRAPPED] == 1,
				"trapped occupant counted once");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *site = w.building("inn", 8, 8, 0, true);
		int type = site->type->shortTypeNum, level = site->getLongLevel();
		site->launchDelete();
		w.game.teams[0]->syncStep();
		require(
			w.game.teams[0]->stats.measurements().removed[Measurements::DEMOLISHED][type][level] == 1,
			"site cancellation counted as demolition");
		require(buildingsCompleted(w.game.teams[0]->stats.measurements()) == 0,
				"cancelled site is not a completion");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *attacker = w.unit(WARRIOR, 7, 8, 0);
		auto *target = w.building("inn", 8, 8, 1);
		target->hp = 1;
		attacker->action = ATTACK_SPEED;
		attacker->speed = 1;
		attacker->delta = UNIT_ATTACK_HIT_DELTA;
		attacker->dx = 1;
		attacker->dy = 0;
		attacker->setPerformance(ATTACK_STRENGTH,1000);
		attacker->syncStep();
		require(w.game.teams[0]->stats.measurements().damageDealt[Measurements::MELEE]
															   [Measurements::BUILDING] == 1,
				"melee building damage is capped");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *tower = w.building("defencetower");
		auto *target = w.unit(WORKER, 11, 8, 1);
		target->speed = 1;
		target->delta = 0;
		TeamStatsMeasurementFixture::fire(tower);
		require(w.game.teams[0]->stats.measurements().shots[Measurements::TOWER] == 1,
				"real turret firing counts one launched projectile");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *barracks = w.building("barracks");
		auto *student = w.unit(WARRIOR);
		require(barracks->type->upgradeInParallel, "barracks trains abilities in parallel");
		w.inside(student, barracks, ATTACK_SPEED);
		TeamStatsMeasurementFixture::displacement(student);
		const auto &m = w.game.teams[0]->stats.editMeasurements();
		require(m.trainingVisits[WARRIOR] == 1 && m.abilityGains[WARRIOR][ATTACK_SPEED] == 1 &&
					m.abilityGains[WARRIOR][ATTACK_STRENGTH] == 1,
				"parallel training counts one visit and each ability gain");
	}
	{
		TeamStatsMeasurementFixture w;
		auto *site = w.building("inn", 8, 8, 0, true);
		site->constructionResultState = Building::REPAIR;
		site->setMaterial(WOOD, 0);
		site->addMaterialIntoBuilding(WOOD);
		require(w.game.teams[0]->stats.measurements().repairDelivered[WOOD] ==
					Uint64(site->type->materialMultiplier[WOOD]),
				"repair deliveries recorded separately");
	}
	{
		TeamStatsMeasurementFixture w;
		w.game.gameHeader.setHungerDisabled(true);
		auto *u = w.unit();
		u->hungry = 0;
		const int hp = u->hp;
		TeamStatsMeasurementFixture::medical(u);
		require(u->hp == hp && !u->isDead, "no hunger rule preserves health");
		require(w.game.teams[0]->stats.measurements().deaths[WORKER][Measurements::STARVATION] == 0,
				"no hunger produces no starvation event");
	}
	{
		TeamStatsMeasurementFixture w;
		w.game.gameHeader.setUnitUpgradesDisabled(true);
		auto *b = w.building("barracks");
		auto *u = w.unit(WARRIOR);
		const int level = u->level[ATTACK_SPEED];
		w.inside(u, b, ATTACK_SPEED);
		TeamStatsMeasurementFixture::displacement(u);
		const auto &m = w.game.teams[0]->stats.editMeasurements();
		require(u->displacement == Unit::DIS_EXITING_BUILDING &&
				u->level[ATTACK_SPEED] == level && m.trainingVisits[WARRIOR] == 0 &&
				m.abilityGains[WARRIOR][ATTACK_SPEED] == 0,
				"disabled upgrades exit without recording a training visit or level gain");
	}
	{
		TeamStatsMeasurementFixture w;
		w.game.gameHeader.setInstantConstructionEnabled(true);
		auto *b = w.building("inn", 8, 8, 0, true);
		b->update();
		const auto &m = w.game.teams[0]->stats.editMeasurements();
		require(!b->type->isBuildingSite, "instant site completes");
		for (int r = 0; r < MaterialCount; ++r)
			require(m.consumed[Measurements::CONSTRUCTION][r] == 0,
					"instant construction consumes no undelivered resources");
	}
	std::puts("Gameplay measurement engine scenarios passed");
}

static void measurementAttributionFields()
{
	Bullet bullet(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
	bullet.sourceTeam = 1;
	auto *storage = new GAGCore::MemoryStreamBackend;
	GAGCore::BinaryOutputStream writer(storage);
	bullet.save(&writer);
	const std::string bytes(storage->getBuffer(), storage->getPosition());
	// Thirteen fixed-width fields precede sourceTeam. Per-unit damage fields
	// follow it in building-catalog saves, so attribution is no longer the tail.
	constexpr size_t sourceOffset = 13 * sizeof(Sint32);
	require(bytes.size() >= sourceOffset + sizeof(Sint32), "projectile attribution exists");
	GAGCore::BinaryInputStream oldReader(
		new GAGCore::MemoryStreamBackend(bytes.data(), sourceOffset));
	oldReader.seekFromStart(0);
	Bullet old(&oldReader, 100);
	require(old.sourceTeam == -1 && old.shootDamage == 6,
			"old projectiles retain unknown attribution");
	for (bool truncated : {false, true})
	{
		auto *input =
			new GAGCore::MemoryStreamBackend(bytes.data(), truncated ? sourceOffset + 2 : bytes.size());
		if (!truncated)
		{
			GAGCore::BinaryOutputStream patch(input);
			patch.seekFromStart(sourceOffset);
			patch.writeSint32(Team::MAX_COUNT, "invalidSource");
			input = new GAGCore::MemoryStreamBackend(*input);
		}
		input->seekFromStart(0);
		GAGCore::BinaryInputStream reader(input);
		bool rejected = false;
		try
		{
			Bullet invalid(&reader, VERSION_MINOR);
		}
		catch (const std::runtime_error &)
		{
			rejected = true;
		}
		require(rejected, "invalid/truncated projectile source rejected");
	}
}

static void measurementReplayBoundaries()
{
	// Format 124 introduced experiments; format 125 adds JavaScript identities.
	// Format 128 changes save encoding, retaining the format-127 replay floor.
	// Format 130 adds the farm-areas tile mask, still retaining that floor.
	// Format 166 makes append-order populations authoritative; format 167
	// changes completed-observation timing. Format 171 unifies flyer routing.
	// Resource-claim checksum coverage changes accepted replays in the claims format;
	// probability telemetry itself must not change these acceptance boundaries.
	require(REPLAY_MINIMUM_VERSION_MINOR == FILE_FORMAT_VERSION_RESOURCE_CLAIMS
            && REPLAY_MINIMUM_VERSION_MINOR <= VERSION_MINOR && NET_PROTOCOL_VERSION == 75,
			"resource-claim checksum coverage advances the replay floor without changing network protocol gates");
	for (int version : std::initializer_list<int>{98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 115, 119, 120, 121, 122, 123, 124, 133, 134, 135, FILE_FORMAT_VERSION_RUNTIME_TERRAIN, FILE_FORMAT_VERSION_TERRAIN_SEED, 139, FILE_FORMAT_VERSION_RUNTIME_RESOURCES, FILE_FORMAT_VERSION_TERRAIN_CATALOGUE, FILE_FORMAT_VERSION_AI_PIPELINE, FILE_FORMAT_VERSION_BUILDING_ARTWORK, FILE_FORMAT_VERSION_VERTEX_TERRAIN, FILE_FORMAT_VERSION_GREEDY_FETCHING, FILE_FORMAT_VERSION_PRIVATE_RANDOM-1, FILE_FORMAT_VERSION_PRIVATE_RANDOM, FILE_FORMAT_VERSION_ENTITY_RANDOM, 155, 156, 167, 168, 169, 170, REPLAY_MINIMUM_VERSION_MINOR-1, REPLAY_MINIMUM_VERSION_MINOR,
            FILE_FORMAT_VERSION_MAXIMA_FORWARD_SUPPORT, FILE_FORMAT_VERSION_MAXIMA_FLAG_PROXIMITY,
            VERSION_MINOR, VERSION_MINOR+1})
	{
		auto *bytes = new GAGCore::MemoryStreamBackend;
		GAGCore::BinaryOutputStream writer(bytes);
		writer.writeUint16(VERSION_MAJOR, "versionMajor");
		writer.writeUint16(version, "versionMinor");
		writer.writeUint32(0, "replayStepCounter");
		NetSendOrder message(std::make_shared<NullOrder>());
		message.encodeData(&writer);
		if (version >= FILE_FORMAT_VERSION_CUSTOM_AI)
			ReplayTelemetry::Stream().write(&writer);
		auto *copy = new GAGCore::MemoryStreamBackend(*bytes);
		copy->seekFromStart(0);
		ReplayReader reader;
		require(reader.loadReplay(new GAGCore::BinaryInputStream(copy), false) ==
					(version >= REPLAY_MINIMUM_VERSION_MINOR && version <= VERSION_MINOR),
				"old and future replay schedules are rejected");
	}
}

static void measurementContinuation()
{
	TeamStatsMeasurementFixture w;
	auto *u = w.unit(WORKER, 20, 20, 1);
	u->hp = -2;
	u->diagnosticDeathCause = Measurements::CLEARING;
	auto *bullet = new Bullet(0, 0, 1, 1, 10, 1000, 20, 20, 0, 0, 0, 0);
	bullet->sourceTeam = 0;
	w.game.map.getSector(20, 20)->bullets.push_front(bullet);
	w.game.stepCounter = 711;
	for (int t = 0; t < 2; ++t)
		w.game.teams[t]->stats.initializeMeasurements(700);
	auto &stats = w.game.teams[0]->stats;
	stats.editMeasurements().births[WORKER] = (Uint64(1) << 40) + 17;
	stats.editMeasurements().abilityGains[EXPLORER][MAGIC_ATTACK_GROUND] = (Uint64(1) << 50) + 1;
	auto loaded = roundTrip(w.game);
	require(loaded->game.teams[0]->stats.measurements() == stats.measurements(),
			"large counters survive save/load");
	auto *restored = loaded->game.teams[1]->myUnits[0];
	require(restored->diagnosticDeathCause == Measurements::CLEARING,
			"pending lethal cause survives loading");
	auto *restoredSector = loaded->game.map.getSector(20, 20);
	require(restoredSector->bullets.front()->sourceTeam == 0,
			"in-flight projectile source survives loading");
	for (int i = 0; i < 12; ++i)
	{
		w.game.map.getSector(20, 20)->step();
		restoredSector->step();
	}
	TeamStatsMeasurementFixture::medical(u);
	TeamStatsMeasurementFixture::medical(restored);
	for (int t = 0; t < 2; ++t)
		require(w.game.teams[t]->stats.measurements() == loaded->game.teams[t]->stats.measurements(),
				"projectile and pending death continuation totals match");
}

static void aiTelemetryContinuation(const char *path)
{
	FILE *file = std::fopen(path, "rb");
	require(file != nullptr, "AI continuation fixture opens");
	GAGCore::BinaryInputStream input(new GAGCore::FileStreamBackend(file));
	GameGUI gui;
	require(gui.game.load(&input), "all-AI initial state loads");
	for (int t = 0; t < 500; ++t)
		glob2test::stepAI(gui.game);
	// Legacy controllers deliberately rebuild/reset some unsaved internal state.
	// Compare two continuations of the same saved state, not different AI states;
	// each game restores its own saved stream, so the continuations start equal.
	const auto continuation = glob2test::expectContinuation(gui.game, {.ticks = 700, .step = glob2test::stepAI,
		.twoLoads = true, .name = "team statistics regression",
		.each = [](Game &reference, Game &loaded, int)
		{
			for (int p = 0; p < loaded.gameHeader.getNumberOfPlayers(); ++p)
				if (loaded.players[p]->ai)
				{
					const auto &actual = loaded.players[p]->ai->telemetrySeries->current;
					const auto &want = reference.players[p]->ai->telemetrySeries->current;
					if (actual != want)
					{
						const auto &series = *loaded.players[p]->ai->telemetrySeries;
						for (unsigned f = 0; f < actual.values.size(); ++f)
							if (actual.values[f] != want.values[f])
								std::fprintf(stderr, "AI %d telemetry %s differs at tick %u\n",
											 series.implementation, std::string(series.fields[f].name).c_str(),
											 actual.tick);
						FAIL("fatal condition in a harness helper");
					}
				}
		}});
	REQUIRE(continuation.matched);
	auto &reference = *continuation.reference;
	auto &loaded = *continuation.loaded;
	for (int p = 0; p < reference.game.gameHeader.getNumberOfPlayers(); ++p)
		if (reference.game.players[p]->ai)
			require(reference.game.players[p]->ai->telemetrySeries->history ==
						loaded.game.players[p]->ai->telemetrySeries->history,
					"all-AI sampled history continues across saves");
	std::puts("PASS all-AI repeated load continuation: 700 ticks of simulation components, current telemetry and "
			  "retained history");
}

static void aiTelemetryScenarios()
{
	using namespace AITelemetry;
	// Every controller exposes an independent, self-describing schema.
	TeamStatsMeasurementFixture w;
	auto &g = w.game;
	g.gameHeader.setNumberOfPlayers(2);
	for (int p = 0; p < 2; ++p)
	{
		g.gameHeader.getBasePlayer(p) =
			BasePlayer(p, "same AI", 0, BasePlayer::playerTypeFromImplementationID(AI::NONE));
		g.players[p] = new Player(p, "same AI", g.teams[0],
								  BasePlayer::playerTypeFromImplementationID(AI::NONE));
		g.players[p]->ai->bindTelemetry();
	}
	for (int i = 0; i < AI::SIZE; ++i)
	{
		// Runtime settings belong to a controller implementation on master.
		g.gameHeader.setAIConfig(0, i==AI::JAVASCRIPT?"glob2-js/1\nexport function step(){return null;}":"");
		AI controller(static_cast<AI::ImplementationID>(i), g.players[0]);
		require(controller.aiImplementation->telemetrySchema() == schema(i),
				"every AI publishes its schema through the standard interface");
		require(schema(i).size() >= Specific, "common fields exist for every AI");
		std::set<std::string> names;
		for (const auto &f : schema(i))
			require(names.insert(std::string(f.name)).second, "schema names are unique");
	}
	g.gameHeader.setAIConfig(0, "");
	auto a = g.players[0]->ai->telemetrySeries, b = g.players[1]->ai->telemetrySeries;
	require(a != b && a->player == 0 && b->player == 1,
			"same AI and team retain distinct player series");
	auto checksum = g.checkSum(nullptr, nullptr, nullptr);
	g.players[0]->ai->getOrder(true);
	require(a->current.values[Polls].bits == 0,
			"paused polls do not execute or count an implementation");
	g.players[0]->ai->getOrder(false);
	require(a->current.values[Polls].bits == 1 && a->current.values[NullOrders].bits == 1 &&
				b->current.values[Polls].bits == 0,
			"inactive AI returns are counted once for the correct player");
	require(g.checkSum(nullptr, nullptr, nullptr) == checksum,
			"diagnostic collection is excluded from checksums");
	g.players[0]->ai->aiImplementation->telemetry.setUnsigned(Orders, (Uint64(1) << 55) + 3);
	g.stepCounter = 512;
	capture(g.teams[0], true, false);
	capture(g.teams[0], true, false);
	require(a->history.size() == 1 && a->history[0].tick == 512, "one sample at its actual tick");
	g.stepCounter = 711;
	auto loaded = roundTrip(g);
	const auto &restored = loaded->game.teams[0]->stats.aiTelemetry;
	require(restored.size() == 2 && restored[0]->current == a->current &&
				restored[0]->history == a->history,
			"AI state and large counters survive game saves between samples");
	require(loaded->game.players[0]->ai->telemetrySeries == restored[0],
			"loaded AI rebinds the preserved series");
	class ScalarAIOutput : public GAGCore::BinaryOutputStream
	{
	  public:
		using BinaryOutputStream::BinaryOutputStream;
	};
	const auto saveRecords = [&](bool scalar)
	{
		auto *memory = new GAGCore::MemoryStreamBackend();
		std::unique_ptr<GAGCore::BinaryOutputStream> stream;
		if (scalar)
			stream = std::make_unique<ScalarAIOutput>(memory);
		else
			stream = std::make_unique<GAGCore::BinaryOutputStream>(memory);
		AITelemetry::save(stream.get(), restored);
		stream->flush();
		return std::string(memory->getBuffer(), memory->getPosition());
	};
	require(saveRecords(false) == saveRecords(true),
			"packed AI samples preserve scalar bytes across chunks and large counters");
	const auto before = a->current.values;
	globalContainer->replaying = true;
	g.stepCounter = 1024;
	capture(g.teams[0], true, false);
	require(a->history.size() == 1 && !a->current.available && a->current.values == before,
			"replay does not poll AI, fabricate history, or advance diagnostic values");
	globalContainer->replaying = false;
	g.players[0]->makeItAI(AI::NONE);
	g.players[0]->ai->bindTelemetry();
	require(!a->active && g.players[0]->ai->telemetrySeries->generation == 1,
			"controller replacement starts a new generation");
	g.players[1]->setTeam(g.teams[1]);
	g.players[1]->ai->bindTelemetry();
	require(!b->active && g.teams[1]->stats.aiTelemetry.size() == 1,
			"team reassignment closes the former series");

	// Self-described numeric fields survive without requiring a live controller/schema.
	std::vector<std::shared_ptr<Series>> records;
	auto r = std::make_shared<Series>();
	r->fields = schema(0);
	r->fields.push_back({"signed", "value", "signed round trip", Signed, Gauge});
	r->fields.push_back({"real", "value", "double round trip", Real, Gauge});
	r->current.tick = 99;
	r->current.available = true;
	r->current.values.resize(r->fields.size());
	Sink sink;
	sink.series = r.get();
	sink.tick = 99;
	sink.set(Specific, -12345678901234LL);
	sink.setReal(Specific + 1, 0.125);
	records.push_back(r);
	auto *bytes = new GAGCore::MemoryStreamBackend;
	GAGCore::BinaryOutputStream writer(bytes);
	save(&writer, records);
	const std::string original(bytes->getBuffer(), bytes->getPosition());
	for (int truncate : {0, 1, 17, 100})
	{
		auto *input = new GAGCore::MemoryStreamBackend(original.data(), original.size() - truncate);
		input->seekFromStart(0);
		GAGCore::BinaryInputStream reader(input);
		std::vector<std::shared_ptr<Series>> copy;
		bool rejected = false;
		try
		{
			load(&reader, copy, VERSION_MINOR);
		}
		catch (const std::runtime_error &)
		{
			rejected = true;
		}
		if (truncate)
			require(rejected, "truncated AI telemetry rejected");
		else
			require(copy.size() == 1 && copy[0]->fields == r->fields &&
						copy[0]->current == r->current,
					"signed and real fields preserve exact saved representation");
	}
	std::puts("AI telemetry schemas, identity, sampling, checksums, replay availability, save "
			  "continuation and numeric corruption tests passed");
}

// The catalog joins a team's two recorded histories by tick: the sampled values,
// which carry no tick of their own, and the measurements, which may start later.
static void requireJoinedHistory(int team, const TeamStats &stats, bool measuredFromStart)
{
	const auto history = Stats::historyOf(team, stats);
	const auto &sampled = stats.getEndOfGameStats();
	require(history.team == team && history.points.size() == sampled.size(),
			"a measurement taken with a sampled value shares its point");
	std::size_t measured = 0;
	for (std::size_t i = 0; i < history.points.size(); ++i)
	{
		const auto &point = history.points[i];
		require(point.tick == i * Stats::SAMPLE_INTERVAL_TICKS && point.sampled == sampled[i].value,
				"sampled values sit at their sample's tick");
		if (!point.measurements)
			continue;
		require(point.measurements == &stats.measurementHistory[measured] && point.measurements->tick == point.tick,
				"measurements join the sampled value of the same tick");
		++measured;
	}
	require(measured == stats.measurementHistory.size() && measured > 0, "every measurement sample is joined");
	require((history.points.front().measurements != nullptr) == measuredFromStart && history.points.back().measurements,
			"points before measurement coverage have sampled values only");
}

static void measurementScreenshots(const std::string &directory)
{
	std::filesystem::create_directories(directory);
	GameGUI gui;
	gui.init();
	auto &game = gui.game;
	game.map.setSize(5, 5, GRASS);
	game.map.setGame(&game);
	game.gameHeader.setNumberOfPlayers(Team::MAX_COUNT);
	for (int t = 0; t < Team::MAX_COUNT; ++t)
	{
		game.addTeam(t);
		game.gameHeader.getBasePlayer(t) =
			BasePlayer(t, "Long colony name " + std::to_string(t + 1), t, BasePlayer::P_LOCAL);
		auto &stats = game.teams[t]->stats;
		stats.initializeMeasurements(t % 2 ? 1024 : 0);
		for (unsigned tick = 0; tick <= 4096; tick += 512)
		{
			game.stepCounter = tick;
            const int leader = 50 + int(tick * 750 / 4096);
            stats.recordWinProbability(tick, t == 0 ? leader : (1000-leader)/(Team::MAX_COUNT-1), "screenshot-model");
            // The goal for sixteen colonies is 2,400: the leader closes in fastest.
            stats.recordPrestigeNeeded(tick, std::max(50, 2400 - int(tick) * (t == 0 ? 2200 : 400 + 60 * t) / 4096));
            // The leader pulls ahead a school at a time; everyone else falls behind it.
            stats.recordPrestigeLead(tick, t == 0 ? 50 * int(tick / 1024) : -50 * int(tick / 1024) * (t + 1));
			stats.editMeasurements().births[WORKER] = (Uint64(1) << 40) + (t + 1) * tick;
			stats.editMeasurements().harvested[WHEAT] = (t + 1) * tick;
			stats.editMeasurements().completed[Measurements::NEW_BUILDING][0][0] = (t + 1) * tick / 512;
			stats.editMeasurements().damageDealt[Measurements::MELEE][Measurements::UNIT] =
				(t + 1) * tick;
			stats.getLatestStat()->totalUnit = 20 + (t + 1) * int(tick / 512);
			stats.step(game.teams[t]);
		}
		if (t % 2)
			stats.measurementHistory.erase(stats.measurementHistory.begin(),
										   stats.measurementHistory.begin() + 2);
		for (auto &sample : stats.measurementHistory)
		{
            sample.movementClassesKnown=true;
            for (int c=0;c<SWIM_CLASS_COUNT;++c)
                sample.groundUnitsByMovementClass[c]=(c+1)*(1+t%3)+sample.tick/512;
			// Schools go up over the game: a site or two, then finished level-2 schools.
			sample.buildings[IntBuildingType::SCIENCE_BUILDING][2] = (sample.tick / 1024 + t) % 3;
			sample.buildings[IntBuildingType::SCIENCE_BUILDING][3] = sample.tick * (Team::MAX_COUNT - t) / 8192;
			sample.growthGlobal[1][WHEAT] = Uint64(t+1) * sample.tick;
			sample.growthAmount[1][WHEAT] = Uint64(t+1) * sample.tick / 2;
			sample.trappedUnits[1][WORKER] = t+1;
			sample.lowFood[0][WORKER] = t+2;
			sample.lowFood[1][WORKER] = t+6;
			sample.lowFood[2][WORKER] = t+12;
			sample.deaths[WORKER][Measurements::STARVATION] = Uint64(t) * sample.tick / 256;
		}
		stats.editMeasurements().growthGlobal[1][WHEAT] = Uint64(t+1) * 4096;
		stats.editMeasurements().growthAmount[1][WHEAT] = Uint64(t+1) * 2048;
		stats.editMeasurements().trappedUnits[1][WORKER] = t+1;
		stats.editMeasurements().lowFood[0][WORKER] = t+2;
		requireJoinedHistory(t, stats, t % 2 == 0);
	}
	gui.localTeamNo = 0;
	gui.localPlayer = 0;
	gui.adjustLocalTeam();
    auto &perf = PerformanceTelemetry::collector();
    perf.history = std::make_unique<PerformanceTelemetry::History>();
    for (unsigned i = 0; i < 8; ++i) {
        auto sample = std::make_unique<PerformanceTelemetry::Window>();
        sample->tickStart = i * 512; sample->tickEnd = (i + 1) * 512;
        sample->startNs = i * 1000000000ULL; sample->endNs = (i + 1) * 1000000000ULL;
        auto &m = sample->metrics[unsigned(PerformanceTelemetry::Id::OwnerAdvance)];
        m.calls = 1; m.time.add((i + 1) * 1000000); m.cpuSamples = 1; m.cpuNs = (i + 1) * 500000;
        perf.history->append(std::move(*sample));
    }
	for (const auto size : {std::pair{640, 480}, std::pair{1024, 768}})
	{
		globalContainer->gfx->setRes(size.first, size.second, 0);
		const std::string suffix =
			std::to_string(size.first) + "x" + std::to_string(size.second) + ".png";
		{
			EndGameScreen screen(&gui);
			screen.beginExecution(globalContainer->gfx);
            screen.showEnginePerformance = true; screen.invalidate(); screen.paintFrame(0);
            require(bool(screen.host().find("engine-performance/chart")), "engine performance chart is present in results");
            require(IMG_SavePNG(globalContainer->gfx->getSDLSurface(), (directory + "/engine-performance-" + suffix).c_str()), "save engine performance screenshot");
            screen.showEnginePerformance = false; screen.invalidate();
			// The overview, then one chart of each form: a level, a smoothed rate, a
			// split counter, bands of the population, a net value and a global series.
			const std::pair<const char *, bool> charts[] = {{"population", false}, {"births", false}, {"births", true},
															{"hunger", false},	 {"net growth", false}, {"growth map", false}, {"ground movement", true}, {"win probability", false}, {"prestige needed", false}, {"prestige lead", false}, {"school levels", false}};
			screen.selectMetric(EndGameScreen::OVERVIEW);
			screen.paintFrame(0);
			require(IMG_SavePNG(globalContainer->gfx->getSDLSurface(), (directory + "/overview-" + suffix).c_str()),
					"save overview screenshot");
			int page = 0;
			for (const auto &[id, split] : charts)
			{
				screen.selectMetric(Stats::findMetric(id));
				Stats::View view = screen.currentView();
				view.split |= split;
				screen.setView(view);
				screen.paintFrame(0);
				// Inspect the middle of the chart, so the readout is in the picture.
				screen.inspect(size.first * 2 / 3, size.second / 2);
				screen.paintFrame(0);
				require(IMG_SavePNG(globalContainer->gfx->getSDLSurface(),
									(directory + "/graphs-" + std::to_string(page++) + "-" + suffix)
										.c_str()),
						"save graph screenshot");
			}
		}
		// The in-game statistics panel: one page per group of the catalog.
		for (const auto &[name, group] : {std::pair{"live-", Stats::Group::Food}, std::pair{"live-expanded-", Stats::Group::Map}})
		{
			globalContainer->gfx->drawFilledRect(0, 0, size.first, size.second, 0, 0, 32);
			globalContainer->gfx->drawString(size.first - 140, 195, globalContainer->littleFont,
											 Toolkit::getStringTable()->getString(Stats::groupKey(group)));
			TeamStatChart::paintReadings(*globalContainer->gfx, size.first - 144, 211, 136, game.teams[0]->stats, group);
			require(IMG_SavePNG(globalContainer->gfx->getSDLSurface(), (directory + "/" + name + suffix).c_str()),
					"save live panel screenshot");
		}
	}
}
}

TEST_CASE("clearing telemetry counts operations once by configured primary material" * doctest::test_suite("TeamStatsSave"))
{
    glob2test::HeadlessGlobals globals;
    using Json = nlohmann::json;
    for (const bool buildingClearing : {false, true})
        for (const bool mixed : {false, true})
            for (const bool empty : {false, true})
            {
                CAPTURE(buildingClearing);
                CAPTURE(mixed);
                CAPTURE(empty);
                TeamStatsMeasurementFixture w;
                auto &map = w.game.map;
                auto definition = Json::parse(map.resourceRegistry().serialize())["resources"][0];
                definition["key"] = "clearing-telemetry";
                definition["properties"]["primaryMaterial"] = "gold";
                definition["properties"]["persistsWhenEmpty"] = true;
                definition["properties"]["clearConsumption"] = "all";
                definition["yields"] = Json::object();
                definition["yields"]["gold"] = {{"capacity", 500}, {"initial", 500},
                    {"consumption", "one"}};
                if (mixed)
                    definition["yields"]["wood"] = {{"capacity", 200}, {"initial", 200},
                        {"consumption", "one"}};
                map.installResourceDefinitions(Json{{"schemaVersion", 1},
                    {"resources", Json::array({definition})}}.dump());
                const auto id = map.resourceRegistry().find("clearing-telemetry");
                REQUIRE(id.has_value());
                map.setResource(21, 20, *id, 0);
                // Keep another eligible tile nearby so building clearing need not
                // perform any unrelated attachment or route transitions afterward.
                map.setResource(21, 21, *id, 0);
                const auto target = map.coordToIndex(21, 20);
                if (empty)
                {
                    map.setMaterialAmount(target, MaterialId::Gold, 0);
                    if (mixed) map.setMaterialAmount(target, MaterialId::Wood, 0);
                    REQUIRE(map.getResource(21, 20).amount == 0);
                    REQUIRE(map.resourceBlocksGround(target));
                }
                auto *worker = w.unit();
                auto *inn = w.building("inn");
                inn->unitStayRange = 32;
                inn->setClearsMaterial(materialIndex(MaterialId::Gold),true);
                worker->attachedBuilding = inn;
                worker->medical = Unit::MED_FREE;
                worker->displacement = Unit::DIS_RANDOM;
                auto &measurements = w.game.teams[0]->stats.editMeasurements();
                for (unsigned attempt = 0; attempt < 2; ++attempt)
                {
                    worker->movement = Unit::MOV_HARVESTING;
                    worker->dx = 1;
                    worker->dy = 0;
                    if (buildingClearing) TeamStatsMeasurementFixture::clearForBuilding(worker);
                    else TeamStatsMeasurementFixture::clear(worker);
                    Uint64 total = 0;
                    for (unsigned material = 0; material < MaterialCount; ++material)
                        total += measurements.cleared[material];
                    CHECK(total == 1);
                    CHECK(measurements.cleared[materialIndex(MaterialId::Gold)] == 1);
                    CHECK(measurements.cleared[materialIndex(MaterialId::Wood)] == 0);
                    CHECK(map.getResource(21, 20).type == NO_RES_TYPE);
                }
            }
}

TEST_SUITE("TeamStatsSave")
{
    TEST_CASE("reloading team statistics replaces end-of-game history [save-format]")
    {
        TeamStats source, restored;
        source.endOfGameStats.emplace_back(1,2,3,4,5,6);
        auto* memory=new GAGCore::MemoryStreamBackend;
        GAGCore::BinaryOutputStream output(memory);
        source.save(&output);
        const auto bytes=memory->takeContents();
        for (unsigned attempt=0; attempt<2; ++attempt) {
            GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(std::string(bytes)));
            REQUIRE(restored.load(&input,VERSION_MINOR));
            REQUIRE(restored.getEndOfGameStats().size()==1);
            CHECK(restored.getEndOfGameStats().front().value[EndOfGameStat::TYPE_UNITS]==1);
        }
    }
    TEST_CASE("probability save section preserves Maxima-era statistics layouts [save-format]")
    {
        glob2test::HeadlessGlobals globals;
        glob2test::HeadlessGame world({.header=true});
        auto *bytes=new GAGCore::MemoryStreamBackend;
        LocatedOutput writer(bytes);
        world.team->stats.recordWinProbability(0,500,"layout-model");
        world.team->stats.save(&writer);
        writer.flush();
        REQUIRE(writer.probabilityPosition>0);

        // Formats 188/189 changed Maxima state, not TeamStats. Dropping the
        // appended probability section reproduces their statistics payload.
        for (const int version : {FILE_FORMAT_VERSION_MAXIMA_FORWARD_SUPPORT,
                                  FILE_FORMAT_VERSION_MAXIMA_FLAG_PROXIMITY})
        {
            GAGCore::BinaryInputStream legacy(new GAGCore::MemoryStreamBackend(
                bytes->getBuffer(),writer.probabilityPosition));
            legacy.seekFromStart(0);
            TeamStats loaded;
            REQUIRE(loaded.load(&legacy,version));
            CHECK(legacy.getPosition()==writer.probabilityPosition);
            CHECK(loaded.getWinProbabilityHistory().empty());
            CHECK(loaded.getWinProbabilityModel().empty());
        }

        GAGCore::BinaryInputStream missing(new GAGCore::MemoryStreamBackend(
            bytes->getBuffer(),writer.probabilityPosition));
        missing.seekFromStart(0);
        TeamStats incomplete;
        CHECK_THROWS_AS(incomplete.load(&missing,FILE_FORMAT_VERSION_WIN_PROBABILITY_HISTORY),std::runtime_error);
    }
    TEST_CASE("probability history rejects samples beyond the saved game tick [save-format]")
    {
        glob2test::HeadlessGlobals globals;
        glob2test::HeadlessGame world({.header=true});
        auto &game=world.game;
        game.stepCounter=512;
        auto &stats=world.team->stats;
        stats.recordWinProbability(0,400,"saved-model");
        stats.recordWinProbability(game.stepCounter,600,"saved-model");
        const auto loaded=roundTrip(game);
        REQUIRE(loaded->game.teams[0]->stats.getWinProbabilityHistory().back().tick==game.stepCounter);

        // Ascending, in-range samples are still corrupt if they describe the future.
        stats.recordWinProbability(game.stepCounter+1,600,"saved-model");
        CHECK_THROWS_WITH_AS(roundTrip(game),"Invalid win probability game tick",std::runtime_error);
    }
    TEST_CASE("probability text history and integral survive a team save [save-format]")
    {
        glob2test::HeadlessGlobals globals;
        textRoundTrip();
    }
    TEST_CASE("diagnostic probability history preserves replay acceptance boundaries [save-format]")
    {
        glob2test::HeadlessGlobals globals;
        measurementReplayBoundaries();
    }
    TEST_CASE("retained format152 magic levels count each explorer once through migration and current continuation [save-format]")
    {
        glob2test::HeadlessGlobals globals;
        glob2test::HeadlessGame world({.clearImmobile=true,.header=true,.seed=713});
        auto* explorer=world.addUnit(EXPLORER,8,8); REQUIRE(explorer);
        REQUIRE(explorer->performance[MAGIC_ATTACK_AIR]>0);
        world.game.stepCounter=28672;
        const auto path=glob2test::inflated("unit-catalog/legacy152-team3-ranged-stats.bin.gz");
        FILE* file=std::fopen(path.string().c_str(),"rb"); REQUIRE(file);
        GAGCore::BinaryInputStream legacy(new GAGCore::FileStreamBackend(file));
        auto& stats=world.team->stats;
        REQUIRE(stats.load(&legacy,152));
        world.game.gameHeader.setTeamStatsDelay(0); // New samples publish at the next boundary; historical pending samples keep their deadlines.
        REQUIRE(legacy.getPosition()==345648);
        // This retained game's explorer has positive air damage at all levels.
        // Its one ground-trained explorer is already in the air histogram.
        const auto& divergent=stats.stats[0];
        REQUIRE(divergent.numberUnitPerType[EXPLORER]==32);
        REQUIRE((divergent.upgradeStatePerType[EXPLORER][MAGIC_ATTACK_AIR]==std::array<int,4>{32,0,0,0}));
        REQUIRE((divergent.upgradeStatePerType[EXPLORER][MAGIC_ATTACK_GROUND]==std::array<int,4>{0,0,0,1}));
        for(const auto& row:stats.stats) CHECK(row.rangedUnits==row.numberUnitPerType[EXPLORER]);
        // The legacy record has no ranged field; importing into a populated
        // object must replace its derived counters instead of accumulating them.
        TeamStats repeatedHistorical;
        for(int pass=0;pass<2;++pass) {
            FILE* retained=std::fopen(path.string().c_str(),"rb"); REQUIRE(retained);
            GAGCore::BinaryInputStream again(new GAGCore::FileStreamBackend(retained));
            REQUIRE(repeatedHistorical.load(&again,152));
            for(const auto& row:repeatedHistorical.stats)
                CHECK(row.rangedUnits==row.numberUnitPerType[EXPLORER]);
        }
        const auto wire=[](TeamStats& value) {
            auto* bytes=new GAGCore::MemoryStreamBackend;
            GAGCore::BinaryOutputStream output(bytes); value.save(&output);
            return bytes->takeContents();
        };
        REQUIRE(stats.aiTelemetry.size()==1);
        REQUIRE(stats.aiTelemetry[0]->active);
        // Admit the initial completed boundary before counting subsequent ticks.
        world.game.observeCompletedWorld();
        const auto components=[](Game& game) { return glob2test::simulationComponents(game); };
        decltype(stats.smoothedIndex) phase{};
        decltype(stats.statsIndex) index{};
        const auto continuation=glob2test::expectContinuation(world.game,{.ticks=32,
            .step=[](Game& game) { game.step(0); game.observeCompletedWorld(); return std::vector<std::string>{}; },
            .name="team statistics regression",
            .afterLoad=[&](Game& original,Game& restored) {
                CHECK(stats.aiTelemetry.size()==1);
                CHECK_FALSE(stats.aiTelemetry[0]->active);
                for(const auto& row:stats.stats) CHECK(row.rangedUnits==row.numberUnitPerType[EXPLORER]);
                // Game::save captures AI telemetry and marks the retained source AI
                // inactive in this smaller continuation world. Compare the complete
                // state after that real save lifecycle, including its telemetry field.
                REQUIRE(wire(restored.teams[0]->stats)==wire(stats));
                REQUIRE(components(restored)==components(original));
                // Establish the initial completed boundary before counting future samples;
                // the continuation compares both games again after this.
                original.observeCompletedWorld();
                restored.observeCompletedWorld();
                phase=stats.smoothedIndex;
                index=stats.statsIndex;
            },
            .each=[&](Game&,Game& restored,int step) {
                if(step<0) return;
                const int tick=step+1;
                CHECK(wire(restored.teams[0]->stats)==wire(stats));
                if(tick<32-phase) CHECK(stats.statsIndex==index);
                if(tick==32-phase) {
                    CHECK(stats.statsIndex==(index+1)%TeamStats::STATS_SIZE);
                    CHECK(stats.getLatestStat()->rangedUnits==1);
                }
            }});
        REQUIRE(continuation.matched);
        auto repeated=roundTrip(world.game);
        CHECK(wire(repeated->game.teams[0]->stats)==wire(stats));
        CHECK(components(repeated->game)==components(world.game));
    }

	TEST_CASE("32 sampling phases; ring wrap; repeated loads; text streams and corruption controls [save-format]" * glob2test::needs({"ai:castor"}))
	{
		glob2test::HeadlessGlobals globals;
		    GameGUI gui;
		    Game& game = gui.game;
		    game.map.setSize(5, 5, GRASS);
		    game.map.setGame(&game);
		    game.addTeam();
		    game.teams[0]->race.loadDefault();
		    require(game.addUnit(5, 5, 0, WORKER, 0, 0, 0, 0) != nullptr, "fixture worker exists");
		    // Fill and wrap the 128-snapshot ring before testing every smoothing phase.
		    for (unsigned tick = 0; tick < 4096; ++tick)
		        sample(game, tick);
		    if (glob2test::updatingFixtures())
		    {
		        for (unsigned tick = 4096; tick < 4107; ++tick) sample(game, tick);
		        auto* bytes = new GAGCore::MemoryStreamBackend;
		        GAGCore::BinaryOutputStream writer(bytes);
		        game.save(&writer, false, "team statistics legacy fixture");
		        bytes->seekFromEnd(0);
		        std::ofstream file(glob2test::artifactDir() / "team-stats-fixture.game", std::ios::binary);
		        file.write(bytes->getBuffer(), bytes->getPosition());
		        file.close();
		        require(!file.fail(), "write saved fixture");
		        MESSAGE("wrote a save format " << VERSION_MINOR << " fixture under the artifact directory");
		    }
		    for (unsigned phase = 0; phase < 32; ++phase)
		    {
		        auto loaded = roundTrip(game);
		        compare(game.teams[0]->stats, loaded->game.teams[0]->stats);
		        // Repeated loads must not advance the sampling position either.
		        auto reloaded = roundTrip(loaded->game);
		        compare(game.teams[0]->stats, reloaded->game.teams[0]->stats);
		        const unsigned start = game.stepCounter;
		        for (unsigned delta = 1; delta <= 65; ++delta)
		        {
		            sample(game, start + delta);
		            sample(loaded->game, start + delta);
		            sample(reloaded->game, start + delta);
		            compare(game.teams[0]->stats, loaded->game.teams[0]->stats);
		            compare(game.teams[0]->stats, reloaded->game.teams[0]->stats);
		        }
		    }
			aiTelemetryScenarios();
			measurementScenarios();
			measurementContinuation();
			std::printf("Measurement snapshot memory: %zu bytes per team/sample\n", sizeof(GameplayMeasurements));
			measurementAttributionFields();
			measurementReplayBoundaries();
			malformedStats(game);
			textRoundTrip();
	}
	TEST_CASE("legacy version 88 fixture replays the golden trace [save-format][golden]")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::CapturedStdout trace;
		const std::string legacyPath = glob2test::inflated("team-stats/version88.game.gz").string();
		        FILE* file = std::fopen(legacyPath.c_str(), "rb");
		        require(file != nullptr, "open legacy fixture");
		        GAGCore::BinaryInputStream reader(new GAGCore::FileStreamBackend(file));
		        GameGUI restored;
		        require(restored.game.load(&reader), "legacy save loads");
		        Game& game = restored.game;
				for (int t = 0; t < game.mapHeader.getNumberOfTeams(); ++t)
				{
					require(game.teams[t]->stats.coverageStartTick == game.stepCounter,
							"old measurements start at loaded tick");
					require(game.teams[t]->stats.measurementHistory.empty(),
							"old new-history is unavailable, not zero samples");
					require(birthsCounted(game.teams[t]->stats.measurements()) == 0,
							"loading does not count births");
				}
				require(game.mapHeader.getVersionMinor() <= 88, "fixture is a genuine legacy format");
				std::printf("LEGACY version=%d teams=%d\n", game.mapHeader.getVersionMinor(), game.mapHeader.getNumberOfTeams());
		        for (unsigned step = 0; step < 65; ++step)
		        {
		            for (int t = 0; t < game.mapHeader.getNumberOfTeams(); ++t)
		            {
		                auto& stats = game.teams[t]->stats;
		                const auto& stat = *stats.getLatestStat();
		                std::printf("%u %d %d %d %d %d %d %d %d %zu\n", step, t,
		                    stat.totalUnit, stat.totalHP, stat.needFood, stat.needFoodCritical,
		                    stat.needHeal, stat.totalFree, stat.totalNeeded, stats.getEndOfGameStats().size());
		                stats.step(game.teams[t]);
		            }
		            ++game.stepCounter;
		        }
		glob2test::expectGolden("team-stats/version88.expected.txt", trace.text());
	}
	TEST_CASE("legacy version 84 fixture replays the golden trace [save-format][golden]")
	{
		glob2test::HeadlessGlobals globals;
		glob2test::CapturedStdout trace;
		const std::string legacyPath = glob2test::inflated("games/gd-small-2ai.game.gz").string();
		        FILE* file = std::fopen(legacyPath.c_str(), "rb");
		        require(file != nullptr, "open legacy fixture");
		        GAGCore::BinaryInputStream reader(new GAGCore::FileStreamBackend(file));
		        GameGUI restored;
		        require(restored.game.load(&reader), "legacy save loads");
		        Game& game = restored.game;
				for (int t = 0; t < game.mapHeader.getNumberOfTeams(); ++t)
				{
					require(game.teams[t]->stats.coverageStartTick == game.stepCounter,
							"old measurements start at loaded tick");
					require(game.teams[t]->stats.measurementHistory.empty(),
							"old new-history is unavailable, not zero samples");
					require(birthsCounted(game.teams[t]->stats.measurements()) == 0,
							"loading does not count births");
				}
				require(game.mapHeader.getVersionMinor() <= 88, "fixture is a genuine legacy format");
				std::printf("LEGACY version=%d teams=%d\n", game.mapHeader.getVersionMinor(), game.mapHeader.getNumberOfTeams());
		        for (unsigned step = 0; step < 65; ++step)
		        {
		            for (int t = 0; t < game.mapHeader.getNumberOfTeams(); ++t)
		            {
		                auto& stats = game.teams[t]->stats;
		                const auto& stat = *stats.getLatestStat();
		                std::printf("%u %d %d %d %d %d %d %d %d %zu\n", step, t,
		                    stat.totalUnit, stat.totalHP, stat.needFood, stat.needFoodCritical,
		                    stat.needHeal, stat.totalFree, stat.totalNeeded, stats.getEndOfGameStats().size());
		                stats.step(game.teams[t]);
		            }
		            ++game.stepCounter;
		        }
		glob2test::expectGolden("team-stats/version84.expected.txt", trace.text());
	}
    TEST_CASE("performance wait charts distinguish zero events from missing coverage")
    {
        glob2test::HeadlessGlobals globals;
        auto &perf=PerformanceTelemetry::collector();
        perf.history=std::make_unique<PerformanceTelemetry::History>();
        for(unsigned i=0;i<3;++i){
            auto w=std::make_unique<PerformanceTelemetry::Window>();
            w->tickStart=i*30;w->tickEnd=(i+1)*30;
            w->startNs=i*1000000000ULL;w->endNs=(i+1)*1000000000ULL;
            if(i<2)w->metrics[unsigned(PerformanceTelemetry::Id::OwnerAdvance)].time.add(1000);
            if(i==0)w->metrics[unsigned(PerformanceTelemetry::Id::WaitAI)].time.add(2000000);
            perf.history->append(std::move(*w));
        }
        EnginePerformancePanel panel;
        panel.scope=unsigned(PerformanceTelemetry::Id::WaitAI);
        panel.refresh();
        REQUIRE(panel.points.size()==3);
        CHECK(panel.points[0].value==2.);
        CHECK(panel.points[1].value==0.);
        CHECK(std::isnan(panel.points[2].value));
        panel.view=EnginePerformancePanel::View::PerTick;panel.refresh();
        CHECK(panel.points[1].value==0.);
        CHECK(std::isnan(panel.points[2].value));
        panel.scope=unsigned(PerformanceTelemetry::Id::GPUTime);panel.refresh();
        CHECK(std::isnan(panel.points[1].value));
        CHECK(perf.history->window(1).metrics[unsigned(PerformanceTelemetry::Id::WaitAI)].time.count==0);
    }
    TEST_CASE("the progress chart shows each producer that waited in the shown range")
    {
        glob2test::HeadlessGlobals globals;
        auto &perf=PerformanceTelemetry::collector();
        perf.history=std::make_unique<PerformanceTelemetry::History>();
        // Ten game minutes: AI waits in the first, claims in the last.
        for(unsigned i=0;i<10;++i){
            auto w=std::make_unique<PerformanceTelemetry::Window>();
            w->tickStart=i*1800;w->tickEnd=(i+1)*1800;
            w->startNs=i*60000000000ULL;w->endNs=(i+1)*60000000000ULL;
            w->metrics[unsigned(PerformanceTelemetry::Id::OwnerAdvance)].time.add(1000);
            if(i==0)w->metrics[unsigned(PerformanceTelemetry::Id::WaitAI)].time.add(2000000);
            if(i==9)w->metrics[unsigned(PerformanceTelemetry::Id::WaitClaims)].time.add(3000000);
            perf.history->append(std::move(*w));
        }
        EnginePerformancePanel panel;
        panel.initCharts();
        auto &chart=*std::find_if(panel.charts.begin(),panel.charts.end(),
            [](const auto &c){return c.title=="What holds up progress?";});
        REQUIRE(chart.nonZeroOnly);
        REQUIRE(chart.series.size()==unsigned(ComputeProducer::Count));
        REQUIRE(chart.styles.size()==chart.series.size());
        for(auto &s:chart.series)s->refresh();
        auto labels=[&]{std::vector<std::string> out;for(auto n:panel.visibleSeries(chart))out.push_back(chart.labels[n]);return out;};
        CHECK(labels()==std::vector<std::string>{"AI","Claims"});
        panel.recent=true;
        CHECK(labels()==std::vector<std::string>{"Claims"});
    }
	TEST_CASE("performance explorer units follow the selected population and denominator")
	{
		glob2test::HeadlessGlobals globals;
		auto &perf = PerformanceTelemetry::collector();
		perf.history = std::make_unique<PerformanceTelemetry::History>();
		auto w = std::make_unique<PerformanceTelemetry::Window>();
		w->tickStart = 0;
		w->tickEnd = 30;
		w->startNs = 0;
		w->endNs = 1000000000;
		auto &sampled = w->metrics[unsigned(PerformanceTelemetry::Id::PathResource)];
		sampled.calls = 2;
		auto &bytes = w->metrics[unsigned(PerformanceTelemetry::Id::RenderMemory)];
		bytes.calls = 1;
		bytes.time.add(4096);
		bytes.self = 4096;
		perf.history->append(std::move(*w));
		EnginePerformancePanel panel;
		panel.scope = unsigned(PerformanceTelemetry::Id::PathResource);
		panel.view = EnginePerformancePanel::View::Calls;
		panel.refresh();
		CHECK(panel.viewUnit() == "calls/min");
		CHECK(panel.points[0].value == 120.);
		panel.view = EnginePerformancePanel::View::Mean;
		panel.refresh();
		CHECK(std::isnan(panel.points[0].value));
		panel.scope = unsigned(PerformanceTelemetry::Id::RenderMemory);
		panel.view = EnginePerformancePanel::View::Total;
		CHECK(panel.viewUnit() == "MiB/min");
		panel.view = EnginePerformancePanel::View::PerTick;
		CHECK(panel.viewUnit() == "MiB/tick");
		panel.view = EnginePerformancePanel::View::Self;
		panel.refresh();
		CHECK(std::isnan(panel.points[0].value));
		panel.scope = PerformanceTelemetry::ScopeCount + 5;
		CHECK(panel.viewUnit() == "FPS");
		panel.scope = PerformanceTelemetry::ScopeCount + 9;
		CHECK(panel.viewUnit() == "%");
	}
	TEST_CASE("memory charts plot MiB, group owners and hide owners without data")
	{
		using PerformanceTelemetry::Id;
		glob2test::HeadlessGlobals globals;
		auto &perf = PerformanceTelemetry::collector();
		perf.history = std::make_unique<PerformanceTelemetry::History>();
		constexpr std::uint64_t MiB = 1024 * 1024;
		for (unsigned i = 0; i < 3; ++i)
		{
			auto w = std::make_unique<PerformanceTelemetry::Window>();
			w->tickStart = i * 512;
			w->tickEnd = (i + 1) * 512;
			w->startNs = i * 1000000000ULL;
			w->endNs = (i + 1) * 1000000000ULL;
			const auto gauge = [&](Id id, std::uint64_t bytes)
			{
				w->metrics[unsigned(id)].calls = 1;
				w->metrics[unsigned(id)].time.add(bytes);
			};
			gauge(Id::MemoryFootprint, 2048 * MiB);
			gauge(Id::MemoryAttributed, 1536 * MiB);
			gauge(Id::MemoryUnattributed, 512 * MiB);
			gauge(Id::MemoryMapCells, 3 * MiB);
			gauge(Id::MemoryMapVisibility, 1 * MiB);
			gauge(Id::MemorySpritesHD, 100 * MiB);
			gauge(Id::MemoryTeamColour, 20 * MiB);
			perf.history->append(std::move(*w));
		}
		EnginePerformancePanel panel;
		panel.initCharts();
		const auto chart = [&](const char *title) -> auto &
		{
			return *std::find_if(panel.charts.begin(), panel.charts.end(),
								 [&](const auto &c) { return c.title == title; });
		};
		auto &usage = chart("How much memory is the game using?");
		REQUIRE(usage.series.size() == 3);
		for (auto &s : usage.series)
			s->refresh();
		CHECK(usage.series[0]->points.back().value == 2048.);
		CHECK(usage.series[2]->points.back().value == 512.);
		auto &owners = chart("Where is the memory going?");
		REQUIRE(owners.nonZeroOnly);
		for (auto &s : owners.series)
			s->refresh();
		std::vector<std::string> shown;
		for (auto n : panel.visibleSeries(owners))
			shown.push_back(owners.labels[n]);
		CHECK(shown == std::vector<std::string>{"Map", "Sprites"});
		const auto value = [&](const char *label)
		{
			const auto n = std::size_t(std::find(owners.labels.begin(), owners.labels.end(), label) -
									   owners.labels.begin());
			return owners.series[n]->points.back().value;
		};
		CHECK(value("Map") == 4.);
		CHECK(value("Sprites") == 120.);
		panel.scope = unsigned(Id::MemoryFootprint);
		panel.view = EnginePerformancePanel::View::Maximum;
		CHECK(panel.viewUnit() == "MiB");
		CHECK(std::string(PerformanceTelemetry::category(unsigned(Id::MemoryFootprint))) == "memory");
	}
	TEST_CASE("performance legends distinguish repeated paused tick windows")
	{
		glob2test::HeadlessGlobals globals;
		auto &perf = PerformanceTelemetry::collector();
		perf.history = std::make_unique<PerformanceTelemetry::History>();
		for (unsigned i = 0; i < 3; ++i)
		{
			auto w = std::make_unique<PerformanceTelemetry::Window>();
			w->tickStart = i ? 30 : 0;
			w->tickEnd = 30;
			w->startNs = i * 1000000000ULL;
			w->endNs = (i + 1) * 1000000000ULL;
			auto &frames = w->metrics[unsigned(PerformanceTelemetry::Id::FrameInterval)];
			frames.calls = 1;
			frames.time.add((i + 1) * 10000000ULL);
			perf.history->append(std::move(*w));
		}
		EnginePerformancePanel panel;
		panel.scope = unsigned(PerformanceTelemetry::Id::FrameInterval);
		panel.refresh();
		GAGGUI::ui::FixedTextMeasurer measurer;
		glob2test::RecordingCanvas canvas({600, 220}, measurer);
		const auto plot = panel.paintLines(canvas, {0, 0, 600, 220}, {&panel}, {"Frames"}, "ms");
		CHECK(std::any_of(canvas.texts.begin(), canvas.texts.end(),
						  [](const auto &entry) { return entry.second == "Frames: 30.00 ms"; }));
		panel.inspect(599, plot, panel.points);
		canvas.texts.clear();
		panel.paintLines(canvas, {0, 0, 600, 220}, {&panel}, {"Frames"}, "ms");
		CHECK(std::any_of(canvas.texts.begin(), canvas.texts.end(),
						  [](const auto &entry) { return entry.second == "Frames: 30.00 ms"; }));
	}
	TEST_CASE("performance explorer inspection and GPU pass samples share the dashboard presenter")
	{
		glob2test::HeadlessGlobals globals;
		auto &perf = PerformanceTelemetry::collector();
		perf.history = std::make_unique<PerformanceTelemetry::History>();
		for (unsigned i = 0; i < 3; ++i)
		{
			auto w = std::make_unique<PerformanceTelemetry::Window>();
			w->tickStart = i * 30;
			w->tickEnd = (i + 1) * 30;
			w->startNs = i * 1000000000ULL;
			w->endNs = (i + 1) * 1000000000ULL;
			auto &gpu = w->metrics[unsigned(PerformanceTelemetry::Id::GPURenderPass)];
			gpu.calls = 1;
			gpu.time.add((i + 1) * 1000000ULL);
			perf.history->append(std::move(*w));
		}
		EnginePerformancePanel panel;
		panel.initCharts();
		const auto &render = *std::find_if(panel.charts.begin(), panel.charts.end(),
										   [](const auto &c) { return c.title == "Rendering work"; });
		CHECK(render.series.size() == 3);
		CHECK(render.series.back()->scope == unsigned(PerformanceTelemetry::Id::GPURenderPass));
		panel.scope = unsigned(PerformanceTelemetry::Id::GPURenderPass);
		panel.refresh();
		GAGGUI::ui::FixedTextMeasurer measurer;
		glob2test::RecordingCanvas canvas({600, 220}, measurer);
		panel.paint(canvas, {0, 0, 600, 220});
		panel.inspect(panel.explorerPlot.left +
						  (panel.explorerPlot.right - panel.explorerPlot.left) * (2. / 3.),
					  panel.explorerPlot, panel.points);
		canvas.texts.clear();
		panel.paint(canvas, {0, 0, 600, 220});
		CHECK(std::any_of(canvas.texts.begin(), canvas.texts.end(), [](const auto &entry)
						  { return entry.second == "Value: 2.00 ms (n=1)"; }));
		CHECK(std::any_of(canvas.texts.begin(), canvas.texts.end(), [](const auto &entry)
						  { return entry.second.starts_with("Selected: "); }));
	}
	TEST_CASE("performance chart geometry respects enlarged text and measured plot margins")
	{
		glob2test::HeadlessGlobals globals;
		auto &perf = PerformanceTelemetry::collector();
		perf.history = std::make_unique<PerformanceTelemetry::History>();
		for (unsigned i = 0; i < 3; ++i)
		{
			auto w = std::make_unique<PerformanceTelemetry::Window>();
			w->tickStart = i * 30;
			w->tickEnd = (i + 1) * 30;
			w->startNs = i * 1000000000ULL;
			w->endNs = (i + 1) * 1000000000ULL;
			w->metrics[unsigned(PerformanceTelemetry::Id::FrameInterval)].time.add((i + 1) *
																				   1000000000ULL);
			perf.history->append(std::move(*w));
		}
		EnginePerformancePanel panel;
		panel.scope = unsigned(PerformanceTelemetry::Id::FrameInterval);
		panel.refresh();
		GAGGUI::ui::FixedTextMeasurer measurer(12, 28);
		glob2test::RecordingCanvas canvas({600, 330}, measurer);
		const auto plot = panel.paintLines(canvas, {0, 0, 600, 330}, {&panel, &panel, &panel},
										   {"CPU", "GPU", "GPU passes"}, "ms");
		CHECK(plot.left > 52);
		// All header rows, axis values and legends must fit at the actual font size.
		for (std::size_t i = 0; i < canvas.texts.size(); ++i)
		{
			const auto &[at, text] = canvas.texts[i];
			const GAGGUI::ui::Rect rect{at.x, at.y,
										measurer.width(GAGGUI::ui::FontRole::Support, text), 28};
			CHECK((GAGGUI::ui::Rect{0, 0, 600, 330}.contains(rect)));
			for (std::size_t j = 0; j < i; ++j)
			{
				const auto &[otherAt, other] = canvas.texts[j];
				const GAGGUI::ui::Rect otherRect{
					otherAt.x, otherAt.y, measurer.width(GAGGUI::ui::FontRole::Support, other), 28};
				CHECK(rect.intersect(otherRect).empty());
			}
		}
		panel.inspect(plot.left + (plot.right - plot.left) * (2. / 3.), plot, panel.points);
		CHECK(panel.cursorMinute == doctest::Approx(2. / 60.));
	}
	TEST_CASE("capture latency charts use completed captures rather than frame delta samples")
	{
		glob2test::HeadlessGlobals globals;
		auto &perf = PerformanceTelemetry::collector();
		perf.history = std::make_unique<PerformanceTelemetry::History>();
		for (unsigned i = 0; i < 2; ++i)
		{
			auto w = std::make_unique<PerformanceTelemetry::Window>();
			w->tickStart = i * 30;
			w->tickEnd = (i + 1) * 30;
			w->startNs = i * 1000000000ULL;
			w->endNs = (i + 1) * 1000000000ULL;
			w->metrics[unsigned(PerformanceTelemetry::Id::CaptureLatency)].time.add(i ? 0
																					  : 30000000);
			w->metrics[unsigned(PerformanceTelemetry::Id::CaptureCount)].time.add(i ? 0 : 3);
			perf.history->append(std::move(*w));
		}
		EnginePerformancePanel panel;
		panel.scope = unsigned(PerformanceTelemetry::Id::CaptureLatency);
		panel.refresh();
		CHECK(panel.viewUnit() == "ms/capture");
		CHECK(panel.points[0].value == 10.);
		CHECK(std::isnan(panel.points[1].value));
		panel.view = EnginePerformancePanel::View::Calls;
		panel.refresh();
		CHECK(panel.viewUnit() == "captures/min");
		CHECK(panel.points[0].value == 180.);
		CHECK(panel.points[1].value == 0.);
		panel.view = EnginePerformancePanel::View::Total;
		panel.refresh();
		CHECK(panel.points[0].value == 1800.);
		CHECK(panel.points[1].value == 0.);
		panel.view = EnginePerformancePanel::View::PerTick;
		panel.refresh();
		CHECK(panel.points[0].value == 1.);
		for (const auto view :
			 {EnginePerformancePanel::View::Self, EnginePerformancePanel::View::P50,
			  EnginePerformancePanel::View::P95, EnginePerformancePanel::View::P99,
			  EnginePerformancePanel::View::Maximum, EnginePerformancePanel::View::Deviation})
		{
			panel.view = view;
			panel.refresh();
			CHECK(std::isnan(panel.points[0].value));
		}
	}
	TEST_CASE("measurement screenshots [display][artifacts]")
	{
		glob2test::HeadlessGlobals globals(glob2test::GlobalsOptions{.display = true, .loadStrings = true, .width = 640, .height = 480});
		measurementScreenshots(glob2test::artifactDir().string().c_str());
	}
	TEST_CASE("AI telemetry continues across a save [save-format]")
	{
		glob2test::HeadlessGlobals globals;
		// A four-controller game saved at tick 256.
		aiTelemetryContinuation(glob2test::inflated("echo/current159-shared-gradient-256.game.gz").string().c_str());
	}
}

TEST_CASE("Scripting identity survives conversion and save load" * doctest::test_suite("JavaScriptLifecycle"))
{
 glob2test::HeadlessGlobals globals;
 TeamStatsMeasurementFixture w;
 auto *inn=w.building("inn",8,8,1);
 inn->setMaterial(WHEAT, 10);
 inn->setMaterial(CHERRY, 10);
 inn->updateCallLists();
 TeamStatsMeasurementFixture::allowConversion(inn);
 w.game.teams[1]->sharedVisionFood |= w.game.teams[0]->me;
 w.game.teams[1]->allies &= ~w.game.teams[0]->me;
 auto *u=w.unit(EXPLORER,12,8);
 u->hungry=u->trigHungry;
 u->medical=Unit::MED_HUNGRY;
 u->setNeedToRecheckMedical(true);
 u->entityRandom.nextU32();
 const auto randomBefore=u->entityRandom;
 TeamStatsMeasurementFixture::activity(u);
 REQUIRE(u->owner==w.game.teams[1]);
 CHECK(u->entityRandom==randomBefore);
 REQUIRE(w.game.scriptGenerations[Game::scriptGenerationIndex(false, 1, Unit::GIDtoID(u->gid))]==u->scriptIdentity);
 auto loaded=roundTrip(w.game);
 REQUIRE(loaded->game.teams[1]->myUnits[Unit::GIDtoID(u->gid)]->scriptIdentity==u->scriptIdentity);
 CHECK(loaded->game.scriptGenerations==w.game.scriptGenerations);
 CHECK(loaded->game.teams[1]->myUnits[Unit::GIDtoID(u->gid)]->entityRandom==randomBefore);
}

TEST_CASE("Scripting level reset preserves generation counters" * doctest::test_suite("JavaScriptLifecycle"))
{
 glob2test::HeadlessGlobals globals;
 TeamStatsMeasurementFixture w;
 auto *u=w.unit();
 auto generations=w.game.scriptGenerations;
 auto identity=u->scriptIdentity;
 u->resetAtLevel(1);
 CHECK(u->scriptIdentity==identity);
 CHECK(w.game.scriptGenerations==generations);
}

TEST_CASE("Scripting conversion allocates fresh identity in a reused destination slot" * doctest::test_suite("JavaScriptLifecycle"))
{
 glob2test::HeadlessGlobals globals;
 TeamStatsMeasurementFixture w;
 auto* previous=w.unit(EXPLORER,20,20,1);
 auto previousReference=Script::Value::object().set("id",unsigned(previous->gid)).set("generation",previous->scriptIdentity);
 REQUIRE(w.game.removeUnitAndBuildingAndFlags(20,20,Game::DEL_UNIT));
 auto *inn=w.building("inn",8,8,1);
 inn->setMaterial(WHEAT, 10); inn->setMaterial(CHERRY, 10); inn->updateCallLists();
 TeamStatsMeasurementFixture::allowConversion(inn);
 w.game.teams[1]->sharedVisionFood |= w.game.teams[0]->me;
 w.game.teams[1]->allies &= ~w.game.teams[0]->me;
 auto *u=w.unit(EXPLORER,12,8);
 auto originalReference=Script::Value::object().set("id",unsigned(u->gid)).set("generation",u->scriptIdentity);
 u->hungry=u->trigHungry; u->medical=Unit::MED_HUNGRY; u->setNeedToRecheckMedical(true);
 TeamStatsMeasurementFixture::activity(u);
 REQUIRE(u->owner==w.game.teams[1]);
 CHECK(u->scriptIdentity==2);
 Script::Observations world(w.game,-1);
 CHECK(world.query("unit",{previousReference}).kind==Script::Value::Null);
 CHECK(world.query("unit",{originalReference}).kind==Script::Value::Null);
 auto loaded=roundTrip(w.game);
 Script::Observations restored(loaded->game,-1);
 CHECK(restored.query("unit",{previousReference}).kind==Script::Value::Null);
 CHECK(restored.query("unit",{originalReference}).kind==Script::Value::Null);
}

TEST_CASE("Editor building deletion clears ability lists before save and slot reuse" * doctest::test_suite("TeamStatsSave"))
{
 glob2test::HeadlessGlobals globals;
 TeamStatsMeasurementFixture w;
 auto* swarm=w.building("swarm");
 auto* team=w.game.teams[0];
 team->addToStaticAbilitiesLists(swarm);
 REQUIRE(std::find(team->swarms.begin(),team->swarms.end(),swarm)!=team->swarms.end());
 swarm->maxUnitWorking=1;
 swarm->updateCallLists();
 REQUIRE(std::find(team->buildingsNeedingUnits[swarm->priority].begin(),team->buildingsNeedingUnits[swarm->priority].end(),swarm)!=team->buildingsNeedingUnits[swarm->priority].end());
 const auto slot=Building::GIDtoID(swarm->gid);
 team->buildingsTryToBuildingSiteRoom.push_back(swarm);
 team->buildingsWaitingForDestruction.push_back(swarm);
 team->buildingsToBeDestroyed.push_back(swarm);
 REQUIRE(w.game.removeUnitAndBuildingAndFlags(8,8,Game::DEL_BUILDING));
 CHECK(team->swarms.empty());
 CHECK(team->buildingsTryToBuildingSiteRoom.empty());
 CHECK(team->buildingsWaitingForDestruction.empty());
 CHECK(team->buildingsToBeDestroyed.empty());
 for(const auto& entry:team->buildingsNeedingUnits)
  CHECK(std::find(entry.second.begin(),entry.second.end(),swarm)==entry.second.end());
 auto loaded=roundTrip(w.game);
 CHECK(loaded->game.teams[0]->myBuildings[slot]==nullptr);
 CHECK(loaded->game.teams[0]->swarms.empty());
 auto* inn=w.building("inn");
 CHECK(Building::GIDtoID(inn->gid)==slot);
 loaded=roundTrip(w.game);
 CHECK(loaded->game.teams[0]->swarms.empty());
 CHECK(loaded->game.teams[0]->myBuildings[slot]!=nullptr);
 // Virtual flags do not occupy map cells; the physical-building fixture
 // helper intentionally writes occupancy and is inappropriate here.
 const auto flagType=globalContainer->buildingsTypes.getTypeNum("clearingflag",0,false);
 REQUIRE(flagType>=0);
 auto* flag=w.game.addBuilding(16,16,flagType,0);
 REQUIRE(flag!=nullptr);
 team->addToStaticAbilitiesLists(flag);
 flag->maxUnitWorking=1;
 flag->updateCallLists();
 REQUIRE(std::find(team->buildingsNeedingUnits[flag->priority].begin(),team->buildingsNeedingUnits[flag->priority].end(),flag)!=team->buildingsNeedingUnits[flag->priority].end());
 REQUIRE(std::find(team->clearingFlags.begin(),team->clearingFlags.end(),flag)!=team->clearingFlags.end());
 REQUIRE(w.game.removeUnitAndBuildingAndFlags(16,16,Game::DEL_FLAG));
 CHECK(team->clearingFlags.empty());
 CHECK(team->virtualBuildings.empty());
 for(const auto& entry:team->buildingsNeedingUnits)
  CHECK(std::find(entry.second.begin(),entry.second.end(),flag)==entry.second.end());
 loaded=roundTrip(w.game);
 CHECK(loaded->game.teams[0]->clearingFlags.empty());
 CHECK(loaded->game.teams[0]->virtualBuildings.empty());
}

TEST_CASE("Scripting editor deletion and reuse never revive a reference" * doctest::test_suite("JavaScriptLifecycle"))
{
 glob2test::HeadlessGlobals globals;
 TeamStatsMeasurementFixture w;
 auto* unit=w.unit(); auto* building=w.building("inn");
 auto unitRef=Script::Value::object().set("id",unsigned(unit->gid)).set("generation",unit->scriptIdentity);
 auto buildingRef=Script::Value::object().set("id",unsigned(building->gid)).set("generation",building->scriptIdentity);
 REQUIRE(w.game.removeUnitAndBuildingAndFlags(20,20,Game::DEL_UNIT));
 REQUIRE(w.game.removeUnitAndBuildingAndFlags(8,8,Game::DEL_BUILDING));
 Script::Observations world(w.game,-1);
 CHECK(world.query("unit",{unitRef}).kind==Script::Value::Null);
 CHECK(world.query("building",{buildingRef}).kind==Script::Value::Null);
 unit=w.unit(); building=w.building("inn");
 CHECK(unit->scriptIdentity==2); CHECK(building->scriptIdentity==2);
 CHECK(world.query("unit",{unitRef}).kind==Script::Value::Null);
 CHECK(world.query("building",{buildingRef}).kind==Script::Value::Null);
 auto loaded=roundTrip(w.game);
 Script::Observations restored(loaded->game,-1);
 CHECK(restored.query("unit",{unitRef}).kind==Script::Value::Null);
 CHECK(restored.query("building",{buildingRef}).kind==Script::Value::Null);
}

TEST_CASE("Scripting building completion upgrade and repair preserve identity" * doctest::test_suite("JavaScriptLifecycle"))
{
 glob2test::HeadlessGlobals globals;
 for(auto kind:{Building::NEW_BUILDING,Building::UPGRADE,Building::REPAIR})
 {
  CAPTURE(kind);
  TeamStatsMeasurementFixture w;
  auto* site=w.building("inn",8,8,0,kind==Building::NEW_BUILDING,0);
  auto generations=w.game.scriptGenerations; auto identity=site->scriptIdentity;
  site->entityRandom.nextU32(); const auto randomBefore=site->entityRandom;
  if(kind!=Building::NEW_BUILDING) {
   if(kind==Building::REPAIR)--site->hp;
   site->launchConstruction(1,1);
   REQUIRE(site->constructionResultState==kind);
   // Team::syncStep normally performs this queued transition. Updating the
   // building alone cannot move an upgrade or repair into its site stage.
   REQUIRE(site->tryToBuildingSiteRoom());
  }
  REQUIRE(site->type->isBuildingSite);
  REQUIRE(site->constructionResultState==kind);
  for(int resource=0;resource<MaterialCount;++resource)site->setMaterial(resource, site->constructionBudget[resource]);
  REQUIRE(site->reserveMaterials(site->constructionBudget));
  site->constructionReserved=site->constructionBudget;
  site->update(); site->update();
  REQUIRE_FALSE(site->type->isBuildingSite);
  CHECK(site->scriptIdentity==identity);
  CHECK(site->entityRandom==randomBefore);
  CHECK(w.game.scriptGenerations==generations);
  auto loaded=roundTrip(w.game);
  CHECK(loaded->game.scriptGenerations==generations);
  CHECK(loaded->game.teams[0]->myBuildings[Building::GIDtoID(site->gid)]->entityRandom==randomBefore);
 }
}

TEST_CASE("Scripting conversion back never resurrects the original reference" * doctest::test_suite("JavaScriptLifecycle"))
{
 glob2test::HeadlessGlobals globals;
 TeamStatsMeasurementFixture world;
 auto *destination=world.building("inn",8,8,1);
 auto *home=world.building("inn",16,8,0);
 destination->setMaterial(WHEAT, 10); destination->setMaterial(CHERRY, 10); destination->updateCallLists();
 TeamStatsMeasurementFixture::allowConversion(destination);
 world.game.teams[1]->sharedVisionFood |= world.game.teams[0]->me;
 world.game.teams[1]->allies &= ~world.game.teams[0]->me;
 auto *unit=world.unit(EXPLORER,12,8);
 auto reference=Script::Value::object().set("id",unsigned(unit->gid)).set("generation",unit->scriptIdentity);
 unit->hungry=unit->trigHungry; unit->medical=Unit::MED_HUNGRY; unit->setNeedToRecheckMedical(true);
 TeamStatsMeasurementFixture::activity(unit);
 REQUIRE(unit->owner==world.game.teams[1]);
 auto converted=Script::Value::object().set("id",unsigned(unit->gid)).set("generation",unit->scriptIdentity);
 destination->setMaterial(WHEAT, 0); destination->setMaterial(CHERRY, 0); destination->updateCallLists();
 home->setMaterial(WHEAT, 10); home->setMaterial(CHERRY, 10); home->updateCallLists();
 TeamStatsMeasurementFixture::allowConversion(home);
 world.game.teams[0]->sharedVisionFood |= world.game.teams[1]->me;
 world.game.teams[0]->allies &= ~world.game.teams[1]->me;
 unit->hungry=unit->trigHungry; unit->medical=Unit::MED_HUNGRY; unit->setNeedToRecheckMedical(true);
 TeamStatsMeasurementFixture::activity(unit);
 REQUIRE(unit->owner==world.game.teams[0]);
 CHECK(unit->scriptIdentity==2);
 Script::Observations observations(world.game,-1);
 CHECK(observations.query("unit",{reference}).kind==Script::Value::Null);
 CHECK(observations.query("unit",{converted}).kind==Script::Value::Null);
 auto loaded=roundTrip(world.game);
 Script::Observations restored(loaded->game,-1);
 CHECK(restored.query("unit",{reference}).kind==Script::Value::Null);
 CHECK(restored.query("unit",{converted}).kind==Script::Value::Null);
}

TEST_CASE("Scripting normal death invalidates lookup before cleanup and slot reuse" * doctest::test_suite("JavaScriptLifecycle"))
{
 glob2test::HeadlessGlobals globals;
 TeamStatsMeasurementFixture world;
 world.building("inn");
 auto *unit=world.unit();
 auto reference=Script::Value::object().set("id",unsigned(unit->gid)).set("generation",unit->scriptIdentity);
 auto slot=Unit::GIDtoID(unit->gid);
 unit->hp=-1;
 TeamStatsMeasurementFixture::medical(unit);
 Script::Observations observations(world.game,-1);
 CHECK(observations.query("unit",{reference}).kind==Script::Value::Null);
 world.game.teams[0]->syncStep();
 REQUIRE(world.game.teams[0]->myUnits[slot]==nullptr);
 auto *replacement=world.unit();
 CHECK(Unit::GIDtoID(replacement->gid)==slot);
 CHECK(replacement->scriptIdentity==2);
 CHECK(observations.query("unit",{reference}).kind==Script::Value::Null);
 auto loaded=roundTrip(world.game);
 Script::Observations restored(loaded->game,-1);
 CHECK(restored.query("unit",{reference}).kind==Script::Value::Null);
}

TEST_CASE("Compact telemetry retains every sample across chunk boundaries" * doctest::test_suite("TeamStatsSave"))
{
    using namespace AITelemetry;
    auto series=std::make_shared<Series>();
    series->fields=schema(0);
    series->playerName="history fixture";
    series->fields.push_back({"float_bits","bits","exact bit patterns",Real,Gauge});
    for(unsigned n=0;n<513;++n)
    {
        Sample sample; sample.tick=n*512; sample.available=(n%3)!=0;
        sample.values.resize(series->fields.size());
        for(size_t f=0;f<sample.values.size();++f)
        {
            auto& v=sample.values[f];
            v.bits=f%3==0?UINT64_MAX-n:f%3==1?Uint64(n)*0x123456789abcdefULL:0x8000000000000000ULL;
            v.updated=n?n*512-1:0;v.valid=(f+n)%2;
        }
        series->history.push_back(std::move(sample));
    }
    series->current=series->history.back();
    for(bool text:{false,true})
    {
        auto* memory=new GAGCore::MemoryStreamBackend;
        std::unique_ptr<GAGCore::OutputStream> out(text?static_cast<GAGCore::OutputStream*>(new GAGCore::TextOutputStream(memory)):static_cast<GAGCore::OutputStream*>(new GAGCore::BinaryOutputStream(memory)));
        save(out.get(),{series});
        auto bytes=memory->takeContents();
        auto source=std::make_unique<GAGCore::MemoryStreamBackend>(bytes.data(),bytes.size());source->seekFromStart(0);
        std::unique_ptr<GAGCore::InputStream> in(text?static_cast<GAGCore::InputStream*>(new GAGCore::TextInputStream(source.get())):static_cast<GAGCore::InputStream*>(new GAGCore::BinaryInputStream(source.release())));
        std::vector<std::shared_ptr<Series>> restored;
        load(in.get(),restored,VERSION_MINOR);
        REQUIRE(restored.size()==1);
        CHECK(restored[0]->fields==series->fields);
        CHECK(restored[0]->current==series->current);
        CHECK(restored[0]->history==series->history);
    }
}

TEST_CASE("Compact identity tables preserve unused slots and reject invalid entries" * doctest::test_suite("JavaScriptCompatibility"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::GameOptions options; options.header=true;
    glob2test::HeadlessGame world(options);
    REQUIRE(world.game.sgslScript.compileScript(&world.game,"").type==ErrorReport::ET_OK);
    world.game.scriptGenerations[7]=42;
    world.game.scriptGenerations.back()=UINT32_MAX;
    class IdentityFields : public GAGCore::BinaryOutputStream
    {
    public:
        using BinaryOutputStream::BinaryOutputStream;
        std::vector<size_t> indices,values;
        bool identities=false;
        void writeUint32(const Uint32 v,std::string_view name) override
        {
            if(name=="nonzero") identities=true;
            if(identities && name=="index") indices.push_back(getPosition());
            if(identities && name=="value") values.push_back(getPosition());
            BinaryOutputStream::writeUint32(v,name);
        }
    };
    auto* memory=new GAGCore::MemoryStreamBackend;
    IdentityFields out(memory);world.game.save(&out,false,"sparse identities");
    const auto bytes=memory->takeContents();
    REQUIRE(out.indices.size()==2);
    const auto loadBytes=[&](const std::string& data) {
        GAGCore::BinaryInputStream in(new GAGCore::MemoryStreamBackend(data.data(),data.size()));in.seekFromStart(0);
        GameGUI restored;
        REQUIRE(restored.game.load(&in));
        CHECK(restored.game.scriptGenerations==world.game.scriptGenerations);
    };
    loadBytes(bytes);
    for(int variant=0;variant<3;++variant)
    {
        auto bad=bytes;
        const size_t offset=variant==2?out.values[0]:out.indices[1];
        const Uint32 value=variant==0?7:variant==1?UINT32_MAX:0;
        for(int b=0;b<4;++b) bad[offset+b]=char(value>>(24-8*b));
        CHECK_THROWS(loadBytes(bad));
    }
}

TEST_CASE("Compact team histories preserve samples across two batch boundaries" * doctest::test_suite("TeamStatsSave"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::GameOptions options; options.header = true;
    glob2test::HeadlessGame world(options);
    REQUIRE(world.game.sgslScript.compileScript(&world.game, "").type == ErrorReport::ET_OK);
    auto& stats = world.team->stats;
    // Drive the public sampling path, so the private end-game history is populated
    // exactly as in play. Distinct counters catch misplaced rows and columns.
    for (unsigned n = 0; n < 513; ++n)
    {
        world.game.stepCounter = n * 512;
        world.team->prestige = n * 7;
        stats.editMeasurements().births[0] = Uint64(n) * 0x100000001ULL;
        stats.editMeasurements().deaths[1][GameplayMeasurements::COMBAT] = UINT64_MAX - n;
        stats.step(world.team);
    }
    REQUIRE(stats.getEndOfGameStats().size() == 513);
    REQUIRE(stats.measurementHistory.size() == 513);
    // Exercise the compact binary format. Scalar text coverage stays in
    // textRoundTrip; its legacy end-game labels are not valid text identifiers.
    auto restored = roundTrip(world.game);
    compare(stats, restored->game.teams[0]->stats);
}


TEST_CASE("Sparse variant snapshot reset clears vanished types without clearing history" * doctest::test_suite("TeamStatsSave"))
{
    glob2test::HeadlessGlobals globals;
    glob2test::GameOptions options; options.header=true;
    glob2test::HeadlessGame world(options);
    auto catalog=nlohmann::json::parse(world.game.buildingsTypes.snapshotJson());
    auto dormant=catalog["variants"][world.game.buildingsTypes.getTypeNum("stonewall",0,false)];
    dormant["previous"]=""; dormant["next"]=""; dormant["properties"]["type"]="";
    dormant["semantics"]["repairable"]=false; dormant["semantics"]["placeable"]=false;
    for (int id=int(catalog["variants"].size()); id<1024; ++id) {
        dormant["id"]=id; dormant["key"]="snapshot-dormant-"+std::to_string(id);
        catalog["variants"].push_back(dormant);
    }
    world.game.buildingsTypes.loadSnapshotJson(catalog.dump()); world.game.configureBuildingCatalog();
    auto* first=world.addBuilding("inn",4,4); auto* second=world.addBuilding("inn",10,4);
    auto* rare=world.game.addBuilding(16,4,1023,0,0,0);
    REQUIRE(first); REQUIRE(second); REQUIRE(rare);
    const auto inn=size_t(first->typeNum);
    auto& stats=world.team->stats;
    stats.beginMeasurementSnapshot(world.team);
    stats.observeMeasurementBuilding(first); stats.observeMeasurementBuilding(second); stats.observeMeasurementBuilding(rare);
    REQUIRE(stats.measurements().variants[inn].count==2);
    REQUIRE(stats.measurements().variants[1023].count==1);
    auto& history=stats.editMeasurements().variants[1023];
    history.completed[0]=7; history.removed[1]=9; history.trapped[1][0]=11;
    // The next observed cohort no longer contains either inn; old counts must
    // disappear while cumulative and independently sampled fields survive.
    stats.beginMeasurementSnapshot(world.team); stats.observeMeasurementBuilding(rare);
    CHECK(stats.measurements().variants[inn].count==0);
    CHECK(stats.measurements().variants[1023].count==1);
    CHECK(history.completed[0]==7); CHECK(history.removed[1]==9); CHECK(history.trapped[1][0]==11);
    stats.beginMeasurementSnapshot(world.team);
    CHECK(stats.measurements().variants[1023].count==0);
    stats.beginMeasurementSnapshot(world.team);
    CHECK(stats.measurements().variants[inn].count==0);
    stats.initializeMeasurements(123);
    stats.beginMeasurementSnapshot(world.team); stats.observeMeasurementBuilding(first);
    CHECK(stats.measurements().variants[inn].count==1);
    CHECK(stats.measurements().variants[1023]==BuildingMeasurement{});
}

TEST_CASE("Sparse variant reset accepts refreshed diagnostics and restored snapshots" * doctest::test_suite("TeamStatsSave"))
{
    glob2test::HeadlessGlobals globals;
    for (bool text : {false,true}) {
        CAPTURE(text);
        glob2test::GameOptions options; options.header=true;
        glob2test::HeadlessGame world(options);
        REQUIRE(world.game.sgslScript.compileScript(&world.game,"").type==ErrorReport::ET_OK);
        auto* inn=world.addBuilding("inn",4,4); REQUIRE(inn);
        const auto type=size_t(inn->typeNum);
        const auto absent=size_t(world.game.buildingsTypes.getTypeNum("stonewall",0,false));
        auto& stats=world.team->stats;
        stats.refreshMeasurements(world.team);
        stats.editMeasurements().variants[absent].count=99; // public diagnostic replacement
        stats.refreshMeasurements(world.team);
        CHECK(stats.measurements().variants[absent].count==0);
        CHECK(stats.measurements().variants[type].count==1);
        auto* memory=new GAGCore::MemoryStreamBackend;
        std::unique_ptr<GAGCore::OutputStream> out(text
            ? static_cast<GAGCore::OutputStream*>(new GAGCore::TextOutputStream(memory))
            : static_cast<GAGCore::OutputStream*>(new GAGCore::BinaryOutputStream(memory)));
        world.game.save(out.get(),false,"sparse snapshot counts");
        out->flush();
        const auto bytes=memory->takeContents();
        for (int repeat=0;repeat<2;++repeat) {
            auto source=std::make_unique<GAGCore::MemoryStreamBackend>(bytes.data(),bytes.size()); source->seekFromStart(0);
            std::unique_ptr<GAGCore::InputStream> in(text
                ? static_cast<GAGCore::InputStream*>(new GAGCore::TextInputStream(source.get()))
                : static_cast<GAGCore::InputStream*>(new GAGCore::BinaryInputStream(source.release())));
            GameGUI restored; REQUIRE(restored.game.load(in.get()));
            auto& loaded=restored.game.teams[0]->stats;
            REQUIRE(loaded.measurements().variants[type].count==1);
            loaded.beginMeasurementSnapshot(restored.game.teams[0]);
            CHECK(loaded.measurements().variants[type].count==0);
            loaded.observeMeasurementBuilding(restored.game.teams[0]->myBuildings[0]);
            CHECK(loaded.measurements().variants[type].count==1);
            loaded.beginMeasurementSnapshot(restored.game.teams[0]);
            CHECK(loaded.measurements().variants[type].count==0);
        }
    }
}

TEST_CASE("Delayed observation telemetry saves remain readable" * doctest::test_suite("TeamStatsSave"))
{
    using namespace AITelemetry;
    for (bool text : {false, true})
    {
        const auto read = [&](std::vector<Uint32> ticks, Uint32 current, int version) {
            auto series = std::make_shared<Series>();
            series->fields = schema(0);
            series->current.tick = current;
            series->current.values.resize(series->fields.size());
            for (auto tick : ticks) {
                auto sample = series->current;
                sample.tick = tick;
                series->history.push_back(sample);
            }
            auto* memory = new GAGCore::MemoryStreamBackend;
            std::unique_ptr<GAGCore::OutputStream> out(text ? static_cast<GAGCore::OutputStream*>(new GAGCore::TextOutputStream(memory)) : static_cast<GAGCore::OutputStream*>(new GAGCore::BinaryOutputStream(memory)));
            save(out.get(), {series});
            auto bytes = memory->takeContents();
            auto source = std::make_unique<GAGCore::MemoryStreamBackend>(bytes.data(), bytes.size());
            source->seekFromStart(0);
            std::unique_ptr<GAGCore::InputStream> in(text ? static_cast<GAGCore::InputStream*>(new GAGCore::TextInputStream(source.get())) : static_cast<GAGCore::InputStream*>(new GAGCore::BinaryInputStream(source.release())));
            std::vector<std::shared_ptr<Series>> restored;
            load(in.get(), restored, version);
            REQUIRE(restored.size() == 1);
            CHECK(restored[0]->history == series->history);
        };
        CHECK_NOTHROW(read({0, 504, 1016}, 1016, 143));
        CHECK_NOTHROW(read({0, 512, 1024}, 1024, 142));
        CHECK_THROWS(read({504}, 1016, 142));
        CHECK_THROWS(read({504, 504}, 1016, 143));
        CHECK_THROWS(read({1016, 504}, 1016, 143));
        CHECK_THROWS(read({1024}, 1016, 143));
        CHECK_THROWS(read({0, 1, 2, 3}, 3, 143));
    }
}
