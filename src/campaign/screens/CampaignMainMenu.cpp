// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2006-2026 Bradley Arsenault
#include "CampaignMainMenu.h"
#include "CampaignSelectorScreen.h"
#include "CampaignMenuScreen.h"

using namespace Glob2UI;

CampaignMainMenu::CampaignMainMenu(GAGGUI::ScreenStack &screens) : screens(screens) {}

bool CampaignMainMenu::hasCampaigns()
{
	return !CampaignSelectorScreen::available(false).empty() || !CampaignSelectorScreen::available(true).empty();
}

Element CampaignMainMenu::build(const Presentation &p)
{
	// Offer only lists that hold something: an empty one reads as a broken feature.
	const bool installed = !CampaignSelectorScreen::available(false).empty();
	const bool started = !CampaignSelectorScreen::available(true).empty();
	std::vector<MenuAction> choices;
	if (installed)
		choices.push_back({"new", tr("[start new campaign]"), [this] { runCampaignSelection(true); }, true,
						   started ? SDLK_UNKNOWN : SDLK_RETURN, true, {}, {}, "campaign"});
	if (started)
		choices.push_back({"load", tr("[load campaign]"), [this] { runCampaignSelection(false); }, !installed, SDLK_RETURN, true, {}, {}, "campaign load"});
	choices.push_back({"back", tr("[goto main menu]"), [this] { endExecute(CANCELLED); }, false, SDLK_ESCAPE, true, {}, {}, "back"});
	return menu("", std::move(choices), p);
}

void CampaignMainMenu::runCampaignSelection(bool newCampaign)
{
	screens.push(std::make_unique<CampaignSelectorScreen>(!newCampaign),
				 [this, newCampaign](GAGGUI::Screen &selected, int result)
				 {
					 if (result != CampaignSelectorScreen::OK)
						 return;
					 auto menu = std::make_unique<CampaignMenuScreen>(
						 static_cast<CampaignSelectorScreen &>(selected).getCampaignName(), screens);
					 if (newCampaign)
						 menu->setNewCampaign();
					 // Starting a campaign saves it, so Load campaign may now apply.
					 screens.push(std::move(menu), [this](GAGGUI::Screen &, int) { invalidate(); });
				 });
}
