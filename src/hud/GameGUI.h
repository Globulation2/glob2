// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2007-2026 Bradley Arsenault
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#pragma once

struct PriorityRadioLayout;
namespace Online { class SkinDownloads; }
#include <MapCamera.h>
#include <CooperativeTask.h>
#include <GAGColor.h>
#include <ui/HoldTimer.h>
#include <ui/PositionedControl.h>
#include <ui/Icon.h>

#include <InputState.h>
#include <functional>
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <queue>
#include <random>
#include <unordered_map>
#include <variant>

#include "GameEvent.h"
#include "TeamCapacity.h"
#include "UnitConsts.h"
#include "sim/EntityRef.h"
#include <deque>
#include "IntroCover.h"
#include "Brush.h"
#include "Campaign.h"
#include "MapHeader.h"
#include "KeyboardManager.h"
#include "MarkManager.h"
#include "GameGUIMessageManager.h"
#include "GameEventFeed.h"
class InGameStatisticsPanel;
namespace Tutorial { class Guidance; }
#include "GameSpeedControl.h"
#include "render/Minimap.h"
#include "OverlayAreas.h"
#include "GameGUIDefaultAssignManager.h"
#include "GameGUIGhostBuildingManager.h"
#include "BuildingGuiState.h"
#include "GameMusicController.h"
#include "sim/ClientCommandSink.h"
#include "sim/ClientOrderQueue.h"
#include "sim/ClientEvents.h"
#include "sim/ClientRequests.h"

namespace GAGCore
{
	class BackgroundFileWriter;
	class Font;
}
using namespace GAGCore;

namespace GAGGUI
{
	class OverlayScreen;
	namespace ui { class Host; }
}
namespace Glob2UI { class InGameDialog; }
// Held by pointer so that files using GameGUI do not compile the scene and renderer.
class GameGUIToolManager;
struct BuildingCreateSettings;
class SceneExtractor;
class TorusView;
struct PresentationFrame;
struct SceneBuildingPanel;
struct SceneRequest;
struct ViewState;
struct MapRenderState;
class GameHeader;
namespace SimulationSnapshot { struct BuildingView; }
using SnapshotBuilding = SimulationSnapshot::BuildingView;
using namespace GAGGUI;

class TeamStats;
class Game;
struct DeferredGameSHA1;
class Team;
class Building;
class Unit;
class InGameTextInput;
class Order;
class MapMarkOrder;

//! max unit working at a building
#define MAX_UNIT_WORKING 20
//! range of ratio for swarm
#define MAX_RATIO_RANGE 16

//! The Game Graphic User Interface
/*!
	Handle all user input during game, draw & handle menu.
*/
namespace Hive
{
class Client;
class Dialog;
class LocalCommander;
} // namespace Hive
class ReplayWriter;
class GameGUITouch;
class HudUnitConversionIcon;
class ConnectionOverlay;
struct EventFeedLayout;
class GameGUI : public ClientCommandSink
{
	friend struct TranslationPreviewAccess;
	friend struct CustomGameSetupHarness;
	friend struct TurnClient;
	friend struct ScriptPresentationFixture;
	friend struct HiveToolsTestAccess;
    friend class TorusRenderIntegrationTest;
    std::unique_ptr<TorusView> torusViewOwner;
    TorusView &torusView;
    bool torusPointerDown = false;
    bool torusMapPointer(int x, int y, int &mx, int &my) const;
    bool handleTorusPointer(const SDL_Event &event);
	friend class HighResolutionIntegrationHarness;
	friend class FailingUnitMarkersHarness;
public:
    bool pendingSettings = false;
    bool takeSettingsRequest() { const bool result = pendingSettings; pendingSettings = false; return result; }
    friend class TorusView;
    void drawTorusMap(int originX, int originY, int width, int height, int team, unsigned options, int cloudGridLimit, bool advancePreviews);
    void drawTorusOverlays(const PresentationFrame &scene, int originX, int originY, int width, int height, bool advancePreviews);
	///Constructs a GameGUI
	explicit GameGUI(bool persistPreferences = true);
	
	///Destroys the GameGUI
	~GameGUI();

	///Initializes all variables
	void init();
	void rebuildBuildingChoices(bool preserve = false);
	///Moves the local viewport
	void adjustInitialViewport();
	//! While the game loads, before its first frame: waits for the terrain
	//! material sheets its map holds (TerrainVisual::MaterialSheets), so the
	//! first view composes at once. Later sheets load in the background.
	void loadTerrainArtwork();
	//! Game loading: builds the map's direct terrain tables and whole-map
	//! base masks before the first frame (DirectTerrain::preload).
	void prepareDirectTerrain();
	void adjustLocalTeam();
    void selectViewedTeam(int team);
	//! Handle mouse, keyboard and window resize inputs, and stats
	void step(void);
    // Host-supplied events and monotonic time; no event polling in this phase.
    void step(const std::vector<SDL_Event>& events, Uint64 now);
    void suspendInput();
    // A deliberate viewport jump is coming: stop any touch coasting first.
    void stopViewportMotion();
	//! Get order from gui, return NullOrder if
	std::shared_ptr<Order> getOrder(void);
	void configureLiveSpectatorView();
	//! Return position on x
	int getViewportX() { return viewportX; }
    void viewportResized(int oldWidth, int oldHeight, int width, int height);
	//! Return position on y
	int getViewportY() { return viewportY; }

	void drawAll(int team);
	void executeOrder(std::shared_ptr<Order> order);

	/// If setGameHeader is true, then the given gameHeader will replace the one loaded with
	/// the map, otherwise it will be ignored
	bool loadFromHeaders(MapHeader& mapHeader, GameHeader& gameHeader, bool setGameHeader, bool ignoreGUIData=false, bool saveAI=false, const std::string& sourceFileName=std::string());
	GAGCore::CooperativeTask loadFromHeadersTask(MapHeader mapHeader, GameHeader gameHeader, bool setGameHeader, bool ignoreGUIData=false, bool saveAI=false, std::string sourceFileName=std::string());
	//! Same as loadFromHeadersTask, but from an already-open stream: a caller that already
	//! has the bytes in memory (a freshly generated custom game) skips the file entirely.
	GAGCore::CooperativeTask loadFromStreamTask(MapHeader mapHeader, GameHeader gameHeader, bool setGameHeader, bool ignoreGUIData, bool saveAI, GAGCore::InputStream *stream);
	//!
	bool load(GAGCore::InputStream *stream, bool ignoreGUIData=false,SaveLoadProfile profile=SaveLoadProfile::Published,MapLoadInitialization initialization=MapLoadInitialization::Normal);
    GAGCore::CooperativeTask loadTask(GAGCore::InputStream *stream, bool ignoreGUIData=false,SaveLoadProfile profile=SaveLoadProfile::Published,MapLoadInitialization initialization=MapLoadInitialization::Normal);
	void save(GAGCore::OutputStream *stream, const std::string name, DeferredGameSHA1* deferredSHA1 = nullptr);

	void processEvent(SDL_Event *event);

	// Engine has to call this every "real" steps. (or game steps)
	void syncStep(void);
	//! Returns once a pending autosave has reached the disk.
	void waitForAutosave();
    bool savePending();
	//! return the local team of the player who is running glob2
	Team *getLocalTeam(void);

