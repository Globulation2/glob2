#include "render/ResourceSprites.h"
#include "BuildingPresentation.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include <FormatableString.h>
#include <algorithm>
#include <cmath>
// Presentation-only composition. Input and commands live in the coordinator,
// placement session, and action modules; no desktop composed screen is reused.
#include "GameGUITouch.h"
#include "HudUnitConversionIcon.h"
#include "InGameTouchTheme.h"
#include "ThumbSide.h"
#include "TouchReadout.h"
#include "Brush.h"
#include "BrushCoverage.h"
#include "GameGUI.h"
#include "GameGUIInternal.h"
#include "GameUtilities.h"
#include "GlobalContainer.h"
#include "BuildingType.h"
#include "Material.h"
#include "Team.h"
#include "TeamStat.h"
#include "Unit.h"
#include "UnitDisplayNames.h"
#include "TeamDisplay.h"
#include "render/Minimap.h"
#include <TouchText.h>
#include <Toolkit.h>
#include <StringTable.h>
#include <ui/TextLayout.h>
#include "Building.h"
#include "render/scene/ScenePanels.h"
#include "render/scene/Scene.h"
#include "render/ViewState.h"
#include "GameGUIToolManager.h"
using namespace GAGCore;

void GameGUITouch::drawNavigationIcon(int icon, ViewPoint center, bool selected, double points)
{
	auto *gfx = globalContainer->gfx;
	const double unit = gfx->logicalUnitsPerPoint(), density = std::max(.25, double(gfx->getRasterScale()));
	const auto ink = icon >= 9 ? Color(232, 194, 107) : InGameTouchTheme::ink();
	const Color accent(232, 194, 107);
	const auto packed = [](Color c) { return double((Uint32(c.r) << 24) | (Uint32(c.g) << 16) | (Uint32(c.b) << 8) | c.a); };
	const std::array<double, 4> key{unit, density, packed(InGameTouchTheme::ink()), packed(accent)};
	if (key != navigationIconKey)
	{
		for (auto &image : navigationIcons) image.reset();
		navigationIconKey = key;
	}
	if (!navigationIcons[icon])
	{
		// Evaluate strokes in backing pixels: rounded ends and smooth edges at
		// every display density, without scaling pixel-art desktop buttons.
		const int size = std::max(1, int(std::ceil(28 * unit * density)));
		auto *pixels = SDL_CreateSurface(size, size, SDL_PIXELFORMAT_ARGB8888);
		if (!pixels) return;
		SDL_SetSurfaceBlendMode(pixels, SDL_BLENDMODE_BLEND);
		for (int row = 0; row < size; ++row)
			for (int col = 0; col < size; ++col)
			{
				const double x = (col + .5) / (density * unit) - 14;
				const double y = (row + .5) / (density * unit) - 14;
				double distance = 100;
				const auto line = [&](double ax, double ay, double bx, double by) {
					const double dx = bx - ax, dy = by - ay;
					const double t = std::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0., 1.);
					distance = std::min(distance, std::hypot(x - ax - t * dx, y - ay - t * dy) - 1.05);
				};
				const auto circle = [&](double cx, double cy, double r) {
					distance = std::min(distance, std::abs(std::hypot(x - cx, y - cy) - r) - 1.05);
				};
				switch (icon)
				{
				case 0: // Hammer: construction.
					line(-7, 8, 3, -2); line(-5, -5, 0, -10); line(0, -10, 8, -2);
					line(8, -2, 3, 3); line(3, 3, -5, -5); break;
				case 1:
					line(-7, 10, -7, -10); line(-7, -9, 8, -9); line(8, -9, 4, -3);
					line(4, -3, 8, 2); line(8, 2, -7, 2); break;
				case 2: // Sliders, with gaps around the handles.
					for (int j = 0; j < 3; ++j) {
						const double yy = -7 + j * 7, xx = j == 1 ? 4 : -4;
						line(-10, yy, xx - 3, yy); line(xx + 3, yy, 10, yy); circle(xx, yy, 2.5);
					} break;
				case 3: circle(0, 0, 9); circle(0, 0, 4); line(0, 0, 9, -9); break;
				case 4:
					circle(0, -6, 3); circle(-8, -3, 2); circle(8, -3, 2);
					line(-5, 10, -5, 5); line(-5, 5, -2, 2); line(-2, 2, 2, 2);
					line(2, 2, 5, 5); line(5, 5, 5, 10); line(-5, 10, 5, 10);
					line(-11, 8, -11, 4); line(-11, 4, -8, 2);
					line(11, 8, 11, 4); line(11, 4, 8, 2); break;
				case 5: line(-9, -7, 9, -7); line(-9, 0, 9, 0); line(-9, 7, 9, 7); break;
				case 6: line(-5, -9, -5, 9); line(5, -9, 5, 9); break;
				case 7: line(-6, -9, 8, 0); line(8, 0, -6, 9); line(-6, 9, -6, -9); break;
				case 8:
					for (int j = 0; j < 2; ++j) { const double xx = -9 + j * 11;
						line(xx, -8, xx + 7, 0); line(xx + 7, 0, xx, 8); } break;
				case 9: // Trophy, with handles and a broad pedestal: the local win chance.
					line(-6, -9, 6, -9); line(-6, -9, -5, 0); line(-5, 0, 0, 4);
					line(0, 4, 5, 0); line(5, 0, 6, -9); line(0, 4, 0, 9);
					line(-5, 10, 5, 10); line(-6, -6, -10, -6); line(-10, -6, -10, -2);
					line(-10, -2, -5, 2); line(6, -6, 10, -6); line(10, -6, 10, -2); line(10, -2, 5, 2); break;
				case 10: // Open book: prestige comes from fully upgraded schools.
					for (int side = -1; side <= 1; side += 2) {
						line(0, -6, 5 * side, -8); line(5 * side, -8, 10 * side, -7); line(10 * side, -7, 10 * side, 8);
						line(10 * side, 8, 5 * side, 7); line(5 * side, 7, 0, 9);
					}
					line(0, -6, 0, 9); break;

				}
				const Uint32 alpha = Uint8(std::round(255 * std::clamp(.5 - distance * density * unit, 0., 1.)));
				auto *scan = reinterpret_cast<Uint32 *>(static_cast<Uint8 *>(pixels->pixels) + row * pixels->pitch);
				scan[col] = (alpha << 24) | (Uint32(ink.r) << 16) | (Uint32(ink.g) << 8) | ink.b;
			}
		navigationIcons[icon] = std::make_unique<DrawableSurface>(pixels, DrawableSurface::AdoptPixels{});
	}
	if (selected)
		gfx->drawFilledRect(int(center.x - 12 * unit), int(center.y - 16 * unit), int(24 * unit),
			std::max(1, int(2 * unit)), accent);
	gfx->drawSurface(float(center.x - points / 2 * unit), float(center.y - points / 2 * unit), float(points * unit),
		float(points * unit), navigationIcons[icon].get());
}

void GameGUITouch::drawPrestigeIcon(ViewPoint center, double logicalSize)
{
	drawNavigationIcon(10, center, false, logicalSize / globalContainer->gfx->logicalUnitsPerPoint());
}

void GameGUITouch::drawWinChanceIcon(ViewPoint center, double logicalSize)
{
	drawNavigationIcon(9, center, false, logicalSize / globalContainer->gfx->logicalUnitsPerPoint());
}

void GameGUITouch::drawRailTools()
{
	const auto ui = layout();
	const auto rects = railToolRects(ui);
	if (rects.empty() || activeDialog())
		return;
	auto *gfx = globalContainer->gfx;
	auto *strings = Toolkit::getStringTable();
	const double unit = gfx->logicalUnitsPerPoint();
	const bool placing = gui.selectionMode == GameGUI::TOOL_SELECTION;
	// Name what the tool is doing above its exits.
	std::string title;
	if (placing)
	{
		const auto name = gui.toolManager.getBuildingName();
		title = strings->getString(("[" + name.substr(0, name.find('.')) + "]").c_str());
	}
	else
	{
		const char *zones[] = {"[Forbidden]", "[Guard]", "[Clear]", "[Farm]"};
		title = strings->getString(zones[std::clamp(int(gui.toolManager.getZoneType()), 0, 3)]);
	}
	const ViewRect titleBox{ui.rail.x + 6 * unit, rects.front().y - 56 * unit, ui.rail.w - 12 * unit, 48 * unit};
	paintCard({ui.rail.x + 6 * unit, titleBox.y - 6 * unit, ui.rail.w - 12 * unit,
				rects.back().y + rects.back().h - titleBox.y + 14 * unit}, {TouchCard::Tone::Surface, 24});
	drawPointLabel(titleBox, title, .78);
	for (size_t i = 0; i < rects.size(); ++i)
	{
		const auto &r = rects[i];
		const bool cancel = placing && i == 1;
		const bool enabled = !placing || cancel || (preview.has_value() && !(placement && placement->dragging));
		// Icon-only: the confirm check and cancel cross read in any language.
		paintCard({r.x + 4 * unit, r.y + 2 * unit, r.w - 8 * unit, r.h - 4 * unit},
				   {cancel ? TouchCard::Tone::Danger : enabled ? TouchCard::Tone::Primary : TouchCard::Tone::Disabled, 16,
					true, cancel ? TouchCard::Glyph::Cross : TouchCard::Glyph::Check});
	}
}

