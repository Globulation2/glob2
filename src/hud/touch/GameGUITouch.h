// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <TouchInput.h>
#include <ScrollPhysics.h>
#include <GestureScroll.h>
#include "TouchInteractionSession.h"
#include "TouchDial.h"
#include "TouchCard.h"
#include "BrushHUD.h"
#include <ui/HoldTimer.h>
#include <ui/PositionedControls.h>
#include "MetricCatalog.h"
#include <SDL3/SDL.h>
#include <string>
#include <optional>
#include <memory>
#include <vector>
#include <utility>
#include <array>
namespace GAGGUI::ui
{
class UIDialog;
}
namespace GAGCore
{
class DrawableSurface;
class Sprite;
class Font;
}
#include "sim/EntityRef.h"
class GameGUI;
struct SceneBuildingPanel;
#include "render/scene/SceneEntities.h"
class Building;
class Unit;
class Minimap;
class Order;
class GameGUITouch
{
  public:
    bool needsStatisticsHistory() const { return statsOpen; }
    // Foreground tools temporarily own painting and input above the world.
    bool obscuresTutorial() const { return usesHUD() && (statsOpen || lensVisible() || peekOpen); }
    void closeStatistics() { statsOpen = false; }
    GAGCore::ViewRect statisticsContentRect() const { return statsLayout().body; }
	explicit GameGUITouch(GameGUI &gui);
	~GameGUITouch();
	bool process(SDL_Event &event);
	void cancel(bool preservePreview = false);
	// Per-frame momentum for the map and the HUD panels; `now` is the frame clock.
	void advanceScroll(Uint64 now);
	// Stop the map coasting (a deliberate jump elsewhere is about to move it).
	void stopMapMotion() { mapMotion.interrupt(); }
	// Stop every coasting or bouncing surface where it is.
	void stopScrolling();
	void dismissMapPanels();
	bool scrollAnimating() const;
	void prepareDraw();
	//! Holds layout() fixed while one frame is painted. Painting and control
	//! description resolve it dozens of times per frame from state that only
	//! input, prepareDraw() and the next scene change. Open it after
	//! prepareDraw(); nested frames share the outer result.
	class LayoutFrame
	{
	  public:
		explicit LayoutFrame(GameGUITouch *touch);
		~LayoutFrame();
		LayoutFrame(const LayoutFrame &) = delete;
		LayoutFrame &operator=(const LayoutFrame &) = delete;

	  private:
		GameGUITouch *touch;
	};
	//! Tests set this to recompute layout() on every call inside a LayoutFrame
	//! and fail when painting changed one of its inputs.
	static inline bool verifyLayoutFrames = false;
	// Share the cached prestige (school book) and win chance (trophy) artwork
	// with the compact desktop statistics bar.
	void drawPrestigeIcon(GAGCore::ViewPoint center, double logicalSize);
	void drawWinChanceIcon(GAGCore::ViewPoint center, double logicalSize);
	void drawControls();
	void drawRailTools();
	void drawKeyboardFocus();
	bool active() const { return touchActive || usesHUD(); }
	bool usesHUD() const;
	//! GLOB2_TABLET_HUD=panel: tablets keep the floating top-right panels.
	static bool tabletPanelRequested();
	//! Whether a touch HUD in this window (points, before safe-area insets) with
	//! this resolved layout is a tablet: the Tablet interface wherever its
	//! spacious layout fits; otherwise, unless Phone or Compact was chosen, a
	//! window whose shortest side is at least 600 points, like Android's sw600dp.
	static bool isTablet(GAGCore::ViewRect windowPoints, bool spacious);
	//! The last computed layout's tablet flag, for measurements made during layout.
	mutable bool tabletLayout = false;
	//! Tablets: the rail's OK/Cancel (placement) or Done (zones) while a tool is active.
	std::vector<GAGCore::ViewRect> railToolRects(const GAGCore::MobileLayout &ui) const;
	//! Top of a panel `height` tall centred in the tablet thumb band (drawable units).
	double tabletBandTop(const GAGCore::MobileLayout &ui, double height) const;
	//! The phone HUD's regions in window points (status strip, world, actions).
	GAGCore::MobileLayout hudLayout() const { return layout(); }
	GAGCore::ViewRect worldBounds() const { return world(); }
	//! Safe notification area below the statistics, minimap and selection header.
	GAGCore::ViewRect notificationBounds() const;
	void drawHUD();
	void drawPanel();
	bool hasPreview() const { return preview.has_value(); }
	std::vector<GAGGUI::ui::PositionedControl> describeControls();
	std::string focusedControlKey();

