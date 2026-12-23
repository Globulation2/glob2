// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <ui/Theme.h>
#include <string>

struct SDL_Surface;

namespace Glob2UI
{
// Paints bordered buttons with the original game's three-slice sprites
// (<sprite>0..5.webp: left, middle and right caps, each followed by its
// highlight), scaled to the button height. Images load on first paint; while
// they are missing the palette look is used.
decltype(GAGGUI::ui::Theme::buttonPainter) spriteButtonPainter(const std::string &sprite);

// One background of a width x height button as a single pixelsW x pixelsH RGBA32
// image, which the caller owns: the left cap, the middle repeated across the
// space between and the right cap, resampled smoothly from RGBA32 slices of one
// height. Null when a slice or a size is unusable.
SDL_Surface *composeSpriteButton(SDL_Surface *left, SDL_Surface *middle, SDL_Surface *right,
								 int width, int height, int pixelsW, int pixelsH);
} // namespace Glob2UI
