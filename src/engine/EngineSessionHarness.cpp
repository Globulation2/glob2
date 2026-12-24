// SPDX-License-Identifier: GPL-3.0-or-later
#include <Environment.h>
#include "ScopedAgeBand.h"
#include "sim/snapshot/SnapshotStore.h"
#include "gradient/MapRouting.h"
#include "HeadlessGlobals.h"
#include "HeadlessGame.h"
#include "DrawFixtures.h"
#include "ScopedEnvironment.h"
#include <vector>
#include <string>
#include <memory>
#include <algorithm>
#include <utility>
#include <chrono>
#include <thread>
#include <future>
#include <cstdlib>
#include <cstdint>
#include <iterator>
#include "Engine.h"
#include "OutcomeReason.h"
#include "NetEngine.h"
#include "Player.h"
#include "AI.h"
#include "AIJavaScript.h"
#include <array>
#include <StreamBackend.h>
#include "sim/SimulationRunner.h"
#include "sim/presentation/SceneInputs.h"
#include "sim/presentation/ScenePreparation.h"
#include "MenuColony.h"
#include "render/ViewState.h"
#include "GameGUITouch.h"
#include <GraphicContext.h>
#include "Unit.h"
#include "Building.h"
#include "GameSessionScreen.h"
#include "GameUtilities.h"
#include "MapEdit.h"
#include "SettingsScreen.h"
#include "ChooseMapScreen.h"
#include "GUIMapPreview.h"
#include <BinaryStream.h>
#include <FileManager.h>
#include <Toolkit.h>
#include "Application.h"
#include "OnlineServices.h"
#include "PlatformClient.h"
#include "QuickMatch.h"
#include "LoadSaveDialog.h"
#include "GameGUIDialog.h"
#include "FertilityCalculator.h"
#include "EditorDialogs.h"
#include "EditorLoadScreen.h"
#include "EditorGenerateScreen.h"
#include "GameLoadScreen.h"
#include "MapEditorScreen.h"
#include "MapGenerator.h"
#include <cmath>
#include <queue>
#include "Utilities.h"
#include "FertilityField.h"
#include <limits>
#include "GlobalContainer.h"
#include "CampaignEditor.h"
#include "ReplayWriter.h"
#include "sim/snapshot/SnapshotChecksum.h"
#include "online/ReplayAppearance.h"
#include "online/SkinDownloads.h"
#include "online/OnlineStorage.h"
#include "online/InstanceConfig.h"
#include "ReplayReader.h"
#include "Order.h"
#include "native.h"
#include "code.h"
#include <SDL3_net/SDL_net.h>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include "sim/EntityRefOf.h"

namespace
{
void require(bool value, const char* message) { GLOB2_REQUIRE(value, message); }
GAGCore::CooperativeSlice fixedSlice()
{
	return GAGCore::CooperativeSlice([] { return GAGCore::CooperativeSlice::Time{}; },
									 std::chrono::milliseconds(4), 8);
}
}

