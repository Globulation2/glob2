// SPDX-License-Identifier: GPL-3.0-or-later
#include "GameGUI.h"
#include "GameGUIInternal.h"
#include "InGameStatistics.h"
#include "GameGUITouch.h"
#include "GlobalContainer.h"
#include "Order.h"
#include "MapZoomControls.h"
#include "PanelButtonHit.h"
#include "TeamDisplay.h"
#include "UnitDisplayNames.h"
#include "GameGUIEventLayout.h"
#include "hive/HiveDialog.h"
#include "ConnectionOverlay.h"
#include "tutorial/TutorialGuidance.h"
#include <ui/Host.h>
#include "ui/LibraryText.h"
#include "ui/Help.h"
#include <utility>
#include <Toolkit.h>
#include <StringTable.h>
#include <algorithm>
#include <limits>
#include <optional>
#include "Building.h"
#include "Unit.h"
#include "Team.h"
#include "GameGUIDialog.h"
#include "TorusView.h"
#include "GameGUIToolManager.h"
#include "BuildingPresentation.h"
#include "render/scene/BuildingCatalogView.h"
#include "draw/PriorityRadioLayout.h"

using namespace GAGGUI::ui;
namespace
{
std::optional<int> scrollBoxValue(int local, int current, int maximum)
{
	if (local < SCROLLBOX_ARROW_WIDTH)
		return current > 0 ? std::optional<int>(current - 1) : std::nullopt;
	if (local < SCROLLBOX_BAR_WIDTH - SCROLLBOX_ARROW_WIDTH)
		return (local - SCROLLBOX_ARROW_WIDTH) * maximum /
			   (SCROLLBOX_BAR_WIDTH - 2 * SCROLLBOX_ARROW_WIDTH);
	return current < maximum ? std::optional<int>(current + 1) : std::nullopt;
}

} // namespace

static bool canHoldForHelp(const GAGGUI::ui::PositionedControl &control)
{
	return control.role != "slider" && control.role != "canvas" && control.role != "scroll" &&
		   control.key != "game/placement" && (control.tap || control.role == "label");
}

// The HUD owns its gestures. Only the card layout and painting are shared with GAG.
bool GameGUI::hudHelpEvent(const SDL_Event &event)
{
	auto &h = hudHelp;
	if (activeDialog() || typingInputScreen || scrollableText || event.type == SDL_EVENT_WINDOW_FOCUS_LOST ||
		(connectionOverlay && connectionOverlay->blocksGameplay()))
	{
		h = {};
		return false;
	}
	const bool compact = touch && touch->usesHUD();
	const bool finger = event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_UP ||
						event.type == SDL_EVENT_FINGER_MOTION;
	if ((event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which == SDL_TOUCH_MOUSEID) ||
		((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) &&
		 event.button.which == SDL_TOUCH_MOUSEID)) return true;
	const bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_FINGER_DOWN;
	const bool up = event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_FINGER_UP;
	const bool motion = event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_FINGER_MOTION;
	const auto now = SDL_GetTicks();
	if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.key == SDLK_F1 && !h.open && compact)
	{
		const auto key = touch->focusedControlKey();
		if (key.empty()) return false;
		h = {};
		h.key = key;
		h.open = true;
		return true;
	}
	if (!down && !up && !motion)
	{
		if (h.open && event.type == SDL_EVENT_KEY_DOWN)
		{
			if (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_AC_BACK) h = {};
			else if (!event.key.repeat && !h.more.empty() && (event.key.key == SDLK_RETURN || event.key.key == SDLK_F1))
			{
				++h.page;
				h.more = {};
			}
			return true;
		}
		return h.open && (event.type == SDL_EVENT_MOUSE_WHEEL || GAGCore::scrollGesture(event));
	}
	const Point at = finger ? Point{int(event.tfinger.x * globalContainer->gfx->getW()),
									int(event.tfinger.y * globalContainer->gfx->getH())}
							: motion ? Point{int(event.motion.x), int(event.motion.y)}
									 : Point{int(event.button.x), int(event.button.y)};
	if (h.open || h.dismissing)
	{
		if (down && h.open)
		{
			if (h.more.contains(at))
			{
				++h.page;
				h.more = {};
			}
			else
			{
				h = {};
				h.dismissing = true;
			}
		}
		if (up) h.dismissing = false;
		return true;
	}
	if (finger || compact) return false; // Compact controls already activate on release.
	if (motion)
	{
		if (h.pressed)
		{
			if (std::hypot(at.x - h.at.x, at.y - h.at.y) >= TouchInput::slop) h.key.clear();
			return true;
		}
		h.at = at;
		h.hover = event.motion.state == 0;
		return false;
	}
	if (event.button.button != SDL_BUTTON_LEFT) return false;
	if (up && !h.pressed) return false;
	const auto controls = describeHudControls();
	const auto target = std::find_if(controls.rbegin(), controls.rend(), [&](const auto &c) {
		return c.contains(at) && c.role != "scroll" && !c.key.ends_with("/scroll");
	});
	if (up)
	{
		const auto press = std::exchange(h, {});
		if (target != controls.rend() && press.key == target->key && press.identity == target->identity &&
			target->enabled && target->tap)
		{
			if (target->key == "game/menu" || target->key == "game/objectives" || target->key == "game/alliance")
				handleMenuIconClick(event.button);
			else
				activateHudControlAt(at, target->key);
		}
		return true;
	}
	h = {};
	if (target == controls.rend() || !canHoldForHelp(*target)) return false;
	h.key = target->key;
	h.identity = target->identity;
	h.at = at;
	h.hold.start(Uint32(now));
	h.pressed = true;
	return true;
}

void GameGUI::drawHudHelp()
{
	auto &h = hudHelp;
	if (activeDialog() || typingInputScreen || scrollableText ||
		(statisticsVisible() && statisticsHost().tooltipOpen()) ||
		(connectionOverlay && connectionOverlay->blocksGameplay()))
	{
		h = {};
		return;
	}
	const auto now = SDL_GetTicks();
	const auto &controls = *hudPaintControls;
	const auto focus = touch->focusedControlKey();
	if (!h.open && !h.pressed)
	{
		const auto it = std::find_if(controls.rbegin(), controls.rend(), [&](const auto &c) {
			return !focus.empty() ? c.key == focus : h.hover && c.contains(h.at);
		});
		const auto key = it == controls.rend() ? std::string{} : it->key;
		if (key != h.key)
		{
			h.key = key;
			h.since = now;
		}
	}
	const auto &theme = Glob2UI::inGameTheme();
	const unsigned delay = touch->usesHUD() ? HoldTimer::Duration : theme.tooltipDelayMs;
	if (h.key.empty()) return;
	if (!h.open && (h.pressed ? !h.hold.reached(Uint32(now)) : !delay || now - h.since < delay)) return;
	const auto it = std::find_if(controls.begin(), controls.end(), [&](const auto &c) { return c.key == h.key; });
	if (it == controls.end() || it->key == "game/map" || it->key.ends_with("/scroll") ||
		(h.pressed && (!it->contains(h.at) || h.identity != it->identity)))
	{
		h = {};
		return;
	}
	const auto anchor = it->clip ? it->bounds.intersect(*it->clip) : it->bounds;
	if (anchor.empty() || (hudHost && hudHost->inputBlockedAt(anchor.center())))
	{
		h = {};
		return;
	}
	if (h.pressed)
	{
		h.open = true;
		h.pressed = false;
	}
	auto &surface = *globalContainer->gfx;
	const auto p = resolvePresentation(surface, theme.touchTextScale);
	SurfaceCanvas canvas(surface, theme, p);
	auto tip = it->help;
	if (tip.summary.empty()) tip.summary = it->label;
	if (!it->disabledReason.empty()) tip.details = it->disabledReason;
	h.more = paintTooltip(canvas, theme, p, p.safe, anchor, tip, h.open, h.page,
						  focus.empty() && !touch->usesHUD() && canHoldForHelp(*it));
}

