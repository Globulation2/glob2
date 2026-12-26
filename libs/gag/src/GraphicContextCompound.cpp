// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include "GraphicContextPrivate.h"
#include <SpriteDrawBatch.h>
#include <RenderBackend.h>
#include <RenderDevice.h>
#ifdef HAVE_OPENGL
#include <AlphaMapRender.h>
#endif
#include <assert.h>
#include <valarray>
#include <vector>
#include <array>
#include <algorithm>
#include <exception>
#include <stdexcept>

namespace GAGCore
{
namespace
{
// Admits one draw's texture in its surface's device budget class.
struct BudgetClassScope
{
    RenderBackend &backend;
    BudgetClassScope(RenderBackend &backend, TextureDescriptor::BudgetClass budget) : backend(backend)
    {
        backend.textureBudgetClass(budget);
    }
    ~BudgetClassScope() { backend.textureBudgetClass(TextureDescriptor::BudgetClass::General); }
    BudgetClassScope(const BudgetClassScope &) = delete;
    BudgetClassScope &operator=(const BudgetClassScope &) = delete;
};
template<class Alpha>
void recordAlphaMap(RenderBackend &backend, std::span<const Alpha> map,
                    int mapW, int mapH, int x, int y, int cellW, int cellH,
                    const Color &color, float divisor)
{
    if (mapW < 2 || mapH < 2 || size_t(mapW)*size_t(mapH) > map.size()) return;
    // Keep complete cell fans in painter order. A bounded chunk replaces one
    // packet/allocation per cell without changing interpolation or coverage.
    constexpr size_t chunkVertices = 4092; // 341 complete twelve-vertex fans.
    std::vector<SDL_Vertex> batch;
    batch.reserve(chunkVertices);
    auto vertex = [&](float px, float py, float alpha) {
        return SDL_Vertex{{px,py},{color.r/255.0f,color.g/255.0f,color.b/255.0f,
            std::clamp(alpha,0.0f,1.0f)},{0,0}};
    };
    for (int j=0;j<mapH-1;++j) for (int i=0;i<mapW-1;++i) {
        const float a=map[j*mapW+i]/divisor, b=map[j*mapW+i+1]/divisor;
        const float c=map[(j+1)*mapW+i+1]/divisor, d=map[(j+1)*mapW+i]/divisor;
        const float left=x+i*cellW, top=y+j*cellH, right=left+cellW, bottom=top+cellH;
        const auto va=vertex(left,top,a), vb=vertex(right,top,b);
        const auto vc=vertex(right,bottom,c), vd=vertex(left,bottom,d);
        const auto center=vertex((left+right)/2,(top+bottom)/2,(a+b+c+d)/4);
        const SDL_Vertex fan[]={center,va,vb,center,vb,vc,center,vc,vd,center,vd,va};
        batch.insert(batch.end(),std::begin(fan),std::end(fan));
        if (batch.size()==chunkVertices) {backend.triangles(batch);batch.clear();}
    }
    if (!batch.empty()) backend.triangles(batch);
}
// The portable renderer draws an alpha map as one small texture of its
// lattice, stretched with linear filtering so each texel centre lands on its
// lattice point. One upload and one quad replace four triangles per cell.
void drawAlphaMapTexture(RenderBackend &backend, std::span<const unsigned char> map, int mapW, int mapH,
                         int x, int y, int cellW, int cellH, const Color &color)
{
    struct Slot
    {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> pixels{nullptr, SDL_DestroySurface};
        Uint32 rgb = 0;
        std::uint64_t used = 0;
    };
    static Slot slots[4];
    static std::uint64_t clock = 0, revision = 0;
    const Uint32 rgb = Uint32(color.r) << 16 | Uint32(color.g) << 8 | color.b;
    Slot *slot = nullptr;
    for (auto &candidate : slots)
        if (candidate.pixels && candidate.rgb == rgb)
            slot = &candidate;
    if (!slot)
        slot = &*std::min_element(std::begin(slots), std::end(slots),
                                  [](const Slot &a, const Slot &b) { return a.used < b.used; });
    slot->used = ++clock;
    slot->rgb = rgb;
    if (!slot->pixels || slot->pixels->w != mapW || slot->pixels->h != mapH)
    {
        slot->pixels.reset(SDL_CreateSurface(mapW, mapH, SDL_PIXELFORMAT_ARGB8888));
        if (!slot->pixels) throw std::bad_alloc();
    }
    for (int j = 0; j < mapH; ++j)
    {
        auto *row = reinterpret_cast<Uint32 *>(static_cast<Uint8 *>(slot->pixels->pixels) + j * slot->pixels->pitch);
        for (int i = 0; i < mapW; ++i)
            row[i] = Uint32(map[size_t(j) * mapW + i]) << 24 | rgb;
    }
    backend.blitLinear(slot, slot->pixels.get(), ++revision, SDL_Rect{0, 0, mapW, mapH},
                       SDL_FRect{x - cellW * .5f, y - cellH * .5f, float(mapW * cellW), float(mapH * cellH)}, 255);
}
struct SpriteBatchState
{
	static constexpr size_t maxQuads = 4096;
	static constexpr size_t maxRuns = 32;
	struct Bounds
	{
		float left, top, right, bottom;
		bool overlaps(const Bounds &other) const
		{
			return left < other.right && right > other.left && top < other.bottom &&
				   bottom > other.top;
		}
		void include(const Bounds &other)
		{
			left = std::min(left, other.left);
			top = std::min(top, other.top);
			right = std::max(right, other.right);
			bottom = std::max(bottom, other.bottom);
		}
	};
	struct Quad
	{
		float x, y, w, h, u0, v0, u1, v1;
		int next = -1;
	};
	struct Texture
	{
		const void *key;
		unsigned int id;
		SDL_Surface *pixels;
		std::uint64_t revision;
	};
	struct Run
	{
		Texture texture;
		Uint8 alpha;
		Bounds bounds;
		int first, last;
	};
	GraphicContext *owner = nullptr;
	RenderBackend *backend = nullptr;
	Run runs[maxRuns];
	size_t runCount = 0;
	std::vector<Quad> quads;
	std::vector<float> vertices, coordinates;
	std::vector<SDL_Vertex> portableVertices;

