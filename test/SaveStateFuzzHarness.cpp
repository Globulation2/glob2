// SPDX-License-Identifier: GPL-3.0-or-later
// A hosted map is a file every joiner loads. This harness builds a game, runs
// it, saves, mutates the unzipped bytes and loads them back. A crash in the
// child is a failure. A load that rejects the file is the gate doing its job.
// Opt-in: python3 test/run_tests.py --tag save-fuzz --filter 'SaveStateFuzz/*'
// Sanitizers, optimized: python3 tools/dev_build.py --build=build/fuzz-sanitize perf=1 engine-tests \
//   CXXFLAGS='-g -fsanitize=address,undefined -fno-omit-frame-pointer' \
//   LINKFLAGS='-g -fsanitize=address,undefined'
// One mid-game save is reused for semantic reloads (GLOB2_SAVE_FUZZ_SEMANTIC,
// GLOB2_SAVE_FUZZ_ODDS). Byte flips stay off unless GLOB2_SAVE_FUZZ_MUTATIONS is set.
#include "HeadlessGlobals.h"
#include "HeadlessGame.h"
#include "GameFixtures.h"
#include "ProfileNeeds.h"
#include "GameGUI.h"
#include "Map.h"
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
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <ios>
#include <iostream>
#include <map>
#include <memory>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>
#ifndef WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{
constexpr unsigned MinOpeningTicks = 100;
constexpr unsigned MaxOpeningTicks = 80000;
// 1024 is the building-gradient expiration. A few reloads run just past it.
// The rest stop earlier; that still executes the load and the live simulation.
constexpr unsigned LongResumeTicks = 1200;
constexpr unsigned ShortResumeTicks = 128;
constexpr unsigned LongResumeEvery = 8;
constexpr unsigned MutationsPerGame = 0;
constexpr unsigned SemanticMutations = 100;
// A 64x64 mid-game save reads about 435,000 eligible numbers. 1/100000 changes
// a handful of them, so the load usually reaches the simulation.
constexpr unsigned SemanticOdds = 100000;

struct ResumePlan
{
	unsigned shortTicks = ShortResumeTicks;
	unsigned longTicks = LongResumeTicks;
	unsigned stride = LongResumeEvery;

	unsigned ticksFor(unsigned index) const
	{
		if (stride == 0 || index % stride == 0) return longTicks;
		return shortTicks;
	}
};

void report(const std::string& line)
{
	std::cerr << line << std::endl;
}

double secondsSince(std::chrono::steady_clock::time_point start)
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::string shorten(std::string text)
{
	for (char& ch : text)
		if (ch == '\n' || ch == '\r') ch = ' ';
	if (text.size() > 160) text.resize(160);
	return text;
}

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

// A match sizes the simulation executor from the machine (auto) and starts its
// worker threads. This harness was leaving that executor at one participant, so
// AI, gradients and claims all ran on the stepping thread.
void useMatchCompute(Game& game)
{
	if (!globalContainer->resourcePlan.computeParticipants)
		globalContainer->configureExecutionResources();
	game.map.configureCompute(globalContainer->resourcePlan.computeParticipants);
}

// Lengths, counts, and offsets stay exact so the rest of the file still lines up.
// Other numeric reads change with probability 1/odds (GLOB2_SAVE_FUZZ_ODDS).
// The file bytes are unchanged; the engine receives the altered value.
bool framesStream(std::string_view name)
{
	if (name.empty()) return true;
	auto endsWith = [&](std::string_view suffix) {
		return name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
	};
	if (endsWith("Count") || endsWith("count") || endsWith("Size") || endsWith("size")
		|| endsWith("Length") || endsWith("length") || endsWith("Offset") || endsWith("offset"))
		return true;
	return name == "nonzero" || name == "index" || name == "SHA1" || name == "numberOfTeams"
		|| name == "teamSlots" || name == "versionMajor" || name == "versionMinor" || name == "isSavedGame";
}

// Keep: do not alter. The field is framing, or its only failures are a range check we already trust.
// Step: move by one. A neighbor of a legal value still reaches the simulation.
// Any: also substitute a random bit pattern.
enum class FieldRule { Keep, Step, Any };

