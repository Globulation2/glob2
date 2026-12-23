// SPDX-License-Identifier: GPL-3.0-or-later
#include "HeadlessGlobals.h"
#include "Settings.h"
#include "InGameTouchTheme.h"
#include "ui/FrontendUI.h"
#include "ui/ThemeCatalog.h"
#include "ui/ThemePainters.h"
#include <GraphicContext.h>
#include <ui/Canvas.h>
#include <FileManager.h>
#include <Toolkit.h>
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

using GAGGUI::ui::Theme;
using Glob2UI::ThemeCatalog;

namespace
{
bool same(const GAGCore::Color &a, const GAGCore::Color &b)
{
	return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// Every token of two themes, so a shipped file cannot drift from the compiled fallback.
void checkSameTokens(const Theme &file, const Theme &builtin)
{
#define TOKEN(group, name) CHECK_MESSAGE(same(file.group.name, builtin.group.name), #group "." #name)
	TOKEN(palette, ink); TOKEN(palette, muted); TOKEN(palette, paper); TOKEN(palette, panel);
	TOKEN(palette, field); TOKEN(palette, input); TOKEN(palette, rail); TOKEN(palette, line); TOKEN(palette, accent);
	TOKEN(palette, accentInk); TOKEN(palette, selected); TOKEN(palette, hover); TOKEN(palette, focus);
	TOKEN(palette, scrim); TOKEN(palette, disabled); TOKEN(palette, danger); TOKEN(palette, success);
	TOKEN(palette, warning); TOKEN(palette, shadow); TOKEN(palette, pressed); TOKEN(palette, backdrop);
	TOKEN(palette, neutral); TOKEN(palette, placeholder);
	TOKEN(hud, ink); TOKEN(hud, paper); TOKEN(hud, field); TOKEN(hud, selected); TOKEN(hud, border);
	TOKEN(hud, readout); TOKEN(hud, dialTrack); TOKEN(hud, dialFill); TOKEN(hud, dialPadFill);
	TOKEN(hud, destroy); TOKEN(hud, erasePreview);
	TOKEN(backdrop, veil);
#undef TOKEN
	CHECK(file.backdrop.kind == builtin.backdrop.kind);
	CHECK(file.radius == builtin.radius);
	CHECK(file.fonts == builtin.fonts);
	CHECK(file.touchTextScale == builtin.touchTextScale);
}

struct DestroySurface
{
	void operator()(SDL_Surface *surface) const { SDL_DestroySurface(surface); }
};
using Pixels = std::unique_ptr<SDL_Surface, DestroySurface>;

const Uint8 *texel(const Pixels &image, int x, int y)
{
	return static_cast<const Uint8 *>(image->pixels) + y * image->pitch + x * 4;
}

// An opaque slice: red and green name it, blue rises by `step` a row.
Pixels rampSlice(int w, int h, Uint8 red, Uint8 green, int step)
{
	Pixels slice(SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32));
	REQUIRE(slice);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x)
		{
			Uint8 *p = static_cast<Uint8 *>(slice->pixels) + y * slice->pitch + x * 4;
			p[0] = red, p[1] = green, p[2] = Uint8(y * step), p[3] = 255;
		}
	return slice;
}

GAGCore::Color over(const GAGCore::Color &top, const GAGCore::Color &under)
{
	// Composite a translucent colour over an opaque one.
	auto mix = [&](int a, int b) { return (a * top.a + b * (255 - top.a)) / 255; };
	return GAGCore::Color(mix(top.r, under.r), mix(top.g, under.g), mix(top.b, under.b));
}
} // namespace

