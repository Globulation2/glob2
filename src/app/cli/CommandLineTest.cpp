// SPDX-License-Identifier: GPL-3.0-or-later
#include "Glob2Test.h"
#include <nlohmann/json.hpp>
#include "CommandLine.h"
#include <fstream>
#include <sstream>
#include <algorithm>
TEST_SUITE("CommandLine")
{
    TEST_CASE("tournament probability defaults to 95 percent with an explicit zero opt-out")
    {
        const std::vector<std::string> base = {"game", "run", "--map-file", "test.map",
            "--game-seed", "42", "--player", "castor", "--output-dir", "out"};
        const auto request = Cli::parse(base);
        CHECK(request.get("--win-probability") == "950");
        CHECK_FALSE(request.has("--win-probability"));
        for (const char *threshold : {"0", "950", "1000"})
        {
            auto args = base;
            args.insert(args.end(), {"--win-probability", threshold});
            CHECK(Cli::parse(args).get("--win-probability") == threshold);
        }
        for (const char *threshold : {"1", "500", "1001"})
        {
            auto args = base;
            args.insert(args.end(), {"--win-probability", threshold});
            CHECK_THROWS_AS(Cli::parse(args), std::invalid_argument);
        }
        CHECK_THROWS_AS(Cli::parse({"game", "run", "--load-game", "test.game",
            "--output-dir", "out", "--win-probability", "950"}), std::invalid_argument);
    }
	TEST_CASE("registry describes every executable command and help is asset independent")
	{
		const auto schema = Cli::describe();
		CHECK_EQ(schema.at("cli_version"), 2);
		CHECK_EQ(schema.at("schema_version"), 1);
		CHECK_EQ(schema.at("commands").size(), Cli::commands().size());
		for (const auto &c : Cli::commands())
		{
			std::istringstream input(c.path);
			std::vector<std::string> args;
			std::string word;
			while (input >> word)
				args.push_back(word);
			args.push_back("--help");
			const auto request = Cli::parse(args);
			CHECK(request.help);
			CHECK(Cli::help(c.path).find(c.description) != std::string::npos);
			CHECK_EQ(Cli::describe(c.path).at("commands").size(), 1);
			CHECK_FALSE(c.outputs.empty());
			for (const auto &o : c.options)
				CHECK_FALSE(o.description.empty());
		}
	}
    TEST_CASE("private save migration requires an explicit profile and input") {
        const auto request=Cli::parse({"game","migrate","--input","private.game","--legacy-adaptive-174","--output-dir","artifacts/migration"});
        CHECK(request.command=="game migrate");CHECK(request.has("--legacy-adaptive-174"));
        CHECK_THROWS_AS(Cli::parse({"game","migrate","--input","private.game","--output-dir","artifacts/migration"}),std::invalid_argument);
        CHECK_THROWS_AS(Cli::parse({"game","migrate","--legacy-adaptive-174","--output-dir","artifacts/migration"}),std::invalid_argument);
        CHECK_THROWS_AS(Cli::parse({"game","run","--legacy-adaptive-174"}),std::invalid_argument);
        CHECK_THROWS_AS(Cli::parse({"game","migrate","--input","private.txt","--input-format","text","--legacy-adaptive-174","--output-dir","artifacts/migration"}),std::invalid_argument);
    }
	TEST_CASE("default launch groups URLs and help paths")
	{
		CHECK_EQ(Cli::parse(std::vector<std::string>{}).command, "play");
		CHECK_EQ(Cli::parse({"map"}).positionals.at(0), "map");
		CHECK(Cli::parse({"map"}).help);
		CHECK_EQ(Cli::parse({"help", "map", "generate", "--format=json"}).get("--format"), "json");
		CHECK_EQ(Cli::parse({"glob2://j/ABCDEF"}).command, "online join");
		CHECK_EQ(Cli::parse({"play", "-h"}).command, "play");
	}
	TEST_CASE("typed options equals ordered repeats and literal filenames")
	{
		auto r = Cli::parse({"map", "generate", "river", "--output=result.map", "--set", "teams=2",
							 "--set=width=128"});
		CHECK_EQ(r.get("--output"), "result.map");
		CHECK_EQ(r.all("--set").size(), 2);
		CHECK_EQ(r.occurrences.at(1).second, "teams=2");
		r = Cli::parse({"replay", "--", "-named.replay"});
		CHECK_EQ(r.positionals.at(0), "-named.replay");
		CHECK_EQ(Cli::parse({"play", "--username=-name"}).get("--username"), "-name");
		CHECK_EQ(Cli::parse({"map", "generate", "river", "--output", "x", "--seed=4294967295"})
					 .get("--seed"),
				 "4294967295");
	}
	TEST_CASE("Epic launcher metadata starts normal play without retaining credentials")
	{
		const auto request = Cli::parse({
			"-AUTH_LOGIN=unused", "-AUTH_PASSWORD=fake-exchange-code", "-AUTH_TYPE=exchangecode",
			"-epicapp=fake-artifact", "-epicenv=Prod", "-EpicPortal",
			"-epicusername=Fake Player", "-epicuserid=fake-user", "-epiclocale=en-US",
			"-epicovt=C:/Fake Game/.egstore/fake.ovt", "-epicsandboxid=fake-sandbox",
			"-epicdeploymentid=fake-deployment"});
		CHECK_EQ(request.command, "play");
		CHECK(request.options.empty());
		CHECK(request.occurrences.empty());
		CHECK(request.positionals.empty());
		CHECK_FALSE(request.help);
		CHECK_EQ(Cli::parse({"-aUtH_pAsSwOrD=", "-EPICPORTAL"}).command, "play");
	}
	TEST_CASE("Epic Games Launcher v2 metadata on macOS starts normal play")
	{
		// The v2 launcher appends -eglv2 and an API-file path that can contain spaces.
		const auto request = Cli::parse({
			"-AUTH_LOGIN=unused", "-AUTH_PASSWORD=fake-exchange-code", "-AUTH_TYPE=exchangecode",
			"-epicapp=fake-artifact", "-epicenv=Prod", "-EpicPortal",
			"-epicusername=Fake Player", "-epicuserid=fake-user", "-epiclocale=en",
			"-epicsandboxid=fake-sandbox", "-epicdeploymentid=fake-deployment", "-eglv2",
			"-eglv2apipath=/Users/fake/Library/Application Support/com.epicgames.eglv2/api.json"});
		CHECK_EQ(request.command, "play");
		CHECK(request.options.empty());
		CHECK(request.positionals.empty());
		CHECK_EQ(Cli::parse({"-EGLV2", "-EGLV2APIPATH=x"}).command, "play");
	}
	TEST_CASE("Epic metadata preserves real commands help URLs and literal filenames")
	{
		const auto request = Cli::parse({"-EpicPortal", "play", "--username=Player",
			"-AUTH_PASSWORD=fake-code", "--data-dir=assets", "--mute"});
		CHECK_EQ(request.command, "play");
		CHECK_EQ(request.get("--username"), "Player");
		CHECK_EQ(request.all("--data-dir"), std::vector<std::string>{"assets"});
		CHECK(request.has("--mute"));
		CHECK_EQ(request.occurrences.size(), 3);
		CHECK(Cli::parse({"-epicapp=fake", "play", "--help"}).help);
		CHECK_EQ(Cli::parse({"-epicapp=fake", "glob2://j/ABCDEF"}).command, "online join");
		CHECK_EQ(Cli::parse({"replay", "--", "-AUTH_PASSWORD=literal.replay"})
			.positionals.at(0), "-AUTH_PASSWORD=literal.replay");
		CHECK_EQ(Cli::parse({"play", "--username=-epicapp=literal"}).get("--username"),
			"-epicapp=literal");
	}
	TEST_CASE("unknown or malformed launcher arguments fail without exposing values")
	{
		const std::string secret = "fake-value-not-for-diagnostics";
		for (const auto &arguments : std::vector<std::vector<std::string>>{
			{"-EpicPortal=" + secret}, {"-AUTH_PASSWORD", secret},
			{"-AUTH_PASSWORD " + secret}, {"--AUTH_PASSWORD=" + secret},
			{"-AUTH_PASSWORD_EXTRA=" + secret}, {"-epicfuture=" + secret},
			{"-eglv2=" + secret}, {"-eglv2apipath"}, {"-eglv2future=" + secret},
			{"map", "-AUTH_PASSWORD_EXTRA=" + secret},
			{"play", "-epicfuture=" + secret},
			{"-AUTH_PASSWORD=" + secret, "--unknown"}})
		{
			try
			{
				Cli::parse(arguments);
				FAIL("invalid launcher argument was accepted");
			}
			catch (const std::invalid_argument &error)
			{
				CHECK(std::string(error.what()).find(secret) == std::string::npos);
			}
		}
	}
	TEST_CASE("saved games can use the normal presentation loop with explicit display")
	{
		const auto r = Cli::parse({"game", "repeat", "saved.game.gz", "--display",
			"--renderer=software", "--window-size=960x720", "--compute-threads=2", "--ticks=4096"});
		CHECK(r.has("--display")); CHECK_EQ(r.get("--renderer"), "software");
		CHECK_EQ(r.get("--ticks"), "4096"); CHECK_EQ(r.positionals.at(0), "saved.game.gz");
		CHECK_FALSE(Cli::parse({"game", "repeat", "saved.game.gz"}).has("--display"));
		CHECK_THROWS_AS(Cli::parse({"game", "repeat", "saved.game.gz", "--record=out.mp4"}), std::invalid_argument);
	}
	TEST_CASE("the LAN guides' glob2 commands parse")
	{
		// The playtest guide told players to verify the match record with a removed
		// --map option. Every documented `.../src/glob2 <command> ...` line must parse.
		std::size_t commands = 0;
		for (const char *guide : {"docs/multiplayer/lan-playtest.md", "docs/multiplayer/lan.md"})
		{
			std::ifstream in(glob2test::sourceRoot() / guide);
			REQUIRE(in);
			std::string line, command;
			while (std::getline(in, line))
			{
				command += line;
				if (!command.empty() && command.back() == '\\')
				{
					command.pop_back();
					command += ' ';
					continue;
				}
				const auto binary = command.find("src/glob2 ");
				if (binary != std::string::npos)
				{
					std::string rest = command.substr(binary + 10);
					// Placeholders such as <the map> stand for one argument.
					for (std::size_t open; (open = rest.find('<')) != std::string::npos;)
						rest.replace(open, rest.find('>', open) - open + 1, "fixture");
					std::istringstream words(rest);
					std::vector<std::string> args;
					for (std::string word; words >> word;)
						args.push_back(word);
					INFO(guide << ": " << command);
					CHECK_NOTHROW(Cli::parse(args));
					++commands;
				}
				command.clear();
			}
		}
		CHECK(commands > 0);
	}
	TEST_CASE("malformed input fails before handlers")
	{
		const std::vector<std::vector<std::string>> invalid = {
			{"play", "--gpu=auto"},
			{"game", "repeat", "saved.game.gz", "--gpu=automatic"},
			{"--run-game"},
			{"--nox", "x", "10", "1"},
			{"play", "-f"},
			{"play", "--unknown"},
			{"play", "extra"},
			{"play", "--window-size", "1x2junk"},
			{"map", "preview", "x", "--output", "a.png", "--preview", "b.png"},
			{"play", "--username"},
			{"play", "--fullscreen", "--no-fullscreen"},
			{"play", "--fullscreen=true"},
			{"play", "--record-fps", "30"},
			{"map", "generate", "river", "--output", "x", "--seed", "-1"},
			{"map", "generate", "river", "--output", "x", "--seed", "4294967296"},
			{"map", "generate", "river", "--output", "x", "--seed", "1", "--seed", "2"},
			{"map", "generate", "river"},
			{"match", "verify", "x"},
			{"game", "run", "--output-dir", "x"},
			{"game", "run", "--output-dir", "x", "--load-game", "save", "--player", "castor"},
			{"online", "turn-client", "a", "--map-file", "m", "--output-dir", "o",
			 "--orders-per-second", "NaN"},
			{"completion", "unknown"},
			{"help", "missing"}};
		for (const auto &args : invalid)
			CHECK_THROWS_AS(Cli::parse(args), std::invalid_argument);
	}
	TEST_CASE("every leaf accepts a minimal request and rejects missing required inputs")
	{
		for (const auto &c : Cli::commands())
		{
			if (c.path == "help")
				continue;
			std::istringstream path(c.path);
			std::vector<std::string> base;
			std::string word;
			while (path >> word)
				base.push_back(word);
			auto args = base;
			for (unsigned i = 0; i < c.minimumPositionals; ++i)
				args.push_back(c.path == "completion" ? "bash" : "fixture");
			for (const auto &o : c.options)
				if (o.required)
				{
					args.push_back(o.name);
                    if (o.type!="flag") args.push_back("fixture");
				}
			if (c.path == "map generate" || c.path == "map preview")
				args.insert(args.end(), {"--output", "fixture"});
			if (c.path == "game run")
				args.insert(args.end(), {"--load-game", "fixture"});
			CHECK_EQ(Cli::parse(args).command, c.path);
			if (c.minimumPositionals || std::any_of(c.options.begin(), c.options.end(),
													[](const auto &o) { return o.required; }))
				CHECK_THROWS_AS(Cli::parse(base), std::invalid_argument);
			for (const auto &o : c.options)
			{
				if (o.type == "flag")
					continue;
				auto missing = base;
				missing.push_back(o.name);
				CHECK_THROWS_AS(Cli::parse(missing), std::invalid_argument);
				if (!o.repeatable)
				{
					auto duplicate = args;
					// Use help to bypass command requirements while checking scalar parsing.
					duplicate = base;
					duplicate.push_back("--help");
					std::string v = o.choices.empty() ? o.type == "integer"
															? std::to_string(o.minimum)
														: o.type == "resolution" ? "640x480"
														: o.type == "assignment" ? "key=value"
														: o.type == "compute"    ? "auto"
														: o.type == "real"       ? "1"
																				 : "fixture"
													  : o.choices.front();
					duplicate.insert(duplicate.end(), {o.name, v, o.name, v});
					CHECK_THROWS_AS(Cli::parse(duplicate), std::invalid_argument);
				}
			}
			auto jsonHelp = base;
			jsonHelp.insert(jsonHelp.end(), {"--help", "--format=json"});
			CHECK_EQ(Cli::parse(jsonHelp).get("--format"), "json");
		}
	}
	TEST_CASE("completion scripts contain all command options without running jobs")
	{
		for (const auto &shell : {"bash", "zsh", "fish"})
		{
			const auto script = Cli::completion(shell);
			CHECK(script.find("Generated from Glob2 CLI 2") != std::string::npos);
			CHECK(script.find("compute-threads") != std::string::npos);
			CHECK(script.find("game run") != std::string::npos);
		}
	}
	TEST_CASE("help explains the MCP option and links the source and guide")
	{
		const std::string repository = "https://github.com/Globulation2/glob2";
		const std::string guide = "docs/development/mcp-ui-server.md";
		for (const std::string path : {"", "play", "replay"})
		{
			INFO(path);
			const auto text = Cli::help(path);
			CHECK(text.find("--mcp-port") != std::string::npos);
			CHECK(text.find("MCP") != std::string::npos);
			CHECK(text.find("game_guide") != std::string::npos);
			CHECK(text.find(repository + "/blob/master/" + guide) != std::string::npos);
		}
		// Every help page links the source; only game launches describe MCP.
		const auto map = Cli::help("map generate");
		CHECK(map.find(repository) != std::string::npos);
		CHECK(map.find("--mcp-port") == std::string::npos);
	}
	TEST_CASE("play accepts an MCP port for one run and rejects invalid ports")
	{
		CHECK_EQ(Cli::parse({"play", "--mcp-port", "27216"}).get("--mcp-port"), "27216");
		CHECK_EQ(Cli::parse({"replay", "match.replay", "--mcp-port=27217"}).get("--mcp-port"),
				 "27217");
		CHECK_FALSE(Cli::parse({"play"}).has("--mcp-port"));
		for (const char *port : {"0", "65536", "port", "-1"})
			CHECK_THROWS_AS(Cli::parse({"play", "--mcp-port", port}), std::invalid_argument);
		CHECK_THROWS_AS(Cli::parse({"map", "generate", "river", "--mcp-port", "27216"}),
						std::invalid_argument);
	}
}