FieldRule fieldRule(std::string_view name)
{
	if (framesStream(name)) return FieldRule::Keep;
	const auto bracket = name.find('[');
	const std::string_view base = bracket == std::string_view::npos ? name : name.substr(0, bracket);
	auto named = [&](std::initializer_list<std::string_view> names) {
		for (const auto candidate : names)
			if (base == candidate) return true;
		return false;
	};
	auto ratioSeries = [&]() {
		if (base.size() <= 5 || base.substr(0, 5) != "ratio") return false;
		for (size_t i = 5; i < base.size(); ++i)
			if (base[i] < '0' || base[i] > '9') return false;
		return true;
	};
	// Coordinates, identities, levels, and small enums. A random pattern falls
	// outside the check that already guards the field. A step of one does not.
	if (ratioSeries() || named({"posX", "posY", "posx", "posy", "xpos", "ypos", "targetX", "targetY",
			   "gid", "typeNum", "dx", "dy",
			   "direction", "level", "minLevelToFlag", "minWorkerLevelToFlag", "unitStayRange",
			   "buildingState", "constructionResultState", "medical", "activity", "displacement",
			   "movement", "action", "ratio", "percentUsed", "clearingRessources", "priority"}))
		return FieldRule::Step;
	return FieldRule::Any;
}

class FuzzingInputStream : public GAGCore::BinaryInputStream
{
public:
	FuzzingInputStream(GAGCore::StreamBackend* backend, std::uint32_t seed, unsigned odds)
		: GAGCore::BinaryInputStream(backend), rng(seed * 0x9e3779b9u + 1u), odds(odds) {}

	unsigned considered = 0;
	unsigned altered = 0;
	std::string summary;

	Sint8 readSint8(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readSint8(name)); }
	Uint8 readUint8(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readUint8(name)); }
	Sint16 readSint16(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readSint16(name)); }
	Uint16 readUint16(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readUint16(name)); }
	Sint32 readSint32(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readSint32(name)); }
	Uint32 readUint32(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readUint32(name)); }
	float readFloat(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readFloat(name)); }
	double readDouble(const std::string name) override { return maybe(name, GAGCore::BinaryInputStream::readDouble(name)); }

private:
	std::uint32_t rng;
	unsigned odds;

	std::uint32_t next()
	{
		rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng;
	}

	template <typename T>
	T maybe(const std::string& name, T value)
	{
		const FieldRule rule = fieldRule(name);
		if (rule == FieldRule::Keep) return value;
		++considered;
		if (odds == 0 || (next() % odds) != 0) return value;
		const bool randomPattern = rule == FieldRule::Any && (next() % 3u) == 2u;
		const int delta = (next() & 1u) ? 1 : -1;
		const std::uint64_t randomBits = (std::uint64_t(next()) << 32) | next();
		T alteredValue = value;
		if constexpr (std::is_floating_point_v<T>)
		{
			if (!randomPattern) alteredValue = value + T(delta);
			else
			{
				using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
				const Bits bits = static_cast<Bits>(randomBits);
				std::memcpy(&alteredValue, &bits, sizeof(alteredValue));
			}
		}
		else if (!randomPattern)
		{
			const std::int64_t stepped = std::int64_t(value) + delta;
			if (stepped < std::int64_t(std::numeric_limits<T>::min()) || stepped > std::int64_t(std::numeric_limits<T>::max()))
				return value;
			alteredValue = static_cast<T>(stepped);
		}
		else
		{
			using Unsigned = std::make_unsigned_t<T>;
			alteredValue = static_cast<T>(static_cast<Unsigned>(randomBits));
		}
		if (summary.size() < 180)
		{
			if (!summary.empty()) summary += "; ";
			summary += name + " " + (randomPattern ? "random" : delta < 0 ? "-1" : "+1") + " was " + std::to_string(value);
		}
		++altered;
		return alteredValue;
	}
};

std::string savedBytes(GameGUI& gui)
{
	auto* backend = new GAGCore::MemoryStreamBackend;
	GAGCore::BinaryOutputStream output(backend);
	gui.save(&output, "fuzz");
	return backend->takeContents();
}