	//! Apply every queued simulation notice (ClientEvents) to the GUI. The
	//! engine calls this after each tick; executeOrder, step and drawAll call
	//! it too, so the GUI never acts on a stale view of the simulation.
	void consumeClientEvents();
	void startScriptClientChannel();

	// Script interface (ClientCommandSink)
	void enableBuildingsChoice(const std::string &name) override;
	void disableBuildingsChoice(const std::string &name) override;
	bool isBuildingEnabled(const std::string &name) override;
	void enableFlagsChoice(const std::string &name) override;
	void disableFlagsChoice(const std::string &name) override;
	bool isFlagEnabled(const std::string &name) override;
	void enableGUIElement(int id) override;
	void disableGUIElement(int id) override;
	void setHighlight(int highlight, bool on) override;

	//! Whether a Space acknowledgement is waiting for the SGSL script.
	bool isSpaceSet() const { return clientRequests.scriptSpacePending(); }
	void setIsSpaceSet(bool value)
	{
		if (value)
			clientRequests.requestScriptSpace();
		else
			clientRequests.discardScriptSpace();
	}
	void setSwallowSpaceKey(bool value) override { swallowSpaceKey=value; }

	void showScriptText(const std::string &text) override;
	void setScriptPresentationText(std::string text, bool publishHistory = true) override;
	void showScriptTextTr(const std::string &text, const std::string &lang) override;
	void hideScriptText() override;

	/// Sets this game as a campaign game from the provided campaign and the provided mission
	void setCampaignGame(Campaign& campaign, const std::string& missionName);
	
	/// Show the dialog that says that the replay ended
	void showEndOfReplayScreen(bool client = false);

	/// Cover the screen with clouds for the first five seconds of a game. The
	/// simulation and the map renderer keep running underneath. See IntroCover.
	void beginIntroCover(Uint64 now);
	/// The map name and colonies the opening cover shows. Lesson maps carry the
	/// English names the lesson builder baked in; show the translated lesson
	/// title and seat names instead.
	IntroCover::Title introCoverTitle() const;
	
	///This is an enum for the current highlight object. The highlighted object is shown with a large arrow.
	///This is primarily for tutorials
	enum HighlightObject
	{
		///This causes the main menu icon to be highlighted
		HighlightMainMenuIcon=1,
		///This causes all workers on the map to be highlighted
		HighlightWorkers=2,
		///This causes all explorers on the map to be highlighted
		HighlightExplorers=3,
		///This causes all warriors on the map to be highlighted
		HighlightWarriors=4,
		///This causes the right-side menu to be highlighted
		HighlightRightSidePanel=5,
		///This causes the minimap icons to be highlighted
		HighlightUnderMinimapIcon=6,
		///This causes the units working bar to be highlighted
		HighlightUnitsAssignedBar=7,
		///This causes the worker/explorer/warrior ratio bars on a swarm to be highlighted
		HighlightRatioBar=8,
		///This causes the workers working/free statistic to be highlighted
		HighlightWorkersWorkingFreeStat=9,
		///This causes the explorers working/free statistic to be highlighted
		HighlightExplorersWorkingFreeStat=10,
		///This causes the warriors working/free statistic to be highlighted
		HighlightWarriorsWorkingFreeStat=11,
		///This causes the forbidden zone to be highlighted
		HighlightForbiddenZoneOnPanel=12,
		///This causes the defense zone to be highlighted
		HighlightGuardZoneOnPanel=13,
		///This causes the clearing zone to be highlighted
		HighlightClearingZoneOnPanel=14,
		///This causes the brush selector to be highlighted
		HighlightBrushSelector=15,
        HighlightUpgradeButton=16,
		
		///Anything above this number causes a particular building on the right side menu to be highlighted,
		///the value is HighlightBuilding+IntBuildingType
		HighlightBuildingOnPanel=50,
		///Anything above this number causes the particular building on the actual map to be highlighted
		///the value is HighlightBuilding+IntBuildingType
		HighlightBuildingOnMap=100,
	};
	
	///Stores the currently highlighted elements
	std::set<int> highlights;
    std::set<int> tutorialHighlights;
    std::unique_ptr<Tutorial::Guidance> tutorialGuidance;
    int tutorialDestination = 0;
    void updateTutorial();
	
	struct HighlightArrowPosition
	{
		HighlightArrowPosition(int x, int y, int sprite) : x(x), y(y), sprite(sprite) {}
		int x;
		int y;
		int sprite;
	};
	///The arrows must be the last things to be drawn,
	///So there positions are stored during the drawing
	///proccess, and they are drawn last
	std::vector<HighlightArrowPosition> arrowPositions;
	
	
	KeyboardManager keyboardManager;
public:
	///Leaves the match as the in-game menu's confirmed Leave does.
	void quitFromMenu();
	///Whether the game ended on its own and showed its end-of-game dialog.
	bool endOfGameShown() const { return hasEndOfGameDialogBeenShown; }
	///Simulation → client notices and client → simulation requests. Declared
	///before `game`, which keeps pointers to both (Game::clientEvents,
	///Game::clientRequests), so they outlive it.
	ClientEvents clientEvents;
	ClientRequests clientRequests;
	/// Held through a pointer so that GameGUI.h (and Engine.h) need not include
	/// Game.h; `game` is the same object, bound once at construction.
	std::unique_ptr<Game> gameOwner;
	Game& game;
	/// Live network games always use normal speed; replays remain adjustable.
	bool canChangeGameSpeed() const;
	/// Automation entry points (MCP game_place / game_view). Placement takes a palette name
	/// ("inn", "warflag") and the footprint's top-left tile and returns an empty string on
	/// success, otherwise why it was refused. Both act exactly as the matching human input.
	/// reserved holds {x, y, width, height} footprints of the caller's still-pending
	/// placements; buildings need explored ground, as for a player. settings (see
	/// GameGUIToolManager.h) replaces the click's default requested units and range in the
	/// create order itself; on success it holds the values sent. requestedRefusal, when
	/// given, says why the requested top-left itself was refused (empty when it was used).
	std::string placeFromAutomation(const std::string &name, int x, int y, int searchRadius = 0,
									std::pair<int, int> *placedAt = nullptr,
									const std::vector<std::array<int, 4>> &reserved = {},
									std::pair<int, int> *placedSize = nullptr,
									BuildingCreateSettings *settings = nullptr,
									std::string *requestedRefusal = nullptr);
	void centreViewOnTile(double x, double y);
	/// Send a chat message as the local player, exactly as the chat box's Send would
	/// (to everyone the chat box addresses). Returns false for empty text.
	bool sendChatFromAutomation(const std::string &text);
	/// MCP game_time speed: the top bar's speed stepper (Settings::GAME_SPEED_MINIMUM..
	/// MAXIMUM, 0 normal). Returns an empty string on success, otherwise why not.
	std::string setGameSpeedFromAutomation(int speed);
	/// MCP game_alliance: what the Alliance dialog's OK sends for one other team, changing
	/// only the settings given (alliance, then shared map, food and market vision). Empty
	/// on success, otherwise why the dialog would not allow it.
	std::string setAllianceFromAutomation(int otherTeam, std::optional<bool> allied,
										  std::optional<bool> mapVision, std::optional<bool> foodVision,
										  std::optional<bool> marketVision);
	/// The local player's result once the game has announced it: "won", "lost", "draw",
	/// or empty while the match goes on.
	std::string announcedOutcome() const;
	/// What a click with the palette's building or flag would create: its placeable type,
	/// the default requested units (now and once finished) and a flag's default range
	/// (-1 when it has none). error says why not, as for placeFromAutomation.
	struct AutomationCreate
	{
		int typeNum = -1, workers = 0, futureWorkers = 0, range = -1;
		std::string error;
	};
	AutomationCreate createDefaultsFromAutomation(const std::string &name);
	/// The desktop top bar's values: workers, explorers and warriors free/total, prestige,
	/// win chance, conversions gained and lost, then speed.
	std::array<std::string, 8> topBarValues() const;
	/// The top bar's win chance as a number (0..99, as shown), or nothing while the HUD
	/// has none to show.
	std::optional<int> localWinChancePercent() const;
	/// The HUD's current game-event rows (under attack, finished, converted...).
	const GameEventFeed &gameEvents() const { return eventFeed; }
	/// Palette entries (building, then flag type keys) with whether this game allows them.
	std::vector<std::pair<std::string, bool>> placeableChoices() const
	{
		std::vector<std::pair<std::string, bool>> choices;
		for (size_t i = 0; i < buildingsChoiceName.size(); ++i)
			choices.emplace_back(buildingsChoiceName[i], bool(buildingsChoiceState[i]));
		for (size_t i = 0; i < flagsChoiceName.size(); ++i)
			choices.emplace_back(flagsChoiceName[i], bool(flagsChoiceState[i]));
		return choices;
	}
	std::vector<GAGGUI::ui::Host *> inspectionHosts();
	// Hive cards remain available above the chat/commander composer.
	bool hiveCardsVisible() const;
	// Domain UI model shared by desktop HUD paint, human hit testing and inspection.
	std::vector<GAGGUI::ui::PositionedControl> describeHudControls();
	SDL_Rect connectionOverlayArea() const;
	GAGGUI::ui::Host &hudInspectionHost();
	void prepareHudOwnership();
	bool activateHudControlAt(GAGGUI::ui::Point point, const std::string &prefix = {});
	GAGGUI::ui::Rect hudControlBounds(const std::string &key, GAGGUI::ui::Rect fallback);
	class HudControlPaint
	{
		GameGUI &gui;
		const std::vector<GAGGUI::ui::PositionedControl> *previous;
		std::vector<GAGGUI::ui::PositionedControl> snapshot;
	  public:
		explicit HudControlPaint(GameGUI &owner);
		~HudControlPaint();
		HudControlPaint(const HudControlPaint &) = delete;
		HudControlPaint &operator=(const HudControlPaint &) = delete;
	};


