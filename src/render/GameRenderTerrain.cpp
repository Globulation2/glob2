// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <PerformanceTelemetry.h>
#include <iostream>


#include <assert.h>

#include <sstream>


#include "BuildingType.h"
#include "DatasetWriter.h"
#include "Game.h"
#include "MapDrawer.h"
#include "GameUtilities.h"
#include "GlobalContainer.h"
#include "Order.h"
#include "Unit.h"
#include "Utilities.h"
#include "GameGUI.h"
#include <SDL3/SDL.h>


#include "Brush.h"


#include "GameRenderInternal.h"
#include "scene/SceneMap.h"
#include <SpriteDrawBatch.h>
#include <MapGeometryCache.h>
#include <RenderBatch.h>
#include <algorithm>
#include <new>
#include "terrain/TerrainCompositor.h"
#include "SoftwareTerrainCache.h"
#include "OverviewTerrainCache.h"
#include "ResourceSprites.h"
#include "ResourceRowCache.h"
#include <AssetLoader.h>
#include <Toolkit.h>
#include <atomic>
#include <optional>
#include "Team.h"

namespace
{
// Geometry cache keys: resources 1, overlays 3, then one per decor slot.
constexpr int DecorLayerKey = 4;
// Obstacle decor (boulders, hedges, rock) and resource images overlap
// neighboring tiles. Each canonical row draws its decor first, then its
// resources, so lower rows stay in front of higher ones across both layers.
// Cache ONE complete canonical row per layer, retain source traversal order
// inside texture runs, and select the exact source tile range with binary
// searches. Splitting rectangles vertically would change the painter order.
// Renderers without a geometry cache (every one but Legacy GL) draw the rows'
// recorded frames sprite by sprite, so a frame does no per-cell decor, overlay
// or resource lookups; they also check partial discovery per drawn cell, which
// cached Legacy GL geometry cannot, so there it uses the ordinary path below.
bool drawCachedResources(Uint64 mapIdentity, const SceneMap& map, int left, int top,
    int right, int bottom, int viewportX, int viewportY, MapRenderState &render, bool wholeMap, Uint32 visibleTeams)
{
    auto *gfx = globalContainer->gfx;
    auto *batch = gfx->getRenderBatch();
    if (batch && !wholeMap) return false;
    auto *sprite = globalContainer->resources;
    if (!sprite) return false;
    const auto &compositor = globalContainer->terrainCompositor(map.frozenAssetBundle());
    auto *decorSprite = compositor.decorSprite();
    if (!decorSprite && std::any_of(compositor.catalog().materials.begin(), compositor.catalog().materials.end(),
        [](const auto &m) { return !m.decor.sprite.empty(); })) return false;
    // The terrace depth field, built once per terrain revision (null when no
    // material is tiered); rows read it only while they are rebuilt.
    const auto tierField = compositor.tierField(map);
    static_assert(std::tuple_size_v<decltype(ResourceRowCache::Row::decor)> == TerrainVisual::Compositor::DecorSlots);
    auto *overlaySprite = compositor.overlaySprite();
    if (!overlaySprite && std::any_of(compositor.catalog().materials.begin(), compositor.catalog().materials.end(),
        [](const auto &m) { return !m.overlay.sprite.empty(); })) return false;
    // Overlays follow the presentation clock that animates lava and water, so
    // they twinkle in the editor, where the simulation tick never moves.
    const int animationTime = render.animationTime;
    auto &metrics = render.resourceRowMetrics;
    GAGCore::MapGeometryCache *cache = nullptr;
    try
    {
        if (batch)
            cache = &batch->geometryCache();
        if (!render.resourceRows)
            render.resourceRows = std::make_unique<ResourceRowCache>();
        auto &rows = *render.resourceRows;
        const ResourceRowCache::Stamp stamp{
            mapIdentity, map.terrainRevision(),
            GAGCore::Toolkit::assets().sourceGeneration(), map.terrainSeed(),
            map.frozenResourceRegistry(), map.frozenTerrainRegistry(), map.frozenAssetBundle(),
            sprite, decorSprite, overlaySprite, sprite->getFrameCount()};
        if (rows.stamp != stamp || rows.rows.size() != std::size_t(map.getH()))
        {
            rows.rows.resize(map.getH());
            const auto &previous = rows.stamp;
            const bool artworkChanged = previous.artwork != stamp.artwork || previous.sprite != stamp.sprite ||
                previous.decor != stamp.decor || previous.overlay != stamp.overlay ||
                previous.assets != stamp.assets || previous.frameCount != stamp.frameCount;
            for (auto &row : rows.rows)
            {
                row.built = false;
                row.refreshGeometry |= artworkChanged;
            }
            rows.stamp = stamp;
            rows.resourceRevisions.clear();
        }
        if (rows.resourceRevisions.empty() || rows.resourceGeneration != map.resourcePresentationRevision())
        {
            rows.resourceRevisions.resize(map.getH());
            map.resourceRowRevisions(rows.resourceRevisions);
            rows.resourceGeneration = map.resourcePresentationRevision();
        }

        // Decide before emitting geometry so fallback cannot redraw earlier rows.
        static std::atomic<std::uint64_t> nextRevision{0};
        for (int y = top; y <= bottom; ++y)
        {
            const int mapY = (y + viewportY) & map.getMaskH();
            const auto resourceFrame = [&](int x, const Resource &resource) {
                return map.resourceRegistry().presentation(static_cast<ResourceId>(resource.type))
                    .frame(resource.amount, x, mapY, map.tick);
            };
            auto &row = rows.rows[mapY];
            if (!row.built || row.resourceRevision != rows.resourceRevisions[mapY])
            {
                const auto resetLayer = [&](ResourceRowCache::Layer &layer) {
                    const bool changed = row.refreshGeometry || layer.frames.size() != std::size_t(map.getW());
                    layer.frames.resize(map.getW());
                    layer.animated.clear();
                    layer.visibleFrames = 0;
                    return changed;
                };
                bool resourcesChanged = resetLayer(row.resources);
                std::array<bool, TerrainVisual::Compositor::DecorSlots> decorChanged{};
                for (unsigned slot = 0; slot < decorChanged.size(); ++slot)
                    decorChanged[slot] = resetLayer(row.decor[slot]);
                bool overlayChanged = resetLayer(row.overlay);
                const auto store = [](int &previous, int value, bool &changed) {
                    changed |= previous != value;
                    previous = value;
                };
                row.customSprites = false;
                row.invalidFrames = 0;
                for (int x = 0; x < map.getW(); ++x)
                {
                    ++metrics.eligibilityCells;
                    ++metrics.frameCells;
                    const auto &r = map.getResource(x, mapY);
                    int frame = -1;
                    if (r.type != NO_RES_TYPE)
                    {
                        const auto &type = map.resourceRegistry().presentation(static_cast<ResourceId>(r.type));
                        row.customSprites |= type.sprite != ResourceSprites::LegacyArtwork;
                        frame = resourceFrame(x, r);
                        row.invalidFrames += frame >= sprite->getFrameCount();
                        if (type.animationFrames > 1) row.resources.animated.push_back(x);
                    }
                    store(row.resources.frames[x], frame, resourcesChanged);
                    std::array<TerrainVisual::Compositor::DecorLayer, TerrainVisual::Compositor::DecorSlots> decor{};
                    if (decorSprite) decor = compositor.decorLayers(map, x, mapY, tierField.get());
                    for (unsigned slot = 0; slot < decor.size(); ++slot)
                    {
                        store(row.decor[slot].frames[x], decor[slot].frame, decorChanged[slot]);
                        row.decor[slot].visibleFrames += decor[slot].frame >= 0;
                    }
                    bool overlayAnimated = false;
                    const int overlay = overlaySprite ? compositor.overlayFrame(map, x, mapY, animationTime, &overlayAnimated) : -1;
                    store(row.overlay.frames[x], overlay, overlayChanged);
                    if (overlayAnimated) row.overlay.animated.push_back(x);
                    row.overlay.visibleFrames += overlay >= 0;
                }
                row.resourceRevision = rows.resourceRevisions[mapY];
                if (resourcesChanged) row.resources.revision = ++nextRevision;
                for (unsigned slot = 0; slot < decorChanged.size(); ++slot)
                    if (decorChanged[slot]) row.decor[slot].revision = ++nextRevision;
                if (overlayChanged) row.overlay.revision = ++nextRevision;
                row.refreshGeometry = false;
                row.built = true;
            }
            else if (row.tick != map.tick || row.animationTime != animationTime)
            {
                const auto update = [&](ResourceRowCache::Layer &layer, auto selectFrame, bool resource) {
                    bool changed = false;
                    for (int x : layer.animated)
                    {
                        ++metrics.animatedCells;
                        const int frame = selectFrame(x);
                        auto &previous = layer.frames[x];
                        if (frame == previous) continue;
                        if (resource)
                        {
                            row.invalidFrames -= previous >= sprite->getFrameCount();
                            row.invalidFrames += frame >= sprite->getFrameCount();
                        }
                        else
                        {
                            layer.visibleFrames -= previous >= 0;
                            layer.visibleFrames += frame >= 0;
                        }
                        previous = frame;
                        changed = true;
                    }
                    if (changed) layer.revision = ++nextRevision;
                };
                if (row.tick != map.tick)
                    update(row.resources, [&](int x) { return resourceFrame(x, map.getResource(x, mapY)); }, true);
                if (row.animationTime != animationTime)
                    update(row.overlay, [&](int x) { return compositor.overlayFrame(map, x, mapY, animationTime); }, false);
            }
            row.tick = map.tick;
            row.animationTime = animationTime;
            if (row.customSprites || row.invalidFrames) return false;
        }
    }
    catch (const std::bad_alloc&)
    {
        render.resourceRows.reset();
        return false;
    }
    std::optional<GAGCore::MapGeometryCache::Layer> layer;
    if (cache)
        layer.emplace(*cache);
    // A row records each frame's HD or native layer as it stands. HD frames
    // stream in later (decor only above 32 pixels a cell) without changing the
    // row's frames, so the row also names the newest HD layer among its frames:
    // when one of them gains a layer, the cache keeps replaying the previous
    // resolution until part of the frame's build budget re-records the row.
    const auto rowArtwork = [](ResourceRowCache::Layer &rowLayer, const GAGCore::Sprite &layerSprite)
    {
        const auto spriteRevision = layerSprite.highResolutionRevision();
        if (rowLayer.artworkFrames != rowLayer.revision || rowLayer.artworkSprite != spriteRevision)
        {
            rowLayer.artwork = 0;
            for (const int frame : rowLayer.frames)
                if (frame >= 0)
                    rowLayer.artwork = std::max(rowLayer.artwork, layerSprite.highResolutionRevision(unsigned(frame)));
            rowLayer.artworkFrames = rowLayer.revision;
            rowLayer.artworkSprite = spriteRevision;
        }
        // The HD sprite policy switching between HD and native frames changes
        // the artwork as a new HD layer would.
        return rowLayer.artwork + GAGCore::Sprite::highResolutionPolicyRevision();
    };
    auto drawLayer = [&](GAGCore::Sprite *layerSprite, ResourceRowCache::Layer &rowLayer,
        int layerKey, int y, int mapY)
    {
        const auto &layerFrames = rowLayer.frames;
        const auto revision = rowLayer.revision;
        const auto layerArtwork = rowArtwork(rowLayer, *layerSprite);
        auto draw = [&](int first, int last, int originX, int originY)
        {
            for (int mapX = first; mapX <= last; ++mapX)
            {
                int frame = layerFrames[mapX];
                if (frame < 0) continue;
                if (!wholeMap && !map.isMapPartiallyDiscovered(mapX - 1, mapY - 1, mapX + 1, mapY + 1, visibleTeams))
                    continue;
                const int h = layerSprite->getH(frame);
                int dx = (layerSprite->getW(frame) - 32) >> 1;
                int dy = layerKey >= DecorLayerKey ? TerrainVisual::decorOffsetY(h) +
                    TerrainVisual::Compositor::decorSlotRise(unsigned(layerKey - DecorLayerKey)) : (h - 32) >> 1;
                gfx->drawSprite((originX + mapX) * 32 - dx, originY * 32 - dy, layerSprite, frame);
            }
            gfx->finishDrawingSprite(layerSprite, 255);
        };
        for (int x = left; x <= right;)
        {
            int mapX = (x + viewportX) & map.getMaskW();
            int width = std::min(right - x + 1, map.getW() - mapX);
            if (!cache)
            {
                draw(mapX, mapX + width - 1, x - mapX, y);
                x += width;
                continue;
            }
            bool drawn = false;
            try
            {
                drawn = cache->draw({mapIdentity, layerKey, 0, mapY, map.getW(), 1}, layerFrames,
                    [&] { draw(0, map.getW() - 1, 0, 0); }, mapX, mapX + width - 1,
                    float((x - mapX) * 32), float(y * 32), revision, layerArtwork);
            }
            catch (const std::bad_alloc&) {}
            if (!drawn)
            {
                layer->prepareFallback();
                // Cold-cache budget exhaustion must retain the family
                // batching path instead of reverting to one HD bind per sprite.
                GAGCore::SpriteDrawBatch fallback(gfx, layerSprite);
                draw(mapX, mapX + width - 1, x - mapX, y);
            }
            x += width;
        }
    };
    // Every overlay row draws before the raised decor and resources.
    auto &rows = render.resourceRows->rows;
    if (overlaySprite)
        for (int y = top; y <= bottom; ++y)
        {
            const int mapY = (y + viewportY) & map.getMaskH();
            auto &overlay = rows[mapY].overlay;
            if (overlay.visibleFrames)
                drawLayer(overlaySprite, overlay, 3, y, mapY);
        }
    for (int y = top; y <= bottom; ++y)
    {
        const int mapY = (y + viewportY) & map.getMaskH();
        auto &row = rows[mapY];
        for (unsigned slot = 0; slot < row.decor.size(); ++slot)
            if (row.decor[slot].visibleFrames)
                drawLayer(decorSprite, row.decor[slot], DecorLayerKey + int(slot), y, mapY);
        drawLayer(sprite, row.resources, 1, y, mapY);
    }
    return true;
}
}

