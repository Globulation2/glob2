// SPDX-License-Identifier: GPL-3.0-or-later
#include <FormatableString.h>
#include <algorithm>
#include "InGameTouchTheme.h"
#include "GameGUITouch.h"
#include "GameGUI.h"
#include "GameGUIInternal.h"
#include "GlobalContainer.h"
#include "Order.h"
#include "Unit.h"
#include "UnitDisplayNames.h"
#include <Toolkit.h>
#include <StringTable.h>
#include "Building.h"
#include "render/scene/ScenePanels.h"
#include "render/scene/Scene.h"
using namespace GAGCore;

namespace
{
	//! The construction action a building offers (cancel repair/upgrade, repair,
	//! upgrade), or empty. One rule for the drawn panel and for input validation.
	std::string constructionActionLabel(int constructionResultState, int buildingState, const BuildingType *type,
										int hp, bool hardSpaceForRepair, bool hardSpaceForUpgrade, int maxHp)
	{
		auto tr = [](const char *key) { return std::string(Toolkit::getStringTable()->getString(key)); };
		if (constructionResultState == Building::REPAIR)
			return tr("[cancel repair]");
		if (constructionResultState == Building::UPGRADE)
			return tr("[cancel upgrade]");
		if (buildingState == Building::ALIVE && !type->isBuildingSite)
		{
			if (hp < maxHp && type->semantics.repairable && hardSpaceForRepair)
				return tr("[repair]");
			if (hp == maxHp && hardSpaceForUpgrade)
				return tr("[upgrade]");
		}
		return {};
	}


}

bool GameGUITouch::inspecting() const
{
	return gui.selectionMode == GameGUI::BUILDING_SELECTION && std::holds_alternative<BuildingRef>(gui.selection);
}