	void setColonySkins(std::unique_ptr<Online::SkinDownloads> downloads);
    void swapColonyAppearance(MapRenderState &state);
	//! The map view's renderer state, for memory reporting.
	const MapRenderState &renderState() const;
	/// Chevrons the HUD speed control lights for the current speed.
	int litSpeedChevrons() const;
	/// Step the HUD speed control: forwards to the next chevron (the last wraps
	/// to normal speed), backwards to the previous one.
	void cycleGameSpeed(bool forwards = true);
	/// Ticks per second the simulation is paced at; 0 when uncapped.
	double targetTickRate() const;
	/// The measured tick rate against its target: 0 on pace (or paused, uncapped
	/// or not yet measured), 1 below 90% of it, 2 below 75%.
	int tickRateShortfall() const;
	/// Where the top bar draws the speed control and the tick rate.
	int topBarSpeedX() const;
	/// The scene this frame draws: the simulation's published scene when the
	/// simulation runs on its own thread, else the explicitly prepared local frame.
	Game *replayTelemetryGame();
	//! Starts recording to writer at path (an empty path records to memory), with this GUI's game header.
	void startReplay(ReplayWriter &writer, const std::string &path);
	const PresentationFrame& drawnScene() const
	{
		if (publishedScene) return *publishedScene;
		return frameScene;
	}
	/// Draw scenes published by the simulation thread (null: use the explicitly prepared local frame).
	void setPublishedScene(const PresentationFrame* scene);
	/// What the next scene should show; read by extraction, which runs where the
	/// game may be read. The main thread publishes it through the runner mailbox.
	SceneRequest sceneRequest(bool includeTiming = true);
    void stampPresentationRequest(SceneRequest& request) const;
	/// Standalone owner-side observation through the shared read boundary.
	void prepareLocalPresentation(PresentationFrame& scene);
    // Explicit observation for standalone clients and owner-side tools.
    void prepareLocalPresentation()
    {
        if (!publishedScene) prepareLocalPresentation(frameScene);
        setPublishedScene(publishedScene);
    }

	/// Client-owned per-frame work; exceptional live-state paths park explicitly.
	void threadedClientStep(const std::vector<SDL_Event>& events, Uint64 now);
    // Exceptional live-state access (save, settings, diagnostic and dialogs).
    std::function<void(const std::function<void()>&)> simulationAccess;
    bool parkForClient(const std::function<void()>& work)
    {
        if (!simulationAccess || simulationAccessActive) return false;
        simulationAccessActive=true;
        struct Release { bool& active; ~Release(){active=false;} } release{simulationAccessActive};
        simulationAccess(work);
        return true;
    }
    bool simulationAccessActive=false;