// Terrain, resource, and area rendering. Split from Game_render.cpp.


void MapDrawer::drawMapTerrain(int left, int top, int right, int bot, int viewportX, int viewportY, int localTeam, Uint32 drawOptions, const SceneMap& sceneMap, int animationTime)
{
	PERF_SCOPE_TIME(Terrain);
	Uint32 visibleTeams = Team::teamNumberToMask(localTeam); // the local team's Team::me
	if (globalContainer->isViewingGame()) visibleTeams = globalContainer->replayVisibleTeams;

	SoftwareTerrainCache::drawUncached(sceneMap, *globalContainer->terrain, left, top, right, bot,
									   viewportX, viewportY, visibleTeams,
									   drawOptions & Game::DRAW_WHOLE_MAP, animationTime,
									   SoftwareTerrainCache::FallbackMode::StreamPages,
									   drawOptions & Game::DRAW_TILED_CAPTURE);
}

void MapDrawer::drawMapResources(int left, int top, int right, int bot, int viewportX, int viewportY, int localTeam, Uint32 drawOptions, const SceneMap& sceneMap, MapRenderState *render)
{
	PERF_SCOPE_TIME(Resources);
    if (render) render->resourceRowMetrics = {};
	Uint32 visibleTeams = Team::teamNumberToMask(localTeam); // the local team's Team::me
	if (globalContainer->isViewingGame()) visibleTeams = globalContainer->replayVisibleTeams;

    // Decor overhangs its cell, tall obstacles by up to 80 px above: draw the
    // rows and columns just outside the view whose frames reach into it, so
    // they do not pop in at the screen edges.
    {
        const auto reach = globalContainer->terrainCompositor(sceneMap.frozenAssetBundle()).decorReach();
        top -= (reach.down + 31) >> 5;
        bot += (reach.up + 31) >> 5;
        left -= (reach.side + 31) >> 5;
        right += (reach.side + 31) >> 5;
    }
    if (render && drawCachedResources(sceneMap.cacheKey(), sceneMap, left, top, right, bot, viewportX, viewportY,
            *render, drawOptions & Game::DRAW_WHOLE_MAP, visibleTeams)) return;
    auto& catalog = ResourceSprites::resolve(sceneMap.frozenResourceRegistry(), sceneMap.frozenAssetBundle());
    const bool capture = (drawOptions & Game::DRAW_TILED_CAPTURE) != 0;
    const auto &compositor = globalContainer->terrainCompositor(sceneMap.frozenAssetBundle());
    const auto tierField = compositor.tierField(sceneMap);
    Sprite* pendingSprite = nullptr;
    const auto flush = [&] {
        if (pendingSprite) globalContainer->gfx->finishDrawingSprite(pendingSprite, 255);
        pendingSprite = nullptr;
    };

	const auto visible = [&](int x, int y)
	{
		return (drawOptions & Game::DRAW_WHOLE_MAP) != 0 ||
			   sceneMap.isMapPartiallyDiscovered(x + viewportX - 1, y + viewportY - 1,
												 x + viewportX + 1, y + viewportY + 1,
												 visibleTeams);
	};
	// Overlays lie flat on the ground, under every row's decor, and animate on
	// the presentation clock like lava and water (static without a render state).
	const int animationTime = render ? render->animationTime : 0;
	for (int y = top; y <= bot; ++y)
		for (int x = left; x <= right; ++x)
		{
			auto *overlaySprite = compositor.overlaySprite(sceneMap, x + viewportX, y + viewportY);
			if (!overlaySprite || !visible(x, y))
				continue;
			const int frame = compositor.overlayFrame(sceneMap, x + viewportX, y + viewportY, animationTime);
			if (frame < 0)
				continue;
			if (pendingSprite != overlaySprite)
			{
				flush();
				pendingSprite = overlaySprite;
			}
			globalContainer->gfx->drawSprite((x << 5) - ((overlaySprite->getW(frame) - 32) >> 1),
											 (y << 5) - ((overlaySprite->getH(frame) - 32) >> 1),
											 overlaySprite, frame);
		}
	std::vector<int> visibleColumns;
	std::vector<std::array<TerrainVisual::Compositor::DecorLayer, TerrainVisual::Compositor::DecorSlots>> rowDecor;
	for (int y = top; y <= bot; ++y)
	{
		visibleColumns.clear();
		// Keep canonical row layering identical to cached GPU geometry: each
		// decor slot in turn, then all resources, preserving cell order.
		rowDecor.clear();
		for (int x = left; x <= right; ++x)
			if (visible(x, y))
			{
				visibleColumns.push_back(x);
				rowDecor.push_back(compositor.decorLayers(sceneMap, x + viewportX, y + viewportY, tierField.get()));
			}
		for (unsigned slot = 0; slot < TerrainVisual::Compositor::DecorSlots; ++slot)
			for (std::size_t column = 0; column < visibleColumns.size(); ++column)
			{
				const int x = visibleColumns[column];
				const auto &layer = rowDecor[column][slot];
				if (!layer.sprite)
					continue;
				if (pendingSprite != layer.sprite)
				{
					flush();
					pendingSprite = layer.sprite;
				}
				globalContainer->gfx->drawSprite(
					(x << 5) - TerrainVisual::decorOffsetX(layer.sprite->getW(layer.frame)),
					(y << 5) - TerrainVisual::decorOffsetY(layer.sprite->getH(layer.frame)) -
						TerrainVisual::Compositor::decorSlotRise(slot), layer.sprite, layer.frame);
			}
		for (int x : visibleColumns)
		{
			const auto &r = sceneMap.getResource(x + viewportX, y + viewportY);
			if (r.type != NO_RES_TYPE)
			{
				const auto &presentation =
					sceneMap.resourceRegistry().presentation(static_cast<ResourceId>(r.type));
				Sprite *sprite = catalog.sprite(static_cast<ResourceId>(r.type), capture);
				const int imgid =
					presentation.frame(r.amount, (x + viewportX) & sceneMap.getMaskW(),
									   (y + viewportY) & sceneMap.getMaskH(), sceneMap.tick);
				if (!sprite || imgid >= sprite->getFrameCount())
				{
					// Explicit missing-art marker; gameplay remains authoritative.
					flush();
					globalContainer->gfx->drawFilledRect((x << 5) + 8, (y << 5) + 8, 16, 16, 255, 0,
														 255);
					globalContainer->gfx->drawFilledRect((x << 5) + 12, (y << 5) + 12, 8, 8, 0, 0,
														 0);
					continue;
				}
				if (pendingSprite != sprite)
				{
					flush();
					pendingSprite = sprite;
				}
				const int dx = (sprite->getW(imgid) - 32) >> 1;
				const int dy = (sprite->getH(imgid) - 32) >> 1;
				globalContainer->gfx->drawSprite((x << 5) - dx, (y << 5) - dy, sprite, imgid);
			}
		}
	}
	flush();
}

