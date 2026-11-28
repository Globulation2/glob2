// SPDX-License-Identifier: GPL-3.0-or-later
#include <SpriteLoad.h>
#include <chrono>
#include "GraphicContextPrivate.h"
#include "SpriteHighResolution.h"
#include <Toolkit.h>
#include <RenderDevice.h>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace GAGCore {
namespace {
struct Source {
    std::string path;
    bool rotated = false;
    bool shadow = false; // the optional shadow layer (Sprite::shadowFrame)
    unsigned first = 0, count = 1;
    int width = 0, height = 0;
    bool packed = false;
};
struct Sources { std::vector<Source> entries; size_t frames = 0; bool sheets = false; };
std::shared_ptr<const Sources> discover(const AssetLoader::Directory& directory, std::shared_ptr<const AssetLoader::Bytes> index, const std::string& name, bool sheets) {
    auto result = std::make_shared<Sources>();
    if (sheets) {
        if (index && index->size() <= 1024 * 1024) {
            std::istringstream input(std::string(index->begin(), index->end()));
            result->sheets = true;
            std::string line;
            size_t manifestBytes = 0;
            bool packed = false;
            while (std::getline(input, line)) {
                if (line.ends_with('\r')) line.pop_back();
                manifestBytes += line.size();
                if (manifestBytes > 1024 * 1024) break;
                if (line.empty() || line[0] == '#') continue;
                Source entry; std::string layer;
                std::istringstream fields(line);
                if (line == "GLOB2_SPRITES 2" && manifestBytes == line.size()) {
                    packed = true;
                    continue;
                }
                fields >> entry.path >> layer >> entry.first;
                bool valid = bool(fields);
                if (packed) {
                    PackedSpriteFrame frame;
                    valid = valid && PackedSpriteFrame::parse(entry.path, frame);
#ifdef __EMSCRIPTEN__
                    // Startup sprites cannot wait for the isolated decoder.
                    valid = valid && !frame.count;
#endif
                    entry.width = int(frame.cropWidth);
                    entry.height = int(frame.cropHeight);
                    entry.packed = true;
                } else {
                    valid = valid && bool(fields >> entry.count >> entry.width >> entry.height) &&
                        entry.path.ends_with(".webp") && entry.path.find_first_of("/\\:") == std::string::npos;
                }
                std::string extra;
                if (!valid || (fields >> extra) || (layer != "image" && layer != "rotated" && layer != "shadow") || !entry.count ||
                    entry.first >= 65536 || entry.count > 65536 - entry.first ||
                    entry.width <= 0 || entry.height <= 0 || entry.width > 4096 || entry.height > 4096) {
                    result->entries.clear(); break;
                }
                entry.path = name.substr(0, name.rfind('/') + 1) + entry.path;
                entry.rotated = layer == "rotated";
                entry.shadow = layer == "shadow";
                // A shadow layer never adds frames: it belongs to a frame the
                // image or rotated layers have.
                if (!entry.shadow) result->frames = std::max(result->frames, size_t(entry.first) + entry.count);
                result->entries.push_back(std::move(entry));
            }
            if (!result->entries.empty() && manifestBytes <= 1024 * 1024) return result;
            result->entries.clear(); result->frames = 0; result->sheets = false;
        }
    }
    // Enumerate once per directory rather than opening the next frame and
    // decoding it before discovering subsequent work. Earlier directories win.
    const auto slash = name.rfind('/');
    const auto prefix = name.substr(slash == std::string::npos ? 0 : slash + 1);
    for (unsigned frame = 0; frame < 65536; ++frame) {
        bool found = false;
        for (bool rotated : {false, true}) {
            const auto file = prefix + std::to_string(frame) + (rotated ? "r.webp" : ".webp");
            if (!std::binary_search(directory.names.begin(), directory.names.end(), file)) continue;
            found = true;
            result->entries.push_back({name + std::to_string(frame) + (rotated ? "r.webp" : ".webp"), rotated, false, frame});
        }
        if (!found) break;
        const auto shadow = prefix + std::to_string(frame) + "s.webp";
        if (std::binary_search(directory.names.begin(), directory.names.end(), shadow))
            result->entries.push_back({name + std::to_string(frame) + "s.webp", false, true, frame});
        result->frames = frame + 1;
    }
    return result;
}
struct Prepared {
    std::vector<std::shared_ptr<const AssetImage>> images, rotated, shadows;
    std::shared_ptr<AssetImage> atlas;
    int cellWidth = 0, cellHeight = 0, columns = 0;
};
// Compute the allocation plan once for both admission and preparation. Variable
// frame atlases use the largest frame in every cell, not the sum of input areas.
struct PreparedLayout {
    int width = 0, height = 0, columns = 0, rows = 0;
    size_t workingBytes = 0;
    bool atlas = false;
};
PreparedLayout preparedLayout(const Sources& sources, const std::vector<AssetLoader::Handle<AssetImage>>& handles,
        int maxTextureSize, bool variableAtlas) {
    PreparedLayout layout;
    layout.workingBytes = sources.frames * 2 * sizeof(std::shared_ptr<const AssetImage>);
    size_t imageFrames = 0;
    bool eligible = maxTextureSize != 0;
#if defined(GLOB2_WEBGL2) || SDL_BYTEORDER == SDL_BIG_ENDIAN
    constexpr size_t pixelBytes = 8; // CPU surface and upload copy
#else
    constexpr size_t pixelBytes = 4;
#endif
    for (size_t i = 0; i < sources.entries.size(); ++i) {
        const auto& entry = sources.entries[i];
        const auto image = handles[i].get();
        if (!image) throw std::runtime_error("Sprite image unavailable: " + entry.path);
        const int width = sources.sheets ? entry.width : image->surface->w;
        const int height = sources.sheets ? entry.height : image->surface->h;
        if (sources.sheets && !entry.packed)
            layout.workingBytes += size_t(width) * height * entry.count * pixelBytes + entry.count * sizeof(AssetImage);
        if (entry.shadow) continue; // CPU-only layer, never in the frame atlas
        if (entry.rotated) { eligible = false; continue; }
        imageFrames += entry.count;
        if (layout.width && !variableAtlas && (layout.width != width || layout.height != height)) eligible = false;
        layout.width = std::max(layout.width, width);
        layout.height = std::max(layout.height, height);
    }
    eligible = eligible && imageFrames == sources.frames;
    layout.columns = int(std::ceil(std::sqrt(sources.frames)));
    layout.rows = layout.columns ? (int(sources.frames) + layout.columns - 1) / layout.columns : 0;
    layout.atlas = eligible && (layout.width + 2) * layout.columns <= maxTextureSize &&
        (layout.height + 2) * layout.rows <= maxTextureSize;
    if (layout.atlas)
        layout.workingBytes += size_t(layout.width + 2) * layout.columns * (layout.height + 2) * layout.rows * pixelBytes;
    return layout;
}
std::shared_ptr<const Prepared> cut(const Sources& sources, const std::vector<AssetLoader::Handle<AssetImage>>& handles, int maxTextureSize, bool variableAtlas) {
    const auto layout = preparedLayout(sources, handles, maxTextureSize, variableAtlas);
    auto result = std::make_shared<Prepared>();
    result->images.resize(sources.frames); result->rotated.resize(sources.frames); result->shadows.resize(sources.frames);
    for (size_t s = 0; s < sources.entries.size(); ++s) {
        const auto &entry = sources.entries[s];
        auto image = handles[s].get();
        if (!image) throw std::runtime_error("Sprite image unavailable: " + entry.path);
        const auto *sheet = image->surface;
        const auto columns = entry.width ? sheet->w / entry.width : 1;
        if (sources.sheets && !entry.packed && (!columns || sheet->w % entry.width ||
            std::uint64_t((entry.count + columns - 1) / columns) * entry.height > unsigned(sheet->h)))
            throw std::runtime_error("Invalid sprite sheet: " + entry.path);
        for (unsigned i = 0; i < entry.count; ++i) {
            if (entry.shadow && entry.first + i >= sources.frames) break; // a shadow of no frame
            auto &target = entry.shadow ? result->shadows[entry.first + i] :
                entry.rotated ? result->rotated[entry.first + i] : result->images[entry.first + i];
            if (target) throw std::runtime_error("Duplicate sprite frame: " + entry.path);
            if (!sources.sheets || entry.packed) { target = image; continue; }
            auto *tile = SDL_CreateSurface(entry.width, entry.height, SDL_PIXELFORMAT_ARGB8888);
            if (!tile) throw std::runtime_error(SDL_GetError());
            auto owned = std::make_shared<AssetImage>(tile);
            for (int row = 0; row < entry.height; ++row)
                std::memcpy(static_cast<unsigned char*>(tile->pixels) + row * tile->pitch,
                    static_cast<unsigned char*>(sheet->pixels) + ((i / columns) * entry.height + row) * sheet->pitch +
                        (i % columns) * entry.width * 4, entry.width * 4);
            owned->prepareUpload(false);
            target = std::move(owned);
        }
    }
    for (size_t i = 0; i < sources.frames; ++i)
        if (!result->images[i] && !result->rotated[i]) throw std::runtime_error("Missing sprite frame");
    if (layout.atlas) {
        const auto width = layout.width, height = layout.height;
        const auto columns = layout.columns, rows = layout.rows;
        auto *atlas = SDL_CreateSurface((width + 2) * columns, (height + 2) * rows, SDL_PIXELFORMAT_ARGB8888);
        if (!atlas) throw std::runtime_error(SDL_GetError());
        result->atlas = std::make_shared<AssetImage>(atlas);
        result->cellWidth = width + 2; result->cellHeight = height + 2; result->columns = columns;
        for (size_t i = 0; i < result->images.size(); ++i) {
            const auto *input = result->images[i]->surface;
            const int x = int(i % columns) * (width + 2) + 1, y = int(i / columns) * (height + 2) + 1;
            for (int row = -1; row <= input->h; ++row) {
                const auto *source = static_cast<const unsigned char*>(input->pixels) + std::clamp(row, 0, input->h - 1) * input->pitch;
                auto *dest = static_cast<unsigned char*>(atlas->pixels) + (y + row) * atlas->pitch + (x - 1) * 4;
                std::memcpy(dest, source, 4);
                std::memcpy(dest + 4, source, input->w * 4);
                std::memcpy(dest + (input->w + 1) * 4, source + (input->w - 1) * 4, 4);
            }
        }
    }
    if (result->atlas) result->atlas->prepareUpload(false);
    return result;
}
}
struct SpriteLoad::Impl {
    std::string name, failure;
    bool variableAtlas = false, retried = false, complete = false, deferOptionalHD = false;
    AssetLoader::Handle<Sources> discovery;
    AssetLoader::Handle<Prepared> prepared;
    std::vector<AssetLoader::Handle<AssetImage>> images;
    HighResolutionInputs highResolution;
    std::shared_ptr<const Sources> sources;
    std::shared_ptr<const Prepared> pixels;
    std::unique_ptr<Sprite> sprite;
    size_t frame = 0;
    int maxTextureSize = 0;
    double finishedWeight = 0; // progressTotal() once complete
    bool inputsQueued = false;
};
SpriteLoad::SpriteLoad(std::string name, bool variableAtlas) : impl(std::make_unique<Impl>()) {
    impl->name = std::move(name); impl->variableAtlas = variableAtlas;
    if(_gc && _gc->renderDevice())impl->maxTextureSize=std::min(2048,_gc->renderDevice()->capabilities().maximumTextureSize);
#ifdef HAVE_OPENGL
    if (_gc && (_gc->getOptionFlags() & GraphicContext::USEGPU))
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &impl->maxTextureSize);
#endif

    // Terrain composition reads CPU pixels; source frame atlases and uploads
    // are unnecessary until an editor icon explicitly draws a source.
    if (Sprite::highResolutionDeferred(impl->name)) impl->maxTextureSize = 0;
    auto &loader = Toolkit::assets();
    auto directory = loader.requestDirectory((impl->name.find('/') == std::string::npos ? std::string() : impl->name.substr(0, impl->name.rfind('/'))));
    auto index = loader.requestBytes(impl->name + ".sheet");
    impl->discovery = loader.request<Sources>("sprite-index:" + impl->name, {directory.dependency(), index.dependency(false)},
        [directory, index, name = impl->name] { return discover(*directory.get(), index.get(), name, true); });
}
SpriteLoad::~SpriteLoad() = default;
bool SpriteLoad::poll(std::chrono::milliseconds budget) {
    return pollUntil(std::chrono::steady_clock::now() + budget);
}
bool SpriteLoad::pollUntil(std::chrono::steady_clock::time_point deadline) {
    if (impl->complete) return true;
    if (std::chrono::steady_clock::now() >= deadline) return false;
    auto &loader = Toolkit::assets();
    auto advanceInputs = [&] {
        if (std::chrono::steady_clock::now() < deadline)
            loader.poll(std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count());
    };
    if (!impl->sources) {
        if (impl->discovery.pending()) { advanceInputs(); return false; }
        impl->sources = impl->discovery.get();
        if (!impl->sources || !impl->sources->frames) {
            impl->failure = "No frames for sprite: " + impl->name; impl->finishedWeight = 1; impl->complete = true; return true;
        }
    }
    if (!impl->inputsQueued) {
        // Queue the inputs within the caller's budget: a sheet of thousands of
        // frame files would otherwise hold the presentation thread for a
        // second (several on a cold disk), with the loading screen frozen.
        const auto &entries = impl->sources->entries;
        while (impl->images.size() < entries.size()) {
            if (impl->images.size() % 32 == 0 && std::chrono::steady_clock::now() >= deadline) return false;
            const auto &source = entries[impl->images.size()];
            if (source.packed) {
                PackedSpriteFrame location;
                PackedSpriteFrame::parse(source.path.substr(source.path.find_last_of('/') + 1), location);
                impl->images.push_back(location.request(loader, source.path, false, AssetLoader::Priority::Required));
            } else
                impl->images.push_back(loader.requestImage(source.path));
        }
        std::vector<AssetLoader::Dependency> dependencies;
        dependencies.reserve(impl->images.size());
        for (const auto &image : impl->images) dependencies.push_back(image.dependency());
        impl->prepared = loader.requestEstimated<Prepared>("sprite-pixels:" + impl->name + (impl->retried ? ":frames" : ":sheets") + ":" + std::to_string(impl->maxTextureSize) + (impl->variableAtlas ? ":variable" : ":equal"),
            std::move(dependencies), [sources = impl->sources, images = impl->images, maximum = impl->maxTextureSize, variable = impl->variableAtlas] { return cut(*sources, images, maximum, variable); },
            [sources = impl->sources, images = impl->images, maximum = impl->maxTextureSize, variable = impl->variableAtlas] {
                return preparedLayout(*sources, images, maximum, variable).workingBytes;
            });
        // Establish native preparation before queuing the optional HD frames,
        // so the private sprite can consume their output as decoding proceeds.
        impl->deferOptionalHD = Sprite::highResolutionDeferred(impl->name) ||
            !highResolutionWantedAtLoad(impl->name) ||
            highResolutionNeedsAsyncLoad(impl->name, impl->sources->frames);
        if (!impl->deferOptionalHD)
            impl->highResolution = prefetchHighResolutionIncremental(impl->name, impl->sources->frames);
        impl->inputsQueued = true;
    }
    if (!impl->pixels) {
        if (impl->prepared.pending()) { advanceInputs(); return false; }
        impl->pixels = impl->prepared.take();
        if (!impl->pixels) impl->pixels = impl->prepared.get();
        if (!impl->pixels) {
            if (impl->sources->sheets && !impl->retried) {
                impl->retried = true; impl->sources.reset(); impl->images.clear(); impl->prepared = {}; impl->inputsQueued = false;
                auto directory = loader.requestDirectory((impl->name.find('/') == std::string::npos ? std::string() : impl->name.substr(0, impl->name.rfind('/'))));
                impl->discovery = loader.request<Sources>("sprite-frame-index:" + impl->name, {directory.dependency()},
                    [directory, name = impl->name] { return discover(*directory.get(), {}, name, false); });
                return false;
            }
            impl->failure = "Cannot prepare sprite: " + impl->name + ": " + impl->prepared.error();
            impl->finishedWeight = progressTotal(); impl->complete = true; return true;
        }
        impl->images.clear(); impl->prepared = {};
        impl->sprite = std::make_unique<Sprite>();
        impl->sprite->atlasVariableSizes=impl->variableAtlas;
        impl->sprite->fileName = impl->name;
        impl->sprite->dynamicTeamColor = impl->name == "data/gfx/unit";
    }
    while (impl->frame < impl->sources->frames && std::chrono::steady_clock::now() < deadline) {
        if (!impl->deferOptionalHD &&
            !highResolutionFrameReady(impl->name, impl->frame, impl->highResolution)) {
            advanceInputs(); return false;
        }
        auto adopt = [&](const std::shared_ptr<const AssetImage>& image) -> DrawableSurface* {
            if (!image) return nullptr;
            // Prepared frames can be shared by several requests; isolate mutable
            // live pixels. The copy happens once, with no format conversion.
            const bool exclusive = impl->pixels.use_count() == 1 && image.use_count() == 1;
            const bool prepareGPU = !Sprite::highResolutionDeferred(impl->name) && !impl->pixels->atlas;
            auto result = DrawableSurface::fromAssetImage(*image, exclusive, prepareGPU);
            // Decoded frames are final: device snapshots share their pixels.
            result->freezePixels();
            if (prepareGPU) result->prepareTexture();
            return result.release();
        };
        const auto frame = impl->frame++;
        impl->sprite->images.push_back(adopt(impl->pixels->images[frame]));
        auto *rotated = adopt(impl->pixels->rotated[frame]);
        impl->sprite->rotated.push_back(rotated ? new Sprite::RotatedImage(rotated) : nullptr);
        // Shadow layers keep CPU pixels for the shadow mask and never upload.
        if (const auto &shadow = impl->pixels->shadows[frame])
            impl->sprite->shadowImages.push_back(DrawableSurface::fromAssetImage(*shadow, false, false));
        else impl->sprite->shadowImages.emplace_back();
        if (impl->deferOptionalHD) {
            impl->sprite->experimentImages.push_back(nullptr);
            impl->sprite->experimentRotated.push_back(nullptr);
        } else impl->sprite->appendHighResolutionFrame(frame, *impl->sprite, impl->highResolution);
    }
    if (impl->frame != impl->sources->frames || std::chrono::steady_clock::now() >= deadline) return false;
    if (!impl->deferOptionalHD &&
        (!highResolutionAtlasReady(impl->name, impl->highResolution) || impl->highResolution.pending())) {
        advanceInputs(); return false;
    }
    const bool uncolored = std::all_of(impl->sprite->rotated.begin(), impl->sprite->rotated.end(), [](auto p) { return !p; });
    bool adoptedAtlas=false;
    if(impl->pixels->atlas) {
        const bool modern=_gc && _gc->renderDevice();
        bool legacy=false;
#ifdef HAVE_OPENGL
        legacy=_gc && (_gc->getOptionFlags() & GraphicContext::USEGPU);
#endif
        const auto *pixels=impl->pixels->atlas->surface;
        auto lease=modern?reserveSpriteAtlasMemory(std::size_t(pixels->pitch)*pixels->h):nullptr;
        if(legacy || lease) {
            auto atlas=DrawableSurface::fromAssetImage(*impl->pixels->atlas,impl->pixels.use_count()==1,legacy);
            atlas->freezePixels(); // Replaced whole, never written in place.
#ifdef HAVE_OPENGL
            if(legacy)atlas->uploadToTexture();
#endif
            for(std::size_t i=0;i<impl->sprite->images.size();++i) {
                auto *image=impl->sprite->images[i];
                SDL_Rect region{int(i%impl->pixels->columns)*impl->pixels->cellWidth+1,
                    int(i/impl->pixels->columns)*impl->pixels->cellHeight+1,image->sdlsurface->w,image->sdlsurface->h};
                impl->sprite->atlasRegions.push_back(region);
                impl->sprite->atlasStamps.push_back({image->lifetimeIdentity(),image->contentRevision(),region.w,region.h});
                if(legacy) {
                    image->textureInfo=TextureInfo{impl->sprite.get(),region.x,region.y,region.w,region.h};
                    image->texMultX=atlas->texMultX;image->texMultY=atlas->texMultY;
                }
            }
            impl->sprite->atlas=std::move(atlas);impl->sprite->atlasMemory=std::move(lease);adoptedAtlas=true;
#if defined(HAVE_OPENGL) && !defined(GLOB2_WEBGL2)
            if(legacy){glGenBuffers(1,&impl->sprite->vbo);glGenBuffers(1,&impl->sprite->texCoordBuffer);impl->sprite->bufferGeneration=_gc->getGLContextGeneration();}
#endif
        }
    }
    if(!adoptedAtlas && uncolored && !Sprite::highResolutionDeferred(impl->name))
        impl->sprite->createTextureAtlas(impl->variableAtlas);
    impl->sprite->recomputeBlockCompleteHD();
    if (!impl->deferOptionalHD) impl->sprite->createHighResolutionAtlas(impl->highResolution);
    impl->sprite->registerLoaded();
    impl->finishedWeight = progressTotal();
    impl->pixels.reset(); impl->sources.reset(); impl->prepared = {}; impl->images.clear(); impl->highResolution.clear();
    impl->complete = true;
    return true;
}
bool SpriteLoad::failed() const { return !impl->failure.empty(); }
std::string SpriteLoad::error() const { return impl->failure; }
std::unique_ptr<Sprite> SpriteLoad::take() { return impl->complete ? std::move(impl->sprite) : nullptr; }
size_t SpriteLoad::completed() const { return impl->frame; }
size_t SpriteLoad::total() const { return impl->sources ? impl->sources->frames : impl->frame; }
double SpriteLoad::progressTotal() const {
    if (impl->complete) return impl->finishedWeight;
    // The index may be read before this load is next polled.
    auto sources = impl->sources ? impl->sources : impl->discovery.get();
    return sources ? double(sources->entries.size() + 1) : 0;
}
double SpriteLoad::progressDone() const {
    if (impl->complete) return impl->finishedWeight;
    if (!impl->sources) return 0;
    // Input handles are released once the prepared pixels arrive.
    if (impl->pixels) return double(impl->sources->entries.size());
    return double(std::count_if(impl->images.begin(), impl->images.end(), [](const auto& image) { return !image.pending(); }));
}
}
