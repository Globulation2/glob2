// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include "GraphicContextPrivate.h"
#include <HighResolutionPolicy.h>
#include <Toolkit.h>
#include <SurfaceRaster.h>
#include <FileManager.h>
#include <algorithm>
#include <assert.h>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <valarray>
#include <cstring>
#include <vector>

namespace GAGCore
{
	void DrawableSurface::drawCircle(int x, int y, int radius, const Color& _color)
	{
		thawPixels();
		// we want to modify the color
		Color color = _color;

		// clip
		if ((x+radius < clipRect.x) || (x-radius >= clipRect.x+clipRect.w) || (y+radius < clipRect.y) || (y-radius >= clipRect.y+clipRect.h))
			return;

		// draw
		int dx, dy, d;
		int rdx, rdy;
		int i;
		color.a >>= 2;
		for (i=0; i<3; i++)
		{
			dx = 0;
			dy = (radius<<1) + i;
			d = 0;

			do
			{
				rdx = (dx>>1);
				rdy = (dy>>1);
				drawPixel(x+rdx, y+rdy, color);
				drawPixel(x+rdx, y-rdy, color);
				drawPixel(x-rdx, y+rdy, color);
				drawPixel(x-rdx, y-rdy, color);
				drawPixel(x+rdy, y+rdx, color);
				drawPixel(x+rdy, y-rdx, color);
				drawPixel(x-rdy, y+rdx, color);
				drawPixel(x-rdy, y-rdx, color);
				dx++;
				if (d >= 0)
				{
					dy--;
					d += ((dx-dy)<<1)+2;
				}
				else
				{
					d += (dx<<1) +1;
				}
			}
			while (dx <= dy);
		}
	}

	void DrawableSurface::drawCircle(float x, float y, float radius, const Color& color)
	{
		thawPixels();
		drawCircle(static_cast<int>(x), static_cast<int>(y), static_cast<int>(radius), color);
	}