void MapDrawer::drawMapDecorOccluders(int y, DecorDepth depth, int left, int right, int viewportX, int viewportY, int localTeam, Uint32 drawOptions, const SceneMap& sceneMap, MapRenderState *render)
{
	const auto &compositor = globalContainer->terrainCompositor(sceneMap.frozenAssetBundle());
	if (compositor.decorReach().up <= 0)
		return; // No decor rises above its cell.
	Uint32 visibleTeams = Team::teamNumberToMask(localTeam);
	if (globalContainer->isViewingGame()) visibleTeams = globalContainer->replayVisibleTeams;
	const int mapY = (y + viewportY) & sceneMap.getMaskH();
	const auto visible = [&](int x)
	{
		return (drawOptions & Game::DRAW_WHOLE_MAP) != 0 ||
			   sceneMap.isMapPartiallyDiscovered(x + viewportX - 1, y + viewportY - 1, x + viewportX + 1,
												 y + viewportY + 1, visibleTeams);
	};
	// The row's frames as drawMapResources recorded them this frame, when it did.
	const ResourceRowCache::Row *cached = nullptr;
	if (render && render->resourceRows)
	{
		const auto &rows = *render->resourceRows;
		if (rows.stamp.map == sceneMap.cacheKey() && rows.stamp.terrain == sceneMap.terrainRevision() &&
			rows.stamp.decor == compositor.decorSprite() && rows.rows.size() == std::size_t(sceneMap.getH()) &&
			rows.rows[mapY].built)
			cached = &rows.rows[mapY];
	}
	const auto tierField = cached ? nullptr : compositor.tierField(sceneMap);
	struct Tall
	{
		int x, slot, frame;
		GAGCore::Sprite *sprite;
	};
	std::vector<Tall> tall;
	std::vector<std::pair<int, int>> spans; // Screen pixel columns the tall decor covers.
	for (int x = left; x <= right; ++x)
	{
		const int mapX = (x + viewportX) & sceneMap.getMaskW();
		std::array<TerrainVisual::Compositor::DecorLayer, TerrainVisual::Compositor::DecorSlots> layers{};
		if (cached)
		{
			for (unsigned slot = 0; slot < layers.size(); ++slot)
				if (mapX < int(cached->decor[slot].frames.size()) && cached->decor[slot].frames[mapX] >= 0)
					layers[slot] = {compositor.decorSprite(), cached->decor[slot].frames[mapX]};
		}
		else
			layers = compositor.decorLayers(sceneMap, x + viewportX, y + viewportY, tierField.get());
		bool shown = false, checked = false;
		std::optional<bool> front;
		for (unsigned slot = 0; slot < layers.size(); ++slot)
		{
			const auto &layer = layers[slot];
			if (!layer.sprite || layer.frame < 0)
				continue;
			const int h = layer.sprite->getH(layer.frame);
			if (TerrainVisual::decorOffsetY(h) + TerrainVisual::Compositor::decorSlotRise(slot) <= 0)
				continue; // Within its cell: it hides nothing drawn behind it.
			if (depth != DecorDepth::All)
			{
				if (!front)
					front = compositor.decorInFront(sceneMap, x + viewportX, y + viewportY);
				if (*front != (depth == DecorDepth::Front))
					break;
			}
			if (!checked)
				shown = visible(x), checked = true;
			if (!shown)
				break;
			tall.push_back({x, int(slot), layer.frame, layer.sprite});
			const int w = layer.sprite->getW(layer.frame), left = (x << 5) - TerrainVisual::decorOffsetX(w);
			spans.push_back({left, left + w});
		}
	}
	if (tall.empty())
		return;
	// In the row's order: decor slot by slot, then the resources in front of it.
	std::stable_sort(tall.begin(), tall.end(), [](const Tall &a, const Tall &b) { return a.slot < b.slot; });
	GAGCore::Sprite *pending = nullptr;
	const auto use = [&](GAGCore::Sprite *sprite)
	{
		if (pending && pending != sprite)
			globalContainer->gfx->finishDrawingSprite(pending, 255);
		pending = sprite;
	};
	for (const auto &decor : tall)
	{
		use(decor.sprite);
		globalContainer->gfx->drawSprite(
			(decor.x << 5) - TerrainVisual::decorOffsetX(decor.sprite->getW(decor.frame)),
			(y << 5) - TerrainVisual::decorOffsetY(decor.sprite->getH(decor.frame)) -
				TerrainVisual::Compositor::decorSlotRise(unsigned(decor.slot)),
			decor.sprite, decor.frame);
	}
	auto &catalog = ResourceSprites::resolve(sceneMap.frozenResourceRegistry(), sceneMap.frozenAssetBundle());
	const bool capture = (drawOptions & Game::DRAW_TILED_CAPTURE) != 0;
	for (int x = left; x <= right; ++x)
	{
		const auto &r = sceneMap.getResource(x + viewportX, y + viewportY);
		if (r.type == NO_RES_TYPE)
			continue;
		const auto &presentation = sceneMap.resourceRegistry().presentation(static_cast<ResourceId>(r.type));
		GAGCore::Sprite *sprite = catalog.sprite(static_cast<ResourceId>(r.type), capture);
		const int imgid = presentation.frame(r.amount, (x + viewportX) & sceneMap.getMaskW(),
											 (y + viewportY) & sceneMap.getMaskH(), sceneMap.tick);
		if (!sprite || imgid >= sprite->getFrameCount())
			continue;
		const int w = sprite->getW(imgid), h = sprite->getH(imgid);
		const int rx = (x << 5) - ((w - 32) >> 1);
		if (std::none_of(spans.begin(), spans.end(), [&](const auto &span) { return rx < span.second && rx + w > span.first; }) ||
			!visible(x))
			continue;
		use(sprite);
		globalContainer->gfx->drawSprite(rx, (y << 5) - ((h - 32) >> 1), sprite, imgid);
	}
	if (pending)
		globalContainer->gfx->finishDrawingSprite(pending, 255);
}

