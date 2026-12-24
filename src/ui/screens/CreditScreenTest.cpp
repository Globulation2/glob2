// SPDX-License-Identifier: GPL-3.0-or-later
// The credits' decoration rows hold a globule that runs across the screen as the
// text scrolls and stands still when it stops.
#include "HeadlessGlobals.h"
#include "CreditScreen.h"
#include "FrontendTheme.h"
#include "GlobalContainer.h"
#include "ScopedEnvironment.h"
#include "UIRecordingCanvas.h"
#include <ScreenStack.h>
#include <ui/Canvas.h>
#include <ui/Presentation.h>
#include <ui/Screen.h>
#include <algorithm>
#include <cstdlib>
#include <map>
#include <memory>
#include <vector>

using namespace GAGGUI::ui;

namespace
{
struct SpriteCanvas : glob2test::RecordingCanvas
{
	struct Draw
	{
		Point at;
		int frame;
	};
	std::vector<Draw> sprites;
	using RecordingCanvas::RecordingCanvas;
	void drawSprite(Point at, GAGCore::Sprite *, int frame) override { sprites.push_back({at, frame}); }
};

struct Credits
{
	GAGGUI::ScreenStack stack{*globalContainer->gfx};
	CreditScreen *screen = nullptr;
	Uint32 tick = 1000;

	Credits()
	{
		auto owned = std::make_unique<CreditScreen>();
		screen = owned.get();
		stack.push(std::move(owned));
		stack.frame(tick, {});
	}
	Node &scroll()
	{
		auto *node = screen->host().find("credits");
		REQUIRE(node != nullptr);
		return *node;
	}
	// Scroll at a standstill of the clock, so the timer takes no step of its own.
	void scrollTo(int offset)
	{
		scroll().scrollTo(offset, screen->host());
		stack.frame(tick, {});
		REQUIRE(scroll().scrollOffset() == offset);
		// The render pacer can skip the frame's own paint, and the globules turn by
		// the last offset painted: paint every offset the test stops at.
		globules();
	}
	// The globules a frame paints, by the y of their sprite.
	std::map<int, SpriteCanvas::Draw> globules()
	{
		auto &host = screen->host();
		const auto &p = host.presentation();
		ToolkitTextMeasurer measurer(screen->theme(), p.touch, p.textUnit);
		SpriteCanvas canvas(p.viewport.size(), measurer);
		host.paint(canvas, tick);
		std::map<int, SpriteCanvas::Draw> byRow;
		for (const auto &draw : canvas.sprites)
			byRow[draw.at.y] = draw;
		return byRow;
	}
};

void check(int width, int height, bool phone = false)
{
	glob2test::ScopedEnvironment presentation("GLOB2_MOBILE_UI", phone ? "1" : "0");
	glob2test::HeadlessGlobals globals{glob2test::GlobalsOptions{
		.display = true, .loadStrings = true, .width = width, .height = height,
		.screenFlags = GAGCore::GraphicContext::PORTABLEGPU | GAGCore::GraphicContext::RESIZABLE}};
	Credits credits;
	REQUIRE(credits.screen->host().presentation().touch == phone);
	const int maximum = credits.scroll().scrollMaximum();
	REQUIRE(maximum > 400);

	// Wherever the credits are, scrolling up a pixel steps each globule in sight
	// to the right and through its walk; between them they are seen right
	// across the viewport.
	const Rect viewport = credits.scroll().bounds;
	int leftmost = viewport.right(), rightmost = viewport.x, steps = 0;
	for (int sample = 0; sample < 40; ++sample)
	{
		const int offset = sample * (maximum - 1) / 40;
		credits.scrollTo(offset);
		const auto before = credits.globules();
		credits.scrollTo(offset + 1);
		for (const auto &[y, draw] : credits.globules())
		{
			leftmost = std::min(leftmost, draw.at.x);
			rightmost = std::max(rightmost, draw.at.x);
			const auto was = before.find(y + 1);
			if (was == before.end())
				continue;
			CHECK(draw.at.x >= was->second.at.x + 4);
			CHECK(draw.frame != was->second.frame);
			++steps;
		}
	}
	CHECK(steps > 20);
	CHECK(leftmost < viewport.x + viewport.w / 3);
	CHECK(rightmost > viewport.x + viewport.w * 2 / 3);

	// The credits have reached their end: time passes and nothing moves.
	credits.scrollTo(maximum - 200);
	const auto still = credits.globules();
	REQUIRE(!still.empty());
	credits.scrollTo(maximum);
	for (int i = 0; i < 10; ++i)
		credits.stack.frame(credits.tick += 40, {});
	const auto ended = credits.globules();
	for (int i = 0; i < 10; ++i)
		credits.stack.frame(credits.tick += 40, {});
	const auto later = credits.globules();
	REQUIRE(ended.size() == later.size());
	for (const auto &[y, draw] : ended)
	{
		REQUIRE(later.count(y) == 1);
		CHECK(later.at(y).at.x == draw.at.x);
		CHECK(later.at(y).frame == draw.frame);
	}

	// Scrolled back, a globule runs back to the left facing that way.
	credits.scrollTo(maximum - 210);
	credits.scrollTo(maximum - 200);
	const auto ahead = credits.globules();
	credits.scrollTo(maximum - 201);
	const auto back = credits.globules();
	int reversed = 0;
	for (const auto &[y, draw] : back)
	{
		const auto was = ahead.find(y - 1);
		if (was == ahead.end())
			continue;
		CHECK(draw.at.x < was->second.at.x);
		// Another direction's block of the walk.
		CHECK(std::abs(draw.frame - was->second.frame) >= 64);
		++reversed;
	}
	CHECK(reversed > 0);
}
} // namespace

TEST_SUITE("CreditScreen")
{
	TEST_CASE("a globule's run spans the viewport whatever its shape")
	{
		for (const Rect viewport : {Rect{12, 12, 616, 400}, Rect{0, 0, 320, 500}, Rect{12, 12, 1896, 1000},
									Rect{40, 0, 3400, 300}, Rect{0, 0, 5120, 200}})
		{
			CAPTURE(viewport.w);
			CAPTURE(viewport.h);
			const int sprite = 32;
			// Row centres from just out of sight below to just out of sight above.
			const int below = viewport.bottom() + sprite / 2, above = viewport.y - sprite / 2;
			CHECK(CreditScreen::runnerCentre(viewport, below, sprite) + sprite / 2 <= viewport.x);
			CHECK(CreditScreen::runnerCentre(viewport, above, sprite) - sprite / 2 >= viewport.right());
			CHECK(CreditScreen::runnerCentre(viewport, viewport.center().y, sprite) == viewport.center().x);
			for (int y = below; y > above; --y)
				CHECK(CreditScreen::runnerCentre(viewport, y - 1, sprite) - CreditScreen::runnerCentre(viewport, y, sprite) >= 4);
		}
	}
	TEST_CASE("globules run across the desktop credits with the scroll and stop with it [display]")
	{
		check(1280, 800);
	}
	TEST_CASE("globules run across a small window's credits with the scroll and stop with it [display]")
	{
		check(640, 480);
	}
	TEST_CASE("globules run across a phone's credits with the scroll and stop with it [display]")
	{
		check(390, 844, true);
	}
}
