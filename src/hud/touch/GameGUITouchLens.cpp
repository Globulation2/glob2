// SPDX-License-Identifier: GPL-3.0-or-later
// Compact tactical tools: the lens strip, the overlay legend and the map peek.
// Every lens runs the same menuAction as the Spacious tactical panel.
#include "GameGUITouch.h"
#include "InGameTouchTheme.h"
#include "ThumbSide.h"
#include "GameGUI.h"
#include "GameGUIInternal.h"
#include "GlobalContainer.h"
#include "OverlayAreas.h"
#include "render/Minimap.h"
#include "TeamStat.h"
#include "TeamStatChart.h"
#include <FormatableString.h>
#include <Toolkit.h>
#include <StringTable.h>
#include <algorithm>
#include <cmath>
#include "render/scene/Scene.h"
#include "render/ViewState.h"
using namespace GAGCore;

bool GameGUITouch::lensVisible() const
{
	return lensOpen && usesHUD() && gui.selectionMode == GameGUI::NO_SELECTION &&
		   gui.displayMode == GameGUI::STAT_TEXT_VIEW && !globalContainer->isViewingGame() && !peekOpen &&
		   !statsOpen && !layout().persistentPanel;
}

std::vector<GameGUITouch::Lens> GameGUITouch::lenses() const
{
	auto tr = [](const char *key) { return std::string(Toolkit::getStringTable()->getString(key)); };
	const bool anyOverlay = gui.showStarvingMap || gui.showDamagedMap || gui.showDefenseMap || gui.showFertilityMap;
	// Views first (nearest the toolbar), then tools.
	return {{tr("[No overlay]"), -10, !anyOverlay, "normal"},
			{tr("[Starvation overlay]"), 20, gui.showStarvingMap, "starving"},
			{tr("[Damage overlay]"), 21, gui.showDamagedMap, "damaged"},
			{tr("[Defense overlay]"), 22, gui.showDefenseMap, "defense"},
			{tr("[Fertility overlay]"), 23, gui.showFertilityMap, "fertility"},
			{tr("[Health and food bars]"), 6, gui.drawHealthFoodBar, "bars"},
			{tr("[Statistics]"), 3, false, "statistics"},
			{tr("[Minimap]"), 50, false, "minimap"},
			{tr("[Message history]"), 4, false, "history"},
			{tr("[Mark map for allies]"), 5, gui.putMark, "mark"},
			{tr("[Chat]"), 1, false, "chat"}};
}

// Column-major from the toolbox corner: rows rise from the toolbar, and further
// columns step inward. `ui` is in drawable units.
std::vector<ViewRect> GameGUITouch::lensRects(const MobileLayout &ui) const
{
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	const double w = InGameTouchTheme::lensWidth * unit, h = InGameTouchTheme::lensHeight * unit,
				 gap = InGameTouchTheme::gap * unit, inset = InGameTouchTheme::railInset * unit;
	const double minimapBottom = hudLayout(ui).minimap.y + hudLayout(ui).minimap.h + 8 * unit;
	double bottom = ui.actions.y - 8 * unit;
	const int rows = std::max(1, int((bottom - minimapBottom + gap) / (h + gap)));
	if (ui.tablet)
	{
		const int used = std::min<int>(rows, int(lenses().size()));
		bottom = tabletBandTop(ui, used * (h + gap) - gap) + used * (h + gap) - gap;
	}
	const bool left = ThumbSide::toolboxLeft();
	std::vector<ViewRect> rects;
	const size_t count = lenses().size();
	for (size_t i = 0; i < count; ++i)
	{
		const int row = int(i) % rows, column = int(i) / rows;
		const double x = left ? ui.safe.x + inset + column * (w + gap)
							  : ui.safe.x + ui.safe.w - inset - w - column * (w + gap);
		rects.push_back({x, bottom - (row + 1) * h - row * gap, w, h});
	}
	return rects;
}

void GameGUITouch::drawLenses()
{
	auto *gfx = globalContainer->gfx;
	const auto items = lenses();
	const auto rects = lensRects(layout());
	for (size_t i = 0; i < items.size() && i < rects.size(); ++i)
	{
		const auto &r = rects[i];
		if (usesHUD())
		{
			drawCard(r, {items[i].selected ? TouchCard::Tone::Selected : TouchCard::Tone::Raised, 14, true,
						 items[i].selected ? TouchCard::Glyph::Check : TouchCard::Glyph::None, true},
					 items[i].label, .72);
			continue;
		}
		gfx->drawFilledRect(int(r.x), int(r.y), int(r.w), int(r.h),
							items[i].selected ? InGameTouchTheme::selected() : InGameTouchTheme::field());
		gfx->drawRect(int(r.x), int(r.y), int(r.w), int(r.h), InGameTouchTheme::border());
		drawPointLabel(r, items[i].label, .72);
	}
}

