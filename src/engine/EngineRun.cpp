// SPDX-License-Identifier: GPL-3.0-or-later
#include "CrashCapture.h"
#include <BuildFeatures.h>
#include <PresentationWork.h>
#include "gradient/MapRouting.h"
#include "OwnerTickProfile.h"
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <GameplayRecording.h>
#include <PerformanceTelemetry.h>
#include <RenderDevice.h>
#include <EventQueue.h>
#include <ApplicationHost.h>
#include <Toolkit.h>
#include <StringTable.h>
#include <FormatableString.h>

#include "AINames.h"
#include "ChecksumSidecar.h"
#include "ConnectionOverlay.h"
#include "DatasetWriter.h"
#include "Engine.h"
#include "DeviceAdaptationSession.h"
#include "tutorial/TutorialModel.h"
#include "sim/snapshot/SnapshotChecksum.h"
#include "hive/HiveClient.h"
#include "hive/LocalCommander.h"
#include "hive/HiveDialog.h"
#include "GameDiagnostics.h"
#include "WarriorTacticsTrace.h"
#include <utility>
#include "EngineTiming.h"
#include "Game.h"
#include "GlobalContainer.h"
#include "Player.h"
#include "ReplayReader.h"
#include "ReplayWriter.h"
#include <SDL3/SDL.h>
#include "TurnLockstep.h"
#include "team/Team.h"
#include "TeamStat.h"
#include "building/IntBuildingType.h"
#include "unit/Unit.h"
#include "unit/UnitConsts.h"

#include <functional>
#include <chrono>
#include <thread>
#include <iostream>
#include <array>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include "Version.h"
#include "sim/SimulationRunner.h"
#include "sim/presentation/ScenePreparation.h"
#include "scripting/javascript/ScriptRuntime.h"
#include <stdexcept>
#include "Unit.h"
#include "Building.h"
#include "MapScript.h"
#include "render/MapRenderState.h"
#include "render/RenderMemoryReport.h"
#ifdef __EMSCRIPTEN__
#include "AIJavaScript.h"
#endif

using std::shared_ptr;


namespace
{
// Every host preserves the same failure cleanup and user-facing error contract.
template<class Step>
bool guardedSessionStep(Engine& engine, Step&& step)
{
    try { return step(); }
    catch (const Script::SessionFailure&) { engine.abortSession(); throw; }
    catch (const std::bad_alloc&)
    {
        engine.abortSession();
        throw Script::MemoryFailure("The game ran out of memory");
    }
}
} // namespace

void Engine::updateTickSpeedAndDrawCadence(MainLoopState& st, Uint64 now)
{
	const Uint64 previousSpeed = st.speedNs;
	int renderInterval = st.adjustableGameSpeed ? globalContainer->settings.getGameSpeedRenderInterval() : 1;
	st.speedNs = st.adjustableGameSpeed ? globalContainer->settings.getGameSpeedStepDurationNs() : GAME_TICK_NS;
	st.speed = st.speedNs == 0 ? 0 : std::max(1, int(st.speedNs / 1000000ULL));

	// Replay fast-forward uses the uncapped preset.
	if (globalContainer->replaying && globalContainer->replayFastForward
		&& !gui.gamePaused && !gui.hardPause)
	{
		st.speedNs = REPLAY_FAST_FORWARD_MS * 1000000ULL;
		st.speed = REPLAY_FAST_FORWARD_MS;
		renderInterval = REPLAY_FAST_FORWARD_DRAW_RATIO;
	}

	// Pausing must not turn an uncapped preset into a busy loop, and GUI
	// input should be rendered on every paused frame. Ticks stepped through a
	// hard pause (MCP game_time) run at the chosen speed.
	if (gui.gamePaused || gui.simulationHeld())
	{
		st.speedNs = GAME_TICK_NS;
		st.speed = GAME_TICK_MS;
		renderInterval = 1;
	}

	// Turn games run at the session's pace, even while paused (the relay's clock
	// keeps going). A zero interval is catch-up: uncapped ticks with rendering
	// skipped, the replay fast-forward preset.
	if (turn)
	{
		const std::uint64_t interval = turn->turn().tickIntervalMicros();
		st.speedNs = interval * 1000ULL;
		st.speed = st.speedNs == 0 ? 0 : std::max(1, int(st.speedNs / 1000000ULL));
		renderInterval = interval == 0 ? REPLAY_FAST_FORWARD_DRAW_RATIO : 1;
	}
	if (st.nextGuiStep < 0 || st.nextGuiStep >= renderInterval)
		st.nextGuiStep = renderInterval - 1;

	// Local preset changes start a fresh budget. Relay delay adjustments
	// retain the accumulated deadline; only entering/leaving catch-up resets it.
	if (turn ? ((st.speedNs == 0) != (previousSpeed == 0)) : st.speedNs != previousSpeed)
		st.needToBeTime = static_cast<Sint64>(now - st.startTime) * 1000000;
}

// Headless / scripted-test polling: under --nox automaticEndingGame, flip
// gui.isRunning=false once a local end condition fires (local team dead, local
// team won, total-prestige reached, game ended). Records automaticGameEndTick.
void Engine::pollAutomaticEndingConditions(Uint64 now)
{
	if (!globalContainer->automaticEndingGame)
		return;

	trackTeamEliminations();
	auto endGame = [this, now](const char* reason) {
		printf("nox::%s\n", reason);
		gui.isRunning = false;
		automaticGameEndTick = now;
	};

	if (!gui.getLocalTeam()->isAlive && !globalContainer->automaticGameGlobalEndConditions)
		endGame("gui.localTeam is dead");
	else if (gui.getLocalTeam()->hasWon && !globalContainer->automaticGameGlobalEndConditions)
		endGame("gui.localTeam has won");
	else if (gui.game.totalPrestigeReached)
		endGame("gui.game.totalPrestigeReached");
	else if (gui.game.isGameEnded)
		endGame("gui.game.isGameEnded");
}

// Route this completed tick's local and scheduled AI orders. Game owns poll
// identity and the due batch, so another gather while a peer is late reuses
// those outputs. Network advancement still follows the previous ready turn.
void Engine::gatherAndAdvanceOrders(bool wasReadyLastTick)
{
	PERF_SCOPE_TIME(Orders);
	// Viewpoint changes must not move the controller used for order bookkeeping.
    const int orderPlayer=globalContainer->liveSpectating ? 0 : gui.localPlayer;
	shared_ptr<Order> localOrder;
	// But some jobs have to be executed synchronously:
	if (wasReadyLastTick)
	{
		gui.syncStep();

		// The gui.localPlayer may have been updated (in replays)
		// Keep them synchronized here
		net->setLocalPlayer(orderPlayer);

		// We get and push local orders
		localOrder = gui.getOrder();
	}
	// A turn game hands every queued order to the session as soon as the GUI makes it,
	// even while waiting for a bundle. The session sends them at the rate the relay
	// sequences them (one per tick) and lets a later order replace a waiting one for
	// the same flag or building, so a drag or a held key costs no input delay.
	if (turn)
	{
		if (localOrder)
			net->addLocalOrder(std::exchange(localOrder, std::make_shared<NullOrder>()));
		for (auto order = gui.getOrder(); order->getOrderType() != ORDER_NULL; order = gui.getOrder())
			net->addLocalOrder(order);
	}

    const bool localAI=wasReadyLastTick && globalContainer->liveSpectating &&
        gui.game.players[orderPlayer]->ai;
    const auto eligible=observationPlayers(wasReadyLastTick);
    const bool paused=gui.gamePaused || globalContainer->replaying;
    // After startup, the completed world's snapshot was published before pacing.
    // AI polling and delivery remain at their original logical deadline.
    const auto scheduled=gui.game.deliverAIOrders(eligible,paused);
    for(const auto& [actor,order]:scheduled) {
        if(localAI && actor==unsigned(orderPlayer)) localOrder=order;
        else net->pushOrder(order,actor,true);
    }
    if(wasReadyLastTick)net->addLocalOrder(localOrder);

	if (wasReadyLastTick)
	{
		PERF_SCOPE_TIME(Replay);
        collectChecksums();
        net->advanceStep();

		if (checksumSidecar)
        {
			// Explicit diagnostic mode retains exhaustive live-world coverage.
            const auto deep=gui.game.checkSum(nullptr,nullptr,nullptr,true);
            checksumSidecar->writeTick(gui.game.stepCounter, deep, gui.game);
            // Explicit verification only: joins private growth and hashes every
            // resource and pending proposal without slowing routine checksums.
            if (!headlessOutput.empty())
                std::ofstream(headlessOutput + "/world.checksums", std::ios::app)
                    << gui.game.stepCounter << ' '
                    << deep << '\n';
        }
	}
	// advanceStep inserts the local order. Measuring earlier leaves a stale
	// waiting flag; replays filter null orders and cannot clear it by executing one.
	gui.game.setWaitingOnMask(net->getWaitingOnMask());
}