void GameGUITouch::drawControls()
{
	drawRailTools();
	if (usesHUD() && gui.selectionMode == GameGUI::BRUSH_SELECTION && !activeDialog())
	{
		// Zone choices then Done along the bar, Done under the thumb; brush size,
		// Paint/Erase, Pan and Undo on the rail above it.
		auto *gfx = globalContainer->gfx;
		auto *strings = GAGCore::Toolkit::getStringTable();
		std::vector<std::string> labels = {strings->getString("[Forbidden]"), strings->getString("[Guard]"),
										   strings->getString("[Clear]")};
		if (gui.toolManager.farmAreasAvailable())
			labels.push_back(strings->getString("[Farm]"));
		labels.push_back(strings->getString("[Done]"));
		const auto buttons = brushBarButtons();
		if (usesHUD())
		{
			const double u = gfx->logicalUnitsPerPoint();
			const bool bar = !layout().tablet;
			if (bar)
			{
				// Phones keep an edge-attached bar; the choices float on it as pills.
				const auto strip = controls();
				gfx->drawFilledRect(int(strip.x), int(strip.y), int(strip.w), int(strip.h), InGameTouchTheme::paper());
				gfx->drawHorzLine(int(strip.x), int(strip.y), int(strip.w), InGameTouchTheme::border());
			}
			for (int i = 0; i < int(buttons.size()); ++i)
			{
				const auto &b = buttons[i];
				const bool done = i == int(buttons.size()) - 1;
				const bool chosen = i == int(gui.toolManager.getZoneType());
				TouchCard::Style style{done ? TouchCard::Tone::Primary : chosen ? TouchCard::Tone::Selected : TouchCard::Tone::Raised,
									   14, true, done ? TouchCard::Glyph::Check : TouchCard::Glyph::None, true};
				const ViewRect r = bar ? ViewRect{b.x + 3 * u, b.y + 5 * u, b.w - 6 * u, b.h - 9 * u}
									   : ViewRect{b.x, b.y + 4 * u, b.w, b.h - 8 * u};
				drawCard(r, style, done ? labels[i] : "", .9);
				if (!done)
				{
					// The zone as it looks on the map, beside its name.
					const double icon = bar ? 18 : 28, inset = bar ? 5 : 9;
					drawZoneIcon({r.x + inset * u, r.y + (r.h - icon * u) / 2, icon * u, icon * u}, i);
					labelInk = TouchCard::ink(style.tone);
					drawFittedLabel({r.x + (inset + icon + 1) * u, r.y, r.w - (inset + icon + 3) * u, r.h}, labels[i], .85);
					labelInk.reset();
				}
			}
		}
		else
		for (int i = 0; i < int(buttons.size()); ++i)
		{
			const auto &b = buttons[i];
			gfx->drawFilledRect(int(b.x), int(b.y), int(b.w) - 1, int(b.h),
								i == int(gui.toolManager.getZoneType()) ? InGameTouchTheme::selected()
																		: InGameTouchTheme::field());
			drawPointLabel(b, labels[i], .9);
		}
		BrushHUD::State state;
		state.figure = gui.brush.getFigure();
		state.erase = gui.brush.getType() == BrushTool::MODE_DEL;
		state.pan = brushPan;
		state.touched = railTouched;
		state.modeLabel = state.erase ? strings->getString("[Erase]") : strings->getString("[Paint]");
		state.panLabel = strings->getString("[Pan]");
		state.undoLabel = strings->getString("[Undo stroke]");
		state.cards = &cards;
		state.compactCards = !layout().tablet;
		BrushHUD::draw(brushHUD(), state);
		return;
	}
	if (!active() || gui.selectionMode != GameGUI::TOOL_SELECTION || gui.inGameMenu ||
		gui.typingInputScreen || gui.scrollableText)
		return;
	auto *gfx = globalContainer->gfx;
	auto rect = controls();
	if (usesHUD() && !layout().tablet)
		drawPlacementName();
	if (placement && placement->dragging)
	{
		gfx->drawFilledRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h),
							InGameTouchTheme::paper());
		drawPointLabel(
			rect,
			GAGCore::Toolkit::getStringTable()->getString("[Release on valid terrain to place]"),
			.9);
		return;
	}
	const auto confirm = confirmRect(), cancelBox = cancelRect();
	if (usesHUD() && !layout().tablet)
	{
		// Phones: an edge-attached bar holding two floating pills; hit areas stay whole.
		const double u = gfx->logicalUnitsPerPoint();
		auto *strings = Toolkit::getStringTable();
		gfx->drawFilledRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h), InGameTouchTheme::paper());
		gfx->drawHorzLine(int(rect.x), int(rect.y), int(rect.w), InGameTouchTheme::border());
		drawCard({confirm.x + 6 * u, confirm.y + 6 * u, confirm.w - 12 * u, confirm.h - 10 * u},
				 {preview ? TouchCard::Tone::Primary : TouchCard::Tone::Disabled, 16, true, TouchCard::Glyph::Check, true},
				 strings->getString("[ok]"), 1.0);
		drawCard({cancelBox.x + 6 * u, cancelBox.y + 6 * u, cancelBox.w - 12 * u, cancelBox.h - 10 * u},
				 {TouchCard::Tone::Danger, 16, true, TouchCard::Glyph::Cross, true}, strings->getString("[Cancel]"), 1.0);
		return;
	}
	if (layout().tablet)
	{
		const double u = gfx->logicalUnitsPerPoint();
		auto *strings = Toolkit::getStringTable();
		drawCard({confirm.x, confirm.y + 4 * u, confirm.w, confirm.h - 8 * u},
				 {preview ? TouchCard::Tone::Primary : TouchCard::Tone::Disabled, 16, true, TouchCard::Glyph::Check, true},
				 strings->getString("[ok]"), 1.05);
		drawCard({cancelBox.x, cancelBox.y + 4 * u, cancelBox.w, cancelBox.h - 8 * u},
				 {TouchCard::Tone::Danger, 16, true, TouchCard::Glyph::Cross, true}, strings->getString("[Cancel]"), 1.05);
		return;
	}
	gfx->setClipRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h));
	gfx->drawFilledRect(int(confirm.x), int(confirm.y), int(confirm.w), int(confirm.h),
						Color(preview ? 35 : 55, preview ? 90 : 55, 45, 245));
	gfx->drawFilledRect(int(cancelBox.x), int(cancelBox.y), int(cancelBox.w), int(cancelBox.h),
						Color(100, 35, 35, 245));
	if (!confirmLabel)
	{
		auto makeLabel = [](const char *key)
		{
			const std::string text = Toolkit::getStringTable()->getString(key);
			auto *font = globalContainer->menuFont;
			auto label = std::make_unique<DrawableSurface>(font->getStringWidth(text),
														   font->getStringHeight(text));
			label->drawFilledRect(0, 0, label->getW(), label->getH(), Color(0, 0, 0, 0));
			label->drawString(0, 0, font, text);
			return label;
		};
		confirmLabel = makeLabel("[ok]");
		cancelLabel = makeLabel("[Cancel]");
	}
	for (int index = 0; index < 2; ++index)
	{
		auto *label = index ? cancelLabel.get() : confirmLabel.get();
		const auto box = index ? cancelBox : confirm;
		const double factor = std::min(box.h * 0.42 / label->getH(), box.w * 0.8 / label->getW());
		const int width = int(label->getW() * factor), height = int(label->getH() * factor);
		gfx->drawSurface(int(box.x + (box.w - width) / 2), int(box.y + (box.h - height) / 2), width,
						 height, label);
	}
	gfx->setClipRect();
}

void GameGUITouch::drawPlacementName()
{
	const auto name = gui.toolManager.getBuildingName();
	if (name.empty())
		return;
	auto *gfx = globalContainer->gfx;
	const double u = gfx->logicalUnitsPerPoint();
	const auto text = choiceName(name);
	const auto bar = controls();
	const double height = 36 * InGameTouchTheme::textGrowth() * u;
	double width = 0;
	{
		InGameTouchTheme::TextStyle style(globalContainer->standardFont);
		width = std::min(bar.w - 16 * u, (globalContainer->standardFont->getStringWidth(text) + 32) * gfx->textUnitsPerPoint());
	}
	const ViewRect pill{bar.x + (bar.w - width) / 2, bar.y - height - 8 * u, width, height};
	gfx->setClipRect();
	paintCard(pill, {TouchCard::Tone::Surface, 16});
	drawFittedLabel(pill, text, 1.0);
}

void GameGUITouch::drawPanel()
{
	if (!usesHUD())
		return;
	const auto panel = layout().panel;
	if (panel.w <= 0 || panel.h <= 0)
		return;
	auto *gfx = globalContainer->gfx;
	gfx->setClipRect();
	if (inspectingResource())
	{
		drawResourceInfo();
		return;
	}
	if (inspecting() && usesDial())
	{
		drawDial();
		drawAllocation();
		return;
	}
	if (lensVisible())
	{
		drawLenses();
		return;
	}
	if (!layout().persistentPanel)
		paintCard(panel, {TouchCard::Tone::Surface, 18});
	else
		gfx->drawFilledRect(int(panel.x), int(panel.y), int(panel.w), int(panel.h),
							InGameTouchTheme::paper());
	if (showsBuildPalette())
	{
		drawBuildPalette();
		return;
	}
	if (inspecting())
	{
		drawBuildingActions();
		drawAllocation();
		return;
	}
	if (gui.selectionMode == GameGUI::BRUSH_SELECTION)
	{
		drawPointLabel(
			{panel.x, panel.y, panel.w, 48 * gfx->logicalUnitsPerPoint()},
			GAGCore::Toolkit::getStringTable()->getString("[Paint on the map; two fingers move]"),
			.75);
		return;
	}
	if (gui.selectionMode == GameGUI::UNIT_SELECTION)
		drawUnitPanel();
	else
		drawTacticalPanel();
}

void GameGUITouch::drawKeyboardFocus()
{
	if (!usesHUD() || keyboardFocus < 0)
		return;
	const auto targets = keyboardTargets();
	if (keyboardFocus >= int(targets.size()))
		return;
	const auto rect = targets[keyboardFocus];
	auto *gfx = globalContainer->gfx;
	gfx->setClipRect();
	gfx->drawRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h), Color(180, 110, 20));
}