	/// True while the simulation runs on its own thread.
	bool simulationThreaded = false;
	/// When the latest tick finished and the interval to the next (ms; 0 = uncapped),
	/// recorded by the engine next to the simulation and copied into extracted Scenes.
	void recordTick(Uint64 time, Uint32 interval)
	{
		lastTickTime = time;
		tickInterval = interval;
		tickClock = (((tickClock >> 32) + 1) << 32) | Uint32(time);
	}
	/// Water and cloud animation phase of this GUI's map view (presentation only).
	int mapAnimationTime() const;
	friend class Game;
	// Read by the simulation thread as well as the GUI (see SimulationRunner).
	std::atomic<bool> gamePaused{false};
	std::atomic<bool> hardPause{false};
	/// Ticks the engine may still run through a hard pause before holding again
	/// (MCP game_time step). Client scheduling only: what each tick computes is
	/// unchanged, and nothing reaches orders or replays.
	std::atomic<unsigned> heldSteps{0};
	/// The hard pause came from an automation client, so the map shows Paused.
	std::atomic<bool> agentPaused{false};
	/// Hard-paused with no step budget left: the engine runs no ticks.
	bool simulationHeld() const { return hardPause && heldSteps.load() == 0; }
	/// Spends one step of the budget after a tick ran through a hard pause.
	void spendHeldStep()
	{
		unsigned left = heldSteps.load();
		while (left && !heldSteps.compare_exchange_weak(left, left - 1)) {}
	}
	std::atomic<bool> isRunning{false};
	bool notmenu;
	//! true if user close the glob2 window.
	bool exitGlobCompletely;
	//! true if the game needs to flush all outgoing orders and exit
	std::atomic<bool> flushOutgoingAndExit{false};
	//! if this is not empty, then Engine should load the map with this filename.
	std::string toLoadGameFileName;
	bool drawHealthFoodBar, drawPathLines, drawAccessibilityAids;
	int localPlayer = 0, localTeamNo = 0;
	std::shared_ptr<Hive::Client> hive;
	std::shared_ptr<Hive::LocalCommander> localHive;
	void updateCommander(bool caughtUp);
	void openCommander();
	std::unique_ptr<Hive::Dialog> hiveCards;
	bool typingCommander = false;
	bool enqueueCommanderOrders(const std::vector<std::shared_ptr<Order>> &orders, const std::function<bool()> &commit);
	int viewportX, viewportY;
	MapCamera camera;
	IntroCover introCover;
	/// Swallow gameplay input while the opening cover is closed; a press skips
	/// to the parting. Returns whether the event was consumed.
	bool introCoverConsumes(const SDL_Event &event);
	bool zoomControlPushed=false;
	void updateCamera();
	bool zoomMap(double steps,int x,int y);
	/// Sets the map zoom about the view's centre, clamped to the HUD's limits;
	/// zero or less fits the whole map. False while the HUD's zoom is unavailable.
	bool setMapZoom(double zoom);
	void zoomChanged();
	int mapMouseX(int x)const {return camera.localX(x);}
	int mapMouseY(int y)const {return camera.localY(y);}
	/// Number of consecutive GUI steps the local view has been blocked waiting
	/// on an away/late player (the latest client waiting mask stays nonzero). Reset
	/// to 0 as soon as the wait clears. Used only to debounce the on-screen
	/// "[waiting for X]" notice in GameGUIDraw — it is not part of simulation or
	/// network state and is never checksummed, networked, or saved.
	int anyPlayerWaitedTimeFor;
	/// Turn-protocol games: the connection lines to show where the "[waiting for X]"
	/// notice goes (players reconnecting or lagging, our own reconnect or catch-up).
	/// Empty function for every other game; an empty result falls back to the
	/// waiting notice. Presentation only, never simulated or saved.
	std::function<std::vector<std::string>()> connectionNotice;
	/// Turn-protocol games: the connection panel and cards (ConnectionOverlay.h) that
	/// replace the "[waiting for X]" notice. Null for every other game. Presentation
	/// only, never simulated, networked or saved.
	std::unique_ptr<ConnectionOverlay> connectionOverlay;
	/// Turn-protocol games (online or LAN): what the in-game menu offers and what
	/// leaving costs. Loading and saving have no meaning there, and leaving asks first.
	/// Presentation only, never simulated, networked or saved.
	struct NetworkMatch
	{
		bool active = false; ///< a turn-protocol game (online or LAN)
		bool online = false; ///< on a platform instance (else LAN)
		bool rated = false;
		bool fromRoom = true; ///< a room match (else a quick match)
		/// This client runs the match (a LAN host): leaving ends it for everyone.
		bool hostsMatch = false;
	} networkMatch;
	/// What leaving costs, as the "Leave match?" confirmation says it.
	static std::string leaveConfirmationBody(const NetworkMatch &match);
	/// A one-line notice in the message list (connection changes).
	void addNotice(const std::string &text);
	/// Pausing in network matches. Queue matches limit pauses per seat; the turn
	/// session enforces it deterministically (TurnLockstepSession::setPauseLimit).
	/// This is what the menus and the Paused label show of it. Presentation only.
	struct PauseState
	{
		bool limited = false;
		int pausesLeft = -1;  ///< this player's, when limited
		int secondsLeft = -1; ///< this player's pause time left, when limited
		int pausedBy = -1;    ///< the player whose pause is running, or -1
		int pauserSecondsLeft = -1; ///< their pause time left, when limited
	};
	/// Set by the engine for turn games; empty elsewhere (pausing is unlimited).
	std::function<PauseState()> pauseState;
	/// The pause (or resume) the player asked for; a pause they have none left of
	/// is not sent, and says so.
	void requestPause(bool pause);
	// Whether play is stopped for the player: paused, or the in-game menu or a
	// dialog opened from it (save, load, options, confirmations) is open. The
	// side panels (alliances, objectives, statistics) and chat are part of play.
	bool playStopped() const;
	/// Whether the menus offer Pause to this player now.
	bool pauseAvailable() const;
private:
	struct HudHelp
	{
		std::string key, identity;
		GAGGUI::ui::Point at;
		GAGGUI::ui::Rect more;
		Uint64 since = 0; // Hover start; a press uses `hold`.
		GAGGUI::ui::HoldTimer hold;
		int page = 0;
		bool pressed = false, hover = false, open = false, dismissing = false;
	} hudHelp;
	bool hudHelpEvent(const SDL_Event &event);
	void drawHudHelp();
	std::unique_ptr<GAGGUI::ui::Host> hudHost;
	const std::vector<GAGGUI::ui::PositionedControl> *hudPaintControls = nullptr;
	struct TopBarLayout
	{
		// Workers, explorers, warriors, prestige, win chance, conversions
		// gained and lost, then the speed control and tick rate.
		std::array<std::string, 8> values;
		std::array<double, 8> x;
		double scale;
	};
	TopBarLayout topBarLayout() const;
	//! The local side's live win probability as two digits, "00" to "99"
	//! (certain wins read 99), or "--" before the scene has one.
	std::string localWinChanceText() const;
	friend class GameGUISelectionHarness;
	friend class SavegameSafetyHarness;
	friend class TorusRenderIntegrationTest;
	friend class TorusRenderBenchmark;
	friend class SoftwareRenderBenchmark;
	bool persistPreferences;
    friend class InGameStatisticsPanel;
    friend class GameGUITouch;
    friend class GameGUITouchHarness;
	friend class MobileGalleryGameplay;
	std::unique_ptr<GameGUITouch> touch;
	std::unique_ptr<HudUnitConversionIcon> unitConversionIcon;

	//! Serializes the game and hands the bytes to autosaveWriter.
	void autosave();
	//! Tick of this session's latest autosave, or -1 before the first.
	std::atomic<Sint64> lastAutosaveStep{-1};
    std::atomic<bool> autosavePending{false};
    // Last recording ending announced in the message area (see announceRecordingEnding).
    std::optional<std::uint64_t> recordingEndingSeen;
    void announceRecordingEnding();
	//! Writes autosaves off the game thread; created by the first autosave.
	std::unique_ptr<GAGCore::BackgroundFileWriter> autosaveWriter;

	// Helper function for key and menu
	void repairAndUpgradeBuilding(const SceneBuildingPanel *building, bool repair, bool upgrade);
	
	bool processGameMenu(SDL_Event *event);
	bool processScrollableWidget(SDL_Event *event);
	bool processTypingInput(SDL_Event *event);