Host &GameGUI::hudInspectionHost()
{
	updateCamera();
	if (!hudHost)
		hudHost = std::make_unique<Host>(
			Glob2UI::inGameTheme(),
			[this](const Presentation &)
			{
				return semanticContext(positionedControls(describeHudControls()),
									   "hud:" + std::to_string(drawnScene().map.identity()) + ":" +
										   std::to_string(localPlayer) + ":" +
										   std::to_string(localTeamNo) + ":" +
										   std::to_string(globalContainer->replaying) + ":" +
										   std::to_string(globalContainer->liveSpectating));
			});
	hudHost->setPresentation(
		Presentation::forSurface(globalContainer->gfx->getW(), globalContainer->gfx->getH()));
	hudHost->invalidate();
	hudHost->layoutIfNeeded();
	prepareHudOwnership();
	hudHost->focus(touch ? touch->focusedControlKey() : std::string{}, true);
	return *hudHost;
}
void GameGUI::prepareHudOwnership()
{
	if (!globalContainer->gfx)
		return;
	const Rect viewport{0, 0, globalContainer->gfx->getW(), globalContainer->gfx->getH()};
	if (connectionOverlay)
		(void)connectionOverlay->describeControls(touch && touch->usesHUD(),
												  connectionOverlayArea(),
												  globalContainer->gfx->logicalUnitsPerPoint());
	const bool modal = activeDialog() || (connectionOverlay && connectionOverlay->blocksGameplay());
	std::vector<Rect> hudAbove, guideAbove, statisticsAbove;
	if (modal) {
		hudAbove.push_back(viewport);
		statisticsAbove.push_back(viewport);
	}
	const bool hiveVisible = hiveCardsVisible();
	if (hiveCards)
	{
		auto &host = hiveCards->host();
		host.layoutIfNeeded();
		if (!hiveVisible)
			hiveCards->cancelInput();
		host.setBlockedRegions(!hiveVisible ? std::vector<Rect>{viewport}
													   : std::vector<Rect>{});
		if (!modal && hiveVisible)
		{
			hudAbove.push_back(hiveCards->panelBounds());
			guideAbove.push_back(hiveCards->panelBounds());
			statisticsAbove.push_back(hiveCards->panelBounds());
		}
	}
	if (tutorialGuidance)
	{
		auto &host = tutorialGuidance->host();
		host.layoutIfNeeded();
		if (modal || (touch && touch->obscuresTutorial()))
		{
			tutorialGuidance->cancelInput();
			guideAbove = {viewport};
		}
		else if (connectionOverlay)
		{
			const auto r = connectionOverlay->panelBounds();
			guideAbove.push_back({r.x, r.y, r.w, r.h});
		}
		host.setBlockedRegions(guideAbove);
		if (!modal && (!touch || !touch->obscuresTutorial())) {
			hudAbove.push_back(tutorialGuidance->panelBounds());
			statisticsAbove.push_back(tutorialGuidance->panelBounds());
		}
	}
    if (connectionOverlay && !modal) {
        const auto r = connectionOverlay->panelBounds();
        statisticsAbove.push_back({r.x, r.y, r.w, r.h});
    }
    if (statisticsVisible()) {
        auto &host = statisticsHost();
        host.setBlockedRegions(std::move(statisticsAbove));
        if (!modal)
            hudAbove.push_back((host.popupOpen() || host.tooltipOpen()) ? viewport : statisticsBounds());
    } else if (statisticsPanel) {
        statisticsPanel->cancelEmbeddedInput();
        statisticsPanel->host().setBlockedRegions({viewport});
    }
	// Connection cards live in the positioned HUD tree itself. Its current tree
	// contains only their controls, so a network modal must not block that host.
	if (connectionOverlay && connectionOverlay->blocksGameplay() && !activeDialog())
		hudAbove.clear();
	if (hudHost)
		hudHost->setBlockedRegions(std::move(hudAbove));
}
bool GameGUI::activateHudControlAt(Point point, const std::string &prefix)
{
	const auto controls = describeHudControls();
	for (auto it = controls.rbegin(); it != controls.rend(); ++it)
		if ((prefix.empty() || it->key.starts_with(prefix)) && it->contains(point) &&
			(it->tap || std::find(it->actions.begin(), it->actions.end(), ActionKind::Activate) !=
							it->actions.end()))
		{
			// The standard host now owns human targeting as well as semantic
			// validation, including clipping and higher-surface occlusion.
			hudInspectionHost().tapAt(point);
			return true;
		}
	return false;
}
GameGUI::HudControlPaint::HudControlPaint(GameGUI &owner)
	: gui(owner), previous(owner.hudPaintControls)
{
	if (!previous)
	{
		snapshot = gui.describeHudControls();
		gui.hudPaintControls = &snapshot;
	}
}
GameGUI::HudControlPaint::~HudControlPaint()
{
	gui.hudPaintControls = previous;
}
Rect GameGUI::hudControlBounds(const std::string &key, Rect fallback)
{
	const auto fallbackControls =
		hudPaintControls ? std::vector<PositionedControl>{} : describeHudControls();
	const auto &controls = hudPaintControls ? *hudPaintControls : fallbackControls;
	for (const auto &c : controls)
		if (c.key == key || (key.starts_with("building/") && c.key.starts_with("building/") &&
							 c.key.ends_with(key.substr(8))))
			return c.bounds;
	return fallback;
}
std::vector<PositionedControl> GameGUI::describeEventControls()
{
	std::vector<PositionedControl> controls;
	const auto start = eventFeedStartY();
	if (!start)
		return controls;
	const auto layout = eventFeedLayout(32, *start);
	for (const auto &entry : layout.rows)
	{
		PositionedControl control;
		control.key = "game/events/" + std::to_string(entry.event.id);
		control.identity = std::to_string(entry.event.x) + ":" + std::to_string(entry.event.y);
		control.label = entry.event.label;
		control.help = Glob2UI::tooltip("event");
		if (entry.event.count > 1)
			control.label += " ×" + std::to_string(entry.event.count);
		control.bounds = entry.bounds;
		if (layout.mobile)
			control.clip = Rect{int(layout.area.x), int(layout.area.y), int(layout.area.w),
								int(layout.area.h)};
		control.tap = [this, x = entry.event.x, y = entry.event.y](Point)
		{ centerViewportOn(x, y); };
		controls.push_back(std::move(control));
	}
	return controls;
}
SDL_Rect GameGUI::connectionOverlayArea() const
{
	auto *gfx = globalContainer->gfx;
	const double unit = gfx->logicalUnitsPerPoint();
	const int sidebar = touch && touch->usesHUD() ? 0 : RIGHT_MENU_WIDTH;
	SDL_Rect area{0, 16, gfx->getW() - sidebar, gfx->getH() - 16};
	if (touch && touch->usesHUD())
	{
		const auto ui = touch->hudLayout();
		area = {int(ui.world.x), int(ui.status.y + ui.status.h), int(ui.world.w),
				int(ui.world.y + ui.world.h - ui.status.y - ui.status.h)};
		if (ui.world.h > ui.world.w)
		{
			area.y += int(28 * unit);
			area.h -= int(28 * unit);
		}
	}
	return area;
}
std::vector<PositionedControl> GameGUI::describeHudControls()
{
	std::vector<PositionedControl> controls;
	if (!globalContainer->gfx)
		return controls;
	auto connectionControls = connectionOverlay
								  ? connectionOverlay->describeControls(
										touch && touch->usesHUD(), connectionOverlayArea(),
										globalContainer->gfx->logicalUnitsPerPoint())
								  : std::vector<PositionedControl>{};
	if (connectionOverlay && connectionOverlay->blocksGameplay())
		return connectionControls;
	auto compose = [&]()
	{
		// The network panel owns its visible pixels before the HUD receives input.
		// Omit overlapping underlying actions rather than exposing unreachable targets.
		for (const auto &overlay : connectionControls)
			controls.erase(
				std::remove_if(
					controls.begin(), controls.end(), [&](const auto &c)
					{ return !c.actions.empty() && c.bounds.intersects(overlay.bounds); }),
				controls.end());
		controls.insert(controls.end(), std::make_move_iterator(connectionControls.begin()),
						std::make_move_iterator(connectionControls.end()));
		return std::move(controls);
	};
	const int width = globalContainer->gfx->getW(), height = globalContainer->gfx->getH();
	const int left = width - RIGHT_MENU_WIDTH, content = width - RIGHT_MENU_RIGHT_OFFSET;
	auto tr = [](const char *key) { return Toolkit::getStringTable()->getString(key); };
	auto hudButton = [&](Tooltip help, std::string key, std::string label, Rect bounds, std::function<void()> action,
					  bool enabled = true, bool selected = false)
	{
		PositionedControl c;
		c.help = std::move(help);
		c.key = std::move(key);
		c.label = std::move(label);
		c.bounds = bounds;
		c.enabled = enabled;
		c.selected = selected;
		c.tap = [action](Point) { action(); };
		controls.push_back(std::move(c));
	};
	// World presentation deliberately stays a canvas. Filtered world records are
	// provided by Hive, never copied into the UI tree.
	PositionedControl map;
	map.key = "game/map";
	map.label = "Map";
	map.role = "canvas";
	map.bounds = {0, 16, std::max(0, left), std::max(0, height - 16)};
	map.actions.clear();
	controls.push_back(map);
	if (touch && touch->usesHUD())
	{
		const auto world = touch->worldBounds();
		controls.front().bounds = {int(world.x), int(world.y), int(world.w), int(world.h)};
		auto compact = touch->describeControls();
		controls.insert(controls.end(), std::make_move_iterator(compact.begin()),
						std::make_move_iterator(compact.end()));
		return compose();
	}
	if (selectionMode == UNIT_SELECTION || selectionMode == RESOURCE_SELECTION)
	{
		const bool unit = selectionMode == UNIT_SELECTION;
		PositionedControl info;
		info.key = unit ? "game/unit-info" : "game/resource-info";
		info.label = unit ? Glob2UI::libraryText("Selected unit") : tr("[Resources]");
		info.role = "label";
		info.help = Glob2UI::tooltip(unit ? unitHelpTopic(drawnScene().panels.unit.state().typeNum) : "resources");
		info.actions.clear();
		const int y = unit ? YPOS_BASE_UNIT : YPOS_BASE_RESOURCE;
		info.bounds = {left, y, RIGHT_MENU_WIDTH, std::max(0, height - y)};
		controls.push_back(std::move(info));
	}
	auto eventControls = describeEventControls();
	controls.insert(controls.end(), std::make_move_iterator(eventControls.begin()),
					std::make_move_iterator(eventControls.end()));
	PositionedControl mini;
	mini.key = "game/minimap";
	mini.help = Glob2UI::tooltip("minimap");
	mini.label = "Minimap";
	mini.role = "canvas";
	minimap.setMapSize(drawnScene().map.getW(), drawnScene().map.getH());
	mini.bounds = minimap.imageBounds();
	mini.actions.clear();
	controls.push_back(mini);
	auto zoom = mapZoomControls(
		camera, "game/zoom",
		[this](int i)
		{
			const auto r = mapZoomControlBounds(camera, true, true)[i];
			const auto p = r.center();
			const bool ring = torusView.enabled();
			clickMapZoomControls(camera, p.x, p.y, true, true,
								 ring ? (globalContainer->gfx->getW() - RIGHT_MENU_WIDTH) / 2.0
									  : -1,
								 ring ? (globalContainer->gfx->getH() + 16) / 2.0 : -1);
			viewportX = camera.tileX();
			viewportY = camera.tileY();
			torusView.rebaseViewport(viewportX, viewportY);
		},
		true, true);
	for (auto &c : zoom)
		c.enabled = c.enabled && (torusView.enabled() || !torusView.active());
	controls.insert(controls.end(), std::make_move_iterator(zoom.begin()),
					std::make_move_iterator(zoom.end()));
	hudButton(Glob2UI::tooltip("menu"), "game/menu", tr("[Menu]"),
		   {left - IGM_ICON_HEIGHT / 2, IGM_MAIN_MENU_ICON_Y, IGM_ICON_HEIGHT, IGM_ICON_HEIGHT},
		   [this] { openMainMenu(); });
	if (!(hiddenGUIElements & HIDABLE_ALLIANCE))
		hudButton(Glob2UI::tooltip("alliance"), "game/alliance", tr("[Alliance]"),
			   {left - IGM_ICON_HEIGHT / 2, IGM_ALLIANCE_ICON_Y, IGM_ICON_HEIGHT, IGM_ICON_HEIGHT},
			   [this] { openDialog(IGM_ALLIANCE, std::make_unique<InGameAllianceScreen>(this)); });
	hudButton(Glob2UI::tooltip("objectives"), "game/objectives", tr("[Objectives]"),
		   {left - IGM_ICON_HEIGHT / 2, IGM_OBJECTIVES_ICON_Y, IGM_ICON_HEIGHT, IGM_ICON_HEIGHT},
		   [this]
		   { openDialog(IGM_OBJECTIVES, std::make_unique<InGameObjectivesScreen>(this, false)); });
	if (canChangeGameSpeed())
	{
		PositionedControl speed;
		speed.key = "game/speed";
		speed.help = Glob2UI::tooltip("speed");
		speed.label = "Game speed";
		speed.role = "stepper";
		speed.bounds = {topBarSpeedX() - 4, 0, TOP_BAR_SPEED_WIDTH, 16};
		speed.value = globalContainer->settings.gameSpeed;
		speed.range = ValueRange{Settings::GAME_SPEED_MINIMUM, Settings::GAME_SPEED_MAXIMUM, 1};
		speed.valueLabel = globalContainer->settings.getGameSpeedText();
		speed.actions = {ActionKind::Activate, ActionKind::SetValue};
		speed.tap = [this](Point) { cycleGameSpeed(true); };
		speed.perform = [this](const SemanticAction &a)
		{
			if (a.kind == ActionKind::Activate)
			{
				cycleGameSpeed(true);
				return true;
			}
			const auto *v = std::get_if<int>(&a.value);
			if (a.kind != ActionKind::SetValue || !v || *v < Settings::GAME_SPEED_MINIMUM ||
				*v > Settings::GAME_SPEED_MAXIMUM)
				return false;
			setGameSpeed(*v);
			return true;
		};
		controls.push_back(std::move(speed));
	}
	{
		// The top bar's counters are drawn as icons and numbers; describe them so
		// inspection can read the colony's state without a screenshot.
		const auto layout = topBarLayout();
		// The tick rate (index 7) is left out: it changes every frame and would churn
		// the surface revision that revision_after waits observe.
		static const char *const keys[] = {"worker-count", "explorer-count", "warrior-count",
										   "prestige",	 "win-chance",	"converted-in",
										   "converted-out"};
		static const char *const labels[] = {
			"Workers free/total", "Explorers free/total", "Warriors free/total", "Prestige",
			"Win chance (%)", "Units converted to you", "Units converted away"};
		for (int i = 0; i < 7; ++i)
		{
			PositionedControl stat;
			stat.key = std::string("game/stats/") + keys[i];
			stat.role = "label";
			stat.label = labels[i];
			stat.help = Glob2UI::tooltip(std::string("counter ") + keys[i]);
			const int x = int(layout.x[i]);
			const int next = int(layout.x[i + 1]);
			stat.bounds = {x, 0, std::max(1, next - x), 16};
			stat.value = layout.values[i];
			stat.actions.clear();
			controls.push_back(std::move(stat));
		}
	}
	{
		// The active placement tool is otherwise visible only as a cursor ghost.
		// Escape or the secondary button leaves it; both are described in game_guide.
		PositionedControl placement;
		placement.key = "game/placement";
		placement.role = "label";
		placement.help = Glob2UI::tooltip("placement");
		placement.label = "Placement tool";
		std::string value = "none";
		if (selectionMode == TOOL_SELECTION && !toolManager.getBuildingName().empty())
		{
			const auto &name = toolManager.getBuildingName();
			value = std::string(name.find("flag") != std::string::npos ? "flag:" : "building:") +
					name.substr(0, name.find('.'));
		}
		else if (selectionMode == BRUSH_SELECTION)
		{
			static const char *const zones[] = {"forbidden", "guard", "clearing", "farm"};
			const int zone = int(toolManager.getZoneType());
			value = std::string("zone:") + (zone >= 0 && zone < 4 ? zones[zone] : "area") +
					(brush.getType() == BrushTool::MODE_DEL ? ":erase" : ":paint");
		}
		placement.value = value;
		placement.bounds = {0, 0, 1, 1};
		placement.actions.clear();
		controls.push_back(std::move(placement));
	}
	if (globalContainer->replaying)
	{
		PositionedControl track;
		track.key = "replay/progress";
		track.role = "canvas";
		track.help = Glob2UI::tooltip("progress");
		track.label = "Replay progress";
		track.bounds = {0, REPLAY_BAR_Y, REPLAY_BAR_WIDTH, REPLAY_BAR_HEIGHT};
		track.actions.clear();
		controls.push_back(std::move(track));
		const auto bounds = replayPlaybackControlBounds();
		const char *keys[] = {"play", "pause", "fast-forward"};
		const char *labels[] = {"Play", "Pause", "Fast forward"};
		for (int i = 0; i < 3; ++i)
			hudButton(Glob2UI::tooltip(std::string("replay ") + keys[i]), std::string("replay/") + keys[i], labels[i], bounds[i],
				   [this, r = bounds[i]]
				   {
					   const auto p = r.center();
					   handleReplayProgressBarClick(p.x, p.y, SDL_BUTTON_LEFT);
				   });
	}
	const bool viewing = globalContainer->isViewingGame();
	const int count = viewing ? int(RDM_NB_VIEWS) : int(NB_VIEWS);
	const char *playTopics[] = {"buildings", "flags", "statistics", "graphs"};
	const char *watchTopics[] = {"spectator", "statistics", "graphs"};
	const char *playLabels[] = {"Construction", "Flags and areas", "Statistics", "Graphs"};
	const char *watchLabels[] = {"Spectator options", "Statistics", "Graphs"};
	for (int i = 0; i < count; ++i)
	{
		if (!viewing && ((1 << i) & hiddenGUIElements))
			continue;
		hudButton(Glob2UI::tooltip(viewing ? watchTopics[i] : playTopics[i]),
			"game/panel/" + std::to_string(i), viewing ? watchLabels[i] : playLabels[i],
			{left + (RIGHT_MENU_WIDTH - count * PANEL_BUTTON_WIDTH) / 2 + i * PANEL_BUTTON_WIDTH,
			 YPOS_BASE_DEFAULT - 32, PANEL_BUTTON_WIDTH, 32},
			[this, i, viewing]
			{
				if (viewing)
					replayDisplayMode = ReplayDisplayMode(i);
				else
					displayMode = DisplayMode(i);
				clearSelection();
			},
			true, viewing ? int(replayDisplayMode) == i : int(displayMode) == i);
	}
	if (selectionMode == BUILDING_SELECTION)
	{
		const auto *b = inputBuildingPanel();
		if (!b)
			return compose();
		const BuildingRef ref = b->state().identity;
		const std::string prefix =
			"building/" + std::to_string(ref.gid) + "/" + std::to_string(ref.generation) + "/";
		const auto *type = b->type;
		const bool own = !viewing && b->owner().number == localTeamNo;
		const bool allied = (b->owner().allies & Team::teamNumberToMask(localTeamNo)) != 0;
		const Rect clip{
			left, YPOS_BASE_BUILDING, RIGHT_MENU_WIDTH,
			std::max(0, height - BOTTOM_BUTTON_PRIMARY_YOFFSET - 4 - YPOS_BASE_BUILDING)};
		auto current = [this, ref]() -> const SceneBuildingPanel *
		{
			const auto *p = inputBuildingPanel();
			return p && p->state().identity == ref ? p : nullptr;
		};
		auto numeric = [&](const char *topic, std::string key, std::string label, Rect rect, int value, int minimum,
						   int maximum, std::function<int(const SceneBuildingPanel &)> readValue,
						   std::function<bool(const SceneBuildingPanel &, int)> change)
		{
			PositionedControl c;
			c.key = prefix + key;
			c.help = Glob2UI::tooltip(topic);
			c.identity = std::to_string(b->state().typeNum) + ":" + std::to_string(minimum) + ":" +
						 std::to_string(maximum);
			c.role = "slider";
			c.range = ValueRange{minimum, maximum, 1};
			c.label = std::move(label);
			c.bounds = rect;
			c.clip = clip;
			c.value = value;
			c.enabled = own;
			c.actions = {ActionKind::SetValue};
			auto apply = [this, current, readValue, change, minimum, maximum,
						  typeNum = b->state().typeNum, state = b->state().buildingState](int next)
			{
				if (next < minimum || next > maximum)
					return false;
				const auto *p = current();
				if (!p || globalContainer->isViewingGame() || p->owner().number != localTeamNo ||
					p->state().typeNum != typeNum || p->state().buildingState != state)
					return false;
				// A valid setter succeeds even when the ordinary request helper
				// deduplicates it. Keep live binding/permission checks above this.
				if (next == readValue(*p)) return true;
				return change(*p, next);
			};
			c.perform = [apply](const SemanticAction &a)
			{
				const auto *next = std::get_if<int>(&a.value);
				return a.kind == ActionKind::SetValue && next && apply(*next);
			};
			c.tap = [apply, value, maximum, rect](Point p)
			{
				if (const auto next = scrollBoxValue(p.x - rect.x, value, maximum))
					apply(*next);
			};
			controls.push_back(std::move(c));
		};
		auto option = [&](const char *topic, std::string key, std::string label, Rect rect, bool selected,
						  std::function<void(const SceneBuildingPanel &)> change)
		{
			hudButton(Glob2UI::tooltip(topic),
				prefix + key, std::move(label), rect,
				[current, change]
				{
					if (const auto *p = current())
						change(*p);
				},
				own, selected);
			controls.back().role = "option";
			controls.back().clip = clip;
		};
		int y = YPOS_BASE_BUILDING + YOFFSET_NAME + YOFFSET_ICON + YOFFSET_B_SEP +
				buildingExtraHeaderHeight(*type);
		auto bar = [&]
		{
			return Rect{content, y + YOFFSET_TEXT_BAR - buildingInfoScroll, SCROLLBOX_BAR_WIDTH,
						16};
		};
		if (type->maxUnitWorking)
		{
			if (allied && b->state().buildingState == Building::ALIVE)
				// Flags request the unit type they attract; name it, not "workers".
				numeric("workers", "workers",
						!type->isVirtual		  ? "Assigned workers"
						: type->zonable[WARRIOR]  ? "Assigned warriors"
						: type->zonable[EXPLORER] ? "Assigned explorers"
												  : "Assigned workers",
						bar(), displayedMaxUnitWorking(*b), 0,
						type->semantics.assignmentLimit,
						[this](const auto &p) { return displayedMaxUnitWorking(p); },
						[this](const auto &p, int v) { return requestWorkerAllocation(p, v); });
			y += YOFFSET_BAR + YOFFSET_B_SEP;
			y += YOFFSET_B_SEP;
			if (allied && b->state().buildingState == Building::ALIVE)
			{
				const auto layout = buildingPriorityLayout();
				for (int i = -1; i <= 1; ++i)
					option("priority", "priority/" + std::to_string(i),
						   i < 0 ? "Low priority"
						   : i   ? "High priority"
								 : "Medium priority",
						   {content + layout.x[i + 1], y + layout.y[i + 1] - buildingInfoScroll,
							PriorityRadioLayout::RADIO_SIZE, PriorityRadioLayout::RADIO_SIZE},
						   displayedPriority(*b) == i,
						   [this, i](const auto &p) { requestBuildingPriority(p, i); });
				y += layout.extraHeight;
			}
			y += YOFFSET_BAR + YOFFSET_B_SEP;
		}
		if (type->maxUnitStayRange > 0 &&
			(type->zonable[WORKER] || type->zonable[EXPLORER] || type->zonable[WARRIOR]))
		{
			if (allied)
				numeric("range", "range", "Flag range", bar(), displayedUnitStayRange(*b), 0,
						type->maxUnitStayRange,
						[this](const auto &p) { return displayedUnitStayRange(p); },
						[this](const auto &p, int v) { return requestFlagRange(p, v); });
			y += YOFFSET_BAR + YOFFSET_B_SEP;
		}
		auto rows = [&](int n, auto visible, auto add)
		{
			y += YOFFSET_B_SEP + YOFFSET_TEXT_PARA;
			for (int i = 0; i < n; ++i)
				if (visible(i))
				{
					add(i, Rect{content + 10, y - buildingInfoScroll, 12, YOFFSET_TEXT_PARA});
					y += YOFFSET_TEXT_PARA;
				}
		};
		if (allied && type->zonable[WORKER])
		{
			rows(
				MaterialCount, [&](int i) { return drawnScene().clearableMaterial(i); },
				[&](int i, Rect r)
				{
					option("clear", "clear/" + std::to_string(i), getMaterialName(i), r,
						   displayedClearingResource(*b, i),
						   [this, i](const auto &p)
						   {
							   std::array<bool, MaterialCount> next;
							   bool wire[MaterialCount];
							   for (int k = 0; k < MaterialCount; ++k)
								   next[k] = wire[k] = displayedClearingResource(p, k) ^ (k == i);
							   pendingFor(p.state().gid).pendingClearingResources = next;
							   enqueueOrder(
								   std::make_shared<OrderModifyClearingFlag>(p.state().gid, wire));
						   });
				});
			rows(
				NB_UNIT_LEVELS, [](int) { return true; },
				[&](int i, Rect r)
				{
					option("level", "worker-level/" + std::to_string(i),
						   "Minimum worker level " + std::to_string(i + 1), r,
						   displayedMinWorkerLevelToFlag(*b) == i,
						   [this, i](const auto &p)
						   {
							   pendingFor(p.state().gid).pendingMinWorkerLevelToFlag = i;
							   enqueueOrder(std::make_shared<OrderModifyMinLevelToFlag>(
								   p.state().gid, i, 2));
						   });
				});
		}
		if (allied && type->zonable[WARRIOR])
			rows(
				NB_UNIT_LEVELS, [](int) { return true; },
				[&](int i, Rect r)
				{
					option("level", "warrior-level/" + std::to_string(i),
						   "Minimum warrior level " + std::to_string(i + 1), r,
						   displayedMinLevelToFlag(*b) == i,
						   [this, i](const auto &p)
						   {
							   pendingFor(p.state().gid).pendingMinLevelToFlag = i;
							   enqueueOrder(
								   std::make_shared<OrderModifyMinLevelToFlag>(p.state().gid, i));
						   });
				});
		if (allied && type->zonable[EXPLORER])
			rows(
				EXPLORATION_FLAG_OPTION_COUNT, [](int) { return true; },
				[&](int i, Rect r)
				{
					option("bombing", "explorer/" + std::to_string(i),
						   i ? "Ground attack explorers" : "Any explorer", r,
						   displayedExplorersRequireBombing(*b) == bool(i),
						   [this, i](const auto &p)
						   {
							   pendingFor(p.state().gid).pendingExplorersRequireBombing = bool(i);
							   enqueueOrder(std::make_shared<OrderModifyMinLevelToFlag>(
								   p.state().gid, i, 1));
						   });
				});
		if (type->armor)
			y += YOFFSET_TEXT_LINE;
		if (type->maxUnitInside)
			y += YOFFSET_INFOS;
		y += buildingProjectileStatsHeight(*type);
		if (allied && buildingServiceProgressTimeout(*type))
			y += YOFFSET_PROGRESS_BAR;
		y += YOFFSET_B_SEP;
		if (type->canExchange && (b->owner().exchangeVision & Team::teamNumberToMask(localTeamNo)))
			y += (1 + HAPPINESS_COUNT) * YOFFSET_TEXT_PARA;
		for (unsigned i = 0; i < MaterialCount; ++i)
			if (!(type->canExchange && i >= HAPPINESS_BASE &&
				  i < HAPPINESS_BASE + HAPPINESS_COUNT) &&
				type->maxMaterial[i] && drawnScene().materialVisible(i))
				y += YOFFSET_RESOURCE_LINE;
		if (type->maxBullets)
			y += YOFFSET_RESOURCE_LINE;
		y += YOFFSET_RESOURCE_SECTION_PAD;
		if (allied && type->semantics.production.enabledUnitMask)
		{
			y += YOFFSET_SWARM_PROGRESS_BAR;
			for (int i = 0; i < NB_UNIT_TYPE; ++i)
				if (type->semantics.production.recipes[i].enabled)
				{
					numeric("production", "production/" + std::to_string(i),
							std::string(getUnitName(i)) + " production ratio",
							{content, y - buildingInfoScroll, SCROLLBOX_BAR_WIDTH, 16},
							displayedRatio(*b)[i], 0, MAX_RATIO_RANGE,
							[this, i](const auto &p) { return displayedRatio(p)[i]; },
							[this, i](const auto &p, int v)
							{
								auto values = displayedRatio(p);
								if (values[i] == v)
									return false;
								values[i] = v;
								pendingFor(p.state().gid).pendingRatio = values;
								enqueueOrder(std::make_shared<OrderModifySwarm>(p.state().gid,
																				values.data()));
								return true;
							});
					y += YOFFSET_SWARM_RATIO_LINE;
				}
		}
		PositionedControl scroll;
		scroll.key = prefix + "scroll";
		scroll.role = "scroll";
		scroll.label = "Building details";
		scroll.bounds = clip;
		scroll.value = buildingInfoScroll;
		scroll.actions = {ActionKind::Scroll};
		scroll.perform = [this](const SemanticAction &a)
		{
			const auto *d = std::get_if<int>(&a.value);
			if (a.kind != ActionKind::Scroll || !d)
				return false;
			buildingInfoScroll =
				int(std::clamp(static_cast<long long>(buildingInfoScroll) + *d, 0LL,
							   static_cast<long long>(buildingInfoScrollMaximum)));
			return true;
		};
		controls.insert(controls.begin(), std::move(scroll));
		if (allied && b->owner().number == drawnScene().panels.local.state().number)
		{
			std::string primary;
			if (b->state().constructionResultState == Building::REPAIR)
				primary = tr("[cancel repair]");
			else if (b->state().constructionResultState == Building::UPGRADE)
				primary = tr("[cancel upgrade]");
			else if (b->state().constructionResultState == Building::NO_CONSTRUCTION &&
					 b->state().buildingState == Building::ALIVE && !type->isBuildingSite)
			{
				if (b->state().hp < b->state().maxHp)
				{
					if (type->semantics.repairable && b->hardSpaceForRepair)
						primary = tr("[repair]");
				}
				else if (type->nextLevel != -1 && b->hardSpaceForUpgrade)
					primary = tr("[upgrade]");
			}
			if (!primary.empty())
				hudButton(Glob2UI::tooltip("construction"),
					prefix + "construction", primary,
					{content, height - BOTTOM_BUTTON_PRIMARY_YOFFSET, 128, BOTTOM_BUTTON_HEIGHT},
					[this, current]
					{
						if (const auto *p = current())
							requestBuildingConstruction(*p);
					},
					own);
			if (b->state().buildingState == Building::ALIVE ||
				b->state().buildingState == Building::WAITING_FOR_DESTRUCTION)
				hudButton(Glob2UI::tooltip("destroy"),
					prefix + "destroy",
					tr(b->state().buildingState == Building::ALIVE ? "[destroy]" : "[cancel destroy]"),
					{content, height - BOTTOM_BUTTON_SECONDARY_YOFFSET, 128, BOTTOM_BUTTON_HEIGHT},
					[this, current]
					{
						if (const auto *p = current())
							requestBuildingDestruction(*p);
					},
					own);
		}
		return compose();
	}
	if (!viewing &&
		(selectionMode == NO_SELECTION || selectionMode == TOOL_SELECTION ||
		 selectionMode == BRUSH_SELECTION) &&
		(displayMode == CONSTRUCTION_VIEW || displayMode == FLAG_VIEW))
	{
		const bool flags = displayMode == FLAG_VIEW;
		const int top = flags ? YPOS_BASE_FLAG : YPOS_BASE_CONSTRUCTION, columns = flags ? 3 : 2;
		const auto &names = flags ? flagsChoiceName : buildingsChoiceName;
		const auto &states = flags ? flagsChoiceState : buildingsChoiceState;
		const int offset = flags ? flagChoiceRow : buildingChoiceRow;
		const int rows = choiceVisibleRows(top, columns);
		for (size_t i = 0; i < names.size(); ++i)
		{
			auto r = choiceControlBounds(top, i, columns);
			// Label palette entries with the player-facing name, not the sprite key.
			// The scene has no building types until it is first extracted: until then,
			// the name before its first dot, capitalized ("inn.0.site" reads "Inn").
			std::string label = names[i].substr(0, names[i].find('.'));
			if (!label.empty())
				label[0] = char(std::toupper(static_cast<unsigned char>(label[0])));
			if (const auto *types = drawnScene().buildingTypes.get())
			{
				const BuildingCatalogView catalog(*types);
				if (const int placeable = catalog.getPlaceableTypeNum(names[i]); placeable >= 0)
					label = buildingDisplayName(*catalog.get(placeable));
			}
			hudButton(Glob2UI::tooltip(buildingHelpTopic(names[i])),
				std::string(flags ? "game/flags/" : "game/buildings/") + names[i], label, r,
				[this, name = names[i]] { setSelection(TOOL_SELECTION, (void *)name.c_str()); },
				states[i]);
			controls.back().clip = Rect{left, top, RIGHT_MENU_WIDTH, rows * 46};
		}
		if (flags)
		{
			const int zoneCount = toolManager.zoneTypeCount();
			const char *names[] = {"Forbidden area", "Guard area", "Clearing area", "Farm area"};
			for (int i = 0; i < zoneCount; ++i)
				hudButton(Glob2UI::tooltip("zone " + std::to_string(i)),
					"game/zone/" + std::to_string(i), names[i],
					{left + zoneStripButtonX(i, zoneCount), YPOS_BASE_FLAG + YOFFSET_BRUSH,
					 ZONE_STRIP_BUTTON_SIZE, ZONE_STRIP_BUTTON_SIZE},
					[this, i]
					{
						setSelection(BRUSH_SELECTION);
						brush.defaultSelection();
						toolManager.activateZoneTool(GameGUIToolManager::ZoneType(i));
					},
					true,
					brush.getType() != BrushTool::MODE_NONE && int(toolManager.getZoneType()) == i);
			const int bx = left + (RIGHT_MENU_WIDTH - BrushTool::WIDTH) / 2,
					  by = YPOS_BASE_FLAG + YOFFSET_BRUSH + ZONE_STRIP_HEIGHT;
			auto brushButton = [&](std::string key, std::string label, Rect r, bool selected)
			{
				hudButton(Glob2UI::tooltip("brush"),
					std::move(key), std::move(label), r,
					[this, r, bx, by]
					{
						setSelection(BRUSH_SELECTION);
						const auto p = r.center();
						brush.handleClick(p.x - bx, p.y - by);
						toolManager.activateZoneTool();
					},
					true, selected);
			};
			for (int i = 0; i < BrushTool::MODE_BUTTON_COUNT; ++i)
				brushButton("game/brush/mode/" + std::to_string(i), i ? "Erase area" : "Paint area",
							{bx + i * BrushTool::MODE_BUTTON_WIDTH, by,
							 BrushTool::MODE_BUTTON_WIDTH, BrushTool::MODE_ROW_HEIGHT},
							brush.getType() == unsigned(i + 1));
			for (unsigned i = 0; i < BrushTool::BRUSH_COUNT; ++i)
				brushButton("game/brush/figure/" + std::to_string(i),
							"Brush " + std::to_string(i + 1),
							{bx + int(i % BrushTool::FIGURE_COLUMNS) * BrushTool::FIGURE_CELL_SIZE,
							 by + BrushTool::MODE_ROW_HEIGHT +
								 int(i / BrushTool::FIGURE_COLUMNS) * BrushTool::FIGURE_CELL_SIZE,
							 BrushTool::FIGURE_CELL_SIZE, BrushTool::FIGURE_CELL_SIZE},
							brush.getFigure() == i);
		}
		PositionedControl scroll;
		scroll.key = flags ? "game/flags/scroll" : "game/buildings/scroll";
		scroll.role = "scroll";
		scroll.label = flags ? "Flags palette" : "Building palette";
		scroll.bounds = {left, top, RIGHT_MENU_WIDTH, rows * 46};
		scroll.value = offset;
		scroll.actions = {ActionKind::Scroll};
		scroll.perform =
			[this, flags, columns, rows, count = int(names.size())](const SemanticAction &a)
		{
			const auto *d = std::get_if<int>(&a.value);
			if (a.kind != ActionKind::Scroll || !d)
				return false;
			int &offset = flags ? flagChoiceRow : buildingChoiceRow;
			const long long delta =
				*d == 0 ? 0 : (*d > 0 ? std::max(1, *d / 46) : std::min(-1, *d / 46));
			offset = int(std::clamp(
				static_cast<long long>(offset) + delta, 0LL,
				static_cast<long long>(std::max(0, (count + columns - 1) / columns - rows))));
			return true;
		};
		controls.insert(controls.begin(), std::move(scroll));
	}
	const bool graphs =
		selectionMode == NO_SELECTION &&
		(viewing ? replayDisplayMode == RDM_STAT_GRAPH_VIEW : displayMode == STAT_GRAPH_VIEW);
	if (graphs)
	{
		const char *keys[] = {"starving", "damaged", "defense", "fertility"};
		const char *labels[] = {"Starving Map", "Damaged Map", "Defense Map", "Fertility Map"};
		const bool values[] = {showStarvingMap, showDamagedMap, showDefenseMap, showFertilityMap};
		for (int i = 0; i < 4; ++i)
			hudButton(Glob2UI::tooltip(keys[i]),
				std::string("game/overlay/") + keys[i], labels[i],
				{left + 8, YPOS_BASE_STAT + 28 + i * 24 + (viewing ? 15 : 0), 16, 16},
				[this, i, selected = values[i]]
				{
					showStarvingMap = i == 0 && !selected;
					showDamagedMap = i == 1 && !selected;
					showDefenseMap = i == 2 && !selected;
					showFertilityMap = i == 3 && !selected;
				},
				true, values[i]);
	}
	if (viewing && replayDisplayMode == RDM_REPLAY_VIEW)
	{
		const int x = left + REPLAY_PANEL_XOFFSET, y = REPLAY_PANEL_YOFFSET,
				  inc = REPLAY_PANEL_SPACE_BETWEEN_OPTIONS;
		auto toggle = [&](std::string key, std::string label, int row, bool value,
						  std::function<void(bool)> apply)
		{
			PositionedControl c;
			c.key = "spectator/" + key;
			c.help = Glob2UI::tooltip("spectator " + key);
			c.role = "toggle";
			c.label = std::move(label);
			c.bounds = {x, y + row * inc, 20, 20};
			c.value = value;
			c.selected = value;
			c.actions = {ActionKind::Activate, ActionKind::SetValue};
			c.tap = [value, apply](Point) { apply(!value); };
			c.perform = [value, apply](const SemanticAction &a)
			{
				if (a.kind == ActionKind::Activate)
				{
					apply(!value);
					return true;
				}
				const auto *v = std::get_if<bool>(&a.value);
				if (a.kind != ActionKind::SetValue || !v)
					return false;
				apply(*v);
				return true;
			};
			controls.push_back(std::move(c));
		};
		toggle("fog", "Fog of war", 1, globalContainer->replayShowFog,
			   [this](bool v)
			   {
				   globalContainer->replayShowFog = v;
				   minimap.setMinimapMode(v ? Minimap::ShowFOW : Minimap::HideFOW);
			   });
		toggle("vision", "Combined vision", 2, globalContainer->replayVisibleTeams == 0xFFFFFFFF,
			   [this](bool v)
			   {
				   globalContainer->replayVisibleTeams =
					   v ? 0xFFFFFFFF : Team::teamNumberToMask(localTeamNo);
			   });
		toggle("areas", "Show areas", 3, globalContainer->replayShowAreas,
			   [](bool v) { globalContainer->replayShowAreas = v; });
		toggle("flags", "Show flags", 4, globalContainer->replayShowFlags,
			   [](bool v) { globalContainer->replayShowFlags = v; });
		for (int i = 0; i < drawnScene().entities.teamCount; ++i)
			hudButton(Glob2UI::tooltip("team"),
				"spectator/team/" + std::to_string(i),
				displayPlayerName(drawnScene().entities.teams[i].firstPlayerName),
				{x, y + REPLAY_PANEL_PLAYERLIST_YOFFSET + (i + 1) * inc, 20, 20},
				[this, i] { selectViewedTeam(i); }, true, localTeamNo == i);
	}
	if (touch && !touch->usesHUD())
	{
		auto placement = touch->describeControls();
		controls.insert(controls.end(), std::make_move_iterator(placement.begin()),
						std::make_move_iterator(placement.end()));
	}
	return compose();
}