// 0 resumed, 1 load returned false, 2 a validator threw.
int reloadThrough(GAGCore::BinaryInputStream& input, unsigned resumeTicks, std::string& reason)
{
	try
	{
		GameGUI restored(false);
		if (!restored.load(&input, true))
		{
			reason = "load returned false";
			return 1;
		}
		useMatchCompute(restored.game);
		play(restored.game, resumeTicks);
		return 0;
	}
	catch (const std::exception& error)
	{
		reason = shorten(error.what());
		return 2;
	}
}

int reloadOne(const std::string& sample, unsigned resumeTicks, std::string& reason)
{
	auto* backend = new GAGCore::MemoryStreamBackend(sample.data(), sample.size());
	backend->seekFromStart(0);
	GAGCore::BinaryInputStream input(backend);
	input.validateUntrusted();
	return reloadThrough(input, resumeTicks, reason);
}

template <typename Trial>
int resumeAll(std::uint32_t seed, unsigned mutations, const char* kind, Trial trial)
{
	if (mutations == 0) return 0;
	const bool narrate = mutations > 1 || std::string(kind) == "semantic";
	const auto started = std::chrono::steady_clock::now();
	unsigned rejected = 0, refused = 0, resumed = 0;
	std::map<std::string, unsigned> reasons;
	auto progress = [&](unsigned done) {
		if (!narrate) return;
		report("save fuzz seed " + std::to_string(seed) + " " + kind + " " + std::to_string(done) + "/" +
			std::to_string(mutations) + " rejected " + std::to_string(rejected) + " refused " +
			std::to_string(refused) + " resumed " + std::to_string(resumed) + " elapsed " +
			std::to_string(secondsSince(started)) + "s");
	};
	for (unsigned n = 0; n < mutations; ++n)
	{
		std::string label, reason;
		const auto resumeStarted = std::chrono::steady_clock::now();
		const int result = trial(n, label, reason);
		const std::string named = label.empty() ? std::string(kind) + " mutation " + std::to_string(n)
			: std::string(kind) + " mutation " + std::to_string(n) + " " + label;
		if (result == 2)
		{
			++rejected;
			if (narrate && reasons.emplace(reason, 0).second)
				report("save fuzz seed " + std::to_string(seed) + " " + named + " rejected: " + reason);
			++reasons[reason];
		}
		else if (result == 1)
		{
			++refused;
			if (narrate && reasons.emplace(reason, 0).second)
				report("save fuzz seed " + std::to_string(seed) + " " + named + " refused");
			++reasons[reason];
		}
		else
		{
			++resumed;
			if (narrate)
				report("save fuzz seed " + std::to_string(seed) + " " + named + " resumed in " +
					std::to_string(secondsSince(resumeStarted)) + "s");
		}
		if (narrate && ((n + 1) % 25u) == 0) progress(n + 1);
	}
	if (narrate)
	{
		progress(mutations);
		for (const auto& reason : reasons)
			report("save fuzz seed " + std::to_string(seed) + " " + kind + " reason x" +
				std::to_string(reason.second) + " " + reason.first);
	}
	return 0;
}

int resumeMutated(const std::string& raw, std::uint32_t seed, ResumePlan plan, unsigned mutations)
{
	if (mutations == 0) return 0;
	std::string compressed, unzipped;
	if (!GAGCore::gzipCompress(raw, 6, compressed)) return 2;
	if (!GAGCore::gzipDecompress(compressed, unzipped) || unzipped != raw) return 2;
	return resumeAll(seed, mutations, "byte", [&](unsigned n, std::string& label, std::string& reason) {
		const unsigned ticks = plan.ticksFor(n);
		label = std::to_string(ticks) + " ticks";
		auto sample = unzipped;
		mutate(sample, seed + n * 0x9e3779b9u);
		return reloadOne(sample, ticks, reason);
	});
}

