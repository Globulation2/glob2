// SPDX-License-Identifier: GPL-3.0-or-later
// CPU reference: src/render/terrain/TerrainCompositor.cpp, Compositor::compose.
// Declarations are generated from the renderer manifest. params contains
// composition size, palette count, present-material bits, and flags:
// bit 0 coverage present, bit 1 final premultiplied output requested.
uvec4 terrainBytes(vec4 value) {
    return uvec4(floor(value * 255.0 + 0.5));
}
// Explicit branches keep combined texture bindings portable across dialects.
uvec4 terrainTexel(uint slot, ivec2 texel) {
    if (slot == 0u) return terrainBytes(texelFetch(material0, texel, 0));
    if (slot == 1u) return terrainBytes(texelFetch(material1, texel, 0));
    if (slot == 2u) return terrainBytes(texelFetch(material2, texel, 0));
    return terrainBytes(texelFetch(material3, texel, 0));
}
int terrainSourceSize(uint slot) {
    if (slot == 0u) return textureSize(material0, 0).x;
    if (slot == 1u) return textureSize(material1, 0).x;
    if (slot == 2u) return textureSize(material2, 0).x;
    return textureSize(material3, 0).x;
}
// CPU reference: Compositor::boxFilter. A source an exact multiple of the
// composition size is box-filtered in premultiplied colour; any other scales.
uvec4 terrainMaterial(uint slot, ivec2 pixel) {
    if ((params.z & (1u << slot)) == 0u) return uvec4(0u);
    int size = terrainSourceSize(slot), composed = int(params.x);
    if (size <= composed || size % composed != 0)
        return terrainTexel(slot, pixel * size / composed);
    int step = size / composed;
    uvec4 sum = uvec4(0u);
    for (int dy = 0; dy < step; ++dy)
        for (int dx = 0; dx < step; ++dx) {
            uvec4 texel = terrainTexel(slot, pixel * step + ivec2(dx, dy));
            sum += uvec4(texel.rgb * texel.a, texel.a);
        }
    uint count = uint(step * step);
    uvec3 rgb = sum.a > 0u ? (sum.rgb + sum.a / 2u) / sum.a : uvec3(0u);
    return uvec4(rgb, (sum.a + count / 2u) / count);
}
vec4 terrainUnpack(uint packedColor) {
    uvec4 bytes = uvec4((packedColor >> 16u) & 255u, (packedColor >> 8u) & 255u,
        packedColor & 255u, packedColor >> 24u);
    if ((params.w & 2u) != 0u) bytes.rgb = (bytes.rgb * bytes.a + 127u) / 255u;
    return vec4(bytes) / 255.0;
}
// CPU reference: TerrainVisual::shoreCalm and applyShoreCalm in
// src/render/terrain/TerrainMaterials.cpp. surfPlace.w packs the cell's corner
// calm; surfColor[slot].w packs a liquid's strength and mean colour.
uint terrainCalmAt(ivec2 pixel) {
    uint corners = uint(surfPlace.w);
    if (corners == 0u) return 0u;
    uint fx = (2u * uint(pixel.x) + 1u) * 128u / params.x;
    uint fy = (2u * uint(pixel.y) + 1u) * 128u / params.x;
    return ((corners & 255u) * (256u - fx) * (256u - fy) +
        ((corners >> 8u) & 255u) * fx * (256u - fy) +
        ((corners >> 16u) & 255u) * (256u - fx) * fy +
        (corners >> 24u) * fx * fy + 32768u) >> 16u;
}
uvec3 terrainCalm(uint slot, ivec2 pixel, uvec3 rgb) {
    uint packedMean = uint(surfColor[slot].w), strength = packedMean >> 24u;
    if (strength == 0u) return rgb;
    uint calm = terrainCalmAt(pixel);
    if (calm == 0u) return rgb;
    uint keep = 256u - calm * strength / 255u;
    uvec3 mean = uvec3((packedMean >> 16u) & 255u, (packedMean >> 8u) & 255u, packedMean & 255u);
    return (rgb * keep + mean * (256u - keep) + 128u) / 256u;
}
// Sunken terrain: mirrors dropAt, rockHash, rockStrata and sunkenTone in
// src/render/terrain/TerrainCompositor.cpp integer for integer; the constants
// are explained there. No division has a negative operand.
// The Q8 pixel distance from a sample to its rim, from four corner bytes.
int terrainDropAt(uint corners, int fx, int fy) {
    const int Offset = 4096;
    int value[2];
    int crossing[2];
    bool valid[2];
    for (int c = 0; c < 2; ++c) {
        int top = int((corners >> uint(8 * c)) & 255u) * 32, bottom = int((corners >> uint(8 * (2 + c))) & 255u) * 32;
        valid[c] = top != 0 || bottom != 0;
        crossing[c] = top != 0 ? 0 : bottom;
        if (top != 0 && bottom != 0) value[c] = Offset + (top * (256 - fy) + bottom * fy) / 256;
        else if (bottom != 0) value[c] = (Offset * 256 + bottom * 2 * fy - bottom * 256) / 256;
        else value[c] = Offset + top + fy;
    }
    if (!valid[0] && !valid[1]) return 0;
    if (!valid[0]) value[0] = value[1] - 2 * crossing[1];
    if (!valid[1]) value[1] = value[0] - 2 * crossing[0];
    int sharp = clamp(abs(value[0] - value[1]), 256, 1024);
    int blend = min(256, max(0, fx * sharp + 32768 - 128 * sharp) / 256);
    return max(0, (value[0] * (256 - blend) + value[1] * blend) / 256 - Offset) * 32;
}
int terrainRockHash(int i, int j) {
    int a = i & 15, b = j & 63;
    return (a * a * 3 + a * 17 + b * b * 5 + b * 29 + a * b * 7) % 61;
}
int terrainRockStrata(int x, int depth, int width, int height, int strength, int ledge) {
    int i = x / (width * 256), fx = x % (width * 256) / width;
    int ease = fx * fx * (768 - 2 * fx) / 65536;
    int sag = (terrainRockHash(i, 61) * (256 - ease) + terrainRockHash(i + 1, 61) * ease) / 256 * 24;
    int row = depth + sag, j = row / (height * 256), fy = row % (height * 256) / height;
    int value = (terrainRockHash(i, j) * (256 - ease) + terrainRockHash(i + 1, j) * ease) / 256;
    int gain = 256 - strength + value * strength / 30;
    if (fy < 56) gain = gain * (256 - ledge + ledge * fy / 56) / 256;
    return gain;
}
// sunkenDrop.x and .y pack the cell's corner depths below the rim above and
// distances from the rim to the left (Recipe::drop and Recipe::reach), and
// sunken[slot] holds a material's wall height, floor tone, reference luma and
// packed wall colour. surfPlace.x is the cell's world x in Q8 pixels, set for
// every composed cell. margin is the distance to the ground's edge.
uvec3 terrainSunken(uint slot, ivec2 pixel, int margin, uint luma, uvec3 rgb) {
    ivec4 seam = sunken[slot];
    if (seam.x == 0 || sunkenDrop.x == 0) return rgb;
    int fx = (2 * pixel.x + 1) * 128 / int(params.x);
    int fy = (2 * pixel.y + 1) * 128 / int(params.x);
    int up = terrainDropAt(uint(sunkenDrop.x), fx, fy);
    // The left rim is the rim above with the cell's axes exchanged.
    uint reach = uint(sunkenDrop.y);
    reach = (reach & 0xff0000ffu) | ((reach & 0x0000ff00u) << 8u) | ((reach & 0x00ff0000u) >> 8u);
    int left = terrainDropAt(reach, fy, fx);
    if (up < seam.x) {
        int x = surfPlace.x + (2 * pixel.x + 1) * 4096 / int(params.x);
        int t = up * 256 / seam.x;
        int curve = t + ((t * (256 - t)) >> 9);
        int shade = 256 - 176 * curve / 256;
        shade = shade * terrainRockStrata(x, up, 16, 5, 56, 88) / 256;
        shade = shade * terrainRockStrata(x + 1536, up, 8, 3, 22, 0) / 256;
        if (up < 896) shade = shade * (141 + 115 * up / 896) / 256;
        int lit = left - up * 3 / 4 - 512;
        if (lit < 1536) shade = shade * (150 + 106 * max(lit, 0) / 1536) / 256;
        shade = shade * (int(luma) + seam.z + 128) / (2 * seam.z + 128);
        ivec3 wall = ivec3((seam.w >> 16) & 255, (seam.w >> 8) & 255, seam.w & 255);
        return uvec3(min(ivec3(255), wall * shade / 256));
    }
    int beyond = min(up - seam.x, 10240);
    int tone = seam.y + (max(56, seam.y) - seam.y) * (10240 - beyond) / 10240;
    if (margin < 2560) tone = tone * (102 + 154 * margin / 2560) / 256;
    if (left < 12288) tone = tone * (160 + 96 * left / 12288) / 256;
    return (rgb * uint(tone)) >> 8u;
}
int terrainSurfBump(int u) {
    int x = u < 512 ? u : 1024 - u;
    return x * x * (1536 - 2 * x) / 524288;
}
uvec3 terrainSurfMix(uvec3 value, int packedColor, int amount) {
    uvec3 surfColor = uvec3((uint(packedColor) >> 16u) & 255u,
        (uint(packedColor) >> 8u) & 255u, uint(packedColor) & 255u);
    return (value * uint(256 - amount) + surfColor * uint(amount)) / 256u;
}
// CPU reference: TerrainVisual::applySurf in src/render/terrain/TerrainMaterials.cpp.
// land is the Q8 shore wash of the land material across the shoreline.
uvec3 terrainSurf(uint slot, bool surfSide, int margin, ivec2 world, uvec3 value, int land) {
    ivec4 shape = surfShape[slot], band = surfBand[slot], colors = surfColor[slot];
    if (margin >= (surfSide ? max(band.y, shape.w) : max(band.w, shape.y + shape.w))) return value;
    uint time = uint(surfPlace.z) - uint(surfPlace.z) % uint(colors.z);
    int phase = int(time % uint(shape.x) * 1024u / uint(shape.x));
    int offset = terrainSurfBump((world.x >> 7) & 1023) + terrainSurfBump((world.y >> 7) & 1023) +
        terrainSurfBump(((world.x + world.y) >> 6) & 1023);
    int u = (phase + offset) & 1023;
    const int washIn = 224; // TerrainVisual::SurfWashInQ10
    int rise = u < washIn ? u * 512 / washIn : 512 + (u - washIn) * 512 / (1024 - washIn);
    int run = shape.y * terrainSurfBump(rise) / 256 * land / 256;
    value = min(value, uvec3(255u));
    int front;
    if (surfSide) {
        if (margin < band.y)
            value = terrainSurfMix(value, colors.x, band.x * (band.y - margin) / band.y);
        front = margin + run;
    } else {
        if (margin < band.w)
            value = value * uint(256 - band.z * (band.w - margin) / band.w) / 256u;
        if (margin < run)
            value = terrainSurfMix(value, colors.x, band.x * (run - margin) / (2 * run));
        front = margin < run ? run - margin : margin - run;
    }
    if (front < shape.w) {
        int breakup = 96 + (terrainSurfBump(((world.x * 5) >> 7) & 1023) +
            terrainSurfBump((((world.y * 7) >> 7) + phase) & 1023)) * 160 / 512;
        value = terrainSurfMix(value, colors.y, shape.z * (shape.w - front) / shape.w * breakup / 256);
    }
    return value;
}
void main() {
    ivec2 pixel = clamp(ivec2(uv * float(params.x)), ivec2(0), ivec2(int(params.x)-1));
    if ((params.w & 1u) == 0u) {
        // One texture alone; a sunken cell always arrives with coverage.
        uvec4 bytes = terrainMaterial(0u, pixel);
        bytes.rgb = terrainCalm(0u, pixel, bytes.rgb);
        if ((params.w & 2u) != 0u) bytes.rgb = (bytes.rgb * bytes.a + 127u) / 255u;
        color = vec4(bytes) / 255.0;
        return;
    }
    uvec4 coverage = texelFetch(coverageWeights, pixel, 0);
    uint selectors = texelFetch(coverageSelectors, pixel, 0).r;
    uint largest = selectors & 3u;
    uint weights[4];
    uint remaining = 65536u, otherIndex = 0u;
    for (uint slot = 0u; slot < 4u; ++slot) {
        if (slot != largest) {
            weights[slot] = coverage[otherIndex++];
            remaining -= weights[slot];
        }
    }
    weights[largest] = remaining;
    // Ground overhangs a pit's edge; another pit's material does not.
    int rim = sunken[(selectors >> 4u) & 3u].x != 0 ? 65535 : int(coverage.w);
    uvec3 rgb = uvec3(0u);
    uint alpha = 0u;
    for (uint slot = 0u; slot < 4u; ++slot) {
        if (slot >= params.y) break;
        uvec4 source = terrainMaterial(slot, pixel);
        uint luma = (source.r + source.g + source.b) / 3u;
        source.rgb = terrainCalm(slot, pixel, source.rgb);
        source.rgb = terrainSunken(slot, pixel, rim, luma, source.rgb);
        uint contribution = weights[slot] * source.a;
        alpha += contribution;
        rgb += source.rgb * contribution;
    }
    uint dominant = (selectors >> 2u) & 3u;
    uint neighbor = (selectors >> 4u) & 3u;
    ivec4 self = seamGeometry[dominant], adjacent = seamGeometry[neighbor];
    ivec4 fringe = seamFringe[neighbor];
    int margin = int(coverage.w), shade = 256, tintAmount = 0;
    if (neighbor != dominant && surfShape[dominant].x > 0 && sunken[neighbor].x != 0) {
        // A liquid beside a pit is held in by a rim of the pit's rock
        // (retained, rimColor and the Rim constants in TerrainCompositor.cpp).
        if (margin < 2304) shade = 256 - 120 * (2304 - margin) / 2304;
        if (margin < 1536) tintAmount = margin < 1152 ? 256 : 256 * (1536 - margin) / 384;
        int wall = sunken[neighbor].w;
        fringe.yzw = min(ivec3(255), ivec3((wall >> 16) & 255, (wall >> 8) & 255, wall & 255) * 5 / 4);
    } else if (neighbor != dominant) {
        if (adjacent.y != 0 && adjacent.x > self.x && margin < adjacent.z)
            shade = 256 - adjacent.y * (adjacent.z - margin) / adjacent.z;
        // Two sunken materials share one pit: no lip runs between them.
        if (adjacent.w != 0 && margin < fringe.x && !(sunken[dominant].x != 0 && sunken[neighbor].x != 0))
            tintAmount = adjacent.w * (fringe.x - margin) / fringe.x;
    }
    uvec3 blended = alpha == 0u ? uvec3(0u) : rgb / alpha;
    uvec3 value = (blended * uint(shade)) >> 8u;
    // Preserve unsigned subtraction/multiplication wrapping and packed-ARGB OR:
    // legacy fringe overflow may carry into neighboring channels or alpha.
    value += (uvec3(fringe.yzw) - value) * uint(tintAmount) / 256u;
    bool surfSelf = surfShape[dominant].x > 0, surfOther = surfShape[neighbor].x > 0;
    // No surf at a pit's edge (surfReaches).
    if (surfSelf != surfOther && sunken[dominant].x == 0 && sunken[neighbor].x == 0) {
        // Q8 world pixels of the sample centre, as the coverage samples it.
        int size = int(params.x);
        ivec2 world = surfPlace.xy + (2 * pixel + 1) * 4096 / size;
        value = terrainSurf(surfSelf ? dominant : neighbor, surfSelf, margin, world, value,
            surfLand[surfSelf ? neighbor : dominant]);
    }
    uint packedColor = (((alpha + 32768u) / 65536u) << 24u) |
        (value.r << 16u) | (value.g << 8u) | value.b;
    color = terrainUnpack(packedColor);
}