	void handleRightClick(void);
	void handleKey(SDL_KeyboardEvent key, bool pressed, bool repeat = false);
	void toggleTorusView();
	void handleKeyAlways(void);
	void handleKeyDump(SDL_KeyboardEvent key);
	void changeGameSpeed(int amount);
	void setGameSpeed(int speed);
	void handleKeySwitchToAreaBrush(int figure);
	void handleKeySelectConstruct(const char *buildingName);
	void handleKeySelectPlaceFlag(const char *flagName);
	//! `zone` is a GameGUIToolManager::ZoneType.
	void handleKeySelectPlaceArea(int zone);
	void handleMouseMotion(int mx, int my, int button);
	void handleMouseButtonDown(SDL_MouseButtonEvent mouseEvent);
	void handleMouseButtonUp(SDL_MouseButtonEvent mouseEvent);
	void handleMenuIconClick(SDL_MouseButtonEvent mouseEvent);
	void handleMapClick(int mx, int my, int button);
	void handleMenuClick(int mx, int my, int button);
	void handleMenuClickBuildingSelection(int mx, int my, int button);
	void handleReplayProgressBarClick(int mx, int my, int button);

	void handleActivation(Uint8 state, Uint8 gain);
	void nextDisplayMode(void);
	void minimapMouseToPos(int mx, int my, int *cx, int *cy, bool forScreenViewport);

	// Drawing support functions
	void drawScrollBox(int x, int y, int valueLocal, int act, int max);
	void drawXPProgressBar(int x, int y, int act, int max);
	void drawButton(int x, int y, std::string caption, int r=128, int g=128, int b=128, bool doLanguageLookup=true);
	void drawBlueButton(int x, int y, std::string caption, bool doLanguageLookup=true);
	void drawRedButton(int x, int y, std::string caption, bool doLanguageLookup=true);
	void drawTextCenter(int x, int y, std::string caption);
	void drawValueAlignedRight(int y, int v);
	void drawCosts(const int resources[MaterialCount], Font *font, int& ypos);
	void drawCheckButton(int x, int y, std::string caption, bool isSet);
	void drawRadioButton(int x, int y, bool isSet);

	void iterateSelection(void);
	void centerViewportOnSelection(void);
	
	//! Draw the top of screen bar, called by drawOverlayInfos
	void drawTopScreenBar(void);
	//! Draw the infos that are over the others, like the message, the waiting players, ...
	void drawOverlayInfos(void);
	//! Draw the particles (eye-candy). @p advance steps their age and physics.
	//! Emission is suppressed separately while the game is paused.
	void drawParticles(bool advance);
	//! Draw the panel: clip rect, background, tutorial highlight, panel buttons,
	//! then defers to dispatchSelectionPanel for the body.
	void drawPanel(void);
	//! Dispatch on selectionMode. BUILDING_/UNIT_/RESOURCE_SELECTION each draw
	//! their per-selection panel; the default arm forwards to either
	//! dispatchDisplayModePanel or dispatchReplayDisplayModePanel depending on
	//! globalContainer->replaying.
	void dispatchSelectionPanel(void);
	//! Names for ApplicationHost::hudDrawn: the panel drawn and the selection mode.
	const char *drawnPanelName() const;
	const char *selectionModeName() const;
	//! Dispatch on displayMode (non-replay path). Asserts on an unknown mode.
	void dispatchDisplayModePanel(void);
	//! Dispatch on replayDisplayMode (replay path). Asserts on an unknown mode.
	void dispatchReplayDisplayModePanel(void);
	//! Draw the buttons associated to the panel
	void drawPanelButtons(int y);
	//! Draw a single button of the panel
	void drawPanelButton(int y, int pos, int numButtons, int sprite);
	// Held for the HUD's life: the icon cache releases icons nobody keeps, so a
	// temporary reference would reload its images every frame.
	std::shared_ptr<const GAGGUI::ui::IconAsset> panelMapIcon;
	//! Draw a choice of buildings or flags. Thin coordinator over the four helpers below.
	//! `panelTopY` is the single Y origin for both the sprite grid and the mouse hit grid;
	//! all four helpers anchor to it so layout and hit-test cannot drift apart.
	void drawChoice(int panelTopY, std::vector<std::string> &types, std::vector<bool> &states, unsigned numberPerLine = 2);
	//! Paint the icon grid for the choice panel and queue any tutorial-highlight arrows.
	//! `panelTopY` is the Y of the first row of cells.
	void drawChoiceSprites(int panelTopY, const std::vector<std::string>& types, const std::vector<bool>& states, unsigned numberPerLine);
	//! Paint the selection-highlight sprite over cell `selIdx`.
	//! `panelTopY` is the Y of the first row of cells.
	void drawChoiceHighlight(int panelTopY, size_t selIdx, unsigned numberPerLine);
	//! Return the cell index the mouse is currently over, or nullopt if not over any cell.
	//! `panelTopY` is the Y of the first row of cells — must match the value passed to
	//! drawChoiceSprites / drawChoiceHighlight so click/hover/draw share one origin.
	std::optional<size_t> pickChoiceUnderMouse(int panelTopY, size_t count, unsigned numberPerLine) const;
	GAGGUI::ui::Rect choiceControlBounds(int panelTopY, size_t index, unsigned numberPerLine) const;
	//! Paint the resource/info text block at the bottom of the right panel for the given type.
	void drawChoiceInfoPanel(const std::string& type);
	int choiceVisibleRows(int panelTopY,unsigned columns) const;
	bool scrollBuildingChoices(double delta);
	int buildingChoiceRow=0, flagChoiceRow=0;
	int buildingInfoScroll=0, buildingInfoScrollMaximum=0;
	std::optional<BuildingRef> buildingInfoScrollTarget;
	//! Draw a choice of flags
	void drawFlagView(void);
	//! Draw the infos from a unit
	void drawUnitInfos(void);
	//! Draw the infos and actions from a building. Thin coordinator that calls
	//! the per-section helpers below in vertical order.
	// Coordinates captured by the actual draw pass, in unscrolled body space.
	struct BuildingPreviewRows
	{
		int hp=-1, inside=-1, armor=-1, range=-1, bullets=-1;
		int damageRows=0;
		std::array<int,NB_UNIT_TYPE> damage;
		std::array<int,MaterialCount> resource;
		BuildingPreviewRows() { damage.fill(-1); resource.fill(-1); }
	};
	enum class BuildingPreview { None, Repair, Upgrade };
	BuildingPreview hoveredBuildingPreview(const SceneBuildingPanel& building) const;
	void drawBuildingInfos(void);
	//! Draw the centered title row ("<building> (<player>)") and the
	//! subtitle ("level N — (building site) — Prestige"). Advances ypos past
	//! the title block.
	void drawBuildingHeader(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos);
	//! Draw the building's mini-sprite icon framed by the panel icon backing,
	//! at the current ypos. Does not advance ypos.
	void drawBuildingIcon(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int ypos);
	//! Draw the HP label and current/max value (red below 1/5th max). No
	//! ypos advance — sits in the icon row next to the icon.
	void drawBuildingHP(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int ypos, BuildingPreviewRows& rows);
	//! Draw the units-inside count ("N/maxUnitInside" when ALIVE, otherwise
	//! the "still N units" message). Ally-gated. No ypos advance.
	void drawBuildingInsideStats(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int ypos, BuildingPreviewRows& rows);
	//! Draw a flag building's "in way" / "on the spot" unit counts using the
	//! displayed (optimistic) flag position/range so the numbers track flag
	//! movement or range edits. Ally-gated. No ypos advance.
	void drawBuildingFlagInfo(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int ypos);
	//! Draw the "working" label, count, and the maxUnitWorking scrollbox.
	//! Queues the tutorial highlight arrow when active. Ally-gated. Advances
	//! ypos past the working bar when present.
	void drawBuildingWorkingControls(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos);
	//! Draw the three priority radio buttons (low / medium / high) for
	//! buildings with maxUnitWorking>0. Ally-gated. Advances ypos.
	void drawBuildingPriorityControls(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos);
	// Where the priority radios go, measured against the translated labels.
	PriorityRadioLayout buildingPriorityLayout() const;
	//! Draw the flag's stay-range scrollbox. Ally-gated. Advances ypos.
	void drawBuildingRangeControls(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos);
	//! Draw the time-to-leave progress bar showing units' insideTimeout (extracted from drawBuildingInfos)
	void drawBuildingTimeToLeaveBar(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos, unsigned& unitInsideBarYDec);
	//! Draw the flag-type-specific controls for clearing/war/exploration flags (extracted from drawBuildingInfos)
	void drawBuildingFlagControls(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos);
	//! Draw armor / shoot damage / shoot range text rows for combat buildings.
	//! Advances ypos.
	void drawBuildingCombatStats(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos, BuildingPreviewRows& rows);
	//! Draw the market exchange panel (per-happyness resource readouts) for
	//! buildings that can exchange and that the local team has shared-vision
	//! exchange visibility on. Advances ypos.
	void drawBuildingExchange(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos, BuildingPreviewRows& rows);
	//! Draw non-exchange resource readouts ("name: cur/max") and the bullets
	//! row for shooters. Ally-gated; skipped for exchange buildings. Advances
	//! ypos.
	void drawBuildingResources(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos, BuildingPreviewRows& rows);
	//! Draw the swarm production progress bar plus the per-unit-type ratio
	//! scrollboxes (worker / explorer / warrior). Queues the ratio-bar
	//! tutorial highlight arrow when active. Ally-gated. Advances ypos.
	void drawBuildingSwarmRatios(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos);
	//! Draw any "X units can't access resource"-style explanations of why the
	//! building isn't filling its assigned worker slots. Ally-gated. Advances
	//! ypos.
	void drawBuildingFailureReasons(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, int& ypos);
	//! Draw the repair / upgrade / destroy / cancel action buttons at the
	//! bottom of the panel, plus the upgrade-preview tooltip on hover. Only
	//! shown when the local team owns the building. Uses absolute
	//! bottom-of-screen Y; does not consume ypos.
	void drawBuildingActionButtons(const SceneBuildingPanel* selBuild, const BuildingType* buildingType);
	//! Draw the upgrade preview tooltip (cost + new abilities) shown on hover over the upgrade button (extracted from drawBuildingInfos)
	void drawBuildingUpgradePreview(const SceneBuildingPanel* selBuild, const BuildingType* buildingType, const BuildingPreviewRows& rows, int& ypos);
	//! Draw the infos about a resource on map (type and number left)
	void drawResourceInfos(void);
	//! Draw the replay panel
	void drawReplayPanel(void);
	//! Draw the bottom bar with the replay's time bar
	void drawReplayProgressBar(bool drawBackground = true);