std::string GameGUI::placeFromAutomation(const std::string &requested, int x, int y, int searchRadius,
										 std::pair<int, int> *placedAt,
										 const std::vector<std::array<int, 4>> &reserved,
										 std::pair<int, int> *placedSize, BuildingCreateSettings *settings,
										 std::string *requestedRefusal)
{
	if (globalContainer->isViewingGame() || globalContainer->liveSpectating)
		return "Placement is unavailable while watching a game";
	struct Choice
	{
		std::string key;
		bool enabled;
	};
	std::optional<Choice> found;
	std::string available;
	auto scan = [&](const std::vector<std::string> &names, const std::vector<bool> &states)
	{
		for (size_t i = 0; i < names.size(); ++i)
		{
			const auto shortName = names[i].substr(0, names[i].find('.'));
			if (states[i])
				available += (available.empty() ? "" : ", ") + shortName;
			if (!found && (names[i] == requested || shortName == requested))
				found = Choice{names[i], bool(states[i])};
		}
	};
	scan(buildingsChoiceName, buildingsChoiceState);
	scan(flagsChoiceName, flagsChoiceState);
	if (!found)
		return "Unknown building or flag \"" + requested + "\"; placeable here: " + available;
	const BuildingCatalogView catalog(*drawnScene().buildingTypes);
	const auto typeNum = catalog.getPlaceableTypeNum(found->key);
	const auto *type = typeNum >= 0 ? catalog.get(typeNum) : nullptr;
	if (!type)
		return "Unknown building or flag \"" + requested + "\"; placeable here: " + available;
	const auto name = buildingDisplayName(*type);
	if (!found->enabled)
		return name + " is not available in this game (a lesson or scenario restriction); "
					  "placeable here: " + available;
	// Initial settings a click cannot give, checked before anything is placed.
	if (settings && settings->range && type->maxUnitStayRange <= 0)
		return "range is a flag's setting; " + name + " has none";
	if (settings && settings->builders && !type->isBuildingSite)
		return "builders is a construction site's setting; " + name + " is placed directly (pass workers)";
	const auto &map = drawnScene().map;
	if (x < 0 || y < 0 || x >= int(map.getW()) || y >= int(map.getH()))
		return "Tile (" + std::to_string(x) + ", " + std::to_string(y) + ") is outside the " +
			   std::to_string(map.getW()) + "x" + std::to_string(map.getH()) + " map";
	// A building needs ground this colony has explored (as the map shows it), and
	// never overlaps the caller's pending placements, which the click path cannot
	// see once their orders have left the queue. Flags go anywhere, as for a player.
	const Uint32 explored = Team::teamNumberToMask(localTeamNo);
	auto overlaps = [&](int ax, int aw, int bx, int bw, int size)
	{
		const int d = ((bx - ax) % size + size) % size;
		return d < aw || size - d < bw;
	};
	// Why spots were refused, to say so when none is found.
	int triedSpots = 0, unexploredSpots = 0, reservedSpots = 0;
	std::string lastRefusal; // why the latest spot tried was not usable
	auto usable = [&](int tx, int ty)
	{
		++triedSpots;
		for (const auto &r : reserved)
			if (overlaps(tx, type->width, r[0], r[2], int(map.getW())) &&
				overlaps(ty, type->height, r[1], r[3], int(map.getH())))
			{
				++reservedSpots;
				lastRefusal = "it overlaps one of your pending placements";
				return false;
			}
		if (type->isVirtual)
			return true;
		for (int dy = 0; dy < type->height; ++dy)
			for (int dx = 0; dx < type->width; ++dx)
				if (!map.isMapDiscovered(tx + dx, ty + dy, explored))
				{
					++unexploredSpots;
					lastRefusal = "its ground is not all explored";
					return false;
				}
		return true;
	};
	// Whether the requested footprint itself is unexplored (counted before searching).
	bool requestedUnexplored = false;
	if (!type->isVirtual)
		for (int dy = 0; dy < type->height && !requestedUnexplored; ++dy)
			for (int dx = 0; dx < type->width && !requestedUnexplored; ++dx)
				requestedUnexplored = !map.isMapDiscovered(x + dx, y + dy, explored);
	if (placedSize)
		*placedSize = {type->width, type->height};
	// Place through the click path, then restore whatever tool the player had.
	const auto previousMode = selectionMode;
	const auto previousBuilding = toolManager.getBuildingName();
	const auto previousZone = toolManager.getZoneType();
	toolManager.activateBuildingTool(found->key);
	// With a search radius, try rings of tiles around (x, y), nearest first.
	bool placed = false;
	const int w = int(map.getW()), h = int(map.getH());
	// Each attempt starts from the requested settings; the successful one says what it sent.
	const auto requestedSettings = settings ? std::optional<BuildingCreateSettings>(*settings) : std::nullopt;
	for (int r = 0; r <= searchRadius && !placed; ++r)
		for (int dy = -r; dy <= r && !placed; ++dy)
			for (int dx = -r; dx <= r && !placed; ++dx)
			{
				if (std::max(std::abs(dx), std::abs(dy)) != r)
					continue;
				const int tx = ((x + dx) % w + w) % w, ty = ((y + dy) % h + h) % h;
				if (!usable(tx, ty))
				{
					if (r == 0 && requestedRefusal)
						*requestedRefusal = lastRefusal;
					continue;
				}
				if (settings)
					*settings = *requestedSettings;
				if (toolManager.placeBuildingTopLeft(tx, ty, localTeamNo, settings))
				{
					placed = true;
					if (placedAt)
						*placedAt = {tx, ty};
				}
				else if (r == 0 && requestedRefusal)
					*requestedRefusal = type->isVirtual ? "another of your flags is on that tile"
														: "the ground is not clear (water, a resource, rocks or a "
														  "building, or a site still being created)";
			}
	if (previousMode == TOOL_SELECTION && !previousBuilding.empty())
		toolManager.activateBuildingTool(previousBuilding);
	else if (previousMode == BRUSH_SELECTION)
		toolManager.activateZoneTool(previousZone);
	else
		toolManager.deactivateTool();
	if (placed)
		return {};
	if (drawnScene().panels.local.state().noMoreBuildingSitesCountdown != 0)
		return "Too many new construction sites at once; wait a moment and try again";
	std::string reason = "No room for " + name + " (" + std::to_string(type->width) + "x" +
						 std::to_string(type->height) + " tiles) with its top-left at (" + std::to_string(x) +
						 ", " + std::to_string(y) + ")" +
						 (searchRadius ? " or within " + std::to_string(searchRadius) + " tiles of it" : "") + ": ";
	if (requestedUnexplored)
		reason += "ground there is unexplored (a building needs ground your colony has seen). ";
	if (searchRadius)
	{
		const int blocked = triedSpots - unexploredSpots - reservedSpots;
		reason += "of " + std::to_string(triedSpots) + " spots tried, " + std::to_string(unexploredSpots) +
				  " had unexplored ground, " + std::to_string(reservedSpots) +
				  " overlapped your pending placements and " + std::to_string(blocked) +
				  (type->isVirtual ? " already had one of your flags. " : " were not clear ground. ");
	}
	else if (!requestedUnexplored)
		reason += type->isVirtual ? "a flag cannot share a tile with another of your flags, "
									"or overlap your pending placements. "
								  : "a building needs clear ground (no water, resources, rocks "
									"or other buildings) away from your pending placements. ";
	if (unexploredSpots && unexploredSpots == triedSpots)
		reason += "Explore there first (an explorer flag or explorers from a Swarm), or place nearer your colony";
	else if (!searchRadius)
		reason += "Pass near to search around it";
	else
		reason += "Try a larger search_radius or another spot";
	return reason;
}