TEST_SUITE("GradientCollectionCommandLine") {
TEST_CASE("gradient work stats is an independent game-run observer") {
    CHECK_NOTHROW(Cli::parse({"game","run","--output-dir","artifacts/gradient-cli-test","--load-game","checkpoint.game.gz","--gradient-work-stats","artifacts/gradient-cli-test/work.csv"}));
    CHECK_THROWS(Cli::parse({"game","repeat","checkpoint.game.gz","--gradient-work-stats","work.csv"}));
}
TEST_CASE("interval exploration requires explicit headless collection") {
    CHECK_NOTHROW(Cli::parse({"game","run","--output-dir","artifacts/gradient-cli-test","--load-game","checkpoint.game.gz","--resource-gradient-probe",
        "--resource-gradient-exploration","32,128,512","--resource-gradient-exploration-seed","4294967295"}));
    CHECK_THROWS(Cli::parse({"game","run","--output-dir","artifacts/gradient-cli-test","--load-game","checkpoint.game.gz","--resource-gradient-exploration","32"}));
    CHECK_THROWS(Cli::parse({"game","run","--output-dir","artifacts/gradient-cli-test","--load-game","checkpoint.game.gz","--resource-gradient-probe",
        "--resource-gradient-exploration","32","--write-replay"}));
    for (const auto* invalid:{"32,","32,32","nope","7","8","16","31","65537"})
        CHECK_THROWS(Cli::parse({"game","run","--output-dir","artifacts/gradient-cli-test","--load-game","checkpoint.game.gz","--resource-gradient-probe",
            "--resource-gradient-exploration",invalid}));
}
}

