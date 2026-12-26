// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière
#include "ui/Help.h"
#include "ui/LibraryText.h"
#include "MainMenuScreen.h"
#include "CampaignMainMenu.h"
#include "GlobalContainer.h"
#include "PortalPolicy.h"
#include "ProblemReport.h"
#include "CrashCapture.h"
#include "ui/ThemeCatalog.h"
#include <algorithm>
#include <cmath>
#include <ApplicationHost.h>
#include <BuildFeatures.h>

#ifdef HAVE_CONFIG_H
#include <glob2/BuildConfig.h>
#endif
#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "Globulation 2"
#endif

using namespace Glob2UI;

MainMenuScreen::MainMenuScreen() : campaigns(CampaignMainMenu::hasCampaigns()) {}
MainMenuScreen::~MainMenuScreen() = default;

bool MainMenuScreen::offersQuit()
{
	return !PortalPolicy::current().portal;
}

// Fit the wordmark once per width and theme with the software blitter; the
// text heading remains the fallback when the asset is missing.
void MainMenuScreen::loadWordmark(int logoWidth)
{
	if (wordmark && wordmarkWidth == logoWidth && wordmarkTheme == themeGeneration())
		return;
	wordmark.reset();
	wordmarkWidth = logoWidth;
	wordmarkTheme = themeGeneration();
	const auto &own = theme().backdrop.wordmark;
	GAGCore::DrawableSurface source(1, 1);
	if (!source.loadImage(own.empty() ? "data/gfx/menu-wordmark.webp" : own))
		return;
	// A theme's own wordmark is shown whole and as drawn.
	SDL_Rect crop = own.empty() ? SDL_Rect{76, 232, 1956, 284} : SDL_Rect{0, 0, source.getW(), source.getH()};
	const int logoHeight = std::max(1, logoWidth * crop.h / crop.w);
	auto *fitted = SDL_CreateSurface(logoWidth, logoHeight, SDL_PIXELFORMAT_RGBA32);
	if (!fitted)
		return;
	if (!SDL_BlitSurfaceScaled(source.getSDLSurface(), &crop, fitted, nullptr, own.empty() ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR))
	{
		SDL_DestroySurface(fitted);
		return;
	}
	if (own.empty())
	{
		// The source asset has a pale matte. Recover coverage for its two
		// flat inks before compositing, including the letter openings, and
		// paint them in the theme's ink and accent.
		const auto &palette = theme().palette;
		for (int row = 0; row < logoHeight; ++row)
		{
			auto *pixels = reinterpret_cast<Uint32 *>(static_cast<Uint8 *>(fitted->pixels) + row * fitted->pitch);
			for (int col = 0; col < logoWidth; ++col)
			{
				Uint8 red, green, blue, alpha;
				SDL_GetRGBA(pixels[col], SDL_GetPixelFormatDetails(fitted->format), SDL_GetSurfacePalette(fitted), &red, &green, &blue, &alpha);
				const bool goldInk = red > green;
				double coverage = goldInk ? (int(green) - int(blue) - 20) / 65.0 : (232 - int(red)) / 200.0;
				coverage = coverage < 0.03 ? 0.0 : std::min(1.0, coverage);
				const auto &ink = goldInk ? palette.accent : palette.ink;
				pixels[col] = SDL_MapSurfaceRGBA(fitted, ink.r, ink.g, ink.b, static_cast<Uint8>(std::lround(255 * coverage)));
			}
		}
	}
	SDL_SetSurfaceBlendMode(fitted, SDL_BLENDMODE_BLEND);
	wordmark = std::make_unique<GAGCore::DrawableSurface>(fitted);
	SDL_DestroySurface(fitted);
}