	//! Draw the menu during game
	void drawInGameMenu(void);
	//! Draw the message input field
	void drawInGameTextInput(void);
	//! Draw the message history field
	void drawInGameScrollableText(void);
	
	void moveFlag(int mx, int my, bool drop);
	//! Queues a move of one of the local team's flags to tile (x, y), replacing any
	//! move of the same flag still in the queue, and shows the flag there at once.
	void queueFlagMove(const SnapshotBuilding &flag, int x, int y, bool drop);
	void queueFlagMove(Uint16 gid, int x, int y, bool drop);
	const SnapshotBuilding* inputBuilding(BuildingRef ref) const;
	//! The local team's flag at a viewport-relative map point: an exact tile hit,
	//! or else the nearest flag whose tile centre is within `reachPoints` screen
	//! points (0 for exact hits only).
	const SnapshotBuilding* flagAt(int mx, int my, double reachPoints);
	//! The touch reach around flags for a contact at a screen point, in points.
	double flagReachAt(double screenX, double screenY) const;
	//! One viewport has moved and a flag or a brush is selected, update its position
	void dragStep(int mx, int my, int button);
	//! on each step, check if we have won or lost
	void checkWonConditions(void);
	
	//! Owns the in-game music state machine. Reset by init() at the start of
	//! every loaded game; advanced once per simulation tick from stepGameLogic.
	GameMusicController musicController;

	friend class InGameAllianceScreen;

	//! Display mode
	enum DisplayMode
	{
		CONSTRUCTION_VIEW=0,
		FLAG_VIEW,
		STAT_TEXT_VIEW,
		STAT_GRAPH_VIEW,
		NB_VIEWS,
	} displayMode;

	//! Display modes in replays
	enum ReplayDisplayMode
	{
		RDM_REPLAY_VIEW,
		RDM_STAT_TEXT_VIEW,
		RDM_STAT_GRAPH_VIEW,
		RDM_NB_VIEWS,
	} replayDisplayMode;

	//! Selection mode
	enum SelectionMode
	{
		NO_SELECTION=0,
		BUILDING_SELECTION,
		UNIT_SELECTION,
		RESOURCE_SELECTION,
		TOOL_SELECTION,
		BRUSH_SELECTION
	} selectionMode;
	//! Payload for the current selection, tagged by selectionMode. std::monostate
	//! is the active alternative for the three payload-less modes (NO_SELECTION,
	//! and TOOL_/BRUSH_SELECTION, whose real state lives in toolManager/brush).
	//! BUILDING_/UNIT_/RESOURCE_SELECTION hold BuildingRef/UnitRef/int
	//! respectively. Entities are held by reference (gid + generation), never by
	//! pointer, so a selection cannot dangle and cannot jump to a newcomer that
	//! reuses the gid. Read it through selectionBuilding()/selectionUnit()/
	//! selectionResource(), which assert (via std::get) that the active
	//! alternative matches the mode and resolve the entity through Game.
	std::variant<std::monostate, BuildingRef, UnitRef, int> selection;
	
	// Brushes
	BrushTool brush;
	std::unique_ptr<GameGUIToolManager> toolManagerOwner;
	GameGUIToolManager &toolManager;

	//! Unset and clean everything related to the selection so a new one can be set
	void cleanOldSelection(void);
	void setSelection(SelectionMode newSelMode, void* newSelection=NULL);
	void setSelection(SelectionMode newSelMode, unsigned newSelection);
	void clearSelection(void) { setSelection(NO_SELECTION); }
	//! Typed selection-payload accessors. Each asserts (via std::get) that the
	//! active variant alternative matches selectionMode; a tag/payload desync
	//! throws std::bad_variant_access rather than silently reinterpreting bytes.
	//! Precondition: selectionMode is the matching mode (caller-guaranteed).
	//! The entity accessors return null once the entity is gone.
	Building* selectionBuilding() const;
	Unit* selectionUnit() const;
	int selectionResource() const { return std::get<int>(selection); }
	//! Selected building/unit, or null in any other mode or once it is gone.
	Building* selectedBuildingOrNull() const;
	Unit* selectedUnitOrNull() const;
	void checkSelection(void);
	//! Refresh `view` (resolved pointers for the renderer) and publish the
	//! observed building to clientRequests. Call after the selection or the
	//! simulation changed and before drawing.
	void syncSelectionView(void);
	//! Apply one simulation notice; see consumeClientEvents().
	void handleClientEvent(ClientEventVariant&& event);
	//! GameEvents per team, aged like Team::updateEvents did, until step()
	//! shows the local team's.
	std::array<std::deque<GameEvent>, TEAM_MAX_COUNT> pendingTeamEvents;