	void clear()
	{
		quads.clear();
		vertices.clear();
		coordinates.clear();
		portableVertices.clear();
		runCount = 0;
	}
	void discard()
	{
		clear();
		owner = nullptr;
		backend = nullptr;
	}

	void flush()
	{
		if (quads.empty())
			return;
		if (backend)
		{
			for (size_t i = 0; i < runCount; ++i)
			{
				const Run &run = runs[i];
				portableVertices.clear();
				const SDL_FColor color{1.0f, 1.0f, 1.0f, run.alpha / 255.0f};
				for (int index = run.first; index != -1; index = quads[index].next)
				{
					const Quad &q = quads[index];
					const SDL_Vertex a{{q.x, q.y}, color, {q.u0, q.v0}};
					const SDL_Vertex b{{q.x + q.w, q.y}, color, {q.u1, q.v0}};
					const SDL_Vertex c{{q.x + q.w, q.y + q.h}, color, {q.u1, q.v1}};
					const SDL_Vertex d{{q.x, q.y + q.h}, color, {q.u0, q.v1}};
					portableVertices.insert(portableVertices.end(), {a, b, c, a, c, d});
				}
				backend->triangles(portableVertices, run.texture.key, run.texture.pixels,
								   run.texture.revision);
			}
			clear();
			return;
		}
#ifdef HAVE_OPENGL
		glState.blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glState.doBlend(true);
		glState.doTexture(true);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		glEnableClientState(GL_VERTEX_ARRAY);
		glEnableClientState(GL_TEXTURE_COORD_ARRAY);
		for (size_t i = 0; i < runCount; ++i)
		{
			const Run &run = runs[i];
			vertices.clear();
			coordinates.clear();
			for (int index = run.first; index != -1; index = quads[index].next)
			{
				const Quad &q = quads[index];
				vertices.insert(vertices.end(),
								{q.x, q.y, q.x + q.w, q.y, q.x + q.w, q.y + q.h, q.x, q.y + q.h});
				coordinates.insert(coordinates.end(),
								   {q.u0, q.v0, q.u1, q.v0, q.u1, q.v1, q.u0, q.v1});
			}
			glState.setTexture(run.texture.id);
			glColor4ub(255, 255, 255, run.alpha);
			glVertexPointer(2, GL_FLOAT, 0, vertices.data());
			glTexCoordPointer(2, GL_FLOAT, 0, coordinates.data());
			glDrawArrays(GL_QUADS, 0, vertices.size() / 2);
		}
		glDisableClientState(GL_VERTEX_ARRAY);
		glDisableClientState(GL_TEXTURE_COORD_ARRAY);
#endif
		clear();
	}

	bool append(Texture texture, Uint8 alpha, float x, float y, float w, float h, float u0,
				float v0, float u1, float v1)
	{
		if (quads.size() == maxQuads)
			flush();
		const Bounds bounds{std::min(x, x + w), std::min(y, y + h), std::max(x, x + w),
							std::max(y, y + h)};
		size_t target = runCount;
		// Move a quad into an earlier texture run only if it cannot cover
		// any intervening run. Union bounds make this conservative and
		// bound the search to 32 comparisons, rather than all queued quads.
		for (size_t i = runCount; i > 0; --i)
		{
			const Run &run = runs[i - 1];
			if (run.texture.key == texture.key && run.alpha == alpha)
			{
				target = i - 1;
				break;
			}
			if (run.bounds.overlaps(bounds))
				break;
		}
		const bool newSubmission = target == runCount;
		if (newSubmission && runCount == maxRuns)
		{
			flush();
			target = 0;
		}
		const int index = static_cast<int>(quads.size());
		quads.push_back({x, y, w, h, u0, v0, u1, v1});
		if (newSubmission)
			runs[runCount++] = {texture, alpha, bounds, index, index};
		else
		{
			Run &run = runs[target];
			quads[run.last].next = index;
			run.last = index;
			run.bounds.include(bounds);
		}
		return newSubmission;
	}
};
SpriteBatchState spriteBatch;
} // namespace

SpriteDrawBatch::SpriteDrawBatch(GraphicContext *context, Sprite *sprite)
{
	bool enabled = context && context->hasPortableRenderer();
#ifdef HAVE_OPENGL
	enabled = enabled || (context && (context->getOptionFlags() & GraphicContext::USEGPU));
#endif
	// Dynamic team-color surfaces can be evicted while a frame is being
	// drawn. Keep their shader/cache path immediate, outside this batch.
	if (enabled && sprite && !sprite->isDynamicTeamColor())
	{
		if (spriteBatch.owner)
			throw std::logic_error("Sprite draw batches cannot nest");
		context->finishDrawingSprite(sprite, Color::ALPHA_OPAQUE);
		spriteBatch.quads.reserve(SpriteBatchState::maxQuads);
		if (context->hasPortableRenderer())
			spriteBatch.portableVertices.reserve(SpriteBatchState::maxQuads * 6);
		else
		{
			spriteBatch.vertices.reserve(SpriteBatchState::maxQuads * 8);
			spriteBatch.coordinates.reserve(SpriteBatchState::maxQuads * 8);
		}
		spriteBatch.owner = context;
		active = true;
	}
}

SpriteDrawBatch::~SpriteDrawBatch() noexcept(false)
{
	if (active)
	{
		try
		{
			if (std::uncaught_exceptions() == 0)
				spriteBatch.flush();
		}
		catch (...)
		{
			spriteBatch.discard();
			throw;
		}
		spriteBatch.discard();
	}
}