const SceneBuildingPanel *GameGUITouch::inspectedBuilding() const
{
	if (!inspecting())
		return nullptr;
	// The panel was extracted for the selection current when the frame was drawn.
	const SceneBuildingPanel &panel = gui.drawnScene().panels.building;
	const BuildingRef selected = std::get<BuildingRef>(gui.selection);
	if (!panel.valid || panel.state().gid != selected.gid || panel.state().scriptIdentity != selected.generation)
		return nullptr;
	return &panel;
}
std::vector<GameGUITouch::BuildingAction> GameGUITouch::buildingActions() const
{
	std::vector<BuildingAction> result;
	auto *b = inspectedBuilding();
	if (!b)
		return result;
	// Viewing exposes the configuration, while the input paths separately
	// enforce ownership and spectator/replay restrictions.
	if (!globalContainer->isViewingGame() && b->owner().number != gui.drawnScene().panels.local.state().number)
		return result;
	if (b->type->maxUnitWorking && b->state().buildingState == Building::ALIVE)
	{
		result.push_back({GAGCore::FormattableString(GAGCore::Toolkit::getStringTable()->getString(
														 "[Assigned %0 · Target %1]"))
							  .arg(b->state().working.count)
							  .arg(allocation && allocation->kind == 6 && allocation->building == b->state().gid
									   ? allocation->requested
									   : gui.displayedMaxUnitWorking(*b)), 6, 0, false, "workers"});
		result.push_back({GAGCore::Toolkit::getStringTable()->getString("[priority]"), 7, 0, false, "priority"});
	}
	if (b->type->maxUnitStayRange>0)
		result.push_back({GAGCore::FormattableString(
							  GAGCore::Toolkit::getStringTable()->getString("[Range: %0]"))
							  .arg(gui.displayedUnitStayRange(*b)), 8, 0, false, "range"});
	auto tr = [](const char *key)
	{ return std::string(Toolkit::getStringTable()->getString(key)); };
	if (b->type->semantics.production.enabledUnitMask)
	{
		const auto ratio = gui.displayedRatio(*b);
		for (int i = 0; i < NB_UNIT_TYPE; ++i)
			if (b->type->semantics.production.recipes[i].enabled) result.push_back({std::string(getUnitName(i)) + ": " + std::to_string(ratio[i]), 0, i, false, "production"});
	}
	if (b->type->zonable[WORKER])
	{
		for (int i = 0; i < MaterialCount; ++i)
			if (gui.drawnScene().clearableMaterial(i))
				result.push_back({getMaterialName(i), 1, i, gui.displayedClearingResource(*b, i), "clear"});
	}
	if (b->type->zonable[WORKER])
	{
		for (int i=0; i<NB_UNIT_LEVELS; ++i)
			result.push_back({std::string(getUnitName(WORKER))+": "+GAGCore::FormattableString(tr("[Min required level %0]")).arg(i+1),
				12,i,gui.displayedMinWorkerLevelToFlag(*b)==i, "level"});
	}
	if (b->type->zonable[WARRIOR])
	{
		for (int i = 0; i < NB_UNIT_LEVELS; ++i)
			result.push_back({GAGCore::FormattableString(tr("[Min required level %0]")).arg(i + 1),
							  2, i, gui.displayedMinLevelToFlag(*b) == i, "level"});
	}
	if (b->type->zonable[EXPLORER])
	{
		const char *names[] = {"[any explorer]", "[ground attack]"};
		for (int i = 0; i < EXPLORATION_FLAG_OPTION_COUNT; ++i)
			result.push_back({tr(names[i]), 11, i, gui.displayedExplorersRequireBombing(*b) == bool(i), "bombing"});
	}
	const std::string construction = constructionActionLabel(b->state().constructionResultState, b->state().buildingState, b->type, b->state().hp,
		b->hardSpaceForRepair, b->hardSpaceForUpgrade, b->state().maxHp);
	if (!construction.empty())
		result.push_back({construction, 3, 0, false, "construction"});
	if (b->state().buildingState == Building::WAITING_FOR_DESTRUCTION)
		result.push_back({tr("[cancel destroy]"), 4, 0, false, "destroy"});
	else if (b->state().buildingState == Building::ALIVE)
	{
		result.push_back({confirmDestroy
							  ? GAGCore::FormattableString(tr("[Confirm %0]")).arg(tr("[destroy]"))
							  : tr("[destroy]"), 4, 0, false, "destroy"});
		if (confirmDestroy)
			result.push_back({tr("[Cancel]"), 5, 0, false, "cancel"});
	}
	// Confirmation must remain reachable even when inventory leaves only a
	// short row panel. Other controls dismiss confirmation on contact anyway.
	if (confirmDestroy)
		std::erase_if(result, [](const auto &row) { return row.kind != 4 && row.kind != 5; });
	return result;
}
// Local point-space boxes are the sole source of layout for input and drawing.
std::vector<ViewRect> GameGUITouch::buildingActionBoxes(double width) const
{
	const auto rows = buildingActions();
	std::vector<ViewRect> boxes;
	double y = 0;
	for (size_t i = 0; i < rows.size();)
	{
		size_t count = 1;
		const int kind = rows[i].kind;
		if (kind == 0 || kind == 1 || kind == 2 || kind == 11 || kind == 12)
		{
			while (i + count < rows.size() && rows[i + count].kind == kind)
				++count;
			count = std::min(count, size_t(kind == 0 ? 3 : 2));
		}
		else if (kind == 6 && width >= InGameTouchTheme::inspectorWide && i + 1 < rows.size() &&
				 rows[i + 1].kind == 7)
			count = 2;
		else if (kind >= 3 && kind <= 5)
		{
			// Confirmation adds Cancel beside the destructive action, never
			// below the visible panel.
			while (i + count < rows.size() && rows[i + count].kind >= 3 &&
				   rows[i + count].kind <= 5)
				++count;
		}
		// Tablets keep the destructive group clear of the frequent controls
		// above it, which a thumb rising from the grip passes first.
		if (tabletLayout && kind >= 3 && kind <= 5 && y > 0)
			y += 24;
		const double height =
			kind == 0 ? InGameTouchTheme::ratioRow : InGameTouchTheme::inspectorRow;
		for (size_t k = 0; k < count; ++k)
			boxes.push_back({k * width / count, y, width / count, height});
		y += height;
		i += count;
	}
	return boxes;
}
double GameGUITouch::buildingActionsHeight(double width) const
{
	const auto boxes = buildingActionBoxes(width);
	return boxes.empty() ? InGameTouchTheme::inspectorRow : boxes.back().y + boxes.back().h;
}
ViewRect GameGUITouch::buildingActionRect(size_t index) const
{
	const auto content = panelContent();
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	const auto boxes = buildingActionBoxes(content.w / unit);
	if (index >= boxes.size())
		return {};
	const auto box = boxes[index];
	return {content.x + box.x * unit, content.y + (box.y - actionScroll) * unit, box.w * unit,
			box.h * unit};
}
bool GameGUITouch::drawTabletAction(const BuildingAction &row, ViewRect rect)
{
	// Tablet inspector rows as separate rounded controls on the card; the hit
	// rectangles are unchanged, only the painting differs.
	auto *gfx = globalContainer->gfx;
	const double u = gfx->logicalUnitsPerPoint();
	const ViewRect inner{rect.x + 6 * u, rect.y + 3 * u, rect.w - 12 * u, rect.h - 6 * u};
	using TouchCard::Glyph;
	using TouchCard::Tone;
	auto *strings = Toolkit::getStringTable();
	const bool guided = (row.kind == 3 && gui.highlights.count(GameGUI::HighlightUpgradeButton)) ||
						(row.kind == 0 && gui.highlights.count(GameGUI::HighlightRatioBar)) ||
						(row.kind == 6 && gui.highlights.count(GameGUI::HighlightUnitsAssignedBar));
	if (guided)
		return false; // Tutorials keep their highlighted classic row.
	if (row.kind == 7)
	{
		const std::string labels[] = {strings->getString("[↓ Low]"), strings->getString("[= Normal]"),
									  strings->getString("[↑ High]")};
		const int chosen = gui.displayedPriority(*inspectedBuilding()) + 1;
		for (int k = 0; k < 3; ++k)
		{
			const ViewRect b{inner.x + k * (inner.w + 6 * u) / 3, inner.y, (inner.w + 6 * u) / 3 - 6 * u, inner.h};
			drawCard(b, {k == chosen ? Tone::Primary : Tone::Raised, 12, k == chosen}, labels[k], .8);
		}
		return true;
	}
	if (row.kind == 4)
	{
		drawCard(inner, {Tone::Danger, 14, true, Glyph::Trash, true}, row.label, .95);
		return true;
	}
	auto roundButton = [&](ViewRect r, Glyph glyph)
	{
		const double side = std::min(r.w, r.h) - 4 * u;
		paintCard({r.x + (r.w - side) / 2, r.y + (r.h - side) / 2, side, side}, {Tone::Raised, side / u / 2, true, glyph});
	};
	if (row.kind == 6 || row.kind == 8)
	{
		const double pad = std::min(48 * u, rect.h);
		roundButton({rect.x + 2 * u, rect.y, pad, rect.h}, Glyph::Minus);
		roundButton({rect.x + rect.w - pad - 2 * u, rect.y, pad, rect.h}, Glyph::Plus);
		drawPointLabel({rect.x + pad, rect.y, rect.w - 2 * pad, row.kind == 6 ? 26 * u : rect.h}, row.label,
					   row.kind == 6 ? .85 : 1.0);
		if (row.kind == 6)
		{
			const double fraction =
				(allocation ? allocation->requested : gui.displayedMaxUnitWorking(*inspectedBuilding())) /
				double(std::max(1, inspectedBuilding()->type->semantics.assignmentLimit));
			const double left = rect.x + pad + 10 * u, width = rect.w - 2 * pad - 20 * u, y = rect.y + 34 * u;
			paintCard({left, y - 3 * u, width, 6 * u}, {Tone::Disabled, 3, false});
			if (fraction > 0)
				paintCard({left, y - 3 * u, std::max(6 * u, width * fraction), 6 * u}, {Tone::Primary, 3, false});
			const Color gold = InGameTouchTheme::border();
			dialPainter.circle({left + width * fraction, y}, 10 * u, Color(gold.r, gold.g, gold.b, 255));
			dialPainter.circle({left + width * fraction, y}, 4 * u, InGameTouchTheme::ink());
		}
		return true;
	}
	if (row.kind == 0)
	{
		paintCard(inner, {Tone::Raised, 12, false});
		drawPointLabel({rect.x, rect.y, rect.w, InGameTouchTheme::ratioLabel * u}, row.label, .78);
		const double top = rect.y + InGameTouchTheme::ratioLabel * u, height = rect.h - InGameTouchTheme::ratioLabel * u;
		roundButton({rect.x + 8 * u, top, rect.w / 2 - 8 * u, height - 4 * u}, Glyph::Minus);
		roundButton({rect.x + rect.w / 2, top, rect.w / 2 - 8 * u, height - 4 * u}, Glyph::Plus);
		return true;
	}
	const bool toggle = row.kind == 1 || row.kind == 2 || row.kind == 11 || row.kind == 12;
	drawCard(inner, {row.selected ? Tone::Selected : Tone::Raised, 12, true,
					 toggle && row.selected ? Glyph::Check : Glyph::None, true},
			 row.label, .9);
	return true;
}
void GameGUITouch::drawBuildingActions()
{
	auto *gfx = globalContainer->gfx;
	const auto content = panelContent();
	const double unit = gfx->logicalUnitsPerPoint();
	const auto rows = buildingActions();
	if (rows.empty())
		drawPointLabel({content.x, content.y, content.w, content.h},
					   GAGCore::Toolkit::getStringTable()->getString("[Read-only building]"), .9);
	for (size_t i = 0; i < rows.size(); ++i)
	{
		const auto rect = buildingActionRect(i);
		if (rect.y < content.y || rect.y + rect.h > content.y + content.h)
			continue;
		const auto &row = rows[i];
		if (!layout().persistentPanel && drawTabletAction(row, rect))
			continue;

		gfx->drawFilledRect(int(rect.x), int(rect.y), int(rect.w), int(rect.h),
							row.kind == 4  ? Color(81, 36, 60, 235)
							: row.selected ? InGameTouchTheme::selected()
										   : InGameTouchTheme::field());
        if((row.kind==3 && gui.highlights.count(GameGUI::HighlightUpgradeButton)) ||
           (row.kind==0 && gui.highlights.count(GameGUI::HighlightRatioBar)) ||
           (row.kind==6 && gui.highlights.count(GameGUI::HighlightUnitsAssignedBar)))
            gfx->drawRect(int(rect.x+2),int(rect.y+2),int(rect.w-4),int(rect.h-4),Color(255,220,80));
        if (row.kind == 7)
		{
			const std::string labels[] = {Toolkit::getStringTable()->getString("[↓ Low]"),
										  Toolkit::getStringTable()->getString("[= Normal]"),
										  Toolkit::getStringTable()->getString("[↑ High]")};
			for (int k = 0; k < 3; ++k)
			{
				const ViewRect button{rect.x + k * rect.w / 3, rect.y, rect.w / 3 - 2 * unit,
									  rect.h};
				gfx->drawFilledRect(int(button.x), int(button.y), int(button.w), int(button.h),
									gui.displayedPriority(*inspectedBuilding()) == k - 1
										? InGameTouchTheme::selected()
										: InGameTouchTheme::field());
				drawPointLabel(button, labels[k], .8);
			}
		}
		else if (row.kind == 0)
		{
			drawPointLabel({rect.x, rect.y, rect.w, InGameTouchTheme::ratioLabel * unit}, row.label,
						   .78);
			const double top = rect.y + InGameTouchTheme::ratioLabel * unit;
			const double height = rect.h - InGameTouchTheme::ratioLabel * unit;
			drawPointLabel({rect.x, top, rect.w / 2, height}, "−");
			drawPointLabel({rect.x + rect.w / 2, top, rect.w / 2, height}, "+");
		}
		else if (row.kind == 6 || row.kind == 8)
		{
			drawPointLabel({rect.x, rect.y, 48 * unit, rect.h}, "−");
			drawPointLabel({rect.x + 48 * unit, rect.y, rect.w - 96 * unit,
							row.kind == 6 ? 26 * unit : rect.h},
						   row.label, row.kind == 6 ? .82 : 1.0);
			drawPointLabel({rect.x + rect.w - 48 * unit, rect.y, 48 * unit, rect.h}, "+");
			if (row.kind == 6)
			{
				const double fraction =
					(allocation ? allocation->requested
								: gui.displayedMaxUnitWorking(*inspectedBuilding())) /
					double(std::max(1,inspectedBuilding()->type->semantics.assignmentLimit));
				const double left = rect.x + 56 * unit, width = rect.w - 112 * unit,
							 y = rect.y + 36 * unit;
				gfx->drawFilledRect(int(left), int(y - 2 * unit), int(width), int(4 * unit),
									Color(29, 20, 43));
				gfx->drawFilledRect(int(left), int(y - 2 * unit), int(width * fraction),
									int(4 * unit), InGameTouchTheme::border());
				gfx->drawFilledRect(int(left + width * fraction - 5 * unit), int(y - 7 * unit),
									int(10 * unit), int(14 * unit), InGameTouchTheme::ink());
			}
		}
		else
			drawPointLabel(
				rect, (row.kind == 1 || row.kind == 2 || row.kind == 11 || row.kind == 12 ? (row.selected ? "[x] " : "[ ] ") : "") +
						  row.label);
	}
	const double extent = buildingActionsHeight(content.w / unit) * unit;
	if (extent > content.h)
		gfx->drawFilledRect(int(content.x + content.w - 3 * unit),
							int(content.y + std::clamp(actionScroll * unit, 0.0, extent - content.h) * content.h / extent),
							std::max(1, int(2 * unit)),
							std::max(1, int(content.h * content.h / extent)), Color(170, 185, 190));
}