void GameGUITouch::drawHUD()
{
	if (!usesHUD())
		return;
	auto *gfx = globalContainer->gfx;
	const auto ui = layout();
	const double unit = gfx->logicalUnitsPerPoint();
	gfx->setClipRect();
	// Pending brush cells are transient presentation state: painting the map
	// starts only after release (or after a held tap's window), so the preview
	// can vanish on cancellation. Cells match the zone orders exactly.
	const auto &pending = !stroke.points.empty() ? stroke
						  : deferredStroke     ? deferredStroke->stroke
											   : stroke;
	if (!pending.points.empty() && gui.selectionMode == GameGUI::BRUSH_SELECTION)
	{
		const auto &map = gui.drawnScene().map;
		std::vector<BrushCoverage::Cell> centres;
		for (const auto &p : pending.points)
			centres.push_back({(int(p.x) >> 5) & map.getMaskW(), (int(p.y) >> 5) & map.getMaskH()});
		const auto area = world();
		const int zone = std::clamp(pending.zone, 0, 3);
		const Color fill = pending.mode == BrushTool::MODE_DEL ? InGameTouchTheme::erasePreview()
																 : InGameTouchTheme::zonePreview[zone];
		const int size = std::max(2, int(std::ceil(32 * gui.camera.zoom)));
		auto wrap = [](double value, double extent) { return value - std::floor(value / extent) * extent; };
		gfx->setClipRect(int(area.x), int(area.y), int(area.w), int(area.h));
		for (const auto &[x, y] : BrushCoverage::cells(pending.figure, centres))
		{
			const double sx = (wrap(x * 32.0 - gui.viewportX * 32, map.getW() * 32) - gui.camera.fractionX()) *
								  gui.camera.zoom +
							  gui.camera.offsetX,
						 sy = (wrap(y * 32.0 - gui.viewportY * 32, map.getH() * 32) - gui.camera.fractionY()) *
								  gui.camera.zoom +
							  gui.camera.offsetY;
			if (sx >= area.x + area.w || sy >= area.y + area.h || sx + size <= area.x || sy + size <= area.y)
				continue;
			gfx->drawFilledRect(int(sx), int(sy), size, size, fill);
			gfx->drawRect(int(sx), int(sy), size, size, InGameTouchTheme::zonePreviewEdge[zone]);
		}
		gfx->setClipRect();
	}
	const auto hud = hudLayout(ui);
	struct Stat
	{
		std::string text;
		int icon = -1;
		bool warning = false;
	};
	std::vector<Stat> stats;
	for (int i = 0; i < 3; ++i)
	{
		const int free =
			gui.teamStats->getFreeUnits(i) - (i == 0 ? gui.teamStats->getWorkersNeeded() : 0);
		stats.push_back(
			{std::to_string(free) + "/" + std::to_string(gui.teamStats->getTotalUnits(i)), i,
			 free < 0});
	}
	const auto &colony = gui.drawnScene().panels.local.state();
	const auto &match = gui.drawnScene().panels.hud;
	stats.push_back({std::to_string(colony.prestige)});
	stats.push_back({""});
	// The last cell holds the speed chevrons and the simulation tick rate; where
	// the speed is fixed (network games) the rate has the cell to itself.
	const auto rate = gui.tickRate.rate();
	const bool chevrons = gui.canChangeGameSpeed();
	stats.push_back({rate ? TickRateMeter::format(*rate) : "-", -1, gui.tickRateShortfall() == 2});
	stats.push_back({gui.localWinChanceText()});
	const auto paper = InGameTouchTheme::paper();
	const Color backdrop(paper.r, paper.g, paper.b, 245);
	// Portrait's win chance row covers only its own cell, beneath prestige,
	// joined to the rows above like they are joined to each other.
	const bool thirdRow = hud.cells[6].y > hud.cells[4].y;
	const double band = thirdRow ? hud.cells[4].y + hud.cells[4].h - hud.stats.y : hud.stats.h;
	if (ui.tablet)
		paintCard(hud.stats, {TouchCard::Tone::Surface, 14});
	else
		gfx->drawFilledRect(int(hud.stats.x), int(hud.stats.y), int(hud.stats.w), int(band), backdrop);
	if (thirdRow && !ui.tablet)
		gfx->drawFilledRect(int(hud.cells[6].x), int(hud.stats.y + band), int(hud.cells[6].w),
			int(std::ceil(hud.cells[6].y - hud.stats.y - band)), backdrop);
	const auto drawUnitImage = [&](ViewRect box, int frame, Color color) {
		auto *sprite = globalContainer->unitmini;
		sprite->setBaseColor(color);
		const double scale = std::min(box.w / sprite->getW(frame), box.h / sprite->getH(frame));
		SDL_Rect clip{int(box.x), int(box.y), int(box.w), int(box.h)};
		gfx->setUITransform(scale, box.x + (box.w - sprite->getW(frame) * scale) / 2,
			box.y + (box.h - sprite->getH(frame) * scale) / 2, &clip);
		gfx->drawSprite(0, 0, sprite, frame);
		gfx->setUITransform(); gfx->setClipRect();
	};
	// Measure the icon and value as one group. Every value starts the same
	// distance after its icon; the cell centres the group, not the text alone.
	auto *font = globalContainer->standardFont;
	// Measure in the same style used for painting; inherited bold metrics can
	// otherwise shift the combined icon/value group away from the cell centre.
	InGameTouchTheme::TextStyle statsTextStyle(font);
	const double mainHeight = 40 * unit, valueGap = 6 * unit, iconGap = 4 * unit;
	const auto conversionCell = [&](int side) {
		auto rect = hud.cells[4];
		if (rect.y > hud.cells[0].y)
		{
			// In portrait, conversions occupy columns two and three, directly
			// beneath the corresponding population counters (including gutters).
			rect.x = hud.cells[side + 1].x;
			rect.w = hud.cells[side + 1].w;
		}
		else
		{
			rect.w /= 2;
			rect.x += side * rect.w;
		}
		return rect;
	};
	double numericScale = std::min(.88, 24 * unit /
		(std::max(1, font->getStringHeight("Ag")) * gfx->textUnitsPerPoint()));
	double iconPoints = 24;
	const auto textWidth = [&](const std::string &text) {
		return font->getStringWidth(text) * gfx->textUnitsPerPoint();
	};
	const auto eachMetric = [&](const auto &visit) {
		for (int i : {0, 1, 2, 3, 5, 6})
			visit(hud.cells[i], stats[i].text, false, i != 5 || chevrons);
		for (int side = 0; side < 2; ++side)
			visit(conversionCell(side),
				std::to_string(side == 0 ? colony.unitConversionGained : colony.unitConversionLost), true, true);
	};
	eachMetric([&](const ViewRect &r, const std::string &text, bool pair, bool hasIcon) {
		if (hasIcon)
			iconPoints = std::min(iconPoints, (r.w - 8 * unit - valueGap -
				(pair ? iconGap : 0) - textWidth(text) * numericScale) / ((pair ? 2 : 1) * unit));
	});
	iconPoints = std::clamp(iconPoints, 12., 24.);
	const auto iconWidth = [&](bool pair, bool hasIcon) {
		return hasIcon ? (pair ? 2 * iconPoints * unit + iconGap : iconPoints * unit) : 0.;
	};
	eachMetric([&](const ViewRect &r, const std::string &text, bool pair, bool hasIcon) {
		numericScale = std::min(numericScale, std::max(1., r.w - 8 * unit -
			iconWidth(pair, hasIcon) - (hasIcon ? valueGap : 0)) / std::max(1., textWidth(text)));
	});
	const auto groupLeft = [&](ViewRect r, const std::string &text, bool pair = false, bool hasIcon = true) {
		return r.x + (r.w - iconWidth(pair, hasIcon) - (hasIcon ? valueGap : 0) -
			textWidth(text) * numericScale) / 2;
	};
	const auto drawValue = [&](ViewRect r, double x, const std::string &text) {
		const double scale = numericScale * gfx->textUnitsPerPoint();
		SDL_Rect clip{int(r.x), int(r.y), int(r.w), int(r.h)};
		InGameTouchTheme::TextStyle textStyle(font);
		gfx->setUITransform(scale, x, r.y + (mainHeight - font->getStringHeight("Ag") * scale) / 2, &clip);
		gfx->drawString(0, 0, font, text);
		gfx->setUITransform(); gfx->setClipRect();
	};
	const auto unitIcon = [&](ViewPoint center, int frame) {
		drawUnitImage({center.x - iconPoints / 2 * unit, center.y - iconPoints / 2 * unit, iconPoints * unit, iconPoints * unit}, frame, presentationColor(colony.color));
	};
	for (size_t i = 0; i < stats.size(); ++i)
	{
		const auto &stat = stats[i];
		const ViewRect r = statRect(hud, int(i));
		if (!ui.tablet)
			gfx->drawFilledRect(int(r.x), int(r.y), int(r.w), int(r.h), backdrop);
		if (stat.warning)
			gfx->drawRect(int(r.x), int(r.y), int(r.w), int(r.h), Color(230, 100, 95));
		const bool hasIcon = i != 5 || chevrons;
		const double left = groupLeft(r, stat.text, false, hasIcon);
		const ViewPoint center{left + iconPoints / 2 * unit, r.y + mainHeight / 2};
		if (i == 4)
		{
			for (int side = 0; side < 2; ++side)
			{
				const ViewRect part = conversionCell(side);
				const std::string text = std::to_string(side == 0 ? colony.unitConversionGained : colony.unitConversionLost);
				const double groupX = groupLeft(part, text, true);
				const double width = iconWidth(true, true), height = iconPoints * unit;
				gui.unitConversionIcon->draw(gfx, globalContainer->unitmini,
					{groupX, part.y + (mainHeight - height) / 2, width, height},
					presentationColor(colony.color), side == 0);
				drawValue(part, groupX + iconWidth(true, true) + valueGap, text);
			}
			continue;
		}
		if (stat.icon >= 0)
			unitIcon(center, stat.icon);
		else if (i == 3)
			drawNavigationIcon(10, center, false, iconPoints);
		else if (i == 6)
			drawNavigationIcon(9, center, false, iconPoints);
		else if (chevrons)
		{
			// The full speed symbol shares the same icon box as the
			// unit portraits and prestige book, regardless of the active speed.
			const int lit = gui.litSpeedChevrons();
			const double pitch = iconPoints / GameSpeedControl::CHEVRONS;
			for (int c = 0; c < GameSpeedControl::CHEVRONS; ++c)
			{
				const Color color = c < lit ? Color(120, 230, 120) : Color(110, 95, 125);
				for (double stroke = 0; stroke < 1.5 * unit; stroke += .5)
				{
					const float x = float(center.x - iconPoints / 2 * unit + c * pitch * unit + stroke);
					gfx->drawLine(x, float(center.y - 5 * unit), float(x + 3 * unit), float(center.y), color);
					gfx->drawLine(float(x + 3 * unit), float(center.y), x, float(center.y + 5 * unit), color);
				}
			}
		}
		drawValue(r, left + iconWidth(false, hasIcon) + (hasIcon ? valueGap : 0), stat.text);
		if (i == 3)
		{
			// Secondary match progress stays below the common primary row: a
			// gold fill only, with no empty track while nobody has prestige.
			const double barY = r.y + 36 * unit, barW = r.w - 16 * unit;
			const double barX = r.x + 8 * unit;
			if (match.state().prestigeWinCondition && match.state().prestigeToReach > 0)
			{
				const double progress = std::clamp(double(match.totalPrestige()) / match.state().prestigeToReach, 0., 1.);
				gfx->drawFilledRect(int(barX), int(barY), int(barW * progress), int(2 * unit), Color(232, 194, 107));
			}
		}
	}

	if (!activeDialog())
	{
		drawScenarioMessage();
		drawPanel();
	}
	drawMinimap();
    // Match interfaceRegion(): the sheet owns the overlap with the minimap.
	if (statsOpen && !activeDialog())
		drawStats();
	if (!activeDialog())
	{
		drawOverlayLegend();
		if (peekOpen)
			drawPeek();
	}
	if (gesture.zoomDragging())
		TouchReadout::draw(touchPoint, zoomReadout(), ui.safe);
	if (activeDialog())
		return;
	if (ui.tablet && gui.selectionMode != GameGUI::TOOL_SELECTION && gui.selectionMode != GameGUI::BRUSH_SELECTION)
	{
		// A floating dock around the buttons; the map shows above and below it.
		const auto first = navigationButtonRect(ui, 0), last = navigationButtonRect(ui, 5);
		paintCard({ui.rail.x + 6 * unit, first.y - 8 * unit, ui.rail.w - 12 * unit, last.y + last.h - first.y + 16 * unit},
				   {TouchCard::Tone::Surface, 24});
	}
	if (gui.selectionMode == GameGUI::TOOL_SELECTION ||
		gui.selectionMode == GameGUI::BRUSH_SELECTION)
		return; // Active tools own this strip.
	if (!ui.tablet)
	{
		gfx->drawFilledRect(int(ui.actions.x), int(ui.actions.y), int(ui.actions.w), int(ui.actions.h),
			InGameTouchTheme::paper());
		gfx->drawHorzLine(int(ui.actions.x), int(ui.actions.y), int(ui.actions.w), InGameTouchTheme::border());
	}
	const auto *strings = Toolkit::getStringTable();
	const bool fitBulgarianCaptions = strings && strings->doesStringExist("[language-code]") &&
		strings->getString("[language-code]") == "bg";
	for (int i = 0; i < 6; ++i)
	{
		const auto button = navigationButtonRect(ui, i);
		const double x = button.x, width = button.w;
		const bool selected = i == 0 ? panelOpen && !inspecting() && !inspectingReadOnly() && gui.displayMode == GameGUI::CONSTRUCTION_VIEW
			: i == 1 ? panelOpen && !inspecting() && !inspectingReadOnly() && gui.displayMode == GameGUI::FLAG_VIEW
			: i == 2 && (lensOpen || (panelOpen && gui.displayMode == GameGUI::STAT_TEXT_VIEW));
		const int icon = globalContainer->replaying && i < 2 ? (i == 1 ? 8 : gui.gamePaused ? 7 : 6) : i;
        bool guided=false;
        for(int anchor:gui.tutorialHighlights) {
            if(i==0 && anchor>=GameGUI::HighlightBuildingOnPanel && anchor<GameGUI::HighlightBuildingOnMap &&
                anchor!=GameGUI::HighlightBuildingOnPanel+8 && anchor!=GameGUI::HighlightBuildingOnPanel+9 && anchor!=GameGUI::HighlightBuildingOnPanel+10) guided=true;
            if(i==1 && ((anchor>=GameGUI::HighlightForbiddenZoneOnPanel && anchor<=GameGUI::HighlightBrushSelector) ||
                anchor==GameGUI::HighlightBuildingOnPanel+8 || anchor==GameGUI::HighlightBuildingOnPanel+9 || anchor==GameGUI::HighlightBuildingOnPanel+10)) guided=true;
        }
		if (ui.tablet && selected)
			paintCard({button.x + 12 * unit, button.y + 2 * unit, button.w - 24 * unit, button.h - 4 * unit},
					   {TouchCard::Tone::Selected, 16, false});
        if(guided) gfx->drawRect(int(x+2*unit),int(button.y+2*unit),int(width-4*unit),int(button.h-4*unit),Color(255,220,80));
		drawNavigationIcon(icon, {x + width / 2, button.y + 17 * unit}, selected);
		auto rect = navigationLabelRect(ui, i);
		const auto text = navigationLabel(i);
		double textScale = .86;
		// Keep natural single-word captions whole when they only just exceed
		// a slot. Borrow one point from each label inset, leaving hit areas,
		// icons and the existing accessible navigation height unchanged.
		if (fitBulgarianCaptions && text.find_first_of(" \t\r\n") == std::string::npos)
		{
			auto *font = globalContainer->standardFont;
			InGameTouchTheme::TextStyle style(font);
			const double advance = font->getStringWidth(text) + 8;
			if (advance * textScale * gfx->textUnitsPerPoint() > rect.w)
			{
				rect.x -= unit;
				rect.w += 2 * unit;
				// standard is authored at 13px (GlobalContainer::loadGameFonts).
				// Retain at least 10px and the player's text-size multiplier;
				// words that still cannot fit keep production cluster wrapping.
				textScale = std::clamp((rect.w - .25 * unit) / (advance * gfx->textUnitsPerPoint()),
					10.0 / 13.0, .86);
			}
		}
		drawPointLabel(rect, text, textScale, false,
			navigationLabelLineHeight(pointLines(text, rect.w, textScale)));
	}

}