// Keep the legend opposite the toolboxes, on the selected thumb side.
ViewRect GameGUITouch::overlayLegendRect() const
{
	const auto ui = layout();
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	const double w = 176 * unit, h = 44 * unit, margin = 8 * unit;
	return {ThumbSide::toolboxLeft() ? ui.safe.x + ui.safe.w - margin - w : ui.safe.x + margin,
			ui.actions.y - margin - h, w, h};
}

void GameGUITouch::drawOverlayLegend()
{
	// While the lens strip is open its selected lens names the overlay.
	if (!usesHUD() || layout().persistentPanel || lensVisible() || peekOpen)
		return;
	const bool flags[] = {gui.showStarvingMap, gui.showDamagedMap, gui.showDefenseMap, gui.showFertilityMap};
	const OverlayArea::OverlayType types[] = {OverlayArea::Starving, OverlayArea::Damage, OverlayArea::Defence,
											  OverlayArea::Fertility};
	const char *names[] = {"[Starvation overlay]", "[Damage overlay]", "[Defense overlay]", "[Fertility overlay]"};
	for (int i = 0; i < 4; ++i)
	{
		if (!flags[i])
			continue;
		auto *gfx = globalContainer->gfx;
		const double unit = gfx->logicalUnitsPerPoint();
		const auto r = overlayLegendRect();
		gfx->drawFilledRect(int(r.x), int(r.y), int(r.w), int(r.h), InGameTouchTheme::readout());
		gfx->drawRect(int(r.x), int(r.y), int(r.w), int(r.h), InGameTouchTheme::border());
		drawPointLabel({r.x, r.y, r.w, 24 * unit}, Toolkit::getStringTable()->getString(names[i]), .7);
		// The ramp the overlay uses: more intense means more affected.
		const auto base = OverlayArea::colorOf(types[i]);
		const int steps = 8;
		const double stepW = (r.w - 16 * unit) / steps;
		for (int k = 0; k < steps; ++k)
			gfx->drawFilledRect(int(r.x + 8 * unit + k * stepW), int(r.y + 26 * unit), int(std::ceil(stepW)),
								int(10 * unit), Color(base.r, base.g, base.b, Uint8(200 * (k + 1) / steps)));
		return;
	}
}

// Portrait puts the buttons in a row below the map; landscape in a column on
// the thumb side, zoom in lowest.
ViewRect GameGUITouch::peekRect() const
{
	const auto ui = layout();
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	const auto area = ui.world;
	const double column = InGameTouchTheme::peekButtonColumn * unit, gap = 8 * unit;
	if (area.w > area.h)
	{
		const double side = std::min({InGameTouchTheme::peekSide * unit, area.h - 24 * unit, area.w - column - 5 * gap});
		const double x = area.x + (area.w - side - gap - column) / 2;
		return {ThumbSide::left() ? x + column + gap : x, area.y + (area.h - side) / 2, side, side};
	}
	const double buttons = InGameTouchTheme::target * unit + gap;
	const double side = std::min({InGameTouchTheme::peekSide * unit, ui.safe.w - 32 * unit, area.h - buttons - 24 * unit});
	return {ui.safe.x + (ui.safe.w - side) / 2, area.y + (area.h - side - buttons) / 2, side, side};
}

std::vector<ViewRect> GameGUITouch::peekButtons() const
{
	const auto map = peekRect();
	const auto area = layout().world;
	const double unit = globalContainer->gfx->logicalUnitsPerPoint(), gap = 8 * unit;
	std::vector<ViewRect> buttons;
	if (area.w > area.h)
	{
		const double w = InGameTouchTheme::peekButtonColumn * unit, h = (map.h - 2 * gap) / 3;
		const double x = ThumbSide::left() ? map.x - gap - w : map.x + map.w + gap;
		for (int i = 0; i < 3; ++i) // Done, zoom out, zoom in (lowest).
			buttons.push_back({x, map.y + i * (h + gap), w, h});
		return buttons;
	}
	const double h = InGameTouchTheme::target * unit, w = (map.w - 2 * gap) / 3;
	for (int i = 0; i < 3; ++i)
	{
		// Done, zoom out, zoom in; zoom in sits on the thumb side.
		const int slot = ThumbSide::left() ? 2 - i : i;
		buttons.push_back({map.x + slot * (w + gap), map.y + map.h + gap, w, h});
	}
	return buttons;
}

void GameGUITouch::navigateMinimapIn(Minimap &minimap, ViewRect rect, int size, ViewPoint point)
{
	int x, y;
	minimap.convertToMap(globalContainer->gfx->getW() - size + int((point.x - rect.x) * size / rect.w),
						 int((point.y - rect.y) * size / rect.h), x, y);
	gui.updateCamera();
	const int oldX = gui.viewportX, oldY = gui.viewportY;
	gui.camera.originX = x * 32 - gui.camera.visibleW() / 2;
	gui.camera.originY = y * 32 - gui.camera.visibleH() / 2;
	gui.camera.normalize();
	gui.viewportX = gui.camera.tileX();
	gui.viewportY = gui.camera.tileY();
	gui.viewportChanged(oldX, gui.viewportX, oldY, gui.viewportY);
}

