// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include "Settings.h"
#include "AgeGate.h"
#include "DeviceProfile.h"
#include "EngineTiming.h"
#include "BuildingType.h"
#include <InterfacePresentation.h>
#include "GUIBase.h"
#include "Utilities.h"
#include <Stream.h>
#include <BinaryStream.h>
#include <GAG.h>
#include <FileManager.h>
#include <StringTable.h>
#include <string>
#include <algorithm>
#include <charconv>
#include <iterator>
#include <utility>
#include <StreamBackend.h>

using namespace GAGCore;

Settings::Settings()
{
	// set default values in settings or load them
	const char *newUsername;

#	ifdef WIN32
		newUsername=getenv("USERNAME");
#	else // angel > case of Unix and MacIntosh Systems
		newUsername=getenv("USER");		
#	endif
	if (!newUsername)
		newUsername="player";
	username=newUsername;

	screenFlags = GraphicContext::RESIZABLE | GraphicContext::CUSTOMCURSOR;
#if !defined(GLOB2_MOBILE) && !defined(__EMSCRIPTEN__)
	// A first desktop launch fills the screen as a maximized window; the size
	// below is what restoring it gives. Saved profiles keep their own choice.
	screenFlags |= GraphicContext::MAXIMIZED;
#endif
	screenWidth = 1280;
	screenHeight = 720;
	uiScale = 0;
	optionFlags = 0;
	setGraphicsDetail(true);
#ifdef __EMSCRIPTEN__
	graphicsDetailAdaptive = true;
#else
	graphicsDetailAdaptive = false;
#endif
	automaticTorus = false;
	language.clear(); // follow the system until the player picks one
	musicVolume = 190;
	voiceVolume = 190;
#ifdef GLOB2_MOBILE
	mute = 1;
#else
	mute = 0;
#endif
	rememberUnit = 1;
	gameSpeed = GAME_SPEED_NORMAL;
    textSizePercent = 100;
	oneFingerZoomDirection = ONE_FINGER_ZOOM_PLATFORM;
	thumbSide = THUMB_RIGHT;
	tempUnit = 1;
	tempUnitFuture = 1;
	version = 0;
	
	scrollWheelEnabled=true;
	hiveMindEnabled=true;
	hiveMindSupervision=true;
	highResolutionArtworkChoice=AdaptiveChoice::Auto;
	resolveAdaptiveDefaults();
	autosaveGames=true;
	alwaysSendCrashReports=false;
	resetDefaultUnitsAssigned();
	resetDefaultFlagRadius();
	
	cloudPatchSize=16;//the bigger the faster the uglier
	cloudMaxAlpha=120;//the higher the nicer the clouds the harder the units are visible
	cloudMaxSpeed=3;
	cloudWindStability=3550;//how much will the wind change
	cloudStability=1300;//how much will the clouds change shape
	cloudSize=300;//the bigger the better they look with big Patches. The smaller the better they look with smaller patches
	cloudHeight=150;//(cloud - ground) / (eyes - ground) * 100 (to get an int value)
}