std::string GameGUITouch::navigationLabel(int index) const
{
	const char *keys[] = {globalContainer->replaying ? "[Pause]" : "[Build]",
		globalContainer->replaying ? "[Speed]" : "[Flags]", "[Editor tools]", "[Goals]", "[Teams]", "[Menu]"};
	return Toolkit::getStringTable()->getString(keys[index]);
}
int GameGUITouch::navigationLabelLineHeight(const std::vector<std::string> &lines) const
{
	auto *font = globalContainer->standardFont;
	InGameTouchTheme::TextStyle style(font);
	int height = std::max(font->getStringHeight(""), font->getStringHeight("Ag"));
	for (const auto &line : lines)
		height = std::max(height, font->getStringHeight(line));
	return height;
}
const GameGUITouch::NavigationMeasurement &GameGUITouch::measureNavigation(double width) const
{
	// layout() asks for this many times per frame. Every input that can change
	// the captions or their metrics has a revision, so a hit compares numbers
	// only: the font (reload, script language), the string table (language,
	// reload), replay captions, width, density and the text-size preference.
	const auto unit = globalContainer->gfx->logicalUnitsPerPoint();
	auto *font = globalContainer->standardFont;
	const auto *strings = Toolkit::getStringTable();
	NavigationMeasurement next;
	next.font = font;
	next.fontRevision = font->metricsRevision();
	next.strings = strings;
	next.stringsRevision = strings ? strings->revision() : 0;
	next.width = width;
	next.unit = unit;
	next.growth = InGameTouchTheme::textGrowth();
	next.replay = globalContainer->replaying;
	if (navigationMeasurement)
	{
		const auto &last = *navigationMeasurement;
		if (last.font == next.font && last.fontRevision == next.fontRevision &&
			last.strings == next.strings && last.stringsRevision == next.stringsRevision &&
			last.width == next.width && last.unit == next.unit && last.growth == next.growth &&
			last.replay == next.replay)
			return last;
	}
	InGameTouchTheme::TextStyle style(font);
	next.lineHeight = std::max(font->getStringHeight(""), font->getStringHeight("Ag"));
	for (int i = 0; i < 6; ++i)
		next.labels[i] = navigationLabel(i);
	// Measuring may refresh the font's script language, which replaces its
	// revision; record the revision the measurements below actually used.
	next.fontRevision = font->metricsRevision();
	// Measure whole words only when the bounded layout cache changes. Keep
	// normal captions in one row; use balanced rows before splitting words.
	double wordWidth = 0;
	for (const auto &label : next.labels)
		for (size_t at = 0; at < label.size();)
		{
			const auto end = label.find_first_of(" \n\t", at);
			wordWidth = std::max(wordWidth, double(font->getStringWidth(label.substr(at, end - at))));
			at = end == std::string::npos ? label.size() : end + 1;
		}
	const double minimumWidth = (wordWidth + 8) * .86 * next.growth + 4;
	for (const int columns : {6, 3, 2, 1})
		if (width / columns >= minimumWidth || columns == 1)
		{
			next.columns = columns;
			break;
		}
	const double labelWidth = width / next.columns - 4;
	double height = 16;
	for (int i = 0; i < 6; ++i)
	{
		const auto lines = pointLines(next.labels[i], labelWidth * unit, .86);
		height = std::max(height, lines.size() * navigationLabelLineHeight(lines) *
			.86 * InGameTouchTheme::textGrowth());
	}
	next.height = std::ceil(height);
	navigationMeasurement = std::move(next); // One bounded last result per HUD.
	return *navigationMeasurement;
}
ViewRect GameGUITouch::navigationButtonRect(const MobileLayout &ui, int index) const
{
	if (ui.tablet)
	{
		// Centred down the rail, where a thumb holding the side edge rests.
		const double unit = globalContainer->gfx->logicalUnitsPerPoint();
		const double h = std::min(InGameTouchTheme::tabletRailButton * unit, ui.rail.h / 6);
		const double top = ui.rail.y + (ui.rail.h - 6 * h) / 2;
		return {ui.rail.x, top + index * h, ui.rail.w, h};
	}
	const int columns = navigationMeasurement ? navigationMeasurement->columns : 6;
	const double width = ui.actions.w / columns, height = ui.actions.h / (6 / columns);
	return {ui.actions.x + (index % columns) * width,
		ui.actions.y + (index / columns) * height, width, height};
}
int GameGUITouch::navigationButtonAt(const MobileLayout &ui, ViewPoint point) const
{
	for (int index = 0; index < 6; ++index)
		if (navigationButtonRect(ui, index).contains(point))
			return index;
	return -1;
}
ViewRect GameGUITouch::navigationLabelRect(const MobileLayout &ui, int index) const
{
	const auto unit = globalContainer->gfx->logicalUnitsPerPoint();
	const auto button = navigationButtonRect(ui, index);
	return {button.x + 2 * unit, button.y + 32 * unit,
		button.w - 4 * unit, std::max(0.0, button.h - (button.h > 48 * unit ? 36 : 32) * unit)};
}

