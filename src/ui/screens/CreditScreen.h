// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière
#pragma once
#include "ui/FrontendUI.h"
#include <string>
#include <vector>

// Auto-scrolling credits; dragging or the wheel takes over the scroll position.
class CreditScreen : public Glob2UI::Screen
{
  public:
	const char *recordingId() const override { return "credit"; }
	CreditScreen();
	Glob2UI::Element build(const Glob2UI::Presentation &presentation) override;
	void onTimer(Uint32 tick) override;
	// The x of a decoration globule's centre when its row's centre is at `rowY`
	// and the scrolling text shows through `viewport`. The globule runs across
	// as its row rises: four pixels along for each pixel up, as the original
	// credits did, passing the middle of the viewport as the row does. A
	// viewport too wide to cross at that pace before the row leaves steepens it,
	// so a globule of `spriteWidth` always enters past the left edge and leaves
	// past the right one.
	static int runnerCentre(const GAGGUI::ui::Rect &viewport, int rowY, int spriteWidth);

  protected:
	void onEscape() override { endExecute(0); }
	void onEvent(const SDL_Event &event) override;

  private:
	struct Line
	{
		std::string text;
		bool decoration = false;
	};
	std::vector<Line> lines;
	bool autoScroll = true;
	Uint32 lastStep = 0;
	// The scroll position the decorations were last painted at and the way it
	// had moved: scrolling back up runs the globules back to the left.
	int paintedOffset = 0;
	bool runningBack = false;
};