TEST_CASE("resource claims switch selects the default or a claims-off new game" * doctest::test_suite("CommandLine"))
{
    const std::vector<std::string> base={"game","run","--output-dir","artifacts/claims-switch-cli","--map-file","test.map","--game-seed","42","--player","castor"};
    auto with=[&](std::initializer_list<std::string> extra){auto args=base;args.insert(args.end(),extra);return args;};
    CHECK_NOTHROW(Cli::parse(base));
    CHECK_NOTHROW(Cli::parse(with({"--resource-claims","default"})));
    CHECK_NOTHROW(Cli::parse(with({"--resource-claims","default","--write-replay"})));
    CHECK_NOTHROW(Cli::parse(with({"--resource-claims","off"})));
    CHECK_THROWS(Cli::parse(with({"--resource-claims","on"})));
    // A replay restores claims on playback, so a claims-off game cannot record one.
    CHECK_THROWS(Cli::parse(with({"--resource-claims","off","--write-replay"})));
    // A saved game keeps the claim setting it was started with.
    for(const auto* value:{"default","off"})
        CHECK_THROWS(Cli::parse({"game","run","--output-dir","artifacts/claims-switch-cli","--load-game","test.game","--resource-claims",value}));
    CHECK_NOTHROW(Cli::parse({"game","run","--output-dir","artifacts/claims-switch-cli","--load-game","test.game"}));
}
