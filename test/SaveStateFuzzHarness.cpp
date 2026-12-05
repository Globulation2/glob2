// SPDX-License-Identifier: GPL-3.0-or-later
// A hosted map is a file every joiner loads. This harness builds a game, runs
// it, saves, mutates the unzipped bytes and loads them back. A crash in the
// child is a failure. A load that rejects the file is the gate doing its job.
// Opt-in: python3 test/run_tests.py --tag save-fuzz --filter 'SaveStateFuzz/*'
#include "HeadlessGlobals.h"
#include "HeadlessGame.h"
#include "GameFixtures.h"
#include "ProfileNeeds.h"
#include "GameGUI.h"
#include "AI.h"
#include "AIRegistry.h"
#include "Player.h"
#include "BasePlayer.h"
#include "GenerationService.h"
#include "GenerationRequest.h"
#include "GeneratorRegistry.h"
#include <BinaryStream.h>
#include <GzipUtil.h>
#include <StreamBackend.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <ios>
#include <iostream>
#include <memory>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#ifndef WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{
constexpr unsigned MidGameTicks = 40000;
constexpr unsigned ResumeTicks = 2500;

unsigned fromEnv(const char* name, unsigned fallback)
{
	const char* text = std::getenv(name);
	if (!text || !*text) return fallback;
	char* end = nullptr;
	const unsigned long value = std::strtoul(text, &end, 10);
	return end == text ? fallback : static_cast<unsigned>(value);
}

std::vector<AI::ImplementationID> controllers()
{
	std::vector<AI::ImplementationID> ids;
	for (int id = AI::NONE; id < AI::SIZE; ++id)
		if (id != AI::JAVASCRIPT && AIRegistry::available(static_cast<AI::ImplementationID>(id)))
			ids.push_back(static_cast<AI::ImplementationID>(id));
	return ids;
}

void mutate(std::string& bytes, std::uint32_t seed)
{
	if (bytes.empty()) return;
	std::uint32_t rng = seed * 0x9e3779b9u + 1u;
	auto next = [&] {
		rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng;
	};
	const size_t bit = next() % bytes.size();
	bytes[bit] = char(static_cast<unsigned char>(bytes[bit]) ^ (1u << (next() & 7)));
	if (bytes.size() >= 4)
	{
		const size_t word = next() % (bytes.size() - 3);
		for (int i = 0; i < 4; ++i) bytes[word + i] = char(0xff);
	}
	if ((next() & 3u) == 0 && bytes.size() > 64) bytes.pop_back();
	else bytes.push_back(char(next()));
}

void assignControllers(Game& game, std::uint32_t seed)
{
	const auto ids = controllers();
	if (ids.empty()) throw std::runtime_error("no AI controllers in this build");
	const int teams = game.mapHeader.getNumberOfTeams();
	GameHeader header;
	header.setNumberOfPlayers(teams);
	header.setRandomSeed(seed);
	for (int i = 0; i < teams; ++i)
	{
		const auto ai = ids[(seed + unsigned(i) * 3u) % ids.size()];
		header.getBasePlayer(i) = BasePlayer(i, "colony", i, BasePlayer::playerTypeFromImplementationID(ai));
	}
	game.setGameHeader(header, true);
}

void play(Game& game, unsigned ticks)
{
	for (unsigned tick = 0; tick < ticks; ++tick)
		glob2test::stepAIValidated(game);
}

std::string savedBytes(GameGUI& gui)
{
	auto* backend = new GAGCore::MemoryStreamBackend;
	GAGCore::BinaryOutputStream output(backend);
	gui.save(&output, "fuzz");
	return backend->takeContents();
}

int resumeMutated(const std::string& raw, std::uint32_t seed, unsigned resumeTicks)
{
	std::string compressed, unzipped;
	if (!GAGCore::gzipCompress(raw, 6, compressed)) return 2;
	if (!GAGCore::gzipDecompress(compressed, unzipped) || unzipped != raw) return 2;
	mutate(unzipped, seed);
	auto* backend = new GAGCore::MemoryStreamBackend(unzipped.data(), unzipped.size());
	backend->seekFromStart(0);
	GAGCore::BinaryInputStream input(backend);
	input.validateUntrusted();
	try
	{
		GameGUI restored(false);
		if (!restored.load(&input, true)) return 0;
		play(restored.game, resumeTicks);
	}
	catch (const std::exception&)
	{
		return 0;
	}
	return 0;
}

int generatedCase(std::uint32_t seed, unsigned ticks, unsigned resumeTicks)
{
	glob2test::GlobalsOptions globalsOptions;
	globalsOptions.profileName = "glob2-save-fuzz-" + std::to_string(seed);
	glob2test::HeadlessGlobals globals(globalsOptions);
	const auto methods = GeneratorRegistry::builtins().methods(false);
	if (methods.empty()) return 2;
	std::unique_ptr<GameGUI> gui;
	bool generated = false;
	for (int attempt = 0; attempt < 8 && !generated; ++attempt)
	{
		gui = std::make_unique<GameGUI>(false);
		GenerationRequest request;
		request.setMethodDefaults(methods[(seed + unsigned(attempt)) % methods.size()]);
		request.randomizeControls(seed + unsigned(attempt) * 17u);
		request.nbTeams = 2 + int((seed + unsigned(attempt)) % 3u);
		request.wDec = 6;
		request.hDec = 6;
		request.seed = seed + unsigned(attempt);
		generated = bool(GenerationService().generate(gui->game, request));
	}
	if (!generated || !gui) return 3;
	assignControllers(gui->game, seed);
	play(gui->game, ticks);
	return resumeMutated(savedBytes(*gui), seed, resumeTicks);
}