// Once tickReady() is true for this tick, commit the tick: validate
// checksums (assert on desync), execute the matched orders, pump the replay
// reader if we're in playback, and advance live simulation. Called only from inside
// the !hardPause branch (or a tick stepped through it), so the original
// !gui.hardPause guard on advancement is implicit here.
void Engine::executeOrdersAndStep(bool readyNow)
{
    const bool wasPaused = gui.gamePaused;
	if (readyNow)
	{
		// A turn session never reports a mismatch here: the relay arbitrates the
		// checksums, and a divergence reaches pumpTurnSession as a reload request
		// or a flagged match. Single player and legacy games keep the dump.
		if (!turn && !net->matchCheckSums())
		{
			std::cout << "Game desychronized." << std::endl;
			gui.game.dumpAllData("glob2.world-desynchronization.dump.txt");
			assert(false);
		}
		else
		{
			// We get all currents orders from the network and execute them:
			for (int i = 0; i < gui.game.gameHeader.getNumberOfPlayers(); i++)
			{
				shared_ptr<Order> order = net->retrieveOrder(i);
				if (!globalContainer->replaying)
				{
                    // Validate the observed incarnation before the execution
                    // boundary records the effective order in replay/dataset.
                    order=gui.game.validateAIOrder(order,unsigned(i));
					gui.executeOrder(order);
				}
				else if (order->getOrderType() == ORDER_PLAYER_QUIT_GAME ||
				         order->getOrderType() == ORDER_PAUSE_GAME)
				{
					gui.executeOrder(order);
				}
			}
			// A match with a pause limit resumes by itself when the seat that paused
			// has used its time, at the same tick on every client and in the verifier.
			if (turn)
				if (auto resume = turn->takeForcedResume())
					gui.executeOrder(resume);
			net->clearTopOrders();
		}
	}

	// Load the replay's orders
	if (globalContainer->replaying)
	{
		assert(globalContainer->replayReader);
		assert(globalContainer->replayReader->isValid());

		while (globalContainer->replayReader->hasMoreOrdersThisStep())
		{
			shared_ptr<Order> order = globalContainer->replayReader->retrieveOrder();

			if (order->getOrderType() != ORDER_PLAYER_QUIT_GAME &&
			    order->getOrderType() != ORDER_PAUSE_GAME &&
			    order->getOrderType() != ORDER_NULL)
			{
				gui.executeOrder(order);
			}
		}

        if (globalContainer->replayReader->isFinished())
        {
            if (!globalContainer->replayReader->isValid()) throw std::ios_base::failure("Replay playback failed");
            flushChecksums();
            globalContainer->replayReader->finishChecksumValidation();
            gui.showEndOfReplayScreen();
		}
	}

	// A resume order opens the following delivery phase at this same tick.
    // Restored AI outputs due now must be delivered before the clock advances.
    const bool advancing = readyNow && !gui.gamePaused && !wasPaused;
    gui.game.finishOrderPhase(advancing);
	// here we do the real work
	if (advancing)
	{
		if (globalContainer->replaying)
		{
			assert(globalContainer->replayReader);
			globalContainer->replayReader->advanceStep();
		}

		gui.game.advanceLiveSimulation(gui.localTeamNo);
		// Hand the tick's notices to the GUI now, also under --nox where
		// gui.step never runs, so the event queue cannot grow unbounded. With a
		// simulation thread the GUI consumes them while the simulation is parked.
		if (!gui.simulationThreaded)
			gui.consumeClientEvents();
		GAGCore::ApplicationHost::simulationAdvanced(gui.game.stepCounter);
	}
}

void Engine::drawFrame(MainLoopState& st, bool everyFrame, const PresentationFrame* scene)
{
    GAGCore::PresentationWorkScope cpuWork(gui.game.map.computeExecutor());
    GAGCore::ApplicationHost::matchFrame(gui.gamePaused);
	const bool renderedFrame = everyFrame || st.nextGuiStep == 0;
	if (renderedFrame)
	{
		// A threaded client records the immutable scene it presents, rather than
		// reading the live simulation's tick or timing from the rendering thread.
		GAGCore::Recording::recorder().matchFrame(scene ? scene->tick : gui.game.stepCounter,
				gui.gamePaused || gui.hardPause, scene ? int(scene->tickInterval) : st.speed);
		CrashCapture::matchTick(scene ? scene->tick : gui.game.stepCounter);
        try
        {
            gui.drawAll(gui.localTeamNo);
            PERF_SCOPE_TIME(Present);
            globalContainer->gfx->nextFrame();
        }
        catch (...)
        {
            globalContainer->gfx->discardFrame();
            throw;
        }
        auto &perf = PerformanceTelemetry::collector();
		PerformanceTelemetry::Scope telemetryTime(PerformanceTelemetry::Id::Stats);
		if (scene && scene->tickTime)
        {
            const auto now = SDL_GetTicks();
            perf.record(PerformanceTelemetry::Id::SceneAge,
                        (now >= scene->tickTime ? now - scene->tickTime : 0) * 1000000ULL);
        }
		// The renderer memory report (GLOB2_RENDER_MEMORY lines), on every renderer:
		// every GLOB2_RENDER_MEMORY_MS milliseconds, else once a second while
		// performance telemetry is written. It walks every live surface, so it
		// stays off otherwise. GLOB2_RENDER_MEMORY_SPRITES=N adds the N sprites
		// holding the most pixels.
		const auto reportRenderMemory = [&]
		{
			static const std::uint64_t requestedInterval = []
			{
				const char *value = std::getenv("GLOB2_RENDER_MEMORY_MS");
				const long milliseconds = value ? std::strtol(value, nullptr, 10) : 0;
				return milliseconds > 0 ? std::uint64_t(milliseconds) * 1000000ULL : 0;
			}();
			static const std::size_t spriteLimit = []
			{
				const char *value = std::getenv("GLOB2_RENDER_MEMORY_SPRITES");
				const long count = value ? std::strtol(value, nullptr, 10) : 0;
				return count > 0 ? std::size_t(count) : std::size_t(0);
			}();
			const std::uint64_t interval = requestedInterval ? requestedInterval : perf.output ? 1000000000ULL : 0;
			if (!interval || globalContainer->runNoX)
				return;
			const auto now = perf.clock();
			if (now - st.renderMemoryReported < interval)
				return;
			st.renderMemoryReported = now;
			std::cout << "GLOB2_RENDER_MEMORY session=" << perf.session << " elapsed_ns=" << now - perf.started << ' '
					  << RenderMemoryReport::fields(gui.renderState()) << '\n';
			if (spriteLimit)
				std::cout << RenderMemoryReport::spriteLines("GLOB2_RENDER_MEMORY_SPRITE", spriteLimit);
			// A stress run may end by terminating the process.
			std::cout << std::flush;
		};
		if (auto *device = globalContainer->gfx->renderDevice())
		{
			GAGCore::GpuTimingResult gpuResult;
			while (device->pollTiming(gpuResult))
				perf.gpuResult(gpuResult.frame, gpuResult.startedNs, gpuResult.durationNs,
							   gpuResult.renderPasses);
			const auto counters = device->telemetry();
			const std::array<std::uint64_t, 16> values{counters.packets,
													   counters.batches,
													   counters.uploadBytes,
													   counters.captureDrops,
													   counters.cpuSubmitNanoseconds,
													   counters.cpuPresentNanoseconds,
													   counters.cpuCaptureNanoseconds,
													   counters.captureLatencyNanoseconds,
													   counters.captureCompletions,
													   0,
													   0,
													   0,
													   0,
													   0,
													   counters.gpuSkipped,
													   counters.gpuInvalid};
			static constexpr PerformanceTelemetry::Id ids[]{
				PerformanceTelemetry::Id::RenderPackets, PerformanceTelemetry::Id::RenderBatches,
				PerformanceTelemetry::Id::RenderUploads, PerformanceTelemetry::Id::CaptureDrops,
				PerformanceTelemetry::Id::DeviceSubmit,  PerformanceTelemetry::Id::DevicePresent,
				PerformanceTelemetry::Id::DeviceCapture, PerformanceTelemetry::Id::CaptureLatency,
				PerformanceTelemetry::Id::CaptureCount};
			const bool sameDevice = perf.renderDevice == reinterpret_cast<std::uintptr_t>(device);
			const bool same = sameDevice && perf.renderGeneration == device->generation();
			if (sameDevice)
				for (unsigned i = 0; i < std::size(ids); ++i)
					if (values[i] >= perf.renderCounters[i])
					{
						const auto delta = values[i] - perf.renderCounters[i];
						perf.record(ids[i], delta);
						perf.window[unsigned(ids[i])].selfComplete = false;
					}
			if (sameDevice)
			{
				if (values[14] > perf.renderCounters[14])
					perf.record(PerformanceTelemetry::Id::GPUSkipped,
								values[14] - perf.renderCounters[14]);
				if (values[15] > perf.renderCounters[15])
					perf.record(PerformanceTelemetry::Id::GPUInvalid,
								values[15] - perf.renderCounters[15]);
			}
			if (!same && perf.renderDevice)
				perf.windowFlags |= PerformanceTelemetry::RendererChanged;
			if (!same && perf.output)
			{
				const auto caps = device->capabilities();
				std::cout << "GLOB2_PERF_RENDERER session=" << perf.session
						  << " elapsed_ns=" << perf.clock() - perf.started << " backend="
						  << GAGCore::rendererBackendName(
								 globalContainer->gfx->backendSwitchStatus().active)
						  << " generation=" << device->generation()
						  << " gpu_timing_available=" << caps.gpuTiming
						  << " asynchronous_capture=" << caps.asynchronousCapture
						  << " max_texture_size=" << caps.maximumTextureSize << '\n';
			}
			perf.renderCounters = values;
			perf.renderDevice = reinterpret_cast<std::uintptr_t>(device);
			perf.renderGeneration = device->generation();
			perf.record(PerformanceTelemetry::Id::RenderMemory, counters.resourceBytes);
			reportRenderMemory();
		}
		else
		{
			if (perf.renderDevice)
			{
				perf.windowFlags |= PerformanceTelemetry::RendererChanged;
				perf.renderDevice = 0;
			}
			// Without a device the renderer's own tracked bytes are the gauge.
			if (!globalContainer->runNoX)
			{
				perf.record(PerformanceTelemetry::Id::RenderMemory,
							RenderMemoryReport::trackedGpuBytes(gui.renderState()));
				reportRenderMemory();
			}
		}
		if (globalContainer->gfx->presentedDeviceFrame())
		{
			const auto displayedTick = scene ? scene->tick : gui.game.stepCounter;
			if (perf.displayedSceneTick == displayedTick)
				perf.record(PerformanceTelemetry::Id::SceneReused, 1);
			perf.displayedSceneTick = displayedTick;
			if (perf.lastPresentation && perf.clock() - perf.lastPresentation > 2000000000ULL)
				perf.windowFlags |= PerformanceTelemetry::PresentationGap;
			perf.presented();
			// O(1): the step-down's slow-frame ring. Fast-forward presets skip
			// frames on purpose, so only normal-cadence drawing counts.
			if (globalContainer->settings.getGameSpeedRenderInterval() <= 1)
				DeviceAdaptation::framePresented();
			if (DeviceAdaptation::session().takeNotice())
				gui.addNotice(Toolkit::getStringTable()->getString("[artwork stepped down notice]"));
		}
		else
			perf.record(PerformanceTelemetry::Id::RenderDeferred, 1);
	}

}