#define READ_PARSED_STRING(var) \
{ \
	if (parsed.find(#var) != parsed.end()) \
		var = parsed[#var]; \
}

#define READ_PARSED_INT(var) \
{ \
	if (parsed.find(#var) != parsed.end()) \
		var = atoi(parsed[#var].c_str()); \
}


unsigned startupScreenFlags(unsigned savedFlags)
{
#if defined(__EMSCRIPTEN__)
	return savedFlags;
#elif defined(GLOB2_MOBILE)
	return savedFlags | GraphicContext::PREFERDEVICE;
#else
	return savedFlags | GraphicContext::USEGPU | GraphicContext::PREFERDEVICE;
#endif
}

void Settings::setGraphicsDetail(bool full)
{
	clouds = full;
	cloudShadows = full;
	buildingParticles = full;
	fullMagicEffects = full;
	translucentPanels = full;
	translucentPathLines = full;
	smoothProgressIndicators = full;
	decorativeAnimations = full;
	optionFlags &= ~LEGACY_LOW_DETAIL;
}

const char *Settings::adaptiveChoiceName(AdaptiveChoice choice)
{
	return choice == AdaptiveChoice::Off ? "off" : choice == AdaptiveChoice::On ? "on" : "auto";
}

std::optional<Settings::AdaptiveChoice> Settings::parseAdaptiveChoice(const std::string &text)
{
	if (text == "auto") return AdaptiveChoice::Auto;
	if (text == "off") return AdaptiveChoice::Off;
	if (text == "on") return AdaptiveChoice::On;
	return std::nullopt;
}

bool Settings::isGraphicsDetailEffect(bool Settings::*field)
{
	return field == &Settings::clouds || field == &Settings::cloudShadows ||
		field == &Settings::buildingParticles || field == &Settings::fullMagicEffects ||
		field == &Settings::translucentPanels || field == &Settings::translucentPathLines ||
		field == &Settings::smoothProgressIndicators || field == &Settings::decorativeAnimations;
}

void Settings::chooseEffect(bool Settings::*field, bool on)
{
	this->*field = on;
	if (isGraphicsDetailEffect(field))
		graphicsDetailAdaptive = false;
}

void Settings::resolveAdaptiveDefaults()
{
	if (graphicsDetailAdaptive)
		setGraphicsDetail(DeviceProfile::current().tier != DeviceTier::Low);
	if (highResolutionArtworkChoice == AdaptiveChoice::Auto)
		highResolutionArtwork = DeviceProfile::current().highResolutionArtwork().on && !highResolutionArtworkSteppedDown;
	else
		highResolutionArtwork = highResolutionArtworkChoice == AdaptiveChoice::On;
}

void Settings::setHighResolutionArtworkChoice(AdaptiveChoice choice)
{
	highResolutionArtworkChoice = choice;
	resolveAdaptiveDefaults();
}

std::string Settings::getUsername() { return username; }
void Settings::setUsername(std::string s)
{
	// A byte slice can leave invalid UTF-8 or half a Bengali conjunct. Keep
	// the previous name when a caller exceeds the stored-name byte limit.
	if (s.size() <= BasePlayer::MAX_NAME_LENGTH)
		username = std::move(s);
}

void Settings::setTextSizePercent(int percent)
{
	textSizePercent = std::clamp(percent, 100, 150);
	GAGCore::userTextScale = textSizePercent / 100.0;
}

void Settings::load(std::string filename)
{
    gpuCompute.reset();
    gradientBackend.reset();gradientAlgorithm=gradient_kernel::Algorithm::Frozen8;
    thumbSideChosen = false;
    audioPreferenceChosen = false;
    introductionOffered = false;
    ageBand = "unknown";
    ageBandSource.clear();
    rendererBackend = GAGCore::RendererBackend::Auto;
    targetRenderFps = 60;
	setGraphicsDetail(true);
#ifdef __EMSCRIPTEN__
	graphicsDetailAdaptive = true;
#else
	graphicsDetailAdaptive = false;
#endif
    interfacePresentation="automatic";
    menuTheme="light";
    gameTheme="dark";
    highResolutionArtworkChoice=AdaptiveChoice::Auto;
	std::map<std::string, std::string> parsed;

	InputStream *stream = new BinaryInputStream(Toolkit::getFileManager()->openInputStreamBackend(filename));
	if (stream->isEndOfStream())
	{
		std::cerr << "Settings::load(\"" << filename << "\") : error, can't open file." << std::endl;
	}
	else
	{
		// Existing installations are not new players. An explicit saved choice overrides this.
        introductionOffered = true;
		// load and parse file
		char *dest, *varname, *token;
		char buffer[256];
		while ((dest = Utilities::gets(buffer, 256, stream))!=NULL)
		{
			token = strtok(dest,"\t\n\r=;");
			if ((!token) || (strcmp(token,"//")==0))
				continue;
			varname = token;
			token = strtok(NULL,"\t\n\r=");
			if (token)
				parsed[varname] = token;
			else if (strcmp(varname, "musicSet") == 0)
				parsed[varname] = "";
		}

		// read values
		READ_PARSED_STRING(username);
        if (const auto value=parsed.find("introductionOffered"); value!=parsed.end())
            introductionOffered=value->second=="1";
		if (const auto value = parsed.find("ageBand"); value != parsed.end() && AgeGate::parseBand(value->second))
		{
			ageBand = value->second;
			if (const auto source = parsed.find("ageBandSource");
				source != parsed.end() && AgeGate::parseSource(source->second))
				ageBandSource = source->second;
			if (ageBand == "unknown")
				ageBandSource.clear();
		}
		// "password" (the YOG lobby's remembered password) is no longer read, and
		// the next save drops it from the file.
		READ_PARSED_INT(screenWidth);
		READ_PARSED_INT(screenHeight);
		READ_PARSED_INT(screenFlags);
		if (const auto value = parsed.find("gpuCompute"); value != parsed.end())
		{
			if (value->second == "0") gpuCompute = false;
			else if (value->second == "1") gpuCompute = true;
		}
        if(const auto value=parsed.find("gradientBackend");value!=parsed.end())gradientBackend=gradient_kernel::parseBackend(value->second);
        if(const auto value=parsed.find("gradientAlgorithm");value!=parsed.end())gradientAlgorithm=gradient_kernel::parseAlgorithm(value->second).value_or(gradient_kernel::Algorithm::Frozen8);
        if (const auto backend = parsed.find("rendererBackend"); backend != parsed.end())
            rendererBackend = GAGCore::parseRendererBackend(backend->second).value_or(GAGCore::RendererBackend::Auto);
        else if (parsed.count("screenFlags"))
            rendererBackend = (screenFlags & GraphicContext::PORTABLEGPU) ? GAGCore::RendererBackend::PortableSDL :
#if defined(__EMSCRIPTEN__)
                // The browser's old GPU flag meant "draw with WebGL", which Auto
                // now provides with programmable GL. Pinning legacy GL kept such
                // profiles on Emscripten's fixed-function emulation for good.
                (screenFlags & GraphicContext::USEGPU) ? GAGCore::RendererBackend::Auto :
                GAGCore::RendererBackend::Software;
#elif defined(GLOB2_MOBILE)
                (screenFlags & GraphicContext::USEGPU) ? GAGCore::RendererBackend::LegacyGL :
                GAGCore::RendererBackend::Software;
#else
                // The old desktop toggle offered only Software or OpenGL, and its
                // default set no GPU flag. Either answer meant "the best this
                // machine draws with", which Auto now provides; keep both on Auto.
                GAGCore::RendererBackend::Auto;
#endif
		READ_PARSED_INT(uiScale);
		READ_PARSED_INT(tooltipDelayMs);
		if (tooltipDelayMs != 0 && tooltipDelayMs != 2500) tooltipDelayMs = 1200;
        if (const auto value = parsed.find("targetRenderFps"); value != parsed.end())
        {
            int fps = -1;
            const auto &text = value->second;
            const auto result = std::from_chars(text.data(), text.data() + text.size(), fps);
            if (result.ec == std::errc{} && result.ptr == text.data() + text.size() &&
                std::find(std::begin(RENDER_FPS_PRESETS), std::end(RENDER_FPS_PRESETS), fps) != std::end(RENDER_FPS_PRESETS))
                targetRenderFps = fps;
        }
        READ_PARSED_STRING(interfacePresentation);
        if (const auto value=parsed.find("mcpEnabled"); value!=parsed.end()) mcpEnabled=value->second=="1";
        if (const auto value=parsed.find("mcpPort"); value!=parsed.end()) {
            int port=27202;
            const auto &text=value->second;
            const auto result=std::from_chars(text.data(),text.data()+text.size(),port);
            mcpPort=result.ec==std::errc{} && result.ptr==text.data()+text.size() && port>=1 && port<=65535 ? port : 27202;
        }
        READ_PARSED_STRING(menuTheme);
        READ_PARSED_STRING(gameTheme);
        interfacePresentation=presentationPreferenceName(parsePresentationPreference(interfacePresentation));
		READ_PARSED_INT(optionFlags);
		// Old profiles seed each missing effect; explicit choices win.
		if (parsed.count("optionFlags"))
			setGraphicsDetail(!(optionFlags & LEGACY_LOW_DETAIL));
		READ_PARSED_INT(showColonySkins);
		READ_PARSED_INT(clouds);
		READ_PARSED_INT(cloudShadows);
		READ_PARSED_INT(buildingParticles);
		READ_PARSED_INT(fullMagicEffects);
		READ_PARSED_INT(translucentPanels);
		READ_PARSED_INT(translucentPathLines);
		READ_PARSED_INT(smoothProgressIndicators);
		READ_PARSED_INT(decorativeAnimations);
		// Absent in older profiles: the platform default stands.
		READ_PARSED_INT(graphicsDetailAdaptive);
		READ_PARSED_INT(unitInterpolation);
		READ_PARSED_INT(adaptiveZoomDetail);
		READ_PARSED_INT(smoothFog);

		READ_PARSED_INT(automaticTorus);
		READ_PARSED_STRING(language);
		READ_PARSED_INT(musicVolume);
		READ_PARSED_STRING(musicSet);
		READ_PARSED_INT(voiceVolume);
		READ_PARSED_INT(mute);
		if (const auto chosen = parsed.find("audioPreferenceChosen"); chosen != parsed.end())
			audioPreferenceChosen = chosen->second == "1";
		READ_PARSED_INT(rememberUnit);
		READ_PARSED_INT(scrollWheelEnabled);
		READ_PARSED_INT(edgeScrollFullscreen);
		READ_PARSED_INT(edgeScrollWindowed);
		READ_PARSED_INT(hiveMindEnabled);
		READ_PARSED_INT(hiveMindSupervision);
		// Profiles before Auto wrote highResolutionArtwork=1 unconditionally (the
		// old default), indistinguishable from a choice, so 1 migrates to Auto.
		// 0 departs from that default and stays an explicit Off.
		if (const auto choice = parsed.find("highResolutionArtworkChoice"); choice != parsed.end() &&
			parseAdaptiveChoice(choice->second))
			highResolutionArtworkChoice = *parseAdaptiveChoice(choice->second);
		else if (const auto legacy = parsed.find("highResolutionArtwork"); legacy != parsed.end())
			highResolutionArtworkChoice = std::atoi(legacy->second.c_str()) ? AdaptiveChoice::Auto : AdaptiveChoice::Off;
		READ_PARSED_INT(autosaveGames);
		READ_PARSED_INT(alwaysSendCrashReports);
		// The file decides the set: absent or empty means nothing enabled, the
		// default, rather than whatever this object held before.
		experiments.clear();
		if (parsed.find("experiments") != parsed.end())
			experiments = ExperimentSet::fromText(parsed["experiments"]);
		READ_PARSED_INT(gameSpeed);
        READ_PARSED_INT(textSizePercent);
        READ_PARSED_STRING(statsMetric);
        READ_PARSED_INT(statsWindow);
        setTextSizePercent(textSizePercent);
        READ_PARSED_INT(touchScrollMomentum);
        READ_PARSED_INT(touchScrollBounce);
        READ_PARSED_INT(mapScrollMomentum);
        touchScrollMomentum=std::clamp(touchScrollMomentum,0,100);
        touchScrollBounce=std::clamp(touchScrollBounce,0,100);
        mapScrollMomentum=std::clamp(mapScrollMomentum,0,100);
		READ_PARSED_INT(oneFingerZoomDirection);
		oneFingerZoomDirection = std::clamp(oneFingerZoomDirection,
			int(ONE_FINGER_ZOOM_PLATFORM), int(ONE_FINGER_ZOOM_DOWN_IN));
		// An existing side preference remains an explicit choice on migration.
		if (const auto chosen = parsed.find("thumbSideChosen"); chosen != parsed.end())
			thumbSideChosen = chosen->second == "1";
		else if (const auto side = parsed.find("thumbSide"); side != parsed.end())
			thumbSideChosen = side->second == "0" || side->second == "1";
		READ_PARSED_INT(thumbSide);
		thumbSide = std::clamp(thumbSide, int(THUMB_RIGHT), int(THUMB_LEFT));
		gameSpeed=std::max(static_cast<int>(GAME_SPEED_MINIMUM),
			std::min(static_cast<int>(GAME_SPEED_MAXIMUM), gameSpeed));
		GAGGUI::Screen::scrollWheelEnabled = scrollWheelEnabled;

        buildingAssignments.clear(); buildingRadii.clear();
        const auto readPreference = [](const std::string& text, int& value) {
            const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
            return result.ec==std::errc{} && result.ptr==text.data()+text.size() && value>=0 && value<=1024;
        };
        const int savedVersion=parsed.count("version") ? std::atoi(parsed["version"].c_str()) : 0;
        // Stock JSON now omits production costs to inherit the unit catalog.
        // This exact known identity shares the frozen stock's preference slots;
        // arbitrary installed/custom catalog identities are never migration targets.
        constexpr std::string_view inheritedStock = "2a338464ec4d8e3baf3aef32e48ca85df536c7161538f47439b3eb3611099481";
        if(savedVersion>=2)
        {
            for(const auto& [key,text]:parsed)
            {
                int value=0;
                if(!readPreference(text,value)) continue;
                if(key.starts_with("buildingAssignment.")) buildingAssignments[key.substr(19)]=value;
                else if(key.starts_with("buildingRadius.")) buildingRadii[key.substr(15)]=value;
            }
            // Format-137 stock preferences used the pre-material canonical JSON
            // fingerprint. Its recipes and stable variants are unchanged; retain
            // those preferences across the vocabulary-only identity migration.
            // Never transfer arbitrary custom-catalog keys or overwrite new ones.
            constexpr std::string_view priorStock = "6f09045e24e9f39f70d96366f8d315a17936880ff1cb9015d4ca52ddf0162e54";
            // Before SIM 152 raised stone wall health and cost, the frozen and
            // inherited stock identities were these. The wall change kept every
            // variant key, so their preferences carry to the current identities.
            constexpr std::string_view priorFrozenStock = "b7c9b811ca4f519c5d1040219ec6c32cf888b1f0fbbeb63022c573bcc20c6803";
            constexpr std::string_view priorInheritedStock = "2c785bf450d48ee267480a599a0fcad53b3ca26f89758793f68ef90657734f71";
            // From SIM 152 until SIM 159 set walls to 500 HP for 4 stone, the
            // identities were these; that change also kept every variant key.
            constexpr std::string_view sim152FrozenStock = "6b9c36f61e8a9978f44384541827f2cfd86bb4b8b186b3a11fa515bb93ff5fd7";
            constexpr std::string_view sim152InheritedStock = "a4ef27ada2fb3359504894901b56b9d7eefd7a053de4efdbe0c5b92fcec4928e";
            BuildingsTypes stock; stock.initLegacy();
            const auto currentStock = stock.fingerprint();
            // Each step copies one identity's preferences to the next; explicit
            // preferences already written for a newer identity take precedence.
            const std::pair<std::string_view, std::string_view> steps[] = {
                {priorStock, priorFrozenStock},
                {priorFrozenStock, priorInheritedStock},
                {priorFrozenStock, sim152FrozenStock},
                {priorInheritedStock, sim152InheritedStock},
                {sim152FrozenStock, sim152InheritedStock},
                {sim152FrozenStock, currentStock},
                {sim152InheritedStock, inheritedStock},
                {currentStock, inheritedStock},
            };
            for (std::size_t i=0; i<stock.size(); ++i)
            {
                const auto& type = *stock.get(i);
                for (const auto& [from, to] : steps)
                {
                    const auto oldKey = std::string(from) + "/" + type.key;
                    const auto newKey = std::string(to) + "/" + type.key;
                    if (const auto old = buildingAssignments.find(oldKey); old != buildingAssignments.end())
                        buildingAssignments.try_emplace(newKey, std::clamp(old->second, 0, type.semantics.assignmentLimit));
                    if (const auto old = buildingRadii.find(oldKey); old != buildingRadii.end())
                        buildingRadii.try_emplace(newKey, std::clamp(old->second, 0, type.maxUnitStayRange));
                }
            }
        }
        else if(savedVersion>=1)
        {
            // Only the frozen historical catalog can interpret the old family
            // numbers and six construction/completion slots.
            BuildingsTypes legacy; legacy.initLegacy();
            const auto catalog=legacy.fingerprint();
            for(std::size_t i=0;i<legacy.size();++i)
            {
                const auto& type=*legacy.get(i);
                const int slot=type.level*2+(type.isBuildingSite?0:1);
                const std::string key="defaultUnitsAssigned["+std::to_string(type.shortTypeNum)+"]["+std::to_string(slot)+"]";
                int value=0;
                if(parsed.count(key) && readPreference(parsed[key],value))
                {
                    setBuildingAssignment(catalog,type,value);
                    setBuildingAssignment(std::string(inheritedStock),type,value);
                }
                if(type.shortTypeNum>=IntBuildingType::EXPLORATION_FLAG && type.shortTypeNum<=IntBuildingType::CLEARING_FLAG)
                {
                    const auto radiusKey="defaultFlagRadius["+std::to_string(type.shortTypeNum-IntBuildingType::EXPLORATION_FLAG)+"]";
                    if(parsed.count(radiusKey) && readPreference(parsed[radiusKey],value))
                    {
                        setBuildingRadius(catalog,type,value);
                        setBuildingRadius(std::string(inheritedStock),type,value);
                    }
                }
            }
        }

		READ_PARSED_INT(cloudPatchSize);
		READ_PARSED_INT(cloudMaxAlpha);
		READ_PARSED_INT(cloudMaxSpeed);
		READ_PARSED_INT(cloudWindStability);
		READ_PARSED_INT(cloudStability);
		READ_PARSED_INT(cloudSize);
		READ_PARSED_INT(cloudHeight);
		
		READ_PARSED_INT(version);
	}
	delete stream;
	resolveAdaptiveDefaults();
    presentationPreference=parsePresentationPreference(interfacePresentation);
	
	if(version < 1)
	{
		resetDefaultUnitsAssigned();
	}
}

/**
 * saves all configuration settings to the specified file
 *
 * @param filename where the config settings will be saved
 */
bool Settings::save(std::string filename)
{
	return Toolkit::getFileManager()->writeAtomically(filename, [this](OutputStream& output) {
		OutputStream* stream = &output;
		Utilities::streamprintf(stream, "username=%s\n", username.c_str());
		Utilities::streamprintf(stream, "screenWidth=%d\n", screenWidth);
		Utilities::streamprintf(stream, "screenHeight=%d\n", screenHeight);
		Utilities::streamprintf(stream, "screenFlags=%d\n", screenFlags);
        Utilities::streamprintf(stream, "rendererBackend=%s\n", std::string(GAGCore::rendererBackendName(rendererBackend)).c_str());
		Utilities::streamprintf(stream, "uiScale=%d\n", uiScale);
		Utilities::streamprintf(stream, "tooltipDelayMs=%d\n", tooltipDelayMs);
        Utilities::streamprintf(stream, "interfacePresentation=%s\n", interfacePresentation.c_str());
        Utilities::streamprintf(stream, "mcpEnabled=%d\nmcpPort=%d\n", int(mcpEnabled), mcpPort);
        Utilities::streamprintf(stream, "menuTheme=%s\n", menuTheme.c_str());
        Utilities::streamprintf(stream, "gameTheme=%s\n", gameTheme.c_str());
		Utilities::streamprintf(stream, "optionFlags=%d\n", optionFlags & ~LEGACY_LOW_DETAIL);
		Utilities::streamprintf(stream, "automaticTorus=%d\n", automaticTorus);
		Utilities::streamprintf(stream, "language=%s\n", language.c_str());
		Utilities::streamprintf(stream, "musicVolume=%d\n", musicVolume);
		Utilities::streamprintf(stream, "musicSet=%s\n", musicSet.c_str());
		Utilities::streamprintf(stream, "voiceVolume=%d\n", voiceVolume);
		Utilities::streamprintf(stream, "mute=%d\n", mute);
		Utilities::streamprintf(stream, "introductionOffered=%d\n", introductionOffered);
		Utilities::streamprintf(stream, "audioPreferenceChosen=%d\n", audioPreferenceChosen);
		Utilities::streamprintf(stream, "ageBand=%s\n", ageBand.c_str());
		if (!ageBandSource.empty())
			Utilities::streamprintf(stream, "ageBandSource=%s\n", ageBandSource.c_str());
		Utilities::streamprintf(stream, "rememberUnit=%d\n", rememberUnit);
		Utilities::streamprintf(stream, "scrollWheelEnabled=%d\n", scrollWheelEnabled);
		Utilities::streamprintf(stream, "edgeScrollFullscreen=%d\n", edgeScrollFullscreen);
		Utilities::streamprintf(stream, "edgeScrollWindowed=%d\n", edgeScrollWindowed);
		Utilities::streamprintf(stream, "hiveMindEnabled=%d\n", hiveMindEnabled);
		Utilities::streamprintf(stream, "hiveMindSupervision=%d\n", hiveMindSupervision);
		Utilities::streamprintf(stream, "highResolutionArtworkChoice=%s\n", adaptiveChoiceName(highResolutionArtworkChoice));
		// Older builds read only this key: Auto keeps their former default (on),
		// so a round trip through one migrates back to Auto.
		Utilities::streamprintf(stream, "highResolutionArtwork=%d\n", highResolutionArtworkChoice != AdaptiveChoice::Off);
		Utilities::streamprintf(stream, "showColonySkins=%d\n", showColonySkins);
		Utilities::streamprintf(stream, "clouds=%d\n", clouds);
		Utilities::streamprintf(stream, "cloudShadows=%d\n", cloudShadows);
		Utilities::streamprintf(stream, "buildingParticles=%d\n", buildingParticles);
		Utilities::streamprintf(stream, "fullMagicEffects=%d\n", fullMagicEffects);
		Utilities::streamprintf(stream, "translucentPanels=%d\n", translucentPanels);
		Utilities::streamprintf(stream, "translucentPathLines=%d\n", translucentPathLines);
		Utilities::streamprintf(stream, "smoothProgressIndicators=%d\n", smoothProgressIndicators);
		Utilities::streamprintf(stream, "decorativeAnimations=%d\n", decorativeAnimations);
		Utilities::streamprintf(stream, "graphicsDetailAdaptive=%d\n", graphicsDetailAdaptive);
		Utilities::streamprintf(stream, "unitInterpolation=%d\n", unitInterpolation);
        Utilities::streamprintf(stream, "targetRenderFps=%d\n", targetRenderFps);
		Utilities::streamprintf(stream, "adaptiveZoomDetail=%d\n", adaptiveZoomDetail);
		Utilities::streamprintf(stream, "smoothFog=%d\n", smoothFog);
		Utilities::streamprintf(stream, "autosaveGames=%d\n", autosaveGames);
		Utilities::streamprintf(stream, "alwaysSendCrashReports=%d\n", alwaysSendCrashReports);
		if (gpuCompute.has_value())
			Utilities::streamprintf(stream, "gpuCompute=%d\n", *gpuCompute);
        if(gradientBackend)Utilities::streamprintf(stream,"gradientBackend=%s\n",gradient_kernel::backendName(*gradientBackend));
        Utilities::streamprintf(stream,"gradientAlgorithm=%s\n",gradient_kernel::algorithmName(gradientAlgorithm));
		Utilities::streamprintf(stream, "experiments=%s\n", experiments.toText().c_str());
		Utilities::streamprintf(stream, "gameSpeed=%d\n", gameSpeed);
        Utilities::streamprintf(stream,"textSizePercent=%d\n",textSizePercent);
        Utilities::streamprintf(stream,"statsMetric=%s\n",statsMetric.c_str());
        Utilities::streamprintf(stream,"statsWindow=%d\n",statsWindow);
        Utilities::streamprintf(stream,"touchScrollMomentum=%d\n",touchScrollMomentum);
        Utilities::streamprintf(stream,"touchScrollBounce=%d\n",touchScrollBounce);
        Utilities::streamprintf(stream,"mapScrollMomentum=%d\n",mapScrollMomentum);
		Utilities::streamprintf(stream, "oneFingerZoomDirection=%d\n", oneFingerZoomDirection);
		Utilities::streamprintf(stream, "thumbSide=%d\n", thumbSide);
		Utilities::streamprintf(stream, "thumbSideChosen=%d\n", thumbSideChosen);

        for(const auto& [key,value]:buildingAssignments)
            Utilities::streamprintf(stream,"buildingAssignment.%s=%d\n",key.c_str(),value);
        for(const auto& [key,value]:buildingRadii)
            Utilities::streamprintf(stream,"buildingRadius.%s=%d\n",key.c_str(),value);

		Utilities::streamprintf(stream, "cloudPatchSize=%d\n",	cloudPatchSize);
		Utilities::streamprintf(stream, "cloudMaxAlpha=%d\n",	cloudMaxAlpha);
		Utilities::streamprintf(stream, "cloudMaxSpeed=%d\n",	cloudMaxSpeed);
		Utilities::streamprintf(stream, "cloudWindStability=%d\n",	cloudWindStability);
		Utilities::streamprintf(stream, "cloudStability=%d\n",	cloudStability);
		Utilities::streamprintf(stream, "cloudSize=%d\n",	cloudSize);
		Utilities::streamprintf(stream, "cloudHeight=%d\n",	cloudHeight);
		Utilities::streamprintf(stream, "version=%d\n",	SETTINGS_VERSION);
	});
}



bool Settings::dragUpZoomsIn(void) const
{
	if (oneFingerZoomDirection == ONE_FINGER_ZOOM_UP_IN)
		return true;
	if (oneFingerZoomDirection == ONE_FINGER_ZOOM_DOWN_IN)
		return false;
#ifdef __ANDROID__
	return false;
#else
	return true;
#endif
}

int Settings::getGameSpeedStepDuration(void) const
{
	const auto interval = getGameSpeedStepDurationNs();
	return interval == 0 ? 0 : std::max(1, int(interval / 1000000ULL));
}

std::uint64_t Settings::getGameSpeedStepDurationNs() const
{
	// Preserve the relative spacing of the legacy presets, scaling their
	// 40 ms normal tick to 1/30 s. The final preset is deliberately uncapped.
	static const int durations[GAME_SPEED_MAXIMUM-GAME_SPEED_MINIMUM+1] =
		{160, 80, 53, 40, 32, 25, 20, 16, 10, 8, 5, 3, 1, 0};
	const int level=std::max(static_cast<int>(GAME_SPEED_MINIMUM),
		std::min(static_cast<int>(GAME_SPEED_MAXIMUM), gameSpeed));
	return std::uint64_t(durations[level-GAME_SPEED_MINIMUM]) * 1000000000ULL
		/ (40 * GAME_TICKS_PER_SECOND);
}



int Settings::getGameSpeedRenderInterval(void) const
{
	static const int intervals[GAME_SPEED_MAXIMUM-GAME_SPEED_MINIMUM+1] =
		{1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 4, 5, 16, 16};
	const int level=std::max(static_cast<int>(GAME_SPEED_MINIMUM),
		std::min(static_cast<int>(GAME_SPEED_MAXIMUM), gameSpeed));
	return intervals[level-GAME_SPEED_MINIMUM];
}



std::string Settings::getGameSpeedText(void) const
{
	if(gameSpeed>=GAME_SPEED_MAXIMUM)
		return Toolkit::getStringTable()->getString("[maximum game speed]");

	static const char *multipliers[GAME_SPEED_MAXIMUM-GAME_SPEED_MINIMUM] =
		{"0.25x", "0.5x", "0.75x", "1x", "1.25x", "1.6x", "2x", "2.5x", "4x", "5x", "8x", "13x", "40x"};
	const int level=std::max(static_cast<int>(GAME_SPEED_MINIMUM),
		std::min(static_cast<int>(GAME_SPEED_MAXIMUM-1), gameSpeed));
	return multipliers[level-GAME_SPEED_MINIMUM];
}



void Settings::changeGameSpeed(int amount)
{
	gameSpeed=std::max(static_cast<int>(GAME_SPEED_MINIMUM),
		std::min(static_cast<int>(GAME_SPEED_MAXIMUM), gameSpeed+amount));
}

/**
 * resets the default units assigned to all buildings
 */
int Settings::buildingAssignment(const std::string& catalog,const BuildingType& type) const
{
    const auto found=buildingAssignments.find(catalog+"/"+type.key);
    return std::clamp(found==buildingAssignments.end() ? type.presentation.defaultAssigned : found->second,
        0,type.semantics.assignmentLimit);
}
int Settings::buildingRadius(const std::string& catalog,const BuildingType& type) const
{
    const auto found=buildingRadii.find(catalog+"/"+type.key);
    return std::clamp(found==buildingRadii.end() ? type.defaultUnitStayRange : found->second,
        0,type.maxUnitStayRange);
}
void Settings::setBuildingAssignment(const std::string& catalog,const BuildingType& type,int value)
{
    buildingAssignments[catalog+"/"+type.key]=std::clamp(value,0,type.semantics.assignmentLimit);
}
void Settings::setBuildingRadius(const std::string& catalog,const BuildingType& type,int value)
{
    buildingRadii[catalog+"/"+type.key]=std::clamp(value,0,type.maxUnitStayRange);
}
void Settings::resetDefaultUnitsAssigned() { buildingAssignments.clear(); }
void Settings::resetDefaultFlagRadius() { buildingRadii.clear(); }