TEST_SUITE("EngineSession")
{
	TEST_CASE("timing aggregation never holds the scheduler mutex")
	{
		if constexpr (!GAGCore::ThreadSupport::available)
			return;
		ComputeExecutor executor;
		executor.configure(2);
		std::atomic<bool> entered{false};
		ComputeExecutor::Group group{1,
									 {+[](void *state, std::size_t)
									  { static_cast<std::atomic<bool> *>(state)->store(true); },
									  &entered}};
		// Deliberately stop the worker at timing publication. Scheduler queries must
		// still finish while that independent shard is locked.
		std::unique_lock hold(executor.performanceShards[1].mutex);
		auto ticket = executor.submit(std::span(&group, 1), 1, {ComputeProducer::AI, 0, 1});
		// Hang guards only: the worker enters at once, and a query that blocked on
		// the held shard would never return before hold.unlock() below.
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
		while (!entered.load() && std::chrono::steady_clock::now() < deadline)
			std::this_thread::yield();
		CHECK_MESSAGE(entered.load(), "the worker never entered its group");
		auto query = std::async(std::launch::async,
								[&]
								{
									const auto until = std::chrono::steady_clock::now() +
													   std::chrono::milliseconds(100);
									bool incomplete = true;
									do
									{
										incomplete = incomplete && !executor.finished(ticket);
										std::this_thread::yield();
									} while (std::chrono::steady_clock::now() < until);
									return incomplete;
								});
		const bool ready = query.wait_for(std::chrono::seconds(30)) == std::future_status::ready;
		CHECK_MESSAGE(ready, "scheduler query blocked on the locked timing shard");
		hold.unlock();
		const bool incomplete = query.get();
		CHECK(incomplete);
		executor.join(ticket, {JoinReason::TickDeadline, 1});
		auto result = std::make_unique<PerformanceTelemetry::Collector>();
		executor.absorbPerformance(*result);
		CHECK(result->window[unsigned(PerformanceTelemetry::Id::ComputeAI)].calls == 1);
	}

	TEST_CASE("telemetry mailbox samples share their returned tick watermark")
	{
		glob2test::HeadlessGlobals globals;
		Engine engine;
		auto runner = std::make_unique<SimulationRunner>(engine);
		auto captured = std::make_unique<PerformanceTelemetry::Collector>();
		std::atomic<bool> done{false};
		auto publisher = std::async(std::launch::async,
									[&]
									{
										for (Uint32 tick = 1; tick <= 200; ++tick)
										{
											std::lock_guard lock(runner->telemetryMutex);
											runner->telemetryMailbox.record(
												PerformanceTelemetry::Id::OwnerAdvance, 1);
											runner->completedTelemetryTick = tick;
										}
										done = true;
									});
		do
		{
			const auto tick = runner->absorbTelemetry(*captured);
			CHECK(captured->window[unsigned(PerformanceTelemetry::Id::OwnerAdvance)].calls == tick);
		} while (!done.load());
		publisher.get();
		CHECK(runner->absorbTelemetry(*captured) == 200);
		CHECK(captured->window[unsigned(PerformanceTelemetry::Id::OwnerAdvance)].calls == 200);
	}
	TEST_CASE("results finalize non-AI telemetry with optional diagnostics off [display]")
	{
		glob2test::ScopedEnvironment serial("GLOB2_SIM_THREAD", "0");
		glob2test::HeadlessGlobals globals(
			{.display = true, .loadStrings = true, .width = 800, .height = 600});
		REQUIRE(NET_Init());
		struct Network
		{
			~Network() { NET_Quit(); }
		} network;
		globalContainer->automaticEndingGame = false;
		globalContainer->settings.autosaveGames = false;
		globalContainer->computeThreads = 2;
		auto engine = std::make_unique<Engine>();
		REQUIRE(engine->initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR);
		GAGGUI::ScreenStack stack(*globalContainer->gfx);
		auto screen = std::make_unique<GameSessionScreen>(stack, std::move(engine));
		auto *session = screen.get();
		stack.push(std::move(screen));
		stack.frame(SDL_GetTicks(), {});
		auto *running = session->runningEngine();
		REQUIRE(running);
		auto &executor = running->gui.game.map.computeExecutor();
		REQUIRE(executor.telemetryMode() == ComputeTelemetryMode::Off);
		if (executor.threadCount() < 2)
			return;
		struct Deferred
		{
			ComputeExecutor &executor;
			std::promise<ComputeExecutor::CompletionTicket> ready;
			static void run(void *ptr, std::size_t)
			{
				auto &self = *static_cast<Deferred *>(ptr);
				self.ready.set_value(self.executor.defer());
			}
		} deferred{executor};
		ComputeExecutor::Group group{1, {Deferred::run, &deferred}};
		executor.submit(std::span(&group, 1), 100000, {ComputeProducer::Hiring, 0, 100000});
		auto ticket = deferred.ready.get_future().get();
		auto &perf = PerformanceTelemetry::collector();
		executor.absorbPerformance(perf);
		const auto prior = perf.cumulativeMetric(PerformanceTelemetry::Id::QueueHiring).calls +
						   perf.window[unsigned(PerformanceTelemetry::Id::QueueHiring)].calls;
		const auto checksum = running->gui.game.checkSum();
		auto complete = std::async(std::launch::async,
								   [ticket]
								   {
									   std::this_thread::sleep_for(std::chrono::milliseconds(20));
									   return ticket->complete();
								   });
		running->gui.isRunning = false;
		stack.frame(SDL_GetTicks() + 40, {});
		CHECK(complete.get());
		CHECK(executor.liveBatches() == 0);
		CHECK(perf.cumulativeMetric(PerformanceTelemetry::Id::QueueHiring).calls >= prior + 1);
		CHECK(running->gui.game.checkSum() == checksum);
	}
	TEST_CASE("runner telemetry marks only suspension state transitions")
	{
		glob2test::HeadlessGlobals globals;
		Engine engine;
		auto runner = std::make_unique<SimulationRunner>(engine);
		auto &flags = PerformanceTelemetry::collector().windowFlags;
		const auto saved = flags;
		flags = 0;
		runner->resume();
		CHECK(flags == 0);
		runner->suspend();
		CHECK((flags & PerformanceTelemetry::Suspended) != 0);
		flags = 0;
		runner->suspend();
		CHECK(flags == 0);
		runner->resume();
		CHECK((flags & PerformanceTelemetry::Resumed) != 0);
		flags = 0;
		runner->resume();
		CHECK(flags == 0);
		flags = saved;
	}
	TEST_CASE(
		"game screen inspection stops before results replace the released gameplay scene [display]")
	{
		glob2test::ScopedEnvironment serial("GLOB2_SIM_THREAD", "0");
		glob2test::HeadlessGlobals globals(
			{.display = true, .loadStrings = true, .width = 800, .height = 600});
		REQUIRE(NET_Init());
		struct NetworkScope
		{
			~NetworkScope() { NET_Quit(); }
		} network;
		globalContainer->automaticEndingGame = false;
		globalContainer->settings.autosaveGames = false;
		auto engine = std::make_unique<Engine>();
		REQUIRE(engine->initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR);
		GAGGUI::ScreenStack stack(*globalContainer->gfx);
		auto screen = std::make_unique<GameSessionScreen>(stack, std::move(engine));
		auto *session = screen.get();
		CHECK(session->inspectionHosts().empty());
		stack.push(std::move(screen));
		stack.frame(SDL_GetTicks(), {});
		REQUIRE(session->runningEngine());
		session->runningEngine()->gui.isRunning = false;
		stack.frame(SDL_GetTicks() + 40, {});
		// The parent is retained under the results screen, but its HUD's scene
		// was released by finishSessionForHost. MCP completion must not read it.
		CHECK(session->inspectionHosts().empty());
	}
	TEST_CASE("buffered input receipts wait for GUI dispatch and cancel exact ranges [display]")
	{
		glob2test::ScopedEnvironment serial("GLOB2_SIM_THREAD", "0");
		glob2test::HeadlessGlobals globals(
			{.display = true, .loadStrings = true, .width = 800, .height = 600});
		REQUIRE(NET_Init());
		struct NetworkScope
		{
			~NetworkScope() { NET_Quit(); }
		} network;
		globalContainer->automaticEndingGame = false;
		globalContainer->settings.gameSpeed = Settings::GAME_SPEED_MAXIMUM;
		Engine engine;
		REQUIRE(engine.initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR);
		engine.beginSession(1000);
		// An online/fast-forward producer can consume GUI input several ticks later.
		engine.session->adjustableGameSpeed = true;
		engine.session->nextGuiStep = 3;
		SDL_Event motion{};
		motion.type = SDL_EVENT_MOUSE_MOTION;
		motion.motion.x = 123;
		motion.motion.y = 234;
		auto receipt = std::make_shared<GAGCore::InputDispatchReceipt>();
		engine.trackInputDispatch(receipt, 0, 1);
		REQUIRE(engine.stepSession(1000, {motion}));
		CHECK_FALSE(receipt->consumed.has_value());
		REQUIRE(engine.stepSession(1040, {}));
		CHECK_FALSE(receipt->consumed.has_value());
		REQUIRE(engine.stepSession(1080, {}));
		REQUIRE(receipt->consumed.has_value());
		CHECK(*receipt->consumed == 1);
		CHECK(engine.gui.lastMouseX == 123);
		CHECK(engine.gui.lastMouseY == 234);

		engine.session->nextGuiStep = 3;
		bool cancel = false;
		auto cancelled = std::make_shared<GAGCore::InputDispatchReceipt>();
		cancelled->cancelled = [&] { return cancel; };
		std::string remotePayload = "remote é";
		SDL_Event remoteText{};
		remoteText.type = SDL_EVENT_TEXT_INPUT;
		remoteText.text.text = remotePayload.c_str();
		engine.trackInputDispatch(cancelled, 0, 1);
		REQUIRE(engine.stepSession(1120, {remoteText}));
		CHECK_FALSE(cancelled->consumed.has_value());
		remotePayload.assign("replaced source buffer");
		REQUIRE(engine.sessionInput.events().size() == 1);
		CHECK(std::string(engine.sessionInput.events()[0].text.text) == "remote é");
		cancel = true;
		std::string humanPayload = "human 世界";
		SDL_Event humanText{};
		humanText.type = SDL_EVENT_TEXT_INPUT;
		humanText.text.text = humanPayload.c_str();
		REQUIRE(engine.stepSession(1160, {humanText}));
		REQUIRE(cancelled->consumed.has_value());
		CHECK(*cancelled->consumed == 0);
		REQUIRE(engine.sessionInput.events().size() == 1);
		CHECK(std::string(engine.sessionInput.events()[0].text.text) == humanPayload);
		humanPayload.assign("changed human source");
		CHECK(std::string(engine.sessionInput.events()[0].text.text) == "human 世界");
		REQUIRE(engine.stepSession(1200, {}));
		CHECK(engine.sessionInput.events().empty());
		engine.gui.isRunning = false;
		engine.finishSession();
	}

	TEST_CASE("automatic GUI sessions poll asset finalizers on the presentation thread [display]")
    {
        for (const char* mode : {"0", "1"})
        {
            CAPTURE(mode);
            glob2test::ScopedEnvironment threading("GLOB2_SIM_THREAD", mode);
            glob2test::HeadlessGlobals globals({.display = true, .loadStrings = true});
            REQUIRE(NET_Init());
            struct NetworkScope { ~NetworkScope() { NET_Quit(); } } network;
            globals->runNoX = false;
            globals->automaticEndingGame = true;
            globals->automaticGameGlobalEndConditions = true;
            globals->automaticEndingSteps = 8;
            globals->settings.gameSpeed = 10;
            globals->settings.autosaveGames = false;
            Engine engine;
            REQUIRE(engine.initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR);
            auto& loader = GAGCore::Toolkit::assets();
            auto handle = loader.request<unsigned>("automatic-gui-finalizer", {},
                [] { return std::make_shared<const unsigned>(9); });
            REQUIRE(loader.wait(handle));
            auto lifetime = std::make_shared<int>(0);
            const auto owner = std::this_thread::get_id();
            bool published = false;
            loader.onReady<unsigned>(handle, lifetime, [&](std::shared_ptr<const unsigned> value) {
                CHECK(std::this_thread::get_id() == owner);
                REQUIRE(value);
                CHECK(*value == 9);
                published = true;
            });
            CHECK_FALSE(published);
            bool restart = false;
            engine.runOneGameSession(restart);
            CHECK_FALSE(restart);
            CHECK(published);
            CHECK(engine.gui.game.stepCounter == 8);
        }
    }

    TEST_CASE("eliminated prestige leaders cannot make every survivor lose")
    {
        glob2test::HeadlessGlobals globals;
        for (bool timer : {false, true})
        for (int eliminated = 0; eliminated < 3; ++eliminated)
        {
            Engine engine;
            auto& game = engine.gui.game;
            game.map.setSize(5, 5, GRASS);
            game.map.setGame(&game);
            for (int t = 0; t < 3; ++t)
            {
                game.addTeam();
                game.teams[t]->allies = game.teams[t]->me;
            }
            CAPTURE(timer); CAPTURE(eliminated);
            const int winner = (eliminated + 1) % 3;
            const int loser = (eliminated + 2) % 3;
            game.teams[eliminated]->isAlive = false;
            game.teams[eliminated]->prestige = 100;
            game.teams[winner]->prestige = -2;
            game.teams[loser]->prestige = -5;
            game.prestigeToReach = 50;
            game.stepCounter = 100;
            if (timer)
            {
                WinningCondition::setPrestigeWinCondition(game.gameHeader.getWinningConditions(), false);
                WinningCondition::setSuddenDeathWinCondition(game.gameHeader.getWinningConditions(), 100);
            }
            game.prestigeSyncStep();
            game.wonSyncStep();
            CHECK(game.teams[eliminated]->hasLost);
            CHECK(game.teams[winner]->hasWon);
            CHECK_FALSE(game.teams[winner]->hasLost);
            CHECK(game.teams[loser]->hasLost);
            CHECK(std::string(outcomeReasonKey(game, winner)) == (timer ? "[outcome reason timer]" : "[outcome reason prestige]"));
            CHECK(std::string(outcomeReasonKey(game, loser)) == (timer ? "[outcome reason timer]" : "[outcome reason prestige]"));
            CHECK(std::string(outcomeReasonKey(game, eliminated)) == "[outcome reason eliminated]");
            CHECK(game.isGameEnded);
        }
    }
    TEST_CASE("disabled prestige victory cannot end automatic matches")
    {
        glob2test::HeadlessGlobals globals;
        Engine engine;
        auto& game = engine.gui.game;
        game.map.setSize(5, 5, GRASS);
        game.map.setGame(&game);
        game.addTeam();
        game.addTeam();
        engine.gui.localTeamNo = 0;
        for (int t = 0; t < 2; ++t)
            game.teams[t]->allies = game.teams[t]->me;
        game.prestigeToReach = 100;
        game.teams[0]->prestige = 100;
        WinningCondition::setPrestigeWinCondition(game.gameHeader.getWinningConditions(), false);
        globalContainer->automaticEndingGame = true;
        globalContainer->automaticGameGlobalEndConditions = true;
        game.prestigeSyncStep();
        game.wonSyncStep();
        CHECK(game.totalPrestige == 100);
        CHECK_FALSE(game.totalPrestigeReached);
        CHECK_FALSE(game.isGameEnded);
        CHECK_FALSE(game.teams[0]->hasWon);
        CHECK_FALSE(game.teams[1]->hasLost);
        engine.gui.isRunning = true;
        engine.pollAutomaticEndingConditions(1000);
        CHECK(engine.gui.isRunning);

        WinningCondition::setPrestigeWinCondition(game.gameHeader.getWinningConditions(), true);
        game.prestigeSyncStep();
        game.wonSyncStep();
        CHECK(game.totalPrestigeReached);
        CHECK(game.isGameEnded);
        CHECK(game.teams[0]->hasWon);
        CHECK(game.teams[1]->hasLost);
        engine.pollAutomaticEndingConditions(1001);
        CHECK_FALSE(engine.gui.isRunning);
    }

    TEST_CASE("paused restore delivers pending AI orders before an unpause can advance")
    {
        glob2test::HeadlessGlobals globals;
        glob2test::HeadlessGame source({.teams=2,.loadDefaultRace=true,.header=true});
        source.addBuilding("swarm",4,4,0,1);
        source.addUnit(WORKER,12,12,1);
        auto& original=source.game;
        original.setWaitingOnMask(0);
        original.gameHeader.setAIOrderDelay(0);
        original.gameHeader.setAIConfig(1,Script::config(
            "function step(c){return {type:'workers',building:c.game.buildings({team:c.myTeam})[0],workers:3};}"));
        original.players[1]->makeItAI(AI::JAVASCRIPT);
        constexpr std::array<unsigned,1> actors{1};
        const auto initial=original.observeCompletedWorld();
        original.admitAIOrders(actors,false,{},initial);
        REQUIRE(original.deliverAIOrders(actors,false)[0].second->getOrderType()==ORDER_NULL);
        original.advanceLiveSimulation(0);
        REQUIRE(original.stepCounter==1);
        auto* memory=new GAGCore::MemoryStreamBackend;
        GAGCore::BinaryOutputStream output(memory);
        original.save(&output,false,"pending AI before paused restore"); output.flush();
        const auto saved=memory->takeContents();

        Engine engine;
        GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(saved.data(),saved.size()));
        input.seekFromStart(0); REQUIRE(engine.gui.game.load(&input));
        auto& game=engine.gui.game;
        engine.gui.localPlayer=0; engine.gui.localTeamNo=0;
        engine.net=std::make_unique<NetEngine>(2,0);
        engine.gui.gamePaused=true;
        engine.establishObservation(false);
        engine.net->pushOrder(std::make_shared<PauseGameOrder>(false),0,false);
        engine.net->pushOrder(std::make_shared<NullOrder>(),1,true);
        engine.gatherAndAdvanceOrders(false);
        engine.executeOrdersAndStep(true);
        CHECK_FALSE(engine.gui.gamePaused);
        REQUIRE(game.stepCounter==1);
        // The resumed owner admits work using the retained observation, then
        // delivers the original due output before its next advancement.
        engine.establishObservation(false);
        engine.net->pushOrder(std::make_shared<NullOrder>(),0,false);
        engine.gatherAndAdvanceOrders(false);
        REQUIRE(engine.net->retrieveOrder(1));
        CHECK(engine.net->retrieveOrder(1)->getOrderType()==ORDER_MODIFY_BUILDING);
        engine.executeOrdersAndStep(true);
        CHECK(game.stepCounter==2);
    }

    TEST_CASE("observation players preserve seat order and spectator readiness")
    {
        glob2test::HeadlessGlobals globals;
        Engine engine;
        auto& game = engine.gui.game;
        game.map.setSize(5, 5, GRASS);
        game.map.setGame(&game);
        game.addTeam();
        game.teams[0]->race.loadDefault();
        game.gameHeader.setNumberOfPlayers(3);
        for (int i=0; i<3; ++i)
            game.players[i] = new Player(i, "observation", game.teams[0], BasePlayer::P_AI);
        engine.gui.localPlayer = 0;
        engine.net = std::make_unique<NetEngine>(3, 0);
        const bool spectating = globalContainer->liveSpectating;
        struct Restore { bool value; ~Restore() { globalContainer->liveSpectating=value; } } restore{spectating};
        globalContainer->liveSpectating = false;
        CHECK(engine.observationPlayers(false) == std::vector<unsigned>{0,1,2});
        engine.net->pushOrder(std::make_shared<NullOrder>(), 1, true);
        CHECK(engine.observationPlayers(true) == std::vector<unsigned>{0,2});
        globalContainer->liveSpectating = true;
        CHECK(engine.observationPlayers(false) == std::vector<unsigned>{2});
        CHECK(engine.observationPlayers(true) == std::vector<unsigned>{0,2});
        engine.net->pushOrder(std::make_shared<NullOrder>(), 2, true);
        CHECK(engine.observationPlayers(false).empty());
        CHECK(engine.observationPlayers(true) == std::vector<unsigned>{0});
    }

    TEST_CASE("paced sessions publish completed worlds before waiting and AI reuses them [display]")
    {
        glob2test::ScopedEnvironment desktop("GLOB2_MOBILE_UI","0");
        glob2test::HeadlessGlobals globals({.display=true,.loadStrings=true,.width=800,.height=600});
        REQUIRE(NET_Init());
        struct NetworkScope { ~NetworkScope(){NET_Quit();} } network;
        globalContainer->automaticEndingGame=false;
        globalContainer->settings.autosaveGames=false;
        globalContainer->computeThreads=1;
        Engine engine;
        REQUIRE(engine.initCampaign("maps/balanced.map")==Engine::EE_NO_ERROR);
        globalContainer->settings.gameSpeed=Settings::GAME_SPEED_NORMAL;
        engine.beginSession(1000);
        REQUIRE(engine.stepSession(1000,{}));
        // Complete the startup publication before the next boundary.
        while(engine.gui.game.map.computeExecutor().pumpPresentation()) {}
        engine.drawSession();
        REQUIRE(engine.stepSession(1040,{}));
        REQUIRE(engine.retainedPresentation);
        const auto published=engine.retainedPresentation->world;
        CHECK(published.tick==engine.gui.game.stepCounter);
        CHECK(engine.retainedPresentation->request.tickTime==engine.gui.lastTickTime);
        const auto captures=engine.gui.game.snapshots().metrics.captures;
        engine.gatherAndAdvanceOrders(true);
        CHECK(engine.gui.game.snapshots().metrics.captures==captures);
        const auto reused=engine.gui.game.captureReadBoundary({.presentation=true});
        CHECK(reused.entities==published.entities);
        CHECK(reused.resources==published.resources);
        CHECK(engine.gui.game.snapshots().metrics.captures==captures);
        engine.gui.isRunning=false;
        CHECK_FALSE(engine.finishSession());
    }

    TEST_CASE("new client requests replace completed pending frames without recapture")
    {
        glob2test::HeadlessGlobals globals;
        Engine engine;
        auto& game=engine.gui.game;
        game.map.setSize(4,4,GRASS);
        game.map.setGame(&game);
        game.addTeam();
        game.teams[0]->race.loadDefault();
        auto& executor=game.map.computeExecutor();
        executor.configure(1);
        auto runner = std::make_unique<SimulationRunner>(engine);
        SceneRequest request;
        request.view.displayW=128; request.view.displayH=128;
        runner->requestScene(request);
        const auto world=game.captureReadBoundary(SceneExtractor::captureOptions(request));
        const auto captures=game.snapshots().metrics.captures;
        REQUIRE(runner->admitPresentation());
        runner->publishPresentation(world,request);
        while(executor.pumpPresentation()) {}
        CHECK_FALSE(runner->admitPresentation()); // One preparation per client request.
        request.view.displayW=256;
        runner->requestScene(request);
        REQUIRE(runner->admitPresentation()); // The first completed frame is still pending.
        runner->publishPresentation(world,request);
        while(executor.pumpPresentation()) {}
        const auto* latest=runner->acquireScene();
        REQUIRE(latest);
        CHECK(latest->map.viewportWidth()==256);
        CHECK(latest->world.entities==world.entities);
        CHECK(game.snapshots().metrics.captures==captures);
        CHECK_FALSE(runner->admitPresentation());
    }

    TEST_CASE("camera refreshes cannot starve advancing presentation worlds")
    {
        for (bool native : {true,false})
        {
            INFO((native ? "native mailbox" : "serial producer"));
            glob2test::HeadlessGlobals globals;
            Engine engine;
            struct RestoreHeadless { ~RestoreHeadless() { globalContainer->runNoX=true; } } restore;
            globalContainer->runNoX=false;
            auto& game=engine.gui.game;
            game.map.setSize(4,4,GRASS);
            game.map.setGame(&game);
            game.addTeam();
            game.teams[0]->race.loadDefault();
            auto& executor=game.map.computeExecutor();
            executor.configure(1);
            if (native) engine.runner=std::make_unique<SimulationRunner>(engine);
            const auto camera=[&](int x) {
                engine.gui.clientRequests.publishViewport(x,0,4,4);
                if (engine.runner) engine.runner->requestScene(engine.gui.sceneRequest(false));
            };
            const auto finish=[&] {
                while(executor.pumpPresentation()) {}
                if (engine.runner) REQUIRE(engine.runner->acquireScene());
                else REQUIRE(engine.serialPresentation->acquire());
            };
            const auto completedGraphical=[](const SimulationSnapshot::Handle& world) {
                CHECK_NOTHROW(world.simulationView());
                REQUIRE(world.entities);
                REQUIRE(world.resourceFields);
                REQUIRE(world.statisticsInputs);
                REQUIRE(world.session);
                REQUIRE(world.effects);
                REQUIRE(world.statistics);
            };
            engine.gui.recordTick(1000,33);
            camera(0);
            const auto initial=engine.establishObservation(false);
            completedGraphical(initial);
            const auto initialMaterializations=game.snapshots().metrics.coreMaterializations;
            CHECK(initialMaterializations==1);
            CHECK_FALSE(engine.retainedPresentation);
            const auto firstFrame=engine.establishObservation(true);
            CHECK(firstFrame.entities==initial.entities);
            CHECK(firstFrame.supportsPresentation());
            CHECK(game.snapshots().metrics.coreMaterializations==initialMaterializations);
            finish();

            // A completed camera refresh consumes the client request before the
            // next tick. That same request must still admit the newer world.
            camera(1);
            engine.refreshRetainedPresentation();
            finish();
            ++game.stepCounter;
            engine.gui.recordTick(1033,33);
            engine.establishObservation(true);
            REQUIRE(engine.retainedPresentation->world.tick==game.stepCounter);
            CHECK(engine.retainedPresentation->request.tickTime==1033);
            finish();

            // This camera preparation spans a tick, so its world is now stale.
            // Further input must leave capacity for a fresh boundary instead of
            // repeatedly submitting the old world during pacing waits.
            camera(2);
            engine.refreshRetainedPresentation();
            ++game.stepCounter;
            engine.gui.recordTick(1066,33);
            const auto busy=engine.establishObservation(true);
            completedGraphical(busy);
            const auto busyMaterializations=game.snapshots().metrics.coreMaterializations;
            CHECK(busyMaterializations==initialMaterializations+2);
            CHECK(engine.retainedPresentation->world.tick==game.stepCounter-1);
            finish();
            camera(3);
            const auto retained=engine.retainedPresentation;
            engine.refreshRetainedPresentation();
            CHECK(engine.retainedPresentation==retained);
            const auto admitted=engine.establishObservation(true);
            CHECK(admitted.entities==busy.entities);
            CHECK(admitted.supportsPresentation());
            CHECK(admitted.effects==busy.effects);
            CHECK(admitted.statistics==busy.statistics);
            CHECK(game.snapshots().metrics.coreMaterializations==busyMaterializations);
            REQUIRE(engine.retainedPresentation->world.tick==game.stepCounter);
            CHECK(engine.retainedPresentation->request.tickTime==1066);
            finish();

            // Camera-only refreshes remain available while game time is stopped.
            engine.gui.gamePaused=true;
            const auto captures=game.snapshots().metrics.captures;
            camera(4);
            engine.refreshRetainedPresentation();
            CHECK(engine.retainedPresentation->request.view.viewportX==4);
            CHECK(engine.retainedPresentation->request.tickTime==1066);
            CHECK(engine.retainedPresentation->world.entities==admitted.entities);
            CHECK(engine.retainedPresentation->world.effects==admitted.effects);
            CHECK(game.snapshots().metrics.coreMaterializations==busyMaterializations);
            CHECK(game.snapshots().metrics.captures==captures);
            finish();
        }
    }

    TEST_CASE("paused selection history and debug requests reuse the complete graphical observation")
    {
        glob2test::HeadlessGlobals globals;
        Engine engine;
        struct RestoreHeadless { ~RestoreHeadless() { globalContainer->runNoX=true; } } restore;
        globalContainer->runNoX=false;
        auto& game=engine.gui.game;
        game.map.setSize(5,5,GRASS);
        game.map.setGame(&game);
        game.addTeam();
        game.teams[0]->race.loadDefault();
        const auto type=game.buildingsTypes.getTypeNum("inn",0,false);
        REQUIRE(type>=0);
        auto* building=game.addBuilding(4,4,type,0); REQUIRE(building);
        game.map.setBuilding(4,4,building->type->width,building->type->height,building->gid);
        building->verbose=1;
        auto& executor=game.map.computeExecutor();
        executor.configure(1);
        engine.runner=std::make_unique<SimulationRunner>(engine);
        SceneRequest request;
        request.includePanels=false;
        request.view.displayW=128; request.view.displayH=128;
        engine.runner->requestScene(request);
        const auto world=engine.establishObservation(true);
        while(executor.pumpPresentation()) {}
        REQUIRE(engine.runner->acquireScene());
        const auto materializations=game.snapshots().metrics.coreMaterializations;
        REQUIRE(materializations==1);

        engine.gui.gamePaused=true;
        request.selectedBuilding=refOf(building);
        request.includePanels=true;
        request.includeHistory=true;
        request.includeTelemetry=true;
        request.includeScriptAreas=true;
        request.view.debugLayers=1;
        engine.runner->requestScene(request);
        CHECK_NOTHROW(engine.refreshRetainedPresentation());
        while(executor.pumpPresentation()) {}
        const auto* frame=engine.runner->acquireScene(); REQUIRE(frame);
        REQUIRE(engine.retainedPresentation);
        const auto& retained=engine.retainedPresentation->world;
        CHECK(engine.retainedPresentation->request.selectedBuilding==refOf(building));
        CHECK(retained.tick==world.tick);
        CHECK(retained.observationRevision==world.observationRevision);
        CHECK(retained.entities==world.entities);
        CHECK(retained.effects==world.effects);
        CHECK(retained.history==world.history);
        CHECK(retained.entityDiagnostics==world.entityDiagnostics);
        REQUIRE(retained.history); REQUIRE(retained.telemetry);
        REQUIRE(retained.entityDiagnostics); REQUIRE(retained.annotations);
        CHECK(frame->world.entities==world.entities);
        CHECK(game.snapshots().metrics.coreMaterializations==materializations);
    }

    TEST_CASE("menu colony rendering consumes its shared boundary without recapture [display]")
    {
        glob2test::HeadlessGlobals globals({.display=true, .width=800, .height=600});
        MenuColony colony;
        REQUIRE(colony.load());
        const auto initialTick = colony.tick();
        const auto captures = colony.game->snapshots().metrics.captures;
        const auto readyBy = SDL_GetTicks() + 5000;
        do {
            colony.draw(800, 600);
            SDL_Delay(1);
        } while (!colony.view->scene && SDL_GetTicks() < readyBy);
        REQUIRE(colony.view->scene);
        CHECK(colony.view->scene->tick == initialTick);
        CHECK(colony.game->snapshots().metrics.captures == captures);
        colony.update(1000);
        colony.update(1040);
        CHECK(colony.tick() == initialTick + 1);
        const auto afterStep = colony.game->snapshots().metrics.captures;
        // The step captured its finished tick at once (units then move on from it
        // between ticks); drawing shows that tick without capturing again.
        const auto steppedBy = SDL_GetTicks() + 5000;
        do {
            colony.draw(800, 600);
            SDL_Delay(1);
        } while (colony.view->scene->tick != initialTick + 1 && SDL_GetTicks() < steppedBy);
        CHECK(colony.game->snapshots().metrics.captures == afterStep);
        CHECK(colony.view->scene->tick == initialTick + 1);
        CHECK(colony.view->scene->tickTime != 0);
        colony.pause();
		// FrontendTheme frees this serial colony during a foreground match, but the
		// results screen paints it while the finished engine is still alive.
		// Budget both executors, all four possible foreground banks, collectors,
		// and a fixed allowance for the chart caches and GPU timing ring.
		auto foreground = std::make_unique<ComputeExecutor>();
		const auto mainMaximum = foreground->performanceStorageBytes() +
								 (ComputeExecutor::PerformanceShards - 1) *
									 sizeof(ComputeExecutor::PerformanceShard::Metrics);
		const auto decorative = colony.game->map.computeExecutor().performanceStorageBytes();
		CHECK(decorative ==
			  foreground->performanceStorageBytes());
		constexpr std::size_t presentationReserve = 384 * 1024;
		// Only the owner retains cumulative scope and actor histograms. History
		// accounts for its heap separately against the selected device tier.
		const auto nonHistory = 4 * sizeof(PerformanceTelemetry::Collector) +
								sizeof(PerformanceTelemetry::Collector::Totals) + mainMaximum +
								decorative + presentationReserve;
		CHECK(nonHistory <= 4608 * 1024);
		colony.draw(800, 600);
        CHECK(colony.game->snapshots().metrics.captures == afterStep);
    }

    TEST_CASE("native presentation fallback yields between expensive chunks")
    {
        glob2test::HeadlessGlobals globals;
        Engine engine;
        auto& executor = engine.gui.game.map.computeExecutor();
        executor.configure(1);
        auto runner = std::make_unique<SimulationRunner>(engine);
        unsigned completed = 0;
        auto work = executor.submitPresentation(100, [&](size_t) {
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            ++completed;
        });
        CHECK(runner->acquireScene() == nullptr);
        CHECK(completed == 1);
        CHECK_FALSE(work->finished());
        runner->stop();
        CHECK(work->status() == ComputeExecutor::Presentation::Status::Canceled);
    }

    TEST_CASE("a retained version-152 stock replay is rejected [save-format]")
    {
    glob2test::HeadlessGlobals globals({.loadStrings=true});
    REQUIRE(NET_Init());
    struct NetworkScope {~NetworkScope(){NET_Quit();}} network;
    const auto path=glob2test::inflated("unit-catalog/legacy152-stock.replay.gz");
    Engine engine;
    CHECK_FALSE(engine.loadReplayTask(path.string()).run());
}

    TEST_CASE("external replay retains recorded simulation checksums [benchmark][artifacts]")
    {
        // An opt-in measurement: GLOB2_REFERENCE_REPLAY names the replay to
        // verify. Without one there is nothing to measure.
        const char* path=SDL_getenv_unsafe("GLOB2_REFERENCE_REPLAY");
        if(!path || !*path) {
            MESSAGE("GLOB2_REFERENCE_REPLAY is unset; no external replay was verified");
            return;
        }
        glob2test::HeadlessGlobals globals({.loadStrings=true});
        REQUIRE(NET_Init());
        struct NetworkScope {~NetworkScope(){NET_Quit();}} network;
        globals->automaticEndingGame=false;
        Engine engine;REQUIRE(engine.loadReplayTask(path).run());
        auto& reader=*globals->replayReader;
        const auto ticks=reader.getNumStepsTotal();REQUIRE(ticks>0);
        const auto initialTick=engine.gui.game.stepCounter;
        engine.beginSession(0);
        std::ofstream trace(glob2test::artifactDir()/"external-replay.checksums.txt");
        for(unsigned tick=0;tick<ticks;++tick) {
            const auto checksum=SDL_getenv_unsafe("GLOB2_REFERENCE_HEAVY")
                ? engine.gui.game.checkSum(nullptr,nullptr,nullptr,true)
                : SimulationChecksum::snapshotChecksum(engine.gui.game.observation(),engine.routineMapChecksums());
            trace<<engine.gui.game.stepCounter<<' '<<checksum<<'\n';
            REQUIRE(engine.stepSession(tick*40,{}));
            REQUIRE(reader.isValid());
            CHECK(engine.gui.game.stepCounter==initialTick+tick+1);
        }
        // The terminator is read on the next boundary and carries the final hash.
        REQUIRE(engine.stepSession(Uint64(ticks)*40,{}));
        REQUIRE(reader.isFinished());
        REQUIRE(reader.isValid());
        CHECK_NOTHROW(reader.finishChecksumValidation());
        engine.gui.isRunning=false;engine.finishSession();
    }
    TEST_CASE("render ceilings preserve per tick simulation checksums [display][artifacts]")
    {
        glob2test::ScopedEnvironment serial("GLOB2_SIM_THREAD", "0");
        glob2test::ScopedEnvironment desktop("GLOB2_MOBILE_UI", "0");
        glob2test::HeadlessGlobals globals(glob2test::GlobalsOptions{.display=true,.loadStrings=true,.width=800,.height=600});
        REQUIRE(NET_Init());
        struct NetworkScope { ~NetworkScope() { NET_Quit(); } } network;
        globalContainer->automaticEndingGame = false;
        std::vector<Uint32> baseline;
        for (int fps : {25, 60, 120, 0}) {
            INFO("render ceiling=" << fps);
            setSyncRandSeed(123);
            Engine engine;
            REQUIRE(engine.initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR);
            globalContainer->gfx->setTargetRenderFps(fps);
            engine.beginSession(1000);
            std::vector<Uint32> checksums;
            std::ofstream evidence(glob2test::artifactDir()/ ("fps-" + std::to_string(fps) + ".checksums"));
            for (unsigned tick = 0; tick < 128; ++tick) {
                REQUIRE(engine.stepSession(1000 + tick * 40, {}));
                const Uint32 checksum = engine.gui.game.checkSum();
                if (globalContainer->gfx->beginRenderFrame()) engine.drawSession();
                CHECK(engine.gui.game.checkSum() == checksum);
                checksums.push_back(checksum);
                evidence << engine.gui.game.stepCounter << " " << checksum << '\n';
            }
            if (baseline.empty()) baseline = checksums;
            else CHECK(checksums == baseline);
            engine.gui.isRunning = false;
            CHECK_FALSE(engine.finishSession());
        }
    }

    TEST_CASE("snapshot client frame latency with and without forced parking [benchmark][display][artifacts]")
    {
        glob2test::ScopedEnvironment desktop("GLOB2_MOBILE_UI","0");
        glob2test::HeadlessGlobals globals({.display=true,.loadStrings=true,.width=800,.height=600,.screenFlags=GAGCore::GraphicContext::PORTABLEGPU});
        REQUIRE(NET_Init());
        struct NetworkScope { ~NetworkScope(){NET_Quit();} } network;
        globalContainer->automaticEndingGame=false;
        globalContainer->settings.autosaveGames=false;
        globalContainer->settings.gameSpeed=Settings::GAME_SPEED_MAXIMUM;
        globalContainer->computeThreads=2;
        std::ofstream evidence(glob2test::artifactDir()/"client-frame-latency.csv");
        evidence << "forced_park,frames,ticks,elapsed_ms,frame_p50_us,frame_p95_us,scene_age_p95_ms,input_p50_us,input_p95_us\n";
        for(bool forced : {true,false})
        {
            setSyncRandSeed(123);
            Engine engine;
            REQUIRE(engine.initCampaign("maps/balanced.map")==Engine::EE_NO_ERROR);
            engine.beginSession(SDL_GetTicks());
            REQUIRE(engine.startSimulationThread(SDL_GetTicks()));
            std::vector<double> frames,ages,inputs;
            const auto start=SDL_GetTicks();
            while(SDL_GetTicks()-start<5000)
            {
                const auto frameStart=std::chrono::steady_clock::now();
                SDL_Event motion{}; motion.type=SDL_EVENT_MOUSE_MOTION;
                motion.motion.x=200+(frames.size()%100); motion.motion.y=250;
                const auto input=[&]{REQUIRE(engine.threadedClientFrame(SDL_GetTicks(),{motion}));};
                if(forced) engine.gui.parkForClient(input); else input();
                const auto inputEnd=std::chrono::steady_clock::now();
                engine.drawSession();
                if(engine.gui.drawnScene().tickTime)
                {
                    inputs.push_back(std::chrono::duration<double,std::micro>(inputEnd-frameStart).count());
                    frames.push_back(std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-frameStart).count());
                    ages.push_back(double(SDL_GetTicks()-engine.gui.drawnScene().tickTime));
                }
                SDL_Delay(1);
            }
            engine.stopSimulationThread();
            const auto elapsed=SDL_GetTicks()-start;
            REQUIRE(!frames.empty());
            std::sort(frames.begin(),frames.end()); std::sort(ages.begin(),ages.end()); std::sort(inputs.begin(),inputs.end());
            evidence << forced << ',' << frames.size() << ',' << engine.gui.game.stepCounter << ',' << elapsed << ','
                << frames[frames.size()/2] << ',' << frames[frames.size()*95/100] << ',' << ages[ages.size()*95/100]
                << ',' << inputs[inputs.size()/2] << ',' << inputs[inputs.size()*95/100] << '\n';
            engine.gui.isRunning=false;
            CHECK_FALSE(engine.finishSession());
        }
    }

    TEST_CASE("routine snapshot input needs no simulation boundary [display][artifacts][writes-preferences]")
    {
        glob2test::ScopedEnvironment desktop("GLOB2_MOBILE_UI","0");
        glob2test::HeadlessGlobals globals({.display=true,.loadStrings=true,.width=800,.height=600,.screenFlags=GAGCore::GraphicContext::PORTABLEGPU});
        REQUIRE(NET_Init());
        struct NetworkScope { ~NetworkScope(){NET_Quit();} } network;
        globalContainer->automaticEndingGame=false;
        globalContainer->settings.autosaveGames=false;
        Engine engine;
        REQUIRE(engine.initCampaign("maps/balanced.map")==Engine::EE_NO_ERROR);
        engine.beginSession(SDL_GetTicks());
        engine.gui.gamePaused=true;
        // beginSession already admitted the first observation's presentation.
        REQUIRE(engine.serialPresentation);
        REQUIRE(engine.startSimulationThread(SDL_GetTicks()));
        CHECK_FALSE(engine.serialPresentation);
        const auto boundary=engine.gui.simulationAccess;
        unsigned parked=0;
        engine.gui.simulationAccess=[&](const auto& work){++parked;boundary(work);};
        // Snapshot publication is asynchronous; retain the input exercise while
        // allowing instrumented builds to publish their first world.
        const auto readyBy=SDL_GetTicks()+10000;
        for(unsigned i=0;i<80 || (engine.gui.drawnScene().map.getW()==0 && SDL_GetTicks()<readyBy);++i)
        {
            SDL_Event motion{}; motion.type=SDL_EVENT_MOUSE_MOTION;
            motion.motion.x=200+i; motion.motion.y=250;
            REQUIRE(engine.threadedClientFrame(SDL_GetTicks(),{motion}));
            engine.drawSession();
            SDL_Delay(1);
        }
        REQUIRE(engine.gui.drawnScene().map.getW()>0);
        CHECK(parked==0);
        engine.gui.openChat();
        for(unsigned i=0;i<5;++i)
        {
            SDL_Event motion{}; motion.type=SDL_EVENT_MOUSE_MOTION;
            motion.motion.x=200+i; motion.motion.y=250;
            REQUIRE(engine.threadedClientFrame(SDL_GetTicks(),{motion}));
        }
        CHECK(parked==0); // Chat updates and pointer motion remain client-only.
        engine.gui.closeChat();
        engine.gui.cycleGameSpeed();
        CHECK(parked==1); // Explicit settings boundary, including nested setGameSpeed.
        engine.gui.isRunning=false;
        engine.stopSimulationThread();
        CHECK_FALSE(engine.finishSession());
    }

	TEST_CASE("momentum uses the SDL clock after session suspension [display][artifacts]")
	{
		glob2test::ScopedEnvironment desktopUI("GLOB2_MOBILE_UI", "0");
		glob2test::HeadlessGlobals globals(glob2test::GlobalsOptions{.display = true, .loadStrings = true, .width = 800, .height = 600, .screenFlags = GAGCore::GraphicContext::PORTABLEGPU});
		REQUIRE(NET_Init());
		struct NetworkScope { ~NetworkScope() { NET_Quit(); } } network;
		globalContainer->automaticEndingGame = false;
		for (bool threaded : {false, true})
		{
			INFO("threaded client path=" << threaded);
			Engine engine;
			REQUIRE(engine.initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR);
			// A resumed session's clock trails SDL wall time. Keep it at zero
			// while driving real timestamped touch events; no long sleep needed.
			engine.beginSession(0);
			engine.gui.gamePaused = true;
			if (threaded)
				REQUIRE(engine.startSimulationThread(0));
			auto frame = [&](const std::vector<SDL_Event> &events = {}) {
				REQUIRE(threaded ? engine.threadedClientFrame(0, events) : engine.stepSession(0, events));
			};
			// Input targets the displayed immutable world, including on the first
			// threaded frame. Wait for initial publication before sending gestures.
			const auto readyBy = SDL_GetTicks() + 5000;
			while (!engine.gui.drawnScene().world.entities && SDL_GetTicks() < readyBy)
			{
				frame();
				engine.drawSession(true);
				SDL_Delay(1);
			}
			REQUIRE(engine.gui.drawnScene().world.entities);
			auto finger = [&](Uint32 type, float x) {
				SDL_Event event{};
				event.type = type;
				event.tfinger.timestamp = SDL_GetTicksNS();
				event.tfinger.touchID = 7;
				event.tfinger.fingerID = 1;
				event.tfinger.x = x / 800;
				event.tfinger.y = 300.f / 600;
				frame({event});
			};
			for (int resume = 0; resume < 2; ++resume)
			{
				engine.suspendInput();
				engine.suspendSimulation();
				REQUIRE(!engine.gui.touch->scrollAnimating());
				engine.resumeSimulation(0);
				frame();
				finger(SDL_EVENT_FINGER_DOWN, 300);
				for (int move = 1; move <= 4; ++move)
				{
					SDL_Delay(16);
					finger(SDL_EVENT_FINGER_MOTION, 300 + 30 * move);
				}
				finger(SDL_EVENT_FINGER_UP, 420);
				const auto capture = [&](const char *phase) {
					glob2test::drawGUI(engine.gui,0);
					const std::string name = std::string("resume-") + (threaded ? "threaded-" : "serial-")
						+ std::to_string(resume) + "-" + phase + ".bmp";
					globalContainer->gfx->printScreen(name.c_str());
					globalContainer->gfx->nextFrame();
				};
				const double released = engine.gui.camera.originX;
				capture("released");
				SDL_Delay(20);
				frame();
				capture("coasting");
				const double coast = MapCamera::wrap(released - engine.gui.camera.originX,
					engine.gui.game.map.getW() * 32.0);
				std::cout << "Resume momentum: threaded=" << threaded << " cycle=" << resume
					<< " session_ms=0 SDL_ms=" << SDL_GetTicks() << " coast_pixels=" << coast << "\n";
				REQUIRE(coast > 1);
				REQUIRE(coast < engine.gui.game.map.getW() * 16.0);
			}
			// Teardown's GUI-only service has no session-time argument and must
			// park the producer even when there is no save left to finalize.
			const auto stoppedTick = engine.gui.game.stepCounter;
			REQUIRE_FALSE(engine.advancePendingSave({}));
			REQUIRE_FALSE(engine.simulationThreaded());
			REQUIRE(engine.gui.game.stepCounter == stoppedTick);
			engine.abortSession();
		}
	}
	TEST_CASE("serial sessions retain chat text across skipped GUI frames")
	{
		glob2test::ScopedEnvironment serialSession("GLOB2_SIM_THREAD", "0");
		glob2test::ScopedEnvironment desktopUI("GLOB2_MOBILE_UI", "0");
		glob2test::HeadlessGlobals globals(glob2test::GlobalsOptions{.display = true, .loadStrings = true, .width = 800, .height = 600});
		glob2test::ScopedAgeBand chatAge; // chat needs a 13-plus age band (src/app/AgeGate.h)
		REQUIRE(NET_Init());
		struct NetworkScope { ~NetworkScope() { NET_Quit(); } } network;
		globalContainer->settings.gameSpeed = Settings::GAME_SPEED_MAXIMUM;
		globalContainer->automaticEndingGame = false;
		Engine engine;
		REQUIRE(engine.initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR);
		engine.beginSession(1000);
		engine.gui.openChat();
		REQUIRE(engine.gui.typingInputScreen);
		REQUIRE(engine.stepSession(1000, {}));

		// The host may reuse SDL's text storage before the engine's next GUI
		// frame. Mutate a live buffer so shallow ownership fails deterministically.
		char text[] = "deferred chat";
		SDL_Event input{};
		input.type = SDL_EVENT_TEXT_INPUT;
		input.text.text = text;
		REQUIRE(engine.stepSession(1001, {input}));
		CHECK(engine.gui.typingInputScreen->getText().empty());
		std::fill(std::begin(text), std::end(text) - 1, 'x');

		const int interval = globalContainer->settings.getGameSpeedRenderInterval();
		REQUIRE(interval > 1);
		for (int frame = 1; frame < interval; ++frame)
			REQUIRE(engine.stepSession(1001 + frame, {}));
		CHECK(engine.gui.typingInputScreen->getText() == "deferred chat");
		engine.gui.closeChat();
		engine.gui.isRunning = false;
		CHECK_FALSE(engine.finishSession());
	}

	TEST_CASE("incremental sessions; editor decisions; fertility equivalence and cancellation [writes-preferences]")
	{
		glob2test::CapturedStdout trace;
		glob2test::HeadlessGlobals globals(glob2test::GlobalsOptions{.display = true, .loadStrings = true, .width = 800, .height = 600});
		    // Session regressions use desktop menu coordinates and camera geometry.
		    // GameGUITouchHarness covers the touch presentation with the same engine.
		    GAGCore::setProcessEnvironment("GLOB2_MOBILE_UI", "0", 1);
			{
				struct TrackedValue : Value
				{
					bool &destroyed;
					TrackedValue(Heap *heap, bool &destroyed) : Value(heap, nullptr), destroyed(destroyed)
					{
					}
					~TrackedValue() override { destroyed = true; }
				};
				bool rootDestroyed = false, instructionDestroyed = false, garbageDestroyed = false;
		        {
		            Usl interpreter;
		            interpreter.setConstant("tracked", new TrackedValue(&interpreter.heap, rootDestroyed));
		            auto* number = new NativeValue<int>(&interpreter.heap, 42);
		            interpreter.setConstant("number", number);
		            new TrackedValue(&interpreter.heap, garbageDestroyed);
		            for (int round = 0; round < 5; ++round) {
		                interpreter.run(0);
		                require(!rootDestroyed && garbageDestroyed, "Script GC must retain roots and collect unreachable values on every pass");
		                require(dynamic_cast<NativeValue<int>*>(interpreter.getConstant("number"))->value == 42,
		                    "Repeated script GC lost a native constant");
		                Usl other;
		                auto* otherNumber = new NativeValue<int>(&other.heap, round);
		                other.setConstant("number", otherNumber);
		                other.collectGarbage();
		                require(number->prototype != otherNumber->prototype, "Native method tables must belong to their interpreter");
		            }
		            auto* prototype = new ScopePrototype(&interpreter.heap, interpreter.root->prototype);
		            auto* literal = new TrackedValue(&interpreter.heap, instructionDestroyed);
		            prototype->body.push_back(new ConstCode(literal));
		            prototype->body.push_back(new PopCode());
		            prototype->body.push_back(new ConstCode(literal));
		            interpreter.threads.emplace_back(&interpreter, new Scope(&interpreter.heap, prototype, interpreter.root.get()));
		            interpreter.run(1);
		            require(!instructionDestroyed, "Live thread stack was collected");
		            interpreter.run(1);
		            require(!instructionDestroyed, "Pending bytecode constant was collected after leaving the stack");
		            interpreter.run(1);
		            require(instructionDestroyed && !rootDestroyed, "Completed thread retained dead state or lost the root");
		        }
		        require(rootDestroyed, "Destroying an interpreter must release its retained heap");
		        std::cout << "PASS script GC roots, live frames, bytecode constants and interpreter isolation" << std::endl;
			}
		    globalContainer->settings.gameSpeed = 0;
		    require(NET_Init(), "SDL networking init failed");
		    {
		        // Both fixtures are listed at construction; one is then removed, the other truncated.
		        for (const char* fixture : {"browser-missing-fixture.map", "browser-corrupt-fixture.map"}) {
		            GAGCore::BinaryOutputStream output(GAGCore::Toolkit::getFileManager()->openOutputStreamBackend(std::string("maps/") + fixture));
		            output.write("bad", 3, "truncated header");
		        }
		        ChooseMapScreen chooser("maps", "map", false);
		        GAGCore::Toolkit::getFileManager()->remove("maps/browser-missing-fixture.map");
		        chooser.beginExecution(globalContainer->gfx);
		        for (const char* invalid : {"browser-missing-fixture", "browser-corrupt-fixture"}) {
		            require(chooser.selectNamed("balanced") && chooser.getSelectedType() == ChooseMapScreen::MAP && chooser.hasPreview(), "Valid map must be selectable");
		            require(chooser.selectNamed(invalid), "Fixture map must be listed");
		            require(chooser.getSelectedType() == ChooseMapScreen::NONE && !chooser.hasPreview(), "Failed map read retained the previous selection or preview");
		            SDL_Event enter{}; enter.type = SDL_EVENT_KEY_DOWN; enter.key.key = SDLK_RETURN;
		            chooser.handleExecutionEvent(enter);
		            require(chooser.isExecutionRunning(), "Invalid map was accepted by Enter");
		            chooser.drawExecution();
		        }
		        require(chooser.selectNamed("balanced") && chooser.getSelectedType() == ChooseMapScreen::MAP, "Chooser did not recover after invalid files");
		        chooser.endExecute(ChooseMapScreen::CANCEL); chooser.finishExecution();
		        GAGCore::Toolkit::getFileManager()->remove("maps/browser-corrupt-fixture.map");
		        std::cout << "PASS map selection clears stale data and recovers from missing/corrupt files without a modal loop" << std::endl;
		    }
		    {
		        SettingsScreen settings;
		        settings.beginExecution(globalContainer->gfx);
		        settings.done();
		        require(settings.isExecutionRunning(), "Settings must poll persistence before closing");
		        settings.onTimer(SDL_GetTicks());
		        require(!settings.isExecutionRunning(), "Durable native settings should complete");
		        settings.finishExecution();
		        std::cout << "PASS settings close only after persistence completion" << std::endl;
		    }
		    {
		        Application application;
		        SDL_Event quit{};
		        quit.type = SDL_EVENT_QUIT;
		        require(application.frame(SDL_GetTicks(), {quit}), "Quit must begin final persistence before returning");
		        require(application.frame(SDL_GetTicks(), {quit}), "Repeated close must not bypass final persistence");
		        require(application.frame(SDL_GetTicks(), {}), "Shutdown must present its completion before releasing graphics");
		        require(!application.frame(SDL_GetTicks(), {}), "Native shutdown must complete after persistence");
		        std::cout << "PASS application quit waits for final persistence" << std::endl;
		    }
		    {
		        // The application owns its online services: created on first use while it
		        // runs, connecting, and released (connection closed) when it goes. Earlier
		        // cases may have created the harness-wide fallback services.
		        const bool fallback = Online::servicesCreated();
		        {
		            Application application;
		            require(!Online::servicesCreated(), "A new application must not create online services");
		            Online::Services& online = Online::services();
		            require(Online::servicesCreated() && &Online::services() == &online, "services() must return the application's");
		            online.client.start("https://127.0.0.1:9");
		            Online::quickMatch();
		            for (int i = 0; i < 20; ++i)
		                Online::pump();
		            SDL_Event quit{};
		            quit.type = SDL_EVENT_QUIT;
		            while (application.frame(SDL_GetTicks(), {quit}))
		                Online::pump();
		        }
		        require(Online::servicesCreated() == fallback, "The application must release its online services");
		        std::cout << "PASS the application owns and releases its online services" << std::endl;
		    }
		    {
		        auto& gfx = *globalContainer->gfx;
		        SDL_Window* window = nullptr;
		        // GlobalContainer can recreate its initial window while applying settings.
		        // This isolated SDL3 fixture owns a single window; IDs need not start at one.
		        for (Uint32 id = 1; id < 100 && !window; ++id) window = SDL_GetWindowFromID(id);
		        require(window != nullptr, "No native test window");
		        const auto windowID = SDL_GetWindowID(window);
		        require(gfx.resizeViewport(1200, 800), "Software viewport resize failed");
		        require(gfx.getW() == 1200 && gfx.getH() == 800, "Logical resolution did not follow viewport");
		        require(SDL_GetWindowFromID(windowID) == window, "Resize replaced the SDL window");
		        gfx.drawFilledRect(0, 0, gfx.getW(), gfx.getH(), GAGCore::Color(255, 0, 0));
		        gfx.printScreen("resize-check.bmp");
		        gfx.nextFrame();
		        // Mobile uses the portable renderer, not SDL_GetWindowSurface. Capture
		        // the actual presentation backend on both platforms.
		        auto* presented = SDL_LoadBMP((std::string(globalContainer->fileManager->getDir(0)) + "/resize-check.bmp").c_str());
		        require(presented && presented->pixels && SDL_BYTESPERPIXEL(presented->format) == 4, "No presented test surface");
		        Uint8 red, green, blue;
		        SDL_GetRGB(*static_cast<Uint32*>(presented->pixels), SDL_GetPixelFormatDetails(presented->format), SDL_GetSurfacePalette(presented), &red, &green, &blue);
		        SDL_DestroySurface(presented);
		        require(red == 255 && green == 0 && blue == 0, "Resized surface was not presented to the window");
		        require(!gfx.resizeViewport(0, 0) && gfx.getW() == 1200, "Zero viewport invalidated the render target");
		        require(gfx.resizeViewport(800, 600), "Could not restore test viewport");
		        GameGUI view;
		        auto map = Engine::loadMapHeader("maps/balanced.map");
		        GameHeader players;
		        players.setNumberOfPlayers(1);
		        players.getBasePlayer(0) = BasePlayer(0, "Viewport", 0, BasePlayer::P_LOCAL);
		        require(view.loadFromHeaders(map, players, true, true), "Viewport fixture failed to load");
		        view.viewportX = 20; view.viewportY = 30;
		        const auto checksum = view.game.checkSum();
		        require(gfx.resizeViewport(1200, 800), "Could not apply the gameplay viewport");
		        view.viewportResized(800, 600, 1200, 800);
		        require(((view.viewportX + (1200-160)/64) & view.game.map.wMask) == ((20 + (800-160)/64) & view.game.map.wMask), "Resize changed center tile horizontally");
		        require(((view.viewportY + 800/64) & view.game.map.hMask) == ((30 + 600/64) & view.game.map.hMask), "Resize changed center tile vertically");
		        require(view.game.checkSum() == checksum, "Viewport resize changed simulation state");
		        Minimap minimap(false, 160, 800, 20, 10, 128, 128, Minimap::ShowFOW);
		        minimap.setMapSize(view.game.map.getW(), view.game.map.getH());
		        minimap.resizeViewport(1200);
		        require(minimap.insideMinimap(1100, 74) && !minimap.insideMinimap(700, 74), "Minimap hit area did not follow the viewport");
		        view.prepareLocalPresentation();
		        require(view.zoomMap(3, 300, 200), "Could not zoom the desktop camera");
		        const auto center = view.camera.screenToWorld(view.camera.offsetX + view.camera.width / 2,
		                                                      view.camera.offsetY + view.camera.height / 2);
		        const auto zoom = view.camera.zoom;
		        require(gfx.resizeViewport(800, 600), "Could not resize the zoomed gameplay viewport");
		        view.viewportResized(1200, 800, 800, 600);
		        const auto resizedCenter = view.camera.screenToWorld(view.camera.offsetX + view.camera.width / 2,
		                                                             view.camera.offsetY + view.camera.height / 2);
		        require(view.camera.zoom == zoom &&
		                std::abs(MapCamera::wrap(center.first, view.camera.mapWidth) - MapCamera::wrap(resizedCenter.first, view.camera.mapWidth)) < 1e-9 &&
		                std::abs(MapCamera::wrap(center.second, view.camera.mapHeight) - MapCamera::wrap(resizedCenter.second, view.camera.mapHeight)) < 1e-9,
		                "Zoomed resize changed the exact camera center or zoom");
		        require(view.game.checkSum() == checksum, "Zoomed resize changed simulation state");
		        require(gfx.resizeViewport(800, 600), "Could not restore the fixture viewport");
		    }

		    {
		        using namespace GAGCore::ApplicationHost;
		        struct ControlledPersistence : Persistence {
		            PersistenceState current = PersistenceState::Pending;
		            PersistenceState state() const override { return current; }
		        };
		        LoadSaveDialog dialog("games", "game", false, "Save", "test", glob2FilenameToName, glob2NameToFilename);
		        auto operation = std::make_unique<ControlledPersistence>();
		        auto* control = operation.get();
		        dialog.beginPersistence(std::move(operation));
		        dialog.cancelPresentedFile();
		        require(!dialog.finished() && !dialog.pollPersistence(), "Pending save must not close or claim completion");
		        control->current = PersistenceState::Failed;
		        require(!dialog.pollPersistence() && !dialog.finished(), "Failed persistence must retain the dialog");
		        operation = std::make_unique<ControlledPersistence>(); control = operation.get();
		        dialog.beginPersistence(std::move(operation));
		        control->current = PersistenceState::Succeeded;
		        require(dialog.pollPersistence(), "Successful persistence must complete the save dialog");
		    }
		    {
		        Map map;
		        map.setSize(7, 6);
		        const unsigned width = 128, height = 64;
		        for (unsigned fixture = 0; fixture < 4; ++fixture) {
		            std::vector<Uint8> seed(width * height, 1);
		            if (fixture) seed[0] = 255;
		            if (fixture >= 2) {
		                for (unsigned y = 0; y < height; ++y)
		                    for (unsigned x = 0; x < width; ++x)
		                        if (x % 16 == 7 && y % 13 != 0) seed[y * width + x] = 0;
		            }
		            if (fixture == 3) {
		                seed[32 * width + 64] = 200;
		                seed[16 * width + 32] = 254;
		            }
		            // Independent queue relaxation oracle: unlike the production
		            // forward/backward sweeps it propagates strongest values first.
		            auto expected = seed;
		            std::priority_queue<std::pair<int, unsigned>> pending;
		            for (unsigned i = 0; i < expected.size(); ++i)
		                if (expected[i] >= 3) pending.emplace(expected[i], i);
		            while (!pending.empty()) {
		                const auto [value, index] = pending.top(); pending.pop();
		                if (value != expected[index] || value < 3) continue;
		                for (int dy = -1; dy <= 1; ++dy)
		                    for (int dx = -1; dx <= 1; ++dx) {
		                        const unsigned x = (index % width + dx) & (width - 1);
		                        const unsigned y = (index / width + dy) & (height - 1);
		                        auto& neighbor = expected[y * width + x];
		                        if (neighbor && neighbor < value - 1) {
		                            neighbor = value - 1;
		                            pending.emplace(neighbor, y * width + x);
		                        }
		                    }
		            }
		            auto regular = seed;
		            map.routing().updateGlobalGradient(regular.data());
		            require(regular == expected, "Synchronous gradient differs from queue oracle");
		            auto scheduled = seed;
		            auto task = map.routing().updateGlobalGradientTask(scheduled.data());
		            unsigned slices = 0;
		            while (!task.advance()) require(++slices < 1000, "Gradient did not converge");
		            require(task.result() && (!fixture || slices >= 8) && scheduled == expected,
		                    "Scheduled gradient must yield and match the queue oracle");
		            auto cancelled = seed;
		            {
		                auto partial = map.routing().updateGlobalGradientTask(cancelled.data());
		                if (fixture) require(!partial.advance() && !partial.advance(), "Gradient cancellation must precede completion");
		            }
		            // Monotonic relaxation can resume from an interrupted sweep.
		            map.routing().updateGlobalGradient(cancelled.data());
		            require(cancelled == expected, "Interrupted gradient could not converge on restart");
		        }
		    }
		    {
		        const auto rng = getSyncRandState();
		        GAGGUI::ScreenStack cancelled(*globalContainer->gfx);
		        cancelled.push(std::make_unique<EditorGenerateScreen>(GenerationRequest(), 12345, fixedSlice()));
		        SDL_Event escape{}; escape.type = SDL_EVENT_KEY_DOWN; escape.key.key = SDLK_ESCAPE;
		        cancelled.frame(0, {escape}); cancelled.frame(1, {});
		        require(!cancelled.running() && cancelled.result() == 0 && getSyncRandState() == rng,
		                "Cancelled editor generation must release its state and preserve RNG");
		        GAGGUI::ScreenStack failed(*globalContainer->gfx);
		        GenerationRequest invalid; invalid.wDec = -1;
		        failed.push(std::make_unique<EditorGenerateScreen>(invalid, 12345, fixedSlice()));
		        for (unsigned frame = 0; failed.running(); ++frame) {
		            require(frame < 10, "Invalid generation descriptor did not fail promptly"); failed.frame(frame, {});
		        }
		        require(failed.result() == 2 && getSyncRandState() == rng, "Invalid generation must fail without changing RNG");
		    }
		    {
		        Online::MemoryStorage skinStorage;
            Engine engine;
		        require(engine.initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR, "Replay save fixture failed");
            engine.setColonySkins(std::make_unique<Online::SkinDownloads>(skinStorage,
                Online::OFFICIAL_INSTANCE_ORIGIN,"44444444-4444-4444-8444-444444444444",
                std::vector<Online::SkinDownloads::Ticket>{}));
            Online::InstanceConfig skinConfig(skinStorage);
		        auto& writer = *globalContainer->replayWriter;
		        const auto directory = std::filesystem::path(globalContainer->fileManager->getDir(0)) / "replays";
		        const auto destination = directory / "Atomic.replay";
		        const auto blocked = directory / "Blocked.replay";
		        const auto position = writer.getBuffer()->getPosition();
		        require(writer.write(destination.string()), "Initial replay save failed");
		        const auto read = [](const std::filesystem::path& path) {
		            std::ifstream input(path, std::ios::binary);
		            return std::string(std::istreambuf_iterator<char>(input), {});
		        };
		        const auto bytes = read(destination);
            const auto appearance=Online::readReplayAppearance(*globalContainer->fileManager,destination.string(),skinConfig);
            require(appearance && appearance->matchId=="44444444-4444-4444-8444-444444444444", "Online replay lost appearance companion");
		        std::filesystem::create_directory(blocked);
		        require(!writer.write(blocked.string()), "Replay save accepted a directory");
		        require(writer.getBuffer()->getPosition() == position, "Failed replay save moved the recording cursor");
		        require(writer.write(destination.string()) && read(destination) == bytes && !bytes.empty(),
		            "Replay retry did not preserve the complete recording");
            const auto observer = writer.getSaveObserver();
            writer.setSaveObserver({});
            require(writer.write(destination.string()) && read(destination) == bytes,
                "Classic overwrite changed recording bytes");
            require(!std::filesystem::exists(destination.string()+".appearance.json"),
                "Classic overwrite retained another match's appearance");
            writer.setSaveObserver(observer);
		        GameGUI replayGui;
		        {
		            // Closed before the rewrites below: Windows cannot replace a file
		            // that is still open for reading.
		            BinaryInputStream header(globalContainer->fileManager->openInputStreamBackend(destination.string()));
		            require(replayGui.load(&header), "Could not load replay header for the memory recording");
		        }
		        ReplayWriter memory;
		        replayGui.startReplay(memory, "");
		        for (ReplayWriter* recording : {&writer, &memory}) {
		            recording->setCheckSum(0xa1b2c3d4);
		            recording->pushOrder(std::make_shared<PauseGameOrder>(true));
		            for (int tick = 0; tick < 37; ++tick) recording->advanceStep();
		            require(recording->write(destination.string()), "Short replay save failed");
		            ReplayReader reader;
		            require(reader.loadReplay(destination.string()), "Saved short replay is malformed");
		            require(reader.getNumStepsTotal() == 37, "Replay save dropped its trailing idle ticks");
		        }
		        globalContainer->replayWriter.reset();
		        std::cout << "PASS atomic replay save, complete file/memory recordings and trailing ticks" << std::endl;
		    }
		    for (int outcome : {0, 1, 2}) {
		        auto previous = std::make_unique<Engine>();
		        require(previous->initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR, "Reload ownership fixture initialization failed");
		        Engine* identity = previous.get();
		        // Mirror session finalization before reusing the initialized game.
		        globalContainer->replayWriter.reset();
		        const auto rng = getSyncRandState();
		        std::unique_ptr<Engine> accepted;
		        GAGGUI::ScreenStack reload(*globalContainer->gfx);
		        reload.push(std::make_unique<GameLoadScreen>(std::move(previous), [outcome](Engine& engine) {
		            return engine.initCampaignTask(outcome == 2 ? "maps/missing-reload-fixture.map" : "maps/balanced.map");
		        }, fixedSlice()), [&](GAGGUI::Screen& loading, int result) {
		            require(result == outcome, "Reload returned the wrong completion state");
		            if (result == 1) accepted = static_cast<GameLoadScreen&>(loading).takeEngine();
		        });
		        unsigned frames = 0;
		        while (reload.running()) {
		            std::vector<SDL_Event> events;
		            if (outcome == 0 && frames == 10) {
		                reload.suspendExecution();
		                reload.viewportResized(800,600,800,600);
		                SDL_Event escape{}; escape.type = SDL_EVENT_KEY_DOWN; escape.key.key = SDLK_ESCAPE;
		                events.push_back(escape);
		            }
		            reload.frame(frames, events);
		            require(++frames < 2000, "Reused engine load did not complete");
		        }
		        if (outcome == 1) require(accepted.get() == identity && globalContainer->replayWriter && frames > 20,
		            "Successful reload must return the same engine and retain its new replay writer");
		        else require(!accepted && !globalContainer->replayWriter && !globalContainer->replayReader && getSyncRandState() == rng,
		            "Cancelled/failed reused-engine loading leaked replay state or changed RNG");
		    }
		    std::cout << "PASS reused-engine cooperative loading, cancellation and failure ownership" << std::endl;
		    globalContainer->automaticEndingGame = true;
		    globalContainer->automaticEndingSteps = 50;
		    globalContainer->automaticGameGlobalEndConditions = true;
		    for (bool delayed : {false, true}) {
		        Engine engine;
		        require(engine.initCampaign("maps/balanced.map") == Engine::EE_NO_ERROR, "Map load failed");
		        Uint64 now = 1000;
		        engine.beginSession(now);
		        bool rejected = false;
		        try { engine.beginSession(now); } catch (const std::logic_error&) { rejected = true; }
		        require(rejected, "Double session start must be rejected");
		        rejected = false;
		        try { engine.finishSession(); } catch (const std::logic_error&) { rejected = true; }
		        require(rejected, "Running session cannot be finalized");
		        int iterations = 0;
		        bool running;
		        do {
		            SDL_Event sentinel{};
		            sentinel.type = SDL_EVENT_USER;
		            sentinel.user.code = 7821;
		            require(SDL_PushEvent(&sentinel) == 1, "Cannot enqueue host event");
		            running = engine.stepSession(now, {});
		            SDL_Event retained{};
		            require(SDL_PeepEvents(&retained, 1, SDL_GETEVENT, SDL_EVENT_USER, SDL_EVENT_USER) == 1 &&
		                    retained.user.code == 7821, "Explicit session input must not consume the host queue");
		            engine.drawSession();
		            const Uint32 delay = engine.sessionDelay(now);
		            require(delay == engine.sessionDelay(now), "Delay queries must not advance the timing budget");
		            if (!delayed) require(now + delay == 1000 + ((iterations + 1) * 1000 + 29) / 30,
		                "Regular callbacks must retain fractional 30 Hz pacing");
		            now += delayed ? 1000 : delay;
		            require(++iterations <= 100, "Session failed to terminate");
		        } while (running);
		        require(iterations == 50, "Callback cadence changed simulation advancement");
		        require(!engine.stepSession(now), "Completed session must not advance");
		        require(!engine.finishSession(), "Finished fixture must not request another game");
		        rejected = false;
		        try { engine.stepSession(now); } catch (const std::logic_error&) { rejected = true; }
		        require(rejected, "A finalized session must reject advancement");
		    }
		    {
		        const auto rng = getSyncRandState();
		        for (bool replay : {false, true}) {
		            GAGGUI::ScreenStack cancelled(*globalContainer->gfx);
		            cancelled.push(std::make_unique<GameLoadScreen>([replay](Engine& engine) {
		                return replay ? engine.loadReplayTask("replays/last_game.replay") : engine.initCampaignTask("maps/balanced.map");
		            }, fixedSlice()));
		            for (unsigned frame = 0; frame < 20; ++frame) cancelled.frame(frame, {});
		            SDL_Event escape{}; escape.type = SDL_EVENT_KEY_DOWN; escape.key.key = SDLK_ESCAPE;
		            cancelled.frame(20, {escape}); cancelled.frame(21, {});
		            require(!cancelled.running() && cancelled.result() == 0, "Game/replay load must accept cancellation");
		            require(getSyncRandState() == rng && !globalContainer->replaying && !globalContainer->replayReader &&
		                !globalContainer->replayWriter, "Cancelled startup must restore RNG and release replay state");
		        }
		        {
		            GAGGUI::ScreenStack failed(*globalContainer->gfx);
		            failed.push(std::make_unique<GameLoadScreen>([](Engine& engine) {
		                return engine.loadReplayTask("replays/missing-initialization-fixture.replay");
		            }, fixedSlice()));
		            unsigned attempts = 0;
		            while (failed.running()) { failed.frame(attempts++, {}); require(attempts < 10, "Failed load did not return"); }
		            require(failed.result() == 2 && getSyncRandState() == rng && !globalContainer->replaying,
		                "Failed startup must return an error and restore global state");
		        }
		        {
		        // Serial execution: exact frame counts against the scripted host clock.
		        glob2test::ScopedEnvironment serialSession("GLOB2_SIM_THREAD", "0");
		        GAGGUI::ScreenStack screens(*globalContainer->gfx);
		        unsigned frames = 0, loadingFrames = 0;
		        screens.push(std::make_unique<GameLoadScreen>([](Engine& engine) { return engine.initCampaignTask("maps/balanced.map"); }, fixedSlice()),
		            [&](GAGGUI::Screen& screen, int result) {
		                require(result == 1, "Scheduled game initialization failed");
		                loadingFrames = frames;
		                screens.push(std::make_unique<GameSessionScreen>(screens, static_cast<GameLoadScreen&>(screen).takeEngine()));
		            });
		        bool suspended = false;
		        while (screens.running()) {
		            if (loadingFrames && frames == loadingFrames + 10) {
		                screens.suspendExecution();
		                suspended = true;
		            }
		            const Uint64 tickClock = 1000
		                + (loadingFrames * 1000 + GAME_TICKS_PER_SECOND - 1) / GAME_TICKS_PER_SECOND
		                + ((frames - loadingFrames) * 1000 + GAME_TICKS_PER_SECOND - 1) / GAME_TICKS_PER_SECOND;
		            screens.frame(tickClock + (suspended ? 60000 : 0), {});
		            require(++frames <= 2000, "Stack-driven loading/session failed to finish");
		        }
		        // Resumption keeps the pending tick deadline; hidden time is excluded.
		        // Fractional periods can leave one callback short of the ceil-rounded
		        // host deadline after suspension, requiring one extra presentation frame.
		        INFO("loading frames=" << loadingFrames << ", total frames=" << frames);
		        require(loadingFrames > 20 && frames >= loadingFrames + 52 && frames <= loadingFrames + 53 &&
		                screens.result() == GAGGUI::Screen::QUIT_APPLICATION,
		                "Suspension must exclude hidden time and retain the pending tick deadline");
		        }
		        {
		            // Threaded execution (the default): the simulation thread paces on the
		            // host clock, so the session still ends, and the scripted 60 s spent
		            // suspended is not caught up.
		            GAGGUI::ScreenStack screens(*globalContainer->gfx);
		            unsigned frames = 0, loadingFrames = 0, resumedAt = 0;
		            screens.push(std::make_unique<GameLoadScreen>([](Engine& engine) { return engine.initCampaignTask("maps/balanced.map"); }, fixedSlice()),
		                [&](GAGGUI::Screen& screen, int result) {
		                    require(result == 1, "Scheduled game initialization failed");
		                    loadingFrames = frames;
		                    screens.push(std::make_unique<GameSessionScreen>(screens, static_cast<GameLoadScreen&>(screen).takeEngine()));
		                });
		            bool suspended = false;
		            while (screens.running()) {
		                if (loadingFrames && frames == loadingFrames + 10) {
		                    screens.suspendExecution();
		                    suspended = true;
		                    resumedAt = frames;
		                }
		                screens.frame(1000 + frames * 40 + (suspended ? 60000 : 0), {});
		                // The synthetic frame clock does not yield CPU time. Give the
		                // asynchronous worker a scheduling turn before the next frame.
		                SDL_Delay(1);
		                require(++frames <= 4000, "Threaded stack-driven session failed to finish");
		            }
		            require(loadingFrames > 20 && frames > resumedAt + 20 && screens.result() == GAGGUI::Screen::QUIT_APPLICATION,
		                    "Threaded session must end on the host clock without catching up hidden time");
		        }
		    }
		    for (bool cancel : {false, true}) {
		        auto editor = std::make_unique<MapEdit>();
		        require(editor->load("maps/balanced.map"), "Replacement fixture load failed");
		        editor->mapHasBeenModified();
		        MapEdit* original = editor.get();
		        const auto checksum = original->game.checkSum();
		        const auto rng = getSyncRandState();
		        GAGGUI::ScreenStack screens(*globalContainer->gfx);
		        screens.push(std::make_unique<MapEditorScreen>(screens, std::move(editor)));
		        screens.frame(0, {});
		        original->requestLoad(cancel ? "maps/balanced.map" : "maps/missing-replacement-fixture.map");
		        screens.frame(33, {}); screens.frame(66, {});
		        SDL_Event escape{}; escape.type = SDL_EVENT_KEY_DOWN; escape.key.key = SDLK_ESCAPE;
		        screens.frame(99, {escape}); screens.frame(132, {});
		        require(screens.running() && original->game.checkSum() == checksum && getSyncRandState() == rng,
		                "Failed or cancelled replacement must preserve the existing map and RNG");
		        screens.frame(165, {escape});
		        require(original->hasDialog() && original->activeDialog(), "Escape must open the editor menu");
		        original->activeDialog()->draw(0);
		        const auto quit = original->activeDialog()->host().bounds("quit");
		        SDL_Event down{}; down.type = SDL_EVENT_MOUSE_BUTTON_DOWN; down.button.button = SDL_BUTTON_LEFT;
		        down.button.x = quit.x + quit.w / 2; down.button.y = quit.y + quit.h / 2;
		        SDL_Event up = down; up.type = SDL_EVENT_MOUSE_BUTTON_UP;
		        screens.frame(198, {down, up}); screens.frame(231, {});
		        require(original->needsQuitDecision(), "Replacement failure/cancellation must preserve unsaved edits");
		        screens.stop(); screens.frame(264, {});
		    }
		    {
		        MapEdit editor;
		        require(editor.load("maps/balanced.map"), "Editor fixture load failed");
		        const auto savedMap = std::filesystem::path(globalContainer->fileManager->getDir(0)) / "maps" / "Editor_atomic.map.gz";
		        require(editor.save(savedMap.string(), "Editor atomic"), "Editor atomic save failed");
		        require(editor.game.mapHeader.getMapName() == "Editor atomic", "Saved editor name was not published");
		        const auto invalidDestination = savedMap.parent_path() / "blocked.map.gz";
		        std::filesystem::create_directory(invalidDestination);
		        require(!editor.save(invalidDestination.string(), "Must not publish"), "Editor accepted a directory as a save file");
		        require(editor.game.mapHeader.getMapName() == "Editor atomic", "Failed save changed the editor name");
		        require(editor.load(savedMap.string()), "Atomically saved map did not reload");
		        std::cout << "PASS editor atomic save/reload and failed replacement retains live metadata" << std::endl;
		        require(editor.load("maps/balanced.map"), "Restore the shared editor fixture after save tests");
		        // Opening a script file dialog must return to the host without polling
		        // input or suspending the C++ stack. Escape closes only that child.
		        for (bool load : {true, false}) {
		            ScriptEditorScreen script(&editor.game);
		            script.attach(*globalContainer->gfx);
		            script.loadSave(load, "scripts", "sgsl");
		            require(script.fileDialog() != nullptr, "Script load/save must open its file dialog");
		            script.update(0);
		            script.draw(0);
		            script.fileDialog()->draw(0);
		            SDL_Event escape{};
		            escape.type = SDL_EVENT_KEY_DOWN;
		            escape.key.key = SDLK_ESCAPE;
		            script.fileDialog()->event(escape);
		            require(script.fileDialog()->finished(), "Escape must close the script file dialog");
		            script.finishFileDialog();
		            require(!script.fileDialog() && !script.finished(), "Cancelling script file dialog must retain its parent");
		            script.draw(0);
		            const auto cancel = script.host().bounds("cancel");
		            script.host().tapAt({cancel.x + cancel.w / 2, cancel.y + cancel.h / 2});
		            require(script.finished() && script.result() == ScriptEditorScreen::CANCEL, "Script editor must remain usable after child cancellation");
		        }
				// The script canvas edits the retained draft, not a flattened label:
				// composition stays provisional and tab changes keep every entry until OK.
				{
					ScriptEditorScreen script(&editor.game);
					script.attach(*globalContainer->gfx);
					script.draw(0);
					auto tapKey = [&](const std::string &key)
					{
						script.draw(0);
						const auto r = script.host().bounds(key);
						SDL_Event event{};
						event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
						event.button.button = SDL_BUTTON_LEFT;
						event.button.x = r.x + 8;
						event.button.y = r.y + 8;
						script.event(event);
						event.type = SDL_EVENT_MOUSE_BUTTON_UP;
						script.event(event);
					};
					tapKey("script");
					const auto before = script.scriptText();
					SDL_Event composition{};
					composition.type = SDL_EVENT_TEXT_EDITING;
					composition.edit.text = "provisional";
					script.event(composition);
					SDL_Event key{};
					key.type = SDL_EVENT_KEY_DOWN;
					key.key.key = SDLK_RETURN;
					script.event(key);
					require(script.scriptText() == before,
							"IME preedit or confirmation leaked into the script draft");
					SDL_Event text{};
					text.type = SDL_EVENT_TEXT_INPUT;
					text.text.text = "draft";
					script.event(text);
					require(script.scriptText().find("draft") != std::string::npos,
							"Script canvas did not accept committed text");
					script.event(key);
					require(script.scriptText().size() == before.size() + 6,
							"Script canvas lost multiline editing");
					script.showTab(ScriptEditorScreen::TAB_HINTS);
					tapKey("hint/0");
					text.text.text = "First line";
					script.event(text);
					script.showTab(ScriptEditorScreen::TAB_BRIEFING);
					require(script.hint(0).find("First line") != std::string::npos,
							"Hint entry did not preserve its text on tab change");
					const auto retainedCode = script.scriptText();
					const auto retainedHint = script.hint(0);
					script.showTab(ScriptEditorScreen::TAB_SCRIPT);
					script.draw(0);
					require(script.scriptText() == retainedCode && script.hint(0) == retainedHint,
							"Tab change modified an editing draft");
					key.key.key = SDLK_ESCAPE;
					script.event(key);
					require(script.finished() && script.result() == ScriptEditorScreen::CANCEL,
							"Script workspace cancellation failed");
					std::cout << "PASS script and hint entries, provisional IME, multiline drafts "
								 "and tab retention"
							  << std::endl;
				}
				{
					Campaign campaign;
					CampaignMapEntry entry("Test", "maps/balanced.map");
					entry.setDescription("First line\nSecond line");
					CampaignMapEntryEditor editor(campaign, entry);
					editor.beginExecution(globalContainer->gfx);
					editor.drawExecution();
					const auto bounds = editor.host().bounds("description");
					const int x = bounds.x, y = bounds.y, h = bounds.h;
					auto finger = [&](Uint32 type, int py) {
						SDL_Event event{}; event.type=type; event.tfinger.fingerID=1;
						event.tfinger.x=float(x+4)/globalContainer->gfx->getW();
						event.tfinger.y=float(py)/globalContainer->gfx->getH();
						editor.handleExecutionEvent(event);
					};
					finger(SDL_EVENT_FINGER_DOWN,y+5); finger(SDL_EVENT_FINGER_UP,y+5);
					require(editor.host().editing() == "description", "Campaign description tap did not open text input");
					SDL_Event composition{}; composition.type=SDL_EVENT_TEXT_EDITING;
					composition.edit.text = "provisional";
					editor.handleExecutionEvent(composition);
					require(editor.draftDescription()=="First line\nSecond line", "Campaign preedit changed the draft");
					SDL_Event text{}; text.type=SDL_EVENT_TEXT_INPUT;
					text.text.text = "New\n"; editor.handleExecutionEvent(text);
					require(editor.draftDescription()=="New\nFirst line\nSecond line", "Campaign touch cursor or multiline insertion failed");
					require(entry.getDescription()=="First line\nSecond line", "Campaign entry changed before confirmation");
					const auto draft=editor.draftDescription();
					finger(SDL_EVENT_FINGER_DOWN,y+h-5); finger(SDL_EVENT_FINGER_MOTION,y+5); finger(SDL_EVENT_FINGER_UP,y+5);
					require(editor.draftDescription()==draft, "Campaign scroll altered its draft");
					editor.endExecute(CampaignMapEntryEditor::CANCEL); editor.finishExecution();
					SDL_StopTextInput(SDL_GetKeyboardFocus());
				}
				const auto originalRng = getSyncRandState();
				for (const char* stage : {"[Loading units]", "[Loading buildings]", "[Resolving team links]"}) {
		            for (unsigned extraSteps : {1u, 3u}) {
		                {
		                    MapEdit partial;
		                    auto task = partial.loadTask("maps/balanced.map");
		                    unsigned steps = 0;
		                    while (std::string(task.stage()) != stage) {
		                        require(++steps < 5000 && !task.advance(), "Team parser did not reach its checkpoint");
		                    }
		                    for (unsigned step = 0; step < extraSteps; ++step)
		                        require(!task.advance(), "Team parser cancellation fixture completed too early");
		                    if (std::string(stage) == "[Resolving team links]") {
		                        auto& team = *partial.game.teams[0];
		                        bool hasUnit = false, hasBuilding = false;
		                        for (int i = 0; i < Unit::MAX_COUNT; ++i) hasUnit |= team.myUnits[i] != nullptr;
		                        for (int i = 0; i < Building::MAX_COUNT; ++i) hasBuilding |= team.myBuildings[i] != nullptr;
		                        require(hasUnit && hasBuilding, "Cancellation fixture must own real units and buildings");
		                    }
		                    // Destroy the suspended parser before the partially linked
		                    // team's units/buildings and their owning game.
		                }
		                setSyncRandState(originalRng);
		            }
		        }
		        setSyncRandState(originalRng);
		        for (unsigned frames : {1u, 4u, 20u}) {
		            GAGGUI::ScreenStack screens(*globalContainer->gfx);
		            screens.push(std::make_unique<EditorLoadScreen>("maps/balanced.map", fixedSlice()));
		            for (unsigned frame = 0; frame < frames; ++frame) screens.frame(frame, {});
		            SDL_Event escape{}; escape.type = SDL_EVENT_KEY_DOWN; escape.key.key = SDLK_ESCAPE;
		            screens.frame(frames, {escape}); screens.frame(frames + 1, {});
		            require(!screens.running() && screens.result() == 0, "Partial map loading must accept cancellation");
		            require(getSyncRandState() == originalRng, "Cancelled load must restore RNG state");
		        }
		        {
		            std::unique_ptr<MapEdit> loaded;
		            GAGGUI::ScreenStack screens(*globalContainer->gfx);
		            screens.push(std::make_unique<EditorLoadScreen>("maps/balanced.map", fixedSlice()),
		                [&](GAGGUI::Screen& screen, int result) {
		                    require(result == 1, "Scheduled map load failed");
		                    loaded = static_cast<EditorLoadScreen&>(screen).takeEditor();
		                });
		            unsigned frame = 0;
		            while (screens.running()) { screens.frame(frame++, {}); require(frame < 2000, "Map load did not terminate"); }
		            require(frame > 20 && loaded->game.checkSum() == editor.game.checkSum(), "Scheduled and synchronous loads must agree");
		        }
		        auto snapshot = [&]() {
		            std::vector<Uint16> values;
		            for (int x = 0; x < editor.game.map.getW(); ++x)
		                for (int y = 0; y < editor.game.map.getH(); ++y)
		                    values.push_back(editor.game.map.getTile(x, y).fertility);
		            values.push_back(editor.game.map.fertilityMaximum);
		            return values;
		        };
		        const auto original = snapshot();
		        {
		            FertilityCalculator::Job cancelled(editor.game.map);
		            require(!cancelled.advance(0), "Zero work must not finish a job");
		            bool rejected = false;
		            try { cancelled.commit(); } catch (const std::logic_error&) { rejected = true; }
		            require(rejected, "Incomplete fertility must not be committed");
		        }
		        require(snapshot() == original, "Cancelled fertility changed the map");
		        // Compare the staged adapter with the current master's fertility field.
		        const auto field = Fertility::forMap(editor.game.map);
		        Uint16 maximum = 0;
		        for (int x = 0; x < editor.game.map.getW(); ++x)
		            for (int y = 0; y < editor.game.map.getH(); ++y) {
		                const auto value = static_cast<Uint16>(std::min(field.at(x,y),
		                    std::uint32_t(std::numeric_limits<Uint16>::max())));
		                editor.game.map.setFertility(x,y, value);
		                maximum = std::max(maximum, value);
		            }
		        editor.game.map.fertilityMaximum = maximum;
		        const auto expected = snapshot();
		        require(expected.back() > 0, "Fertility oracle fixture must exercise nonzero weights");
		        for (const std::size_t budget : {1u, 7919u, 65536u}) {
		            for (int x = 0; x < editor.game.map.getW(); ++x)
		                for (int y = 0; y < editor.game.map.getH(); ++y)
		                    editor.game.map.setFertility(x, y, 42);
		            editor.game.map.fertilityMaximum = 42;
		            const auto untouched = snapshot();
		            FertilityCalculator::Job job(editor.game.map);
		            float previous = 0;
		            while (!job.advance(budget)) {
		                require(job.progress() >= previous && job.progress() <= 1.f, "Progress must be monotonic");
		                previous = job.progress();
		            }
		            require(snapshot() == untouched, "Ready job published before commit");
		            job.commit(); job.commit();
		            require(snapshot() == expected, "Staged fertility differs from current field");
		        }
		        {
		            const auto beforeCancel = snapshot();
		            EditorProgressDialog progress(editor.game.map, "Fertility");
		            progress.attach(*globalContainer->gfx);
		            progress.update(1000);
		            progress.draw(1000);
		            SDL_Event escape{};
		            escape.type = SDL_EVENT_KEY_DOWN;
		            escape.key.key = SDLK_ESCAPE;
		            escape.key.scancode = SDL_SCANCODE_ESCAPE;
		            progress.event(escape);
		            require(progress.finished() && progress.result() == EditorProgressDialog::CANCELLED,
		                    "Fertility progress must accept cancellation");
		            require(snapshot() == beforeCancel, "Cancelling the progress dialog changed the map");
		        }
		        editor.beginEditing();
		        editor.mapHasBeenModified();
		        SDL_Event open{};
		        open.type = SDL_EVENT_KEY_DOWN;
		        open.key.key = SDLK_ESCAPE;
		        open.key.scancode = SDL_SCANCODE_ESCAPE;
		        require(editor.advanceEditing({open}, 1000), "Editor must accept menu input incrementally");
		        require(editor.hasDialog(), "Escape must open the editor menu");
		        editor.activeDialog()->draw(0);
		        const auto quitButton = editor.activeDialog()->host().bounds("quit");
		        SDL_Event down{};
		        down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
		        down.button.button = SDL_BUTTON_LEFT;
		        down.button.x = quitButton.x + quitButton.w / 2; down.button.y = quitButton.y + quitButton.h / 2;
		        SDL_Event up = down; up.type = SDL_EVENT_MOUSE_BUTTON_UP;
		        require(editor.advanceEditing({down, up}, 1033) && editor.needsQuitDecision(),
		                "Modified editor must request an explicit quit decision");
		        editor.drawEditing();
		        editor.resolveQuitDecision(2);
		        require(editor.advanceEditing({}, 1066) && !editor.needsQuitDecision(), "Cancel must keep editing");
		        editor.advanceEditing({open}, 1099);
		        editor.advanceEditing({down, up}, 1132);
		        require(editor.needsQuitDecision(), "Quit can be requested again");
		        editor.resolveQuitDecision(1);
		        require(!editor.advanceEditing({}, 1165) && editor.editingReturnCode() == 0,
		                "Discard must finish without advancing or drawing another editor frame");
		    }
		    NET_Quit();
		// The engine prints one checksum per completed session; all must agree,
		// including the session that ran on the simulation thread.
		const std::string output = trace.text();
		std::vector<std::string> checksums;
		for (size_t at = output.find("nox::gui.game.checkSum() = "); at != std::string::npos; at = output.find("nox::gui.game.checkSum() = ", at + 1))
			checksums.push_back(output.substr(at + 27, output.find('\n', at) - at - 27));
		REQUIRE_MESSAGE(checksums.size() == 4, "expected four session checksums, saw " << checksums.size());
		CHECK_MESSAGE(std::all_of(checksums.begin(), checksums.end(), [&](const std::string &c) { return c == checksums[0]; }),
			"session checksums differ: " << checksums[0] << " " << checksums[1] << " " << checksums[2] << " " << checksums[3]);
	}
}