std::optional<int> GameGUI::localWinChancePercent() const
{
	// The same number as the top bar (localWinChanceText): the local side's own chance only.
	const auto &scene = drawnScene();
	const int team = scene.panels.local.state().number;
	const auto &chances = scene.panels.hud.winChances;
	if (!scene.panels.local.record || team < 0 || size_t(team) >= chances.size())
		return std::nullopt;
	return std::clamp((chances[team].permille + 5) / 10, 0, 99);
}

std::string GameGUI::setGameSpeedFromAutomation(int speed)
{
	if (!canChangeGameSpeed())
		return "Game speed is fixed in this match (network games run at normal speed)";
	if (speed < Settings::GAME_SPEED_MINIMUM || speed > Settings::GAME_SPEED_MAXIMUM)
		return "Game speed must be " + std::to_string(Settings::GAME_SPEED_MINIMUM) + ".." +
			   std::to_string(Settings::GAME_SPEED_MAXIMUM) + " (0 is normal speed)";
	setGameSpeed(speed);
	return {};
}

std::string GameGUI::setAllianceFromAutomation(int otherTeam, std::optional<bool> allied,
											   std::optional<bool> mapVision, std::optional<bool> foodVision,
											   std::optional<bool> marketVision)
{
	// Exactly the Alliance dialog's choices: the same availability rules, and the same
	// SetAllianceOrder its OK sends, with every other team's settings left as they are.
	const auto &scene = drawnScene();
	if (!scene.world.session || globalContainer->replaying || globalContainer->isViewingGame())
		return "Alliances can only be changed while playing a match";
	if (hiddenGUIElements & HIDABLE_ALLIANCE)
		return "This game hides the Alliance dialog (a lesson or scenario restriction)";
	// Teams Fixed (a Game Rules option, on by default) locks the dialog's alliance column;
	// its shared-vision toggles stay available.
	if (scene.world.session->fixedAlliances && allied &&
		*allied != ((scene.entities.teams[localTeamNo].allies & Team::teamNumberToMask(otherTeam)) != 0))
		return "Alliances are fixed for this match (Game Rules: Teams Fixed); shared map, food "
			   "and market vision can still change";
	const int teams = scene.entities.teamCount;
	if (otherTeam < 0 || otherTeam >= teams)
		return "There is no team " + std::to_string(otherTeam) + ": teams are 0.." + std::to_string(teams - 1) +
			   " (game_alliance with only team lists them)";
	if (otherTeam == localTeamNo)
		return "Team " + std::to_string(otherTeam) + " is your own; pass another team's number";
	const auto &local = scene.entities.teams[localTeamNo];
	const Uint32 self = Team::teamNumberToMask(localTeamNo), other = Team::teamNumberToMask(otherTeam);
	const auto set = [&](Uint32 mask, std::optional<bool> value)
	{ return !value ? mask : *value ? mask | other : mask & ~other; };
	const Uint32 allies = set(local.allies | self, allied);
	Uint32 enemies = 0;
	// The dialog fires on every team it is not allied with, and always on teams that
	// no player controls.
	for (int t = 0; t < teams; ++t)
		if (t != localTeamNo && (!(allies & Team::teamNumberToMask(t)) || scene.entities.teams[t].playersMask == 0))
			enemies |= Team::teamNumberToMask(t);
	enqueueOrder(std::make_shared<SetAllianceOrder>(localTeamNo, allies & ~enemies, enemies,
													set(local.exchangeVision, marketVision),
													set(local.foodVision, foodVision),
													set(local.otherVision, mapVision)));
	return {};
}