int resumeSemantic(const std::string& raw, std::uint32_t seed, ResumePlan plan, unsigned mutations)
{
	if (mutations == 0) return 0;
	const unsigned odds = fromEnv("GLOB2_SAVE_FUZZ_ODDS", SemanticOdds);
	report("save fuzz seed " + std::to_string(seed) + " semantic odds " +
		(odds == 0 ? std::string("off") : "1/" + std::to_string(odds)) +
		" resume " + std::to_string(plan.shortTicks) + "/" + std::to_string(plan.longTicks) +
		" every " + std::to_string(plan.stride));
	return resumeAll(seed, mutations, "semantic", [&](unsigned n, std::string& label, std::string& reason) {
		const unsigned ticks = plan.ticksFor(n);
		auto* backend = new GAGCore::MemoryStreamBackend(raw.data(), raw.size());
		backend->seekFromStart(0);
		FuzzingInputStream input(backend, seed + n * 0x9e3779b9u, odds);
		input.validateUntrusted();
		const int result = reloadThrough(input, ticks, reason);
		label = std::to_string(ticks) + " ticks, " + std::to_string(input.considered) + " values, " +
			std::to_string(input.altered) + " altered";
		if (!input.summary.empty()) label += " (" + input.summary + ")";
		return result;
	});
}

int generatedCase(std::uint32_t seed, unsigned ticks, ResumePlan plan, unsigned mutations, unsigned semantic)
{
	glob2test::GlobalsOptions globalsOptions;
	globalsOptions.profileName = "glob2-save-fuzz-" + std::to_string(seed);
	glob2test::HeadlessGlobals globals(globalsOptions);
	const auto methods = GeneratorRegistry::builtins().methods(false);
	if (methods.empty()) return 2;
	if (ticks == 0)
	{
		std::uint32_t rng = seed * 0x9e3779b9u + 1u;
		rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
		const unsigned span = MaxOpeningTicks - MinOpeningTicks + 1u;
		ticks = MinOpeningTicks + rng % span;
	}
	// Most landscapes refuse a 64x64 map. Spread the campaign across 64x64,
	// 64x128 (either orientation) and 128x128. Consecutive campaign seeds
	// land on 128x128, then 64x128, then 64x64.
	int wDec = 7, hDec = 7;
	switch (seed % 3u)
	{
	case 0:
		wDec = (seed & 4u) ? 7 : 6;
		hDec = 13 - wDec;
		break;
	case 1:
		wDec = 6;
		hDec = 6;
		break;
	default:
		break;
	}
	std::unique_ptr<GameGUI> gui;
	bool generated = false;
	for (int attempt = 0; attempt < int(methods.size()) && !generated; ++attempt)
	{
		gui = std::make_unique<GameGUI>(false);
		GenerationRequest request;
		request.setMethodDefaults(methods[(seed + unsigned(attempt)) % methods.size()]);
		request.randomizeControls(seed + unsigned(attempt) * 17u);
		request.nbTeams = 2 + int((seed + unsigned(attempt)) % 3u);
		request.wDec = wDec;
		request.hDec = hDec;
		request.seed = seed + unsigned(attempt);
		generated = bool(GenerationService().generate(gui->game, request));
	}
	if (!generated || !gui) return 3;
	const auto started = std::chrono::steady_clock::now();
	report("save fuzz seed " + std::to_string(seed) + " map " + std::to_string(1 << wDec) + "x" +
		std::to_string(1 << hDec) + " teams " + std::to_string(gui->game.mapHeader.getNumberOfTeams()) +
		" playing " + std::to_string(ticks) + " ticks");
	assignControllers(gui->game, seed);
	useMatchCompute(gui->game);
	play(gui->game, ticks);
	const std::string saved = savedBytes(*gui);
	report("save fuzz seed " + std::to_string(seed) + " mid-game in " + std::to_string(secondsSince(started)) +
		"s save " + std::to_string(saved.size()) + " bytes, " + std::to_string(mutations) +
		" byte mutations, " + std::to_string(semantic) + " semantic mutations");
	if (const int code = resumeMutated(saved, seed, plan, mutations)) return code;
	return resumeSemantic(saved, seed, plan, semantic);
}

int uniformCase(std::uint32_t seed, unsigned ticks, ResumePlan plan)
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
	useMatchCompute(world.game);
	play(world.game, ticks);
	const std::string saved = savedBytes(world.gui);
	if (const int code = resumeMutated(saved, seed, plan, 1)) return code;
	return resumeSemantic(saved, seed, plan, 1);
}