	// Uint8 (r, g, b, a) compat overloads
	void DrawableSurface::drawCircle(int x, int y, int radius, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
	{
		thawPixels();
		drawCircle(x, y, radius, Color(r, g, b, a));
	}
	void DrawableSurface::drawVertLine(int x, int y, int l, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
	{
		thawPixels();
		prepareDraw();
		 _drawVertLine(x, y, l, Color(r, g, b, a));
	}
	void DrawableSurface::drawHorzLine(int x, int y, int l, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
	{
		thawPixels();
		prepareDraw();
		_drawHorzLine(x, y, l, Color(r, g, b, a));
	}
	void DrawableSurface::drawLine(int x1, int y1, int x2, int y2, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
	{
		thawPixels();
		drawLine(x1, y1, x2, y2, Color(r, g, b, a));
	}

	void DrawableSurface::drawSurface(int x, int y, DrawableSurface *surface, Uint8 alpha)
	{
		thawPixels();
		drawSurface(x, y, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void DrawableSurface::drawSurface(float x, float y, DrawableSurface *surface, Uint8 alpha)
	{
		thawPixels();
		drawSurface(x, y, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void DrawableSurface::drawSurface(int x, int y, int w, int h, DrawableSurface *surface, Uint8 alpha)
	{
		thawPixels();
		drawSurface(x, y, w, h, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void DrawableSurface::drawSurface(float x, float y, float w, float h, DrawableSurface *surface, Uint8 alpha)
	{
		thawPixels();
		drawSurface(x, y, w, h, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void DrawableSurface::drawSurface(int x, int y, DrawableSurface *surface, int sx, int sy, int sw, int sh, Uint8 alpha)
	{
		thawPixels();
		prepareDraw();
		if (surface == _gc && _gc->nativeSoftware)
		{
			_gc->renderer->flush();
			SDL_Rect source{int(double(sx)*surface->sdlsurface->w/surface->getW()),
				int(double(sy)*surface->sdlsurface->h/surface->getH()),
				int(double(sw)*surface->sdlsurface->w/surface->getW()),
				int(double(sh)*surface->sdlsurface->h/surface->getH())};
			SDL_Rect dest{x,y,sw,sh};
			SDL_SetSurfaceBlendMode(surface->sdlsurface, alpha==Color::ALPHA_OPAQUE ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
			SDL_SetSurfaceAlphaMod(surface->sdlsurface,alpha);
			SDL_BlitSurfaceScaled(surface->sdlsurface, &source, sdlsurface, &dest, SDL_SCALEMODE_NEAREST);
			SDL_SetSurfaceAlphaMod(surface->sdlsurface,255);
			markPixelsChanged();
			return;
		}
		if (alpha == Color::ALPHA_OPAQUE)
		{
			#ifdef HAVE_OPENGL
			if ((surface == _gc) && (_gc->getOptionFlags() & GraphicContext::USEGPU))
			{
				if ((x == 0) && (y == 0) && (sdlsurface->w == sw) && (sdlsurface->h == sh))
				{
					// Capture only the game viewport: including letterbox bars would
					// squeeze screenshots and captured screen backgrounds. Average each
					// logical pixel's block of drawable pixels so thin lines survive.
					GLint viewport[4];
					glGetIntegerv(GL_VIEWPORT, viewport);
					const int fbW = viewport[2], fbH = viewport[3];
					std::valarray<unsigned char> tempPixels(4*fbW*fbH);
					#if SDL_BYTEORDER == SDL_BIG_ENDIAN || defined(GLOB2_WEBGL2)
					glReadPixels(viewport[0], viewport[1], fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, &tempPixels[0]);
					#else
					glReadPixels(viewport[0], viewport[1], fbW, fbH, GL_BGRA, GL_UNSIGNED_BYTE, &tempPixels[0]);
					#endif
#ifdef GLOB2_WEBGL2
                    // WebGL readback is RGBA; the retained software surface is BGRA.
                    for (size_t pixel = 0; pixel < tempPixels.size(); pixel += 4)
                        std::swap(tempPixels[pixel], tempPixels[pixel + 2]);
#endif
					if (fbW == sw && fbH == sh)
					{
						// same size: plain row copy, flipping GL's bottom-up rows
						for (int y = 0; y<sh; y++)
						{
							unsigned *destPtr = &(((unsigned *)sdlsurface->pixels)[y*sw]);
							const unsigned char *src = &tempPixels[4*(sh-1-y)*sw];
							#if SDL_BYTEORDER == SDL_BIG_ENDIAN
							for (int x = 0; x<sw; x++, src += 4)
							{
								unsigned char *dest = reinterpret_cast<unsigned char *>(destPtr++);
								dest[0] = src[3]; dest[1] = src[0]; dest[2] = src[1]; dest[3] = src[2];
							}
							#else
							memcpy(destPtr, src, 4*sw);
							#endif
						}
					}
					else
					for (int y = 0; y<sh; y++)
					{
						// GL rows run bottom-up, so logical row y covers window rows [y0, y1[ from the top
						const int y0 = std::min(fbH-1, fbH - ((y+1)*fbH)/sh);
						const int y1 = std::max(y0+1, fbH - (y*fbH)/sh);
						unsigned *destPtr = &(((unsigned *)sdlsurface->pixels)[y*sw]);
						for (int x = 0; x<sw; x++)
						{
							const int x0 = (x*fbW)/sw;
							const int x1 = std::max(x0+1, ((x+1)*fbW)/sw);
							unsigned sum[4] = {0, 0, 0, 0};
							for (int fy = y0; fy<y1; fy++)
								for (int fx = x0; fx<x1; fx++)
									for (int c = 0; c<4; c++)
										sum[c] += tempPixels[4*(fy*fbW+fx)+c];
							const unsigned n = (y1-y0)*(x1-x0);
							unsigned char *dest = reinterpret_cast<unsigned char *>(destPtr++);
							#if SDL_BYTEORDER == SDL_BIG_ENDIAN
							// RGBA bytes read back to ARGB
							dest[0] = sum[3]/n; dest[1] = sum[0]/n; dest[2] = sum[1]/n; dest[3] = sum[2]/n;
							#else
							for (int c = 0; c<4; c++)
								dest[c] = sum[c]/n;
							#endif
						}
					}
				}
				else
				{
					std::cerr << "Partial blitting to from framebuffer in GL is forbidden" << std::endl;
					assert(false);
				}
			}
			else
			{
			#endif // HAVE_OPENGL
				// SDL handles native copies; verified opacity avoids unnecessary blending.
				SDL_Rect sr, dr;
				sr.x = static_cast<Sint16>(sx);
				sr.y = static_cast<Sint16>(sy);
				sr.w = static_cast<Uint16>(sw);
				sr.h = static_cast<Uint16>(sh);
				dr.x = static_cast<Sint16>(x);
				dr.y = static_cast<Sint16>(y);
				dr.w = static_cast<Uint16>(sw);
				dr.h = static_cast<Uint16>(sh);
				SurfaceRaster::blit(sdlsurface, surface->sdlsurface, sr, dr, alpha, surface->hasOpaquePixels(), SurfaceRaster::BlitBlend::Native);
			#ifdef HAVE_OPENGL
			}
			#endif // HAVE_OPENGL
		}
		else
		{
			if ((surface == _gc) && (_gc->getOptionFlags() & GraphicContext::USEGPU))
			{
				std::cerr << "Blitting with alphablending from framebuffer in GL is forbidden" << std::endl;
				assert(false);
			}

			// check we assume the source rect is within the source surface
			assert((sx >= 0) && (sx < surface->getW()));
			assert((sy >= 0) && (sy < surface->getH()));
			assert((sw > 0) && (sx + sw <= surface->getW()));
			assert((sh > 0) && (sy + sh <= surface->getH()));

            SurfaceRaster::blit(sdlsurface, surface->sdlsurface, SDL_Rect{sx, sy, sw, sh},
                SDL_Rect{x, y, sw, sh}, alpha, false, SurfaceRaster::BlitBlend::Native);
		}
		markPixelsChanged();
	}

	void DrawableSurface::drawSurface(float x, float y, DrawableSurface *surface, int sx, int sy, int sw, int sh, Uint8 alpha)
	{
		thawPixels();
		drawSurface(static_cast<int>(x), static_cast<int>(y), surface, sx, sy, sw, sh, alpha);
	}

	void DrawableSurface::drawSurface(int x, int y, int w, int h, DrawableSurface *surface, int sx, int sy, int sw, int sh,  Uint8 alpha)
	{
		thawPixels();
		prepareDraw();
		if ((w <= 0) || (h <= 0) || (sw <= 0) || (sh <= 0))
			return;
		if ((w == sw) && (h == sh))
		{
			drawSurface(x, y, surface, sx, sy, sw, sh, alpha);
			return;
		}
		// Sample nearest pixel centers before clipping, preserving the source
        // mapping at fractional sizes. The raster operation restores SDL state.
		SDL_Rect sr = {sx, sy, sw, sh};
		SDL_Rect dr = {x, y, w, h};
        SurfaceRaster::blit(sdlsurface, surface->sdlsurface, sr, dr, alpha, false, SurfaceRaster::BlitBlend::Surface);
		markPixelsChanged();
	}

	void DrawableSurface::drawSurface(float x, float y, float w, float h, DrawableSurface *surface, int sx, int sy, int sw, int sh, Uint8 alpha)
	{
		thawPixels();
		drawSurface(static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), surface, sx, sy, sw, sh, alpha);
	}

	void DrawableSurface::drawSprite(int x, int y, Sprite *sprite, unsigned index,  Uint8 alpha)
	{
		thawPixels();
		drawSprite(static_cast<float>(x), static_cast<float>(y), sprite, index, alpha);
	}

	// Team-colour shader: one quad combining the base and team layers, with no
	// recoloured copy of the team layer in memory or on the GPU. Units reach it
	// from the world and from UI previews, and pick native or HD per
	// blockHasCompleteHD (one resolution throughout an action); other sprites
	// with a team layer (buildings) draw HD only once every layer is HD. Both
	// draw native whenever the HD sprite policy does. The quad always has the
	// sprite's logical size: HD only adds sampling density. False, drawing nothing, when the frame has no team layer or the
	// shader is unavailable (software renderer, or a compile or link failure);
	// the caller then draws the layers separately.
	bool DrawableSurface::drawTeamShaderSprite(float x, float y, float w, float h, Sprite *sprite, unsigned index, Uint8 alpha)
	{
		thawPixels();
		if (this != _gc || !(_gc->getOptionFlags() & GraphicContext::USEGPU) || !_gc->hasUnitShader())
			return false;
		DrawableSurface *base, *team;
		const bool shown = Sprite::highResolutionShown();
		if (sprite->dynamicTeamColor)
		{
			const bool useHD = shown && sprite->blockHasCompleteHD(index)
				&& (sprite->experimentImages[index] || sprite->experimentRotated[index]);
			base = useHD ? sprite->experimentImages[index] : sprite->images[index];
			team = useHD
				? (sprite->experimentRotated[index] ? sprite->experimentRotated[index]->orig : nullptr)
				: (sprite->rotated[index] ? sprite->rotated[index]->orig : nullptr);
		}
		else
		{
			const auto *nativeTeam = sprite->rotated[index];
			const auto *hdTeam = index < sprite->experimentRotated.size() ? sprite->experimentRotated[index] : nullptr;
			auto *hdBase = index < sprite->experimentImages.size() ? sprite->experimentImages[index] : nullptr;
			if (!hdTeam && !nativeTeam) return false;
			const bool hd = HighResolutionPolicy::frameDrawsHighResolution(shown, sprite->images[index], nativeTeam,
				hdBase, hdTeam);
			base = hd ? hdBase : sprite->images[index];
			team = hd ? (hdTeam ? hdTeam->orig : nullptr) : (nativeTeam ? nativeTeam->orig : nullptr);
			if (!team) return false;
		}
		return _gc->drawTeamColoredQuad(base, team, x, y, w, h, alpha, sprite->teamHueShiftDegrees());
	}

	bool DrawableSurface::drawDeviceTeamLayer(float x, float y, float w, float h, Sprite *sprite, unsigned index,
	                                          bool experiment, Uint8 alpha)
	{
		thawPixels();
		if (this != _gc || !_gc->hasDeviceTeamColor())
			return false;
		// The layer prepareDrawSurface would recolour, uncoloured: the shader
		// applies the hue, so no team-coloured copy is made or cached.
		DrawableSurface *team = nullptr;
		if (experiment && index < sprite->experimentRotated.size() && sprite->experimentRotated[index] &&
		    sprite->experimentRotated[index]->orig->hasPixels())
			team = sprite->experimentRotated[index]->orig;
		else if (sprite->rotated[index])
			team = sprite->rotated[index]->orig;
		if (!team)
			return true;
		if (w < 0)
		{
			w = static_cast<float>(team->getW());
			h = static_cast<float>(team->getH());
		}
		return _gc->drawTeamColorSurface(x, y, w, h, team, sprite->teamHueShiftDegrees(), alpha);
	}

	bool DrawableSurface::drawHighResolution(float x, float y, float w, float h, Sprite *sprite, unsigned index,
	                                         Uint8 alpha)
	{
		thawPixels();
		if (this != _gc)
			return false;
		// A released frame lives only in the renderer's texture (portable) or
		// the device's retained snapshot: another pass (a capture's offscreen
		// pass) draws the native frame instead.
		if (index < sprite->experimentImages.size() && sprite->experimentImages[index] &&
			!sprite->experimentImages[index]->hasPixels())
		{
			const auto *hd = sprite->experimentImages[index];
			const bool held = (hd->portableReleased() && _gc->renderer == _gc->portableRenderer.get()) ||
				(hd->deviceReleased() && _gc->renderer && _gc->renderer == _gc->deviceRenderer.get());
			if (!held) return false;
		}
		if (!sprite->highResolutionDrawable(index))
			return false;
		if (auto *surface = sprite->prepareDrawSurface(index, false, true))
		{
			drawSurface(x, y, w, h, surface, alpha);
			// Uploaded now: the texture can hold the only copy.
			sprite->releaseDrawnHighResolution(index);
		}
		// A device with the team-colour material samples the HD team layer
		// itself; elsewhere a recoloured copy draws.
		if (sprite->rotated[index] && drawDeviceTeamLayer(x, y, w, h, sprite, index, true, alpha))
			return true;
		if (auto *surface = sprite->prepareDrawSurface(index, true, true))
		{
			drawSurface(x, y, w, h, surface, alpha);
			sprite->releaseDrawnTeamColor(index);
		}
		return true;
	}

	namespace
	{
		// Team-coloured building frames leave nearest-sampling ties unbiased
		// while they draw (GraphicContext::nearestTiesUnbiased).
		struct NearestTieScope
		{
			GraphicContext *context = nullptr;
			bool previous = false;
			NearestTieScope(DrawableSurface *target, GraphicContext *gc, bool building)
			{
				if (target != gc || !building)
					return;
				context = gc;
				previous = gc->exchangeNearestTiesUnbiased(true);
			}
			~NearestTieScope()
			{
				if (context)
					context->exchangeNearestTiesUnbiased(previous);
			}
		};
	}

	void DrawableSurface::drawSprite(float x, float y, Sprite *sprite, unsigned index,  Uint8 alpha)
	{
		thawPixels();
		// check bounds
		assert(sprite);
		if (!sprite->checkBound(index))
			return;
		const bool gpuActive = this == _gc && (_gc->getOptionFlags() & GraphicContext::USEGPU);
		if (drawTeamShaderSprite(x, y, static_cast<float>(sprite->getW(index)),
		                         static_cast<float>(sprite->getH(index)), sprite, index, alpha))
			return;
		if (drawHighResolution(x, y, static_cast<float>(sprite->getW(index)),
		                               static_cast<float>(sprite->getH(index)), sprite, index, alpha))
			return;

		const bool wantsHDRoute = Sprite::highResolutionShown() &&
			(sprite->highResolutionAtlas || sprite->experimentImages[index] || sprite->experimentRotated[index]);
		// A dynamicTeamColor sprite (unit) with an incomplete HD block must not
		// take the per-frame HD routing below: that could mix HD and native
		// resolutions across poses in one action. Falling through renders native.
		if (gpuActive && wantsHDRoute && (!sprite->dynamicTeamColor || sprite->blockHasCompleteHD(index)))
		{
			drawSprite(x, y, static_cast<float>(sprite->getW(index)), static_cast<float>(sprite->getH(index)), sprite, index, alpha);
			return;
		}

		// Plain fallback: native only. Reached by the software renderer, by a
		// shader-unavailable GPU without an HD counterpart to fall back to via
		// the sized overload above, and by every sprite with no team layer.
		NearestTieScope tie(this, _gc, sprite->rotated[index] && !sprite->dynamicTeamColor);
		if (sprite->images[index])
			drawSurface(x, y, sprite->images[index], alpha);
		if (sprite->rotated[index] && !drawDeviceTeamLayer(x, y, -1, -1, sprite, index, false, alpha))
			drawSurface(x, y, sprite->getRotatedSurface(index), alpha);
	}

	void DrawableSurface::drawSprite(int x, int y, int w, int h, Sprite *sprite, unsigned index, Uint8 alpha)
	{
		thawPixels();
		// check bounds
		assert(sprite);
		if (!sprite->checkBound(index))
			return;

		if (drawTeamShaderSprite(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
		                         static_cast<float>(h), sprite, index, alpha))
			return;
		if (drawHighResolution(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
		                               static_cast<float>(h), sprite, index, alpha))
			return;
		// Legacy GL draws HD layers only where the HD sprite policy shows them.
		bool experiment = this == _gc && (_gc->getOptionFlags() & GraphicContext::USEGPU) &&
			Sprite::highResolutionShown();
		NearestTieScope tie(this, _gc, sprite->rotated[index] && !sprite->dynamicTeamColor);
		if (auto surface = sprite->prepareDrawSurface(index, false, experiment))
			drawSurface(x, y, w, h, surface, alpha);
		// The team layer draws into the exact same destination box as the base
		// layer above, regardless of the HD/native texture's own pixel size --
		// drawSurface always stretches a surface's content to fit (x,y,w,h).
		if (drawDeviceTeamLayer(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
		                        static_cast<float>(h), sprite, index, experiment, alpha))
			return;
		if (auto surface = sprite->prepareDrawSurface(index, true, experiment))
			drawSurface(x, y, w, h, surface, alpha);
	}

	void DrawableSurface::drawSprite(float x, float y, float w, float h, Sprite *sprite, unsigned index, Uint8 alpha)
	{
		thawPixels();
		// check bounds
		assert(sprite);
		if (!sprite->checkBound(index))
			return;

		if (drawTeamShaderSprite(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
		                         static_cast<float>(h), sprite, index, alpha))
			return;
		if (drawHighResolution(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w),
		                               static_cast<float>(h), sprite, index, alpha))
			return;
		// Legacy GL draws HD layers only where the HD sprite policy shows them.
		bool experiment = this == _gc && (_gc->getOptionFlags() & GraphicContext::USEGPU) &&
			Sprite::highResolutionShown();
		NearestTieScope tie(this, _gc, sprite->rotated[index] && !sprite->dynamicTeamColor);
		if (auto surface = sprite->prepareDrawSurface(index, false, experiment))
			drawSurface(x, y, w, h, surface, alpha);
		if (drawDeviceTeamLayer(x, y, w, h, sprite, index, experiment, alpha))
			return;
		if (auto surface = sprite->prepareDrawSurface(index, true, experiment))
			drawSurface(x, y, w, h, surface, alpha);
	}

	void DrawableSurface::drawString(int x, int y, Font *font, const std::string &msg, int w, Uint8 alpha)
	{
		thawPixels();
		std::string output(msg);
		std::string::size_type pos = output.find('\n', 0);
		if(pos != std::string::npos)
			output = output.substr(0, pos);

		pos = output.find('\r', 0);
		if(pos != std::string::npos)
			output = output.substr(0, pos);

		font->drawString(this, x, y, w, output, alpha);

		///////////// The following code is for translation text shots ////////////
		if(!translationPicturesDirectory.empty())
		{
			for(std::map<std::string, std::string>::iterator i=texts.begin(); i!=texts.end(); ++i)
			{
				if(output.find(i->first)!=std::string::npos)
				{
					int width=font->getStringWidth(i->first.c_str());
					int height=font->getStringHeight(i->first.c_str());
					int startx=font->getStringWidth(output.substr(0, output.find(i->first)).c_str());
					drawSquares.push_back(std::make_tuple(SRectangle(x+startx, y, width, height), i->second, this));
					wroteTexts.insert(i->second);
					texts.erase(i);
					break;
				}
			}
		}
	}

	void DrawableSurface::drawString(float x, float y, Font *font, const std::string &msg, float w, Uint8 alpha)
	{
		thawPixels();
		std::string output(msg);
		std::string::size_type pos = output.find('\n', 0);
		if(pos != std::string::npos)
			output = output.substr(0, pos);

		pos = output.find('\r', 0);
		if(pos != std::string::npos)
			output = output.substr(0, pos);

		///////////// The following code is for translation text shots ////////////
		if(!translationPicturesDirectory.empty())
		{
			for(std::map<std::string, std::string>::iterator i=texts.begin(); i!=texts.end(); ++i)
			{
				if(output.find(i->first)!=std::string::npos)
				{
					int width=font->getStringWidth(i->first.c_str());
					int height=font->getStringHeight(i->first.c_str());
					int startx=font->getStringWidth(output.substr(0, output.find(i->first)).c_str());
					drawSquares.push_back(std::make_tuple(SRectangle(int(x+startx), int(y), width, height), i->second, this));
					wroteTexts.insert(i->second);
					texts.erase(i);
					break;
				}
			}
		}
		font->drawString(this, x, y, w, output, alpha);

	}

	void DrawableSurface::drawAlphaMap(std::span<const float> map, int mapW, int mapH, int x, int y, int cellW, int cellH, const Color &color)
	{
		thawPixels();
		assert(mapW * mapH <= static_cast<int>(map.size()));

		for (int dy=0; dy < mapH-1; dy++)
			for (int dx=0; dx < mapW-1; dx++)
				drawFilledRect(x + dx * cellW, y + dy * cellH, cellW, cellH, color.applyMultiplyAlpha((Uint8)(255.0f * map[mapW * dy + dx])));
	}

	void DrawableSurface::drawAlphaMap(std::span<const unsigned char> map, int mapW, int mapH, int x, int y, int cellW, int cellH, const Color &color)
	{
		thawPixels();
		assert(mapW * mapH <= static_cast<int>(map.size()));

		for (int dy=0; dy < mapH-1; dy++)
			for (int dx=0; dx < mapW-1; dx++)
				drawFilledRect(x + dx * cellW, y + dy * cellH, cellW, cellH, color.applyMultiplyAlpha(map[mapW * dy + dx]));
	}

	// compat
	void DrawableSurface::drawString(int x, int y, Font *font, int i)
	{
		thawPixels();
		std::stringstream str;
		str << i;
		this->drawString(x, y, font, str.str());
	}

	//This code is for the text shot code
	std::map<std::string, std::string> DrawableSurface::texts;
	std::set<std::string> DrawableSurface::wroteTexts;
	std::vector<std::tuple<DrawableSurface::SRectangle, std::string, GAGCore::DrawableSurface*> > DrawableSurface::drawSquares;
	std::string DrawableSurface::translationPicturesDirectory;

	void DrawableSurface::flushTextPictures()
	{
		using namespace GAGCore;
		for(std::vector<std::tuple<SRectangle, std::string, DrawableSurface*> >::iterator i=drawSquares.begin(); i!=drawSquares.end();)
		{
			DrawableSurface toPrint(std::get<2>(*i)->getW(), std::get<2>(*i)->getH());
			toPrint.drawSurface(0, 0, std::get<2>(*i));
			int x=std::get<0>(*i).x;
			int y=std::get<0>(*i).y;
			int width=std::get<0>(*i).w;
			int height=std::get<0>(*i).h;

			toPrint.drawRect(x-2, y-2, width+4, height+4, Color(255, 126, 21));
			toPrint.drawRect(x-3, y-3, width+6, height+6, Color(255, 126, 21));
			toPrint.drawCircle(x+width/2, y+height/2, std::max(width+4, height+4)/2+4, Color(255, 126, 21));
			toPrint.drawCircle(x+width/2, y+height/2, std::max(width+4, height+4)/2+5, Color(255, 126, 21));
			toPrint.drawCircle(x+width/2, y+height/2, std::max(width+4, height+4)/2+6, Color(255, 126, 21));

			// Print it using virtual filesystem
			for (size_t i2 = 0; i2 < Toolkit::getFileManager()->getDirCount(); i2++)
			{
				std::string fullFileName = translationPicturesDirectory + DIR_SEPARATOR_S + "text-" + std::get<1>(*i);
				if (SDL_SaveBMP(toPrint.sdlsurface, (fullFileName+".bmp").c_str()))
				{
					break;
				}
			}
			i=drawSquares.erase(i);
		}
	}

	void DrawableSurface::printFinishingText()
	{
		if(!texts.empty())
			std::cout<<"The following requested translation texts where never drawn to the screen, or too mangled to be detected:"<<std::endl;
		for(std::map<std::string, std::string>::iterator i=texts.begin(); i!=texts.end(); ++i)
		{
			std::cout<<"\t"<<i->second<<std::endl;
		}
	}

	// Font

	std::vector<std::size_t> Font::getStringClusterEnds(const std::string &text)
	{
		std::vector<std::size_t> ends;
		for (std::size_t at = 0; at < text.size();)
		{
			++at;
			while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) ++at;
			ends.push_back(at);
		}
		return ends;
	}

	int Font::getStringWidth(const int i)
	{
		std::ostringstream temp;
		temp << i;
		return getStringWidth(temp.str());
	}

	int Font::getStringWidth(const std::string string, int len)
	{
		std::string temp;
		temp.append(string.c_str(), len);
		return getStringWidth(temp);
	}

	int Font::getStringHeight(const std::string string, int len)
	{
		std::string temp;
		temp.append(string.c_str(), len);
		return getStringHeight(temp);
	}

	int Font::getStringHeight(const int i)
	{
		std::ostringstream temp;
		temp << i;
		return getStringHeight(temp.str());
	}
}