ViewRect GameGUITouch::scenarioMessageRect() const
{
	if (scenarioMessageLines.empty())
		return {};
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	auto rect = layout().world;
	rect.x += 8 * unit;
	rect.y = minimapRect().y + minimapRect().h + 8 * unit;
	rect.w = std::max(0.0, std::min(rect.w - 16 * unit, 560 * unit));
	rect.h = std::max(0.0, layout().actions.y - rect.y);
	InGameTouchTheme::TextStyle textStyle(globalContainer->standardFont);
	const int labelHeight = globalContainer->standardFont->getStringHeight(
		Toolkit::getStringTable()->getString("[scenario messages]"));
	// drawPointLabel uses a 1.15 text scale. Its collapsed target must grow
	// with the actual translated label too, not clip a tall script at 48pt.
	rect.h = scenarioMessageCollapsed ? std::min(rect.h, std::max(48.0, labelHeight * 1.15 * InGameTouchTheme::textGrowth() + 16) * unit)
							   : std::min(rect.h, (std::min<size_t>(3, scenarioMessageLines.size()) *
														   scenarioMessagePitch() +
													   16 + scenarioMessageFooterHeight()) *
													  unit);
	return rect;
}
ViewRect GameGUITouch::scenarioMessageContinueRect() const
{
	auto rect = scenarioMessageRect();
	const double height = scenarioMessageCollapsed ? 0 :
		std::min(rect.h, scenarioMessageFooterHeight() * globalContainer->gfx->logicalUnitsPerPoint());
	return {rect.x, rect.y + rect.h - height, rect.w, height};
}
ViewRect GameGUITouch::scenarioMessageCollapseRect() const
{
	const auto rect = scenarioMessageRect();
	const double size = 48 * globalContainer->gfx->logicalUnitsPerPoint();
	const double width = std::min(rect.w, size);
	return {rect.x + rect.w - width, rect.y, width,
		std::min(size, std::max(0.0, rect.h - scenarioMessageContinueRect().h))};
}
void GameGUITouch::prepareScenarioMessage()
{
	std::string text = gui.drawnScene().panels.hud.state().legacyScriptText;
	if (!gui.scriptText.empty())
	{
		if (!text.empty())
			text += '\n';
		text += gui.scriptText;
	}
	const double width =
		(std::min(layout().world.w / globalContainer->gfx->logicalUnitsPerPoint() - 16, 560.0) - 64) /
		InGameTouchTheme::textGrowth();
	auto *font = globalContainer->standardFont;
	InGameTouchTheme::TextStyle textStyle(font);
	const int language = Toolkit::getStringTable()->getLang();
	const int fontHeight = font->getStringHeight("");
	const int textWidth = font->getStringWidth(text), textHeight = font->getStringHeight(text);
	if (text == scenarioMessageText && width == scenarioMessageWidth && font == scenarioMessageFont &&
		language == scenarioMessageLanguage && fontHeight == scenarioMessageFontHeight &&
		textWidth == scenarioMessageTextWidth && textHeight == scenarioMessageTextHeight)
		return;

	scenarioMessageCollapsed = false;
	scenarioMessageText = text;
	scenarioMessageWidth = width;
	scenarioMessageFont = font;
	scenarioMessageLanguage = language;
	scenarioMessageFontHeight = fontHeight;
	scenarioMessageTextWidth = textWidth;
	scenarioMessageTextHeight = textHeight;
	scenarioMessageLines.clear();
	scenarioMessageScroll = 0;
	scenarioMessageLineStep = std::max(int(InGameTouchTheme::scenarioMessageLine), fontHeight);
	if (text.empty()) return;
	struct TutorialMeasurer final : GAGGUI::ui::TextMeasurer
	{
		Font *font;
		explicit TutorialMeasurer(Font *value) : font(value) {}
		int width(GAGGUI::ui::FontRole, const std::string &line) const override
		{ return font->getStringWidth(line); }
		int lineHeight(GAGGUI::ui::FontRole) const override
		{ return font->getStringHeight(""); }
		std::vector<std::size_t> clusterEnds(GAGGUI::ui::FontRole, const std::string &line) const override
		{ return font->getStringClusterEnds(line); }
	} measurer(font);
	// Tutorial prose uses the shared word/cluster wrapper. Explicit paragraph
	// breaks remain; a conjunct wider than its slot stays whole rather than
	// splitting a combining mark from its base.
	scenarioMessageLines = GAGGUI::ui::wrapText(measurer, GAGGUI::ui::FontRole::Body, text,
		std::max(1, int(std::floor(width))));
	for (const auto &line : scenarioMessageLines)
		scenarioMessageLineStep = std::max(scenarioMessageLineStep, font->getStringHeight(line));
}
void GameGUITouch::drawScenarioMessage()
{
	InGameTouchTheme::TextStyle scenarioMessageStyle(globalContainer->standardFont);
	auto rect = scenarioMessageRect();
	if (rect.w <= 0 || rect.h <= 0)
		return;
	auto *gfx = globalContainer->gfx;
	const double unit = gfx->logicalUnitsPerPoint();
	gfx->drawFilledRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h),
						InGameTouchTheme::paper());
	if (scenarioMessageCollapsed)
	{
		drawPointLabel(rect, GAGCore::Toolkit::getStringTable()->getString("[scenario messages]"));
		return;
	}
	const auto continueRect = scenarioMessageContinueRect();
	const double footerHeight = continueRect.h;
	SDL_Rect clip{int(rect.x), int(rect.y), int(std::max(0.0, rect.w - 48 * unit)),
				  int(std::max(0.0, rect.h - footerHeight))};
	// The cached font-aware step is in authored pixels; pitch converts it
	// to the same point units used by layout and scrolling.
	const double pitch = scenarioMessagePitch();
	const size_t first = std::min(scenarioMessageLines.size(), size_t(std::max(0.0, scenarioMessageScroll) / pitch));
	gfx->setUITransform(gfx->textUnitsPerPoint(), rect.x + 8 * unit,
						rect.y + (8 - scenarioMessageScroll + first * pitch) * unit, &clip);
	const size_t end = std::min(scenarioMessageLines.size(), first + size_t(rect.h / unit / pitch) + 1);
	for (size_t i = first; i < end; ++i)
		gfx->drawString(0, int((i - first) * scenarioMessageLineStep), globalContainer->standardFont,
						scenarioMessageLines[i]);
	gfx->setUITransform();
	gfx->setClipRect();
	const double textHeight = std::max(1.0, rect.h - footerHeight),
				 content = (scenarioMessageLines.size() * pitch + 16) * unit;
	if (content > textHeight)
	{
		gfx->drawFilledRect(int(rect.x + rect.w - 3 * unit),
							int(rect.y + std::clamp(scenarioMessageScroll * unit, 0.0, content - textHeight) * textHeight / content),
							std::max(1, int(2 * unit)), int(textHeight * textHeight / content),
							Color(170, 185, 190));
	}
	const auto collapseRect = scenarioMessageCollapseRect();
	if (collapseRect.w > 0 && collapseRect.h > 0)
		drawPointLabel(collapseRect, "−", 1.2);
	if (gui.swallowSpaceKey)
	{
		gfx->drawFilledRect(int(rect.x), int(rect.y + rect.h - footerHeight), int(rect.w),
							int(footerHeight), InGameTouchTheme::selected());
		SDL_Rect footer{int(rect.x), int(rect.y + rect.h - footerHeight), int(rect.w), int(footerHeight)};
		// Keep the original 48-point target for smaller fonts, but allow taller
		// script text and accessibility sizes to grow it. Hit testing shares it.
		gfx->setUITransform(gfx->textUnitsPerPoint(), rect.x + 12 * unit,
							rect.y + rect.h - footerHeight +
							(footerHeight - scenarioMessageFontHeight * gfx->textUnitsPerPoint()) / 2, &footer);
		gfx->drawString(0, 0, globalContainer->standardFont,
						Toolkit::getStringTable()->getString("[ok]"));
		gfx->setUITransform();
		gfx->setClipRect();
	}
}