int uniformCase(std::uint32_t seed, unsigned ticks, unsigned resumeTicks)
{
	glob2test::GlobalsOptions globalsOptions;
	globalsOptions.profileName = "glob2-save-fuzz-" + std::to_string(seed);
	glob2test::HeadlessGlobals globals(globalsOptions);
	glob2test::GameOptions options;
	options.header = true;
	options.teams = 2;
	options.wDec = 5;
	options.hDec = 5;
	options.seed = seed;
	options.loadDefaultRace = true;
	glob2test::HeadlessGame world(options);
	world.addBuilding("swarm", 4, 4, 0, 0);
	world.addBuilding("swarm", 22, 22, 0, 1);
	assignControllers(world.game, seed);
	play(world.game, ticks);
	return resumeMutated(savedBytes(world.gui), seed, resumeTicks);
}

int runCase(std::uint32_t seed, unsigned ticks, unsigned resumeTicks, bool generated)
{
	try
	{
		return generated ? generatedCase(seed, ticks, resumeTicks) : uniformCase(seed, ticks, resumeTicks);
	}
	catch (const std::exception& error)
	{
		std::cerr << "save fuzz seed " << seed << " failed before reload: " << error.what() << '\n';
		return 2;
	}
}

void runCampaign(unsigned cases, unsigned ticks, unsigned resumeTicks, unsigned workers, bool generated)
{
	if (cases == 0) return;
#ifndef WIN32
	workers = std::max(1u, workers);
	struct Child { pid_t pid; std::uint32_t seed; };
	std::vector<Child> running;
	unsigned started = 0;
	auto spawn = [&](std::uint32_t seed) {
		const pid_t pid = fork();
		REQUIRE(pid >= 0);
		if (pid == 0)
			_exit(runCase(seed, ticks, resumeTicks, generated));
		running.push_back({pid, seed});
	};
	auto reap = [&] {
		int status = 0;
		const pid_t pid = waitpid(-1, &status, 0);
		REQUIRE(pid > 0);
		const auto child = std::find_if(running.begin(), running.end(), [&](const Child& item) { return item.pid == pid; });
		REQUIRE(child != running.end());
		if (WIFSIGNALED(status))
			FAIL("mutated save crashed, signal " << WTERMSIG(status) << ", seed " << child->seed);
		REQUIRE(WIFEXITED(status));
		REQUIRE_MESSAGE(WEXITSTATUS(status) == 0, "save fuzz seed " << child->seed << " exited " << WEXITSTATUS(status));
		running.erase(child);
	};
	while (started < cases || !running.empty())
	{
		while (running.size() < workers && started < cases)
			spawn(0x5eed0000u + started++);
		if (!running.empty()) reap();
	}
#else
	for (unsigned i = 0; i < cases; ++i)
		REQUIRE(runCase(0x5eed0000u + i, ticks, resumeTicks, generated) == 0);
#endif
}

void requireRejection(const std::string& bytes, const char* field)
{
	auto* backend = new GAGCore::MemoryStreamBackend(bytes.data(), bytes.size());
	backend->seekFromStart(0);
	GAGCore::BinaryInputStream input(backend);
	input.validateUntrusted();
	if (std::string(field) == "script")
		CHECK_THROWS_AS(input.readText(field), std::ios_base::failure);
	else if (std::string(field) == "ratio")
		CHECK_THROWS_AS(input.readFloat(field), std::ios_base::failure);
	else
		CHECK_THROWS_AS(input.readUint32(field), std::ios_base::failure);
}
}

TEST_SUITE("SaveStateFuzz")
{
	TEST_CASE("untrusted saves reject unknown controllers, non-finite numbers, embedded NULs and short reads [save-fuzz]")
	{
		auto poison = [](auto write) {
			auto* backend = new GAGCore::MemoryStreamBackend;
			GAGCore::BinaryOutputStream output(backend);
			write(output);
			return backend->takeContents();
		};
		requireRejection(poison([](GAGCore::BinaryOutputStream& out) { out.writeUint32(0xffffffffu, "implementitionID"); }), "implementitionID");
		requireRejection(poison([](GAGCore::BinaryOutputStream& out) { out.writeFloat(std::numeric_limits<float>::infinity(), "ratio"); }), "ratio");
		requireRejection(poison([](GAGCore::BinaryOutputStream& out) {
			out.writeText(std::string("story\0load(\"/etc/passwd\")", 24), "script");
		}), "script");
		auto* empty = new GAGCore::MemoryStreamBackend;
		GAGCore::BinaryInputStream input(empty);
		input.validateUntrusted();
		char byte = 1;
		CHECK_THROWS_AS(input.read(&byte, 1, "signatureStart"), std::ios_base::failure);
	}

	TEST_CASE("a mutated uniform save reloads without crashing the process [save-fuzz]")
	{
		runCampaign(1, 30, 8, 1, false);
	}

	TEST_CASE("random maps and controllers survive a mutated reload at mid-game [save-fuzz][slow]" *
		glob2test::needs({"generators"}))
	{
		const unsigned cases = fromEnv("GLOB2_SAVE_FUZZ_CASES", 2);
		const unsigned workers = fromEnv("GLOB2_SAVE_FUZZ_WORKERS",
			std::max(2u, std::min(4u, std::thread::hardware_concurrency())));
		runCampaign(cases, fromEnv("GLOB2_SAVE_FUZZ_TICKS", MidGameTicks),
			fromEnv("GLOB2_SAVE_FUZZ_RESUME", ResumeTicks), workers, true);
	}
}