std::vector<unsigned> Engine::observationPlayers(bool wasReadyLastTick) const
{
    const int orderPlayer=globalContainer->liveSpectating ? 0 : gui.localPlayer;
    const bool localAI=wasReadyLastTick && globalContainer->liveSpectating &&
        gui.game.players[orderPlayer]->ai;
    std::vector<unsigned> eligible;
    for(int i=0;i<gui.game.gameHeader.getNumberOfPlayers();++i)
        if(gui.game.players[i]->ai && ((localAI && i==orderPlayer) ||
            (!(globalContainer->liveSpectating && i==orderPlayer) && !net->orderReceived(i))))
        {
            if (eligible.empty()) eligible.reserve(gui.game.gameHeader.getNumberOfPlayers());
            eligible.push_back(unsigned(i));
        }
    return eligible;
}

SimulationSnapshot::Handle Engine::establishObservation(bool present)
{
    OwnerTickProfile::Scope ownerObservation(OwnerTickProfile::Phase::Observation);
    SimulationSnapshot::CaptureOptions options;
    // Capture the requested graphical payload even while scene preparation is
    // busy. A later extraction must use this frozen observation, never live state.
    if (!globalContainer->runNoX) {
        // A paused camera/panel toggle must never consult a newer live world.
        // Frozen history/display storage shares its immutable backing buffers.
        options = {.presentation=true, .history=true, .telemetry=true,
            .entityDiagnostics=true, .annotations=true};
    }
    if (diagnostics) options.include(diagnostics->captureOptions(gui.game.stepCounter));
    const bool paused=gui.gamePaused || gui.hardPause;
    if (!checksumPipeline) checksumPipeline=std::make_unique<SimulationChecksum::Pipeline>(gui.game.map.computeExecutor());
    checksumPipeline->synchronizeWorld(gui.game.map.identity());
    // Retire due leases before the owner acquires its next pooled buffers.
    // Reconfigured serial fallback also releases its inputs before capture.
    collectChecksums();
    const auto world=[&] {
        OwnerTickProfile::Scope ownerCapture(OwnerTickProfile::Phase::CaptureWorld);
		PERF_SCOPE_TIME(CaptureWorld);
		return gui.game.observeCompletedWorld(options);
    }();
    if(warriorTactics) warriorTactics->capture(world);
    {
        OwnerTickProfile::Scope ownerSubmit(OwnerTickProfile::Phase::SubmitChecksum);
        checksumPipeline->submit(world,turn ? turn->turn().executedTick() : world.tick,routineMapChecksums());
    }
    if (globalContainer->replayWriter)
        globalContainer->replayWriter->enableDeferredChecksums([this] { flushChecksums(); });
    if (globalContainer->replayReader) globalContainer->replayReader->enableDeferredChecksums();
    // Presentation follows the retained owner's identity, not the inspection
    // cache revision that live entity helpers may invalidate during orders.
    const bool worldAdvanced=!retainedPresentation || retainedPresentation->world.tick!=world.tick
        || retainedPresentation->world.observationRevision!=world.observationRevision;
    const auto presentation=present ? admitPresentation(worldAdvanced) : std::optional<SceneRequest>{};
    {
        OwnerTickProfile::Scope ownerAI(OwnerTickProfile::Phase::AdmitAI);
		PERF_SCOPE_TIME(AIAdmission);
		gui.game.admitAIOrders(observationPlayers(session ? session->wasReadyLastTick : true),
            paused || globalContainer->replaying, diagnostics, world);
    }
    if (presentation) publishPresentation(world,*presentation);
    return world;
}

bool Engine::routineMapChecksums() const
{
    return sessionMapChecksums;
}

void Engine::collectChecksums(bool flush)
{
    OwnerTickProfile::Scope ownerChecksums(OwnerTickProfile::Phase::CollectChecksums);
    if (!checksumPipeline) return;
    const auto now=turn ? turn->turn().executedTick() : gui.game.stepCounter;
    for (const auto& result:checksumPipeline->collect(now,flush,gui.game.stepCounter)) {
        latestChecksum=result.sample;
        if (net) net->publishChecksum(result.sample);
        const ChecksumSample worldSample{result.worldTick,result.sample.value};
        if (globalContainer->replayWriter) globalContainer->replayWriter->publishChecksum(worldSample);
        if (globalContainer->replayReader) globalContainer->replayReader->publishChecksum(worldSample);
        if (!headlessOutput.empty() && checksumSidecar)
            std::ofstream(headlessOutput+"/snapshot.checksums",std::ios::app)
                <<result.sample.sourceTick<<' '<<result.worldTick<<' '<<result.sample.value<<'\n';
    }
}
void Engine::flushChecksums()
{
    if (!checksumPipeline || !net) return;
    checksumPipeline->synchronizeWorld(gui.game.map.identity());
    collectChecksums(true);
    // The normal stop path may leave its terminal completed world unobserved.
    const auto& world=gui.game.observeCompletedWorld();
    if(warriorTactics) warriorTactics->capture(world);
    checksumPipeline->submit(world,turn ? turn->turn().executedTick() : world.tick,routineMapChecksums());
    collectChecksums(true);
}

std::optional<SceneRequest> Engine::admitPresentation(bool worldAdvanced)
{
    if (globalContainer->runNoX) return {};
    auto request=runner ? runner->admitPresentation(worldAdvanced) : std::optional<SceneRequest>{};
    if (!runner) {
        if (!serialPresentation) serialPresentation=std::make_unique<ScenePreparation>(gui.game.map.computeExecutor());
        if (serialPresentation->readyToCapture()) request=gui.sceneRequest();
    }
    if (request) gui.stampPresentationRequest(*request);
    return request;
}
void Engine::publishPresentation(const SimulationSnapshot::Handle& world,SceneRequest request)
{
    retainedPresentation=SceneExtractor::inputs(world,request);
    if (runner) runner->publishPresentation(retainedPresentation->world,std::move(request));
    else serialPresentation->submit(retainedPresentation);
}

void Engine::refreshRetainedPresentation()
{
    if (!retainedPresentation) return;
    // If preparation overlapped a tick, leave the slot free for the next fresh
    // boundary. Continuous camera input must not keep resubmitting that old world.
    if (retainedPresentation->world.tick!=gui.game.stepCounter) return;
    auto request=admitPresentation();
    if (!request) return;
    // A view-only change uses the exact clock and order revision associated
    // with the retained world, including while the simulation is pacing.
    request->tickTime=retainedPresentation->request.tickTime;
    request->tickInterval=retainedPresentation->request.tickInterval;
    if (*request==retainedPresentation->request) return;
    const auto& world=gui.game.observation();
    if (world.tick!=retainedPresentation->world.tick
        || world.observationRevision!=retainedPresentation->world.observationRevision) return;
    if (!world.supportsPresentation(SceneExtractor::captureOptions(*request))) return;
    publishPresentation(world,*request);
}

void Engine::drawSession(bool everyFrame)
{
    if (!session) throw std::logic_error("No active engine session");
    if (diagnostics && diagnostics->pending())
    {
        diagnostics->drain();
    }
    if (globalContainer->runNoX) return;
    if (!runner)
    {
        refreshRetainedPresentation();
        if (!serialPresentation)
            serialPresentation=std::make_unique<ScenePreparation>(gui.game.map.computeExecutor());
        bool changed=false;
        const auto* scene=serialPresentation->acquire(&changed);
        if (!scene || (turn && !changed)) return;
        gui.setPublishedScene(scene);
        drawFrame(*session, turn || everyFrame, scene);
        return;
    }
    // Threaded: draw the newest scene the simulation published, every frame.
    const PresentationFrame *scene = runner->acquireScene();
    if (!scene)
        return;
    gui.setPublishedScene(scene);
    drawFrame(*session, true, scene);
}

bool Engine::startSimulationThread(Uint64 now)
{
    if (!session) throw std::logic_error("No active engine session");
    if (runner) return true;
    // Headless sessions run serially unless GLOB2_SIM_THREAD (a test switch for
    // simulation-equivalence checks) asks for the simulation thread.
    // GLOB2_SIM_THREAD=0 keeps any session serial, for tests that count frames
    // against a scripted host clock.
    const char* simThread = std::getenv("GLOB2_SIM_THREAD");
    if (simThread && std::string(simThread) == "0") return false;
    if (globalContainer->runNoX && !simThread) return false;
    // Turn games stay serial: the relay connection is polled between steps on the
    // main thread (pollTurnSession), where the connection panel also reads it.
    if (turn) return false;
    publishSessionClock(now);
    // Finish the serial producer's lifecycle before changing owner threads.
    // Publish runner first: its new thread immediately routes read-boundary
    // admission through this member and must never create a second producer.
    gui.setPublishedScene(nullptr);
    serialPresentation.reset();
    gui.game.map.computeExecutor().cancelPresentationAndWait();
    runner = std::make_unique<SimulationRunner>(*this);
    gui.simulationThreaded = true;
    if (!runner->start())
    {
        runner.reset();
        gui.simulationThreaded = false;
        return false;
    }
    gui.simulationAccess=[this](const auto& work){runner->withGame(work);};
    return true;
}