const SceneBuildingPanel *GameGUITouch::allocationBuilding() const
{
	if (gui.selectionMode != GameGUI::BUILDING_SELECTION || globalContainer->isViewingGame())
		return nullptr;
	auto *building = inspectedBuilding();
	return building && building->owner().number == gui.localTeamNo &&
				   building->type->maxUnitWorking && building->state().buildingState == Building::ALIVE
			   ? building
			   : nullptr;
}
ViewRect GameGUITouch::allocationRect() const
{
	const auto ui = layout();
	auto rect = ui.panel;
	if ((!inspecting() && !inspectingReadOnly()) || rect.h <= 0)
		return {};
	// Compact identity stays in the HUD even when its controls need row fallback.
	if (!ui.docked())
		return hudLayout(ui).identity;
	rect.h = InGameTouchTheme::inspectorHeader * globalContainer->gfx->logicalUnitsPerPoint();
	return rect;
}
ViewRect GameGUITouch::panelContent() const
{
	const auto ui = layout();
	auto rect = ui.panel;
	const double header = gui.selectionMode == GameGUI::UNIT_SELECTION
		? (InGameTouchTheme::unitStatsTitle + (ui.docked() ? InGameTouchTheme::inspectorHeader : 0)) *
			globalContainer->gfx->logicalUnitsPerPoint()
		: inspecting() && !ui.docked() ? 0 : allocationRect().h +
			(inspecting() ? buildingInventory(ui).bounds.h : 0);
	rect.y += header;
	rect.h = std::max(0.0, rect.h - header);
	return rect;
}
std::vector<std::string> GameGUITouch::pointLines(const std::string &text, double width,
												  double textScale) const
{
	auto *font = globalContainer->standardFont;
	InGameTouchTheme::TextStyle textStyle(font);
	return wrapTouchText(font, text,
						 width / (textScale * globalContainer->gfx->textUnitsPerPoint()) - 8);
}
void GameGUITouch::drawPointLabel(ViewRect rect, const std::string &text, double textScale,
								  bool leading, int lineHeight)
{
	auto *gfx = globalContainer->gfx;
	const double unit = textScale * gfx->textUnitsPerPoint();
	auto clipped = rect;
	if (labelClip)
	{
		const double right = std::min(rect.x + rect.w, labelClip->x + labelClip->w),
					 bottom = std::min(rect.y + rect.h, labelClip->y + labelClip->h);
		clipped.x = std::max(rect.x, labelClip->x);
		clipped.y = std::max(rect.y, labelClip->y);
		clipped.w = std::max(0.0, right - clipped.x);
		clipped.h = std::max(0.0, bottom - clipped.y);
	}
	SDL_Rect clip{int(clipped.x), int(clipped.y), int(clipped.w), int(clipped.h)};
	auto *font = globalContainer->standardFont;
	InGameTouchTheme::TextStyle textStyle(font, labelInk.value_or(InGameTouchTheme::ink()));
	const auto lines = pointLines(text, rect.w, textScale);
	const int height = lineHeight > 0 ? lineHeight : font->getStringHeight("Ag");
	gfx->setUITransform(unit, rect.x,
						rect.y + std::max(0.0, (rect.h / unit - lines.size() * height) / 2) * unit,
						&clip);
	for (size_t i = 0; i < lines.size(); ++i)
		gfx->drawString(
			leading ? 8 : std::max(4, int((rect.w / unit - font->getStringWidth(lines[i])) / 2)),
			int(i) * height, font, lines[i]);
	gfx->setUITransform();
	gfx->setClipRect();
}
TouchCard::Style GameGUITouch::styled(TouchCard::Style style) const
{
	if (!layout().tablet)
	{
		style.radius *= 2. / 3;
		style.compact = true;
	}
	return style;
}
void GameGUITouch::drawCard(ViewRect rect, TouchCard::Style style, const std::string &label, double textScale)
{
	style = styled(style);
	cards.draw(rect, style);
	if (label.empty())
		return;
	labelInk = TouchCard::ink(style.tone);
	drawPointLabel(TouchCard::Painter::labelArea(rect, style), label, textScale);
	labelInk.reset();
}
void GameGUITouch::drawSelectionHeader(ViewRect rect, Sprite *sprite, int frame,
	const std::string &text)
{
	auto *gfx = globalContainer->gfx;
	const double unit = gfx->logicalUnitsPerPoint();
	const bool compact = !layout().docked();
	gfx->setClipRect();
	if (!layout().tablet)
		gfx->drawFilledRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h), InGameTouchTheme::paper());
	const ViewRect icon{rect.x + 4 * unit, rect.y + 4 * unit,
		(compact ? 32 : 52) * unit, std::max(0.0, rect.h - 8 * unit)};
	if (sprite && frame >= 0 && frame < sprite->getFrameCount() &&
		sprite->getW(frame) > 0 && sprite->getH(frame) > 0)
	{
		const double factor = std::min({unit, icon.w / sprite->getW(frame), icon.h / sprite->getH(frame)});
		SDL_Rect clip{int(rect.x), int(rect.y), int(rect.w), int(rect.h)};
		gfx->setUITransform(factor, icon.x, icon.y + (icon.h - sprite->getH(frame) * factor) / 2, &clip);
		gfx->drawSprite(0, 0, sprite, frame);
		gfx->setUITransform();
		gfx->setClipRect();
	}
	else
	{
		gfx->drawFilledRect(int(icon.x), int(icon.y), int(icon.w), int(icon.h), 255, 0, 255);
		gfx->drawFilledRect(int(icon.x + icon.w / 4), int(icon.y + icon.h / 4),
			int(icon.w / 2), int(icon.h / 2), 0, 0, 0);
	}
	const ViewRect caption{rect.x + (compact ? 40 : 60) * unit, rect.y,
		std::max(0.0, rect.w - (compact ? 88 : 108) * unit), rect.h};
	double textScale = compact ? .8 : .85;
	// Keep translated building names and the HP line inside the title bar.
	const double lineHeight = globalContainer->standardFont->getStringHeight("Ag") * gfx->textUnitsPerPoint();
	while (textScale > .45 && pointLines(text, caption.w, textScale).size() * lineHeight * textScale > rect.h - 4 * unit)
		textScale -= .05;
	drawPointLabel(caption, text, textScale);
	drawPointLabel({rect.x + rect.w - 48 * unit, rect.y, 48 * unit, rect.h}, "×", 1.2);
}

GameGUITouch::BuildingInventory GameGUITouch::buildingInventory(const MobileLayout &ui) const
{
	BuildingInventory inventory;
	const auto *building = inspectedBuilding();
	if (!building || (!globalContainer->isViewingGame() &&
		!(building->owner().allies & Team::teamNumberToMask(gui.localTeamNo))))
		return inventory;
	std::vector<std::string> labels;
	for (int material = 0; material < MaterialCount; ++material)
		if (building->type->maxMaterial[material] > 0)
			labels.push_back(std::string(getMaterialName(material)) + " " +
				std::to_string(building->materials[material]) + "/" +
				std::to_string(building->type->maxMaterial[material]));
	if (labels.empty()) return inventory;
	auto *gfx = globalContainer->gfx;
	const double unit = gfx->logicalUnitsPerPoint(), gap = 4 * unit;
	auto header = ui.docked() ? ui.panel : hudLayout(ui).identity;
	if (ui.docked()) header.h = InGameTouchTheme::inspectorHeader * unit;
	inventory.bounds = {header.x, header.y + header.h, header.w, 0};
	const int columns = std::min(int(labels.size()), std::max(1, int(header.w / (100 * unit))));
	const double width = std::max(0., (header.w - (columns - 1) * gap) / columns);
	InGameTouchTheme::TextStyle style(globalContainer->standardFont);
	const double line = globalContainer->standardFont->getStringHeight("Ag") * .8 * gfx->textUnitsPerPoint();
	for (size_t first = 0; first < labels.size(); first += columns)
	{
		double height = 26 * unit;
		const size_t end = std::min(labels.size(), first + columns);
		for (size_t i = first; i < end; ++i)
			height = std::max(height, pointLines(labels[i], width, .8).size() * line + 8 * unit);
		for (size_t i = first; i < end; ++i)
			inventory.cells.push_back({{header.x + (i - first) * (width + gap),
				inventory.bounds.y + inventory.bounds.h + gap, width, height}, labels[i]});
		inventory.bounds.h += gap + height;
	}
	return inventory;
}

