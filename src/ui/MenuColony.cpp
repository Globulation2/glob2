// SPDX-License-Identifier: GPL-3.0-or-later
#include "MenuColony.h"
#include <StartupPhase.h>
#include "gradient/MapRouting.h"
#include "GlobalContainer.h"
#include "EngineTiming.h"
#include "ReplayWriter.h"
#include "DatasetWriter.h"
#include "Order.h"
#include "Player.h"
#include "sim/presentation/ScenePreparation.h"
#include <sstream>
#include <BinaryStream.h>
#include <FileManager.h>
#include <Toolkit.h>
#include <algorithm>
#include <array>
#include <iostream>
#include "render/MapDrawer.h"
#include "unit/render/UnitMotion.h"
#include "render/terrain/TerrainCompositor.h"
#include "Team.h"

namespace
{
SceneRequest colonyRequest(Uint64 tickTime)
{
	SceneRequest request;
	request.includePanels = false;
	request.spectating = true;
	request.tickTime = tickTime;
	request.tickInterval = GAME_TICK_MS;
	return request;
}
// The colony game owns its synchronized random stream. Detach optional recording
// sinks only while the menu game is executing, including during construction/loading.
struct ColonyContext
{
	std::unique_ptr<ReplayWriter> replay;
	std::unique_ptr<DatasetWriter> dataset;
	ColonyContext() :
		replay(std::move(globalContainer->replayWriter)),
		dataset(std::move(globalContainer->datasetWriter))
	{}
	~ColonyContext()
	{
		globalContainer->replayWriter = std::move(replay);
		globalContainer->datasetWriter = std::move(dataset);
	}
};
}

MenuColony::MenuColony() : view(std::make_unique<ViewState>()) {}
MenuColony::~MenuColony() = default;

bool MenuColony::load(const std::string& path)
{
	ColonyContext context;
	GAGCore::StartupPhase::mark("menu-colony:load");
	unload();
	try
	{
		GAGCore::BinaryInputStream input(GAGCore::Toolkit::getFileManager()->openInputStreamBackend(path));
		if (input.isEndOfStream()) throw std::runtime_error("missing menu snapshot");
		if (input.readText("format") != "glob2-menu-colony-1") throw std::runtime_error("invalid menu snapshot");
		auto loaded = std::make_unique<Game>(nullptr);
		if (!loaded->load(&input))
			throw std::runtime_error("menu snapshot game failed to load");
		if (loaded->mapHeader.getNumberOfTeams() != 1 ||
			loaded->gameHeader.getNumberOfPlayers() != 1 || !loaded->players[0] ||
			!loaded->players[0]->ai || loaded->players[0]->ai->implementationID != AI::ECONO)
			throw std::runtime_error("incompatible menu colony");
		std::istringstream state(input.readText("rng") + " ");
		if (!(state >> loaded->syncRandom)) throw std::runtime_error("invalid colony RNG");
		loaded->setWaitingOnMask(0);
		// The map round-robin updater expects at least one lazy gradient.
		loaded->map.routing().getMaterialGradient(0, MaterialId::Food, MovementAccess::Land);
		centerX = loaded->teams[0]->startPosX;
		centerY = loaded->teams[0]->startPosY;

		game = std::move(loaded);
		terrainCompleted = false;
		worldTickTime = SDL_GetTicks();
		if (!globalContainer->runNoX)
		{
			presentation = std::make_unique<ScenePreparation>(game->map.computeExecutor());
			const auto request = colonyRequest(worldTickTime);
			const auto options = SceneExtractor::captureOptions(request);
			const auto world = game->observeCompletedWorld(options);
			// Build the first frame before exposing the menu. Later frames retain
			// asynchronous preparation, with this scene available until they arrive.
			initialScene = std::make_unique<PresentationFrame>();
			SceneExtractor extractor;
			extractor.prepare(world, request, *initialScene);
			// Material sheets load on demand. Load this map's now, as a game
			// does while it loads (GameGUI::loadTerrainArtwork), so the menu
			// first paints with its terrain and no asset work behind it.
			GAGCore::StartupPhase::mark("menu-colony:materials");
			globalContainer->terrainCompositor(initialScene->map.frozenAssetBundle())
				.finishMaterials(initialScene->map);
		}
		GAGCore::StartupPhase::mark("menu-colony:ready");
		return true;
	}
	catch (const std::exception& error)
	{
		unload();
		std::cerr << "Menu colony unavailable: " << error.what() << '\n';
		return false;
	}
}