void Engine::stopSimulationThread()
{
    serialPresentation.reset();
    gui.setPublishedScene(nullptr);
    if (!runner) {retainedPresentation.reset();gui.game.drainAI();return;}
    runner->stop();
    retainedPresentation.reset();
    gui.simulationAccess={};
    gui.game.drainAI();
    // The simulation's measurements since the last client frame.
    runner->absorbTelemetry(PerformanceTelemetry::collector());
    PerformanceTelemetry::collector().absorb(runner->telemetry);
    runner.reset();
    gui.simulationThreaded = false;
    gui.setPublishedScene(nullptr);
    // Notices published after the last client step.
    gui.consumeClientEvents();
}

void Engine::trackInputDispatch(std::shared_ptr<GAGCore::InputDispatchReceipt> receipt,
								std::size_t first, std::size_t count)
{
	inputDispatches.push_back({std::move(receipt), sessionInput.events().size() + first, count});
}
void Engine::pruneCancelledInput()
{
	for (std::size_t i = 0; i < inputDispatches.size();)
	{
		const auto &tracked = inputDispatches[i];
		if (!tracked.receipt->cancelled || !tracked.receipt->cancelled())
		{
			++i;
			continue;
		}
		const auto first = tracked.first, count = tracked.count;
		sessionInput.erase(first, count);
		tracked.receipt->consumed = 0;
		inputDispatches.erase(inputDispatches.begin() + i);
		for (auto &remaining : inputDispatches)
			if (remaining.first >= first + count)
				remaining.first -= count;
	}
}
void Engine::cancelInputDispatches()
{
	// Retire in reverse order so offsets remain valid, preserving human events.
	for (auto i = inputDispatches.rbegin(); i != inputDispatches.rend(); ++i)
	{
		// Failure before the next event append can retire a future range too.
		if (i->first < sessionInput.events().size())
			sessionInput.erase(i->first,
							   std::min(i->count, sessionInput.events().size() - i->first));
		i->receipt->consumed = 0;
	}
	inputDispatches.clear();
}
void Engine::completeInputDispatches()
{
	for (const auto &tracked : inputDispatches)
		tracked.receipt->consumed = tracked.count;
	inputDispatches.clear();
}
void Engine::dispatchClientInput(const std::vector<SDL_Event> &events)
{
	if (inputDispatches.empty())
	{
		clientStep(events);
		return;
	}
	for (const auto &event : events)
		sessionInput.push_back(event);
	pruneCancelledInput();
	clientStep(sessionInput.events());
	completeInputDispatches();
	sessionInput.clear();
}

bool Engine::threadedClientFrame(Uint64 now, const std::vector<SDL_Event> &events)
{
	if (!runner)
		throw std::logic_error("Simulation thread not running");
	publishSessionClock(now);
	runner->rethrowFailure();
	for (const auto &event : events)
		sessionInput.push_back(event);
	pruneCancelledInput();
	// Selection and hit testing need this world's first immutable view. Preserve
	// early input until it arrives; never fall back to a previous world's PresentationFrame.
	if (!runner->sceneReady())
    {
        const auto* scene=runner->acquireScene();
        if (!scene) return gui.isRunning && !runner->ended();
        gui.setPublishedScene(scene);
    }
    if (gui.isRunning)
    {
        clientStep(sessionInput.events());
        completeInputDispatches();
        sessionInput.clear();
        runner->requestScene(gui.sceneRequest(false));
        absorbSimulationTelemetry();
    }
    runner->rethrowFailure();
    return gui.isRunning && !runner->ended();
}

void Engine::suspendSimulation()
{
    if (runner) runner->suspend();
}

void Engine::resumeSimulation(Uint64 now)
{
    publishSessionClock(now);
    if (runner) runner->resume();
}

void Engine::publishSessionClock(Uint64 now)
{
    sessionClockOffset.store(static_cast<Sint64>(now) - static_cast<Sint64>(SDL_GetTicks()));
}

Uint64 Engine::sessionClock() const
{
    return static_cast<Uint64>(static_cast<Sint64>(SDL_GetTicks()) + sessionClockOffset.load());
}

void Engine::pollTurnSession(Uint64 now)
{
	if (turn && session)
		turn->turn().update(now * 1000);
}

Uint32 Engine::sessionPollDelay(Uint64 now)
{
	const Uint32 delay = sessionDelay(now);
	return turn ? std::min<Uint32>(delay, TURN_POLL_MS) : delay;
}

Uint32 Engine::sessionDelay(Uint64 now)
{
    if (!session) throw std::logic_error("No active engine session");
    // Headless games run uncapped, except turn games: their pace is the relay's
    // (a headless client must not run ahead of the horizon in a busy loop).
    if (globalContainer->runNoX && !turn) return 0;
    auto& st = *session;
	// we compute timing

	const Sint64 currentTime = (static_cast<Sint64>(now) - static_cast<Sint64>(st.startTime)) * 1000000;
	//if we are more than MAX_CATCHUP_MS milliseconds behind where we should be,
	//then truncate it. This is to avoid playing "catchup" for long
	//periods of time if Glob2 received allmost no cpu time
	// A turn session catching up runs uncapped, so the cap does not apply.
	const bool turnCatchingUp = turn && turn->turn().catchingUp();
	if (!turnCatchingUp && (currentTime - st.needToBeTime) > MAX_CATCHUP_MS * 1000000LL)
		st.needToBeTime = currentTime - MAX_CATCHUP_MS * 1000000LL;

	//Any inconsistancies in the delays will be smoothed throughout the following frames,
	const Uint64 remainingNs = std::max<Sint64>(0, st.needToBeTime - currentTime);
	const Uint64 delay = (remainingNs + 999999) / 1000000;

    return delay > 0 ? delay : (!st.wasReadyLastTick ? 1 : 0);
}

// If the GUI requested a clean exit, drain remaining local orders into the
// network layer and flush. Returns true if the engine loop should break.
bool Engine::handleExitRequest()
{
	if (!gui.flushOutgoingAndExit)
		return false;

	shared_ptr<Order> localOrder = gui.getOrder();
	while (localOrder->getOrderType() != ORDER_NULL)
	{
		net->addLocalOrder(localOrder);
		localOrder = gui.getOrder();
	}

	gui.isRunning = false;
	net->flushAllOrders();
	return true;
}

// Print the human-readable end-of-game summary plus a single key=value line
// ("GLOB2_GAME_END ...") that the AI-trainer pipeline and external test
// drivers scrape from stdout. Caller checks automaticEndingGame.
void Engine::printAutomaticEndingSummary()
{
	int time = gui.game.stepCounter;
	int seconds = (time / GAME_TICKS_PER_SECOND) % 60;
	int minutes = (time / GAME_TICKS_PER_SECOND) / 60;
	std::cout << "automaticEndingGame ended: " << time << " ticks, " << minutes << " minutes, " << seconds << " seconds" << std::endl;

	// Machine-parseable summary line for the AI-trainer pipeline (and any
	// external driver scraping headless output). One line, key=value pairs,
	// space-separated. Winner is the first team with hasWon set, else
	// WINNER_TEAM_NONE (timeout / no winner).
	int winnerTeam = WINNER_TEAM_NONE;
	for (int t = 0; t < gui.game.mapHeader.getNumberOfTeams(); t++)
	{
		if (gui.game.teams[t] && gui.game.teams[t]->hasWon)
		{
			winnerTeam = t;
			break;
		}
	}
	Uint32 orders = globalContainer->replayWriter
		? globalContainer->replayWriter->getOrderCount() : 0;
	std::cout << "GLOB2_GAME_END ticks=" << time
		<< " winner_team=" << winnerTeam
		<< " seed=" << gui.game.gameHeader.getRandomSeed()
		<< " map=\"" << gui.game.mapHeader.getMapName() << "\""
		<< " orders=" << orders
		<< " players=";
	for (int p = 0; p < gui.game.gameHeader.getNumberOfPlayers(); p++)
	{
		const BasePlayer& bp = gui.game.gameHeader.getBasePlayer(p);
		if (p > 0) std::cout << ",";
		std::cout << "team" << bp.teamNumber << ":";
		if (bp.type == BasePlayer::P_LOCAL)
			std::cout << "local";
		else if (bp.type == BasePlayer::P_IP)
			std::cout << "ip";
		else if (bp.type >= BasePlayer::P_AI)
			std::cout << AINames::getAIText(BasePlayer::implementationIdFromPlayerType(bp.type));
		else
			std::cout << "none";
	}
	std::cout << std::endl;

	// Optional per-team economic/military timeline for AI debugging. Gated by
	// GLOB2_TEAM_TIMELINE so normal headless runs are unaffected. Dumps the
	// 512-tick EndOfGameStat history (units/buildings/prestige/hp/atk/def) plus
	// a final detailed snapshot (workers/explorers/warriors, food state, and a
	// per-building-type count) for every team, so two AIs' trajectories can be
	// compared side by side after a single game.
	if (getenv("GLOB2_TEAM_TIMELINE"))
		printTeamTimeline();

	// Optional per-team outcome lines for tooling (tools/map_fairness_tournament.py): who won or
	// lost, when each team was eliminated, where it started and what it had left. Reads state
	// only, and is gated by GLOB2_TEAM_RESULTS so normal headless output is unchanged.
	if (getenv("GLOB2_TEAM_RESULTS"))
		printTeamResults();
}

void Engine::trackTeamEliminations()
{
	const int nbTeams = gui.game.mapHeader.getNumberOfTeams();
	if ((int)teamEliminatedTick.size() != nbTeams)
		teamEliminatedTick.assign(nbTeams, -1);
	for (int t = 0; t < nbTeams; t++)
	{
		const Team* team = gui.game.teams[t];
		// stepCounter already counts the step that cleared isAlive, like GLOB2_GAME_END's ticks.
		if (team && !team->isAlive && teamEliminatedTick[t] < 0)
			teamEliminatedTick[t] = (Sint32)gui.game.stepCounter;
	}
}