void GameGUITouch::drawAllocation()
{
	auto *building = inspectedBuilding();
	const auto rect = allocationRect();
	if (!building || rect.h <= 0)
		return;
	const auto *type = building->type;
	auto *sprite = type->miniSpriteImage >= 0 ? type->miniSpritePtr : type->gameSpritePtr;
	const int frame = type->miniSpriteImage >= 0 ? type->miniSpriteImage : type->gameSpriteImage;
	sprite->setBaseColor(presentationColor(building->owner().color));
	const std::string name = buildingDisplayName(*type);
	drawSelectionHeader(rect, sprite, frame,
		(building->showLevel ? std::string(GAGCore::FormattableString(Toolkit::getStringTable()->getString("[%0 · %1]"))
				.arg(name).arg(type->level + 1)) : name) +
			"\n" +
			GAGCore::FormattableString(
				GAGCore::Toolkit::getStringTable()->getString("[%0 / %1 HP · %2]"))
				.arg(building->state().hp)
				.arg(type->hpMax)
				.arg(!globalContainer->isViewingGame() &&
					building->owner().number == gui.drawnScene().panels.local.state().number
						 ? std::string(
							   GAGCore::Toolkit::getStringTable()->getString("[Your colony]"))
						 : GAGCore::FormattableString(
							   GAGCore::Toolkit::getStringTable()->getString("[Team %0]"))
							   .arg(building->owner().number + 1)));
	for (const auto &[cell, label] : buildingInventory(layout()).cells)
	{
		if (!layout().persistentPanel)
		{
			const double u = globalContainer->gfx->logicalUnitsPerPoint();
			paintCard({cell.x + 3 * u, cell.y + 3 * u, cell.w - 6 * u, cell.h - 6 * u},
					   {TouchCard::Tone::Disabled, 8, false});
		}
		else
			globalContainer->gfx->drawFilledRect(float(cell.x), float(cell.y), float(cell.w), float(cell.h),
				InGameTouchTheme::readout());
		drawPointLabel(cell, label, .8);
	}
}

GameGUITouch::HudLayout GameGUITouch::hudLayout(const MobileLayout &ui) const
{
	const auto safe = ui.safe;
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	HudLayout hud;
	const bool wide = safe.w > safe.h || safe.w / unit >= 680 || ui.tablet;
	const bool identity = (inspecting() || inspectingReadOnly()) && !ui.docked();
	const bool stackedWide = wide && ((safe.w / unit - 92) * .23 - 4) / 2 < 82;
	// Tablets have the height for a minimap that is easy to aim at.
	const bool tabletMinimap = ui.tablet && safe.h / unit >= InGameTouchTheme::tabletMinimapMinimumHeight;
	const double side = (tabletMinimap ? InGameTouchTheme::tabletMinimap
		: wide ? (safe.h / unit < 360 && !identity ? 72 : stackedWide ? 104 : 84) : 104) * unit, gap = 4 * unit;
	// The same gap at both screen edges, at the top and between the stats and minimap.
	const double x = safe.x + gap, y = safe.y + gap, rowHeight = 40 * unit;
	hud.minimap = {safe.x + safe.w - side - gap, wide ? y : y + rowHeight + gap, side, side};
	const double available = std::max(0.0, hud.minimap.x - gap - x);
	if (wide)
	{
		// Prestige and conversion imagery get more room than simple counters.
		// Win chance (cell 6) follows prestige; its two digits need little room.
		const int order[] = {0, 1, 2, 3, 6, 4, 5};
		const double weights[] = {.13, .13, .13, .16, .12, .23, .10};
		double left = x;
		for (int slot = 0; slot < 7; ++slot)
		{
			const double width = available * weights[slot];
			hud.cells[order[slot]] = {left, y, width - gap, rowHeight};
			left += width;
		}
		hud.stats = {x, y, available - gap, rowHeight};
	}
	else
	{
		// Keep speed above the minimap, so the second row can give conversions
		// a full visual composition instead of two tiny symbols in one cell.
		for (int i = 0; i < 3; ++i)
			hud.cells[i] = {x + i * available / 3, y, available / 3 - gap, rowHeight};
		hud.cells[5] = {hud.minimap.x, y, side, rowHeight};
		const double prestige = available / 3;
		hud.cells[3] = {x, y + rowHeight + gap, prestige - gap, rowHeight};
		hud.cells[4] = {x + prestige, y + rowHeight + gap, available - prestige - gap, rowHeight};
		// Win chance takes a third row under prestige: still within the
		// minimap's height, and the conversion composition keeps its width.
		hud.cells[6] = {x, y + 2 * (rowHeight + gap), prestige - gap, rowHeight};
		hud.stats = {x, y, available - gap, 3 * rowHeight + 2 * gap};
	}
	const double header = InGameTouchTheme::inspectorHeader * unit;
	hud.identity = {hud.stats.x, hud.stats.y + hud.stats.h + gap, hud.stats.w, header};
	return hud;
}

ViewRect GameGUITouch::notificationBounds() const
{
	const auto ui = layout();
	const auto hud = hudLayout(ui);
	const double unit = globalContainer->gfx->logicalUnitsPerPoint(), gap = 6 * unit;
	const auto inventory = ui.docked() ? ViewRect{} : buildingInventory(ui).bounds;
	const double top = std::max({hud.stats.y + hud.stats.h, hud.minimap.y + hud.minimap.h,
		inventory.y + inventory.h}) + gap;
	double x = ui.safe.x + gap, w = std::max(0., ui.safe.w - 2 * gap);
	if (ui.tablet)
	{
		// Between the toolbox and thumb docks rather than under them.
		const double narrow = std::min(w, 420 * unit);
		x += (w - narrow) / 2;
		w = narrow;
	}
	return {x, top, w, std::max(0., std::min(180 * unit, ui.actions.y - gap - top))};
}

ViewRect GameGUITouch::statRect(const HudLayout &hud, int index) const
{
	return hud.cells[index];
}

ViewRect GameGUITouch::speedRect() const
{
	if (!gui.canChangeGameSpeed())
		return {};
	const auto hud = hudLayout(layout());
	auto rect = statRect(hud, 5);
	// A thumb-sized target reaches below the cell unless the identity bar sits there.
	if (!((inspecting() || inspectingReadOnly()) && !layout().docked()))
		rect.h = std::max(rect.h, InGameTouchTheme::target * globalContainer->gfx->logicalUnitsPerPoint());
	return rect;
}

ViewRect GameGUITouch::minimapRect() const
{
	return hudLayout(layout()).minimap;
}
void GameGUITouch::drawMinimap()
{
	const auto rect = minimapRect();
	auto *gfx = globalContainer->gfx;
	const bool tablet = layout().tablet;
	if (tablet)
	{
		const double u = gfx->logicalUnitsPerPoint();
		paintCard({rect.x - 5 * u, rect.y - 5 * u, rect.w + 10 * u, rect.h + 10 * u}, {TouchCard::Tone::Surface, 12});
	}
	SDL_Rect clip{int(rect.x), int(rect.y), int(rect.w), int(rect.h)};
	gfx->setUITransform(rect.w / 128, rect.x - (gfx->getW() - 128) * rect.w / 128, rect.y, &clip);
	hudMinimap->setMinimapMode(globalContainer->replaying && !globalContainer->replayShowFog
								   ? Minimap::HideFOW
								   : Minimap::ShowFOW);
	hudMinimap->draw(gui.view.drawnScene(), gui.localTeamNo, gui.viewportX, gui.viewportY,
					 int(std::ceil(gui.camera.visibleW() / 32)),
					 int(std::ceil(gui.camera.visibleH() / 32)));
	gui.markManager.drawMinimap(gui.localTeamNo, gfx->getW() - 128, 0, 128, gui.drawnScene());
	gfx->setUITransform();
	gfx->setClipRect();
	if (!tablet)
		gfx->drawRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h), InGameTouchTheme::border());
}
void GameGUITouch::navigateMinimap(ViewPoint point)
{
	navigateMinimapIn(*hudMinimap, minimapRect(), 128, point);
}
std::vector<GameGUITouch::TacticalAction> GameGUITouch::tacticalActions() const
{
	if (showStatistics)
	{
		const auto *stats = gui.teamStats->getLatestStat();
		return {{GAGCore::Toolkit::getStringTable()->getString("[Back to tools]"), -1, "tools"},
				{GAGCore::FormattableString(
					 GAGCore::Toolkit::getStringTable()->getString("[Units: %0]"))
					 .arg(stats->totalUnit),
				 -2, "counter population"},
				{GAGCore::FormattableString(
					 GAGCore::Toolkit::getStringTable()->getString("[Buildings: %0]"))
					 .arg(stats->totalBuilding),
				 -2, "counter buildings"},
				{GAGCore::FormattableString(
					 GAGCore::Toolkit::getStringTable()->getString("[Food: %0 / %1]"))
					 .arg(stats->totalFood)
					 .arg(stats->totalFoodCapacity),
				 -2, "counter food"},
				{GAGCore::FormattableString(
					 GAGCore::Toolkit::getStringTable()->getString("[Need food: %0]"))
					 .arg(stats->needFood),
				 -2, "counter hungry"},
				{GAGCore::FormattableString(
					 GAGCore::Toolkit::getStringTable()->getString("[Need healing: %0]"))
					 .arg(stats->needHeal),
				 -2, "counter hurt"},
				{GAGCore::FormattableString(
					 GAGCore::Toolkit::getStringTable()->getString("[Attack: %0]"))
					 .arg(stats->totalAttackPower),
				 -2, "counter attack"},
				{GAGCore::FormattableString(
					 GAGCore::Toolkit::getStringTable()->getString("[Defense: %0]"))
					 .arg(stats->totalDefensePower),
				 -2, "counter defence"}};
	}
	auto toggle = [](const std::string &label, bool selected)
	{ return std::string(selected ? "[x] " : "[ ] ") + label; };
	std::vector<TacticalAction> result = {
		{GAGCore::Toolkit::getStringTable()->getString("[Statistics]"), 3, "statistics"},
		{toggle(GAGCore::Toolkit::getStringTable()->getString("[Starvation overlay]"),
				gui.showStarvingMap),
		 20, "starving"},
		{toggle(GAGCore::Toolkit::getStringTable()->getString("[Damage overlay]"),
				gui.showDamagedMap),
		 21, "damaged"},
		{toggle(GAGCore::Toolkit::getStringTable()->getString("[Defense overlay]"),
				gui.showDefenseMap),
		 22, "defense"},
		{toggle(GAGCore::Toolkit::getStringTable()->getString("[Fertility overlay]"),
				gui.showFertilityMap),
		 23, "fertility"},
		{toggle(GAGCore::Toolkit::getStringTable()->getString("[Health and food bars]"),
				gui.drawHealthFoodBar),
		 6, "bars"},
		{GAGCore::Toolkit::getStringTable()->getString("[Message history]"), 4, "history"}};
	if (!globalContainer->isViewingGame())
	{
		result.push_back(
			{GAGCore::Toolkit::getStringTable()->getString("[Mark map for allies]"), 5, "mark"});
		result.push_back({GAGCore::Toolkit::getStringTable()->getString("[Chat]"), 1, "chat"});
	}
	else
	{
		std::vector<TacticalAction> playback = {
			{toggle(GAGCore::Toolkit::getStringTable()->getString("[fog of war]"),
					globalContainer->replayShowFog),
			 31, "spectator fog"},
			{toggle(GAGCore::Toolkit::getStringTable()->getString("[combined vision]"),
					globalContainer->replayVisibleTeams == 0xffffffff),
			 32, "spectator vision"},
			{toggle(GAGCore::Toolkit::getStringTable()->getString("[Show zones]"),
					globalContainer->replayShowAreas),
			 33, "spectator areas"},
			{toggle(GAGCore::Toolkit::getStringTable()->getString("[show flags]"),
					globalContainer->replayShowFlags),
			 34, "spectator flags"}};
		for (int i = 0; i < gui.drawnScene().entities.teamCount; ++i)
			playback.push_back(
				{toggle((GAGCore::FormattableString(
							 GAGCore::Toolkit::getStringTable()->getString("[View team %0]"))
							 .arg(i + 1))
							.c_str(),
						gui.localTeamNo == i),
				 40 + i, "team"});
		playback.insert(playback.end(), result.begin(), result.end());
		return playback;
	}
	return result;
}
bool GameGUITouch::inspectingResource() const
{
	return gui.selectionMode == GameGUI::RESOURCE_SELECTION;
}