void MapDrawer::drawMapOverview(int left, int top, int right, int bot, int viewportX, int viewportY, int localTeam, Uint32 drawOptions, const SceneMap& sceneMap, MapRenderState& render, bool showResources)
{
	const Uint8 alpha = Uint8(std::clamp(render.detail.terrainOverview, 0.f, 1.f) * 255);
	PERF_SCOPE_TIME(Terrain);
	Uint32 visibleTeams = Team::teamNumberToMask(localTeam);
	if (globalContainer->isViewingGame()) visibleTeams = globalContainer->replayVisibleTeams;
	const int columns = right-left+1, rows = bot-top+1;
	if (!render.overviewCache)
		render.overviewCache = std::make_unique<OverviewTerrainCache>();
	const bool complete = (drawOptions & (Game::DRAW_TILED_CAPTURE | Game::DRAW_COMPLETE_TERRAIN)) ||
		globalContainer->gfx->drawingOffscreen();
	// Fill the zoomed-out overview in the background from the first frame (under
	// the opening cloud bank), around the view and at the density the farthest
	// zoom draws, so a zoom out finds its pages ready. A one-shot draw has no
	// later frames to fill.
	if (!complete)
	{
		const double farCell = 32 * render.minimumZoom * globalContainer->gfx->getRasterScale();
		const int farSamples = render.minimumZoom > 0
			? OverviewTerrainCache::samplesFor(farCell, 0,
				int(std::max(globalContainer->gfx->getW(), globalContainer->gfx->getH()) / (32 * render.minimumZoom)) + 1,
				globalContainer->gfx->maximumTextureSize())
			: OverviewTerrainCache::FewSamples;
		render.overviewCache->prewarm(sceneMap, visibleTeams, drawOptions & Game::DRAW_WHOLE_MAP,
			(left + right) / 2 + viewportX, (top + bot) / 2 + viewportY, farSamples);
	}
	if (!alpha)
	{
		// Pages prewarmed for the zoom out go to the device ahead of it.
		if (!complete)
			render.overviewCache->uploadAhead();
		return;
	}
	// Size the image to what the screen can show: a cell's device pixels.
	const double pixelsPerCell = 32 * globalContainer->gfx->mapTransformScale() * globalContainer->gfx->getRasterScale();
	const int samples = OverviewTerrainCache::samplesFor(pixelsPerCell, render.overviewCache->samples(),
		std::max(columns, rows), globalContainer->gfx->maximumTextureSize());
	if (complete)
	{
		// A one-shot draw (export, capture) assembles the view into one image and
		// draws it once: drawn page by page, a view scaled far below a page per
		// pixel rounds every page edge and can leave the last row uncovered.
		if (!render.overview)
			render.overview = std::make_unique<GAGCore::DrawableSurface>(columns*samples, rows*samples);
		else if (render.overview->getW()!=columns*samples || render.overview->getH()!=rows*samples)
			render.overview->setRes(columns*samples, rows*samples);
		render.overviewCache->update(sceneMap, left, top, right, bot, viewportX, viewportY,
									 visibleTeams, drawOptions & Game::DRAW_WHOLE_MAP, samples, *render.overview,
									 showResources);
		globalContainer->gfx->drawSurface(left*32, top*32, columns*32, rows*32, render.overview.get(), alpha);
		return;
	}
	// Each page is its own texture: panning and zooming draw cached pages, and
	// interactive views compose missing cells on background workers.
	render.overview.reset();
	render.overviewCache->draw(sceneMap, left, top, right, bot, viewportX, viewportY, visibleTeams,
							   drawOptions & Game::DRAW_WHOLE_MAP, samples, *globalContainer->gfx, alpha, false,
							   render.overviewBackdropPages, showResources);
	// What the view left of the frame's upload allowance.
	render.overviewCache->uploadAhead();
	const auto &drawn = render.overviewCache->drawMetrics();
	render.fallback.overviewCells += drawn.cells;
	render.fallback.overviewOtherCells += drawn.other;
	render.fallback.overviewBaseCells += drawn.base;
	render.fallback.overviewHoleCells += drawn.holes;
	render.fallback.overviewFadingCells += drawn.fading;
}