GameGUI::AutomationCreate GameGUI::createDefaultsFromAutomation(const std::string &requested)
{
	AutomationCreate result;
	std::string key, available;
	bool enabled = false;
	auto scan = [&](const std::vector<std::string> &names, const std::vector<bool> &states)
	{
		for (size_t i = 0; i < names.size(); ++i)
		{
			const auto shortName = names[i].substr(0, names[i].find('.'));
			if (states[i])
				available += (available.empty() ? "" : ", ") + shortName;
			if (key.empty() && (names[i] == requested || shortName == requested))
				key = names[i], enabled = states[i];
		}
	};
	scan(buildingsChoiceName, buildingsChoiceState);
	scan(flagsChoiceName, flagsChoiceState);
	if (key.empty() || !enabled)
	{
		result.error = (key.empty() ? "Unknown building or flag \"" + requested + "\"" : requested + " is not available in this game") +
					   "; placeable here: " + available;
		return result;
	}
	const BuildingCatalogView catalog(*drawnScene().buildingTypes);
	result.typeNum = catalog.getPlaceableTypeNum(key);
	const auto *type = result.typeNum >= 0 ? catalog.get(result.typeNum) : nullptr;
	if (!type)
	{
		result.error = "Unknown building or flag \"" + requested + "\"";
		return result;
	}
	// The same defaults GameGUIToolManager uses for a click.
	result.workers = defaultAssign.getDefaultAssignedUnits(drawnScene(), result.typeNum);
	result.futureWorkers = defaultAssign.getDefaultAssignedUnits(drawnScene(), catalog.getFinishedTypeNum(key));
	if (type->zonable[WORKER] || type->zonable[WARRIOR] || type->zonable[EXPLORER])
		result.range = globalContainer->settings.buildingRadius(drawnScene().world.catalogs->buildingFingerprint, *type);
	if (type->isVirtual && result.range < 0)
		result.range = type->defaultUnitStayRange;
	return result;
}

std::string GameGUI::announcedOutcome() const
{
	if (!hasEndOfGameDialogBeenShown)
		return {};
	const auto &hud = drawnScene().panels.hud;
	if (hud.localDraw)
		return "draw";
	return hud.localState().won ? "won" : hud.localState().lost ? "lost" : "";
}

void GameGUI::centreViewOnTile(double x, double y)
{
	const int oldX = viewportX, oldY = viewportY;
	camera.originX = x * 32 - camera.visibleW() / 2;
	camera.originY = y * 32 - camera.visibleH() / 2;
	camera.normalize();
	viewportX = camera.tileX();
	viewportY = camera.tileY();
	viewportChanged(oldX, viewportX, oldY, viewportY);
}