	void GraphicContext::drawSurface(int x, int y, DrawableSurface *surface, Uint8 alpha)
	{
		drawSurface(x, y, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void GraphicContext::drawSurface(float x, float y, DrawableSurface *surface, Uint8 alpha)
	{
		drawSurface(x, y, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void GraphicContext::drawSurface(int x, int y, int w, int h, DrawableSurface *surface, Uint8 alpha)
	{
		drawSurface(x, y, w, h, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void GraphicContext::drawSurface(float x, float y, float w, float h, DrawableSurface *surface, Uint8 alpha)
	{
		drawSurface(x, y, w, h, surface, surface->getTexX(), surface->getTexY(), surface->getW(), surface->getH(), alpha);
	}

	void GraphicContext::drawSurface(int x, int y, DrawableSurface *surface, int sx, int sy, int sw, int sh, Uint8 alpha)
	{
        if (renderer) { drawSurface(float(x),float(y),float(sw),float(sh),surface,sx,sy,sw,sh,alpha); return; }
		#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
			drawSurface(x, y, sw, sh, surface, sx, sy, sw, sh, alpha);
		else
		#endif
			DrawableSurface::drawSurface(x, y, surface, sx, sy, sw, sh, alpha);
	}

	void GraphicContext::drawSurface(float x, float y, DrawableSurface *surface, int sx, int sy, int sw, int sh, Uint8 alpha)
	{
        if (renderer) { drawSurface(float(x),float(y),float(sw),float(sh),surface,sx,sy,sw,sh,alpha); return; }
		#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
			drawSurface(x, y, static_cast<float>(sw), static_cast<float>(sh), surface, sx, sy, sw, sh, alpha);
		else
		#endif
			DrawableSurface::drawSurface(static_cast<int>(x), static_cast<int>(y), surface, sx, sy, sw, sh, alpha);
	}

	void GraphicContext::drawSurface(int x, int y, int w, int h, DrawableSurface *surface, int sx, int sy, int sw, int sh,  Uint8 alpha)
	{
        if (renderer) { drawSurface(float(x),float(y),float(w),float(h),surface,sx,sy,sw,sh,alpha); return; }
		#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
			GraphicContext::drawSurface(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), surface, sx, sy, sw, sh, alpha);
		else
		#endif
			DrawableSurface::drawSurface(x, y, w, h, surface, sx, sy, sw, sh, alpha);
	}

	std::vector<RenderMipLevel> GraphicContext::deviceMipLevels(DrawableSurface *surface, SDL_Surface *pixels)
	{
		// Use the existing alpha-weighted CPU chain for every device.
		// Mutation creates a new owned upload revision before submission.
		// Worker-prepared premultiplied blocks the device samples replace
		// the RGBA levels; a chain that kept only blocks is prepared
		// again for a device that cannot sample them.
		const auto blocksFor = [this](AssetImage::BlockCompression prepared) {
			const auto format = prepared == AssetImage::BlockCompression::PremultipliedBC3 ? TextureCompression::BC3
				: prepared == AssetImage::BlockCompression::PremultipliedASTC4x4 ? TextureCompression::ASTC4x4
				: prepared == AssetImage::BlockCompression::PremultipliedBC7 ? TextureCompression::BC7
				: TextureCompression::Uncompressed;
			return presentationDevice->capabilities().supports(format) ? format : TextureCompression::Uncompressed;
		};
		auto blockFormat = surface->preparedMips.empty() || surface->preparedMips.front().compressed.empty()
			? TextureCompression::Uncompressed : blocksFor(surface->preparedCompression);
		const bool pixelsReleased = !surface->preparedMips.empty() && surface->preparedMips.front().pixels.empty();
		if (surface->preparedUploadRevision != surface->contentRevision() || surface->preparedMips.empty() ||
			(pixelsReleased && blockFormat == TextureCompression::Uncompressed)) {
			AssetImage prepared(nullptr);
			prepared.surface = SDL_ConvertSurface(pixels, SDL_PIXELFORMAT_ARGB8888);
			if (!prepared.surface) throw std::runtime_error(SDL_GetError());
			// RGBA levels only: block encoding (ASTC especially) belongs
			// on asset workers, never here on the render thread.
			prepared.prepareUpload(true, false);
			surface->preparedUploadPixels = std::move(prepared.uploadPixels);
			surface->preparedMips = std::move(prepared.mips);
			surface->preparedCompression = prepared.compression;
			surface->preparedUploadRevision = surface->contentRevision();
			blockFormat = surface->preparedMips.front().compressed.empty()
				? TextureCompression::Uncompressed : blocksFor(surface->preparedCompression);
		}
		std::vector<RenderMipLevel> levels;
		levels.reserve(surface->preparedMips.size());
#if defined(GLOB2_WEBGL2) || SDL_BYTEORDER == SDL_BIG_ENDIAN
		constexpr auto format = SDL_PIXELFORMAT_RGBA32;
#else
		constexpr auto format = SDL_PIXELFORMAT_ARGB8888;
#endif
		for (const auto &level : surface->preparedMips) {
			RenderMipLevel view{level.width, level.height, format,
				{reinterpret_cast<const std::byte *>(level.pixels.data()), level.pixels.size()}};
			if (blockFormat != TextureCompression::Uncompressed && !level.compressed.empty()) {
				view.compression = blockFormat;
				view.blocks = {reinterpret_cast<const std::byte *>(level.compressed.data()), level.compressed.size()};
			}
			levels.push_back(view);
		}
		return levels;
	}

	void GraphicContext::releaseDeviceRgbaLevels(DrawableSurface *surface, std::span<const RenderMipLevel> levels)
	{
		if (levels.empty() || surface->preparedMips.empty() || surface->preparedMips.front().pixels.empty())
			return;
		if (levels.front().compression != TextureCompression::Uncompressed) {
			// Blocks stay: a later draw, or another device, prepares from them.
			for (auto &level : surface->preparedMips) std::vector<unsigned char>().swap(level.pixels);
			return;
		}
		// An RGBA chain the adapter's snapshot now holds a copy of (shadow
		// masks, terrain pages, decor): drawing goes on from that snapshot
		// (drawSurface's blitCached), and a snapshot evicted or trimmed is
		// prepared again from the pixels, within the frame's mip budget.
		if (surface->deviceHoldsPixels()) surface->discardUploadPreparation();
	}

	bool GraphicContext::deviceHighResolutionRoom() const
	{
		if (!deviceRenderer || renderer != deviceRenderer.get()) return true;
		constexpr auto General = TextureDescriptor::BudgetClass::General;
		// retainDeviceTexture admits up to half the class; new HD frames stop
		// a quarter short of that, so other released surfaces keep their room.
		return retainedDeviceTextureBytes(*deviceRenderer, General) < deviceTextureClassLimit(*deviceRenderer, General) / 8 * 3;
	}

	bool GraphicContext::hasDeviceTeamColor() const
	{
		// GLOB2_DISABLE_UNIT_SHADER selects the CPU team-colour cache here too,
		// for A/B measurements and pixel comparisons.
		static const bool disabled = SDL_getenv_unsafe("GLOB2_DISABLE_UNIT_SHADER") != nullptr;
		if (disabled) return false;
		const auto *device = renderDevice();
		return device && device->capabilities().teamColor;
	}

	bool GraphicContext::drawTeamColorSurface(float x, float y, float w, float h, DrawableSurface *team, float hueShift, Uint8 alpha)
	{
		if (!team || !hasDeviceTeamColor()) return false;
		prepareDraw();
		auto *pixels = team->getSDLSurface();
		if (w <= 0 || h <= 0 || !pixels || pixels->w <= 0 || pixels->h <= 0) return true;
		if (radialFade.active()) {
			// The fade's grid, as drawSurface draws it, with the hue in each vertex.
			const auto vertices = radialFadeTriangles(radialFade, x, y, w, h,
				float(team->getTexX()) / pixels->w, float(team->getTexY()) / pixels->h,
				float(team->getTexX() + team->getW()) / pixels->w, float(team->getTexY() + team->getH()) / pixels->h, alpha / 255.f);
			if (!renderer->trianglesTeamColor(vertices, team, pixels, team->contentRevision(), hueShift)) return false;
			++drawCalls;
			return true;
		}
		std::vector<RenderMipLevel> levels;
		// An HD sprite frame samples its one level linearly (HighResolutionPolicy).
		if (team->highResolutionSampling && !team->singleLevelSampling) levels = deviceMipLevels(team, pixels);
		const SDL_Rect source{team->getTexX(), team->getTexY(), team->getW(), team->getH()};
		if (!renderer->blitTeamColor(team, pixels, team->contentRevision(), levels, source, SDL_FRect{x, y, w, h}, alpha, hueShift,
		                             team->singleLevelSampling))
			return false;
		releaseDeviceRgbaLevels(team, levels);
		++drawCalls;
		return true;
	}

	void GraphicContext::drawSurface(float x, float y, float w, float h, DrawableSurface *surface, int sx, int sy, int sw, int sh, Uint8 alpha)
	{
		if (renderer) prepareDraw();
        if (renderer) {
            if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0) return;
            auto* pixels=surface->getSDLSurface();
            if (!pixels && surface->portableReleased() && renderer == portableRenderer.get())
            {
                // Its texture holds the only copy; a reset lost it until its owner reloads.
                if (spriteBatch.owner == this) spriteBatch.flush();
                if (renderer->blitCached(surface, SDL_Rect{sx,sy,sw,sh}, SDL_FRect{x,y,w,h}, alpha)) ++drawCalls;
                return;
            }
            if (!pixels && surface->deviceReleased() && renderer == deviceRenderer.get())
            {
                // The device adapter retains its snapshot; resets restore from it.
                if (spriteBatch.owner == this) spriteBatch.flush();
                if (renderer->blitCached(surface, SDL_Rect{sx,sy,sw,sh}, SDL_FRect{x,y,w,h}, alpha)) ++drawCalls;
                return;
            }
            if (!pixels || pixels->w <= 0 || pixels->h <= 0) return;
            if (radialFade.active()) {
                const DrawableSurface *uploadSource=surface;
                SDL_Rect source{sx,sy,sw,sh};
                if(renderer==deviceRenderer.get() && surface->spriteSource &&
                    surface->spriteSource->resolveDeviceAtlas(*surface,source,uploadSource))
                    pixels=const_cast<DrawableSurface*>(uploadSource)->getSDLSurface();
                if (spriteBatch.owner == this) spriteBatch.flush();
                renderer->triangles(radialFadeTriangles(radialFade, x, y, w, h,
                    float(source.x)/pixels->w, float(source.y)/pixels->h,
                    float(source.x+source.w)/pixels->w, float(source.y+source.h)/pixels->h, alpha/255.f),
                    uploadSource, pixels, uploadSource->contentRevision());
                ++drawCalls;
                return;
            }
            if (renderer == deviceRenderer.get() && surface->singleLevelSampling) {
                // An HD sprite frame: its one level, sampled linearly, as every
                // renderer samples it (HighResolutionPolicy).
                if (spriteBatch.owner == this) spriteBatch.flush();
                BudgetClassScope budget(*renderer, surface->deviceBudgetClass);
                renderer->blitLinear(surface, pixels, surface->contentRevision(), SDL_Rect{sx,sy,sw,sh},
                                     SDL_FRect{x,y,w,h}, alpha);
                ++drawCalls;
                return;
            }
            if (renderer == deviceRenderer.get() && surface->highResolutionSampling && surface->preparedMips.empty() &&
                surface->deviceHoldsPixels()) {
                // Its chain went once uploaded (releaseDeviceRgbaLevels): the
                // adapter's snapshot of this revision draws it, as it was recorded.
                if (spriteBatch.owner == this) spriteBatch.flush();
                if (renderer->blitCached(surface, SDL_Rect{sx,sy,sw,sh}, SDL_FRect{x,y,w,h}, alpha)) { ++drawCalls; return; }
            }
            if (renderer == deviceRenderer.get() && surface->highResolutionSampling) {
                // A changed surface (a terrain page that animation rewrote)
                // builds its mip chain here, on the graphics thread: at most
                // 8 MiB of level-zero pixels a frame. Past that a surface the
                // adapter already holds draws its previous upload this frame.
                const bool rebuild = surface->preparedUploadRevision != surface->contentRevision() || surface->preparedMips.empty();
                const std::size_t buildBytes = std::size_t(pixels->w) * pixels->h * 4;
                constexpr std::size_t MipBuildBytesPerFrame = 8u << 20;
                if (rebuild && deviceMipBuildBytesThisFrame && deviceMipBuildBytesThisFrame + buildBytes > MipBuildBytesPerFrame) {
                    if (spriteBatch.owner == this) spriteBatch.flush();
                    if (renderer->blitCached(surface, SDL_Rect{sx,sy,sw,sh}, SDL_FRect{x,y,w,h}, alpha)) { ++drawCalls; return; }
                }
                if (rebuild) deviceMipBuildBytesThisFrame += buildBytes;
                const auto levels = deviceMipLevels(surface, pixels);
                if (spriteBatch.owner == this) spriteBatch.flush();
                BudgetClassScope budget(*renderer, surface->deviceBudgetClass);
                renderer->blitMipmapped(surface, pixels, surface->contentRevision(), levels,
                    SDL_Rect{sx,sy,sw,sh}, SDL_FRect{x,y,w,h}, alpha);
                releaseDeviceRgbaLevels(surface, levels);
                return;
            }
            if (renderer == portableRenderer.get() && surface->highResolutionSampling)
            {
                // HD sprite layers and reduced terrain pages are drawn away from
                // their texel size: sample them linearly, with premultiplied
                // alpha, after the nearest-sampled batch drawn before them.
                if (spriteBatch.owner == this) spriteBatch.flush();
                renderer->blitLinear(surface, pixels, surface->contentRevision(), SDL_Rect{sx,sy,sw,sh},
                                     SDL_FRect{x,y,w,h}, alpha);
                ++drawCalls;
                return;
            }
            // The portable renderer's nearest sampling leaves a pixel centre on
            // a texel boundary (every one at half zoom) to the driver's
            // interpolation, which took the upper texel in some sprites (algae,
            // some trees) where the devices take the lower. Bias plain sprites
            // toward the lower texel as legacy GL does (drawSurface below).
            // Team-coloured building frames stay unbiased: the driver already
            // resolves their ties as the devices do, at every zoom.
            // The biased coordinates stay within the texture: SDL repeats one
            // that leaves it, which drew the far edge's texels along the near
            // edge. A clamped end keeps the bias for every interior tie.
            const bool portable = renderer == portableRenderer.get();
            // SDL's software renderer needs no bias, as it already takes the lower
            // texel, and would truncate a biased far edge: the last row and column
            // of every image went missing, such as the tails of g and p.
            const float tie = portable && !nearestTiesUnbiased && !renderer->truncatesQuads() ? -0.00141421356f : 0.f;
            const auto coordinate = [tie](int texel, int size)
            { return std::clamp((float(texel) + tie) / size, 0.f, 1.f); };
            const float u0 = coordinate(sx, pixels->w), v0 = coordinate(sy, pixels->h);
            const float u1 = coordinate(sx + sw, pixels->w), v1 = coordinate(sy + sh, pixels->h);
            if (spriteBatch.owner == this && renderer != deviceRenderer.get())
            {
                spriteBatch.backend = renderer;
                if (spriteBatch.append({surface, 0, pixels, surface->contentRevision()},
                                       alpha, x, y, w, h, u0, v0, u1, v1)) ++drawCalls;
                return;
            }
            const DrawableSurface *uploadSource=surface;
            SDL_Rect source{sx,sy,sw,sh};
            if(renderer==deviceRenderer.get() && surface->spriteSource &&
                surface->spriteSource->resolveDeviceAtlas(*surface,source,uploadSource))
                pixels=const_cast<DrawableSurface*>(uploadSource)->getSDLSurface();
            BudgetClassScope budget(*renderer, uploadSource->deviceBudgetClass);
            if (portable)
            {
                // A blit's whole-texel source rectangle cannot carry the bias.
                const SDL_FColor c{1, 1, 1, alpha / 255.0f};
                const SDL_Vertex a{{x, y}, c, {u0, v0}}, b{{x + w, y}, c, {u1, v0}},
                    d{{x, y + h}, c, {u0, v1}}, e{{x + w, y + h}, c, {u1, v1}};
                const SDL_Vertex quad[] = {a, b, e, a, e, d};
                renderer->triangles(quad, surface, pixels, surface->contentRevision());
                ++drawCalls;
                return;
            }
            renderer->blit(uploadSource, pixels, uploadSource->contentRevision(),
                           renderer == softwareRasterizer.get() && surface->hasOpaquePixels(),
                           source, SDL_FRect{x,y,w,h}, alpha);
            return;
        }
		#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
		{
#ifdef GLOB2_WEBGL2
            if (surface->textureInfo && surface->textureInfo->sprite)
                const_cast<DrawableSurface*>(surface->textureInfo->sprite->atlas.get())->prepareTexture();
#endif
			// upload
			if (surface->glUploadedRevision != surface->contentRevision())
			{
				// Submit pending quads before the source texture is uploaded again.
				if (spriteBatch.owner == this && !surface->textureInfo)
					spriteBatch.flush();
				surface->uploadToTexture();
			}

			// Bias nearest-neighbour ties toward the same texel for standalone
			// sprites and atlas frames. A symmetric inset crosses texel boundaries
			// in opposite directions depending on floating-point atlas offsets.
			// sqrt(2)/1000 texels avoids alignment with common fractional HiDPI scales.
			// The bias is toward the lower texel, the one the render devices and
			// the portable renderer take: at half zoom every pixel centre falls on
			// a texel boundary, and the upper texel drew a native resource sprite
			// at a different per-cell pattern from theirs.
			const float biasX = -0.00141421356f * surface->texMultX;
			const float biasY = -0.00141421356f * surface->texMultY;
			const float u0 = static_cast<float>(sx) * surface->texMultX + biasX;
			const float u1 = static_cast<float>(sx + sw) * surface->texMultX + biasX;
			const float v0 = static_cast<float>(sy) * surface->texMultY + biasY;
			const float v1 = static_cast<float>(sy + sh) * surface->texMultY + biasY;

			if (radialFade.active())
			{
				Sprite *atlas = surface->textureInfo ? surface->textureInfo->sprite : nullptr;
				const unsigned tex = atlas ? atlas->atlas->texture : surface->texture;
				if (renderBatch && renderBatch->active())
				{
					ArrayView array{};
					if (surface->highResolutionSampling)
						array = renderBatch->pack(tex);
					const QueueKey key{array.texture ? QueueKey::ArrayTexture : QueueKey::Texture,
									   array.texture ? array.texture : tex, 0, false, false, true, 1};
					forEachRadialFadeCell(radialFade, x, y, w, h, [&](const RadialFadeCell &cell)
					{
						std::array<QueueVertex, 8> v{};
						for (int j = 0; j < 4; ++j)
						{
							const RadialFadeCorner &k = cell[j];
							const float faded = alpha * k.fade;
							v[j] = {k.x, k.y, u0 + (u1 - u0) * k.s, v0 + (v1 - v0) * k.t};
							v[j].color = Color(255, 255, 255, Uint8(faded + 0.5f));
							v[j].alpha = faded / 255.f;
							v[j].baseLayer = array.layer;
						}
						renderBatch->append(key, v, 4);
					});
					return;
				}
				// Drawn now, so quads queued earlier for the batch or this atlas
				// go first to keep painter order.
				if (spriteBatch.owner == this)
					spriteBatch.flush();
				if (atlas)
					finishDrawingSprite(atlas, Color::ALPHA_OPAQUE);
				glState.blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
				glState.doBlend(true);
				glState.doTexture(true);
				glState.setTexture(tex);
				++drawCalls;
				glBegin(GL_QUADS);
				forEachRadialFadeCell(radialFade, x, y, w, h, [&](const RadialFadeCell &cell)
				{
					for (const RadialFadeCorner &k : cell)
					{
						glColor4f(1, 1, 1, alpha / 255.f * k.fade);
						glTexCoord2f(u0 + (u1 - u0) * k.s, v0 + (v1 - v0) * k.t);
						glVertex2f(k.x, k.y);
					}
				});
				glEnd();
				glColor4ub(255, 255, 255, 255);
				return;
			}

			// draw
			if (renderBatch && renderBatch->active())
			{
				const auto *atlas = surface->textureInfo ? surface->textureInfo->sprite : nullptr;
				unsigned tex = atlas ? atlas->atlas->texture : surface->texture;
				ArrayView array{};
				if (surface->highResolutionSampling)
					array = renderBatch->pack(tex);
				std::array<QueueVertex, 8> v{};
				v[0] = {x, y, u0, v0};
				v[1] = {x + w, y, u1, v0};
				v[2] = {x + w, y + h, u1, v1};
				v[3] = {x, y + h, u0, v1};
				for (int j = 0; j < 4; ++j)
				{
					v[j].color = Color(255, 255, 255, alpha);
					v[j].alpha = alpha / 255.f;
					v[j].baseLayer = array.layer;
				}
				renderBatch->append({array.texture ? QueueKey::ArrayTexture : QueueKey::Texture,
									 array.texture ? array.texture : tex, 0, false, false, true, 1},
									v, 4);
				return;
			}
			if (spriteBatch.owner == this)
			{
				const auto *batch = surface->textureInfo ? surface->textureInfo->sprite : nullptr;
				const GLuint texture = batch ? batch->atlas->texture : surface->texture;
				const void *key = batch ? static_cast<const void *>(batch->atlas.get()) : surface;
				if (spriteBatch.append({key, texture, nullptr, 0}, alpha, x, y, w, h, u0, v0,
									   u1, v1))
					++drawCalls;
				return;
			}
			if (!surface->textureInfo) glState.setTexture(surface->texture);
			if (surface->textureInfo && surface->textureInfo->sprite)
			{
				Sprite* sprite = surface->textureInfo->sprite;
				std::vector<float> oldVertices, oldCoords;
				// If drawing with transparency, save vectors, draw immediately, then restore
				if (alpha != Color::ALPHA_OPAQUE)
				{
					// Fix bug #124 - School renders as white square when placing building and there is no room
					oldVertices = sprite->vertices;
					oldCoords = sprite->texCoords;
					sprite->vertices.clear();
					sprite->texCoords.clear();
				}
				// Queue this draw call until finishDrawingSprite is called.
				sprite->vertices.insert(sprite->vertices.end(), { x, y, x + w, y, x + w, y + h, x, y + h });
				sprite->texCoords.insert(sprite->texCoords.end(), {
					u0, v0,
					u1, v0,
					u1, v1,
					u0, v1
				});
				if (alpha != Color::ALPHA_OPAQUE)
				{
					finishDrawingSprite(sprite, alpha);
					sprite->vertices = oldVertices;
					sprite->texCoords = oldCoords;
				}
			}
			else
			{
				// state change
				glState.blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
				glState.doBlend(true);
				glState.doTexture(true);
				glColor4ub(255, 255, 255, alpha);

				glState.setTexture(surface->texture);
				++drawCalls;
				glBegin(GL_QUADS);
				glTexCoord2f(u0, v0);
				glVertex2f(x, y);
				glTexCoord2f(u1, v0);
				glVertex2f(x + w, y);
				glTexCoord2f(u1, v1);
				glVertex2f(x + w, y + h);
				glTexCoord2f(u0, v1);
				glVertex2f(x, y + h);
				glEnd();
			}
		}
		else
		#endif
			DrawableSurface::drawSurface(static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), surface, sx, sy, sw, sh, alpha);
	}

	void GraphicContext::drawSurfaceAdditive(float x, float y, float w, float h, DrawableSurface *surface, Uint8 alpha)
	{
		if (!surface || w <= 0 || h <= 0 || alpha == 0)
			return;
		SDL_Surface *pixels = surface->getSDLSurface();
		if (!pixels || pixels->w <= 0 || pixels->h <= 0)
			return;
		// Queued draws go first, so the light lands over them in painter order.
		if (renderBatch) renderBatch->barrier();
		Sprite::flushBatches(this);
		if (renderer)
		{
			prepareDraw();
			if (spriteBatch.owner == this) spriteBatch.flush();
			if (renderer->blitAdditive(surface, pixels, surface->contentRevision(),
					SDL_Rect{0, 0, pixels->w, pixels->h}, SDL_FRect{x, y, w, h}, alpha))
			{
				++drawCalls;
				return;
			}
			drawSurface(x, y, w, h, surface, alpha);
			return;
		}
		#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
		{
			if (spriteBatch.owner == this) spriteBatch.flush();
			if (surface->glUploadedRevision != surface->contentRevision())
				surface->uploadToTexture();
			const float u1 = pixels->w * surface->texMultX, v1 = pixels->h * surface->texMultY;
			const float opacity = alpha / 255.f;
			// Fixed-function drawing: batches and the team-colour shader bind their own programs.
			glUseProgram(0);
			glState.doBlend(true);
			glState.blendFunc(GL_SRC_ALPHA, GL_ONE);
			glState.doTexture(true);
			glState.setTexture(surface->texture);
			// Standalone surfaces sample their nearest texels; filter this draw.
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glColor4f(1, 1, 1, opacity);
			++drawCalls;
			glBegin(GL_QUADS);
			glTexCoord2f(0, 0); glVertex2f(x, y);
			glTexCoord2f(u1, 0); glVertex2f(x + w, y);
			glTexCoord2f(u1, v1); glVertex2f(x + w, y + h);
			glTexCoord2f(0, v1); glVertex2f(x, y + h);
			glEnd();
			glColor4ub(255, 255, 255, 255);
			glState.blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			return;
		}
		#endif
		drawSurface(x, y, w, h, surface, alpha);
	}

	// Lets us efficiently draw terrain and water.
	void GraphicContext::finishDrawingSprite(Sprite* sprite, Uint8 alpha)
	{
#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
		{
			if(sprite->highResolutionAtlas)finishDrawingSprite(sprite->highResolutionAtlas.get(),alpha);
			if (!sprite->atlas)
			{
				// No sprite sheet, so we have nothing to draw.
				assert(sprite->vertices.empty());
				assert(sprite->texCoords.empty());
				return;
			}
			if (sprite->vertices.empty() || sprite->texCoords.empty())
			{
				// No data.
				return;
			}
			// state change
			glState.blendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			glState.doBlend(true);
			glState.doTexture(true);
			glEnableClientState(GL_VERTEX_ARRAY);
			glEnableClientState(GL_TEXTURE_COORD_ARRAY);
			glColor4ub(255, 255, 255, alpha);
#ifdef GLOB2_WEBGL2
            // Atlas pixels remain immutable; only its owner-thread GPU cache
            // changes when a lost texture is needed again.
            const_cast<DrawableSurface*>(sprite->atlas.get())->prepareTexture();
#endif
			glState.setTexture(sprite->atlas->texture);
#ifdef GLOB2_WEBGL2
            // The compatibility renderer packs client arrays into its own GPU buffer.
            glVertexPointer(2, GL_FLOAT, 0, sprite->vertices.data());
            glTexCoordPointer(2, GL_FLOAT, 0, sprite->texCoords.data());
#else

            if (sprite->bufferGeneration != glContextGeneration) {
                glGenBuffers(1, &sprite->vbo);
                glGenBuffers(1, &sprite->texCoordBuffer);
                sprite->bufferGeneration = glContextGeneration;
            }
			glBindBuffer(GL_ARRAY_BUFFER, sprite->vbo);
			glBufferData(GL_ARRAY_BUFFER, sprite->vertices.size() * sizeof(float), sprite->vertices.data(), GL_STREAM_DRAW);
			glVertexPointer(2, GL_FLOAT, 0, 0);
			glBindBuffer(GL_ARRAY_BUFFER, sprite->texCoordBuffer);
			glBufferData(GL_ARRAY_BUFFER, sprite->texCoords.size() * sizeof(float), sprite->texCoords.data(), GL_STREAM_DRAW);
			glTexCoordPointer(2, GL_FLOAT, 0, 0);
#endif
			++drawCalls;
			glDrawArrays(GL_QUADS, 0, sprite->vertices.size() / 2);

			sprite->vertices.clear();
			sprite->texCoords.clear();

			glBindBuffer(GL_ARRAY_BUFFER, 0);
			glDisableClientState(GL_VERTEX_ARRAY);
			glDisableClientState(GL_TEXTURE_COORD_ARRAY);
		}
#endif
	}

	void GraphicContext::drawAlphaMap(std::span<const float> map, int mapW, int mapH, int x, int y, int cellW, int cellH, const Color &color)
	{
		if (renderBatch)
			renderBatch->barrier();
		if (renderer) prepareDraw();
        if (renderer) {
            recordAlphaMap(*renderer,map,mapW,mapH,x,y,cellW,cellH,color,1.0f);
            return;
        }
	#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
		{
			assert(mapW * mapH <= static_cast<int>(map.size()));
			float fr = 255.0f*(float)color.r;
			float fg = 255.0f*(float)color.g;
			float fb = 255.0f*(float)color.b;
			if (EXPERIMENTAL) {
				GLuint texture[1];
				GLboolean old_blend;                //var to store blend state
				glGetBooleanv(GL_BLEND,&old_blend); //store blend state
				glEnable(GL_BLEND);                 //enable blend
				GLboolean old_texture_2d;
				glGetBooleanv(GL_TEXTURE_2D,&old_texture_2d);
				glEnable(GL_TEXTURE_2D);
				std::valarray<GLfloat> image(mapW*mapH);
				for (int i=0; i<mapH; i++)
					for (int j=0; j<mapW;j++)
						image[i*mapW+j]=map[mapW*i+j];
				glColor4ub(fr, fg, fb, 255);
				glGenTextures(1, &texture[0]);
				glBindTexture(GL_TEXTURE_2D, texture[0]);
				glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
				glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA,mapW,mapH, 0, GL_ALPHA, GL_UNSIGNED_BYTE, &image[0]);
				glBindTexture( GL_TEXTURE_2D, texture[0] );
				++drawCalls;glBegin(GL_QUADS);
				glTexCoord2f( 1.0f, 0.0f ); glVertex2f(x+mapW*cellW,y+0);
				glTexCoord2f( 0.0f, 0.0f ); glVertex2f(x+0         ,y+0);
				glTexCoord2f( 0.0f, 1.0f ); glVertex2f(x+0         ,y+mapH*cellH);
				glTexCoord2f( 1.0f, 1.0f ); glVertex2f(x+mapW*cellW,y+mapH*cellH);
				glEnd( );
				if(!old_blend)
					glDisable(GL_BLEND);
				if(!old_texture_2d)
					glDisable(GL_TEXTURE_2D);
			} else {
				glState.doBlend(true);
				glState.doTexture(false);
                if (mapW<2 || mapH<2) return;
                // Preserve the legacy integer center and clamped float colors,
                // but group complete fans into bounded triangle submissions.
                constexpr unsigned cellsPerChunk=4096;
                unsigned cells=0;
                ++drawCalls;glBegin(GL_TRIANGLES);
                for (int dy=0;dy<mapH-1;++dy) for (int dx=0;dx<mapW-1;++dx) {
                    const int left=x+dx*cellW,top=y+dy*cellH;
                    const float a=map[mapW*dy+dx],b=map[mapW*(dy+1)+dx];
                    const float c=map[mapW*(dy+1)+dx+1],d=map[mapW*dy+dx+1];
                    const float midpoint=((a+d)/2+(b+c)/2)/2;
                    const std::array<float,4> alpha{a,b,c,d};
                    const std::array<std::array<int,2>,4> corners{{{left,top},{left,top+cellH},
                        {left+cellW,top+cellH},{left+cellW,top}}};
                    for (unsigned triangle=0;triangle<4;++triangle) {
                        glColor4f(fr,color.g,color.b,midpoint);
                        glVertex2f(left+cellW/2,top+cellH/2);
                        for (unsigned corner:{triangle,(triangle+1)%4}) {
                            glColor4f(fr,fg,fb,alpha[corner]);
                            glVertex2f(corners[corner][0],corners[corner][1]);
                        }
                    }
                    if (++cells==cellsPerChunk && (dx!=mapW-2 || dy!=mapH-2)) {
                        glEnd();++drawCalls;glBegin(GL_TRIANGLES);cells=0;
                    }
                }
                glEnd();
			}
		}
		else
	#endif
			DrawableSurface::drawAlphaMap(map, mapW, mapH, x, y, cellW, cellH, color);
	}

	void GraphicContext::drawAlphaMap(std::span<const unsigned char> map, int mapW, int mapH, int x, int y, int cellW, int cellH, const Color &color)
	{
		if (renderBatch)
			renderBatch->barrier();
		if (renderer) prepareDraw();
        if (renderer) {
            if (renderer == portableRenderer.get() && mapW >= 2 && mapH >= 2 &&
                size_t(mapW) * size_t(mapH) <= map.size())
                drawAlphaMapTexture(*renderer,map,mapW,mapH,x,y,cellW,cellH,color);
            else
                recordAlphaMap(*renderer,map,mapW,mapH,x,y,cellW,cellH,color,255.0f);
            return;
        }
	#ifdef HAVE_OPENGL
		if (_gc->optionFlags & GraphicContext::USEGPU)
		{
			assert(mapW * mapH <= static_cast<int>(map.size()));
			if(EXPERIMENTAL) {
				glPushMatrix();
				glEnable(GL_BLEND);
				glEnable(GL_TEXTURE_2D);
/*				glState.resetCache();
				bool oldBlend=glState.doBlend(true);
				bool oldTexture=glState.doTexture(true);*/
				glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
				std::valarray<GLubyte> image(mapW*mapH);
				for (int i=0; i<mapH; i++)
					for (int j=0; j<mapW;j++)
						image[i*mapW+j]=map[mapW*i+j];
				glColor4ub(color.r, color.g, color.b, color.a);
				GLuint texture[1];
				glGenTextures(1, &texture[0]);
				glBindTexture(GL_TEXTURE_2D, texture[0]);
				glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
				glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
				glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
				glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA,mapW,mapH, 0, GL_ALPHA, GL_UNSIGNED_BYTE, &image[0]);
				++drawCalls;glBegin(GL_QUADS);
					glTexCoord2f( 1.0f, 0.0f ); glVertex2f(x+mapW*cellW,y+0);
					glTexCoord2f( 0.0f, 0.0f ); glVertex2f(x+0         ,y+0);
					glTexCoord2f( 0.0f, 1.0f ); glVertex2f(x+0         ,y+mapH*cellH);
					glTexCoord2f( 1.0f, 1.0f ); glVertex2f(x+mapW*cellW,y+mapH*cellH);
				glEnd( );
				glPopMatrix();
				//uploadToTexture();
//				glState.doBlend(oldBlend);
//				glState.doTexture(oldTexture);
			} else {
				glState.doBlend(true);
				glState.doTexture(false);
				++drawCalls;
				drawAlphaMapBatched(map, mapW, mapH, x, y, cellW, cellH, color.r, color.g, color.b);
			}
		}
		else
	#endif
			DrawableSurface::drawAlphaMap(map, mapW, mapH, x, y, cellW, cellH, color);
	}
}