int runCase(std::uint32_t seed, unsigned ticks, ResumePlan plan, unsigned mutations, unsigned semantic, bool generated)
{
	try
	{
		return generated ? generatedCase(seed, ticks, plan, mutations, semantic) : uniformCase(seed, ticks, plan);
	}
	catch (const std::exception& error)
	{
		std::cerr << "save fuzz seed " << seed << " failed before reload: " << error.what() << '\n';
		return 2;
	}
}

void runCampaign(unsigned cases, unsigned ticks, ResumePlan plan, unsigned mutations, unsigned semantic, unsigned workers, bool generated)
{
	if (cases == 0) return;
#ifndef WIN32
	workers = std::max(1u, workers);
	struct Child { pid_t pid; std::uint32_t seed; std::chrono::steady_clock::time_point started; };
	std::vector<Child> running;
	unsigned started = 0;
	auto spawn = [&](std::uint32_t seed) {
		const pid_t pid = fork();
		REQUIRE(pid >= 0);
		if (pid == 0)
			_exit(runCase(seed, ticks, plan, mutations, semantic, generated));
		running.push_back({pid, seed, std::chrono::steady_clock::now()});
	};
	auto reap = [&] {
		int status = 0;
		const pid_t pid = waitpid(-1, &status, 0);
		REQUIRE(pid > 0);
		const auto child = std::find_if(running.begin(), running.end(), [&](const Child& item) { return item.pid == pid; });
		REQUIRE(child != running.end());
		if (WIFSIGNALED(status))
			FAIL("mutated save crashed, signal " << WTERMSIG(status) << ", seed " << child->seed <<
				", after " << secondsSince(child->started) << "s");
		report("save fuzz seed " + std::to_string(child->seed) + " child finished in " +
			std::to_string(secondsSince(child->started)) + "s status " + std::to_string(WIFEXITED(status) ? WEXITSTATUS(status) : -1));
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
		REQUIRE(runCase(0x5eed0000u + i, ticks, plan, mutations, semantic, generated) == 0);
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

// Read at process start, before main. The environment can still override them.
extern "C" const char* __asan_default_options()
{
	return "halt_on_error=1:abort_on_error=1:detect_leaks=0";
}

extern "C" const char* __ubsan_default_options()
{
	return "halt_on_error=1:abort_on_error=1:print_stacktrace=1";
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
		runCampaign(1, 30, ResumePlan{8, 8, 0}, 1, 1, 1, false);
	}

	TEST_CASE("random maps and controllers survive a mutated reload at mid-game [save-fuzz][slow]" *
		glob2test::needs({"generators"}))
	{
		const unsigned cap = std::max(1u, std::thread::hardware_concurrency() / 3u);
		const unsigned workers = fromEnv("GLOB2_SAVE_FUZZ_WORKERS", cap);
		const unsigned cases = fromEnv("GLOB2_SAVE_FUZZ_CASES", workers);
		const unsigned ticks = std::getenv("GLOB2_SAVE_FUZZ_TICKS") ? fromEnv("GLOB2_SAVE_FUZZ_TICKS", 0) : 0;
		ResumePlan plan;
		plan.longTicks = fromEnv("GLOB2_SAVE_FUZZ_RESUME", LongResumeTicks);
		plan.shortTicks = fromEnv("GLOB2_SAVE_FUZZ_SHORT", ShortResumeTicks);
		plan.stride = fromEnv("GLOB2_SAVE_FUZZ_LONG_EVERY", LongResumeEvery);
		if (plan.shortTicks > plan.longTicks) plan.shortTicks = plan.longTicks;
		const unsigned mutations = fromEnv("GLOB2_SAVE_FUZZ_MUTATIONS", MutationsPerGame);
		const unsigned semantic = fromEnv("GLOB2_SAVE_FUZZ_SEMANTIC", SemanticMutations);
		const auto started = std::chrono::steady_clock::now();
		runCampaign(cases, ticks, plan, mutations, semantic, workers, true);
		const double wall = secondsSince(started);
		const double each = cases ? wall / cases : 0;
		report("save fuzz campaign " + std::to_string(cases) + " games x " + std::to_string(mutations) +
			" byte and " + std::to_string(semantic) + " semantic, resume " + std::to_string(plan.shortTicks) +
			"/" + std::to_string(plan.longTicks) + ", wall " + std::to_string(wall) + "s, " +
			std::to_string(each) + "s/game");
	}
}