  private:
	friend class GameGUITouchHarness;
	friend struct TranslationPreviewAccess;
	friend class MobileGalleryGameplay;
	friend struct TranslationPreviewAccess;
	GameGUI &gui;
	TouchDial::Painter dialPainter;
	// Tablet cards and buttons; labels drawn on them take the tone's ink.
	TouchCard::Painter cards;
	std::optional<GAGCore::Color> labelInk;
	void drawCard(GAGCore::ViewRect rect, TouchCard::Style style, const std::string &label = {},
				  double textScale = .9);
	//! Tablet styles as given; phones get the compact preset (2/3 radius, tight shadows).
	TouchCard::Style styled(TouchCard::Style style) const;
	void paintCard(GAGCore::ViewRect rect, TouchCard::Style style) { cards.draw(rect, styled(style)); }
	// The dialog GameGUI is showing (menu, chat composer or history); the HUD
	// yields to it and never synthesizes its input.
	GAGGUI::ui::UIDialog *activeDialog() const;
	void menuAction(int action);
	void activateNavigation(int button);
	bool controlAllowed(const std::string &key, GAGGUI::ui::ActionKind kind);
	bool scrollAllowed(int surface);
	bool inputBlocked(GAGCore::ViewPoint point);
	bool pointerControlAllowed(GAGCore::ViewPoint point);
	std::string pointerControlKey(GAGCore::ViewPoint point);
	std::optional<GAGCore::ViewRect> labelClip;
	std::vector<std::string> pointLines(const std::string &text, double width,
										double textScale = 1.15) const;
	const SceneBuildingPanel *allocationBuilding() const;
	GAGCore::ViewRect allocationRect() const;
	GAGCore::ViewRect panelContent() const;
	void drawAllocation();
	struct BuildingInventory
	{
		GAGCore::ViewRect bounds;
		std::vector<std::pair<GAGCore::ViewRect, std::string>> cells;
	};
	// Measurement is also used while resolving layout; never calls layout().
	BuildingInventory buildingInventory(const GAGCore::MobileLayout &ui) const;
	void drawSelectionHeader(GAGCore::ViewRect rect, GAGCore::Sprite *sprite, int frame,
		const std::string &text);
	bool showsBuildPalette() const;
	struct PaletteItem
	{
		std::string name;
		bool enabled;
	};
	std::vector<PaletteItem> paletteItems() const;
	void activatePalette(const PaletteItem &item);
	GAGCore::ViewRect paletteItemRect(size_t index) const;
	// Compact phones show the palette as a rail rising from the thumb corner;
	// the persistent (Spacious) panel keeps its top-down grid.
	bool paletteRail(const GAGCore::MobileLayout &ui) const;
	// One choice's size in points, including its name (`ui` may be in any unit).
	struct PaletteCell
	{
		double w, h;
		double label;		// Height of the name beneath the icon; 0 when beside it.
		bool beside = false; // The name sits to the icon's right.
	};
	PaletteCell paletteCell(const GAGCore::MobileLayout &ui) const;
	// The translated name of a palette choice ("inn", "warflag.0.finished", "zone:1").
	static std::string choiceName(const std::string &name);
	// A name kept inside its rectangle: smaller text before clipped or split words.
	void drawFittedLabel(GAGCore::ViewRect rect, const std::string &text, double textScale);
	// A square patch of ground marked as the zone looks on the map, centred in `box`.
	// `zone` is a GameGUIToolManager::ZoneType; a clip keeps scrolled choices in their panel.
	void drawZoneIcon(GAGCore::ViewRect box, int zone, const SDL_Rect *clip = nullptr);
	// Phones: the building or flag being placed, named above the OK/Cancel bar.
	void drawPlacementName();
	int paletteColumns(const GAGCore::MobileLayout &ui) const;
	double paletteScrollSign() const;
	std::optional<PaletteItem> paletteItemAt(GAGCore::ViewPoint point) const;
	std::optional<TouchPlacementSession> placement;
	// Preview contact pans while held; releasing it never commits construction.
	std::optional<TouchPlacementSession> placementHold;
	std::optional<TouchAllocationSession> allocation;
	bool processAllocationPointer(const SDL_Event &event, GAGCore::ViewPoint point);
	TouchStrokeSession stroke;
	std::optional<TouchDeferredStroke> deferredStroke;
	// Zone painting with one thumb: the brush rail, a Pan mode, panning while a
	// held stroke touches a map edge, and undo of the last stroke's changes.
	BrushHUD::Layout brushHUD() const;
	std::vector<GAGCore::ViewRect> brushBarButtons() const; // Forbid, Guard, Clear, [Farm,] Done.
	bool brushPan = false;
	int railTouched = -1;
	std::optional<TouchPlacementSession> strokeHold;
	bool edgePan(GAGCore::ViewPoint point, std::uint64_t &lastUpdate);
	struct ZoneUndo
	{
		std::vector<std::shared_ptr<Order>> orders; // Inverse orders for the changed cells only.
		std::vector<std::pair<size_t, bool>> displayed; // Displayed-view bits to restore.
		int zone = 0;
		std::uint64_t expires = 0;
	};
	std::optional<ZoneUndo> zoneUndo;
	void applyZoneUndo();
	void replayStroke(const TouchStrokeSession &completed);
	bool strokeMatchesTool(const TouchStrokeSession &candidate) const;
	void commitDeferredStroke();
	bool processPalettePointer(const SDL_Event &event, GAGCore::ViewPoint point);
	// Flags move by dragging them; a drag anywhere else still pans the map.
	std::optional<TouchFlagSession> flagDrag;
	const SnapshotBuilding* grabbableFlag(GAGCore::ViewPoint point);
	const SnapshotBuilding* draggedFlag() const;
	void beginFlagDrag(const SnapshotBuilding &flag, TouchPlacementSession::Pointer pointer, GAGCore::ViewPoint point);
	void advanceFlagDrag();
	void releaseFlagDrag(bool restore);
	UnitRef unitAt(GAGCore::ViewPoint point, double reachPoints = 0) const;
	void advancePlacement();
	void updatePlacementPreview(GAGCore::ViewPoint point);
	bool commitPlacement();
	std::unique_ptr<Minimap> hudMinimap;
	struct HudLayout
	{
		GAGCore::ViewRect minimap, stats, identity;
		std::array<GAGCore::ViewRect, 7> cells; // 6 is the local win chance
	};
	HudLayout hudLayout(const GAGCore::MobileLayout &ui) const;
	GAGCore::ViewRect statRect(const HudLayout &hud, int index) const;
	// The speed chevrons' tap target (the last stat cell); empty where speed is fixed.
	GAGCore::ViewRect speedRect() const;
	GAGCore::ViewRect minimapRect() const;
	void drawMinimap();
	void navigateMinimap(GAGCore::ViewPoint point);
	void navigateMinimapIn(Minimap &minimap, GAGCore::ViewRect rect, int size, GAGCore::ViewPoint point);
	// Compact tactical tools: a lens strip in the thumb corner (overlays, health
	// bars, statistics, the map peek, history, marks, chat), a legend for the
	// active overlay, and a large map peek for one-thumb navigation.
	struct Lens
	{
		std::string label;
		int action;
		bool selected;
		const char *topic;
	};
	bool lensOpen = false;
	bool lensVisible() const;
	std::vector<Lens> lenses() const;
	std::vector<GAGCore::ViewRect> lensRects(const GAGCore::MobileLayout &ui) const;
	void drawLenses();
	GAGCore::ViewRect overlayLegendRect() const;
	void drawOverlayLegend();
	bool peekOpen = false;
	std::unique_ptr<Minimap> peekMinimap;
	std::optional<std::uint64_t> minimapPress;
	GAGCore::ViewRect peekRect() const; // The map square.
	std::vector<GAGCore::ViewRect> peekButtons() const; // Done, zoom out, zoom in (thumb side last).
	void navigatePeek(GAGCore::ViewPoint point);
	void drawPeek();
	// Statistics uses the same topics and metric list as the desktop sidebar.
	// The header owns dismissal; the embedded host owns body scrolling.
	bool statsOpen = false;
	double statsDrag = 0;
	void dragStatistics(double deltaPoints);
	struct StatsLayout
	{
		GAGCore::ViewRect sheet, close, title, body;
	};
	StatsLayout statsLayout() const;
	void drawStats();
	void drawBuildPalette();
	bool inspectingResource() const;
	struct ResourceInfo { std::string name, amount; int sprite = 0; unsigned resource = 0; };
	std::optional<ResourceInfo> resourceInfo() const;
	void drawResourceInfo();
	struct TacticalAction
	{
		std::string label;
		int action;
		const char *topic;
	};
	std::vector<TacticalAction> tacticalActions() const;
	void drawTacticalPanel();
	std::vector<std::pair<std::string, std::string>> unitInfoRows() const;
	void drawUnitPanel();
	bool inspectingReadOnly() const;
	GAGCore::ViewRect readOnlyCloseRect() const;
	// Survives selection invalidation before prepareDraw in threaded clients.
	bool readOnlyPanelShown = false;
	void tapBuildPalette(GAGCore::ViewPoint point);
	struct BuildingAction
	{
		std::string label;
		int kind, value = 0;
		bool selected = false;
		const char *topic = "";
	};
	//! Whether a building is selected for inspection (GUI state; for layout and input).
	bool inspecting() const;
	//! The inspected building as last drawn (the frame's PresentationFrame); null when none or not
	//! extracted yet. For drawing its fields.
	const SceneBuildingPanel *inspectedBuilding() const;
	std::vector<BuildingAction> buildingActions() const;
	// Shared geometry for painting, hit testing, sliders and accessibility.
	std::vector<GAGCore::ViewRect> buildingActionBoxes(double width) const;
	GAGCore::ViewRect buildingActionRect(size_t index) const;
	double buildingActionsHeight(double width) const;
	void drawBuildingActions();
	bool drawTabletAction(const BuildingAction &row, GAGCore::ViewRect rect);
	void tapBuildingAction(GAGCore::ViewPoint point);
	void applyDiscreteAction(const SceneBuildingPanel &building, const BuildingAction &row);
	bool performBuildingAction(const BuildingAction &row, const GAGGUI::ui::SemanticAction &action);
	void setRatio(const SceneBuildingPanel &building, int type, int value);
	void cycleRatio(const SceneBuildingPanel &building, int type);
	// Compact (phone) inspectors are a thumb dial: concentric quarter rings in
	// the thumb corner for workers, priority and a ratio or range, with chips
	// for discrete choices and actions. Spacious panels keep the row list.
	struct DialLayout
	{
		TouchDial::Geometry geometry;
		GAGCore::ViewRect header, chips, destroy, destroyLabel, bounds;
		bool portrait = true;
	};
	struct DialRegion
	{
		enum Part { Arc, Minus, Plus, Segment, RatioButton, Toggle, Radio, Destroy, Chip } part = Chip;
		BuildingAction action;
		int ring = -1, maximum = 0;
		double from = 0, to = 0; // Sweep angles covered by the region.
		double sliderFrom = 0, sliderTo = 0; // Sweep of the whole slider (Arc only).
		GAGCore::ViewRect box;	// Chips; a thumb-sized box around ring regions.
	};
	struct DialChips
	{
		std::vector<BuildingAction> actions;
		std::vector<GAGCore::ViewRect> boxes;
		bool fits = true;
	};
	DialChips dialChips(const DialLayout &dial) const;
	bool usesDial() const;
	bool usesDial(const GAGCore::MobileLayout &ui) const;
	DialLayout dialLayout(const GAGCore::MobileLayout &ui) const;
	std::vector<DialRegion> dialRegions() const;
	std::string buildingControlKey(const BuildingAction &row, std::optional<DialRegion::Part> part = {}) const;
	bool buildingControlAllowed(const BuildingAction &row, std::optional<DialRegion::Part> part = {});
	GAGCore::ViewRect dialRegionBounds(const DialRegion &region) const;
	std::optional<DialRegion> dialRegionAt(GAGCore::ViewPoint point) const;
	GAGCore::ViewPoint dialActionPoint(int kind, int value, int side) const;
	void tapDial(const SceneBuildingPanel &building, const DialRegion &region, GAGCore::ViewPoint point);
	void drawDial();
	std::array<int, 3> dialRatios() const;
	void commitRatios(const SceneBuildingPanel &building, const std::array<int, 3> &ratios);
	std::string helpTarget;
	GAGCore::ViewPoint helpOrigin{};
	GAGGUI::ui::HoldTimer helpHold;
	void checkHelpHold();
	int heldActionKind = -1, heldActionValue = 0;
	std::string heldActionLabel;
	bool heldActionConfirmation = false;
	int heldBuildingState = -1, heldConstructionState = -1;
	std::optional<BuildingAction> actionAt(GAGCore::ViewPoint point) const;
	double actionScroll = 0;
	bool confirmDestroy = false;
	BuildingRef lastInspectedBuilding;
	void drawPointLabel(GAGCore::ViewRect rect, const std::string &text, double textScale = 1.15,
						bool leading = false, int lineHeight = 0);
	std::string navigationLabel(int index) const;
	int navigationLabelLineHeight(const std::vector<std::string> &lines) const;
	GAGCore::ViewRect navigationLabelRect(const GAGCore::MobileLayout &ui, int index) const;
	struct NavigationMeasurement
	{
		const GAGCore::Font *font = nullptr;
		std::uint64_t fontRevision = 0;
		const void *strings = nullptr;
		std::uint64_t stringsRevision = 0;
		double width = 0, unit = 0, growth = 0, height = 0;
		int lineHeight = 0, columns = 6;
		bool replay = false;
		std::array<std::string, 6> labels;
	};
	const NavigationMeasurement &measureNavigation(double width) const;
	GAGCore::ViewRect navigationButtonRect(const GAGCore::MobileLayout &ui, int index) const;
	int navigationButtonAt(const GAGCore::MobileLayout &ui, GAGCore::ViewPoint point) const;
	mutable std::optional<NavigationMeasurement> navigationMeasurement;
	BuildingRef ownerBuilding;
	const void *ownerDialog = nullptr;
	bool panelOpen = false;
	bool showStatistics = false;
	bool restorePalette = false, previousPanelOpen = false;
	int previousDisplayMode = 0;
	bool swallowMouseRelease = false, ignoreTouchSequence = false;
	double panelScroll = 144;
	bool scenarioMessageCollapsed = false;
	std::string scenarioMessageText;
	std::vector<std::string> scenarioMessageLines;
	double scenarioMessageWidth = 0, scenarioMessageScroll = 0;
	const GAGCore::Font *scenarioMessageFont = nullptr;
	int scenarioMessageLanguage = -1, scenarioMessageFontHeight = 0, scenarioMessageTextWidth = 0, scenarioMessageTextHeight = 0;
	int scenarioMessageLineStep = 24; // authored font pixels; converted to points by scenarioMessagePitch()
	double scenarioMessagePitch() const;
	double scenarioMessageFooterHeight() const;
	GAGCore::ViewRect scenarioMessageRect() const;
	GAGCore::ViewRect scenarioMessageContinueRect() const;
	GAGCore::ViewRect scenarioMessageCollapseRect() const;
	void prepareScenarioMessage();
	void drawScenarioMessage();
	GAGCore::MobileLayout layout() const;
	GAGCore::MobileLayout computeLayout() const;
	int layoutFrames = 0;
	mutable std::optional<GAGCore::MobileLayout> frameLayout;
	// Edge-hugging controls the host is asked to keep free of system gestures;
	// synchronised only when the set changes.
	std::vector<GAGCore::ViewRect> gestureExclusion;
	int gestureExclusionUpdates = 0;
	void syncGestureExclusion();
	void clampScroll();
	// HUD panel offsets with momentum and bounce; clampScroll() keeps them and
	// the plain scroll variables in step.
	GAGCore::TrackedScrollAxis panelAxis, actionAxis, scenarioMessageAxis;
	GAGCore::GestureScrollController nativeScroll;
	Uint64 nativeSequence = 0;
	int nativePanel = 0; // 1 palette, 2 inspector actions, 3 scenario message; retained for cancelled tails
	bool nativeScrolling = false;
	GAGCore::TrackedScrollAxis &nativeAxis() { return nativePanel == 3 ? scenarioMessageAxis : nativePanel == 2 ? actionAxis : panelAxis; }
	double &nativeOffset() { return nativePanel == 3 ? scenarioMessageScroll : nativePanel == 2 ? actionScroll : panelScroll; }
	GAGCore::ScrollMotion mapMotion;
	Uint64 mapDragStartTime = 0;
	double scenarioMessageMaximum() const;
	Uint64 lastStepTime = 0;
	// Momentum only follows real fingers; the synthetic mouse finger drags.
	bool fingerIsTouch = false;
	Uint64 eventTime(const SDL_Event &event) const;
	GAGCore::TouchInput gesture;
	std::optional<Uint32> lastMapTapTicks;
	GAGCore::ViewPoint lastMapTapPoint{};
	// First contact of the current touch sequence, for tap/drag decisions
	// that the recogniser does not expose (paint taps, zoom feedback).
	GAGCore::ViewPoint touchStart{}, touchPoint{};
	bool touchTravelled = false;
	bool zoomTapArmed(Uint32 ticks, GAGCore::ViewPoint point) const;
	bool zoomIn(GAGCore::ViewPoint point);
	std::string zoomReadout() const;
	std::vector<std::pair<SDL_TouchID, SDL_FingerID>> fingers;
	bool touchActive = false, interfaceGesture = false, dispatching = false;
	bool ownerOverlay = false;
	int ownerRegion = 0, ownerSelection = 0, ownerMenu = 0;
	std::string ownerTool;
	int interfaceRegion(GAGCore::ViewPoint point) const;
	double scale = 1, panX = 0, panY = 0;
	int keyboardFocus = -1;
	std::vector<GAGCore::ViewRect> keyboardTargets();
	std::optional<GAGCore::ViewPoint> preview;
	std::string previewType;
	std::unique_ptr<GAGCore::DrawableSurface> confirmLabel, cancelLabel;
	// Owned by the HUD so GPU surfaces expire with its graphics context.
	std::array<std::unique_ptr<GAGCore::DrawableSurface>, 11> navigationIcons;
	std::array<double, 4> navigationIconKey{};
	void drawNavigationIcon(int icon, GAGCore::ViewPoint center, bool selected, double points = 26);
	GAGCore::ViewRect world() const;
	GAGCore::ViewRect controls() const;
	// Placement confirmation halves of controls(); OK sits under the thumb.
	GAGCore::ViewRect confirmRect() const;
	GAGCore::ViewRect cancelRect() const;
	GAGCore::ViewPoint previewCursor() const;
	void actions(const std::vector<GAGCore::TouchAction> &actions);
	void interfaceTap(GAGCore::ViewPoint point);
	void select(GAGCore::ViewPoint point);
};
