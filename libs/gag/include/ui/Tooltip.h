// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Canvas.h"
#include "TooltipText.h"

namespace GAGGUI::ui
{
// Presentation only. The caller owns the gesture, lifetime and current page.
// Page zero chooses the compact layout. Subsequent pages use the safe area.
Rect paintTooltip(Canvas &canvas, const Theme &theme, const Presentation &presentation,
				  Rect area, Rect anchor, const Tooltip &tip, bool detailed, int page, bool showHoldHint = false);
}
