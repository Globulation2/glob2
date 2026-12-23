// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière
#include "CreditScreen.h"
#include "GlobalContainer.h"
#include "render/UnitAnimation.h"
#include <FileManager.h>
#include <Stream.h>
#include <Toolkit.h>
#include <algorithm>
#include <cmath>
#include <iostream>

using namespace Glob2UI;

namespace
{
// Credits decorations are a worker walking east, or west when scrolled back.
constexpr int kWorkerWalkAction = 64;
constexpr int kWalkEast = 3, kWalkWest = 7;
constexpr int kWorkerWalkFrameCount = UNIT_ANIMATION_FRAMES_PER_DIRECTION;
// Horizontal pixels a globule runs for each pixel its row scrolls.
constexpr int kRunPerScroll = 4;
} // namespace

CreditScreen::CreditScreen()
{
	// InputLineStream owns the backend and releases the file even if readLine() throws.
	GAGCore::InputLineStream input(
		GAGCore::Toolkit::getFileManager()->openInputStreamBackend("data/authors.txt"));
	if (input.isEndOfStream())
		std::cerr << "CreditScreen: can't open data/authors.txt" << std::endl;
	while (!input.isEndOfStream())
	{
		auto line = input.readLine();
		// Rip out e-mail addresses.
		const auto first = line.find('<'), last = line.rfind('>');
		if (first != std::string::npos && last != std::string::npos && last >= first)
			line.erase(first, last - first + 1);
		Line entry;
		entry.decoration = line.find('*') != std::string::npos;
		entry.text = entry.decoration ? std::string() : line;
		lines.push_back(std::move(entry));
	}
}

Element CreditScreen::build(const Presentation &p)
{
	auto *units = globalContainer ? globalContainer->units : nullptr;
	const bool decorations =
		units && units->getFrameCount() >= unitAnimationFrame(kWorkerWalkAction, kWalkWest, 0) + kWorkerWalkFrameCount;
	std::vector<Element> rows;
	// Start below the viewport so the text scrolls in, as the original did.
	rows.push_back(spacer(p.pt(240)));
	for (const auto &line : lines)
	{
		if (line.decoration)
		{
			if (!decorations)
				continue;
			// A full-width row: the globule runs across it as it scrolls by.
			rows.push_back(canvas("", {p.pt(32), p.pt(32)},
								  [this, units](Canvas &c, Rect r, const Frame &)
								  {
									  auto *credits = host().find("credits");
									  if (!credits)
										  return;
									  // One step of the walk per pixel scrolled, so the globule
									  // stands still whenever the credits do.
									  const int offset = credits->scrollOffset();
									  if (offset != paintedOffset)
										  runningBack = offset < paintedOffset;
									  paintedOffset = offset;
									  const int frame =
										  unitAnimationFrame(kWorkerWalkAction, runningBack ? kWalkWest : kWalkEast, 0) +
										  (offset & 7) * UNIT_ANIMATION_FRAME_MULTIPLIER;
									  const int w = units->getW(frame), h = units->getH(frame);
									  units->setBaseColor(128, 128, 128);
									  c.drawSprite({runnerCentre(credits->bounds, r.center().y, w) - w / 2,
													r.center().y - h / 2},
												   units, frame);
								  }));
		}
		else if (line.text.empty())
			rows.push_back(spacer(p.pt(6)));
		else
			rows.push_back(paragraph(line.text, {FontRole::Body, false, TextAlign::Center}));
	}
	rows.push_back(spacer(p.pt(120)));
	auto body = scroll("credits", column(std::move(rows), {p.pt(4)}), {false, false});
	auto content = column({expanded(body), actions({{"back", tr("[Back]"), [this] { endExecute(0); }, false, SDLK_ESCAPE}}, p)}, {p.pt(8)});
	if (p.touch)
		return content;
	// The desktop credits roll on a paper panel filling the window, as before.
	CardOptions panel;
	panel.radius = 0;
	panel.shadow = false;
	panel.padding = p.pt(12);
	return card(content, panel);
}

int CreditScreen::runnerCentre(const GAGGUI::ui::Rect &viewport, int rowY, int spriteWidth)
{
	const int rise = viewport.center().y - rowY;
	// The row is in sight for half the viewport and half a sprite either side of
	// the middle, in which the globule has half the width and half a sprite to cover.
	const int climb = std::max(1, viewport.h + spriteWidth), run = viewport.w + spriteWidth;
	if (run <= kRunPerScroll * climb)
		return viewport.center().x + kRunPerScroll * rise;
	return viewport.center().x + int(std::lround(double(rise) * run / climb));
}

void CreditScreen::onTimer(Uint32 tick)
{
	if (tick - lastStep < 40)
		return;
	lastStep = tick;
	if (!autoScroll)
		return;
	if (auto *credits = host().find("credits"))
	{
		if (credits->scrollOffset() >= credits->scrollMaximum())
			autoScroll = false;
		else
			credits->scrollBy(1, host());
	}
}

void CreditScreen::onEvent(const SDL_Event &event)
{
	if (event.type == SDL_EVENT_MOUSE_WHEEL || event.type == SDL_EVENT_FINGER_MOTION || event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
		autoScroll = false;
}