void Engine::printTeamResults()
{
	trackTeamEliminations();
	Game& game = gui.game;
	for (int t = 0; t < game.mapHeader.getNumberOfTeams(); t++)
	{
		const Team* team = game.teams[t];
		if (!team)
			continue;
		int units = 0, workers = 0, explorers = 0, warriors = 0, buildings = 0, sites = 0;
		for (const Unit* unit : team->liveUnits.entries())
		{
			units++;
			workers += unit->typeNum == WORKER;
			explorers += unit->typeNum == EXPLORER;
			warriors += unit->typeNum == WARRIOR;
		}
		for (const Building* building : team->liveBuildings.entries())
		{
			if (building->type->isVirtual)
				continue;
			if (building->type->isBuildingSite)
				sites++;
			else
				buildings++;
		}
		std::cout << "GLOB2_TEAM_RESULT team=" << t
			<< " result=" << (team->hasWon ? "won" : team->hasLost ? "lost" : "undecided")
			<< " alive=" << (team->isAlive ? 1 : 0)
			<< " eliminated_tick=" << teamEliminatedTick[t]
			<< " start=" << team->startPosX << "," << team->startPosY
			<< " prestige=" << team->prestige
			<< " units=" << units
			<< " workers=" << workers
			<< " explorers=" << explorers
			<< " warriors=" << warriors
			<< " buildings=" << buildings
			<< " sites=" << sites
			<< std::endl;
	}
}

// Per-team timeline dump (see GLOB2_TEAM_TIMELINE in printAutomaticEndingSummary).
void Engine::printTeamTimeline()
{
	PERF_SCOPE_TIME(Output);
	Game& game = gui.game;
	const int nbTeams = game.mapHeader.getNumberOfTeams();

	// Map team number -> AI label from the game header.
	std::vector<std::string> aiLabel(nbTeams, "?");
	for (int p = 0; p < game.gameHeader.getNumberOfPlayers(); p++)
	{
		const BasePlayer& bp = game.gameHeader.getBasePlayer(p);
		if (bp.teamNumber < 0 || bp.teamNumber >= nbTeams)
			continue;
		if (bp.type >= BasePlayer::P_AI)
			aiLabel[bp.teamNumber] = AINames::getAIText(BasePlayer::implementationIdFromPlayerType(bp.type));
		else if (bp.type == BasePlayer::P_LOCAL)
			aiLabel[bp.teamNumber] = "local";
	}

	for (int t = 0; t < nbTeams; t++)
	{
		Team* team = game.teams[t];
		if (!team)
			continue;
		const std::vector<EndOfGameStat>& hist = team->stats.getEndOfGameStats();
		std::cout << "GLOB2_TIMELINE team=" << t << " ai=" << aiLabel[t]
			<< " result=" << (team->hasWon ? "won" : team->hasLost ? "lost" : "alive")
			<< " samples=" << hist.size() << std::endl;
		const std::vector<PrestigeNeededSample>& needed = team->stats.getPrestigeNeededHistory();
		const std::vector<PrestigeNeededSample>& lead = team->stats.getPrestigeLeadHistory();
		size_t nextNeeded = 0, nextLead = 0;
		for (size_t i = 0; i < hist.size(); i++)
		{
			const EndOfGameStat& s = hist[i];
			const Uint32 tick = Uint32(i * (END_OF_GAME_STAT_INTERVAL_MASK + 1));
			while (nextNeeded < needed.size() && needed[nextNeeded].tick < tick)
				++nextNeeded;
			while (nextLead < lead.size() && lead[nextLead].tick < tick)
				++nextLead;
			std::cout << "GLOB2_TL team=" << t
				<< " tick=" << tick
				<< " units=" << s.value[EndOfGameStat::TYPE_UNITS]
				<< " bld=" << s.value[EndOfGameStat::TYPE_BUILDINGS]
				<< " prestige=" << s.value[EndOfGameStat::TYPE_PRESTIGE]
				<< " hp=" << s.value[EndOfGameStat::TYPE_HP]
				<< " atk=" << s.value[EndOfGameStat::TYPE_ATTACK]
				<< " def=" << s.value[EndOfGameStat::TYPE_DEFENSE];
			// Only recorded while prestige can end the game.
			if (nextNeeded < needed.size() && needed[nextNeeded].tick == tick)
				std::cout << " prestigeNeeded=" << needed[nextNeeded].value;
			if (nextLead < lead.size() && lead[nextLead].tick == tick)
				std::cout << " prestigeLead=" << lead[nextLead].value;
			std::cout << std::endl;
		}

		team->stats.printMeasurements(t, true);
		AITelemetry::capture(team, false, true, true);
		// Final detailed snapshot: composition + food economy + building mix.
		const TeamStat* fin = std::as_const(team->stats).getLatestStat();
		std::cout << "GLOB2_FINAL team=" << t
			<< " workers=" << fin->numberUnitPerType[WORKER]
			<< " explorers=" << fin->numberUnitPerType[EXPLORER]
			<< " warriors=" << fin->numberUnitPerType[WARRIOR]
			<< " food=" << fin->totalFood << "/" << fin->totalFoodCapacity
			<< " fooded=" << fin->totalUnitFooded << "/" << fin->totalUnitFoodable
			<< " foodCritical=" << fin->needFoodCritical
			<< " needFood=" << fin->needFood
			<< " bld:";
		for (int b = 0; b < IntBuildingType::NB_BUILDING; b++)
		{
			if (fin->numberBuildingPerType[b] == 0)
				continue;
			std::cout << " " << IntBuildingType::typeFromShortNumber(b)
				<< "=" << fin->numberBuildingPerType[b];
		}
		std::cout << std::endl;
	}
}

// Finish writing the last autosave, close cross-replay debug sinks (sidecar,
// dataset) and tear down the network session. The Engine itself
// stays alive for a possible reload.
void Engine::teardownSession()
{
	gui.hiveCards.reset();
	gui.localHive.reset();
	// Complete private jobs before session-owned telemetry/diagnostic sinks
    // close. Logical deadlines and queued commands remain game-owned.
    flushChecksums();
    gui.game.drainAI();
    gui.waitForAutosave();
	// Retire outstanding computation before final statistics, even when no
	// optional diagnostics/export is enabled. Joining does not publish future
	// simulation outcomes; their owning pipelines retain their result buffers.
	auto &executor = gui.game.map.computeExecutor();
	executor.setWorkerOnly({});
	executor.cancelPresentationAndWait();
	if (executor.telemetryMode() == ComputeTelemetryMode::Trace)
	{
		gui.game.map.routing().finishGradientPipeline({JoinReason::Teardown, ComputeTelemetry::NoTick});
		gui.game.map.finishResourceGrowth({JoinReason::Teardown, ComputeTelemetry::NoTick});
	}
	executor.joinAll({JoinReason::Teardown, ComputeTelemetry::NoTick});
	if (std::getenv("GLOB2_TEAM_TIMELINE")) {
        std::cout << "GLOB2_COMPUTE_SUMMARY ";
        ComputeTelemetry::writeJson(std::cout, executor.telemetrySnapshot(executor.telemetryMode() == ComputeTelemetryMode::Trace));
        std::cout << std::endl;
    }

	if (checksumSidecar)
	{
		if (!checksumSidecar->close())
			std::cerr << "GLOB2_CHECKSUM_SIDECAR: a sidecar write or close failed; "
				"the truncated .checksums file has been deleted" << std::endl;
		checksumSidecar.reset();
	}

	if (globalContainer->datasetWriter)
	{
		globalContainer->datasetWriter->close();
		globalContainer->datasetWriter.reset();
	}

	leaveTurnMatch();
	gui.connectionOverlay.reset();
    exportTurnTelemetry();
    checksumPipeline.reset();
    turn = nullptr;
	turnMatch.reset();
	net.reset();
}

void Engine::leaveTurnMatch()
{
	if (!turn)
		return;
	Turn::TurnSession& session = turn->turn();
	if (session.state() == Turn::TurnSession::State::Ended || session.state() == Turn::TurnSession::State::Rejected)
		return;
	// GameFinished means the game itself is decided (the relay may then end the match
	// as soon as nobody is connected): the end condition fired, or this colony won. A
	// colony that lost while others play on leaves like any other player.
	const bool finished = gui.game.isGameEnded || gui.game.totalPrestigeReached ||
		(gui.localTeamNo >= 0 && gui.localTeamNo < gui.game.mapHeader.getNumberOfTeams() &&
		 gui.game.teams[gui.localTeamNo] && gui.game.teams[gui.localTeamNo]->hasWon);
	session.quit(finished ? Turn::QuitReason::GameFinished : Turn::QuitReason::PlayerQuit);
}

void Engine::pumpTurnSession(Uint64 now)
{
	if (!turn)
		return;
	Turn::TurnSession& session = turn->turn();
	turnNowMicros = now * 1000;
	session.update(now * 1000);
	printTurnTelemetrySamples();
	if (session.needsReload())
		reloadTurnInitialState();
	if (session.desyncFlagged() && turnMatch && !turnMatch->flagReported)
	{
		turnMatch->flagReported = true;
		std::cerr << "Turn session: the relay flagged a desynchronization at or before tick "
			<< session.executedTick() << "; the match result will be decided by verification" << std::endl;
	}
	if (session.state() == Turn::TurnSession::State::Rejected)
	{
		std::cerr << "Turn session: the relay refused this client (reason "
			<< static_cast<int>(session.rejectReason()) << "); leaving the game" << std::endl;
		gui.isRunning = false;
	}
}