void GameGUITouch::navigatePeek(ViewPoint point)
{
	if (!peekMinimap)
		return;
	const auto rect = peekRect();
	navigateMinimapIn(*peekMinimap, rect, InGameTouchTheme::peekMinimapSize, rect.clamp(point));
}

void GameGUITouch::drawPeek()
{
	auto *gfx = globalContainer->gfx;
	const int size = InGameTouchTheme::peekMinimapSize;
	if (!peekMinimap)
	{
		peekMinimap = std::make_unique<Minimap>(globalContainer->runNoX, size, size, 0, 0, size, size,
												Minimap::ShowFOW);
		peekMinimap->setMapSize(gui.drawnScene().map.getW(), gui.drawnScene().map.getH());
	}
	const auto ui = layout();
	const double unit = gfx->logicalUnitsPerPoint();
	gfx->setClipRect();
	gfx->drawFilledRect(int(ui.world.x), int(ui.world.y), int(ui.world.w), int(ui.world.h), Color(0, 0, 0, 120));
	const auto rect = peekRect();
	const auto buttons = peekButtons();
	{
		double x0 = rect.x, y0 = rect.y, x1 = rect.x + rect.w, y1 = rect.y + rect.h;
		for (const auto &b : buttons)
		{
			x0 = std::min(x0, b.x);
			x1 = std::max(x1, b.x + b.w);
			y1 = std::max(y1, b.y + b.h);
		}
		gfx->drawFilledRect(int(x0 - 6 * unit), int(y0 - 6 * unit), int(x1 - x0 + 12 * unit),
							int(y1 - y0 + 12 * unit), InGameTouchTheme::paper());
	}
	SDL_Rect clip{int(rect.x), int(rect.y), int(rect.w), int(rect.h)};
	gfx->setUITransform(rect.w / size, rect.x - (gfx->getW() - size) * rect.w / size, rect.y, &clip);
	peekMinimap->setMinimapMode(Minimap::ShowFOW);
	peekMinimap->draw(gui.view.drawnScene(), gui.localTeamNo, gui.viewportX, gui.viewportY, int(std::ceil(gui.camera.visibleW() / 32)),
					  int(std::ceil(gui.camera.visibleH() / 32)));
	gui.markManager.drawMinimap(gui.localTeamNo, gfx->getW() - size, 0, size, gui.drawnScene());
	gfx->setUITransform();
	gfx->setClipRect();
	gfx->drawRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h), InGameTouchTheme::border());
	const std::string labels[] = {Toolkit::getStringTable()->getString("[Done]"), "−", "+"};
	for (int i = 0; i < 3; ++i)
	{
		const auto &b = buttons[i];
		gfx->drawFilledRect(int(b.x), int(b.y), int(b.w), int(b.h), InGameTouchTheme::field());
		gfx->drawRect(int(b.x), int(b.y), int(b.w), int(b.h), InGameTouchTheme::border());
		drawPointLabel(b, labels[i], i ? 1.2 : .9);
	}
}

// A full-width sheet above the toolbar: close on the far side, metric arrows
// under the thumb, then counters and the chart.
GameGUITouch::StatsLayout GameGUITouch::statsLayout() const
{
    const auto ui = layout();
    const double unit = globalContainer->gfx->logicalUnitsPerPoint();
    const double target = InGameTouchTheme::target * unit, gap = 4 * unit;
    const bool portrait = ui.safe.w <= ui.safe.h;
    const double height = portrait ? std::min(ui.safe.h * .65, 480 * unit) : ui.world.h - 8 * unit;
    StatsLayout out;
    const double width = portrait ? ui.safe.w : minimapRect().x - 8 * unit - ui.safe.x;
    out.sheet = {ui.safe.x, ui.actions.y - height, width, height};
    out.close = {ThumbSide::left() ? out.sheet.x + out.sheet.w - gap - target : out.sheet.x + gap,
        out.sheet.y + gap, target, target};
    out.title = {ThumbSide::left() ? out.sheet.x + gap : out.close.x + target + gap,
        out.sheet.y + gap, std::max(0.0, out.sheet.w - target - 3 * gap), target};
    out.body = {out.sheet.x, out.sheet.y + target + 2 * gap, out.sheet.w,
        std::max(0.0, out.sheet.h - target - 2 * gap)};
    return out;
}

void GameGUITouch::drawStats()
{
    auto *gfx = globalContainer->gfx;
    const auto l = statsLayout();
    gfx->setClipRect();
    gfx->drawFilledRect(int(l.sheet.x), int(l.sheet.y), int(l.sheet.w), int(l.sheet.h), InGameTouchTheme::readout());
    gfx->drawHorzLine(int(l.sheet.x), int(l.sheet.y), int(l.sheet.w), InGameTouchTheme::border());
    drawPointLabel(l.close, "×", 1.3);
    drawPointLabel(l.title, Toolkit::getStringTable()->getString("[Statistics]"), 1.0);
    gui.drawStatisticsPanel();
}
