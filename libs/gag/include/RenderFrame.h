// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <RenderResources.h>
#include <functional>
#include <optional>
#include <span>
#include <array>
#include <deque>
#include <vector>

namespace GAGCore
{
namespace detail { SDL_Rect intersectTargetScissor(SDL_Rect, const std::optional<SDL_Rect> &); }
struct RenderTransform
{
    float scale = 1, x = 0, y = 0;
    std::optional<SDL_Rect> bounds;
};
struct WorldVertex
{
    float position[4], color[3], uv[2], normal[3];
};
static_assert(sizeof(WorldVertex) == 48);
static_assert(offsetof(WorldVertex, position) == 0 && offsetof(WorldVertex, color) == 16 &&
    offsetof(WorldVertex, uv) == 28 && offsetof(WorldVertex, normal) == 36);
struct WorldMaterial
{
    // Column-major; X/Y [-1,+1], depth [0,1]. Backend shader handles API Z.
    std::array<float, 16> projection{};
    std::array<float, 4> uvTransform{1, 1, 0, 0};
    std::array<float, 4> sunSpecular{0, 0, 1, 0};
    bool operator==(const WorldMaterial &) const = default;
};
struct SkinPose
{
    std::array<float,512> bones{};
    std::array<float,16> view{};
    std::array<float,9> normalView{};
};
struct SkinMaterial
{
    float shell = 0, furLength = 0, shellDepth = 0;
    std::array<float,2> region{0,0};
    std::shared_ptr<const SkinPose> pose;
};
struct SeamConstants
{
    std::int32_t height=0, cast=0, castWidth=0, fringe=0, fringeWidth=0;
    std::array<std::uint8_t,3> fringeColor{};
    // Sunken material (TerrainVisual::Seam::wall): zero wall disables.
    std::int32_t wall=0, abyss=256, wallLuma=40;
    std::array<std::uint8_t,3> wallColor{};
};
// Mirrors TerrainVisual::Surf; period zero disables surf for the slot.
struct SurfConstants
{
    std::int32_t period=0, reach=0, foam=0, foamWidth=0, shallow=0, shallowWidth=0, wet=0, wetWidth=0;
    std::array<std::uint8_t,3> shallowColor{}, foamColor{};
    std::int32_t ticks=1;
    // Shore calm: Q8 strength in bits 24-31 (zero disables) over the mean RGB.
    std::uint32_t calm=0;
    // Q8 strength of surf washing against this slot's material as land.
    std::int32_t land=256;
};
struct CoverageSample
{
    std::array<std::uint16_t,3> others{};
    std::uint16_t margin=0;
    std::uint8_t slots=0;
};
struct CoverageData
{
    std::uint64_t identity=0, revision=0;
    std::uint32_t width=0,height=0;
    std::vector<CoverageSample> samples;
};
// Composition preserves the CPU straight-RGBA integer reference; the target
// descriptor selects the final straight or premultiplied representation.
struct WeightedComposeData
{
    std::array<TextureSnapshot,4> materials;
    std::array<SeamConstants,4> seams;
    std::array<SurfConstants,4> surfs;
    // Q8 world pixels of the cell origin and the surf animation time.
    std::int32_t surfOriginX=0, surfOriginY=0;
    std::uint32_t surfTime=0;
    // Q8 shore calm of the cell's corners, top-left in the low byte.
    std::uint32_t shoreCalm=0;
    // Drop of the cell's sunken corners (Recipe::drop), packed the same way.
    std::uint32_t drop=0;
    // Their distances from the rim to the left (Recipe::reach).
    std::uint32_t reach=0;
    std::uint32_t paletteCount=0,compositionSize=32,reductionDivisor=1;
    std::shared_ptr<const CoverageData> coverage;
    SDL_Rect targetRect{}; // Target pixels, top-left origin.
};
// Surf uniforms in manifest order and std140 layout: surfPlace, then
// surfShape[4], surfBand[4] and surfColor[4], one ivec4 per palette slot, and
// surfLand, each slot's shore wash as land.
inline std::array<std::int32_t,56> surfUniforms(const WeightedComposeData &data)
{
    std::array<std::int32_t,56> values{data.surfOriginX,data.surfOriginY,std::int32_t(data.surfTime),
                                       std::int32_t(data.shoreCalm)};
    for(unsigned slot=0;slot<4;++slot) {
        const auto &surf=data.surfs[slot];
        const auto pack=[](const std::array<std::uint8_t,3> &c){return std::int32_t(c[0])<<16|std::int32_t(c[1])<<8|c[2];};
        const std::int32_t shape[]{surf.period,surf.reach,surf.foam,surf.foamWidth},
            band[]{surf.shallow,surf.shallowWidth,surf.wet,surf.wetWidth},color[]{pack(surf.shallowColor),pack(surf.foamColor),surf.ticks,std::int32_t(surf.calm)};
        for(unsigned k=0;k<4;++k) {
            values[4+slot*4+k]=shape[k];values[20+slot*4+k]=band[k];values[36+slot*4+k]=color[k];
        }
        values[52+slot]=surf.land;
    }
    return values;
}
// Sunken uniforms in manifest order: sunken[4], one ivec4 per palette slot
// (wall, abyss, wall luma, packed wall colour), then sunkenDrop (drop, reach).
inline std::array<std::int32_t,20> sunkenUniforms(const WeightedComposeData &data)
{
    std::array<std::int32_t,20> values{};
    for(unsigned slot=0;slot<4;++slot) {
        const auto &seam=data.seams[slot];
        values[slot*4]=seam.wall;values[slot*4+1]=seam.abyss;values[slot*4+2]=seam.wallLuma;
        values[slot*4+3]=std::int32_t(seam.wallColor[0])<<16|std::int32_t(seam.wallColor[1])<<8|seam.wallColor[2];
    }
    values[16]=std::int32_t(data.drop);values[17]=std::int32_t(data.reach);
    return values;
}
// An RGBA8 device texture its owner writes in place, with no CPU copy of its
// pixels. Writes queue here until a submitted frame applies them, in order and
// before that frame draws; a frame that is dropped leaves them queued. The
// device marks the texture lost when it no longer holds what was applied
// (reset, or over its budget); the owner then starts again.
struct StreamedTexture
{
    int width = 0, height = 0;
    bool linear = false;
    struct Write { SDL_Rect rect; std::vector<std::uint8_t> rgba; };
    std::deque<Write> writes;
    std::size_t queuedBytes = 0;
    std::uint64_t applied = 0; // Writes applied by the device, ever.
    bool lost = false;
    void write(SDL_Rect rect, std::vector<std::uint8_t> rgba)
    {
        queuedBytes += rgba.size();
        writes.push_back({rect, std::move(rgba)});
    }
};
struct DirectTerrainDraw
{
    enum Texture { Cells, MaskIndex, Art, Coverage, Edges, Variants, Discovery, ShoreCalm, Count };
    static constexpr std::array Samplers{"cells", "coverageIndex", "art", "coverage", "edges",
                                         "variants", "discovery", "shoreCalm"};
    std::array<TextureSnapshot, Count> textures;
    float animationTime = 0;
    bool wholeMap = false;
    // Streamed draws (devices with directTerrainStreaming) use the terrain-direct-hd
    // shader: artwork and coverage masks streamed at the display density, as
    // Legacy GL draws them. Every texture is then streamed; Coverage and Edges
    // hold the whole-map base masks, MaskIndex the low-resolution art of every
    // variant (drawn for variants the art atlas does not hold), and a null entry
    // (no fallback or base atlas) binds a placeholder.
    enum HdTexture { HdIndex = Count, HdCoverage, HdEdges, HdPreviousIndex, HdPreviousCoverage, HdPreviousEdges, StreamedCount };
    std::array<std::shared_ptr<StreamedTexture>, StreamedCount> streamed;
    // Logical sizes for the streamed shader: scalar and record textures are packed.
    struct HdUniforms
    {
        float mapSize[2]{}, artSize[2]{}, variantSize[2]{}, hdCoverageSize[2]{}, hdPreviousSize[2]{}, hdBaseSize[2]{};
        // The resident low-resolution art bound at MaskIndex, as the shader's coverageSize.
        float lowArtSize[2]{1, 1};
        float artTilePixels = 32, hdTilePixels = 0, hdPreviousTile = 0, hdBaseTile = 0;
    } hd;
    bool isStreamed() const { return streamed[Cells] != nullptr; }
};
struct DrawPacket
{
    enum class Kind { Fill, Blit, Triangles, ScreenTriangles, Barrier, Clear, MeshTriangles, WeightedCompose, DirectTerrain };
    Kind kind = Kind::Fill;
    // TeamColor: a Blit whose texels take the CPU team recolour
    // (DrawableSurface::shiftHSV) by teamHue degrees, per texel before
    // filtering. Devices advertise it with RenderDeviceCapabilities::teamColor.
    enum class Material { Primitive, WorldLit, Cloud, SmoothPoint, Skin, SkinRig, TeamColor };
    enum class Blend { Automatic, SourceOver, Premultiplied, Additive, Opaque };
    enum class Depth { Disabled, Less, LessEqual };
    enum class Cull { Disabled, Back };
    Material material = Material::Primitive;
    Blend blend = Blend::Automatic;
    Depth depth = Depth::Disabled;
    Cull cull = Cull::Disabled;
    bool depthWrite = false;
    WorldMaterial world;
    std::shared_ptr<const SkinMaterial> skin;
    std::shared_ptr<const WeightedComposeData> weightedCompose;
    std::shared_ptr<const DirectTerrainDraw> directTerrain;
    GeometrySnapshot geometry;
    std::uint32_t first = 0, count = 0;
    bool indexed = false;
    float targetLogicalWidth = 0, targetLogicalHeight = 0;
    std::optional<SDL_Rect> viewport; // Target pixels, top-left origin.
    bool clearColor = false, clearDepth = false;
    SDL_FColor clearValue{0, 0, 0, 1};
    float clearDepthValue = 1;
    TextureSnapshot texture, secondTexture;
    TextureSnapshot target; // Empty means the device's presentation target.
    RenderTransform transform;
    std::optional<SDL_Rect> clip;
    // Exact backing-pixel bounds, independent of logical scaling. Intersects
    // ordinary clipping; coordinates have a top-left origin in this target.
    std::optional<SDL_Rect> targetScissor;
    SDL_Rect source{};
    SDL_FRect destination{};
    SDL_Color color{255, 255, 255, 255};
    std::vector<SDL_Vertex> vertices;
    bool opaque = false, linear = false;
    Uint8 alpha = 255;
    // Per-vertex, so team draws of one texture batch across hues.
    float teamHue = 0;
    bool compatible(const DrawPacket &) const;
};
struct RenderFrame
{
    static constexpr std::size_t CommandCapacity = 4096;
    static constexpr std::size_t VertexCapacity = 65536;
    std::uint64_t identity = 0;
    int logicalWidth = 0, logicalHeight = 0;
    std::vector<DrawPacket> packets;
    std::size_t vertexCount = 0;
    // The owner shows the previous frame if this one defers, and no
    // synchronous capture will read it: a device may defer it to spread work
    // (such as texture creation) over later frames.
    bool deferrable = false;
    // Returns only adjacent compatible spans; never changes painter order.
    std::size_t batchEnd(std::size_t begin) const;
};
class RenderFrameRecorder
{
    RenderFrame frame;
    std::function<void(RenderFrame)> submit;
  public:
    explicit RenderFrameRecorder(std::function<void(RenderFrame)> submit);
    RenderFrameRecorder(const RenderFrameRecorder &) = delete;
    RenderFrameRecorder &operator=(const RenderFrameRecorder &) = delete;
    void begin(std::uint64_t identity, int logicalWidth, int logicalHeight);
    void append(DrawPacket);
    void flush();
    void cancel() noexcept;
    std::size_t size() const { return frame.packets.size(); }
};
} // namespace GAGCore