void MapDrawer::drawMapTerritory(int left, int top, int right, int bot, int viewportX, int viewportY, int localTeam, Uint32 drawOptions, const PresentationFrame& scene, float opacity)
{
	// A wash strong enough to read over the terrain colours, inside a solid
	// border: the edge of a colour shows where a faint tint of it does not.
	opacity = std::clamp(opacity, 0.f, 1.f);
	const Uint8 alpha = Uint8(opacity * 84), borderAlpha = Uint8(opacity * 235);
	if (!alpha)
		return;
	PERF_SCOPE_TIME(Overlay);
	const SceneEntities &entities = scene.entities;
	const SceneMap &sceneMap = scene.map;
	Uint32 visibleTeams = entities.teams[localTeam].mask;
	if (globalContainer->isViewingGame()) visibleTeams = globalContainer->replayVisibleTeams;
	// Each cell of a coarse grid belongs to the team with the nearest building
	// within reach. Rebuilt per frame: a few hundred buildings stamp a few
	// dozen cells each, and only while the strategic view is showing.
	constexpr int Cell = 4, Reach = 10;
	const int gridW = std::max(1, sceneMap.getW()/Cell), gridH = std::max(1, sceneMap.getH()/Cell);
	static std::vector<Uint16> owner; // team in the high byte, squared distance in the low
	owner.assign(size_t(gridW)*gridH, 0xFFFF);
	for (const SnapshotBuilding &sceneBuilding : entities.buildings)
		{
			const SnapshotBuilding *building = &sceneBuilding;
			const int teamNumber = building->team;
			if (!entities.type(*building) || entities.type(*building)->isVirtual)
				continue;
			if (!(drawOptions & Game::DRAW_WHOLE_MAP) && !(entities.teams[teamNumber].mask & visibleTeams)
				&& !(building->seenByMask & visibleTeams))
				continue;
			const int centerX = (building->posX + entities.type(*building)->width/2)/Cell;
			const int centerY = (building->posY + entities.type(*building)->height/2)/Cell;
			const int reach = Reach/Cell;
			for (int dy=-reach; dy<=reach; dy++)
				for (int dx=-reach; dx<=reach; dx++)
				{
					const int distance = dx*dx+dy*dy;
					if (distance > reach*reach)
						continue;
					Uint16 &cell = owner[size_t((centerY+dy+gridH)%gridH)*gridW + (centerX+dx+gridW)%gridW];
					if (cell==0xFFFF || distance < (cell & 0xFF))
						cell = Uint16(teamNumber << 8 | distance);
				}
		}
	const auto rowAt = [&](int y)
	{
		const int cellY = ((y + viewportY) & sceneMap.getMaskH()) / Cell;
		return owner.data() + size_t(cellY) * gridW;
	};
	const auto teamAt = [&](const Uint16 *row, int x) -> int
	{
		const int cellX = ((x + viewportX) & sceneMap.getMaskW()) / Cell;
		const Uint16 cell = row[cellX];
		return cell==0xFFFF ? -1 : cell >> 8;
	};
	// Dark team colours vanish against dark ground, so every team's wash is
	// brought up to the same brightness, keeping its hue.
	const auto washColor = [&](int team, Uint8 a)
	{
		const GAGCore::Color &color = presentationColor(entities.teams[team].color);
		const int brightest = std::max({int(color.r), int(color.g), int(color.b), 1});
		const auto lift = [&](Uint8 channel) { return Uint8(std::min(255, 40 + channel * 215 / brightest)); };
		return GAGCore::Color(lift(color.r), lift(color.g), lift(color.b), a);
	};
	// The border keeps its width on screen: two points, in map pixels.
	GAGCore::GraphicContext *gfx = globalContainer->gfx;
	const int border = std::clamp(int(std::lround(2 * gfx->logicalUnitsPerPoint() / gfx->mapTransformScale())), 1, 16);
	const auto nextCell = [](int tile, int origin, int limit)
	{
		return std::min(tile + Cell - ((tile + origin) & (Cell - 1)), limit);
	};
	for (int y=top; y<=bot;)
	{
		// Ownership stays constant between coarse cell boundaries. Wash and
		// vertical borders can span the band. Horizontal borders sit at its ends.
		const int endY = nextCell(y, viewportY, bot+1);
		const auto *row = rowAt(y);
		for (int x=left; x<=right;)
		{
			const int team = teamAt(row, x);
			int end = nextCell(x, viewportX, right+1);
			while (end<=right && teamAt(row, end)==team)
				end = nextCell(end, viewportX, right+1);
			if (team>=0)
			{
				gfx->drawMapFill(x*32, y*32, end*32, endY*32, washColor(team, alpha));
				const GAGCore::Color edge = washColor(team, borderAlpha);
				if (teamAt(row, x-1)!=team)
					gfx->drawMapFill(x*32, y*32, x*32+border, endY*32, edge);
				if (teamAt(row, end)!=team)
					gfx->drawMapFill(end*32-border, y*32, end*32, endY*32, edge);
			}
			x = end;
		}
		for (const int adjacentY : {y-1, endY})
		{
			const auto *adjacent = rowAt(adjacentY);
			if (adjacent == row)
				continue;
			const int edgeY = adjacentY<y ? y*32 : endY*32-border;
			for (int x=left; x<=right;)
			{
				const int team = teamAt(row, x);
				int end = nextCell(x, viewportX, right+1);
				if (team>=0 && teamAt(adjacent, x)!=team)
				{
					while (end<=right && teamAt(row, end)==team && teamAt(adjacent, end)!=team)
						end = nextCell(end, viewportX, right+1);
					gfx->drawMapFill(x*32, edgeY, end*32, edgeY+border, washColor(team, borderAlpha));
				}
				x = end;
			}
		}
		y = endY;
	}
}

