// SPDX-License-Identifier: GPL-3.0-or-later
#include "CrashCapture.h"
#include <BuildFeatures.h>
#include "app/ClientFeatures.h"
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <PerformanceTelemetry.h>
#include <FileManager.h>
#include <FormatableString.h>

#include "EndGameScreen.h"
#include "Engine.h"
#include "render/scene/Scene.h"
#include "sim/snapshot/SnapshotChecksum.h"
#include "hive/HiveClient.h"
#include "OnlineServices.h"
#include "GameDiagnostics.h"
#include "WarriorTacticsTrace.h"
#include "TurnMatchPresenter.h"
#include "sim/SimulationRunner.h"
#include "sim/presentation/ScenePreparation.h"
#include "EngineTiming.h"
#include "GlobalContainer.h"
#include "GameMemory.h"
#include "render/RenderMemoryReport.h"
#include "OnlineMatch.h"
#include "online/SkinDownloads.h"
#include "online/ReplayAppearance.h"
#include <Toolkit.h>
#include "ReplayWriter.h"
#include "TurnLockstep.h"
#include "SoundMixer.h"

#include <iostream>
#include "Game.h"
#include "Team.h"

// The main view's terrain; the graphic context reports the rest of the renderer.
void Engine::renderMemory(void *engine, PerformanceTelemetry::MemoryTally &tally)
{
	RenderMemoryReport::addTerrainMemory(static_cast<Engine *>(engine)->gui.renderState(), tally);
}

void Engine::gameMemory(void *context, PerformanceTelemetry::MemoryTally &tally)
{
	auto &engine = *static_cast<Engine *>(context);
	if (engine.runner)
		engine.runner->latestGameMemory(tally);
	else
		GameMemory::measure(engine.gui.game, tally);
}

Engine::Engine()
{
	PerformanceTelemetry::collector().reset();
	PerformanceTelemetry::registerMemorySource(renderMemory, this);
	PerformanceTelemetry::registerMemorySource(gameMemory, this);
}

Engine::~Engine()
{
    PerformanceTelemetry::unregisterMemorySource(gameMemory, this);
    PerformanceTelemetry::unregisterMemorySource(renderMemory, this);
    cancelInputDispatches();
    stopSimulationThread();
    CrashCapture::matchEnded();
    // Observers may capture locals destroyed before the Engine during unwinding.
    // Explicit session finalization drains callbacks while their owners are alive.
    if (turn) turn->onChecksum = {};
    PerformanceTelemetry::collector().enabled = false;
	globalContainer->liveSpectating=false;
	if(previousCustomSpeed>=0) {
        globalContainer->settings.gameSpeed=previousCustomSpeed;
        // In-game options may have persisted the temporary match speed.
        globalContainer->settings.save();
    }
	// Closing the window stops every screen without finishing the session: a turn
	// match still says goodbye, and its relay connection lingers until the Quit is
	// written (RelayTransport).
    try { flushChecksums(); } catch (const std::exception& e) { std::cerr<<"Checksum finalization failed: "<<e.what()<<std::endl; }
	try { leaveTurnMatch(); }
	catch (...) {}
	// Finalize the replay of the session this Engine ran, if any.
	// initGame allocated the writer; destroying it (ReplayWriter::finish)
	// writes the NullOrder terminator and flushes the replay file. This must
	// happen after run() returns because the EndGameScreen shown there needs
	// the writer alive to offer "save replay".
    globalContainer->replayWriter.reset();
    checksumPipeline.reset();
}

void Engine::prepareRun()
{
	if (globalContainer->runNoX)
	{
		assert(globalContainer->mix==nullptr);
		printf("nox::game started\n");
		automaticGameStartTick = SDL_GetTicks();
	}
	else
	{
		if (!globalContainer->mix->selectMusicSet(globalContainer->settings.musicSet))
		{
			std::cerr << "Music set unavailable; trying random selection." << std::endl;
			globalContainer->mix->selectMusicSet("");
		}

		// Stop menu music, load game music
		globalContainer->mix->setNextTrack(MusicTrack::InGameDefault, true);
		globalContainer->gfx->cursorManager.setDrawColor(gui.getLocalTeam()->color);
	}

}

void Engine::setOnlineResult(std::shared_ptr<Online::OnlineMatchResult> result)
{
    onlineResult = std::move(result);
    if (onlineResult)
    {
        gui.networkMatch.online = true;
#if GLOB2_HAS_HIVE && GLOB2_HAS_ONLINE
        if constexpr (ClientFeatures::Commander)
            gui.hive=std::make_shared<Hive::Client>(gui,Online::services().client,onlineResult->matchId,gui.localPlayer);
#endif
        gui.networkMatch.rated = onlineResult->rated;
        gui.networkMatch.fromRoom = onlineResult->fromRoom;
    }
}

std::unique_ptr<GAGGUI::Screen> Engine::endRunScreen()
{
    if (gui.exitGlobCompletely || globalContainer->runNoX || globalContainer->automaticEndingGame)
        return {};
    assert(globalContainer->mix);
    globalContainer->mix->setNextTrack(MusicTrack::Menu, true);
    auto screen = std::make_unique<EndGameScreen>(&gui);
    if (onlineResult)
        screen->setOnlineResult(onlineResult);
    return screen;
}

Uint32 Engine::drawnTick() const
{
    return gui.drawnScene().tick;
}

void Engine::quitFromMenu()
{
    gui.quitFromMenu();
}

bool Engine::endOfGameShown() const
{
    return gui.endOfGameShown();
}

Team* Engine::gameTeam(int team)
{
    if (team < 0 || team >= gui.game.mapHeader.getNumberOfTeams())
        return nullptr;
    return gui.game.teams[team];
}

void Engine::restoreCursor()
{
    if (!globalContainer->runNoX) globalContainer->gfx->cursorManager.setDefaultColor();
}

int Engine::run(void)
{
    prepareRun();
    bool doRunOnceAgain = true;
    while (doRunOnceAgain) runOneGameSession(doRunOnceAgain);
    auto endScreen = endRunScreen();
    const int result = endScreen ? endScreen->execute(globalContainer->gfx, GAME_TICK_MS) : -1;
    restoreCursor();
    return result == -1 ? -1 : EE_NO_ERROR;
}

void Engine::setColonySkins(std::unique_ptr<Online::SkinDownloads> downloads)
{
    if (downloads && globalContainer->replayWriter)
    {
        const Online::ReplayAppearance context{downloads->origin(),downloads->matchId()};
        globalContainer->replayWriter->setSaveObserver([context](const std::string &filename) {
            Online::writeReplayAppearance(*GAGCore::Toolkit::getFileManager(),filename,context);
        });
    }
    gui.setColonySkins(std::move(downloads));
}
