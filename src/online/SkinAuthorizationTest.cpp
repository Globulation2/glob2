// SPDX-License-Identifier: GPL-3.0-or-later
#include "Glob2Test.h"
#include "SkinAuthorization.h"
#include "SwarmMeshCatalog.h"
#include <nlohmann/json.hpp>
#include <limits>
using namespace Online;
namespace {
nlohmann::json fixture()
{
    return nlohmann::json::parse(glob2test::readFile(glob2test::sourceRoot()/"test/fixtures/skins/authorization.json"));
}
}
TEST_SUITE("SkinAuthorization")
{
    TEST_CASE("server-format signatures authorize only their bound appearance")
    {
        const auto f=fixture();
        SkinAuthorization auth(f["valid"],f["jwks"].dump(),"https://example.test",f["claims"]["matchId"],2,1700000000);
        REQUIRE(auth.state()==SkinAuthorization::State::Verified);
        REQUIRE(auth.skin());
        CHECK(auth.skin()->buildingColor==0x112233);
        CHECK(auth.skin()->team==2);
        CHECK(auth.skin()->textureHash==f["claims"]["version"]["textureSha256"].get<std::string>());
        CHECK(auth.skin()->materialHash==f["claims"]["version"]["materialSha256"].get<std::string>());
        CHECK(auth.skin()->textureHash!=auth.skin()->materialHash);
        for(const char *name:{"retiredLayout","materialHash","malformedMaterial","missingMaterial"})
            CHECK(f["invalid"].contains(name));
        for(const auto &entry:f["invalid"].items())
        {
            INFO(entry.key());
            SkinAuthorization invalid(entry.value(),f["jwks"].dump(),"https://example.test",f["claims"]["matchId"],2,1700000000);
            CHECK(invalid.state()==SkinAuthorization::State::Rejected);
            CHECK(invalid.skin()==nullptr);
        }
    }
    TEST_CASE("the chosen swarm mesh is part of the signed manifest")
    {
        const auto f=fixture();
        const auto mesh=[&](const std::string &token){
            SkinAuthorization auth(token,f["jwks"].dump(),"https://example.test",f["claims"]["matchId"],2,1700000000);
            REQUIRE(auth.state()==SkinAuthorization::State::Verified);
            return auth.skin()->swarmMesh;
        };
        // Skins from before mesh choice carry no swarmMesh and keep the classic swarm.
        CHECK(mesh(f["valid"])==0);
        CHECK(mesh(f["swarm"]["classic"])==0);
        CHECK(SWARM_MESHES[mesh(f["swarm"]["crown"])].id=="crown");
    }
    TEST_CASE("the final camera angle is signed and legacy angles default to zero")
    {
        const auto f=fixture();
        for (const auto &entry : {std::pair<const char *,unsigned>{"angle",127}, {"classic",0}}) {
            SkinAuthorization auth(f["swarm"][entry.first],f["jwks"].dump(),"https://example.test",f["claims"]["matchId"],2,1700000000);
            REQUIRE(auth.state()==SkinAuthorization::State::Verified);
            CHECK(auth.skin()->swarmViewAngle==entry.second);
        }
    }
    TEST_CASE("signed optional sprite descriptors bind derivatives and ignore future formats")
    {
        const auto f=fixture();
        for(const auto &name:{"ready","unknown"}) {
            SkinAuthorization auth(f["software"][name],f["jwks"].dump(),"https://example.test",f["claims"]["matchId"],2,1700000000);
            REQUIRE(auth.state()==SkinAuthorization::State::Verified);
            CHECK(auth.skin()->spriteManifestHash==(std::string(name)=="ready"?std::string(64,'a'):std::string()));
            CHECK(auth.skin()->spriteRenderRevision==(std::string(name)=="ready"?std::string(64,'b'):std::string()));
        }
    }
    TEST_CASE("signed immutable source identity survives live WebP renditions")
    {
        const auto f=fixture();
        SkinAuthorization auth(f["software"]["rendition"],f["jwks"].dump(),"https://example.test",f["claims"]["matchId"],2,1700000000);
        REQUIRE(auth.state()==SkinAuthorization::State::Verified);
        REQUIRE(auth.skin());
        CHECK(auth.skin()->spriteSourceManifestHash==f["source"]["manifestSha256"].get<std::string>());
        CHECK(auth.skin()->spriteSourceTextureHash==f["source"]["textureSha256"].get<std::string>());
		CHECK(auth.skin()->spriteSourceMaterialHash ==
			  f["source"]["materialSha256"].get<std::string>());
		CHECK(auth.skin()->spriteSourceManifestHash != auth.skin()->manifestHash);
		CHECK(auth.skin()->spriteSourceTextureHash != auth.skin()->textureHash);
		CHECK(auth.skin()->spriteSourceMaterialHash != auth.skin()->materialHash);
		SkinAuthorization legacy(f["software"]["ready"], f["jwks"].dump(), "https://example.test",
								 f["claims"]["matchId"], 2, 1700000000);
		REQUIRE(legacy.skin());
		CHECK(legacy.skin()->spriteSourceManifestHash.empty());
	}
	TEST_CASE("untrusted key sets and bounded malformed inputs fail closed")
	{
		auto f = fixture();
		const auto check =
			[&](const std::string &token, const std::string &keys, std::int64_t now = 1700000000)
		{
			SkinAuthorization auth(token, keys, "https://example.test", f["claims"]["matchId"], 2,
								   now);
			CHECK(auth.state() == SkinAuthorization::State::Rejected);
			CHECK(auth.skin() == nullptr);
		};
		check(f["valid"], "{}");
		check(f["valid"], "not json");
		check("..", f["jwks"].dump());
		check(std::string(16385, 'a'), f["jwks"].dump());
		check(f["valid"], std::string(131073, ' '));
		check(f["valid"], f["jwks"].dump(), std::numeric_limits<std::int64_t>::max());
		check(f["valid"], f["jwks"].dump(), -1);
		f["jwks"]["keys"].push_back(f["jwks"]["keys"][0]);
        check(f["valid"],f["jwks"].dump());
	}
}