void MapDrawer::drawMapDebugAreas(int left, int top, int right, int bot, int sw, int sh, int viewportX, int viewportY, int localTeam, Uint32 drawOptions, ViewState& view)
{
	const PresentationFrame& scene = view.drawnScene();
	const SceneMap& map = scene.map;
	const auto& selected = scene.entities.selectedBuilding;
	if (!selected.verbose) return;
	for (int y=top-1; y<=bot; ++y)
		for (int x=left-1; x<=right; ++x)
		{
			if (!selected.debugGradient.empty())
				globalContainer->gfx->drawString(x*32, y*32, globalContainer->littleFont,
					selected.debugGradient[map.coordToIndex(x+viewportX, y+viewportY)]);
			globalContainer->littleFont->pushStyle(Font::Style(Font::STYLE_NORMAL, 192, 192, 192));
			globalContainer->gfx->drawString(x*32, y*32+16, globalContainer->littleFont, (x+viewportX)&map.getMaskW());
			globalContainer->gfx->drawString(x*32+16, y*32+8, globalContainer->littleFont, (y+viewportY)&map.getMaskH());
			globalContainer->littleFont->popStyle();
		}
}

/**
 * Draws the visible (viewport) part of the given map
 */
void MapDrawer::drawMapAreas(int left, int top, int right, int bot, int sw, int sh, int viewportX, int viewportY, int localTeam, Uint32 drawOptions, ViewState& view, const SceneMap& sceneMap, bool advanceAnimation)
{
	PERF_SCOPE_TIME(Overlay);
	int &areaAnimationTick = view.render.areaAnimationTick;

	if ((drawOptions & Game::DRAW_AREA) != 0 && (!globalContainer->isViewingGame() || globalContainer->replayShowAreas))
	{
		drawMapArea(left, top, right, bot, sw, sh, viewportX, viewportY, localTeam, drawOptions, sceneMap, &SceneMap::isForbiddenInDisplayedView, areaAnimationTick, ForbiddenArea, view.render, view.displayedAreas ? &(*view.displayedAreas)[0] : nullptr);
		drawMapArea(left, top, right, bot, sw, sh, viewportX, viewportY, localTeam, drawOptions, sceneMap, &SceneMap::isGuardAreaInDisplayedView, areaAnimationTick, GuardArea, view.render, view.displayedAreas ? &(*view.displayedAreas)[1] : nullptr);
		drawMapArea(left, top, right, bot, sw, sh, viewportX, viewportY, localTeam, drawOptions, sceneMap, &SceneMap::isClearAreaInDisplayedView, areaAnimationTick, ClearingArea, view.render, view.displayedAreas ? &(*view.displayedAreas)[2] : nullptr);
		drawMapArea(left, top, right, bot, sw, sh, viewportX, viewportY, localTeam, drawOptions, sceneMap, &SceneMap::isFarmAreaInDisplayedView, areaAnimationTick, FarmArea, view.render, view.displayedAreas ? &(*view.displayedAreas)[3] : nullptr);
		for (int y=top; y<bot; y++)
			for (int x=left; x<right; x++)
			{
				if((drawOptions & Game::DRAW_NO_RESOURCE_GROWTH_AREAS) != 0)
				{
					if(!sceneMap.canResourcesGrow(x+viewportX, y+viewportY))
					{
						globalContainer->gfx->drawLine((x<<5), 8+(y<<5), 32+(x<<5), 8+(y<<5), 128, 64, 0);
						globalContainer->gfx->drawLine((x<<5), 16+(y<<5), 32+(x<<5), 16+(y<<5), 128, 64, 0);
						globalContainer->gfx->drawLine((x<<5), 24+(y<<5), 32+(x<<5), 24+(y<<5), 128, 64, 0);

						if (sceneMap.canResourcesGrow(x+viewportX, y+viewportY-1))
							globalContainer->gfx->drawHorzLine((x<<5), (y<<5), 32, 255, 128, 0);
						if (sceneMap.canResourcesGrow(x+viewportX, y+viewportY+1))
							globalContainer->gfx->drawHorzLine((x<<5), 32+(y<<5), 32, 255, 128, 0);

						if (sceneMap.canResourcesGrow(x+viewportX-1, y+viewportY))
							globalContainer->gfx->drawVertLine((x<<5), (y<<5), 32, 255, 128, 0);
						if (sceneMap.canResourcesGrow(x+viewportX+1, y+viewportY))
							globalContainer->gfx->drawVertLine(32+(x<<5), (y<<5), 32, 255, 128, 0);
						}
				}
			}
		if (advanceAnimation) areaAnimationTick += view.render.areaClock.advance(false);
	}
}