void MenuColony::unload()
{
	pause();
	// Preparation may still read the game, so it goes first.
	presentation.reset();
	*view = ViewState();
	initialScene.reset();
	game.reset();
}

void MenuColony::pause()
{
	clockStarted = false;
	stepping = false;
	pending = 0;
	// A match keeps the paused colony (FrontendScope::Colony::Keep): its cloud
	// sampler's threads would otherwise idle beside the match's own.
	if (view)
		view->render.releaseCloudWorker();
}

void MenuColony::update(Uint64 now, bool visible)
{
	if (!game || !visible) { pause(); return; }
	if (!clockStarted) { lastTime = now; clockStarted = true; return; }
	pending += std::min<Uint64>((now - lastTime) * 1000000ULL, 2 * GAME_TICK_NS);
	lastTime = now;
	ColonyContext context;
	// At most two steps per menu frame; never accumulate hidden-time debt.
	while (pending >= GAME_TICK_NS)
	{
        const std::array<unsigned,1> actors{0};
        const auto options = presentation ? SceneExtractor::captureOptions(colonyRequest(worldTickTime)) : SimulationSnapshot::CaptureOptions{};
        const auto world = game->observeCompletedWorld(options);
        game->admitAIOrders(actors,false,{},world);
        for(const auto& [actor,scheduled]:game->deliverAIOrders(actors,false)) {
            scheduled->sender=actor;
            auto order=game->validateAIOrder(scheduled,actor);
            game->executeOrder(order,0);
        }
		game->advanceLiveSimulation(0);
		worldTickTime = SDL_GetTicks();
		stepping = true;
		pending -= GAME_TICK_NS;
		// Capture the finished tick at once, stamped with the time it finished, as a
		// match does: draw() then moves units from it towards the next tick.
		if (presentation && presentation->readyToCapture())
		{
			const auto request = colonyRequest(worldTickTime);
			const auto completed = game->observeCompletedWorld(SceneExtractor::captureOptions(request));
			presentation->submit(SceneExtractor::inputs(completed, request));
		}
	}
}

void MenuColony::draw(int width, int height, bool showStatus)
{
	if (!presentation) return;
	view->scene = presentation->acquire();
	if (view->scene)
		initialScene.reset();
	else
		view->scene = initialScene.get();
	if (!view->scene) return;
	ColonyContext context;
	struct ViewContext
	{
		bool replaying=globalContainer->replaying, flags=globalContainer->replayShowFlags;
		Uint32 teams=globalContainer->replayVisibleTeams;
		ViewContext()
		{
			globalContainer->replaying=true;
			globalContainer->replayShowFlags=false;
			globalContainer->replayVisibleTeams=1;
		}
		~ViewContext()
		{
			globalContainer->replaying=replaying;
			globalContainer->replayShowFlags=flags;
			globalContainer->replayVisibleTeams=teams;
		}
	} viewContext;
	// Place the starting settlement to the right of the front-page panel.
	const int x = (centerX - width * 2 / 3 / 32) & view->scene->map.getMaskW();
	const int y = (centerY - height / 2 / 32) & view->scene->map.getMaskH();
	// Smooth unit motion between the colony's 30 ticks a second, as in a match.
	// A colony that is not stepping draws exactly its simulated positions.
	view->render.unitMotion = stepping && globalContainer->settings.unitInterpolation
		? unitMotionFraction(*view->scene, SDL_GetTicks()) : 0.f;
	// The first frame waits for finished terrain, so the menu never shows the
	// overview or unbordered cells while the terrain builds.
	MapDrawer::drawMap(0, 0, width, height, 0, 0, x, y, 0, *view,
		Game::DRAW_WHOLE_MAP | (showStatus ? Game::DRAW_HEALTH_FOOD_BAR : 0) |
		(terrainCompleted ? 0 : Game::DRAW_COMPLETE_TERRAIN));
	terrainCompleted = true;
}

Uint32 MenuColony::checksum() const
{
	return game ? game->checkSum(nullptr, nullptr, nullptr) : 0;
}