std::optional<GameGUITouch::ResourceInfo> GameGUITouch::resourceInfo() const
{
	if (!inspectingResource()) return {};
	const auto &r = gui.drawnScene().map.getResource(size_t(gui.selectionResource()));
	if (r.type == NO_RES_TYPE) return {};
	const auto id = static_cast<ResourceId>(r.type);
	const auto& catalog = gui.drawnScene().map.resourceRegistry();
	ResourceInfo info;
	info.resource = r.type;
	info.name = getResourceDisplayName(catalog.presentation(id).name);
	info.sprite = catalog.presentation(id).frame(r.amount, 0, 0);
	for (unsigned m=0; m<MaterialCount; ++m)
	{
		const auto& yield = catalog.yields(id)[m];
		if (!yield.capacity) continue;
		if (!info.amount.empty()) info.amount += "\n";
		const auto amount = gui.drawnScene().map.materialAmountAt(size_t(gui.selectionResource()),m);
		info.amount += getMaterialName(m) + ": " + (yield.consumption == ResourceConsumption::Infinite && amount > 0 ? std::string("∞") :
			std::to_string(amount)+"/"+std::to_string(yield.capacity));
	}
	return info;
}

bool GameGUITouch::inspectingReadOnly() const
{
	return inspectingResource() || gui.selectionMode == GameGUI::UNIT_SELECTION;
}

ViewRect GameGUITouch::readOnlyCloseRect() const
{
	const auto panel = inspectingReadOnly() ? allocationRect() : layout().panel;
	const double target = 48 * globalContainer->gfx->logicalUnitsPerPoint();
	return {panel.x + panel.w - target, panel.y, target, inspectingReadOnly() ? panel.h : target};
}

void GameGUITouch::drawResourceInfo()
{
	const auto info = resourceInfo();
	const auto rect = allocationRect();
	if (!info || rect.h <= 0) return;
	const auto &map = gui.drawnScene().map;
	auto *sprite = ResourceSprites::resolve(map.frozenResourceRegistry(), map.frozenAssetBundle())
		.sprite(static_cast<ResourceId>(info->resource));
	drawSelectionHeader(rect, sprite, info->sprite,
		info->name + (info->amount.empty() ? "" : "\n" + info->amount));
}

void GameGUITouch::drawTacticalPanel()
{
	auto *gfx = globalContainer->gfx;
	const double unit = gfx->logicalUnitsPerPoint();
	const auto panel = layout().panel;
	const auto rows = tacticalActions();
	labelClip = panel;
	for (size_t i = 0; i < rows.size(); ++i)
	{
		ViewRect rect{panel.x, panel.y + (i * 56 - panelScroll) * unit, panel.w, 48 * unit};
		gfx->setClipRect(int(panel.x), int(panel.y), int(panel.w), int(panel.h));
		gfx->drawFilledRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h),
							InGameTouchTheme::field());
		drawPointLabel(rect, rows[i].label, .9);
	}
	labelClip.reset();
	gfx->setClipRect();
}

std::vector<std::pair<std::string, std::string>> GameGUITouch::unitInfoRows() const
{
	const auto &u = gui.drawnScene().panels.unit;
	if (!u.valid) return {};
	auto *strings = Toolkit::getStringTable();
	std::vector<std::pair<std::string, std::string>> rows;
	auto value = [&](const char *key, std::string text) {
		rows.emplace_back(strings->getString(key), std::move(text));
	};
	value("[hp]", std::to_string(u.state().hp) + " / " + std::to_string(u.state().performance[HP]));
	value("[food]", std::to_string(Sint64(u.state().hungry) * 100 / u.foodCapacity) + "% (" + std::to_string(u.state().fruitCount) + ")");
	value("[current speed]", std::to_string(u.state().speed));
	if (u.state().performance[ARMOR]) value("[armor]", std::to_string(u.realArmor));
	if (u.state().performance[HARVEST]) {
		if (u.state().carriedMaterial < 0) value("[carry]", strings->getString("[don't carry anything]"));
		else value("[carry]", getMaterialName(u.state().carriedMaterial));
	}
	const std::pair<int, const char *> abilities[] = {{WALK,"[Walk]"}, {SWIM,"[Swim]"}, {BUILD,"[Build]"},
		{HARVEST,"[Harvest]"}, {ATTACK_SPEED,"[At. speed]"}, {ATTACK_STRENGTH,"[At. strength]"},
		{MAGIC_ATTACK_AIR,"[Magic At. Air]"}, {MAGIC_ATTACK_GROUND,"[Magic At. Ground]"}};
	for (const auto &[ability,key] : abilities)
		if (u.state().performance[ability]) {
			const bool attack = ability == ATTACK_STRENGTH || ability == MAGIC_ATTACK_AIR || ability == MAGIC_ATTACK_GROUND;
			const Sint64 strength = (Sint64(u.state().performance[ability]) + (attack ? u.state().experienceLevel : 0)) *
				(ability == ATTACK_STRENGTH ? u.glassCannonScale : 1);
			value(key, std::to_string(strength) + " · " + strings->getString("[level]") + " " +
				std::to_string(u.state().level[ability] + (ability == SWIM ? 0 : 1)));
		}
	if (u.state().performance[ATTACK_STRENGTH] || u.state().performance[MAGIC_ATTACK_AIR] || u.state().performance[MAGIC_ATTACK_GROUND])
		rows.emplace_back("XP", std::to_string(u.state().experience) + " / " + std::to_string(u.nextLevelThreshold));
	return rows;
}

void GameGUITouch::drawUnitPanel()
{
	auto *gfx = globalContainer->gfx;
	const auto ui = layout();
	const auto panel = ui.panel;
	const double unit = gfx->logicalUnitsPerPoint();
	const double rowHeight = InGameTouchTheme::unitStatRow * unit * InGameTouchTheme::textGrowth();
	const auto rows = unitInfoRows();
	const auto &selected = gui.drawnScene().panels.unit;
	if (selected.valid)
	{
		auto *sprite = globalContainer->unitmini;
		sprite->setBaseColor(presentationColor(selected.owner().color));
		drawSelectionHeader(allocationRect(), sprite, selected.meshClass,
			std::string(getUnitName(selected.state().typeNum, *gui.drawnScene().world.catalogs->units)) + "\n" + displayPlayerName(selected.owner().firstPlayerName));
	}
	// A solid surface keeps the map from competing with the unit's numbers.
	auto background = InGameTouchTheme::paper();
	background.a = 255;
	const double top = panel.y + (ui.docked() ? InGameTouchTheme::inspectorHeader * unit : 0);
	gfx->drawFilledRect(float(panel.x), float(top), float(panel.w), float(panel.y + panel.h - top), background);
	drawPointLabel({panel.x + 8 * unit, top, panel.w - 16 * unit, InGameTouchTheme::unitStatsTitle * unit},
		Toolkit::getStringTable()->getString("[Statistics]"), .85, true);
	const auto content = panelContent();
	labelClip = content;
	for (size_t i = 0; i < rows.size(); ++i)
	{
		const ViewRect row{panel.x + 8 * unit, content.y + i * rowHeight - panelScroll * unit,
			panel.w - 16 * unit, rowHeight - 2 * unit};
		gfx->setClipRect(int(content.x), int(content.y), int(content.w), int(content.h));
		auto fill = i % 2 ? InGameTouchTheme::readout() : InGameTouchTheme::field();
		fill.a = 255;
		gfx->drawFilledRect(float(row.x), float(row.y), float(row.w), float(row.h), fill);
		drawPointLabel({row.x, row.y, row.w * .45, row.h}, rows[i].first, .8, true);
		drawPointLabel({row.x + row.w * .45, row.y, row.w * .55, row.h}, rows[i].second, .9);
	}
	labelClip.reset();
	gfx->setClipRect();
	gfx->drawRect(int(panel.x), int(top), int(panel.w), int(panel.y + panel.h - top), InGameTouchTheme::border());
}