/**
 * Draws the visible (viewport) part of the given map
 */
void MapDrawer::drawMapArea(int left, int top, int right, int bot, int sw,
		int sh, int viewportX, int viewportY, int localTeam,
		Uint32 drawOptions, const SceneMap& map, bool (SceneMap::*mapIs)(int, int) const, int areaAnimationTick,
		AreaType areaType, const MapRenderState& render, const Utilities::BitArray* preview)
{
    const auto is=[&](int x,int y){return preview ? preview->get(map.coordToIndex(x,y)) : (map.*mapIs)(x,y);};
	Sprite* sprite;
	GAGCore::Color c;
	switch (areaType)
	{
		case ClearingArea: sprite = globalContainer->areaClearing; c = GAGCore::Color(255,255,0); break;
		case ForbiddenArea: sprite = globalContainer->areaForbidden; c = GAGCore::Color(255,0,0); break;
		case GuardArea: sprite = globalContainer->areaGuard; c = GAGCore::Color(0,0,255); break;
		case FarmArea: sprite = globalContainer->areaFarm; c = GAGCore::Color(110,240,120); break;
		default: assert(false);
	}
	// Zoomed out, the pattern is noise and a one-pixel outline is most of a
	// tile, so the zone becomes a flat tint: an area keeps its shape at any
	// scale where a line cannot. The tint steps back in the strategic view
	// unless the player is painting zones.
	const ZoomDetail &detail = render.detail;
	const int patternAlpha = int(detail.zonePattern * 255);
	const float tintStrength = render.zonesEmphasised ? 0.45f : 0.45f - 0.2f * detail.strategic;
	const GAGCore::Color tint(c.r, c.g, c.b, Uint8(detail.zoneTint * tintStrength * 255));
	const GAGCore::Color outline(c.r, c.g, c.b, Uint8(detail.zoneOutline * 255));
	for (int y=top; y<bot; y++)
	{
		for (int x=left; x<right; x++)
		{
			if (is(x+viewportX, y+viewportY))
			{
				if (tint.a)
				{
					// One fill per horizontal run of zone tiles.
					int end = x+1;
					while (end<right && is(end+viewportX, y+viewportY))
						end++;
					if (x==left || !is(x-1+viewportX, y+viewportY))
						globalContainer->gfx->drawMapFill(x*32, y*32, end*32, (y+1)*32, tint);
				}
				if (patternAlpha)
				{
					int randId = (x+viewportX) * 7919 + (y+viewportY) * 17;
					int frame = ((randId + areaAnimationTick) % (sprite->getFrameCount() * 2)) / 2;
					globalContainer->gfx->drawSprite((x<<5), (y<<5), sprite, frame, patternAlpha);
				}
				if (!outline.a)
					continue;

				if (!is(x+viewportX, y+viewportY-1))
					globalContainer->gfx->drawMapBoundary(x*32, y*32, (x+1)*32, y*32, outline, detail.zoneStrokeMaxPoints);
				if (!is(x+viewportX, y+viewportY+1))
					globalContainer->gfx->drawMapBoundary(x*32, (y+1)*32, (x+1)*32, (y+1)*32, outline, detail.zoneStrokeMaxPoints);

				if (!is(x+viewportX-1, y+viewportY))
					globalContainer->gfx->drawMapBoundary(x*32, y*32, x*32, (y+1)*32, outline, detail.zoneStrokeMaxPoints);
				if (!is(x+viewportX+1, y+viewportY))
					globalContainer->gfx->drawMapBoundary((x+1)*32, y*32, (x+1)*32, (y+1)*32, outline, detail.zoneStrokeMaxPoints);
			}
		}
	}
	globalContainer->gfx->finishDrawingSprite(sprite, patternAlpha);
}

void MapDrawer::drawMapScriptAreas(int left, int top, int right, int bot, int viewportX, int viewportY, const SceneMap& map)
{
	for (int y=top; y<bot; y++)
		for (int x=left; x<right; x++)
		{
			std::stringstream str;
			for(int n=0; n<9; ++n)
			{
				if(map.isPointSet(n, x+viewportX, y+viewportY))
				{
					str.str("");
					str<<n+1;
					globalContainer->gfx->drawString((x<<5)+(n%3)*10, (y<<5)+(n/3)*10, globalContainer->littleFont, str.str());

					globalContainer->gfx->drawHorzLine((x<<5), (y<<5), 32, 64, 255, 255);
					globalContainer->gfx->drawHorzLine((x<<5), 32+(y<<5), 32, 64, 255, 255);

					globalContainer->gfx->drawVertLine((x<<5), (y<<5), 32, 64, 255, 255);
					globalContainer->gfx->drawVertLine(32+(x<<5), (y<<5), 32, 64, 255, 255);
				}
			}
		}
}
