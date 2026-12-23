// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ThemePainters.h"
#include <ui/Canvas.h>
#include <GraphicContext.h>
#include <Toolkit.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <tuple>

namespace Glob2UI
{
using namespace GAGGUI::ui;

namespace
{
struct DestroySurface
{
	void operator()(SDL_Surface *surface) const { SDL_DestroySurface(surface); }
};
using Pixels = std::unique_ptr<SDL_Surface, DestroySurface>;

bool usable(const SDL_Surface *slice)
{
	return slice && slice->format == SDL_PIXELFORMAT_RGBA32 && slice->pixels && slice->w > 0 && slice->h > 0;
}

// Adds the slice's colour at (u, v) texels, interpolated between the four
// nearest texel centres with premultiplied alpha, so a transparent corner
// lends no colour. Columns repeat when the slice tiles and clamp otherwise.
void addSample(const SDL_Surface *slice, double u, double v, bool tiles, std::array<double, 4> &sum)
{
	u -= 0.5;
	v -= 0.5;
	const double left = std::floor(u), top = std::floor(v);
	const double fx = u - left, fy = v - top;
	const auto texel = [&](int x, int y, double weight)
	{
		x = tiles ? ((x % slice->w) + slice->w) % slice->w : std::clamp(x, 0, slice->w - 1);
		y = std::clamp(y, 0, slice->h - 1);
		const Uint8 *p = static_cast<const Uint8 *>(slice->pixels) + y * slice->pitch + x * 4;
		const double alpha = p[3] * weight;
		sum[0] += p[0] * alpha;
		sum[1] += p[1] * alpha;
		sum[2] += p[2] * alpha;
		sum[3] += alpha;
	};
	texel(int(left), int(top), (1 - fx) * (1 - fy));
	texel(int(left) + 1, int(top), fx * (1 - fy));
	texel(int(left), int(top) + 1, (1 - fx) * fy);
	texel(int(left) + 1, int(top) + 1, fx * fy);
}
} // namespace

SDL_Surface *composeSpriteButton(SDL_Surface *left, SDL_Surface *middle, SDL_Surface *right,
								 int width, int height, int pixelsW, int pixelsH)
{
	if (!usable(left) || !usable(middle) || !usable(right) || width <= 0 || height <= 0 ||
		pixelsW <= 0 || pixelsH <= 0)
		return nullptr;
	SDL_Surface *result = SDL_CreateSurface(pixelsW, pixelsH, SDL_PIXELFORMAT_RGBA32);
	if (!result)
		return nullptr;
	// The caps keep the art's proportions at this height, and the middle
	// repeats at that scale across whatever lies between them.
	const double scale = double(height) / left->h;
	const int cap = std::min(width / 2, std::max(1, int(std::lround(left->w * scale))));
	const int tile = std::max(1, int(std::lround(middle->w * scale)));
	const double stepX = double(width) / pixelsW, stepY = double(height) / pixelsH;
	// A reduced button averages the texels each pixel covers.
	const auto samples = [](double texels) { return std::clamp(int(std::ceil(texels)), 1, 4); };
	const int samplesX = samples(stepX * std::max(double(left->w) / std::max(cap, 1), double(middle->w) / tile));
	const int samplesY = samples(stepY / scale);
	for (int y = 0; y < pixelsH; ++y)
	{
		Uint8 *row = static_cast<Uint8 *>(result->pixels) + y * result->pitch;
		for (int x = 0; x < pixelsW; ++x)
		{
			std::array<double, 4> sum{};
			for (int j = 0; j < samplesY; ++j)
				for (int i = 0; i < samplesX; ++i)
				{
					const double at = (x + (i + 0.5) / samplesX) * stepX;
					const double v = (y + (j + 0.5) / samplesY) * stepY / scale;
					if (at < cap)
						addSample(left, at * left->w / cap, v, false, sum);
					else if (at >= width - cap)
						addSample(right, (at - (width - cap)) * right->w / cap, v, false, sum);
					else
						addSample(middle, std::fmod(at - cap, double(tile)) * middle->w / tile, v, true, sum);
				}
			const double alpha = sum[3] / (samplesX * samplesY);
			for (int channel = 0; channel < 3; ++channel)
				row[x * 4 + channel] = sum[3] > 0 ? Uint8(std::clamp(std::lround(sum[channel] / sum[3]), 0l, 255l)) : 0;
			row[x * 4 + 3] = Uint8(std::clamp(std::lround(alpha), 0l, 255l));
		}
	}
	SDL_SetSurfaceBlendMode(result, SDL_BLENDMODE_BLEND);
	return result;
}

decltype(Theme::buttonPainter) spriteButtonPainter(const std::string &sprite)
{
	struct Slices
	{
		bool attempted = false, ready = false;
		// Left, left highlight, middle, middle highlight, right, right highlight.
		std::array<Pixels, 6> frames;
		// Backgrounds by highlight, button size and pixel size.
		std::map<std::tuple<int, int, int, int, int>, std::unique_ptr<GAGCore::DrawableSurface>> composed;
	};
	auto slices = std::make_shared<Slices>();
	return [sprite, slices](Canvas &canvas, Rect bounds, const ButtonPaintState &state)
	{
		if (state.flat && !state.selected && !state.primary)
			return false;
		auto &s = *slices;
		if (!s.attempted)
		{
			s.attempted = true;
			s.ready = true;
			// Read through the sprite: exports pack its frames into a sheet.
			GAGCore::Sprite *frames = GAGCore::Toolkit::getSprite(sprite);
			for (int i = 0; i < 6; ++i)
			{
				GAGCore::DrawableSurface *source = frames ? frames->nativeFrame(i) : nullptr;
				s.frames[i].reset(source && source->getSDLSurface()
									  ? SDL_ConvertSurface(source->getSDLSurface(), SDL_PIXELFORMAT_RGBA32)
									  : nullptr);
				s.ready = s.frames[i] && s.ready;
			}
		}
		if (!s.ready || bounds.empty())
			return false;
		// A button is one image composed at the pixels it covers on screen, so
		// no renderer enlarges the low-resolution art in blocks or has to join
		// separately drawn slices at a fractional display scale.
		auto *context = dynamic_cast<GAGCore::GraphicContext *>(canvas.surface());
		double density = context ? std::clamp(double(context->getRasterScale()), 0.25, 4.0) : 1;
		if (double(bounds.w) * bounds.h * density * density > 4096.0 * 1024.0)
			density = 1;
		const int pixelsW = std::max(1, int(std::lround(bounds.w * density)));
		const int pixelsH = std::max(1, int(std::lround(bounds.h * density)));
		auto paint = [&](int base, unsigned char alpha)
		{
			const auto key = std::make_tuple(base, bounds.w, bounds.h, pixelsW, pixelsH);
			auto found = s.composed.find(key);
			if (found == s.composed.end())
			{
				Pixels pixels(composeSpriteButton(s.frames[base].get(), s.frames[base + 2].get(),
												  s.frames[base + 4].get(), bounds.w, bounds.h, pixelsW, pixelsH));
				if (!pixels)
					return false;
				if (s.composed.size() >= 64)
					s.composed.clear();
				found = s.composed.emplace(key, std::make_unique<GAGCore::DrawableSurface>(pixels.get())).first;
			}
			canvas.drawSurface(bounds, found->second.get(), alpha);
			return true;
		};
		if (!paint(0, state.enabled ? 255 : 110))
			return false;
		// The original lit buttons on hover; a selected button keeps a faint glow.
		const unsigned char glow = !state.enabled ? 0
								 : state.pressed  ? 255
								 : state.hovered  ? 190
								 : state.selected ? 70
												  : 0;
		if (glow)
			paint(1, glow);
		return true;
	};
}
} // namespace Glob2UI