Element MainMenuScreen::build(const Presentation &p)
{
	if (community.visible)
		return community.build(p, [this] { invalidate(); });
	auto link = [](ButtonOptions options, const char *topic)
	{
		setHelp(options, topic);
		return options;
	};
	auto choose = [this](int code) { return [this, code] { endExecute(code); }; };
	auto action = [&](const char *key, int code, ButtonOptions options)
	{
		options.tooltip = tr(key);
		// Every destination carries its icon on every host.
		switch (code)
		{
		case CUSTOM:
			setHelp(options, "custom");
			options.icon = uiIcon(UIIcon::CustomGame);
			break;
		case CAMPAIGN:
			setHelp(options, "campaign");
			options.icon = uiIcon(UIIcon::Campaign);
			break;
		case LOAD_GAME:
			setHelp(options, "load");
			options.icon = uiIcon(UIIcon::LoadGame);
			break;
        case TUTORIAL:
			setHelp(options, "tutorial");
			options.icon = uiIcon(UIIcon::Tutorial);
			break;
		case PLAY_ONLINE:
			setHelp(options, "online");
			options.icon = uiIcon(UIIcon::Online);
			break;
		case MULTIPLAYERS_LAN:
			setHelp(options, "lan");
			options.icon = uiIcon(UIIcon::LAN);
			break;
		case GAME_SETUP:
			setHelp(options, "settings");
			options.icon = uiIcon(UIIcon::Settings);
			break;
		case EDITOR:
			setHelp(options, "editor");
			options.icon = uiIcon(UIIcon::Editor);
			break;
		case CREDITS:
			setHelp(options, "credits");
			options.icon = uiIcon(UIIcon::Credits);
			break;
		case QUIT:
			setHelp(options, "quit");
			options.icon = uiIcon(UIIcon::Quit);
			break;
		case REPORT_PROBLEM:
			setHelp(options, "report");
			options.icon = uiIcon(UIIcon::Warning);
			break;
		default:
			break;
		}
		return button("menu/" + std::to_string(code), tr(key), choose(code), options);
	};
	CardOptions cardOptions;
	cardOptions.color = theme().palette.panel.applyAlpha(theme().palette.panel.a * 248 / 255);
	cardOptions.radius = p.pt(10);
	if (p.touch)
	{
		// Phones: launch choices prominent, utilities one level away behind More,
		// settings beside the wordmark.
		const int w = std::min(p.pt(440), p.safe.w - p.pt(24));
		const int panelHeight = std::min(p.safe.h - p.pt(24), p.pt(more ? 596 : 420));
		loadWordmark(std::max(64, w - p.pt(140)));
		ButtonOptions settings;
		setHelp(settings, "settings");
		auto header =
			row({expanded(wordmark ? image(wordmark.get(), {true}) : title("Globulation 2")),
				 compactButton("menu/settings", tr("[settings]"), UIIcon::Settings,
							   choose(GAME_SETUP), p, settings)},
				{p.pt(8), CrossAlign::Center});
		ButtonOptions rowStyle;
		rowStyle.alignLeft = true;
		rowStyle.minHeight = 56;
		ButtonOptions primaryStyle = rowStyle;
		primaryStyle.primary = true;
		ButtonOptions small;
		small.minHeight = 48;
		ButtonOptions moreStyle = small;
		moreStyle.icon = uiIcon(UIIcon::More);
		setHelp(moreStyle, "more");
		std::vector<Element> content;
		if (!more)
		{
			content.push_back(action("[custom game]", CUSTOM, primaryStyle));
#if !defined(GLOB2_CHINA_RELEASE) && !defined(GLOB2_AMAZON_RELEASE)
			// Play online sits on the main card, under Custom game; LAN stays under More.
			if (BuildFeatures::Online && PortalPolicy::onlineSignIn())
				content.push_back(action("[play online]", PLAY_ONLINE, rowStyle));
#endif
			const bool landscape = p.landscape() && p.safe.h < p.pt(480);
			if (landscape)
			{
				// Keep every top-level destination visible on short phones.
				WrapOptions grid;
				grid.maxColumns = 2;
				grid.minChildWidth = 1;
				std::vector<Element> choices;
				if (campaigns)
					choices.push_back(action("[campaign]", CAMPAIGN, small));
				choices.push_back(action("[load game]", LOAD_GAME, small));
				choices.push_back(action("[tutorial]", TUTORIAL, small));
				choices.push_back(button("menu/more", tr("[More]"), [this] { showMore(true); }, moreStyle));
				content.push_back(wrap(std::move(choices), grid));
			}
			else
			{
				content.push_back(spacer(p.pt(4)));
				if (campaigns)
					content.push_back(action("[campaign]", CAMPAIGN, rowStyle));
				content.push_back(action("[load game]", LOAD_GAME, rowStyle));
				content.push_back(action("[tutorial]", TUTORIAL, rowStyle));
				content.push_back(spacer(p.pt(4)));
				content.push_back(
					button("menu/more", tr("[More]"), [this] { showMore(true); }, moreStyle));
			}
		}
		else
		{
			ButtonOptions back = small;
			setHelp(back, "back");
			back.shortcut = SDLK_ESCAPE;
			back.icon = uiIcon(UIIcon::Back);
			content.push_back(button("menu/back", tr("[Back]"), [this] { showMore(false); }, back));
#ifndef __EMSCRIPTEN__
			if (BuildFeatures::LAN)
				content.push_back(action("[lan]", MULTIPLAYERS_LAN, rowStyle));
#endif
			if (BuildFeatures::Editor)
				content.push_back(action("[editor]", EDITOR, rowStyle));
			content.push_back(action("[Report a problem]", REPORT_PROBLEM, rowStyle));
			content.push_back(action("[credits]", CREDITS, rowStyle));
			if (PortalPolicy::externalLinks())
				content.push_back(button("menu/discord", tr("[Discord community]"), [this] { openCommunity(); }, link(rowStyle, "community")));
#if defined(GLOB2_MOBILE) && defined(__ANDROID__)
			if (PortalPolicy::externalLinks())
				content.push_back(button("menu/privacy", Glob2UI::libraryText("Privacy policy"), [] {
#if defined(GLOB2_AMAZON_RELEASE)
					GAGCore::ApplicationHost::openUrl("https://glob2.online/privacy/#fire-tablet-edition");
#else
					GAGCore::ApplicationHost::openUrl("https://glob2.online/privacy/");
#endif
				}, link(rowStyle, "privacy")));
#endif
#if !defined(__EMSCRIPTEN__) && !defined(GLOB2_MOBILE)
			if (offersQuit())
				content.push_back(action("[quit]", QUIT, rowStyle));
#endif
		}
		cardOptions.padding = p.pt(12);
		auto body = scroll("menu/scroll", column(std::move(content), {p.pt(8)}));
		return center(sized({w, panelHeight}, card(column({header, expanded(body)}, {p.pt(12)}), cardOptions)));
	}
	// Desktop: the tall panel at the left over the live colony. Short windows
	// keep every action in view with the smaller sizes the menu always used.
	const bool compact = p.safe.h < p.pt(640);
	const int panelW = p.pt(compact ? 312 : 368);
	const int panelH = std::min(p.safe.h - p.pt(compact ? 16 : 40), p.pt(620));
	loadWordmark(std::max(64, panelW - 2 * p.pt(24)));
	ButtonOptions launch;
	launch.role = compact ? FontRole::Body : FontRole::Heading;
	launch.minHeight = compact ? 30 : 42;
	ButtonOptions primary = launch;
	primary.primary = true;
	primary.minHeight = compact ? 38 : 48;
	primary.shortcut = SDLK_RETURN;
	ButtonOptions utility;
	utility.role = FontRole::Body;
	utility.minHeight = compact ? 28 : 32;
	std::vector<Element> content;
	content.push_back(canvas("", {p.pt(36), p.pt(4)},
							 [](Canvas &c, Rect r, const Frame &frame) { c.fillRounded(r, r.h / 2, frame.layout.theme.palette.accent); }));
	content.push_back(spacer(p.pt(4)));
	if (wordmark)
		content.push_back(image(wordmark.get(), {true}));
	else
		content.push_back(title("Globulation 2"));
	content.push_back(spacer(p.pt(compact ? 8 : 16)));
	content.push_back(action("[custom game]", CUSTOM, primary));
	// Play online is a way to play like the others, under Custom game as on
	// phones, not a small extra below them.
#if !defined(GLOB2_CHINA_RELEASE) && !defined(GLOB2_AMAZON_RELEASE)
	if (BuildFeatures::Online && PortalPolicy::onlineSignIn())
		content.push_back(action("[play online]", PLAY_ONLINE, launch));
#endif
	if (campaigns)
		content.push_back(action("[campaign]", CAMPAIGN, launch));
	content.push_back(action("[load game]", LOAD_GAME, launch));
	content.push_back(action("[tutorial]", TUTORIAL, launch));
	content.push_back(spacer(p.pt(compact ? 6 : 12)));
#ifndef __EMSCRIPTEN__
	if (BuildFeatures::LAN)
	{
		content.push_back(action("[lan]", MULTIPLAYERS_LAN, utility));
		content.push_back(spacer(p.pt(compact ? 6 : 12)));
	}
#else
	content.push_back(spacer(p.pt(compact ? 6 : 12)));
#endif
	std::vector<Element> utilities{action("[settings]", GAME_SETUP, utility)};
	if (BuildFeatures::Editor)
		utilities.push_back(action("[editor]", EDITOR, utility));
	utilities.push_back(action("[Report a problem]", REPORT_PROBLEM, utility));
	utilities.push_back(action("[credits]", CREDITS, utility));
	const bool quit = offersQuit();
	if (quit)
		utilities.push_back(action("[quit]", QUIT, utility));
#if defined(GLOB2_MOBILE) && defined(__ANDROID__)
	if (PortalPolicy::externalLinks())
		utilities.push_back(button("menu/privacy", Glob2UI::libraryText("Privacy policy"), [] {
#if defined(GLOB2_AMAZON_RELEASE)
			GAGCore::ApplicationHost::openUrl("https://glob2.online/privacy/#fire-tablet-edition");
#else
			GAGCore::ApplicationHost::openUrl("https://glob2.online/privacy/");
#endif
		}, link(utility, "privacy")));
#endif
	if (PortalPolicy::externalLinks())
		utilities.insert(quit ? utilities.end() - 1 : utilities.end(), button("menu/discord", tr("[Discord community]"), [this] { openCommunity(); }, link(utility, "community")));
	WrapOptions grid;
	grid.maxColumns = 2;
	grid.minChildWidth = 1;
	content.push_back(wrap(std::move(utilities), grid));
	cardOptions.padding = p.pt(compact ? 16 : 24);
	auto panel = sized({panelW, panelH},
					   card(column({expanded(scroll("menu/scroll", column(std::move(content), {p.pt(compact ? 4 : 6)}))), caption(PACKAGE_VERSION)}, {p.pt(6)}),
							cardOptions));
	const int margin = std::clamp(p.safe.w / 20, p.pt(20), p.pt(72));
	return padding({margin, 0, 0, 0}, align(Alignment::Left, panel));
}

void MainMenuScreen::onTimer(Uint32 tick)
{
	ProblemReport::pumpOutbox(tick);
	CrashCapture::pumpSessions(tick);
}

void MainMenuScreen::showMore(bool value)
{
	more = value;
	invalidate();
}