void Engine::reloadTurnInitialState()
{
    // Finish the old recording before replacing its world and executor inputs.
    flushChecksums();
    if (globalContainer->replayWriter) globalContainer->replayWriter->finish();
    checksumPipeline.reset(); latestChecksum.reset();
    serialPresentation.reset();
    retainedPresentation.reset();
    gui.setPublishedScene(nullptr);
	assert(turn && turnMatch);
	TurnMatchState& state = *turnMatch;
	const auto started = std::chrono::steady_clock::now();
    MapRenderState appearance;
    gui.swapColonyAppearance(appearance);
	if (!gui.loadFromHeaders(state.map, state.header, true, true, false, state.mapFile))
	{
		std::cerr << "Turn session: cannot reload the initial game state" << std::endl;
		gui.isRunning = false;
		return;
	}
	gui.swapColonyAppearance(appearance);
	globalContainer->liveSpectating = false;
	gui.localPlayer = state.localPlayer;
	gui.localTeamNo = state.localTeam;
	gui.game.clearingUncontrolledTeams();
	finalAdjustments();
	gui.localPlayer = state.localPlayer;
	gui.localTeamNo = state.localTeam;
	if (globalContainer->replayWriter)
	{
		// The replay restarts with the state it now describes.
        auto writer = std::make_unique<ReplayWriter>();
        writer->setSaveObserver(globalContainer->replayWriter->getSaveObserver());
        globalContainer->replayWriter = std::move(writer);
		gui.startReplay(*globalContainer->replayWriter, state.replayPath);
	}
	if (checksumSidecar)
	{
		checksumSidecar->close();
		checksumSidecar = std::make_unique<ChecksumSidecarWriter>();
		if (!checksumSidecar->open(state.replayPath, gui.game))
			checksumSidecar.reset();
	}
	if (!globalContainer->structuredHeadless || turn)
		{
            gui.game.map.configureCompute(globalContainer->resourcePlan.computeParticipants);
            if (gui.game.map.computeExecutor().telemetryMode() != globalContainer->computeTelemetry)
                gui.game.map.computeExecutor().configureTelemetry(globalContainer->computeTelemetry);
        }
	teamEliminatedTick.clear();
	if (session)
		session->wasReadyLastTick = true;
	turn->resetOrderAudit();
	turn->turn().telemetry().reloadLoad(static_cast<std::uint64_t>(
		std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count()));
	turn->turn().reloadDone();
    // Reload clears the old observation. Reset the turn queues first so AI
    // eligibility belongs to the restored tick before admitting its work.
    establishObservation(!globalContainer->runNoX);
	std::cerr << "Turn session: reloaded the initial state in "
		<< std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()
		<< " ms; fast-forwarding" << std::endl;
}

// Body of the outer "play one game and possibly load another" loop in run().
// On entry: the game has been initialised (initGame) and audio/cursor set up.
// On exit: doRunOnceAgain==true means run() should call this again
// (e.g. user picked a save during play); false means run() returns.
//
// Phases of one main-loop iteration:
//   1. updateTickSpeedAndDrawCadence - choose this tick's interval + draw cadence
//   2. pollAutomaticEndingConditions - headless end-condition tripwire
//   3. gui.step                   - GUI input (skipped under --nox / off-cadence)
//   4. gatherAndAdvanceOrders     - push local+AI orders, advance net (if prev tick committed)
//   5. (gate flip) readyNow = net->tickReady()
//   6. executeOrdersAndStep       - run matched orders, replay reader, advance live simulation
//   7. automatic-ending step-count check
//   8. drawSession / sessionDelay  - draw, gameplay capture, host pacing
//   9. handleExitRequest           - drain on exit request
//
// Track order readiness separately for the previous and current ticks.
void Engine::beginSession(Uint64 now)
{
    if (session) throw std::logic_error("Engine session is already active");
	if (PerformanceTelemetry::collector().history)
		PerformanceTelemetry::collector().reset();
	if (!net) throw std::logic_error("Engine session requires an initialized game");
	if (!globalContainer->structuredHeadless || turn)
		{
            globalContainer->configureExecutionResources();
            gui.game.map.configureCompute(globalContainer->resourcePlan.computeParticipants);
            if (gui.game.map.computeExecutor().telemetryMode() != globalContainer->computeTelemetry)
                gui.game.map.computeExecutor().configureTelemetry(globalContainer->computeTelemetry);
        }
    else
        // Structured runners configure their executor before session entry.
        // Preserve the existing backend setup for those runners and harnesses.
        globalContainer->configureGradientBackend();
    sessionEndingTarget = globalContainer->automaticEndingSteps;
    MainLoopState st{};
    st.adjustableGameSpeed = gui.canChangeGameSpeed();
    st.speedNs = st.adjustableGameSpeed ? globalContainer->settings.getGameSpeedStepDurationNs() : GAME_TICK_NS;
    st.speed = st.speedNs == 0 ? 0 : std::max(1, int(st.speedNs / 1000000ULL));
    st.wasReadyLastTick = true;
    st.nextGuiStep = 1;
    st.startTime = now;
    teamEliminatedTick.clear();
    session = st;
#if !defined(__EMSCRIPTEN__) && GLOB2_HAS_HIVE
	if (!turn && !globalContainer->replaying && !globalContainer->liveSpectating &&
		!gui.game.gameHeader.hasNetworkPlayer() &&
		gui.localPlayer >= 0 && gui.localPlayer < gui.game.gameHeader.getNumberOfPlayers() &&
		gui.game.players[gui.localPlayer] &&
		gui.game.players[gui.localPlayer]->type == BasePlayer::P_LOCAL &&
		!gui.game.players[gui.localPlayer]->ai)
		gui.localHive = std::make_shared<Hive::LocalCommander>(gui);
#endif
	automaticGameStartTick = now;
	if (!globalContainer->runNoX)
		GAGCore::Recording::recorder().beginMatch(
			globalContainer->replaying ? "replay" : (turn ? "multiplayer" : "single_player"),
			gui.game.mapHeader.getMapName(), gui.localTeamNo, gui.game.stepCounter);
	auto &perf = PerformanceTelemetry::collector();
	if (!perf.enabled && !perf.started)
		perf.reset();
	if (perf.output)
	{
		std::ostringstream metadata;
		metadata << "version=" << VERSION_MINOR << " platform=" << std::quoted(SDL_GetPlatform())
				 << " map_w=" << gui.game.map.getW() << " map_h=" << gui.game.map.getH()
				 << " players=" << gui.game.gameHeader.getNumberOfPlayers()
				 << " teams=" << gui.game.mapHeader.getNumberOfTeams() << " renderer="
				 << (globalContainer->runNoX ? "headless"
					 : GAGCore::rendererBackendName(globalContainer->gfx->backendSwitchStatus().active))
				 << " width=" << (globalContainer->runNoX ? 0 : globalContainer->gfx->getW())
				 << " height=" << (globalContainer->runNoX ? 0 : globalContainer->gfx->getH());
#ifdef __VERSION__
		metadata << " compiler=" << std::quoted(__VERSION__);
#else
		metadata << " compiler=unknown";
#endif
		metadata << " pointer_bits=" << sizeof(void *) * 8
				 << " compute_participants=" << globalContainer->resourcePlan.computeParticipants
				 << " hardware_threads_hint=" << std::thread::hardware_concurrency();
		if (const char *label = std::getenv("GLOB2_PERF_BUILD_LABEL"))
			metadata << " build=" << std::quoted(label);
		perf.describe(metadata.str());
	}
	printTurnTelemetrySession();
	if (!globalContainer->runNoX)
		DeviceAdaptation::matchStarted();
	// Establish loaded-session coverage before a simulation thread can publish.
	configureSessionTelemetry(*session, perf);
	establishObservation(!globalContainer->runNoX);

}

bool Engine::stepSession(Uint64 now)
{
    GAGCore::EventQueue events;
    SDL_Event event;
    if (!globalContainer->runNoX)
        while (SDL_PollEvent(&event)) events.push_back(event);
    return stepSession(now, events.events());
}

bool Engine::stepSession(Uint64 now, const std::vector<SDL_Event>& events)
{
    return guardedSessionStep(*this, [&] { return stepSessionImpl(now, events); });
}

void Engine::abortSession() noexcept
{
    try { stopSimulationThread(); } catch (...) {}
    gui.isRunning = false;
    gui.toLoadGameFileName.clear();
    try
    {
        // The session has failed: join and discard pending AI decisions rather
        // than draining their results again during teardown or destruction.
        gui.game.clearAI();
        teardownSession();
    }
    catch (...)
    {
        std::cerr << "Failure while closing game resources; session cannot continue\n";
        checksumPipeline.reset();
        turn=nullptr; turnMatch.reset();
        net.reset();
        checksumSidecar.reset();
        globalContainer->datasetWriter.reset();
    }
    if (diagnostics) diagnostics->drain();
    session.reset();
    cancelInputDispatches();
    sessionInput.clear();
    globalContainer->replayWriter.reset();
    PerformanceTelemetry::collector().reset();
}

bool Engine::stepSessionImpl(Uint64 now, const std::vector<SDL_Event>& events)
{
    if (!session) throw std::logic_error("No active engine session");
    if (!gui.isRunning) return false;
    auto& st = *session;
    turnDrawPending = true;
    --st.nextGuiStep;
    for (const auto &event : events) sessionInput.push_back(event);
    pruneCancelledInput();
    return advanceSession(now, [&] {
        if (!globalContainer->runNoX && st.nextGuiStep == 0) {
            // Touch event timestamps use SDL time, which keeps advancing while
            // the session clock is suspended in the background.
            gui.step(sessionInput.events(), SDL_GetTicks());
            completeInputDispatches();
            sessionInput.clear();
        }
    }, true);
}

