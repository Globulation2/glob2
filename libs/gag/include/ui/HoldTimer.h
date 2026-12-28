// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SDL3/SDL_stdinc.h>
#include <algorithm>

namespace GAGGUI::ui
{
// Decides when a press has become a hold for help. A slow frame delays reading
// the release, and browsers stamp it only when it is read, so one long gap says
// nothing about the finger. Each observation therefore adds a bounded step: a
// hold needs several frames that all saw the pointer still down.
struct HoldTimer
{
	static constexpr Uint32 Duration = 600, MaximumStep = 100;
	Uint32 last = 0, elapsed = 0;

	void start(Uint32 now)
	{
		last = now;
		elapsed = 0;
	}
	bool reached(Uint32 now)
	{
		if (const auto step = Sint32(now - last); step > 0)
		{
			elapsed += std::min(Uint32(step), MaximumStep);
			last = now;
		}
		return elapsed >= Duration;
	}
};
}
