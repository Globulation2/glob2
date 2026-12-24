// SPDX-License-Identifier: GPL-3.0-or-later
#include "FrontendTheme.h"
#include <StartupPhase.h>
#include "ui/FrontendUI.h"
#include "ui/ThemeCatalog.h"
#include "MenuColony.h"
#include "GlobalContainer.h"
#include <Toolkit.h>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace GAGCore;
using namespace GAGGUI;
FrontendTheme *FrontendTheme::current = nullptr;
bool FrontendTheme::allowed = true;
namespace
{
const char *fontNames[] = {"menu", "standard", "little"};
// Live scopes in creation order.
std::vector<const FrontendScope *> liveScopes;
} // namespace

FrontendTheme::FrontendTheme() : original(Style::style)
{
	current = this;
	GAGCore::StartupPhase::mark("frontend-theme");
	colony = std::make_unique<MenuColony>();
	// Startup has loaded game sprites. Prepare the live backdrop before the
	// first menu paint on every host, while the loading screen is still visible.
	if (Glob2UI::frontendTheme().backdrop.kind == GAGGUI::ui::Backdrop::Kind::Colony)
		ensureColony();
	syncPalette();
	for (int i = 0; i < 3; ++i)
		originalFonts[i] = Toolkit::getFont(fontNames[i])->getStyle();
}
void FrontendTheme::ensureColony()
{
	// One attempt per release: a snapshot that fails to load is not retried every frame.
	if (!attempted && globalContainer->ensureGameGraphics())
	{
		attempted = true;
		colony->load();
	}
}
void FrontendTheme::releaseColony()
{
	// Only a loaded colony is reloaded later; an unavailable one stays unavailable.
	if (!colony->ready())
		return;
	colony->unload();
	attempted = false;
}
bool FrontendTheme::colonyLive() const
{
	return Glob2UI::frontendTheme().backdrop.kind == GAGGUI::ui::Backdrop::Kind::Colony &&
		colony->ready();
}
void FrontendTheme::syncPalette()
{
	const auto &palette = Glob2UI::frontendTheme().palette;
	textColor = palette.ink;
	highlightColor = palette.hover;
	frameColor = palette.line;
	backColor = palette.panel;
	generation = Glob2UI::themeGeneration();
}
DrawableSurface *FrontendTheme::backdropImage()
{
	// Explicit image backdrops only; the colony always uses its live scene.
	const auto &backdrop = Glob2UI::frontendTheme().backdrop;
	const std::string path = backdrop.image;
	if (path != fallbackPath)
	{
		fallbackPath = path;
		fittedFallback.reset();
		fallback = std::make_unique<DrawableSurface>(1, 1);
		if (!fallback->loadImage(path))
			fallback.reset();
	}
	return fallback.get();
}
FrontendTheme::~FrontendTheme()
{
	current = nullptr;
}

FrontendScope::FrontendScope(bool enabled, Colony colony) : enabled(enabled)
{
	liveScopes.push_back(this);
	apply();
	if (!enabled && FrontendTheme::current)
	{
		if (colony == Colony::Release)
			FrontendTheme::current->releaseColony();
		else
			FrontendTheme::current->colony->pause();
	}
}
FrontendScope::~FrontendScope()
{
	liveScopes.erase(std::find(liveScopes.begin(), liveScopes.end(), this));
	apply();
	if (FrontendTheme::current)
		FrontendTheme::current->colony->pause();
}
void FrontendScope::refresh()
{
	apply();
}
void FrontendScope::apply()
{
	// With no live scope, restore the presentation the theme was created over, so
	// teardown never finds Style::style pointing at a destroyed theme.
	const bool anyScope = !liveScopes.empty();
	FrontendTheme::allowed = !anyScope || liveScopes.back()->enabled;
	if (!FrontendTheme::current)
		return;
	auto &theme = *FrontendTheme::current;
	if (theme.generation != Glob2UI::themeGeneration())
		theme.syncPalette();
	const bool themed = anyScope && liveScopes.back()->enabled;
	Style::style = themed ? &theme : theme.original;
	for (int i = 0; i < 3; ++i)
		Toolkit::getFont(fontNames[i])
			->setStyle(themed ? Font::Style(Font::STYLE_NORMAL, theme.textColor)
							  : theme.originalFonts[i]);
}