bool GameGUITouch::processAllocationPointer(const SDL_Event &event, ViewPoint point)
{
	const TouchPlacementSession::Pointer pointer{event.tfinger.touchID, event.tfinger.fingerID};
	gui.checkSelection();
	// Input issues orders against the live building (see allocationBuilding for drawing).
	const auto* building = allocationBuilding() ? gui.inputBuildingPanel() : nullptr;
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	auto reject = [&]
	{
		allocation.reset();
		if (event.type != SDL_EVENT_FINGER_UP)
		{
			fingers = {pointer};
			ignoreTouchSequence = true;
		}
		return true;
	};
	if (!allocation)
	{
		if (event.type != SDL_EVENT_FINGER_DOWN || !fingers.empty() || placement || activeDialog() ||
			!building)
			return false;
		if (usesDial())
		{
			// Worker and flag-range sliders follow the thumb angle.
			const auto region = dialRegionAt(point);
			if (!region || region->part != DialRegion::Arc ||
				(region->action.kind != 6 && region->action.kind != 8))
				return false;
			if (!buildingControlAllowed(region->action, region->part)) return reject();
			TouchAllocationSession session{pointer, {}, building->state().gid, gui.localTeamNo};
			session.generation = building->state().scriptIdentity;
			session.kind = region->action.kind;
			session.value = region->action.value;
			session.maximum = region->maximum;
			session.ring = region->ring;
			session.polar = true;
			session.sweepFrom = region->sliderFrom;
			session.sweepTo = region->sliderTo;
			session.requested = session.kind == 6 ? gui.displayedMaxUnitWorking(*building)
				: gui.displayedUnitStayRange(*building);
			allocation = session;
		}
	}
	if (!allocation)
	{
		const auto row = actionAt(point);
		auto content = panelContent();
		const auto rows = buildingActions();
		for (size_t i = 0; i < rows.size(); ++i)
			if (buildingActionRect(i).contains(point))
				content = buildingActionRect(i);
		if (!row || row->kind != 6 || point.x < content.x + 48 * unit ||
			point.x >= content.x + content.w - 48 * unit)
			return false;
		if (!buildingControlAllowed(*row)) return reject();
		allocation = TouchAllocationSession{
			pointer,
			{content.x + 56 * unit, point.y - 24 * unit, content.w - 112 * unit, 48 * unit},
			building->state().gid,
			gui.localTeamNo,
			gui.displayedMaxUnitWorking(*building)};
		allocation->generation=building->state().scriptIdentity;
	}
	if (pointer != allocation->pointer)
	{
		if (event.type == SDL_EVENT_FINGER_DOWN)
		{
			fingers = {allocation->pointer, pointer};
			allocation.reset();
			ignoreTouchSequence = true;
		}
		return true;
	}
	if (!building || building->state().gid != allocation->building || building->state().scriptIdentity != allocation->generation || gui.localTeamNo != allocation->team ||
		activeDialog())
	{
		allocation.reset();
		return true;
	}
	const BuildingAction offered{"", allocation->kind, allocation->value};
	if (!buildingControlAllowed(offered, allocation->polar ? std::optional(DialRegion::Arc) : std::nullopt)) return reject();
	if (allocation->polar)
	{
		const auto g = dialLayout(layout()).geometry;
		const auto polar = TouchDial::polar(g, point);
		allocation->position = point;
		if (polar)
			allocation->requested =
				TouchDial::value(polar->angle, allocation->sweepFrom, allocation->sweepTo, allocation->maximum);
		if (event.type == SDL_EVENT_FINGER_UP)
		{
			// Commit once, if the thumb is still near its ring; a release
			// elsewhere abandons the preview.
			const auto released = dialRegionAt(point);
			if (polar && released && released->ring == allocation->ring)
			{
				if (allocation->kind == 6)
					gui.requestWorkerAllocation(*building, allocation->requested);
				else if (allocation->kind == 8)
					gui.requestFlagRange(*building, allocation->requested);
			}
			allocation.reset();
		}
		return true;
	}
	allocation->requested = int(std::lround(
		std::clamp((point.x - allocation->track.x) / std::max(1.0, allocation->track.w), 0.0, 1.0) *
		building->type->semantics.assignmentLimit));
	if (event.type == SDL_EVENT_FINGER_UP)
	{
		const auto row = actionAt(point);
		if (row && row->kind == 6)
			gui.requestWorkerAllocation(*building, allocation->requested);
		allocation.reset();
	}
	return true;
}
std::optional<GameGUITouch::BuildingAction> GameGUITouch::actionAt(ViewPoint point) const
{
	if (usesDial())
	{
		if (inspecting())
			if (const auto region = dialRegionAt(point))
				return region->action;
		return std::nullopt;
	}
	const auto content = panelContent();
	const auto rows = buildingActions();
	if (!content.contains(point))
		return std::nullopt;
	for (size_t i = 0; i < rows.size(); ++i)
	{
		const auto rect = buildingActionRect(i);
		if (rect.y >= content.y && rect.y + rect.h <= content.y + content.h && rect.contains(point))
			return rows[i];
	}
	return std::nullopt;
}
void GameGUITouch::tapBuildingAction(ViewPoint point)
{
	// Input issues orders against the live building (see inspectedBuilding for drawing).
	const auto* b = inspecting() ? gui.inputBuildingPanel() : nullptr;
	if (!b || b->owner().number != gui.localTeamNo || globalContainer->isViewingGame())
		return;
	if (usesDial())
	{
		const auto region = dialRegionAt(point);
		if (region && !buildingControlAllowed(region->action, region->part)) return;
		if (!region || region->action.kind != heldActionKind || region->action.value != heldActionValue ||
			heldActionConfirmation != confirmDestroy ||
			(region->action.kind == 3 && (region->action.label != heldActionLabel ||
										  constructionActionLabel(b->state().constructionResultState, b->state().buildingState, b->type, b->state().hp, b->hardSpaceForRepair, b->hardSpaceForUpgrade, b->state().maxHp) != heldActionLabel)))
			return;
		tapDial(*b, *region, point);
		return;
	}
	const auto picked = actionAt(point);
	if (picked && !buildingControlAllowed(*picked)) return;
	if (!picked || picked->kind != heldActionKind || picked->value != heldActionValue ||
		heldActionConfirmation != confirmDestroy)
		return;
	// The panel shows the last drawn state; commit only if the live building still offers it.
	if (picked->kind == 3 && (picked->label != heldActionLabel ||
							  constructionActionLabel(b->state().constructionResultState, b->state().buildingState, b->type, b->state().hp, b->hardSpaceForRepair, b->hardSpaceForUpgrade, b->state().maxHp) != heldActionLabel))
		return;
	const auto row = *picked;
	auto content = panelContent();
	const auto rows = buildingActions();
	for (size_t i = 0; i < rows.size(); ++i)
		if (buildingActionRect(i).contains(point))
			content = buildingActionRect(i);
	const double unit = globalContainer->gfx->logicalUnitsPerPoint();
	if (row.kind == 7)
	{
		gui.requestBuildingPriority(
			*b, std::clamp(int((point.x - content.x) / (content.w / 3)) - 1, -1, 1));
		return;
	}
	if (row.kind == 6 || row.kind == 8)
	{
		const int delta = point.x < content.x + 48 * unit                ? -1
						  : point.x >= content.x + content.w - 48 * unit ? 1
																		 : 0;
		if (row.kind == 6)
		{
			const int next = delta ? gui.displayedMaxUnitWorking(*b) + delta
								   : int(std::lround(std::clamp((point.x - content.x - 48 * unit) /
																	(content.w - 96 * unit),
																0.0, 1.0) *
													 b->type->semantics.assignmentLimit));
			gui.requestWorkerAllocation(*b, next);
		}
		else
			gui.requestFlagRange(*b, gui.displayedUnitStayRange(*b) + delta);
		return;
	}
	if (row.kind == 0)
	{
		if (point.y < content.y + InGameTouchTheme::ratioLabel * unit)
			return;
		const int delta = point.x < content.x + content.w / 2 ? -1 : 1;
		setRatio(*b, row.value, gui.displayedRatio(*b)[row.value] + delta);
	}
	else
		applyDiscreteAction(*b, row);
}
void GameGUITouch::setRatio(const SceneBuildingPanel &building, int type, int value)
{
	auto values = gui.displayedRatio(building);
	const int next = std::clamp(value, 0, int(MAX_RATIO_RANGE));
	if (next == values[type])
		return;
	values[type] = next;
	commitRatios(building, values);
}
// Both inspector presentations share the pending UI value and send exactly one
// existing simulation order. Drawing and drag previews never mutate the building.
void GameGUITouch::commitRatios(const SceneBuildingPanel &building, const std::array<int, 3> &values)
{
	if (values == gui.displayedRatio(building))
		return;
	gui.pendingFor(building.state().gid).pendingRatio = values;
	auto wire = values;
	gui.enqueueOrder(std::make_shared<OrderModifySwarm>(building.state().gid, wire.data()));
}