bool Engine::simulationStep(Uint64 now)
{
    if (!session) throw std::logic_error("No active engine session");
    if (!gui.isRunning) return false;
    // The client half runs on the main thread (clientStep), with the simulation parked.
    return advanceSession(now, [] {}, false);
}

bool Engine::presentationPaused() const { return gui.gamePaused || gui.hardPause; }

bool Engine::serialClientFrame(Uint64 now, const std::vector<SDL_Event>& events, Uint32 budget)
{
    return guardedSessionStep(*this, [&]() -> bool {
        if (!session) throw std::logic_error("No active engine session");
        const Uint64 started = SDL_GetTicks();
        dispatchClientInput(events);
        // Apply speed/pause input before deciding whether a tick is due.
        updateTickSpeedAndDrawCadence(*session, now);
        bool advanced = false;
        while (gui.isRunning)
        {
            const Uint64 elapsed = SDL_GetTicks() - started;
            const Uint64 current = now + elapsed;
            // Slow input/layout work must not starve an already due tick.
            if (sessionDelay(current) != 0 || (advanced && elapsed >= budget)) break;
            advanceSession(current, [] {}, false);
            advanced = true;
        }
        return gui.isRunning;
    });
}

void Engine::clientStep(const std::vector<SDL_Event>& events)
{
    if (!session) throw std::logic_error("No active engine session");
#if GLOB2_HAS_HIVE
	if (gui.localHive)
	{
		gui.localHive->update();
		if (!gui.hiveCards && gui.localHive->available() &&
			!gui.localHive->standingOrders().empty() && !globalContainer->runNoX)
		{
			gui.hiveCards = std::make_unique<Hive::Dialog>(gui.localHive);
			gui.hiveCards->attach(*globalContainer->gfx);
		}
		if (gui.hiveCards)
		{
			gui.hiveCards->invalidate();
			gui.hiveCards->update(SDL_GetTicks());
		}
	}
#endif
	// Headless sessions never run the GUI step; they only take the notices.
    if (globalContainer->runNoX)
        gui.consumeClientEvents();
    else
        // Match SDL input timestamps, not the suspendable simulation clock.
        gui.threadedClientStep(events, SDL_GetTicks());
    if (gui.flushOutgoingAndExit)
    {
        const auto exit=[&]{handleExitRequest();};
        if (!gui.parkForClient(exit)) exit();
    }
    // Studio reads controller-private status only after its worker stream ends.
#ifdef __EMSCRIPTEN__
    if (std::getenv("GLOB2_GENERATOR_STUDIO")) {
        GAGCore::ApplicationHost::studioProgress(gui.game.stepCounter, !gui.isRunning || gui.game.isGameEnded, false, "", false, false);
    }
    if (std::getenv("GLOB2_STUDIO_PLAYTEST")) {
        gui.game.drainAI();
        auto &game = gui.game;
        auto *player = game.players[0];
        auto *ai = player && player->ai && player->ai->implementationID == AI::JAVASCRIPT
            ? static_cast<AIJavaScript *>(player->ai->aiImplementation) : nullptr;
        auto *team = game.teams[0];
        GAGCore::ApplicationHost::studioProgress(
            game.stepCounter, !gui.isRunning || game.isGameEnded,
            ai && ai->isDisabled(), ai ? ai->diagnostic() : "",
            team && team->hasWon, team && team->hasLost);
    }
#endif
}

namespace
{
void capturePerformanceWindow(PerformanceTelemetry::Collector &perf, Uint64 tick,
							  ComputeExecutor &executor)
{
	if (tick / 512 == perf.lastTick / 512 && perf.clock() - perf.windowStart < 1000000000ULL)
		return;
	executor.absorbPerformance(perf);
	perf.capture(tick, true);
}
} // namespace
void Engine::configureSessionTelemetry(MainLoopState& st, PerformanceTelemetry::Collector& perf)
{
	const bool paused = gui.gamePaused || gui.hardPause;
	const int renderRatio = paused ? 1
							: (globalContainer->replaying && globalContainer->replayFastForward)
								? REPLAY_FAST_FORWARD_DRAW_RATIO
							: st.adjustableGameSpeed
								? globalContainer->settings.getGameSpeedRenderInterval()
								: 1;
	const auto budget = globalContainer->runNoX ? 0ULL : st.speedNs;
    // Intentional render limiting must not count as a missed presentation budget.
    const int fps = globalContainer->settings.targetRenderFps;
    const auto renderBudget = globalContainer->runNoX || fps == 0 ? 0ULL
        : (1000000000ULL + fps - 1) / fps;
    const auto frameBudget = gui.simulationThreaded ? renderBudget
        : std::max(renderBudget, budget * renderRatio);
	const char *mode = paused                       ? "paused"
					   : globalContainer->runNoX    ? "headless"
					   : globalContainer->replaying ? "replay"
					   : !st.wasReadyLastTick       ? "waiting"
													: "live";
	if (perf.mode != mode || perf.budgetNs != budget || perf.presentationBudgetNs != frameBudget)
		gui.game.map.computeExecutor().absorbPerformance(perf);
	perf.configure(gui.game.stepCounter, budget, frameBudget, mode);
}

void Engine::absorbSimulationTelemetry()
{
	auto &perf = PerformanceTelemetry::collector();
    // Headless runs admit no presentation frames. Their telemetry clock comes
    // from the owner mailbox, without retaining or capturing a render world.
    const auto& scene=gui.drawnScene();
	const auto previousPhase = perf.phase;
	const auto previousBudget = perf.budgetNs;
	const auto tick = runner->absorbTelemetry(perf);
	const auto fps=globalContainer->settings.targetRenderFps;
    const auto frameBudget=globalContainer->runNoX || fps==0 ? 0ULL : (1000000000ULL+fps-1)/fps;
	const auto budget =
		globalContainer->runNoX ? 0ULL : std::uint64_t(scene.tickInterval) * 1000000ULL;
	const char *mode = gui.gamePaused || gui.hardPause  ? "paused"
					   : globalContainer->runNoX        ? "headless"
					   : globalContainer->replaying     ? "replay"
					   : gui.clientEvents.waitingMask() ? "waiting"
														: "live";
	if (perf.mode != mode || perf.budgetNs != budget || perf.presentationBudgetNs != frameBudget)
		gui.game.map.computeExecutor().absorbPerformance(perf);
	perf.configure(tick, budget, frameBudget, mode);
	capturePerformanceWindow(perf, tick, gui.game.map.computeExecutor());
	if (perf.phase != previousPhase || perf.budgetNs != previousBudget)
		runner->configureTelemetry(perf);
}