void FrontendTheme::rounded(DrawableSurface *s, int x, int y, int w, int h, int r, Color c)
{
	if (w <= 0 || h <= 0)
		return;
	r = std::min({r, w / 2, h / 2});
	s->drawFilledRect(x, y + r, w, h - 2 * r, c);
	for (int row = 0; row < r; ++row)
	{
		const float dy = r - row - 0.5f;
		const int inset = r - int(std::sqrt(r * r - dy * dy));
		s->drawFilledRect(x + inset, y + row, w - 2 * inset, 1, c);
		s->drawFilledRect(x + inset, y + h - row - 1, w - 2 * inset, 1, c);
	}
}
void FrontendTheme::onFrame()
{
	if (generation != Glob2UI::themeGeneration())
	{
		// A new menu theme: legacy colours and the font ink follow it.
		syncPalette();
		FrontendScope::refresh();
	}
	if (Glob2UI::frontendTheme().backdrop.kind != GAGGUI::ui::Backdrop::Kind::Colony)
	{
		colony->pause();
		return;
	}
	// Also covers switching to a colony theme after startup, and returning from gameplay.
	ensureColony();
	// An unfocused visible menu still animates (including the gallery host).
	SDL_Window *window = SDL_GetWindowFromID(globalContainer->gfx->windowID());
	const bool visible = window && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
	colony->update(SDL_GetTicks(), visible);
}
void FrontendTheme::terrain(DrawableSurface *s)
{
	// The original menus' grass: the same pseudo-random tiles every frame.
	auto *sprite = globalContainer->terrain;
	if (!sprite)
		return;
	unsigned seed = 1;
	for (int y = 0; y < s->getH(); y += 32)
		for (int x = 0; x < s->getW(); x += 32)
		{
			seed = seed * 69069;
			s->drawSprite(x, y, sprite, (seed >> 16) & 0xF);
		}
	// The OpenGL renderer batches the tiles until the batch is finished.
	if (auto *context = dynamic_cast<GraphicContext *>(s))
		context->finishDrawingSprite(sprite, 255);
}
void FrontendTheme::background(DrawableSurface *s, bool panel, const SDL_Rect *content)
{
	const int w = s->getW(), h = s->getH();
	const auto &theme = Glob2UI::frontendTheme();
	const auto &palette = theme.palette;
	using Kind = GAGGUI::ui::Backdrop::Kind;
	s->drawFilledRect(0, 0, w, h, palette.backdrop);
	bool artwork = false;
	if (theme.backdrop.kind == Kind::Terrain)
	{
		terrain(s);
		artwork = bool(globalContainer->terrain);
	}
	else if (theme.backdrop.kind == Kind::Colony)
	{
		// The results screen paints here while gameplay's scope is still open.
		ensureColony();
		if (colony->ready())
		{
			colony->draw(w, h);
			artwork = true;
		}
	}
	else if (theme.backdrop.kind == Kind::Image && backdropImage())
	{
		// Cache the cropped image at the logical viewport size.
		if (!fittedFallback || fittedFallback->getW() != w || fittedFallback->getH() != h)
		{
			const double scale =
				std::max(double(w) / fallback->getW(), double(h) / fallback->getH());
			SDL_Rect dest{0, 0, int(std::ceil(fallback->getW() * scale)),
						  int(std::ceil(fallback->getH() * scale))};
			dest.x = (w - dest.w) / 2;
			dest.y = (h - dest.h) / 2;
			auto *fitted = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
			if (fitted && SDL_BlitSurfaceScaled(fallback->getSDLSurface(), nullptr, fitted, &dest, SDL_SCALEMODE_NEAREST))
				fittedFallback = std::make_unique<DrawableSurface>(fitted);
			SDL_DestroySurface(fitted);
		}
		if (fittedFallback)
		{
			s->drawSurface(0, 0, fittedFallback.get());
			artwork = true;
		}
	}
	if (artwork && theme.backdrop.veil.a)
		s->drawFilledRect(0, 0, w, h, theme.backdrop.veil);
	if (panel)
	{
		const SDL_Rect area = content ? *content : SDL_Rect{(w - 640) / 2, (h - 480) / 2, 640, 480};
		const int x = std::max(0, area.x - 12), y = std::max(0, area.y - 12);
		const int pw = std::min(w, area.x + area.w + 12) - x,
				  ph = std::min(h, area.y + area.h + 12) - y;
		rounded(s, x + 2, y + 3, pw, ph, 10, palette.shadow);
		rounded(s, x, y, pw, ph, 10, palette.panel.applyAlpha(palette.panel.a * 248 / 255));
	}
}
void FrontendTheme::drawTextButtonBackground(DrawableSurface *s, int x, int y, int w, int h,
											 unsigned hi)
{
	const auto &palette = Glob2UI::frontendTheme().palette;
	rounded(s, x, y, w, h, 4, palette.field);
	if (hi)
		rounded(s, x, y, w, h, 4, palette.hover.applyAlpha(hi / 2));
}
void FrontendTheme::drawFrame(DrawableSurface *s, int x, int y, int w, int h, unsigned hi)
{
	// Frames are also drawn AFTER list contents; never erase their interior.
	s->drawRect(x, y, w, h, hi ? highlightColor : frameColor);
}