// Clearing resources, flag requirements, construction and destruction: the
// same orders from the row list and the dial.
void GameGUITouch::applyDiscreteAction(const SceneBuildingPanel &building, const BuildingAction &row)
{
	auto *b = &building;
	if (row.kind == 1)
	{
		std::array<bool, MaterialCount> values;
		bool wire[MaterialCount];
		for (int k = 0; k < MaterialCount; ++k)
			values[k] = wire[k] = gui.displayedClearingResource(*b, k) ^ (k == row.value);
		gui.pendingFor(b->state().gid).pendingClearingResources = values;
		gui.enqueueOrder(std::make_shared<OrderModifyClearingFlag>(b->state().gid, wire));
	}
	else if (row.kind == 2)
	{
		if (gui.displayedMinLevelToFlag(*b) == row.value)
			return;
		gui.pendingFor(b->state().gid).pendingMinLevelToFlag = row.value;
		gui.enqueueOrder(std::make_shared<OrderModifyMinLevelToFlag>(b->state().gid, row.value));
	}
	else if (row.kind == 12)
	{
		if (gui.displayedMinWorkerLevelToFlag(*b)==row.value) return;
		gui.pendingFor(b->state().gid).pendingMinWorkerLevelToFlag=row.value;
		gui.enqueueOrder(std::make_shared<OrderModifyMinLevelToFlag>(b->state().gid,row.value,2));
	}
	else if (row.kind == 11)
	{
		if (gui.displayedExplorersRequireBombing(*b)==bool(row.value)) return;
		gui.pendingFor(b->state().gid).pendingExplorersRequireBombing=bool(row.value);
		gui.enqueueOrder(std::make_shared<OrderModifyMinLevelToFlag>(b->state().gid,row.value,1));
	}
	else if (row.kind == 5)
		confirmDestroy = false;
	else
	{
		if (row.kind == 4 && b->state().buildingState == Building::ALIVE && !confirmDestroy)
		{
			confirmDestroy = true;
			actionScroll = 0;
			return;
		}
		if (row.kind == 3)
			gui.requestBuildingConstruction(*b);
		else
			gui.requestBuildingDestruction(*b);
		confirmDestroy = false;
	}
}

