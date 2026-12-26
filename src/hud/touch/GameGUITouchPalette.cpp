#include "render/scene/BuildingCatalogView.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "GameGUITouch.h"
#include "InGameTouchTheme.h"
#include "MobileSafeArea.h"
#include "ThumbSide.h"
#include "GameGUI.h"
#include "GameGUIInternal.h"
#include "GlobalContainer.h"
#include "BuildingType.h"
#include "IntBuildingType.h"
#include <Toolkit.h>
#include <StringTable.h>
#include <algorithm>
#include <cmath>
#include "render/scene/Scene.h"
#include "GameGUIToolManager.h"
using namespace GAGCore;

bool GameGUITouch::showsBuildPalette() const
{
	// Spacious layouts keep the palette visible while a placement is active.
	// Phone visibility remains controlled by the panel's own bounds.
	return (gui.selectionMode == GameGUI::NO_SELECTION ||
			gui.selectionMode == GameGUI::TOOL_SELECTION) &&
		   (gui.displayMode == GameGUI::CONSTRUCTION_VIEW ||
			gui.displayMode == GameGUI::FLAG_VIEW) &&
		   !globalContainer->isViewingGame();
}
std::vector<GameGUITouch::PaletteItem> GameGUITouch::paletteItems() const
{
	const bool flags = gui.displayMode == GameGUI::FLAG_VIEW;
	const auto &names = flags ? gui.flagsChoiceName : gui.buildingsChoiceName;
	const auto &enabled = flags ? gui.flagsChoiceState : gui.buildingsChoiceState;
	std::vector<PaletteItem> items;
	for (size_t i = 0; i < names.size(); ++i)
		items.push_back({names[i], enabled[i]});
	if (flags)
		for (int i = 0; i < gui.toolManager.zoneTypeCount(); ++i)
			items.push_back({"zone:" + std::to_string(i), true});
	return items;
}
bool GameGUITouch::paletteRail(const MobileLayout &ui) const
{
	return usesHUD() && !ui.persistentPanel;
}
GameGUITouch::PaletteCell GameGUITouch::paletteCell(const MobileLayout &ui) const
{
	using namespace InGameTouchTheme;
	if (!paletteRail(ui))
		return {InGameTouchTheme::paletteCell, InGameTouchTheme::paletteCell, 0};
	if (ui.tablet)
		return {tabletPaletteCell, tabletPaletteCell, tabletPaletteLabel};
	const double label = phonePaletteLabel * textGrowth(),
				 height = std::max(phonePaletteIcon + phonePaletteLabel, phonePaletteMinimumIcon + label);
	if (gui.displayMode != GameGUI::FLAG_VIEW)
		return {phonePaletteCell, height, label};
	if (ui.safe.w <= ui.safe.h)
		return {phoneFlagCell, InGameTouchTheme::paletteCell, 0, true};
	// Flags and zones share one landscape row, narrowed to fit. layout() asks in
	// points and drawing in drawable units, so measure the window itself.
	auto *gfx = globalContainer->gfx;
	const auto insets = presentationSafeInsets(gfx);
	const double width = gfx->getW() / gfx->logicalUnitsPerPoint() - insets.left - insets.right - railInset;
	const double count = std::max<size_t>(1, paletteItems().size());
	return {std::min(phonePaletteCell, (width - gap) / count - gap), height, label};
}
std::string GameGUITouch::choiceName(const std::string &name)
{
	auto *strings = Toolkit::getStringTable();
	if (name.starts_with("zone:"))
	{
		const char *zones[] = {"[Forbid]", "[Guard]", "[Clear]", "[Farm]"};
		return strings->getString(zones[std::clamp(name.back() - '0', 0, 3)]);
	}
	return strings->getString("[" + name.substr(0, name.find('.')) + "]");
}
void GameGUITouch::drawFittedLabel(ViewRect rect, const std::string &text, double textScale)
{
	auto *font = globalContainer->standardFont;
	const double units = globalContainer->gfx->textUnitsPerPoint();
	const auto fits = [&](double scale)
	{
		InGameTouchTheme::TextStyle style(font);
		if (pointLines(text, rect.w, scale).size() * font->getStringHeight("Ag") * scale * units > rect.h)
			return false;
		// Wrapping splits a word only when it is wider than the line.
		for (size_t at = 0; at < text.size();)
		{
			const auto end = std::min(text.find(' ', at), text.size());
			if (font->getStringWidth(text.substr(at, end - at)) > rect.w / (scale * units) - 8)
				return false;
			at = end + 1;
		}
		return true;
	};
	// One slightly smaller line reads better than two cramped ones.
	{
		InGameTouchTheme::TextStyle style(font);
		const double single = (rect.w - units) / ((font->getStringWidth(text) + 8) * units);
		if (single < textScale && single >= textScale * .84 && font->getStringHeight("Ag") * single * units <= rect.h)
			textScale = single;
	}
	while (textScale > .5 && !fits(textScale))
		textScale -= .04;
	drawPointLabel(rect, text, textScale);
}
int GameGUITouch::paletteColumns(const MobileLayout &ui) const
{
	const int count = std::max(1, int(paletteItems().size()));
	const bool flags = gui.displayMode == GameGUI::FLAG_VIEW;
	if (!paletteRail(ui))
		return flags ? count : 4;
	const bool landscape = ui.safe.w > ui.safe.h;
	if (flags)
		return landscape ? count : 1;
	return landscape ? InGameTouchTheme::railColumnsLandscape : InGameTouchTheme::railColumnsPortrait;
}
// The rail stacks upward from its bottom edge, so revealing hidden (higher)
// rows moves content down: drags, wheels and paging scroll the other way.
double GameGUITouch::paletteScrollSign() const
{
	return showsBuildPalette() && paletteRail(layout()) ? -1 : 1;
}
ViewRect GameGUITouch::paletteItemRect(size_t index) const
{
	const auto content = panelContent();
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	const auto ui = layout();
	const int columns = paletteColumns(ui);
	if (paletteRail(ui))
	{
		// Row-major from the toolbox corner, opposite the selected thumb.
		const auto size = paletteCell(ui);
		const double gap = InGameTouchTheme::gap * unit, w = size.w * unit, h = size.h * unit;
		const int row = int(index) / columns, column = int(index) % columns;
		const double x = ThumbSide::toolboxLeft() ? content.x + gap + column * (w + gap)
										   : content.x + content.w - gap - w - column * (w + gap);
		const double y = content.y + content.h - gap - h - row * (h + gap) + panelScroll * unit;
		return {x, y, w, h};
	}
	const bool flags = gui.displayMode == GameGUI::FLAG_VIEW;
	const double cell =
		flags ? std::min(InGameTouchTheme::paletteCell,
						 (content.w / unit - 8 - (columns - 1) * InGameTouchTheme::gap) / columns)
			  : InGameTouchTheme::paletteCell;
	const double stride = (cell + InGameTouchTheme::gap) * unit;
	return {content.x + 4 * unit + (index % columns) * stride,
			content.y + 4 * unit + (index / columns) * stride - panelScroll * unit, cell * unit,
			InGameTouchTheme::paletteCell * unit};
}
std::optional<GameGUITouch::PaletteItem> GameGUITouch::paletteItemAt(ViewPoint point) const
{
	if (!showsBuildPalette() || !layout().panel.contains(point))
		return {};
	const auto items = paletteItems();
	for (size_t i = 0; i < items.size(); ++i)
		if (paletteItemRect(i).contains(point))
			return items[i];
	return {};
}
void GameGUITouch::drawZoneIcon(ViewRect box, int zone, const SDL_Rect *clip)
{
	auto *gfx = globalContainer->gfx;
	zone = std::clamp(zone, 0, 3);
	Sprite *const patterns[] = {globalContainer->areaForbidden, globalContainer->areaGuard,
								globalContainer->areaClearing, globalContainer->areaFarm};
	auto *pattern = patterns[zone];
	int side = int(std::min(box.w, box.h));
	int x = int(box.x + (box.w - side) / 2), y = int(box.y + (box.h - side) / 2);
	const int border = std::max(1, int(std::lround(1.5 * gfx->logicalUnitsPerPoint())));
	gfx->drawFilledRect(x, y, side, side, InGameTouchTheme::zonePreviewEdge[zone]);
	x += border, y += border, side -= 2 * border;
	gfx->drawFilledRect(x, y, side, side, InGameTouchTheme::zoneIconGround);
	gfx->drawFilledRect(x, y, side, side, InGameTouchTheme::zonePreview[zone]);
	const double factor = double(side) / pattern->getW(0);
	gfx->setUITransform(factor, x, y, clip);
	gfx->drawSprite(0, 0, pattern, 0);
	gfx->setUITransform();
	if (clip)
		gfx->setClipRect(clip->x, clip->y, clip->w, clip->h);
}
void GameGUITouch::drawBuildPalette()
{
	auto *gfx = globalContainer->gfx;
	const double unit = gfx->logicalUnitsPerPoint();
	const auto content = panelContent();
	const auto items = paletteItems();
	const auto ui = layout();
	const auto size = paletteCell(ui);
	const bool labelled = paletteRail(ui);
	const double labelHeight = size.label * unit;
	SDL_Rect clip{int(content.x), int(content.y), int(content.w), int(content.h)};
	const auto previousLabelClip = labelClip;
	labelClip = content;
	for (size_t i = 0; i < items.size(); ++i)
	{
		const auto cell = paletteItemRect(i);
		auto rect = cell;
		gfx->setClipRect(clip.x, clip.y, clip.w, clip.h);
		if (paletteRail(ui))
			paintCard({cell.x + 2 * unit, cell.y + 2 * unit, cell.w - 4 * unit, cell.h - 4 * unit},
					   {items[i].enabled ? TouchCard::Tone::Raised : TouchCard::Tone::Disabled, 14, false});
		else
		{
			gfx->drawFilledRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h),
								items[i].enabled ? InGameTouchTheme::field() : InGameTouchTheme::paper());
			gfx->drawRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h), InGameTouchTheme::border());
		}
		if (items[i].name.starts_with("zone:"))
        {
            const int zone=items[i].name.back()-'0';
            const int anchor=zone==0 ? GameGUI::HighlightForbiddenZoneOnPanel : zone==1 ? GameGUI::HighlightGuardZoneOnPanel : GameGUI::HighlightClearingZoneOnPanel;
            if(gui.highlights.count(anchor)) gfx->drawRect(int(rect.x+2),int(rect.y+2),int(rect.w-4),int(rect.h-4),Color(255,220,80));
			// Icon and name sit where a flag's do; the unnamed grid stacks them in its square.
			const auto name = choiceName(items[i].name);
			if (size.beside)
			{
				const double icon = InGameTouchTheme::paletteCell * unit;
				drawZoneIcon({cell.x + 10 * unit, cell.y + 10 * unit, icon - 20 * unit, cell.h - 20 * unit}, zone, &clip);
				drawFittedLabel({cell.x + icon, cell.y + 4 * unit, cell.w - icon - 4 * unit, cell.h - 8 * unit}, name, .85);
			}
			else
			{
				const double label = labelled ? labelHeight : 20 * unit, icon = cell.h - label;
				drawZoneIcon({cell.x, cell.y + 7 * unit, cell.w, icon - 10 * unit}, zone, &clip);
				drawFittedLabel({cell.x + 1 * unit, cell.y + icon - 3 * unit, cell.w - 2 * unit, label}, name,
								labelled && !ui.tablet ? .8 : .72);
			}
			continue;
		}
		rect.h -= labelHeight;
		if (size.beside)
			rect.w = InGameTouchTheme::paletteCell * unit;
		auto *type = BuildingCatalogView(*gui.drawnScene().buildingTypes).getByType(items[i].name.c_str(), 0, false);
		if (type)
		{
			auto *sprite = type->miniSpriteImage >= 0 ? type->miniSpritePtr : type->gameSpritePtr;
			const int frame =
				type->miniSpriteImage >= 0 ? type->miniSpriteImage : type->gameSpriteImage;
			sprite->setBaseColor(presentationColor(gui.drawnScene().panels.local.state().color));
			const double factor = std::min({unit, (rect.w - 8 * unit) / sprite->getW(frame),
											(rect.h - 8 * unit) / sprite->getH(frame)});
			gfx->setUITransform(factor, rect.x + (rect.w - sprite->getW(frame) * factor) / 2,
								rect.y + (rect.h - sprite->getH(frame) * factor) / 2, &clip);
			gfx->drawSprite(0, 0, sprite, frame);
			gfx->setUITransform();
		}
		if (labelled)
		{
			gfx->setClipRect(clip.x, clip.y, clip.w, clip.h);
			const auto name = choiceName(items[i].name);
			if (size.beside)
				drawFittedLabel({rect.x + rect.w, cell.y + 4 * unit, cell.w - rect.w - 4 * unit, cell.h - 8 * unit}, name, .85);
			else
				drawFittedLabel({cell.x + 1 * unit, rect.y + rect.h - 3 * unit, cell.w - 2 * unit, labelHeight}, name,
								ui.tablet ? .72 : .8);
		}
        if(type && gui.highlights.count(int(GameGUI::HighlightBuildingOnPanel)+type->shortTypeNum))
            gfx->drawRect(int(cell.x+2),int(cell.y+2),int(cell.w-4),int(cell.h-4),Color(255,220,80));
    }
    gfx->setClipRect();
	labelClip = previousLabelClip;
    if (placement && !placement->dragging)
	{
		const ViewRect help{content.x, std::max(layout().safe.y, content.y - 48 * unit), content.w,
							48 * unit};
		gfx->drawFilledRect(int(help.x), int(help.y), int(help.w), int(help.h),
							InGameTouchTheme::paper());
		drawPointLabel(help, choiceName(placement->building),
					   .9);
	}
}
void GameGUITouch::activatePalette(const PaletteItem &item)
{
	if (!item.enabled || globalContainer->isViewingGame()) return;
	if (item.name.starts_with("zone:"))
	{
		gui.setSelection(GameGUI::BRUSH_SELECTION);
		gui.brush.defaultSelection();
		gui.toolManager.activateZoneTool(static_cast<GameGUIToolManager::ZoneType>(item.name.back() - '0'));
		panelOpen = false;
		return;
	}
	gui.setSelection(GameGUI::TOOL_SELECTION, const_cast<char *>(item.name.c_str()));
	panelOpen = false;
}
void GameGUITouch::tapBuildPalette(ViewPoint point)
{
	if (const auto item = paletteItemAt(point)) activatePalette(*item);
}
