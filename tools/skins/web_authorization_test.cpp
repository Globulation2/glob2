// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the game verifier with server-generated fixtures in WebAssembly.
#include "SkinAuthorization.h"
#include <nlohmann/json.hpp>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include <fstream>
#include <iostream>

int main(int argc, char **argv)
{
    std::ifstream input(argc > 1 ? argv[1] : "/fixture.json");
    const auto fixture = nlohmann::json::parse(input);
    unsigned checked = 0, failed = 0;
    const auto check = [&](const std::string &name, const std::string &token, bool accepted) {
        Online::SkinAuthorization auth(token, fixture.at("jwks").dump(), "https://example.test",
                                       fixture.at("claims").at("matchId"), 2, 1700000000);
        ++checked;
        if ((auth.skin() != nullptr) != accepted) {
            std::cerr << "Failed " << name << '\n';
            ++failed;
        }
    };
    check("valid signature", fixture.at("valid"), true);
    for (const auto &entry : fixture.at("swarm").items())
        check(entry.key(), entry.value(), true);
    for (const auto &entry : fixture.at("invalid").items())
        check(entry.key(), entry.value(), false);
#ifdef __EMSCRIPTEN__
    EM_ASM({globalThis.authorizationResult = ({checked: $0, failed: $1, outstanding: 0});}, checked, failed);
#endif
    std::cout << checked << " checked, " << failed << " failed\n";
    return failed != 0;
}