TEST_SUITE("ThemeCatalog")
{
	TEST_CASE("artwork overrides require WebP paths") {
    std::vector<std::string> errors;
    auto catalog = ThemeCatalog::parse({
        {"themes/webp.json", R"({"schema":1,"id":"webp","backdrop":{"kind":"image","image":"data/custom.webp","wordmark":"data/title.webp"}})", false},
        {"themes/png.json", R"({"schema":1,"id":"png","backdrop":{"kind":"image","image":"data/custom.png","wordmark":"data/title.png"}})", false}}, errors);
    REQUIRE(catalog.find("webp"));
    CHECK(catalog.find("webp")->backdrop.image == "data/custom.webp");
    CHECK(catalog.find("webp")->backdrop.wordmark == "data/title.webp");
    REQUIRE(catalog.find("png"));
    CHECK(catalog.find("png")->backdrop.image.empty());
    CHECK(catalog.find("png")->backdrop.wordmark.empty());
    CHECK_FALSE(errors.empty());
}

TEST_CASE("colours parse and print as #rrggbb[aa]")
	{
		CHECK(same(*Glob2UI::parseThemeColor("#244531"), GAGCore::Color(36, 69, 49)));
		CHECK(same(*Glob2UI::parseThemeColor("#0F2719aB"), GAGCore::Color(15, 39, 25, 171)));
		for (const char *bad : {"", "#12345", "244531", "#12345g", "#1234567"})
			CHECK_FALSE(Glob2UI::parseThemeColor(bad));
		CHECK(Glob2UI::formatThemeColor(GAGCore::Color(255, 214, 120, 50)) == "#ffd67832");
		CHECK(Glob2UI::contrastRatio(GAGCore::Color(0, 0, 0), GAGCore::Color(255, 255, 255)) == doctest::Approx(21));
	}

	TEST_CASE("shipped themes load, and light and dark match the compiled defaults")
	{
		glob2test::HeadlessGlobals globals;
		const auto &catalog = ThemeCatalog::shared();
		for (const char *id : {"light", "dark", "classic", "ocean", "dune", "high-contrast"})
			CHECK_MESSAGE(catalog.find(id), id);
		CHECK(catalog.themes().front().id == "light");
		checkSameTokens(*catalog.find("light"), ThemeCatalog::builtinLight());
		checkSameTokens(*catalog.find("dark"), ThemeCatalog::builtinDark());
		const Theme &classic = *catalog.find("classic");
		CHECK(classic.backdrop.kind == GAGGUI::ui::Backdrop::Kind::Terrain);
		CHECK(classic.buttonPainter);
		CHECK(GAGCore::Toolkit::getFileManager()->exists(classic.backdrop.wordmark));
	}

	TEST_CASE("every shipped theme keeps text readable")
	{
		glob2test::HeadlessGlobals globals;
		for (const auto &theme : ThemeCatalog::shared().themes())
		{
			CAPTURE(theme.id);
			const auto &p = theme.palette;
			// Body text on paper, fields and opaque panels: WCAG AA.
			CHECK(Glob2UI::contrastRatio(p.ink, p.paper) >= 4.5);
			CHECK(Glob2UI::contrastRatio(p.ink, over(p.field, p.paper)) >= 4.5);
			CHECK(Glob2UI::contrastRatio(p.ink, over(p.input, p.paper)) >= 4.5);
			CHECK(Glob2UI::contrastRatio(p.muted, p.paper) >= 3.0);
			// Labels on the default action and on HUD panels over a mid-tone map.
			CHECK(Glob2UI::contrastRatio(p.accentInk, p.accent) >= 4.5);
			const auto &h = theme.hud;
			CHECK(Glob2UI::contrastRatio(h.ink, over(h.paper, p.paper)) >= 4.5);
			CHECK(Glob2UI::contrastRatio(h.ink, over(h.field, p.paper)) >= 4.5);
		}
	}

	TEST_CASE("inheritance, player themes and broken files")
	{
		std::vector<std::string> errors;
		auto catalog = ThemeCatalog::parse(
			{{"data/themes/light.json", "{ not json", true},
			 {"themes/mine.json", R"({"schema":1,"id":"mine","name":"Mine","extends":"dark",
				"palette":{"accent":"#ff0000","bogus":"#000000","ink":"red"}})", false},
			 {"themes/light.json", R"({"schema":1,"id":"light","name":"Hijack"})", false},
			 {"themes/loop.json", R"({"schema":1,"id":"loop","extends":"loop"})", false},
			 {"themes/bad.json", R"({"schema":1,"id":"Bad Id"})", false},
			 {"themes/escape.json", R"({"schema":1,"id":"escape","backdrop":{"kind":"image","image":"../../secret.png"}})", false}},
			errors);
		// A broken shipped file still leaves the built-in theme in place.
		REQUIRE(catalog.find("light"));
		CHECK(catalog.find("light")->name == "Hijack");
		REQUIRE(catalog.find("dark"));
		const Theme *mine = catalog.find("mine");
		REQUIRE(mine);
		CHECK(mine->name == "Mine");
		CHECK(same(mine->palette.accent, GAGCore::Color(255, 0, 0)));
		// Unset and invalid tokens keep the parent's values.
		CHECK(same(mine->palette.ink, ThemeCatalog::builtinDark().palette.ink));
		CHECK(same(mine->hud.paper, ThemeCatalog::builtinDark().hud.paper));
		CHECK_FALSE(catalog.find("Bad Id"));
		REQUIRE(catalog.find("escape"));
		CHECK(catalog.find("escape")->backdrop.image.empty());
		CHECK(errors.size() >= 6);
		CHECK(&catalog.resolve("missing", "dark") == catalog.find("dark"));
	}

	TEST_CASE("shipped themes win over player files with the same id")
	{
		std::vector<std::string> errors;
		auto catalog = ThemeCatalog::parse(
			{{"data/themes/light.json", R"({"schema":1,"id":"light","name":"Light"})", true},
			 {"themes/light.json", R"({"schema":1,"id":"light","name":"Hijack"})", false}},
			errors);
		CHECK(catalog.find("light")->name == "Light");
	}

	TEST_CASE("menu and in-game slots switch independently and keep their addresses")
	{
		glob2test::HeadlessGlobals globals;
		const Theme *menu = &Glob2UI::themeFor(Glob2UI::Surface::Frontend);
		const Theme *game = &Glob2UI::themeFor(Glob2UI::Surface::Match);
		const unsigned before = Glob2UI::themeGeneration();
		Glob2UI::applyThemes("dark", "light");
		CHECK(Glob2UI::themeGeneration() != before);
		CHECK(&Glob2UI::themeFor(Glob2UI::Surface::Frontend) == menu);
		CHECK(menu->id == "dark");
		CHECK(game->id == "light");
		CHECK(&Glob2UI::themeFor(Glob2UI::Surface::Editor) == game);
		CHECK(&Glob2UI::themeFor(Glob2UI::Surface::Results) == menu);
		// The HUD reads the in-game slot.
		CHECK(same(InGameTouchTheme::ink(), ThemeCatalog::builtinLight().hud.ink));
		Glob2UI::applyThemes("no-such-theme", "classic");
		CHECK(menu->id == ThemeCatalog::menuDefault);
		CHECK(game->id == "classic");
		Glob2UI::applyThemes(ThemeCatalog::menuDefault, ThemeCatalog::gameDefault);
		CHECK(same(InGameTouchTheme::ink(), GAGCore::Color(249, 232, 187)));
	}

	TEST_CASE("theme choices persist in preferences")
	{
		glob2test::HeadlessGlobals globals;
		const std::string file = "theme-test.txt";
		Settings defaults;
		CHECK(defaults.menuTheme == "light");
		CHECK(defaults.gameTheme == "dark");
		Settings s;
		s.menuTheme = "classic";
		s.gameTheme = "ocean";
		REQUIRE(s.save(file));
		Settings reloaded;
		reloaded.load(file);
		CHECK(reloaded.menuTheme == "classic");
		CHECK(reloaded.gameTheme == "ocean");
		std::filesystem::remove(std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file);
	}

	TEST_CASE("sprite buttons compose as one smooth image at every size and display scale")
	{
		// The classic art's proportions: 20, 40 and 20 pixels wide, 40 high.
		const Pixels left = rampSlice(20, 40, 255, 0, 6), middle = rampSlice(40, 40, 0, 255, 6),
					 right = rampSlice(20, 40, 255, 255, 6);
		for (int width : {41, 97, 217, 300})
			for (int height : {24, 40, 47, 64})
				for (double density : {1.0, 1.25, 1.475, 2.0})
				{
					CAPTURE(width);
					CAPTURE(height);
					CAPTURE(density);
					const int w = int(std::lround(width * density)), h = int(std::lround(height * density));
					const Pixels button(
						Glob2UI::composeSpriteButton(left.get(), middle.get(), right.get(), width, height, w, h));
					REQUIRE(button);
					REQUIRE(button->w == w);
					REQUIRE(button->h == h);
					// Each row is the left cap, the middle up to the right cap and
					// the right cap, with no pixel between them left unpainted. A
					// reduced button may blend the two parts a boundary pixel spans.
					bool whole = true;
					std::array<int, 3> columns{};
					for (int y = 0; y < h; ++y)
					{
						int part = 0;
						for (int x = 0; x < w; ++x)
						{
							const Uint8 *p = texel(button, x, y);
							const int found = p[0] == 255 && p[1] == 0 ? 0 : p[0] == 0 && p[1] == 255 ? 1
											: p[0] == 255 && p[1] == 255 ? 2 : 3;
							whole = whole && p[3] == 255 && (p[0] || p[1]) && (found == 3 || found >= part);
							if (found < 3)
								part = found;
							if (y == 0 && found < 3)
								++columns[found];
						}
					}
					CHECK(whole);
					CHECK(columns[0] > 0);
					CHECK(std::abs(columns[0] - columns[2]) <= 1);
					CHECK(columns[0] + columns[1] + columns[2] >= w - 2);
					// Enlarged art is interpolated: a ramp keeps rising row by row
					// where nearest sampling would repeat rows in blocks.
					if (h > 44)
					{
						bool rising = true;
						for (int y = 2; y < h - 2; ++y)
							rising = rising && texel(button, w / 2, y)[2] > texel(button, w / 2, y - 1)[2];
						CHECK(rising);
					}
				}
		CHECK_FALSE(Glob2UI::composeSpriteButton(left.get(), nullptr, right.get(), 100, 40, 100, 40));
		CHECK_FALSE(Glob2UI::composeSpriteButton(left.get(), middle.get(), right.get(), 100, 40, 0, 40));
	}

	TEST_CASE("the classic button art fills a button from edge to edge")
	{
		std::array<Pixels, 3> art;
		for (int i = 0; i < 3; ++i)
		{
			const auto file = glob2test::contentRoot() / "data/gfx" / ("guitheme" + std::to_string(i * 2) + ".png");
			Pixels loaded(IMG_Load(file.string().c_str()));
			REQUIRE(loaded);
			art[i].reset(SDL_ConvertSurface(loaded.get(), SDL_PIXELFORMAT_RGBA32));
			REQUIRE(art[i]);
		}
		// Sizes and scales as browsers and scaled desktops produce them.
		for (const auto &[width, height, density] : {std::tuple{217, 40, 1.475}, std::tuple{180, 44, 1.25},
													 std::tuple{96, 32, 1.5}, std::tuple{333, 59, 1.0}})
		{
			CAPTURE(width);
			CAPTURE(height);
			const int w = int(std::lround(width * density)), h = int(std::lround(height * density));
			const Pixels button(
				Glob2UI::composeSpriteButton(art[0].get(), art[1].get(), art[2].get(), width, height, w, h));
			REQUIRE(button);
			// The art's own outer edge is a few steps short of opaque.
			bool solid = true;
			for (int x = 0; x < w; ++x)
				solid = solid && texel(button, x, h / 2)[3] >= 250;
			CHECK(solid);
		}
	}

	TEST_CASE("the classic theme paints whole buttons through a canvas [display]")
	{
		// Software keeps the drawn pixels in the context's own surface.
		GAGCore::GraphicContext::setInitialRendererBackend(GAGCore::RendererBackend::Software);
		glob2test::HeadlessGlobals globals(glob2test::GlobalsOptions{.display = true, .width = 640, .height = 480});
		auto *gfx = globalContainer->gfx;
		REQUIRE(gfx);
		const Theme &classic = *ThemeCatalog::shared().find("classic");
		REQUIRE(classic.buttonPainter);
		GAGGUI::ui::SurfaceCanvas canvas(*gfx, classic, GAGGUI::ui::Presentation::forSurface(640, 480));
		const GAGCore::Color backdrop(255, 0, 255);
		int y = 8;
		for (const auto &[width, height] : {std::pair{217, 40}, std::pair{150, 59}, std::pair{333, 47}, std::pair{96, 28}})
		{
			CAPTURE(width);
			CAPTURE(height);
			const GAGGUI::ui::Rect bounds{13, y, width, height};
			gfx->drawFilledRect(0, y, 640, height, backdrop);
			REQUIRE(classic.buttonPainter(canvas, bounds, {false, false, true, false, false, false}));
			// Hovered, the highlight is a second image over the same pixels.
			REQUIRE(classic.buttonPainter(canvas, bounds, {false, false, true, true, false, false}));
			SDL_Surface *pixels = gfx->getSDLSurface();
			REQUIRE(pixels);
			const auto *format = SDL_GetPixelFormatDetails(pixels->format);
			bool whole = true;
			for (int x = bounds.x + 1; x < bounds.x + width - 1; ++x)
			{
				Uint8 r, g, b;
				SDL_GetRGB(static_cast<const Uint32 *>(pixels->pixels)[(y + height / 2) * (pixels->pitch >> 2) + x],
						   format, SDL_GetSurfacePalette(pixels), &r, &g, &b);
				whole = whole && !(r > 200 && g < 60 && b > 200);
			}
			CHECK(whole);
			y += height + 8;
		}
	}
}
