// SPDX-License-Identifier: GPL-3.0-or-later
#include <RenderStateScope.h>
#include <ui/Tooltip.h>
#include <GraphicContext.h>
#include <Toolkit.h>
#include <cmath>

namespace GAGGUI::ui
{
Rect paintTooltip(Canvas &canvas, const Theme &theme, const Presentation &presentation,
				  Rect area, Rect anchor, const Tooltip &tip, bool detailed, int page, bool showHoldHint)
{
	if (area.empty() || tip.summary.empty()) return {};
	const auto m = resolveMetrics(theme, presentation);
	const auto &palette = theme.palette;
	const auto &font = canvas.measurer();
	const auto role = FontRole::Support;
	const int pad = std::min({presentation.pt(8), area.w / 4, area.h / 4});
	const int width = std::max(1, std::min(area.w, presentation.pt(page ? 520 : 280)) - 2 * pad);
	const int step = font.lineHeight(role) + m.lineGap;
	auto wrap = [&](const std::string &s) { return layoutText(font, role, s, width, m.lineGap); };
	auto text = wrap(detailed && !tip.details.empty() ? tip.details : tip.summary);
	const bool title = detailed && !tip.details.empty() && tip.details != tip.summary &&
					   font.width(role, tip.summary) <= width && area.h > 6 * step;
	const int available = area.h - 2 * pad - (title ? step : 0);
	const bool compact = detailed && !page && text.height > available / 2;
	if (compact) text = wrap(tip.summary);
	const bool showTitle = title && !compact;
	const int footer = std::clamp(m.control, 0, std::max(0, available - step));
	const int capacity = std::max(1, (available - footer + m.lineGap) / step);
	// Reflow after rotation can reduce the number of pages.
	const int lastPage = std::max(0, int(text.lines.size()) - 1) / capacity;
	const int start = std::clamp(page - 1, 0, lastPage) * capacity;
	const bool more = compact || (page && start + capacity < int(text.lines.size()));
	const int count = std::min(int(text.lines.size()) - start, more || page ? capacity :
							std::max(1, (available + m.lineGap) / step));
	if (count <= 0) return {};
	const auto label = more && theme.moreInfo ? theme.moreInfo() : "More info";
	const int titleWidth = showTitle ? font.width(role, tip.summary) : 0;
	const auto hint = showHoldHint && !detailed && presentation.hover && theme.holdHint &&
					  !tip.details.empty() && tip.details != tip.summary ? wrap(theme.holdHint()) : decltype(text){};
	const bool showHint = !hint.lines.empty() && text.height + m.lineGap + hint.height <= available;
	const int w = std::min(width, std::max({titleWidth, text.width, showHint ? hint.width : 0, more ? font.width(role, label) + 2 * pad : 0})) + 2 * pad;
	const int h = std::min(area.h, (count + int(showTitle) + (showHint ? int(hint.lines.size()) : 0)) * step - m.lineGap + 2 * pad + (more ? footer : 0));
	const int x = std::clamp(anchor.x, area.x, area.right() - w);
	const int below = anchor.bottom() + m.halfGap;
	const int y = std::clamp(below + h <= area.bottom() ? below : anchor.y - h - m.halfGap,
							 area.y, area.bottom() - h);
	const Rect box{x, y, w, h};
	canvas.pushClip(area);
	canvas.fillRounded(box.translated(2, 3), m.radius, palette.shadow.applyAlpha(110));
	canvas.fillRounded(box, m.radius, palette.line);
	canvas.fillRounded(box.inset(1), std::max(0, m.radius - 1), palette.panel);
	canvas.popClip();
	canvas.pushClip(box);
	if (showTitle)
	{
		const int left = rightToLeftParagraph(tip.summary) ? box.right() - pad - titleWidth : x + pad;
		canvas.text({left, y + pad}, role, tip.summary, palette.muted);
	}
	for (int i = 0; i < count; ++i)
	{
		const auto &line = text.lines[start + i];
		const int left = rightToLeftParagraph(line) ? box.right() - pad - font.width(role, line) : x + pad;
		canvas.text({left, y + pad + step * (i + int(showTitle))}, role, line, palette.ink);
	}
	if (showHint)
	{
		int top = y + pad + count * step;
		for (const auto &line : hint.lines)
		{
			const int left = rightToLeftParagraph(line) ? box.right() - pad - font.width(role, line) : x + pad;
			canvas.text({left, top}, role, line, palette.muted);
			top += step;
		}
	}
	Rect action{};
	if (more)
	{
		action = {x + pad, box.bottom() - pad - footer, w - 2 * pad, footer};
		canvas.fillRounded(action, m.radius, palette.accent);
		canvas.text({x + (w - font.width(role, label)) / 2, action.y + (footer - font.lineHeight(role)) / 2},
					role, label, palette.accentInk);
	}
	canvas.popClip();
	return action;
}

ToolkitTextMeasurer::ToolkitTextMeasurer(const Theme &theme, bool touch, double textScale)
	: theme(theme), touch(touch), textScale(textScale > 0 ? textScale : 1)
{
}

GAGCore::Font *ToolkitTextMeasurer::font(FontRole role) const
{
	auto *result = GAGCore::Toolkit::getFont(theme.fontName(role, touch));
	if (!result)
		result = GAGCore::Toolkit::getFont(theme.fontName(role, false));
	return result;
}

int ToolkitTextMeasurer::width(FontRole role, const std::string &text) const
{
	auto *f = font(role);
	return f ? int(std::lround(f->getStringWidth(text) * textScale)) : 0;
}

int ToolkitTextMeasurer::lineHeight(FontRole role) const
{
	auto *f = font(role);
	return f ? int(std::lround(f->getStringHeight("Ag") * textScale)) : 0;
}

std::vector<std::size_t> ToolkitTextMeasurer::clusterEnds(FontRole role, const std::string &text) const
{
    auto *f = font(role);
    return f ? f->getStringClusterEnds(text) : TextMeasurer::clusterEnds(role, text);
}

SurfaceCanvas::SurfaceCanvas(GAGCore::DrawableSurface &target, const Theme &theme,
							 const Presentation &presentation)
	: target(target), theme(theme), presentation(presentation),
	  measure(std::make_unique<ToolkitTextMeasurer>(theme, presentation.touch,
													presentation.textUnit))
{
	int x, y, w, h;
	target.getClipRect(&x, &y, &w, &h);
	clips.push_back({x, y, w, h});
}

SurfaceCanvas::~SurfaceCanvas()
{
	const auto &base = clips.front();
	target.setClipRect(base.x, base.y, base.w, base.h);
}

Size SurfaceCanvas::size() const { return {target.getW(), target.getH()}; }

const TextMeasurer &SurfaceCanvas::measurer() const { return *measure; }

void SurfaceCanvas::fillRect(Rect r, GAGCore::Color color)
{
	if (r.empty())
		return;
	target.drawFilledRect(r.x, r.y, r.w, r.h, color);
}

void SurfaceCanvas::strokeRect(Rect r, GAGCore::Color color)
{
	if (r.empty())
		return;
	target.drawRect(r.x, r.y, r.w, r.h, color);
}

void SurfaceCanvas::fillRounded(Rect r, int radius, GAGCore::Color color)
{
	if (r.empty())
		return;
	radius = std::min({radius, r.w / 2, r.h / 2});
	if (radius <= 0)
	{
		fillRect(r, color);
		return;
	}
	target.drawFilledRect(r.x, r.y + radius, r.w, r.h - 2 * radius, color);
	for (int row = 0; row < radius; ++row)
	{
		const float dy = radius - row - 0.5f;
		const int inset = radius - int(std::sqrt(float(radius * radius) - dy * dy));
		target.drawFilledRect(r.x + inset, r.y + row, r.w - 2 * inset, 1, color);
		target.drawFilledRect(r.x + inset, r.bottom() - row - 1, r.w - 2 * inset, 1, color);
	}
}

void SurfaceCanvas::line(Point a, Point b, GAGCore::Color color)
{
	target.drawLine(a.x, a.y, b.x, b.y, color);
}

void SurfaceCanvas::text(Point at, FontRole role, const std::string &value, GAGCore::Color color)
{
	if (value.empty())
		return;
	auto *font = static_cast<ToolkitTextMeasurer &>(*measure).font(role);
	if (!font)
		return;
	font->pushStyle(GAGCore::Font::Style(GAGCore::Font::STYLE_NORMAL, color));
	const double scale = presentation.textUnit;
	auto *context = dynamic_cast<GAGCore::GraphicContext *>(&target);
	if (context && std::abs(scale - 1) > 1e-6)
	{
		const auto current = clips.back();
		SDL_Rect bounds{current.x, current.y, current.w, current.h};
		{
            GAGCore::UITransformScope pass(*context, float(scale), float(at.x), float(at.y), &bounds);
            target.drawString(0, 0, font, value);
        }
		applyClip();
	}
	else
		target.drawString(at.x, at.y, font, value);
	font->popStyle();
}

void SurfaceCanvas::applyClip()
{
	const auto &c = clips.back();
	target.setClipRect(c.x, c.y, c.w, c.h);
}

void SurfaceCanvas::pushClip(Rect rect)
{
	clips.push_back(clips.back().intersect(rect));
	applyClip();
}

void SurfaceCanvas::popClip()
{
	if (clips.size() > 1)
		clips.pop_back();
	applyClip();
}

Rect SurfaceCanvas::clip() const { return clips.back(); }

void SurfaceCanvas::drawSurface(Rect d, GAGCore::DrawableSurface *surface, unsigned char alpha)
{
	if (!surface || d.empty())
		return;
	if (d.w == surface->getW() && d.h == surface->getH())
		target.drawSurface(d.x, d.y, surface, alpha);
	else
		target.drawSurface(d.x, d.y, d.w, d.h, surface, alpha);
}

void SurfaceCanvas::drawIcon(Rect destination, const IconAsset &asset, GAGCore::Color color)
{
	if (destination.empty() || !asset.available())
		return;
	auto *context = dynamic_cast<GAGCore::GraphicContext *>(&target);
	const double rasterScale = context ? context->getRasterScale() : 1;
	const int required =
		int(std::ceil(std::max(destination.w, destination.h) * std::max(1.0, rasterScale)));
	const IconAsset::Raster *chosen = &asset.rasters.back();
	for (const auto &raster : asset.rasters)
		if (raster.pixels >= required)
		{
			chosen = &raster;
			break;
		}
	if (!chosen->surface)
		return;
	const std::uint32_t rgba = (std::uint32_t(color.r) << 24) | (std::uint32_t(color.g) << 16) |
							   (std::uint32_t(color.b) << 8) | color.a;
	const auto key = std::make_pair(chosen->pixels, rgba);
	auto found = asset.colours.find(key);
	if (found == asset.colours.end())
	{
		SDL_Surface *mask =
			SDL_ConvertSurface(chosen->surface->getSDLSurface(), SDL_PIXELFORMAT_RGBA32);
		if (!mask)
			return;
		if (!SDL_LockSurface(mask))
		{
			SDL_DestroySurface(mask);
			return;
		}
		for (int y = 0; y < mask->h; ++y)
		{
			auto *row =
				reinterpret_cast<Uint32 *>(static_cast<Uint8 *>(mask->pixels) + y * mask->pitch);
			for (int x = 0; x < mask->w; ++x)
			{
				Uint8 r, g, b, a;
				SDL_GetRGBA(row[x], SDL_GetPixelFormatDetails(mask->format), SDL_GetSurfacePalette(mask), &r, &g, &b, &a);
				row[x] = SDL_MapSurfaceRGBA(mask, color.r, color.g, color.b,
									 Uint8(unsigned(a) * color.a / 255));
			}
		}
		SDL_UnlockSurface(mask);
		SDL_SetSurfaceBlendMode(mask, SDL_BLENDMODE_BLEND);
		auto tinted = std::make_shared<GAGCore::DrawableSurface>(mask);
		SDL_DestroySurface(mask);
		if (asset.colours.size() >= 64)
			asset.colours.clear();
		found = asset.colours.emplace(key, std::move(tinted)).first;
	}
	drawSurface(destination, found->second.get(), 255);
}

void SurfaceCanvas::drawSprite(Point at, GAGCore::Sprite *sprite, int frame)
{
	if (!sprite || frame < 0 || frame >= sprite->getFrameCount())
		return;
	target.drawSprite(at.x, at.y, sprite, unsigned(frame));
}

void SurfaceCanvas::transformed(double scale, Point origin, Rect bounds,
								const std::function<void()> &paint)
{
	auto *context = dynamic_cast<GAGCore::GraphicContext *>(&target);
	const auto area = clips.back().intersect(bounds);
	if (context)
	{
		SDL_Rect limit{area.x, area.y, area.w, area.h};
		{
            GAGCore::UITransformScope pass(*context, float(scale), float(origin.x), float(origin.y), &limit);
            paint();
        }
		applyClip();
	}
	else
	{
		pushClip(bounds);
		paint();
		popClip();
	}
}
} // namespace GAGGUI::ui
