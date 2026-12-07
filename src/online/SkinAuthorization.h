// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace Online
{
struct AuthorizedSkin
{
    // colony-v2: textureHash names the 512x512 colour atlas, materialHash its
    // 512x512 material-id map; both are bound by manifestHash.
    std::string versionId, skinId, textureHash, materialHash, manifestHash, accountId;
    std::string spriteManifestHash, spriteRenderRevision;
    // Baked sheets identify immutable inputs; live wire images may be renditions.
    // Empty source fields retain the original claim contract.
    std::string spriteSourceManifestHash, spriteSourceTextureHash, spriteSourceMaterialHash;
    std::int64_t expiresAt = 0;
    int team = -1;
    std::uint32_t buildingColor = 0;
    unsigned swarmViewAngle = 0;
    int swarmMesh = 0; // index into SWARM_MESHES
};
// All clients verify the signed claims before exposing the appearance.
class SkinAuthorization
{
public:
    // Apply the same bounds during download and verification. A key set can
    // contain up to 32 ML-DSA-87 public keys while signing keys rotate.
    static constexpr std::size_t MaxAssertionBytes = 16 * 1024;
    static constexpr std::size_t MaxJwksBytes = 128 * 1024;

    enum class State { Verified, Rejected };
    SkinAuthorization(const std::string &token, const std::string &jwks,
                      const std::string &issuer, const std::string &matchId,
                      int team, std::int64_t nowSeconds);
    ~SkinAuthorization();
    State state() const;
    const AuthorizedSkin *skin() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