	// What's visible or hidden on GUI
	std::vector<std::string> buildingsChoiceName;
	// Owner initialization binds the immutable catalog before script restoration;
	// published frames subsequently supply its frozen revision to client queries.
	std::shared_ptr<const std::vector<BuildingType>> choiceCatalog;
	std::vector<bool> buildingsChoiceState;
	std::vector<std::string> flagsChoiceName;
	std::vector<bool> flagsChoiceState;
	enum HidableGUIElements
	{
		HIDABLE_BUILDINGS_LIST = 0x1,
		HIDABLE_FLAGS_LIST = 0x2,
		HIDABLE_TEXT_STAT = 0x4,
		HIDABLE_GFX_STAT = 0x8,
		HIDABLE_ALLIANCE = 0x10,
	};
	Uint32 hiddenGUIElements = 0;

	//! When set, tells the gui not to treat clicking the space key as usual, but instead, it will "swallow" (ignore) it
	bool swallowSpaceKey;
	//! Set to the SGSL display text of the previous frame. This is so the system knows when the text changes.
	std::string previousSGSLText;
	//! USL script text
	std::string scriptText;
	//! whether script text was updated in last step, required because of our translation override common text mechanism
	bool scriptTextUpdated;

	//! True if the mouse's button way never released since selection.
	bool selectionPushed;
	//! The position of the flag when it was pushed.
	Sint32 selectionPushedPosX, selectionPushedPosY;
	//! True if the mouse's button way never released since click im minimap.
	bool miniMapPushed;
	//! True if we try to put a mark in the minimap
	bool putMark;
	//! True if we are panning
	bool panPushed;
	//! True while a left-button drag on the map is panning (excluding flag and tool drags)
	bool mapPanPushed = false;
	//! Coordinate of mouse when began panning
	int panMouseX, panMouseY;
	//! Coordinate of viewport when began panning
	int panViewX, panViewY;

	bool showStarvingMap;
	bool showDamagedMap;
	bool showDefenseMap;
	bool showFertilityMap;

	bool showUnitWorkingToBuilding;

	const TeamStats *teamStats;
    std::unique_ptr<InGameStatisticsPanel> statisticsPanel;
    InGameStatisticsPanel &statistics();
    bool statisticsVisible() const;
    bool handleStatisticsEvent(const SDL_Event &event);
    GAGGUI::ui::Rect statisticsBounds() const;
    GAGGUI::ui::Host &statisticsHost();
    void drawStatisticsPanel();
    void drawMapOverlayControls();
	Team *localTeam;

	Uint32 chatMask;

	ClientOrderQueue orderQueue;
	void stampClientOrder(const std::shared_ptr<Order>& order, bool simulationOwner = false);
	void enqueueOrder(std::shared_ptr<Order> order);

	Minimap minimap;

	int mouseX, mouseY;
	//! for mouse motion
	int viewportSpeedX, viewportSpeedY;
	Uint64 lastViewportStep;
    GAGCore::InputState inputState;
    int lastMouseX = 0, lastMouseY = 0;
    Uint32 lastMouseButtonState = 0;

	// menu related functions
	enum InGameMenu
	{
		IGM_NONE = 0,
		IGM_MAIN,
		IGM_LOAD,
		IGM_SAVE,
		IGM_OPTION,
		IGM_ALLIANCE,
		IGM_OBJECTIVES,
		IGM_END_OF_GAME,
		IGM_HIVE,
		IGM_CONFIRM_LEAVE,
		IGM_TELEMETRY,
        IGM_TUTORIAL_RESTART,
        IGM_STATISTICS
	} inGameMenu;
	// The dialog receiving input, if any: the menu, the chat composer or the history.
	Glob2UI::InGameDialog *activeDialog() const;
	// A pause or unpause asked for by requestPause and not yet applied, and when
	// (SDL ticks): playStopped follows the request until the order lands.
	std::optional<bool> requestedPause;
	Uint64 requestedPauseAt = 0;
	// Show a dialog as the in-game menu of kind `menu`; it replaces any open one.
	void openDialog(InGameMenu menu, std::unique_ptr<Glob2UI::InGameDialog> dialog);
	void closeDialog();
	void openMainMenu();
	/// "Leave match?" with what leaving costs (networkMatch).
	std::unique_ptr<Glob2UI::InGameDialog> makeLeaveConfirmation() const;
	void openChat();
	void closeChat();
	void toggleHistory();
	void saveGameTo(class LoadSaveDialog &dialog);
	/// The single active in-game dialog (main menu, alliances, options, save/load,
	/// objectives, or end-of-game dialog). Non-null iff inGameMenu != IGM_NONE.
	std::unique_ptr<Glob2UI::InGameDialog> gameMenuScreen;

	///Denotes the name of the game save for saving,
	///set on loading the map	
	std::string defaultGameSaveName;
	///The save this session last wrote; saving to it again needs no overwrite confirmation
	std::string ownGameSaveName;

	bool hasEndOfGameDialogBeenShown = false;

	GameGUIMessageManager messageManager;
	std::unique_ptr<InGameScrollableHistory> scrollableText;

	/// Selects which message-history list a wrapped line is appended to.
	enum class HistoryList { Game, Chat };

	/// Continuation-line indent applied when word-wrapping script text into
	/// the chat history. Distinguishes wrapped continuation visually from a
	/// new message.
	static constexpr const char* kScriptTextContinuationIndent = "    ";
	/// timeLeft sentinel meaning "do not draw as a transient floating
	/// message". The line is still appended to the history list and remains
	/// visible only via the scrollable history overlay.
	static constexpr int kHistoryOnlyTimeoutMs = 0;
	/// Default lifetime (ms) for a transient game-event toast. Mirrors the
	/// default argument of the InGameMessage constructor; named here so
	/// callers can pass it explicitly instead of relying on the default.
	static constexpr int kGameMessageDefaultTimeoutMs = 8000;
	/// Lifetime (ms) for a transient chat broadcast — kept on screen
	/// longer than normal so multi-line broadcasts are readable before
	/// fading.
	static constexpr int kChatBroadcastTimeoutMs = 16000;

	/// Add a message to the list of messages
	void addMessage(const GAGCore::Color& color, const std::string &msgText, bool chat);
	/// Says why chat is off (the age band, or the match), in the message area.
	void showChatOff();

	//! Word-wrap \a text via setMultiLine and append every resulting line to
	//! one of the message-history lists. Both histories are LIFO
	//! (push_front), so the wrapped lines are fed in reverse to preserve
	//! the original top-to-bottom reading order on screen. \a target picks
	//! which list receives them; \a lineColor and \a lineTimeoutMs are
	//! passed straight through to each per-line InGameMessage.
	void publishMessageHistoryLines(const std::string& text, HistoryList target,
		const GAGCore::Color& lineColor, int lineTimeoutMs, const std::string& indent);