bool Engine::advanceSession(Uint64 now, const std::function<void()>& clientWork, bool handleExit)
{
    auto& st = *session;
    updateTickSpeedAndDrawCadence(st, now);
    auto &perf = PerformanceTelemetry::collector();
		// Threaded, the main thread configures and captures the session collector
		// after absorbing this thread's window (absorbSimulationTelemetry).
		if (!gui.simulationThreaded)
			configureSessionTelemetry(st, perf);
		PerformanceTelemetry::Scope loopTime(PerformanceTelemetry::Id::Loop);
		PerformanceTelemetry::Scope workTime(PerformanceTelemetry::Id::Work);

    { OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Ending);pollAutomaticEndingConditions(now); }
    { OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Client);clientWork(); }

	const auto advanceTick = gui.game.stepCounter;
	const auto joinCostsBefore = gui.game.map.computeExecutor().requiredJoinCosts();
	static constexpr PerformanceTelemetry::Id tickPhases[]{
		PerformanceTelemetry::Id::Orders,       PerformanceTelemetry::Id::Units,
		PerformanceTelemetry::Id::Buildings,    PerformanceTelemetry::Id::Map,
		PerformanceTelemetry::Id::Stats,        PerformanceTelemetry::Id::AI,
		PerformanceTelemetry::Id::CaptureWorld, PerformanceTelemetry::Id::Replay};
	std::array<std::uint64_t, 8> phaseWallBefore{};
	for (unsigned i = 0; i < 8; ++i)
	{
		phaseWallBefore[i] = perf.window[unsigned(tickPhases[i])].time.total;
	}
	const auto advanceStart = perf.clock();
	{ OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Turn);pumpTurnSession(now); }
    { OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Commander);gui.updateCommander(turn && turn->turn().tickIntervalMicros()!=0); }
    bool readyNow = st.wasReadyLastTick;
    // A hard pause holds the whole order and tick loop; a step budget lets that
    // many ticks through exactly as if unpaused, then holds again.
    const bool stepping = gui.hardPause && !gui.simulationHeld();
    if (!gui.hardPause || stepping) {
        { OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Orders);gatherAndAdvanceOrders(st.wasReadyLastTick); }
        readyNow = net->tickReady();
        const Uint32 tickBefore = gui.game.stepCounter;
        const Sint64 elapsed = static_cast<Sint64>(now - st.startTime) * 1000000;
        const Uint64 lateness =
            st.speedNs && elapsed > st.needToBeTime ? elapsed - st.needToBeTime : 0;
        { OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Step);executeOrdersAndStep(readyNow); }
        if (gui.game.stepCounter != tickBefore)
        {
            observedSimulationLateness.store(lateness, std::memory_order_relaxed);
            perf.record(PerformanceTelemetry::Id::SimulationLateness, lateness);
            OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Statistics);
            gui.recordTick(SDL_GetTicks(), Uint32(st.speed));
            if (stepping) gui.spendHeldStep();
        }
    }
    if (globalContainer->automaticEndingGame && (int)gui.game.stepCounter == sessionEndingTarget) {
        gui.isRunning = false;
        automaticGameEndTick = now;
        flushChecksums();
        printf("nox::gui.game.checkSum() = %08x\n", latestChecksum ? latestChecksum->value : 0);
    }

		if (!headlessOutput.empty() && readyNow)
		{
			OwnerTickProfile::Scope phase(OwnerTickProfile::Phase::Output);
			const auto tick=gui.game.stepCounter;
			if (tick % 256 == 0)
				std::ofstream(headlessOutput + "/progress.jsonl", std::ios::app)
					<< "{\"schema_version\":1,\"tick\":" << tick << "}\n";
			if (headlessSaveInterval > 0 && tick % headlessSaveInterval == 0)
				saveInitialGameStateOrExit(headlessOutput + "/checkpoint-" + std::to_string(tick) + ".game",
					"checkpoint", gui.game.mapHeader.getMapName());
		}

    // A turn game that waited for a late bundle moves its schedule back by up to one
    // tick instead of bursting through the ticks it owes: a bundle that is a little
    // late becomes a little more buffer, which the delay controller drains at up to
    // 5% speed. A longer wait still catches up the rest at once.
    if (turn && readyNow && !st.wasReadyLastTick && !turn->turn().catchingUp())
    {
        const Sint64 late = static_cast<Sint64>(now - st.startTime) * 1000000 - st.needToBeTime;
        if (late > 0) st.needToBeTime += std::min<Sint64>(late, st.speedNs);
    }
    st.wasReadyLastTick = readyNow;
    // A turn game's budget advances only with executed ticks, so frames spent
    // waiting for the relay poll quickly instead of sleeping a whole tick.
    if (turn ? readyNow : !globalContainer->runNoX) st.needToBeTime += st.speedNs;
    if (handleExit) handleExitRequest();
    if (gui.isRunning)
    {
        // Establish the next completed observation before pacing.
        // Its AI/gradient projections are consumed at the next gather without
        // another world copy. Presentation can prepare this completed tick
        // immediately, with the timestamp and receipts belonging to that tick.
        establishObservation(!globalContainer->runNoX);
    }
	const auto advanceEnd = perf.clock();
	if (gui.game.stepCounter != advanceTick)
	{
		const auto duration = advanceEnd - advanceStart;
		// Add the observation directly: a temporary Metric would zero and merge
		// all histogram buckets for a single sample on every advancing tick.
		auto &metric = perf.window[unsigned(PerformanceTelemetry::Id::OwnerAdvance)];
		++metric.calls;
		metric.time.add(duration);
		metric.selfComplete = false;
		const auto tickBudget = globalContainer->runNoX ? 0ULL : st.speedNs;
		if (perf.lastTickBudget != tickBudget)
		{
			perf.tickBudget.streak = perf.totalTickBudget.streak = 0;
			perf.lastTickBudget = tickBudget;
		}
		perf.tickBudget.add(duration, tickBudget);
		perf.totalTickBudget.add(duration, tickBudget);
		const auto costs = gui.game.map.computeExecutor().requiredJoinCosts();
		const auto joins = costs.lock - joinCostsBefore.lock + costs.wait - joinCostsBefore.wait +
						   costs.owner - joinCostsBefore.owner;
		perf.record(PerformanceTelemetry::Id::OutsideJoin, duration - std::min(duration, joins));
		if (costs.wait > joinCostsBefore.wait)
			perf.record(PerformanceTelemetry::Id::TickWaited, 1);
		PerformanceTelemetry::SlowTick slow{advanceTick,
											duration,
											0,
											costs.wait - joinCostsBefore.wait,
											costs.owner - joinCostsBefore.owner,
											costs.lock - joinCostsBefore.lock};
		for (unsigned i = 0; i < 8; ++i)
		{
			slow.phaseWall[i] =
				perf.window[unsigned(tickPhases[i])].time.total - phaseWallBefore[i];
		}
		perf.slowTick(slow);
	}
	workTime.stop();
    loopTime.stop();
	if (!gui.simulationThreaded)
	{
		capturePerformanceWindow(perf, gui.game.stepCounter, gui.game.map.computeExecutor());
	}
	return gui.isRunning;
}

bool Engine::advancePendingSave(const std::vector<SDL_Event>& events)
{
    // The UI may still need to capture a queued manual save. Stop the producer
    // before touching that state, and never resume simulation during teardown.
    stopSimulationThread();
    // Save/retry dialogs share the SDL input clock, just like active gameplay.
    if (inputDispatches.empty()) {
        if (gui.savePending()) gui.step(events, SDL_GetTicks());
    } else {
        for (const auto &event : events) sessionInput.push_back(event);
        pruneCancelledInput();
        if (gui.savePending()) {
            gui.step(sessionInput.events(), SDL_GetTicks());
            completeInputDispatches();
        } else cancelInputDispatches();
        sessionInput.clear();
    }
    return gui.savePending();
}

std::optional<Engine::PendingLoad> Engine::finishSessionForHost()
{
    if (!session) throw std::logic_error("No active engine session");
    stopSimulationThread();
    if (gui.isRunning) throw std::logic_error("Cannot finish a running engine session");
	gui.game.map.computeExecutor().absorbPerformance(PerformanceTelemetry::collector());
	// Capture the partial interval on the owner, after joining it. Results
    // screens only read history. The structured driver does this after writing
    // continuation saves, so a report endpoint cannot change resumed sampling.
    if (!globalContainer->structuredHeadless) gui.game.winProbabilitySyncStep(true);
    if (globalContainer->automaticEndingGame) printAutomaticEndingSummary();
    const auto &scene=gui.drawnScene();
    const auto lesson=scene.world.session ? Tutorial::view(*scene.world.session) : gui.game.mapscript.tutorialView();
    const bool campaign=lesson && lesson->restartMap==gui.toLoadGameFileName;
    teardownSession();
    auto &perf = PerformanceTelemetry::collector();
	gui.game.map.computeExecutor().absorbPerformance(perf);
	// Structured runs may still write their requested final save after run().
	if (!globalContainer->structuredHeadless)
	{
		if (auto *device = globalContainer->gfx ? globalContainer->gfx->renderDevice() : nullptr)
		{
			GAGCore::GpuTimingResult result;
			while (device->pollTiming(result))
				perf.gpuResult(result.frame, result.startedNs, result.durationNs,
							   result.renderPasses);
			if (device->capabilities().gpuTiming)
				perf.record(PerformanceTelemetry::Id::GPUUnresolved, device->pendingTimings());
		}
		perf.capture(gui.game.stepCounter, true, true);
	}

    if (diagnostics) diagnostics->drain();
    session.reset();
    cancelInputDispatches();
    sessionInput.clear();
    const auto filename = std::exchange(gui.toLoadGameFileName, {});
    if (gui.exitGlobCompletely || filename.empty()) return std::nullopt;
    // The outgoing end screen will not be shown; finalize its replay before
    // a cooperative initializer creates the next session's writer.
    globalContainer->replayWriter.reset();
    return PendingLoad{filename, globalContainer->replaying,campaign};
}

bool Engine::finishSession()
{
    const auto request = finishSessionForHost();
    if (!request) return false;
    return (request->replay ? loadReplay(request->filename) : request->campaign ? initCampaign(request->filename) : initCustom(request->filename)) == EE_NO_ERROR;
}

void Engine::beginIntroCover()
{
    // GLOB2_INTRO_COVER=0 opens games without the cover. The browser shell sets it
    // under automation, whose scripted input would otherwise only skip the cover.
    const char *cover = std::getenv("GLOB2_INTRO_COVER");
    if (!globalContainer->runNoX && !(cover && std::strcmp(cover, "0") == 0))
        gui.beginIntroCover(SDL_GetTicks());
}

void Engine::runOneGameSession(bool& doRunOnceAgain)
{
    beginSession(SDL_GetTicks());
    beginIntroCover();
    if (startSimulationThread(SDL_GetTicks()))
    {
        // The simulation runs on its own thread; this thread handles input and draws
        // at the configured render ceiling. Headless runs get here only with the
        // GLOB2_SIM_THREAD test switch and then only take scenes.
        for (;;)
        {
            if (!globalContainer->runNoX) GAGCore::Toolkit::pollAssets();
            GAGCore::EventQueue events;
            if (!globalContainer->runNoX)
            {
                SDL_Event event;
                while (SDL_PollEvent(&event)) events.push_back(event);
            }
            if (!threadedClientFrame(SDL_GetTicks(), events.events()))
                break;
            if (globalContainer->runNoX)
            {
                drawSession();
                // Acquiring releases the old front slot to the producer. Keep
                // telemetry on the newly owned scene, just as drawing does.
                gui.setPublishedScene(runner->acquireScene());
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            else
            {
                if (globalContainer->gfx->beginRenderFrame()) drawSession();
                GAGCore::ApplicationHost::wait(GAGCore::pacedScreenWait(globalContainer->gfx->renderFrameWait()));
            }
        }
        doRunOnceAgain = finishSession();
        return;
    }
    while (gui.isRunning) {
        if (!globalContainer->runNoX) GAGCore::Toolkit::pollAssets();
        stepSession(SDL_GetTicks());
        if (globalContainer->runNoX || globalContainer->gfx->beginRenderFrame()) drawSession();
        if (!globalContainer->runNoX) {
            PerformanceTelemetry::Scope delayTime(waitingOnNetwork()
                ? PerformanceTelemetry::Id::NetworkSleep : PerformanceTelemetry::Id::Sleep);
            Uint32 delay = sessionDelay(SDL_GetTicks());
            // A turn game reads its relay connection while it waits.
            while (turn && delay > TURN_POLL_MS && gui.isRunning)
            {
                GAGCore::ApplicationHost::wait(TURN_POLL_MS);
                pollTurnSession(SDL_GetTicks());
                delay = sessionDelay(SDL_GetTicks());
            }
            GAGCore::ApplicationHost::wait(delay);
        }
    }
    doRunOnceAgain = finishSession();
}

bool Engine::headlessDiagnosticsPending() const { return globalContainer->runNoX && diagnostics && diagnostics->pending(); }