bool GameGUITouch::performBuildingAction(const BuildingAction &row, const GAGGUI::ui::SemanticAction &action)
{
	using namespace GAGGUI::ui;
	gui.checkSelection();
	const auto *shown = inspectedBuilding();
	const auto *live = shown ? gui.inputBuildingPanel() : nullptr;
	if (!shown || !live || globalContainer->isViewingGame() || live->owner().number != gui.localTeamNo ||
		live->state().gid != shown->state().gid || live->state().scriptIdentity != shown->state().scriptIdentity)
		return false;
	// Validate the offered operation against current input state as the ordinary
	// release path does. In particular, repair/upgrade labels can become obsolete
	// while a prior action waits at the additional-input boundary.
	if (row.kind == 3 && constructionActionLabel(live->state().constructionResultState,
		live->state().buildingState, live->type, live->state().hp, live->hardSpaceForRepair,
		live->hardSpaceForUpgrade, live->state().maxHp) != row.label) return false;
	if (row.kind == 0 || row.kind == 6 || row.kind == 7 || row.kind == 8)
	{
		if (row.kind == 0 && action.kind == ActionKind::Activate)
		{
			cycleRatio(*live, row.value);
			return true;
		}
		const auto *value = std::get_if<int>(&action.value);
		if (!value || action.kind != (row.kind == 7 ? ActionKind::Select : ActionKind::SetValue)) return false;
		const int maximum = row.kind == 0 ? int(MAX_RATIO_RANGE) : row.kind == 6 ? live->type->semantics.assignmentLimit :
			row.kind == 7 ? 1 : live->type->maxUnitStayRange;
		if (*value < (row.kind == 7 ? -1 : 0) || *value > maximum) return false;
		if (row.kind == 0) setRatio(*live, row.value, *value);
		else if (row.kind == 6) gui.requestWorkerAllocation(*live, *value);
		else if (row.kind == 7) gui.requestBuildingPriority(*live, *value);
		else gui.requestFlagRange(*live, *value);
		return true;
	}
	if (action.kind != ActionKind::Activate) return false;
	applyDiscreteAction(*live, row);
	return true;
}

void GameGUITouch::cycleRatio(const SceneBuildingPanel &building, int type)
{
	const int current = gui.displayedRatio(building)[type];
	const std::array<int, 5> presets{0, 1, 2, 3, 5};
	const auto next = std::upper_bound(presets.begin(), presets.end(), current);
	setRatio(building, type, next == presets.end() ? 0 : *next);
}