	// Message stuff
	int eventGoPosX, eventGoPosY; //!< position on map of last event
	int eventGoType; //!< type of last event
	int eventGoTypeIterator; //!< iterator to iter on ctrl + space press

	/// Game-event notifications for the viewed team, one row per situation.
	GameEventFeed eventFeed;
	/// Screen rectangle of each eventFeed row as last drawn, for click-to-jump.
	struct EventFeedHit { int x, y, w, h, mapX, mapY; };
	std::vector<EventFeedHit> eventFeedHits;
	/// Feed the viewed team's pending GameEvents into eventFeed and expire rows.
	void stepEventFeed(int viewedTeam);
	/// Draw the eventFeed rows from (x, y) down; returns the y below the last row.
	int drawEventFeed(int x, int y);
	std::optional<int> eventFeedStartY();
	EventFeedLayout eventFeedLayout(int x, int y) const;
	std::vector<GAGGUI::ui::PositionedControl> describeEventControls();
	/// Jump the camera to a feed row when (mx, my) hits one; true if it did.
	bool handleEventFeedClick(int mx, int my);
	/// Scroll so map tile (x, y) is at the centre of the view.
	void centerViewportOn(int x, int y);
	
	//! Word-wrap \a input into \a output, breaking at spaces so each line fits the
	//! message-panel pixel width (screen width minus right menu and side padding),
	//! measured via globalContainer->standardFont. Continuation lines are prefixed
	//! with \a indent. Empty input yields an empty output (no lines pushed).
	void setMultiLine(const std::string &input, std::vector<std::string> *output, std::string indent="");
	
	// The chat composer while a message is being typed.
	std::unique_ptr<InGameTextInput> typingInputScreen;

	///This manages map marks	
	MarkManager markManager;
	
	//! add a minimap mark
	void addMark(std::shared_ptr<MapMarkOrder> mmo);
	
	// Executed ticks (high half) and when the latest finished (low half, ms).
	// Written by the simulation next to each tick, sampled by drawAll.
	std::atomic<Uint64> tickClock{0};
	// The smoothed simulation tick rate the HUD shows.
	TickRateMeter tickRate;

	// Stuff for the correct working of the campaign
	Campaign* campaign;
	std::string missionName;

	GameGUIDefaultAssignManager defaultAssign;
	
	GameGUIGhostBuildingManager ghostManager;

	///Per-building GUI-side pending order state (optimistic shadow).
	///See BuildingGuiState.h. Public so render code can read pending positions.
	BuildingGuiStateMap buildingGuiState;
	std::queue<std::pair<Uint64, std::shared_ptr<Order>>> pendingBuildingReconciliations;

	///Per-client viewer state (selection + mouse). NOT simulation state — see
	///ViewState. Owned here (not on Game) and passed into MapDrawer::drawMap.
	std::unique_ptr<ViewState> viewOwner;
	ViewState &view;
	///The scene drawn this frame, extracted from `game` at the start of drawAll.
	std::unique_ptr<PresentationFrame> frameSceneOwner;
	PresentationFrame &frameScene;
	Uint64 lastTickTime = 0;
	Uint32 tickInterval = 0;
	///PresentationFrame published by the simulation thread, or null when an owner-side tool prepares a local frame
	///frameScene itself (serial execution).
	const PresentationFrame* publishedScene = nullptr;
	const SceneBuildingPanel* inputBuildingPanel();
	///Extracts frameScene; keeps the state that spans frames (the overlay map).
	std::unique_ptr<SceneExtractor> sceneExtractorOwner;
	SceneExtractor &sceneExtractor;

	///Accessor: pending value if set, else authoritative from `b`.
	Sint32 displayedPosX(const Building& b) const;
	Sint32 displayedPosY(const Building& b) const;
	Sint32 displayedMaxUnitWorking(const Building& b) const;
    void requestBuildingConstruction(const SceneBuildingPanel& building);
    void requestBuildingDestruction(const SceneBuildingPanel& building);
    bool requestWorkerAllocation(const SceneBuildingPanel& building, int requested);
    bool requestBuildingPriority(const SceneBuildingPanel& building, int requested);
    bool requestFlagRange(const SceneBuildingPanel& building, int requested);
	Sint32 displayedUnitStayRange(const Building& b) const;
	Sint32 displayedPriority(const Building& b) const;
	bool displayedClearingResource(const Building& b, int i) const;
	Sint32 displayedMinLevelToFlag(const Building& b) const;
	template<class B> Sint32 displayedMinWorkerLevelToFlag(const B& b) const { return ::displayedMinWorkerLevelToFlag(buildingGuiState,b); }
	template<class B> bool displayedExplorersRequireBombing(const B& b) const { return ::displayedExplorersRequireBombing(buildingGuiState,b); }
	std::array<Sint32, NB_UNIT_TYPE> displayedRatio(const Building& b) const;
	// The same for the selected building's panel model.
	Sint32 displayedPosX(const SnapshotBuilding& b) const;
	Sint32 displayedPosY(const SnapshotBuilding& b) const;
	Sint32 displayedPosX(const SceneBuildingPanel& b) const;
	Sint32 displayedPosY(const SceneBuildingPanel& b) const;
	Sint32 displayedMaxUnitWorking(const SceneBuildingPanel& b) const;
	Sint32 displayedUnitStayRange(const SceneBuildingPanel& b) const;
	Sint32 displayedPriority(const SceneBuildingPanel& b) const;
	bool displayedClearingResource(const SceneBuildingPanel& b, int i) const;
	Sint32 displayedMinLevelToFlag(const SceneBuildingPanel& b) const;
	std::array<Sint32, NB_UNIT_TYPE> displayedRatio(const SceneBuildingPanel& b) const;

	///Get-or-create the pending state for a building (used by GUI mutators).
	BuildingGuiState& pendingFor(Uint16 gid) { return buildingGuiState[gid]; }

	///Called from executeOrder: clear pending fields the order has now made authoritative.
	void reconcileBuildingGuiState(const std::shared_ptr<Order>& order);
	void reconcilePublishedBuildingGuiState();
	
	//! A particle is cute and only for eye candy
	struct Particle
	{
		float x, y; //!< position on screen in pixels
		float vx, vy; //!< speed in pixels per tick
		float ax, ay; //!< acceleration in pixels per tick
		int age; //!< current age of the particle
		int lifeSpan; //!< maximum age of the particle
		
		int startImg; //!< image of the particle at birth
		int endImg; //!< image of the particle at death
		Color color; //!< color (team) of this particle
	};
	
	typedef std::set<Particle*> ParticleSet;
	
	//! All particles visible on screen
	ParticleSet particles;
	//! Presentation-only randomness for eye-candy. Never use syncRand() for visual
	//! effects: the synchronized RNG belongs to the simulation and its checksums.
	std::minstd_rand effectsRandom;
	//! Uniform value in [0, 1] from effectsRandom.
	float effectsUnit() { return std::uniform_real_distribution<float>(0.f, 1.f)(effectsRandom); }
	
	//! Generate new particles if required
	void generateNewParticles(std::set<Uint16> *visibleBuildings);
	//! Update overview navigation and particle offsets after viewport movement
	void viewportChanged(int oldViewportX, int viewportX, int oldViewportY, int viewportY);
};
