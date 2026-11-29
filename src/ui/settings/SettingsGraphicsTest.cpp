// SPDX-License-Identifier: GPL-3.0-or-later
#include "HeadlessGlobals.h"
#include "Settings.h"
#include "HandPreferenceScreen.h"
#include "AudioPreferenceScreen.h"
#include "SoundMixer.h"
#include "CommandLine.h"
#include "ScopedEnvironment.h"
#include "ui/FrontendUI.h"
#include <InterfacePresentation.h>
#include <ScreenStack.h>
#include <filesystem>
#include <Toolkit.h>
#include <FileManager.h>
#include <fstream>
#include <array>
#include <utility>
#include <vector>

namespace
{
const std::array<bool Settings::*, 8> effects = {
	&Settings::clouds, &Settings::cloudShadows, &Settings::buildingParticles,
	&Settings::fullMagicEffects, &Settings::translucentPanels, &Settings::translucentPathLines,
	&Settings::smoothProgressIndicators, &Settings::decorativeAnimations};
}
TEST_SUITE("SettingsGraphics")
{
    TEST_CASE("Telugu player names reject oversized edits and preserve saved preferences [writes-preferences]")
    {
        glob2test::HeadlessGlobals globals;
        Settings settings;
        for (const std::string input : {std::string(), std::string("ASCII player"),
             std::string("తెలుగు"), std::string(32, 'a'), std::string(29, 'a') + "గ"})
        {
            settings.setUsername(input);
            CHECK(settings.getUsername() == input);
        }
        settings.setUsername("తెలుగు");
        for (const std::string oversized : {std::string("తెలుగు పరీక్ష"),
             std::string(33, 'a'), std::string(31, 'a') + "é", std::string(31, 'a') + "😀"})
        {
            settings.setUsername(oversized);
            CHECK(settings.getUsername() == "తెలుగు");
        }
        settings.language = "te";
        const std::string file = "telugu-player-preferences.txt";
        REQUIRE(settings.save(file));
        Settings loaded;
        loaded.load(file);
        CHECK(loaded.getUsername() == "తెలుగు");
        CHECK(loaded.language == "te");
        std::filesystem::remove(std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file);
    }

    TEST_CASE("retired gradient verification preference is ignored and CLI options are rejected")
    {
        glob2test::HeadlessGlobals globals;
        CHECK_THROWS_AS(Cli::parse({"play","--gradient-verify=on"}),std::invalid_argument);
        const std::string name="retired-gradient-verify.txt";
        const auto path=std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0))/name;
        {std::ofstream out(path);out<<"gradientVerify=1\ngradientBackend=scalar\n";}
        Settings settings;settings.load(name);
        CHECK(settings.gradientConfiguration().backend==gradient_kernel::Backend::Scalar);
        std::filesystem::remove(path);
    }

    TEST_CASE("gradient settings preserve explicit variants and CLI precedence")
    {
        using namespace gradient_kernel;
        glob2test::ScopedEnvironment environment("GLOB2_GRADIENT_BACKEND", "");
        glob2test::HeadlessGlobals globals;
        const std::string file="gradient-backend-test.txt";
        const auto path=std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0))/file;
        Settings settings;
        for(const auto backend:{Backend::Scalar,Backend::SSE2,Backend::NEON,Backend::OpenCL,Backend::Vulkan,Backend::WebGPU}){
            settings.gradientBackend=backend;settings.gradientAlgorithm=backend==Backend::Vulkan || backend==Backend::WebGPU?Algorithm::Jacobi:Algorithm::Frozen8;
            REQUIRE(settings.save(file));Settings loaded;loaded.load(file);
            CHECK(loaded.gradientBackend==backend);CHECK(loaded.gradientConfiguration()==settings.gradientConfiguration());
        }
        for(bool legacy:{false,true}){
            {std::ofstream out(path);out<<"gpuCompute="<<legacy<<'\n';}
            settings.load(file);CHECK(settings.gradientConfiguration().backend==(legacy?Backend::OpenCL:Backend::CPU));
        }
        globals->applyCommand(Cli::parse({"play","--gpu=off","--gradient-backend=vulkan","--gradient-algorithm=jacobi"}));
        CHECK(globals->gradientConfiguration().backend==Backend::Vulkan);
        CHECK(globals->gradientConfiguration().algorithm==Algorithm::Jacobi);
        globals->applyCommand(Cli::parse({"play","--gradient-backend=scalar","--gradient-algorithm=jacobi"}));
        CHECK_THROWS_AS(globals->gradientConfiguration(),std::invalid_argument);
        std::filesystem::remove(path);
    }

	TEST_CASE("mobile audio startup requires an explicit saved choice")
	{
		glob2test::HeadlessGlobals globals;
		const std::string file = "audio-preference-test.txt";
		const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file;
		Settings settings;
		settings.mute = 0;
		settings.applyAudioStartupPolicy(false);
		CHECK(settings.mute == 0); // Desktop defaults are unchanged.
		for (const char *legacy : {"mute=0\nmusicVolume=123\nvoiceVolume=91\n", "mute=1\n",
			"mute=0\naudioPreferenceChosen=invalid\n", "mute=0\naudioPreferenceChosen=1x\n"})
		{
			{ std::ofstream out(path); out << legacy; }
			settings.load(file);
			CHECK_FALSE(settings.audioPreferenceChosen);
			const auto music = settings.musicVolume, voice = settings.voiceVolume;
			settings.applyAudioStartupPolicy(true);
			CHECK(settings.mute == 1);
			CHECK(settings.musicVolume == music);
			CHECK(settings.voiceVolume == voice);
			REQUIRE(settings.save(file));
			settings.load(file);
			CHECK_FALSE(settings.audioPreferenceChosen); // Other saves never imply consent.
		}
		for (bool sound : {false, true})
		{
			settings.audioPreferenceChosen = true;
			settings.mute = !sound;
			REQUIRE(settings.save(file));
			Settings loaded;
			loaded.load(file);
			CHECK(loaded.audioPreferenceChosen);
			loaded.applyAudioStartupPolicy(true);
			CHECK(loaded.mute == !sound);
		}
		std::filesystem::remove(path);
	}

	TEST_CASE("audio choice saves before enabling the mixer and fails silently [writes-preferences]")
	{
		glob2test::ScopedEnvironment audio("SDL_AUDIODRIVER", "dummy");
		REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
		struct QuitAudio { ~QuitAudio() { SDL_QuitSubSystem(SDL_INIT_AUDIO); } } quit;
		glob2test::HeadlessGlobals globals;
		auto &settings = globals->settings;
		for (bool sound : {false, true})
		{
			settings.audioPreferenceChosen = false;
			settings.mute = 0;
			settings.applyAudioStartupPolicy(true);
			globals->mix = std::make_unique<SoundMixer>(settings.musicVolume, settings.voiceVolume, settings.mute);
			CHECK_FALSE(globals->mix->enabled()); // The production startup constructor is silent.
			AudioPreferenceScreen screen;
			screen.choose(sound);
			CHECK(settings.audioPreferenceChosen);
			CHECK(settings.mute == !sound);
			CHECK(globals->mix->enabled() == sound);
			Settings loaded;
			loaded.load();
			loaded.applyAudioStartupPolicy(true);
			CHECK(loaded.audioPreferenceChosen);
			CHECK(loaded.mute == !sound);
		}
		const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / "preferences.txt";
		std::filesystem::remove(path);
		std::filesystem::create_directory(path);
		settings.audioPreferenceChosen = false;
		settings.mute = 1;
		globals->mix = std::make_unique<SoundMixer>(190, 190, true);
		AudioPreferenceScreen failed;
		failed.choose(true);
		CHECK_FALSE(settings.audioPreferenceChosen);
		CHECK(settings.mute == 1);
		CHECK_FALSE(globals->mix->enabled());
		std::filesystem::remove(path);
	}

	TEST_CASE("illustrated audio choices work on phones without implicit sound [display][writes-preferences][artifacts]")
	{
		glob2test::ScopedEnvironment touch("GLOB2_MOBILE_UI", "1");
		glob2test::GlobalsOptions options{.display = true, .loadStrings = true, .width = 390, .height = 844,
			.screenFlags = GAGCore::GraphicContext::PORTABLEGPU,
			.beforeLoad = [](GlobalContainer &g) { g.settings.mute = 0; g.settings.audioPreferenceChosen = false; }};
		glob2test::HeadlessGlobals globals(options);
		CHECK(globals->settings.mute == 1);
		CHECK_FALSE(globals->settings.audioPreferenceChosen);
		CHECK_FALSE(globals->mix->enabled());
		REQUIRE(GAGCore::Toolkit::getSprite("data/gfx/audiochoice")->getFrameCount() == 2);
		for (bool sound : {false, true})
		{
			globals->settings.audioPreferenceChosen = false;
			globals->settings.mute = 1;
			AudioPreferenceScreen screen;
			screen.beginExecution(globals->gfx);
			screen.paintFrame(SDL_GetTicks());
			SDL_Event escape{};
			escape.type = SDL_EVENT_KEY_DOWN;
			escape.key.key = SDLK_ESCAPE;
			screen.handleExecutionEvent(escape);
			CHECK(screen.isExecutionRunning());
			CHECK_FALSE(globals->settings.audioPreferenceChosen);
			CHECK(globals->settings.mute == 1);
			globals->gfx->printScreen(sound ? "audio-choice-sound.bmp" : "audio-choice-silence.bmp");
			globals->gfx->nextFrame(); // Flush the portable renderer's deferred capture.
			const auto bounds = screen.host().bounds(sound ? "audio.picture.sound" : "audio.picture.silence");
			REQUIRE_FALSE(bounds.empty());
			screen.host().tapAt(bounds.center());
			CHECK(globals->settings.audioPreferenceChosen);
			CHECK(globals->settings.mute == !sound);
			CHECK_FALSE(screen.isExecutionRunning());
			screen.finishExecution();
		}
		CHECK(glob2test::retainFromProfile(".bmp") == 2);
	}

    TEST_CASE("first-launch hand choice persists and migrates existing side preferences")
    {
        glob2test::HeadlessGlobals globals;
        const std::string file = "hand-preference-test.txt";
        const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file;
        Settings settings;
        CHECK_FALSE(settings.thumbSideChosen);
        for (int side : {Settings::THUMB_LEFT, Settings::THUMB_RIGHT}) {
            { std::ofstream out(path); out << "thumbSide=" << side << '\n'; }
            settings.load(file);
            CHECK(settings.thumbSideChosen);
            CHECK(settings.thumbSide == side);
            settings.thumbSideChosen = false;
            REQUIRE(settings.save(file));
            settings.load(file);
            CHECK_FALSE(settings.thumbSideChosen);
            settings.thumbSideChosen = true;
            REQUIRE(settings.save(file));
            settings.load(file);
            CHECK(settings.thumbSideChosen);
            CHECK(settings.thumbSide == side);
        }
        for (const char *invalid : {"clouds=1\n", "thumbSide=99\n", "thumbSide=0\nthumbSideChosen=invalid\n"}) {
            { std::ofstream out(path); out << invalid; }
            settings.load(file);
            CHECK_FALSE(settings.thumbSideChosen);
        }
        std::filesystem::remove(path);
    }

	TEST_CASE("hand-choice screen saves both sides and retains a choice after write failure [writes-preferences]")
	{
		glob2test::HeadlessGlobals globals;
		auto &settings = globals->settings;
		HandPreferenceScreen invalid;
		invalid.choose(-1);
		CHECK_FALSE(settings.thumbSideChosen);
		for (int side : {Settings::THUMB_LEFT, Settings::THUMB_RIGHT}) {
			HandPreferenceScreen screen;
			screen.choose(side);
			CHECK(settings.thumbSideChosen);
			CHECK(settings.thumbSide == side);
			Settings loaded;
			loaded.load();
			CHECK(loaded.thumbSideChosen);
			CHECK(loaded.thumbSide == side);
		}
		const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / "preferences.txt";
		std::filesystem::remove(path);
		std::filesystem::create_directory(path);
		settings.thumbSideChosen = false;
		settings.thumbSide = Settings::THUMB_RIGHT;
		HandPreferenceScreen failed;
		failed.choose(Settings::THUMB_LEFT);
		CHECK_FALSE(settings.thumbSideChosen);
		CHECK(settings.thumbSide == Settings::THUMB_RIGHT);
		std::filesystem::remove(path);
	}

	TEST_CASE("illustrated hand choices activate through their phone overlay [display][writes-preferences]")
	{
		glob2test::ScopedEnvironment touch("GLOB2_MOBILE_UI", "1");
		glob2test::GlobalsOptions options{.display = true, .loadStrings = true, .width = 390, .height = 844,
			.screenFlags = GAGCore::GraphicContext::PORTABLEGPU};
		glob2test::HeadlessGlobals globals(options);
		for (int side : {Settings::THUMB_LEFT, Settings::THUMB_RIGHT}) {
			globals->settings.thumbSideChosen = false;
			HandPreferenceScreen screen;
			screen.beginExecution(globals->gfx);
			screen.paintFrame(SDL_GetTicks());
			const auto bounds = screen.host().bounds(side == Settings::THUMB_LEFT ? "hand.grip.left" : "hand.grip.right");
			REQUIRE_FALSE(bounds.empty());
			screen.host().tapAt(bounds.center());
			CHECK(globals->settings.thumbSideChosen);
			CHECK(globals->settings.thumbSide == side);
			CHECK_FALSE(screen.isExecutionRunning());
			screen.finishExecution();
		}
	}

	TEST_CASE("the hand prompt asks only touch players, never a mouse player in a small frame")
	{
		glob2test::ScopedEnvironment unforced("GLOB2_MOBILE_UI", "");
		glob2test::HeadlessGlobals globals;
		auto &settings = globals->settings;
		const auto restorePreference = GAGCore::presentationPreference;
		const auto restoreViewport = GAGCore::presentationViewport;
		const auto restoreInput = GAGCore::presentationInput;
		settings.thumbSideChosen = false;
		GAGCore::ViewportMetrics portal;
		portal.width = 800;
		portal.height = 450; // a web portal's desktop embed: too short for the spacious layout
		GAGCore::InputCapabilities mouse;
		GAGCore::InputCapabilities touch;
		touch.touch = true;
		touch.hover = false;
		for (const auto preference : {GAGCore::PresentationPreference::Automatic, GAGCore::PresentationPreference::Desktop})
		{
			GAGCore::presentationPreference = preference;
			GAGCore::updatePresentation(portal, mouse);
			// The frame is compact, but a mouse has no thumb side: asking would loop,
			// since "Use desktop layout" cannot make the frame any bigger.
			CHECK(GAGCore::presentationState.layout == GAGCore::PresentationLayout::Compact);
			CHECK(Glob2UI::touchPresentation());
			CHECK_FALSE(HandPreferenceScreen::needed());
		}
		GAGCore::presentationPreference = GAGCore::PresentationPreference::Automatic;
		GAGCore::updatePresentation(portal, touch);
		CHECK(HandPreferenceScreen::needed());
		settings.thumbSideChosen = true;
		CHECK_FALSE(HandPreferenceScreen::needed());
		settings.thumbSideChosen = false;
		{
			// Phone emulation through the override keeps asking on a mouse host.
			glob2test::ScopedEnvironment forced("GLOB2_MOBILE_UI", "1");
			GAGCore::updatePresentation(portal, mouse);
			CHECK(HandPreferenceScreen::needed());
		}
		GAGCore::presentationPreference = restorePreference;
		GAGCore::updatePresentation(restoreViewport, restoreInput);
	}

	TEST_CASE("hand-choice screen switches to the desktop layout and keeps the old one after write failure [writes-preferences]")
	{
		glob2test::ScopedEnvironment unforced("GLOB2_MOBILE_UI", "");
		glob2test::HeadlessGlobals globals;
		auto &settings = globals->settings;
		const auto restore = GAGCore::presentationPreference;
		settings.interfacePresentation = "phone";
		GAGCore::presentationPreference = GAGCore::PresentationPreference::Phone;
		{
			HandPreferenceScreen screen;
			screen.useDesktopLayout();
			CHECK(settings.interfacePresentation == "desktop");
			CHECK(GAGCore::presentationPreference == GAGCore::PresentationPreference::Desktop);
			CHECK_FALSE(settings.thumbSideChosen);
			Settings loaded;
			loaded.load();
			CHECK(loaded.interfacePresentation == "desktop");
		}
		const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / "preferences.txt";
		std::filesystem::remove(path);
		std::filesystem::create_directory(path);
		settings.interfacePresentation = "phone";
		GAGCore::presentationPreference = GAGCore::PresentationPreference::Phone;
		{
			HandPreferenceScreen failed;
			failed.useDesktopLayout();
			CHECK(settings.interfacePresentation == "phone");
			CHECK(GAGCore::presentationPreference == GAGCore::PresentationPreference::Phone);
		}
		std::filesystem::remove(path);
		GAGCore::presentationPreference = restore;
	}

	TEST_CASE("desktop layout is offered on the hand-choice screen and applied only once confirmed [display][writes-preferences]")
	{
		glob2test::ScopedEnvironment unforced("GLOB2_MOBILE_UI", "");
		glob2test::GlobalsOptions options{.display = true, .loadStrings = true, .width = 390, .height = 844,
			.screenFlags = GAGCore::GraphicContext::PORTABLEGPU};
		glob2test::HeadlessGlobals globals(options);
		auto &settings = globals->settings;
		const auto restore = GAGCore::presentationPreference;
		auto tap = [](GAGGUI::Screen *screen, const std::string &key) {
			auto *ui = dynamic_cast<GAGGUI::ui::UIScreen *>(screen);
			REQUIRE(ui);
			ui->paintFrame(SDL_GetTicks());
			const auto bounds = ui->host().bounds(key);
			REQUIRE_FALSE(bounds.empty());
			ui->host().tapAt(bounds.center());
		};
		for (const bool confirm : {false, true}) {
			settings.interfacePresentation = "phone";
			settings.thumbSideChosen = false;
			GAGCore::presentationPreference = GAGCore::PresentationPreference::Phone;
			GAGGUI::ScreenStack screens(*globals->gfx);
			int result = 0;
			screens.push(std::make_unique<HandPreferenceScreen>(&screens),
				[&result](GAGGUI::Screen &, int value) { result = value; });
			screens.frame(SDL_GetTicks(), {}, false);
			auto *hand = screens.top();
			REQUIRE(dynamic_cast<HandPreferenceScreen *>(hand));
			// Without a screen stack there is nowhere to confirm, so no option.
			{
				HandPreferenceScreen standalone;
				standalone.beginExecution(globals->gfx);
				standalone.paintFrame(SDL_GetTicks());
				CHECK(standalone.host().find("hand.desktop") == nullptr);
			}
			tap(hand, "hand.desktop");
			screens.frame(SDL_GetTicks(), {}, false);
			// The confirmation is a separate dialog; nothing changes until it is answered.
			REQUIRE(screens.top() != hand);
			CHECK(settings.interfacePresentation == "phone");
			tap(screens.top(), confirm ? "choice/0" : "choice/1");
			screens.frame(SDL_GetTicks(), {}, false);
			screens.frame(SDL_GetTicks(), {}, false);
			if (confirm) {
				CHECK(settings.interfacePresentation == "desktop");
				CHECK(GAGCore::presentationPreference == GAGCore::PresentationPreference::Desktop);
				CHECK(result == HandPreferenceScreen::USE_DESKTOP_LAYOUT);
				CHECK_FALSE(screens.running());
			} else {
				CHECK(settings.interfacePresentation == "phone");
				CHECK(screens.top() == hand);
			}
		}
		GAGCore::presentationPreference = restore;
	}

    TEST_CASE("GPU local preference is opt-in for graphical and headless games")
    {
        glob2test::ScopedEnvironment backend("GLOB2_GRADIENT_BACKEND", "");
        glob2test::HeadlessGlobals globals;
        const std::string file = "gpu-compute-test.txt";
        const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file;
        Settings settings;
        CHECK_FALSE(settings.gpuComputeEnabled());
        REQUIRE(settings.save(file));
        settings.load(file);
        CHECK_FALSE(settings.gpuCompute.has_value());
        CHECK_FALSE(settings.gpuComputeEnabled());
        for (bool enabled : {false, true}) {
            settings.gpuCompute = enabled;
            settings.setGraphicsDetail(!enabled);
            REQUIRE(settings.save(file));
            Settings loaded; loaded.load(file);
            REQUIRE(loaded.gpuCompute.has_value());
            CHECK(loaded.gpuComputeEnabled() == enabled);
        }
        for (const char* value : {"", "auto", "true", "2", "1oops"}) {
            { std::ofstream out(path); out << "gpuCompute=" << value << '\n'; }
            settings.gpuCompute = false;
            settings.load(file);
            CHECK_FALSE(settings.gpuCompute.has_value());
            CHECK_FALSE(settings.gpuComputeEnabled());
        }
        { std::ofstream out(path); out << "clouds=1\n"; }
        settings.gpuCompute = true;
        settings.load(file);
        CHECK_FALSE(settings.gpuCompute.has_value());

        globals->settings.gpuCompute.reset();
        globals->applyCommand(Cli::parse({"game", "repeat", "saved.game.gz", "--display"}));
        CHECK_FALSE(globals->gpuComputeEnabled());
        globals->applyCommand(Cli::parse({"game", "repeat", "saved.game.gz"}));
        CHECK(globals->runNoX);
        CHECK_FALSE(globals->gpuComputeEnabled());
        CHECK(globals->gradientConfiguration().backend == gradient_kernel::Backend::CPU);
        globals->settings.gpuCompute = false;
        CHECK_FALSE(globals->gpuComputeEnabled());
        globals->applyCommand(Cli::parse({"game", "repeat", "saved.game.gz", "--gpu=on"}));
        CHECK(globals->gpuComputeEnabled());
        CHECK_FALSE(*globals->settings.gpuCompute);
        globals->applyCommand(Cli::parse({"game", "repeat", "saved.game.gz", "--gpu=off"}));
        CHECK_FALSE(globals->gpuComputeEnabled());
        globals->gpuComputeOverride.reset();
        globals->settings.gpuCompute = true;
        {
            glob2test::ScopedEnvironment cpu("GLOB2_GRADIENT_BACKEND", "cpu");
            CHECK_FALSE(globals->gpuComputeEnabled());
            globals->gpuComputeOverride = true;
            CHECK(globals->gpuComputeEnabled());
        }
        globals->gpuComputeOverride.reset();
        globals->settings.gpuCompute = false;
        {
            glob2test::ScopedEnvironment gpu("GLOB2_GRADIENT_BACKEND", "opencl");
            CHECK(globals->gpuComputeEnabled());
            globals->gpuComputeOverride = false;
            CHECK_FALSE(globals->gpuComputeEnabled());
        }
        std::filesystem::remove(path);
    }

    TEST_CASE("renderer preference migrates flags and round trips without startup overrides")
    {
        glob2test::HeadlessGlobals globals;
        const std::string file = "renderer-preference-test.txt";
        const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file;
        Settings settings;
        CHECK(settings.rendererBackend == GAGCore::RendererBackend::Auto);
        for (const auto &[flags, expected] : std::array{
#if defined(GLOB2_MOBILE) || defined(__EMSCRIPTEN__)
            std::pair{0, GAGCore::RendererBackend::Software},
            std::pair{int(GAGCore::GraphicContext::USEGPU), GAGCore::RendererBackend::LegacyGL},
#else
            // The historical desktop toggle offered Software (its default, no GPU
            // flag) or OpenGL; neither pins a family, so both migrate to Auto.
            std::pair{int(GAGCore::GraphicContext::RESIZABLE | GAGCore::GraphicContext::CUSTOMCURSOR), GAGCore::RendererBackend::Auto},
            std::pair{int(GAGCore::GraphicContext::USEGPU), GAGCore::RendererBackend::Auto},
#endif
            std::pair{int(GAGCore::GraphicContext::PORTABLEGPU), GAGCore::RendererBackend::PortableSDL}}) {
            { std::ofstream out(path); out << "screenFlags=" << flags << '\n'; }
            settings.load(file);
            CHECK(settings.rendererBackend == expected);
        }
        for (auto backend : GAGCore::RendererBackends) {
            settings.rendererBackend = backend;
            REQUIRE(settings.save(file));
            Settings loaded; loaded.load(file);
            CHECK(loaded.rendererBackend == backend);
        }
        { std::ofstream out(path); out << "rendererBackend=invalid\nscreenFlags=1\n"; }
        settings.load(file);
        CHECK(settings.rendererBackend == GAGCore::RendererBackend::Auto);
        std::filesystem::remove(path);
    }
    TEST_CASE("startup lets Auto follow the measured renderer order without persisting the request")
    {
        using GAGCore::GraphicContext;
        using GAGCore::RendererBackend;
        const Settings settings;
        const unsigned flags = startupScreenFlags(settings.screenFlags);
        CHECK((flags & settings.screenFlags) == settings.screenFlags);
        CHECK((flags & GraphicContext::PORTABLEGPU) == 0);
        CHECK((settings.screenFlags & (GraphicContext::USEGPU | GraphicContext::PREFERDEVICE)) == 0); // not persisted
        const auto order = GraphicContext::automaticRendererOrder(flags);
        REQUIRE(!order.empty());
        CHECK(order.back() == RendererBackend::Software);
#if defined(__EMSCRIPTEN__)
        CHECK(flags == settings.screenFlags);
#elif defined(GLOB2_MOBILE)
        CHECK((flags & GraphicContext::PREFERDEVICE) != 0);
        CHECK(order == std::vector{RendererBackend::SDLGPU, RendererBackend::PortableSDL, RendererBackend::Software});
#else
        CHECK((flags & GraphicContext::USEGPU) != 0);
        CHECK((flags & GraphicContext::PREFERDEVICE) != 0);
        // The measured desktop orders (docs/architecture/rendering.md); Legacy
        // GL drops out of builds without OpenGL.
        auto withoutLegacy = order;
        std::erase(withoutLegacy, RendererBackend::LegacyGL);
#ifdef __APPLE__
        // Metal first on macOS; OpenGL follows.
        CHECK(withoutLegacy == std::vector{RendererBackend::SDLGPU, RendererBackend::ProgrammableGL,
            RendererBackend::PortableSDL, RendererBackend::Software});
#else
        CHECK(withoutLegacy == std::vector{RendererBackend::ProgrammableGL, RendererBackend::SDLGPU,
            RendererBackend::PortableSDL, RendererBackend::Software});
#endif
        if (withoutLegacy.size() != order.size())
#ifdef __APPLE__
            CHECK(order[2] == RendererBackend::LegacyGL);
#else
            CHECK(order[1] == RendererBackend::LegacyGL);
#endif
#endif
    }
    TEST_CASE("render ceiling defaults migrates validates and round trips")
    {
        glob2test::HeadlessGlobals globals;
        const std::string file = "render-fps-test.txt";
        const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file;
        Settings settings;
        CHECK(settings.targetRenderFps == 60);
        for (int fps : Settings::RENDER_FPS_PRESETS) {
            settings.targetRenderFps = fps;
            settings.setGraphicsDetail(false);
            CHECK(settings.targetRenderFps == fps);
            REQUIRE(settings.save(file));
            Settings loaded; loaded.load(file);
            CHECK(loaded.targetRenderFps == fps);
        }
        for (const char *value : {"", "garbage", "60oops", "-1", "26", "9999999999999999999"}) {
            { std::ofstream out(path); out << "targetRenderFps=" << value << '\n'; }
            settings.targetRenderFps = 0;
            settings.load(file);
            CHECK(settings.targetRenderFps == 60);
        }
        { std::ofstream out(path); out << "optionFlags=129\n"; }
        settings.targetRenderFps = 0;
        settings.load(file);
        CHECK(settings.targetRenderFps == 60);
        std::filesystem::remove(path);
    }

    TEST_CASE("edge scrolling defaults migrate and independent modes round trip")
    {
        glob2test::HeadlessGlobals globals;
        const std::string file = "edge-scroll-test.txt";
        const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file;
        { std::ofstream out(path); out << "scrollWheelEnabled=1\n"; }
        Settings legacy; legacy.load(file);
        CHECK(legacy.edgeScrollingEnabled(true));
        CHECK_FALSE(legacy.edgeScrollingEnabled(false));
        for (bool fullscreen : {false, true})
            for (bool windowed : {false, true})
            {
                legacy.edgeScrollFullscreen = fullscreen;
                legacy.edgeScrollWindowed = windowed;
                REQUIRE(legacy.save(file));
                Settings loaded; loaded.load(file);
                CHECK(loaded.edgeScrollingEnabled(true) == fullscreen);
                CHECK(loaded.edgeScrollingEnabled(false) == windowed);
            }
        std::filesystem::remove(path);
    }
	TEST_CASE("text size applies to desktop and touch independently of interface scale")
	{
		glob2test::HeadlessGlobals globals;
		const double touchBase = Glob2UI::frontendTheme().touchTextScale;
		CHECK(touchBase == doctest::Approx(1.15));
		for (int percent : {100,125,150})
		{
			globals->settings.setTextSizePercent(percent);
			// Desktop: authored pixels times the preference, whatever the scale.
			auto desktop = Glob2UI::Presentation::forSurface(800, 600, 1.5, false);
			Glob2UI::applyTextSize(desktop, touchBase);
			CHECK(desktop.textUnit == doctest::Approx(percent / 100.0));
			// Touch: points, so the same physical size on every logical surface.
			for (double unit : {1.0, 1.54, 2.05})
			{
				auto touch = Glob2UI::Presentation::forSurface(800, 600, unit, true);
				Glob2UI::applyTextSize(touch, touchBase);
				CHECK(touch.textUnit == doctest::Approx(unit * 1.15 * percent / 100.0));
				CHECK(touch.textPt(100) == touch.pt(100 * percent / 100.0));
			}
		}
		globals->settings.setTextSizePercent(100);
	}
	TEST_CASE("legacy preferences migrate and independent effects round trip")
	{
		glob2test::HeadlessGlobals globals;
		const std::string file = "graphics-test.txt";
		const auto path = std::filesystem::path(GAGCore::Toolkit::getFileManager()->getDir(0)) / file;
		for (bool reduced : {false, true})
		{
			{ std::ofstream out(path); out << "optionFlags=" << (128 + reduced) << '\n'; }
			Settings s; s.load(file);
			for (auto field : effects) CHECK(s.*field == !reduced);
			CHECK(s.optionFlags == 128);
			CHECK(s.showColonySkins);
			CHECK(s.save(file));
			Settings reloaded; reloaded.load(file);
			for (auto field : effects) CHECK(reloaded.*field == !reduced);
		}
		{ std::ofstream out(path); out << "optionFlags=129\nclouds=1\ntranslucentPanels=1\n"; }
		Settings mixed; mixed.load(file);
		CHECK(mixed.clouds); CHECK(!mixed.cloudShadows); CHECK(mixed.translucentPanels);
		CHECK(mixed.optionFlags == 128);
		mixed.setGraphicsDetail(true);
		for (auto field : effects) CHECK(mixed.*field);
		mixed.setGraphicsDetail(false);
		for (auto field : effects) CHECK(!(mixed.*field));
		CHECK(mixed.optionFlags == 128);
		for (size_t i = 0; i < effects.size(); ++i)
		{
			mixed.setGraphicsDetail(false); mixed.*effects[i] = true;
			REQUIRE(mixed.save(file));
			Settings s; s.load(file);
			for (size_t j = 0; j < effects.size(); ++j) CHECK(s.*effects[j] == (i == j));
		}
		{ std::ofstream out(path); out << "clouds=0\n"; }
		Settings defaults; defaults.load(file);
		CHECK(!defaults.clouds);
#ifndef __EMSCRIPTEN__
		CHECK(defaults.cloudShadows); CHECK(defaults.fullMagicEffects);
#endif
		defaults.showColonySkins = false;
        defaults.setGraphicsDetail(true);
        CHECK_FALSE(defaults.showColonySkins);
        REQUIRE(defaults.save(file));
        Settings hidden; hidden.load(file);
        CHECK_FALSE(hidden.showColonySkins);
		std::filesystem::remove(path);
	}
}
