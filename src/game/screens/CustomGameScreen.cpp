#include "ui/Help.h"
#include <BuildFeatures.h>
#include "ui/DiagnosticText.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/LibraryText.h"
#include "CustomGameScreen.h"
#include "app/ClientFeatures.h"
#include "OnlineServices.h"
#include "BuildingLibrary.h"
#include "OnlineStorage.h"
#include "PlatformClient.h"
#include "InstanceConfig.h"
#include "Sha256.h"
#include <ui/PositionedControls.h>
#include "ChooseMapScreen.h"
#include "AINames.h"
#include "AIRegistry.h"
#include "CustomGamePreferences.h"
#include "AdaptiveMapSize.h"
#include "Engine.h"
#include "Game.h"
#include "GenerationContext.h"
#include "GenerationService.h"
#include "GeneratorRegistry.h"
#include "GeneratorText.h"
#include "GlobalContainer.h"
#include "LandscapeGallery.h"
#include "LandscapePickerScreen.h"
#include "LandscapePreviewer.h"
#include "LobbyMapCatalog.h"
#include "LobbyMapPreview.h"
#include "Player.h"
#include "RulesetCatalog.h"
#include "StartQualityScreen.h"
#include "Unit.h"
#include <BinaryStream.h>
#include <FileManager.h>
#include <FormatableString.h>
#include <StringTable.h>
#include <Toolkit.h>
#include <ApplicationHost.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include "Team.h"

namespace fe = Glob2UI;
using fe::Element;
using fe::Presentation;

namespace
{
std::string tr(const std::string &s)
{
	const std::string text = Toolkit::getStringTable()->getString("[" + s + "]");
	if (s == "Shared control needs a free controller slot (maximum %0).")
		return FormattableString(text).arg(Team::MAX_COUNT);
	return text;
}
std::vector<std::string> localized(std::vector<std::string> v)
{
	for (auto &s : v)
		s = tr(s);
	return v;
}
// Rows of short side-by-side labels (tabs, segments) keep icons only where the
// labels still fit on one line beside them: not on the smallest phones or with large text.
bool rowIcons(const Presentation &p)
{
	return p.safe.w >= p.textPt(400);
}
fe::IconRef rowIcon(const Presentation &p, fe::UIIcon icon)
{
	return rowIcons(p) ? fe::uiIcon(icon) : fe::IconRef{};
}
} // namespace

// AI profile / choice screen ---------------------------------------------------------

CustomGameChoiceScreen::CustomGameChoiceScreen(const std::string &title, const std::vector<std::string> &choices,
											   int selected, bool profiles, const std::vector<bool> &enabled)
	: title(title), choices(choices), selected(selected), profiles(profiles), enabled(enabled)
{
}

Element CustomGameChoiceScreen::build(const Presentation &p)
{
	std::vector<std::string> names, descriptions;
	for (const auto &full : choices)
	{
		const auto split = full.find(" - ");
		names.push_back(split == std::string::npos ? full : full.substr(0, split));
		descriptions.push_back(split == std::string::npos ? std::string() : full.substr(split + 3));
	}
	const int current = std::clamp(selected, 0, std::max(0, int(choices.size()) - 1));
	std::vector<Element> detail{fe::heading(choices.empty() ? std::string() : choices[std::size_t(current)])};
	std::string content = profiles && !choices.empty() ? AINames::getAIProfile(AINames::selectionOrder()[std::size_t(current)]) : "";
	auto first = content.find("\n\n");
	if (first != std::string::npos)
		content = content.substr(first + 2);
	std::size_t pos = 0;
	while (pos < content.size())
	{
		const std::size_t end = content.find("\n\n", pos);
		auto part = content.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
		const auto colon = part.find(':');
		if (colon != std::string::npos)
		{
			detail.push_back(fe::paragraph(part.substr(0, colon), {fe::FontRole::Body}));
			part = part.substr(colon + 1);
		}
		detail.push_back(fe::paragraph(part, {fe::FontRole::Body, true}));
		if (end == std::string::npos)
			break;
		pos = end + 2;
	}
	auto details = fe::scroll("profile/details", fe::column(std::move(detail), {p.pt(8)}));
	fe::ListOptions listOptions;
	listOptions.enabled = enabled;
	listOptions.visibleRows = 12;
	listOptions.activate = [this](int) { use(); };
	auto list = fe::listView("profile/list", names, current, [this](int i) { choose(i); }, listOptions);
	Element body = fe::adaptive(
		[list, details, names, current, this](const fe::LayoutContext &ctx, fe::Size available)
		{
			if (available.w < ctx.presentation.pt(640))
				return fe::column({fe::choice("profile/select", names, current, [this](int i) { choose(i); }), fe::expanded(details)});
			return fe::row({fe::width(ctx.presentation.pt(260), list), fe::expanded(details)}, {-1, fe::CrossAlign::Stretch});
		});
	const std::string useLabel = tr("Use") + (choices.empty() ? std::string() : " " + names[std::size_t(current)]);
	return fe::page(title, body,
					fe::actions({{"profile/back", tr("Back"), [this] { endExecute(-2); }, false, SDLK_ESCAPE, true, fe::uiIcon(fe::UIIcon::Back)},
								 {"profile/use", useLabel, [this] { use(); }, true, SDLK_RETURN, !choices.empty(), fe::uiIcon(fe::UIIcon::Check)}},
								p),
					p, 1000);
}

// Lobby ------------------------------------------------------------------------------

namespace
{
// A compile_profile=core build leaves some AIs out; its lobby replaces a saved choice
// of one with Nicowar rather than offer a colony it cannot start.
void useAvailableAIs(CustomGameSetup &setup)
{
	for (auto &colony : setup.colonies)
		if (!AIRegistry::available(colony.ai))
		{
			colony.ai = AI::NICOWAR;
			colony.aiLibraryId.clear();
		}
}
}

CustomGameScreen::CustomGameScreen(GAGGUI::ScreenStack &screens) : screens(screens)
{
	GAGCore::ApplicationHost::customGameReady(false);
	username = globalContainer->settings.getUsername();
	// Windows uses a shared working-directory map folder. Unix can also lack
	// a per-user root when HOME is unavailable; do not hide those shipped maps.
	auto files = Toolkit::getFileManager();
	const auto firstRoot = files->getDirCount() ? files->getDir(0) : std::string();
	separateMapLibraries = !firstRoot.empty() && firstRoot != "." && firstRoot != "./Contents/Resources";
	preview = std::make_unique<LobbyMapPreview>();
	CustomGamePreferences preferences;
	if (preferences.load(*files))
	{
		setup = preferences.setup;
        if(!preferences.missingGeneratorId.empty())message=Glob2UI::bulgarianErrorLocale() ? Glob2UI::literalSurfaceFormat(Glob2UI::nativeSurfaceText("[missing map generator %0]", "Missing map generator: %0. A native landscape was selected."), {preferences.missingGeneratorId}) : "Missing map generator: "+preferences.missingGeneratorId+". A native landscape was selected.";
		userMaps = preferences.userMaps && separateMapLibraries;
		// An edition without the premade map library (and the editor that makes
		// maps of one's own) plays random maps only.
		if constexpr (!BuildFeatures::PremadeMaps && !BuildFeatures::Editor)
			setup.random = true;
		std::copy(std::begin(preferences.expanded), std::end(preferences.expanded), expanded);
		listMaps();
		if (setup.random)
			invalidatePreview();
		else
			loadMap(setup.premadeMap);
		// The visible library may differ from the selected map (e.g. an empty library).
		std::copy(std::begin(preferences.librarySelection), std::end(preferences.librarySelection), librarySelection);
	}
	else
	{
		// No saved lobby: a random map at four colonies (random maps are the default),
		// or the device's own default (two on the serial runtime), at the device's
		// default size. A saved lobby keeps the size and colonies it was played at.
		listMaps();
		setup.random = true;
		GenerationRequest colonies = setup.generator;
		colonies.nbTeams = 4;
		applyDeviceColonies(colonies);
		setup.setCapacity(colonies.nbTeams);
		applyDeviceMapSize(setup.generator, setup.capacity);
		validMap = false;
		source.clear();
		invalidatePreview();
	}
	useAvailableAIs(setup);
}

void CustomGameScreen::selectTab(int tab)
{
	currentTab = std::clamp(tab, 0, 2);
	customizing = false;
	preview->cancelDrag();
	host().closePopup();
	invalidate();
}

void CustomGameScreen::onEvent(const SDL_Event &event)
{
	if (gallery && galleryShown)
		gallery->onEvent(event);
}

bool CustomGameScreen::interceptEvent(const SDL_Event &event)
{
	// The Customize page is one task: no tab shortcuts until it is done or cancelled.
	if (customizing)
		return false;
	if (gallery && galleryShown && gallery->interceptEvent(event))
		return true;
	if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_CTRL) && event.key.key >= SDLK_1 &&
		event.key.key <= SDLK_3)
	{
		selectTab(event.key.key - SDLK_1);
		return true;
	}
	return false;
}

void CustomGameScreen::useForRoom(const CustomGameSetup &draft, int tab)
{
	forRoom = true;
	setup = draft;
	const auto nativeCatalog = CustomGameSetup::landscapeCatalog(true);
	if (!nativeCatalog->find(setup.generator.method))
		setup.generator.setMethodDefaults(nativeCatalog->defaultMethod(false), nativeCatalog);
	else
		setup.generator.catalog = nativeCatalog;
	for (auto &colony : setup.colonies)
		if (colony.ai == AI::JAVASCRIPT)
		{
			colony.ai = AI::NUMBI;
			colony.aiLibraryId.clear();
		}
	useAvailableAIs(setup);
	// The editor opens on the room's generated map. A premade or own map chosen here
	// is uploaded by the room (PlatformRoom::usePremadeMap); a random one is generated
	// by the platform for everyone.
	setup.random = true;
	invalidatePreview();
	selectTab(tab);
}

void CustomGameScreen::launch()
{
	if (!setup.validation().empty())
		return;
	if (forRoom)
	{
		if (!setup.random && !validMap)
			return;
		endExecute(OK);
		return;
	}
	// A click during generation waits for the current preview before launching it.
	if (setup.random && candidates)
		finishPreview();
	if (setup.random && (!validMap || previewRevision != setup.mapRevision))
		if (!generateMap())
		{
			invalidate();
			return;
		}
	if (validMap)
	{
		try
		{
			freezeAIs();
		}
		catch (const std::exception &e)
		{
			message = Glob2UI::exceptionText(e);
			invalidate();
			return;
		}
		savePreferences();
		endExecute(OK);
	}
}

namespace
{
std::string colorName(Color c)
{
	struct Named
	{
		const char *name;
		int r, g, b;
	};
	static const Named colors[] = {
		{"Red", 255, 0, 0},      {"Yellow", 255, 255, 0}, {"Lime", 128, 255, 0},
		{"Teal", 0, 255, 128},   {"Azure", 0, 128, 255},  {"Green", 0, 255, 0},
		{"Cyan", 0, 255, 255},   {"Blue", 0, 0, 255},     {"Magenta", 255, 0, 255},
		{"Orange", 255, 128, 0}, {"Purple", 128, 0, 255}, {"White", 255, 255, 255},
		{"Gray", 128, 128, 128}, {"Brown", 128, 64, 0},   {"Pink", 255, 128, 192}};
	int best = 1000000;
	std::string name;
	for (const auto &n : colors)
	{
		int d = (int(c.r) - n.r) * (int(c.r) - n.r) + (int(c.g) - n.g) * (int(c.g) - n.g) +
				(int(c.b) - n.b) * (int(c.b) - n.b);
		if (d < best)
		{
			best = d;
			name = n.name;
		}
	}
	return tr(name);
}
} // namespace

GameHeader &CustomGameScreen::getGameHeader()
{
	setup.writeHeader(gameHeader, username);
	for (int i = 0; i < gameHeader.getNumberOfPlayers(); ++i)
	{
		gameHeader.setAIConfig(i, "");
		auto &player = gameHeader.getBasePlayer(i);
		if (player.type != BasePlayer::P_LOCAL &&
			BasePlayer::implementationIdFromPlayerType(player.type) == AI::JAVASCRIPT)
		{
			const auto &id = setup.colonies[player.teamNumber].aiLibraryId;
			auto source = frozenAIs.find(id);
			if (source == frozenAIs.end())
				throw std::runtime_error("Custom AI source was not frozen before launch");
			gameHeader.setAIConfig(i, source->second);
		}
	}
	gameHeader.getExperiments().clear();
	Engine::applyLocalExperiments(gameHeader, mapHeader);
	for (int i = 0; i < gameHeader.getNumberOfPlayers(); ++i)
	{
		auto &player = gameHeader.getBasePlayer(i);
		if (player.type != BasePlayer::P_LOCAL)
			player.name = aiLabel(player.teamNumber) + " / " + colonyLabel(player.teamNumber);
	}
	return gameHeader;
}

CustomGameScreen::~CustomGameScreen()
{
	GAGCore::ApplicationHost::customGameReady(false);
	savePreferences();
}
std::shared_ptr<std::string> CustomGameScreen::releaseSnapshot()
{
	if (!setup.random)
		return {};
	return std::move(generatedSnapshot);
}

void CustomGameScreen::savePreferences()
{
	CustomGamePreferences preferences;
	preferences.setup = setup;
	preferences.userMaps = userMaps;
	std::copy(std::begin(librarySelection), std::end(librarySelection),
			  preferences.librarySelection);
	std::copy(std::begin(expanded), std::end(expanded), preferences.expanded);
	const auto text = preferences.encode();
	if (text == lastSavedPreferences)
		return;
	if (preferences.save(*Toolkit::getFileManager()))
		lastSavedPreferences = text;
	else
		preferencesRetryAt = SDL_GetTicks() + 5000;
}

std::vector<std::pair<int, GenerationRequest>> CustomGameScreen::landscapeEntries() const
{
	std::vector<std::pair<int, GenerationRequest>> entries;
	const auto catalog = CustomGameSetup::landscapeCatalog(forRoom);
	for (int method : catalog->methods(false))
	{
		auto draft = setup;
		draft.generatorHistory.select(draft.generator, method, catalog);
		draft.generator.nbTeams = setup.capacity;
		entries.emplace_back(method, draft.generator);
	}
	return entries;
}

std::vector<LandscapeGallery::Entry> CustomGameScreen::galleryEntries(std::vector<int> &methods, int &selected) const
{
	std::vector<LandscapeGallery::Entry> shown;
	methods.clear();
	selected = 0;
	for (const auto &[method, request] : landscapeEntries())
	{
		if (method == setup.generator.method)
			selected = int(shown.size());
		LandscapeGallery::Entry entry{generatorName(request), request, method};
		entry.tags = request.definition().tags;
		shown.push_back(std::move(entry));
		methods.push_back(method);
	}
	return shown;
}

void CustomGameScreen::takeSharedSettings(int wDec, int hDec, int teams)
{
	if (wDec == setup.generator.wDec && hDec == setup.generator.hDec && teams == setup.capacity)
		return;
	setup.generator.wDec = wDec;
	setup.generator.hDec = hDec;
	setup.generator.nbTeams = teams;
	setup.setCapacity(teams);
	++setup.mapRevision;
	invalidatePreview();
}

// The gallery lives in the Map tab on layouts wide enough to show it beside the preview. It is
// the same component LandscapePickerScreen wraps, so narrower layouts lose nothing by opening
// that sheet instead (see chooseLandscape).
void CustomGameScreen::ensureGallery()
{
	if (gallery)
		return;
	int selected = 0;
	auto shown = galleryEntries(galleryMethods, selected);
	gallery = std::make_unique<LandscapeGallery>(*this, std::move(shown), selected);
	// Return starts the match here, and arrows belong to whichever control has focus.
	gallery->keysWithoutFocus = false;
	gallery->onSharedChanged = [this]
	{ takeSharedSettings(gallery->sharedWDec(), gallery->sharedHDec(), gallery->sharedTeams()); };
	galleryApplied = selected;
	gallerySelection = selected;
}

void CustomGameScreen::syncGallery(Uint32 tick)
{
	const auto &g = setup.generator;
	// Size and colony count are edited beside the preview; the cards follow them.
	if (!host().interacting() &&
		(gallery->sharedWDec() != g.wDec || gallery->sharedHDec() != g.hDec || gallery->sharedTeams() != setup.capacity))
		gallery->setShared({{"width", g.wDec}, {"height", g.hDec}, {"teams", setup.capacity}});
	// A landscape chosen some other way (the sheet, before the window was widened).
	if (gallery->selection() == galleryApplied && galleryMethods[std::size_t(galleryApplied)] != g.method)
	{
		const auto found = std::find(galleryMethods.begin(), galleryMethods.end(), g.method);
		if (found != galleryMethods.end())
		{
			galleryApplied = gallerySelection = int(found - galleryMethods.begin());
			gallery->select(galleryApplied);
		}
	}
	gallery->onTimer(tick);
	// Picking a card plays the map it shows. Wait for that map, and for the selection to rest
	// a moment so arrowing across the grid does not generate every map on the way.
	const int selection = gallery->selection();
	if (selection != gallerySelection)
	{
		gallerySelection = selection;
		gallerySelectedAt = tick;
	}
	if (selection == galleryApplied || Sint32(tick - gallerySelectedAt) < 200)
		return;
	const auto seed = gallery->chosenSeed();
	if (!seed && !gallery->selectionFailed())
		return;
	galleryApplied = selection;
	const GenerationRequest request = gallery->chosenRequest();
	applyLandscape(galleryMethods[std::size_t(selection)], seed, seed ? &request : nullptr);
}

LandscapePickerScreen *CustomGameScreen::chooseLandscape()
{
	std::vector<int> methods;
	int selected = 0;
	auto shown = galleryEntries(methods, selected);
	auto picker = std::make_unique<LandscapePickerScreen>(
		tr("Landscape"), std::move(shown), selected);
	auto *result = picker.get(); // Non-owning; ScreenStack retains ownership through completion.
	screens.push(std::move(picker),
				 [this, methods](GAGGUI::Screen &screen, int result)
				 {
					 auto &picker = static_cast<LandscapePickerScreen &>(screen);
					 // Size and colony count are shared lobby settings the picker can also change (FEEDBACK
					 // 2026-09-17); bring them back whether or not a landscape was actually picked, so backing
					 // out still keeps what was chosen there.
					 takeSharedSettings(picker.sharedWDec(), picker.sharedHDec(), picker.sharedTeams());
					 if (result == QUIT_APPLICATION)
						 endExecute(QUIT_APPLICATION);
					 else if (result >= 0 && result < int(methods.size()))
					 {
						 const GenerationRequest request = picker.chosenRequest();
						 applyLandscape(methods[std::size_t(result)], picker.chosenSeed(), &request);
					 }
				 });
	return result;
}

void CustomGameScreen::applyLandscape(int method, std::optional<std::uint32_t> seed,
									  const GenerationRequest *shown)
{
	setup.generatorHistory.select(setup.generator, method);
	// The parameters the picker rolled the map with come along, so the lobby shows the map it
	// showed: the landscape's own, or a random set from "Randomize parameters".
	if (shown && shown->method == method)
	{
		setup.generator.catalog = shown->catalogSnapshot();
		setup.generator.options = shown->options;
	}
	chosenSeed = seed;
	randomAttempts = 0;
	++setup.mapRevision;
	invalidatePreview();
	// An explicit choice, not an edit in progress: preview it now rather than after the debounce.
	previewDue = SDL_GetTicks();
}

void CustomGameScreen::repeatCurrentMap()
{
	if (!validMap || previewBusy())
		return;
	std::string path = source;
	if (generatedSnapshot)
	{
		// Freeze the previewed roll before opening the advanced dialog. The
		// repeated result becomes a premade map: rerolling it would lose the
		// source the player just configured. Use portable profile storage.
		auto &files = *Toolkit::getFileManager();
		files.addWriteSubdir("generated");
		path = files.getDir(0) + "/generated/source-" + std::to_string(SDL_GetPerformanceCounter()) + ".map";
		if (!files.writeFileAtomic(path, *generatedSnapshot))
		{
			message = tr("Could not load this map. Choose another map or retry.");
			invalidate();
			return;
		}
	}
	auto dialog = std::make_unique<ChooseMapScreen>("maps", "map", false);
	dialog->editMapParameters(path);
	const bool temporarySource = generatedSnapshot != nullptr;
	screens.push(std::move(dialog), [this, path, temporarySource](GAGGUI::Screen &screen, int result)
	{
		const auto repeated = result == ChooseMapScreen::OK
			? static_cast<ChooseMapScreen &>(screen).getMapHeader().getFileName() : std::string();
		// Cancel or accepting unchanged settings leaves the original draft and
		// preview intact. Only the accepted repeated file needs to outlive us.
		if (temporarySource && repeated != path)
			Toolkit::getFileManager()->remove(path);
		if (result != ChooseMapScreen::OK || repeated == path)
		{
			if (temporarySource && repeated == path)
				Toolkit::getFileManager()->remove(path);
			return;
		}
		setup.random = false;
		customizing = false;
		gallery.reset();
		quality = {};
		++setup.mapRevision;
		loadMap(repeated);
		invalidate();
	});
}

void CustomGameScreen::resetParameters()
{
	GenerationRequest reset;
	reset.setMethodDefaults(setup.generator.method, setup.generator.catalogSnapshot());
	applyDeviceColonies(reset);
	applyDeviceMapSize(reset, reset.nbTeams);
	reset.nbWorkers = setup.generator.nbWorkers;
	reset.terrainType = setup.generator.terrainType;
	reset.seed = setup.generator.seed;
	setup.generator = reset;
	setup.setCapacity(reset.nbTeams);
	chosenSeed.reset();
	randomAttempts = 0;
	++setup.mapRevision;
	invalidatePreview();
}

void CustomGameScreen::randomizeParameters()
{
	randomAttempts = kRandomAttempts;
	if (!drawRandomParameters())
	{
		randomAttempts = 0;
		message = tr("Generation failed. Adjust settings or press Start to retry.");
		return;
	}
	chosenSeed.reset();
	++setup.mapRevision;
	invalidatePreview();
	previewDue = SDL_GetTicks();
}

void CustomGameScreen::parameterChanged()
{
	chosenSeed.reset();
	++setup.mapRevision;
	invalidatePreview();
}

void CustomGameScreen::customize()
{
	if (!setup.random || customizing)
		return;
	customizing = true;
	customizeGenerator = setup.generator;
	customizeCapacity = setup.capacity;
	customizeSeed = chosenSeed;
	customizeRevision = setup.mapRevision;
	preview->cancelDrag();
	host().closePopup();
	invalidate();
}

void CustomGameScreen::finishCustomize(bool keep)
{
	if (!customizing)
		return;
	customizing = false;
	preview->cancelDrag();
	host().closePopup();
	// Cancel puts back the parameters the page opened with; a plain reroll changed none.
	if (!keep && setup.mapRevision != customizeRevision)
	{
		setup.generator = customizeGenerator;
		setup.setCapacity(customizeCapacity);
		chosenSeed = customizeSeed;
		randomAttempts = 0;
		++setup.mapRevision;
		invalidatePreview();
		previewDue = SDL_GetTicks();
	}
	// The gallery's cards were rolled with the parameters each landscape had when it was
	// built. Edits kept here belong on the selected card too, or picking another landscape
	// and coming back would return to the old ones.
	else if (keep && setup.generator.options != customizeGenerator.options)
		gallery.reset();
	invalidate();
}

bool CustomGameScreen::drawRandomParameters()
{
	auto draft = setup.generator;
	draft.nbTeams = setup.capacity;
	if (!draft.randomizeControls(GenerationContext::randomSeed()))
		return false;
	setup.generator = draft;
	return true;
}

void CustomGameScreen::showStartQuality()
{
	if (!quality.measured)
		return;
	std::vector<std::string> labels;
	std::vector<Color> colors;
	for (size_t i = 0; i < quality.colonies.size(); ++i)
	{
		labels.push_back(colonyLabel(int(i)));
		colors.push_back(i < preview->starts.size() ? preview->starts[i].color
													: theme().palette.neutral);
	}
	screens.push(std::make_unique<StartQualityScreen>(quality, labels, colors),
				 [this](GAGGUI::Screen &, int result)
				 {
					 if (result == QUIT_APPLICATION)
						 endExecute(QUIT_APPLICATION);
				 });
}

void CustomGameScreen::invalidatePreview()
{
	preview->cancelDrag();
	validMap = false;
	// Keep the scores belonging to the retained generated preview during a reroll.
	// A premade map must not inherit scores from an older generated snapshot.
	if (!setup.random)
		quality = {};
	previewRevision = ~0u;
	previewPending = setup.random;
	previewDue = SDL_GetTicks() + 500;
	message.clear();
	invalidate();
}

std::string CustomGameScreen::teamsLabel(const TeamLayout::Layout &layout) const
{
	const int lone = setup.loneColony(layout);
	const auto human = setup.humanColony();
	const std::string name = lone >= 0 && lone < (int)preview->starts.size() ? colorName(preview->starts[std::size_t(lone)].color)
																			  : tr("Colony") + " " + std::to_string(lone + 1);
	return TeamLayout::label(layout, human && lone == *human, name);
}

std::string CustomGameScreen::colonyLabel(int i) const
{
	return std::to_string(i + 1) + " - " +
		   (i < (int)preview->starts.size() ? colorName(preview->starts[i].color) : tr("Colony"));
}

void CustomGameScreen::listMaps()
{
	std::vector<std::filesystem::path> roots;
	auto fm = Toolkit::getFileManager();
	for (unsigned d = 0; d < fm->getDirCount(); ++d)
		if (!separateMapLibraries || (d == 0) == userMaps)
			roots.push_back(std::filesystem::path(fm->getDir(d)) / "maps");
	mapPaths.clear();
	mapNames.clear();
	for (auto &entry : lobbyMapCatalog(roots))
	{
		mapPaths.push_back(entry.path);
		mapNames.push_back(entry.name);
	}
}

bool CustomGameScreen::loadMap(const std::string &requestedPath)
{
	// Callers (the library list, test harnesses, saved preferences) may still pass
	// a bare ".map" name; prefer an existing ".gz" sibling before resolving it.
	const std::string resolvedRequest = glob2PreferGzipReadPath(*Toolkit::getFileManager(), requestedPath);
	std::error_code pathError;
	auto canonical = std::filesystem::canonical(resolvedRequest, pathError);
	const std::string path = (pathError || setup.random) ? resolvedRequest : canonical.string();
	try
	{
		const auto stamp = std::filesystem::last_write_time(path);
		const auto bytes = std::filesystem::file_size(path);
		auto cached = std::find_if(
			preview->cache.begin(), preview->cache.end(), [&](const auto &entry)
			{ return entry.path == path && entry.time == stamp && entry.bytes == bytes; });
		LobbyMapPreview::CachedMap entry;
		if (cached != preview->cache.end())
		{
			entry = *cached;
			preview->cache.erase(cached);
		}
		else
		{
			auto world = std::make_unique<Game>(nullptr);
			BinaryInputStream body(Toolkit::getFileManager()->openInflatingInputStreamBackend(path));
			if (!body.isValid() || !world->load(&body) || world->teamsCount() < 1 ||
				world->teamsCount() > Team::MAX_COUNT)
				throw std::runtime_error("map body");
			entry.path = path;
			entry.time = stamp;
			entry.bytes = bytes;
			entry.header = world->mapHeader;
			entry.buildingCatalogSnapshot = world->gameHeader.getBuildingCatalogSnapshot();
			entry.buildingArtwork = world->gameHeader.getBuildingArtwork();
			entry.terrain.loadFromMap(world->map);
			if (!entry.terrain.isLoaded())
				throw std::runtime_error("map terrain");
			for (int i = 0; i < world->teamsCount(); ++i)
				entry.starts.push_back({world->teams[i]->startPosX, world->teams[i]->startPosY,
										world->teams[i]->color});
		}
		int old = setup.capacity;
		mapHeader = entry.header;
		gameHeader.setBuildingCatalogSnapshot(entry.buildingCatalogSnapshot);
		gameHeader.setBuildingArtwork(entry.buildingArtwork ? entry.buildingArtwork->bytes()
															: std::string{});
		setup.setCapacity(mapHeader.getNumberOfTeams());
		source = path;
		generatedSnapshot.reset();
		validMap = true;
		preview->setMapThumbnail(entry.terrain);
		preview->starts = entry.starts;
		preview->cache.erase(std::remove_if(preview->cache.begin(), preview->cache.end(),
											[&](const auto &item) { return item.path == path; }),
							 preview->cache.end());
		preview->cache.insert(preview->cache.begin(), std::move(entry));
		if (preview->cache.size() > 8)
			preview->cache.pop_back();
		if (!setup.random)
		{
			setup.premadeMap = path;
			librarySelection[userMaps] = path;
		}
		if (setup.capacity < old)
			message = tr("Colony") + " " + std::to_string(setup.capacity + 1) + "-" +
					  std::to_string(old) + ": " +
					  tr("Extra colony assignments are retained for larger maps.");
		else
			message.clear();
		invalidate();
		return true;
	}
	catch (const std::exception &)
	{
		preview->setState(MapPreview::State::Failed);
		validMap = false;
		message = tr("Could not load this map. Choose another map or retry.");
		invalidate();
		return false;
	}
}

bool CustomGameScreen::generateMap()
{
	// Consume this request even on failure; retry on a new edit or launch, not every frame.
	previewPending = false;
	if (!setup.validation().empty())
	{
		message = Glob2UI::bulgarianErrorLocale() ? validationError(setup.validation()) : tr(setup.validation());
		if (setup.validation() == "Shared control needs a free controller slot (maximum %0).")
			message = FormattableString(message).arg(Team::MAX_COUNT);
		invalidate();
		return false;
	}
	try
	{
		std::unique_ptr<Game> game;
		BuildingLibrary::Selection buildings{globalContainer->buildingsTypes, {}};
		// Keep this choice fixed across candidate rolls; installed releases never
		// replace the immutable definitions in a loaded map or save.
#if GLOB2_HAS_ONLINE
		if (Online::servicesCreated())
			buildings = BuildingLibrary(Online::services().storage)
							.compose(globalContainer->buildingsTypes);
		else
#endif
		{
			auto storage = Online::makeUserDirectoryStorage();
			if (storage)
				buildings = BuildingLibrary(*storage).compose(globalContainer->buildingsTypes);
		}
		GenerationService generator;
		const auto rootSeed = GenerationContext::randomSeed();
		GenerationResult generationResult;
		setup.generator.nbTeams = setup.capacity;
		// A map the landscape picker showed is rolled once, exactly as shown. Otherwise some
		// rolls cannot fit every starting colony, and among those that can, some hand one
		// colony far better ground than another: roll the whole budget either way and keep the
		// best-scoring world rather than the first that fits.
		const auto shown = chosenSeed;
		chosenSeed.reset();
		double bestScore = -1.0;
		const int candidates = shown ? 1 : GenerationService::kSampledCandidates;
		for (int attempt = 0; attempt < candidates; ++attempt)
		{
			auto roll = std::make_unique<Game>(nullptr);
			roll->buildingsTypes = buildings.catalog;
			roll->gameHeader.setBuildingCatalogSnapshot(buildings.catalog.snapshotJson());
			roll->configureBuildingCatalog();
			auto request = setup.generator;
			request.seed =
				shown
					? *shown
					: GenerationContext::deriveSeed(rootSeed, "attempt/" + std::to_string(attempt));
			const auto rollResult = generator.generate(*roll, request);
			std::cout << "Map generation: " << rollResult.diagnostic() << std::endl;
			if (!rollResult || roll->teamsCount() != setup.capacity)
			{
				if (!game)
					generationResult = rollResult; // keep a failure worth reporting
				continue;
			}
			if (rollResult.quality.score <= bestScore)
				continue;
			bestScore = rollResult.quality.score;
			game = std::move(roll);
			generationResult = rollResult;
		}
		if (!game)
			throw std::runtime_error(generationResult.diagnostic());
		game->gameHeader.setBuildingArtwork(buildings.artwork ? buildings.artwork->bytes()
															  : std::string{});
		// Veteran/Fast start: the generators place level-0 workers; raise the chosen world's
		// before it is saved, so the snapshot every client loads carries them.
		if (setup.startingUnitLevel != 0)
			for (int team = 0; team < game->teamsCount(); ++team)
				for (Unit *unit : game->teams[team]->liveUnits.entries())
						unit->resetAtLevel(setup.startingUnitLevel);
		GameHeader initial;
		initial.setBuildingCatalogSnapshot(game->gameHeader.getBuildingCatalogSnapshot());
		initial.setRandomSeed(generationResult.seed);
		setup.writeHeader(initial, username);
		// The preview world only needs its roster. A JavaScript controller cannot start
		// without the source frozen at launch, and getGameHeader() replaces every
		// controller then, so it stands in as an inactive one here.
		for (int i = 0; i < initial.getNumberOfPlayers(); ++i)
		{
			auto &player = initial.getBasePlayer(i);
			if (player.type != BasePlayer::P_LOCAL &&
				BasePlayer::implementationIdFromPlayerType(player.type) == AI::JAVASCRIPT)
				player.type = BasePlayer::playerTypeFromImplementationID(AI::NONE);
		}
		Engine::applyLocalExperiments(initial, game->mapHeader);
		game->setGameHeader(initial);
		gameHeader.setBuildingCatalogSnapshot(initial.getBuildingCatalogSnapshot());
		gameHeader.setBuildingArtwork(game->gameHeader.getBuildingArtwork()
										  ? game->gameHeader.getBuildingArtwork()->bytes()
										  : std::string{});
		// GameLoadScreen reads these bytes directly (Engine::initCustomFromBytesTask): a map
		// this process just generated and is about to load right back gets no benefit from a
		// round trip through disk, so the serialized bytes just move to another in-memory owner.
		auto *memory = new MemoryStreamBackend();
		BinaryOutputStream saveStream(memory);
		// Named after its generator, which the game and its saves then show.
		game->save(&saveStream, true, generatorName(setup.generator));
		// save() finalizes mapHeader in place (map offset, SHA1) as it writes, so this is
		// already exactly what re-reading a saved copy of it back would have produced.
		mapHeader = game->mapHeader;
		MapThumbnail terrain;
		terrain.loadFromMap(game->map);
		if (!terrain.isLoaded())
			throw std::runtime_error("snapshot preview");
		preview->setMapThumbnail(terrain);
		preview->starts.clear();
		for (int i = 0; i < game->teamsCount(); ++i)
			preview->starts.push_back(
				{game->teams[i]->startPosX, game->teams[i]->startPosY, game->teams[i]->color});
		source.clear();
		generatedSnapshot = std::make_shared<std::string>(memory->takeContents());
		validMap = true;
		previewRevision = setup.mapRevision;
		quality = generationResult.quality;
		randomAttempts = 0;
		message.clear();
		invalidate();
		return true;
	}
	catch (const std::exception &error)
	{
		std::cerr << "Map preview: " << error.what() << std::endl;
		validMap = false;
		message = tr("Generation failed. Adjust settings or press Start to retry.");
		invalidate();
		return false;
	}
}

void CustomGameScreen::loadCatalogMap(const Online::MapPlayRequest &request)
{
#if GLOB2_HAS_ONLINE
	GAGCore::ApplicationHost::customGameReady(false);
	catalogDownload.reset();
	if (candidates)
		candidates.reset();
	previewPending = false;
	setup.random = false;
	setup.premadeMap.clear();
	source.clear();
	generatedSnapshot.reset();
	validMap = false;
	currentTab = 0;
	catalogRequest = request;
	auto &services = Online::services();
	// Restore a remembered account for private maps, without creating an account
	// just to play a public map locally or switching away from an active client.
	const auto *record = services.config.find(request.origin);
	if (!services.maps.contains(request.map.hash) && services.client.connection() == Online::PlatformClient::Connection::Stopped &&
		services.config.isTrusted(request.origin) && record && record->autoSignIn &&
		(!record->refreshToken.empty() || !record->deviceCredential.empty()))
		services.client.start(request.origin);
	beginCatalogDownload();
	message = tr("maps downloading");
	invalidate();
#else
	(void)request; // catalog maps come from the online platform
#endif
}

void CustomGameScreen::beginCatalogDownload()
{
	if (!catalogRequest)
		return;
#if GLOB2_HAS_ONLINE
	auto &services = Online::services();
	const auto &request = *catalogRequest;
	if (!services.maps.contains(request.map.hash) && services.client.origin() == request.origin &&
		services.client.auth() == Online::PlatformClient::Auth::SigningIn)
		return;
	HttpFetch::Headers headers;
	if (services.client.origin() == request.origin && !services.client.accessToken().empty())
		headers.emplace_back("Authorization", "Bearer " + services.client.accessToken());
	catalogDownload = services.maps.fetch(request.origin, request.map.hash, headers);
#endif
	catalogRequest.reset();
}

void CustomGameScreen::onTimer(Uint32 tick)
{
	beginCatalogDownload();
	if (catalogRequest)
		return;
#if GLOB2_HAS_ONLINE
	if (catalogDownload)
	{
		const auto state = catalogDownload->state();
		if (state == Online::MapCache::Download::State::Pending)
			return;
		if (state == Online::MapCache::Download::State::Done)
		{
			// User-directory storage names files relative to FileManager's write
			// root; Custom Game also stats the file through std::filesystem.
			std::filesystem::path path(catalogDownload->path());
			if (path.is_relative())
				path = std::filesystem::path(Toolkit::getFileManager()->getDir(0)) / path;
			loadMap(path.string());
		}
		else
			message = catalogDownload->error().empty() ? tr("maps download failed") : mapDownloadError(catalogDownload->error());
		catalogDownload.reset();
		invalidate();
	}
#endif
	const bool busyBefore = previewBusy();
	const bool validBefore = validMap;
	const std::string messageBefore = message;
	if (candidates)
		candidates->poll();
	if (!host().interacting() && Sint32(tick - preferencesRetryAt) >= 0)
		savePreferences();
	// Wait until the last edit settles and a dragged control/menu is released.
	if (previewPending && setup.random && Sint32(tick - previewDue) >= 0 && !host().interacting())
	{
		// A map the picker showed, or a draft that fails validation, resolves at once; anything
		// else rolls its candidates off this thread first.
		if (chosenSeed || !setup.validation().empty())
			generateMap();
		else
			startCandidates();
	}
	if (candidates && !candidates->busy())
		collectCandidates();
	if (gallery && galleryShown && setup.random)
		syncGallery(tick);
	if (busyBefore != previewBusy() || validBefore != validMap || messageBefore != message)
		invalidate();
}

void CustomGameScreen::startCandidates()
{
	previewPending = false;
	setup.generator.nbTeams = setup.capacity;
	std::vector<GenerationRequest> requests(GenerationService::kSampledCandidates, setup.generator);
	if (candidates)
		candidates->restart(std::move(requests));
	else
		candidates = std::make_unique<LandscapePreviewer>(std::move(requests));
	candidateRevision = setup.mapRevision;
	message.clear();
}

bool CustomGameScreen::collectCandidates()
{
	if (!candidates)
		return false;
	std::optional<std::uint32_t> best;
	double bestScore = -1.0;
	for (std::size_t i = 0; i < candidates->size(); ++i)
	{
		const auto preview = candidates->preview(i);
		if (preview.state == LandscapePreviewer::State::Ready && preview.score > bestScore)
		{
			bestScore = preview.score;
			best = preview.seed;
		}
	}
	const bool stale = candidateRevision != setup.mapRevision;
	candidates.reset();
	if (stale)
		return false; // an edit meanwhile already asked for a new preview
	if (!best)
	{
		// A random set of parameters the world refused on every seed: draw another while the
		// draws last (randomizeParameters), rather than leave the player a failure to fix by hand.
		if (randomAttempts > 0)
		{
			--randomAttempts;
			if (drawRandomParameters())
			{
				chosenSeed.reset();
				++setup.mapRevision;
				invalidatePreview();
				previewDue = SDL_GetTicks();
				return false;
			}
		}
		randomAttempts = 0;
		validMap = false;
		message = tr("Generation failed. Adjust settings or press Start to retry.");
		return false;
	}
	chosenSeed = best;
	return generateMap();
}

void CustomGameScreen::finishPreview()
{
	while (candidates && candidates->busy())
	{
		candidates->poll();
		SDL_Delay(5);
	}
	if (candidates)
		collectCandidates();
}

void CustomGameScreen::setMapMode(bool random)
{
	if (setup.random == random)
		return;
	setup.random = random;
	previewPending = false;
	validMap = false;
	// Candidates still rolling for the random map are dropped with it, or they would come back
	// and replace the premade choice (the lobby now opens on a random map, so a player can reach
	// the library while its first preview is still rolling).
	candidates.reset();
	customizing = false;
	if (!random)
		gallery.reset();
	if (random)
	{
		setup.setCapacity(setup.generator.nbTeams);
		invalidatePreview();
	}
	else if (!setup.premadeMap.empty())
		loadMap(setup.premadeMap);
	else
	{
		// The first visit to the library with nothing chosen yet (the lobby now opens on a random
		// map): FourSquares1, the lobby's old opening map, or failing that the first map listed.
		listMaps();
		std::string first = mapPaths.empty() ? "" : mapPaths.front();
		for (const auto &p : mapPaths)
			if ((std::filesystem::path(p).filename() == "FourSquares1.map" ||
				std::filesystem::path(p).filename() == "FourSquares1.map.gz"))
			{
				first = p;
				break;
			}
		if (!first.empty())
			loadMap(first);
	}
	invalidate();
}

void CustomGameScreen::showAIProfile(int colony)
{
	if (setup.colonies[colony].ai == AI::JAVASCRIPT)
	{
		message = aiLabel(colony);
		if (aiLibrary)
		{
			try
			{
				message +=
					"\n" + aiLibrary->get(setup.colonies[colony].aiLibraryId).metadata.description;
			}
			catch (const std::exception &e)
			{
				message = Glob2UI::exceptionText(e);
			}
		}
		invalidate();
		return;
	}
	std::vector<std::string> labels;
	for (int i : AINames::selectionOrder())
		labels.push_back(AINames::getAISelectorText(i));
	// CustomGameChoiceScreen must be pushed, not blocking-executed: the
	// browser host has no Asyncify and ApplicationHost::wait is a hard
	// error there (docs/browser/adr-003-screen-execution.md).
	screens.push(std::make_unique<CustomGameChoiceScreen>(
					 colonyLabel(colony) + " / " + tr("AI strategy & counterplay"), labels,
					 AINames::selectionIndex(setup.colonies[colony].ai), true, std::vector<bool>{}),
				 [this, colony](GAGGUI::Screen &, int result)
				 {
					 if (result >= 0)
						 setup.colonies[colony].ai =
							 (AI::ImplementationID)AINames::selectionOrder()[result];
				 });
}


Element CustomGameScreen::build(const Presentation &p)
{
#if GLOB2_HAS_ONLINE
	const bool downloading = catalogRequest || catalogDownload;
#else
	const bool downloading = false;
#endif
	if (downloading)
		return fe::page(tr("custom game"), fe::hint(message),
			fe::actions({{"back", tr("Back"), [this] { endExecute(CANCEL); }, false, SDLK_ESCAPE}}, p), p);

	if (!forRoom && !aiLibrary)
	{
		try
		{
			aiStorage = Online::makeUserDirectoryStorage();
			aiLibrary = std::make_unique<Script::Library>(*aiStorage);
		}
		catch (const std::exception &e)
		{
			message = Glob2UI::exceptionText(e);
		}
	}
	GAGCore::ApplicationHost::customGameReady(validMap && !previewBusy() && setup.validation().empty());
	const bool narrow = p.compact() || p.safe.w < p.pt(720);
	galleryShown = false;
	if (customizing && setup.random)
		return customizePage(p, narrow);
	auto speed = globalContainer->settings;
	speed.gameSpeed = setup.speed;
	// Phones keep the Map / Players / Rules flow with Back and Next.
	const bool phoneFlow = p.compact();
	// Short landscape phones: Back and Start join the tab row, leaving the height to the tab.
	const bool topActions = p.shortLandscape() && !phoneFlow;
	const std::vector<std::string> titles = localized(phoneFlow || topActions ? std::vector<std::string>{"Map", "Players", "Rules"}
																			 : std::vector<std::string>{"Map", "Players & Teams", "Game Rules"});
	const std::string rulesetTitle = setup.rulesetTitle(forRoom);
	const std::vector<std::string> details = {
		setup.random ? generatorName(setup.generator) : mapHeader.getMapName(),
		std::to_string(setup.activeColonies()) + " " + tr("colonies") + " / " +
			teamsLabel(setup.teamLayout()),
		rulesetTitle};
	std::vector<Element> tabs;
	for (int i = 0; i < 3; ++i)
	{
		fe::ButtonOptions options;
		options.selected = currentTab == i;
		// Tabs use the body font; large text on a narrow screen would break the titles mid-word.
		if (narrow && p.textGrowth > 1.2)
			options.role = fe::FontRole::Support;
		static constexpr fe::UIIcon tabIcons[] = {fe::UIIcon::Map, fe::UIIcon::Users, fe::UIIcon::Rules};
		// A short landscape row also carries Back and Start; below phone-landscape
		// widths (a 640x360 portal frame) the icons would push "Players" onto two lines.
		const bool tabRowIcons = !topActions || p.safe.w >= p.textPt(760);
		options.icon = tabRowIcons ? rowIcon(p, tabIcons[i]) : fe::IconRef{};
		options.iconSize = narrow || topActions ? 20 : 24;
		const char *topics[] = {"setup map", "setup players", "setup rules"};
		Glob2UI::setHelp(options, topics[i]);
		auto tab = fe::button("tab/" + std::to_string(i), titles[std::size_t(i)], [this, i] { selectTab(i); }, options);
		// Desktop tabs carry their current choice underneath, as before.
		tabs.push_back(fe::expanded(narrow || topActions ? tab : fe::column({tab, fe::caption(details[std::size_t(i)])}, {p.pt(2)})));
	}
	Element body = currentTab == 1 ? playersTab(p, narrow) : currentTab == 2 ? rulesTab(p, narrow) : mapTab(p, narrow);
	std::string error = setup.validation();
	if (!setup.random && !validMap)
		error = "Select a valid map.";
	// Desktop tabs already name the map, teams and rules underneath; elsewhere the footer does.
	const std::string summary = !(narrow || topActions)
									? tr("Game speed") + " " + speed.getGameSpeedText()
									: teamsLabel(setup.teamLayout()) + "  /  " + std::to_string(setup.activeColonies()) + " " +
										  tr("colonies") + "  /  " + rulesetTitle + "  /  " + speed.getGameSpeedText();
	std::string note = !setup.random && !validMap && !message.empty() ? message
		: error.empty() ? (setup.random && previewBusy() ? tr("Generating preview...") : message) : (Glob2UI::bulgarianErrorLocale() ? validationError(error) : tr(error));
	if (Glob2UI::bulgarianErrorLocale() && error == "Shared control needs a free controller slot (maximum %0).")
		note = FormattableString(note).arg(Team::MAX_COUNT);
	bool ready = error.empty();
	if (forRoom)
		ready = setup.validation().empty() && (setup.random || validMap);
	std::string startLabel = !setup.humanColony() ? tr("Watch game")
												: tr(setup.random ? "Play this map" : "Start game");
	fe::UIIcon startIcon = setup.humanColony() ? fe::UIIcon::Start : fe::UIIcon::Watch;
	if (forRoom)
	{
		startLabel = tr("Use in room");
		startIcon = fe::UIIcon::Check;
	}
	const auto backIcon = fe::uiIcon(fe::UIIcon::Back);
	std::vector<fe::MenuAction> footerActions;
	if (phoneFlow)
	{
		const int tab = currentTab;
		footerActions.push_back({"back", tr("Back"), [this, tab] { tab > 0 ? selectTab(tab - 1) : endExecute(CANCEL); }, false, SDLK_ESCAPE, true, backIcon, {}, "back"});
		if (tab < 2)
			footerActions.push_back({"start", tr("Next"), [this, tab] { selectTab(tab + 1); }, true, SDLK_RETURN, true, fe::uiIcon(fe::UIIcon::ChevronRight), {}, "setup next"});
		else
			footerActions.push_back({"start", startLabel, [this] { launch(); }, true, SDLK_RETURN, ready, fe::uiIcon(startIcon), note, "launch"});
	}
	else
	{
		footerActions.push_back({"back", tr("Back"), [this] { endExecute(CANCEL); }, false, SDLK_ESCAPE, true, backIcon, {}, "back"});
		// The note under the map says why the match cannot start; inspection reports it too.
		footerActions.push_back({"start", startLabel, [this] { launch(); }, true, SDLK_RETURN, ready, fe::uiIcon(startIcon), note, "launch"});
	}
	auto actionRow = fe::actions(std::move(footerActions), p);
	// Short landscape phones keep their few lines for the tab: the tabs already say it all.
	std::vector<Element> summaryParts{p.shortLandscape() ? nullptr : fe::caption(summary)};
	if (!note.empty())
		summaryParts.push_back(fe::hint(note));
	// Experiments come from Settings, not the lobby, so say which ones this match will carry.
	const auto& displayedExperiments = globalContainer->settings.experiments;
	if (!displayedExperiments.empty())
		summaryParts.push_back(fe::hint(tr("Experiments") + ": " + experimentLabelList(displayedExperiments)));
	// Desktop: summary at the left, compact Back / Start at the right, as before.
	Element footerColumn = p.touch || narrow ? fe::column({fe::column(std::move(summaryParts), {p.pt(4)}), actionRow}, {p.pt(6)})
								   : fe::row({fe::expanded(fe::column(std::move(summaryParts), {p.pt(4)})), actionRow}, {p.pt(8), fe::CrossAlign::Center});
	fe::CardOptions cardOptions;
	cardOptions.padding = p.pt(narrow ? 10 : 16);
	Element panel;
	if (topActions)
	{
		tabs.push_back(actionRow);
		panel = fe::card(fe::column({fe::row(std::move(tabs), {p.pt(6), fe::CrossAlign::Center}), fe::expanded(body),
									 note.empty() ? nullptr : fe::hint(note)},
									{p.pt(6)}),
						 cardOptions);
	}
	else
		panel = fe::card(fe::column({fe::row(std::move(tabs), {p.pt(6)}), fe::expanded(body), fe::divider(), footerColumn}, {p.pt(8)}), cardOptions);
	return framed(p, panel);
}

Element CustomGameScreen::framed(const Presentation &p, Element panel) const
{
	if (p.touch)
		return fe::center(fe::maxWidth(p.pt(1120), panel));
	// The desktop lobby fills the window inside a margin, as before.
	const int margin = std::clamp(p.safe.w / 24, p.pt(8), p.pt(50));
	return fe::padding(fe::Insets::symmetric(margin, p.pt(8)), panel);
}

Element CustomGameScreen::mapTab(const Presentation &p, bool narrow)
{
	std::vector<Element> left;
	// The map pane can be narrow even when the window uses the desktop layout.
	auto pills = [&](const std::string &key, const std::vector<std::string> &labels, const std::vector<fe::UIIcon> &icons,
					 int selected, std::function<void(int)> change)
	{
		std::vector<fe::IconRef> iconRefs;
		for (auto icon : icons)
			iconRefs.push_back(rowIcon(p, icon));
		if (p.touch || narrow)
			return fe::segments(key, labels, selected, change, {}, iconRefs);
		std::vector<Element> buttons;
		for (int i = 0; i < int(labels.size()); ++i)
		{
			fe::ButtonOptions options;
			options.selected = selected == i;
			options.icon = iconRefs[std::size_t(i)];
			buttons.push_back(fe::constrained({p.pt(120), 0, fe::Constraints::Unbounded, fe::Constraints::Unbounded},
											  fe::padding(fe::Insets::symmetric(p.pt(8), 0),
														  fe::button(key + "/" + std::to_string(i), labels[std::size_t(i)], [change, i] { change(i); }, options))));
		}
		auto row = fe::row(std::move(buttons), {p.pt(8), fe::CrossAlign::Center, fe::MainAlign::Start});
		return fe::adaptive([row, key, labels, selected, change, iconRefs](const fe::LayoutContext &ctx, fe::Size available)
							{
								if (row->measure(ctx, {}).w > available.w)
									return fe::segments(key, labels, selected, change, {}, iconRefs);
								return row;
							});
	};
	if (BuildFeatures::PremadeMaps || BuildFeatures::Editor)
		left.push_back(pills("map/mode", localized({"Premade maps", "Random map"}), {fe::UIIcon::Map, fe::UIIcon::Dice}, setup.random, [this](int value) { setMapMode(value); }));
	if (!setup.random)
	{
		if (separateMapLibraries)
			left.push_back(pills("map/library", localized({"Built-in maps", "Your maps"}), {fe::UIIcon::Tutorial, fe::UIIcon::Player}, userMaps,
								 [this](int value)
								 {
									 if (userMaps != bool(value))
									 {
										 userMaps = value;
										 listMaps();
										 if (!librarySelection[userMaps].empty())
											 loadMap(librarySelection[userMaps]);
										 invalidate();
									 }
								 }));
		const auto found = std::find(mapPaths.begin(), mapPaths.end(), librarySelection[userMaps]);
		const int selected = found == mapPaths.end() ? -1 : int(found - mapPaths.begin());
		fe::ListOptions listOptions;
		listOptions.visibleRows = narrow ? 8 : 14;
		listOptions.emptyText = tr("No maps in this library.");
		listOptions.activate = [this](int) { launch(); };
		// Each library keeps its own scroll position.
		left.push_back(fe::listView("map/list/" + std::to_string(userMaps ? 1 : 0), mapNames, selected,
									[this](int i)
									{
										if (i >= 0 && i < int(mapPaths.size()))
											loadMap(mapPaths[std::size_t(i)]);
										invalidate();
									},
									listOptions));
		if (validMap)
			left.push_back(fe::button("map/parameters", tr("Repeat map"), [this] { repeatCurrentMap(); },
				{.enabled = !previewBusy(), .flat = true, .alignLeft = true, .icon = fe::uiIcon(fe::UIIcon::Layout)}));
	}
	else if (!narrow)
	{
		// Wide layouts browse every landscape right here, each card a real map at the size and
		// colony count set beside the preview.
		ensureGallery();
		galleryShown = true;
		LandscapeGallery::Layout layout;
		layout.compact = true;
		layout.sharedControls = false;
		left.push_back(fe::expanded(gallery->build(p, std::move(layout))));
	}
	else
	{
		// Narrow layouts name the landscape on one prominent card that opens the same gallery
		// as a full-window sheet.
		fe::ButtonOptions card;
		card.minHeight = 1;
		card.accessibleLabel = tr("Landscape") + ": " + generatorName(setup.generator);
		Glob2UI::setHelp(card, "landscape");
		auto content = fe::padding(fe::Insets::symmetric(p.pt(12), p.pt(8)),
								   fe::row({fe::expanded(fe::column({fe::caption(tr("Landscape")), fe::heading(generatorName(setup.generator))}, {p.pt(2)})),
											fe::icon(fe::uiIcon(fe::UIIcon::ChevronRight))},
										   {p.pt(8), fe::CrossAlign::Center}));
		left.push_back(fe::stack({fe::button("generator/landscape", "", [this] { chooseLandscape(); }, card), content}));
	}

	std::vector<Element> right = previewPane(p, narrow ? 240 : setup.random ? 400 : 440, !narrow);
	if (setup.random)
	{
		// The three choices every match needs sit with the map they shape; everything else a
		// landscape offers is one step away under Customize.
		if (!narrow)
			right.push_back(sharedControls(p));
		right.push_back(fe::wrap({rerollButton(), fe::button("map/customize", tr("Customize"), [this] { customize(); },
															 {.icon = fe::uiIcon(fe::UIIcon::Settings)})},
								 {p.pt(8), p.pt(140), 2}));
	}
	auto rightColumn = fe::column(std::move(right), {p.pt(8)});
	if (narrow)
	{
		// Phones: the map mode, the landscape and its size, then the preview they produce. A
		// premade library keeps the preview above its list, as before.
		if (setup.random)
		{
			left.push_back(sharedControls(p));
			left.push_back(rightColumn);
			return fe::scroll("lobby/map", fe::column(std::move(left), {p.pt(12)}));
		}
		if (p.compact() && !left.empty())
		{
			Element mode = left.front();
			left.erase(left.begin());
			return fe::scroll("lobby/map", fe::column({mode, rightColumn, fe::column(std::move(left), {p.pt(8)})}, {p.pt(12)}));
		}
		return fe::scroll("lobby/map", fe::column({rightColumn, fe::column(std::move(left), {p.pt(8)})}, {p.pt(12)}));
	}
	auto leftColumn = fe::column(std::move(left), {p.pt(8)});
	// The gallery scrolls its own grid, so its pane does not scroll as a whole.
	Element leftPane = setup.random ? leftColumn : fe::scroll("lobby/map", leftColumn);
	if (setup.random)
		leftPane->key = "lobby/map";
	return fe::row({fe::expanded(leftPane, 11), fe::expanded(fe::scroll("lobby/map/side", rightColumn), 9)},
				   {p.pt(16), fe::CrossAlign::Stretch});
}

// The map's name, size, start quality and picture, shared by the Map tab and the Customize page.
std::vector<Element> CustomGameScreen::previewPane(const Presentation &p, int previewSize, bool withHeading)
{
	std::vector<Element> pane;
	const std::string name = setup.random ? generatorName(setup.generator) : mapHeader.getMapName();
	pane.push_back(withHeading ? fe::heading(name) : fe::paragraph(name));
	const std::string dimensions = validMap ? std::to_string(preview->getLastWidth()) + " x " + std::to_string(preview->getLastHeight())
							   : setup.random ? std::to_string(1 << setup.generator.wDec) + " x " + std::to_string(1 << setup.generator.hDec)
											  : "";
	std::vector<Element> infoRow{fe::expanded(fe::caption(dimensions + "  /  " + std::to_string(setup.capacity) + " " + tr("colonies")))};
	// The generated map's start quality: the fairness the lobby ranked its candidate rolls by,
	// and a small (i) that opens the breakdown behind it.
	if (setup.random && (validMap || previewBusy()) && quality.measured)
	{
		char summary[96];
		std::snprintf(summary, sizeof summary, "%s %.2f", tr("Fairness").c_str(), quality.fairness);
		infoRow.push_back(fe::caption(summary));
		fe::ButtonOptions info;
		info.flat = true;
		info.role = fe::FontRole::Support;
		info.minHeight = 24;
		info.accessibleLabel = tr("Start quality");
		info.icon = fe::uiIcon(fe::UIIcon::Info);
		Glob2UI::setHelp(info, "quality");
		auto show = [this] { showStartQuality(); };
		infoRow.push_back(p.touch ? fe::compactButton("quality/info", info.accessibleLabel, fe::UIIcon::Info, show, p, info)
								  : fe::button("quality/info", "", show, info));
	}
	pane.push_back(fe::row(std::move(infoRow), {p.pt(6), fe::CrossAlign::Center}));
	// A reroll invalidates the launch snapshot, not the image being displayed.
	// Keep its geometry, terrain and instructions until the replacement is ready.
	const bool displayPreview = validMap || (previewBusy() && preview->isThumbnailLoaded());
	if (displayPreview)
	{
		pane.push_back(fe::center(fe::mapPreview("map/preview", *preview, previewSize)));
		pane.push_back(fe::caption(tr("Map preview controls")));
	}
	else
	{
		fe::CardOptions placeholder;
		placeholder.color = theme().palette.placeholder;
		placeholder.shadow = false;
		placeholder.padding = 0;
		pane.push_back(fe::center(fe::card(fe::sized({p.pt(previewSize), p.pt(previewSize)}, fe::empty()), placeholder)));
		pane.push_back(fe::caption(tr(previewBusy() ? "Map preview controls" : "Preview unavailable. Adjust settings or start to retry.")));
	}
	return pane;
}

// Same settings, new seed: generateMap draws a fresh root seed on every run.
Element CustomGameScreen::rerollButton()
{
	return fe::button("map/randomize", tr("Randomize"),
					  [this]
					  {
						  invalidatePreview();
						  previewDue = SDL_GetTicks();
					  },
					  {.enabled = setup.validation().empty() && !previewBusy(), .icon = fe::uiIcon(fe::UIIcon::Refresh)});
}

namespace
{
auto parameterHelp(const GenerationRequest::Control &c)
{
	auto tip = fe::tooltip(c.id == "workers" ? "rule workers" : "generator " + c.id);
	return tip.summary.empty() ? fe::tooltip("generator parameter") : tip;
}
} // namespace

// Width, height and colony count: what every landscape shares, each a labelled dropdown.
Element CustomGameScreen::sharedControls(const Presentation &p)
{
	auto &g = setup.generator;
	std::vector<Element> cells;
	for (const auto &c : GenerationRequest::sharedControls())
	{
		if (c.id == "workers")
			continue;
		if (c.id == "teams")
			g.nbTeams = setup.capacity;
		std::vector<std::string> options;
		for (int v : c.values())
			options.push_back(std::to_string(c.displayValue(v)));
		auto choice = fe::choice(c.id == "width" ? "generator/width" : c.id == "height" ? "generator/height" : "generator/colonies",
								 options, c.indexOf(c.get(g)),
								 [this, c](int i)
								 {
									 c.set(setup.generator, c.valueAt(i));
									 if (c.id == "teams")
										 setup.setCapacity(setup.generator.nbTeams);
									 parameterChanged();
								 });
		choice->help = parameterHelp(c);
		cells.push_back(fe::column({fe::caption(generatorText(g.definition(), c.label)), choice}, {p.pt(2)}));
	}
	return fe::wrap(std::move(cells), {p.pt(8), p.pt(84), 3});
}

// One group of the landscape's own controls (0 Terrain, 1 Resources, 2 Layout).
std::vector<Element> CustomGameScreen::parameterControls(int section)
{
	auto &g = setup.generator;
	std::vector<Element> controls;
	for (const auto &c : g.definition().controls)
	{
		if (static_cast<int>(c.group) != section || c.retired)
			continue;
		const std::string id = "generator/" + c.id;
		if (c.isToggle())
		{
			controls.push_back(fe::toggle(id, generatorText(g.definition(), c.label), c.get(g) != 0,
										  [this, c](bool on)
										  {
											  c.set(setup.generator, on ? 1 : 0);
											  parameterChanged();
										  }));
			controls.back()->help = parameterHelp(c);
			continue;
		}
		if (c.powerOfTwo || !c.allowedValues.empty())
		{
			std::vector<std::string> options;
			for (int v : c.values())
				options.push_back(c.isChoice() ? generatorText(g.definition(), c.valueLabel(v)) : std::to_string(c.displayValue(v)));
			controls.push_back(fe::field(generatorText(g.definition(), c.label),
										 fe::choice(id, options, c.indexOf(c.get(g)),
													[this, c](int i)
													{
														c.set(setup.generator, c.valueAt(i));
														parameterChanged();
													}),
										 {.controlWidth = 160, .tooltip = parameterHelp(c)}));
			continue;
		}
		auto apply = [this, c](int v)
		{
			if (c.get(setup.generator) != c.normalize(v))
			{
				c.set(setup.generator, v);
				parameterChanged();
			}
		};
		if ((c.maximum - c.minimum) / c.step > 8)
		{
			fe::SliderOptions options;
			options.valueText = std::to_string(c.get(g));
			options.caption = generatorText(g.definition(), c.label);
			controls.push_back(fe::slider(id, (c.get(g) - c.minimum) / c.step, 0, (c.maximum - c.minimum) / c.step,
										  [c, apply](int i) { apply(c.minimum + i * c.step); }, options));
			controls.back()->help = parameterHelp(c);
		}
		else
		{
			fe::StepperOptions options;
			options.step = c.step;
			controls.push_back(fe::field(generatorText(g.definition(), c.label),
										 fe::stepper(id, c.get(g), c.minimum, c.maximum, apply, options),
										 {.controlWidth = 160, .tooltip = parameterHelp(c)}));
		}
	}
	return controls;
}

// Everything a landscape lets the player tune, on a page of its own: the parameters at the
// left in plain groups, the map they produce at the right. Size and colony count stay on the
// Map tab. Done keeps the changes; Cancel puts back what the page opened with.
Element CustomGameScreen::customizePage(const Presentation &p, bool narrow)
{
	auto &g = setup.generator;
	std::vector<Element> groups;
	auto group = [&](const std::string &title, std::vector<Element> body)
	{
		body.insert(body.begin(), {fe::label(title), fe::divider()});
		groups.push_back(fe::column(std::move(body), {p.pt(8)}));
	};
	static const char *const names[] = {"Terrain", "Resources", "Layout"};
	for (int section = 0; section < 3; ++section)
	{
		auto controls = parameterControls(section);
		if (!controls.empty())
			group(tr(names[section]), {fe::wrap(std::move(controls), {p.pt(20), p.pt(250), 2})});
	}
	// Repetition transforms the completed roll, not the landscape's construction settings, so
	// it comes last and says what it does to the roll.
	if (!forRoom)
		group(tr("Repeat map"),
			  {fe::hint(tr("Repeating tiles the map shown side by side and keeps this roll.")),
			   fe::align(fe::Alignment::TopLeft,
						 fe::button("map/repeat", tr("Repeat map"), [this] { repeatCurrentMap(); },
									{.enabled = validMap && !previewBusy(), .icon = fe::uiIcon(fe::UIIcon::Layout)}))});
	GenerationRequest defaults;
	defaults.setMethodDefaults(g.method, g.catalogSnapshot());
	applyDeviceColonies(defaults);
	applyDeviceMapSize(defaults, defaults.nbTeams);
	const bool atDefaults = g.options == defaults.options && g.wDec == defaults.wDec && g.hDec == defaults.hDec && setup.capacity == defaults.nbTeams;
	std::vector<fe::MenuAction> actions;
	if (narrow)
	{
		// A phone keeps its fixed row for leaving the page; the two that act on every
		// parameter scroll with them, under the last one.
		fe::ButtonOptions reset, random;
		reset.enabled = !atDefaults;
		reset.icon = fe::uiIcon(fe::UIIcon::Reset);
		Glob2UI::setHelp(reset, "generator reset");
		random.icon = fe::uiIcon(fe::UIIcon::Dice);
		Glob2UI::setHelp(random, "generator random");
		groups.push_back(fe::wrap({fe::button("generator/reset", tr("Reset to defaults"), [this] { resetParameters(); }, reset),
								   fe::button("generator/random", tr("Random parameters"), [this] { randomizeParameters(); }, random)},
								  {p.pt(8), p.pt(155), 2}));
	}
	else
	{
		actions.push_back({"generator/reset", tr("Reset to defaults"), [this] { resetParameters(); }, false, SDLK_UNKNOWN, !atDefaults,
						   fe::uiIcon(fe::UIIcon::Reset), {}, "generator reset"});
		actions.push_back({"generator/random", tr("Random parameters"), [this] { randomizeParameters(); }, false, SDLK_UNKNOWN, true,
						   fe::uiIcon(fe::UIIcon::Dice), {}, "generator random"});
	}
	actions.push_back({"customize/cancel", tr("Cancel"), [this] { finishCustomize(false); }, false, SDLK_ESCAPE});
	actions.push_back({"customize/done", tr("Done"), [this] { finishCustomize(true); }, true, SDLK_RETURN, true,
					   fe::uiIcon(fe::UIIcon::Check)});
	fe::ButtonOptions doneOptions;
	doneOptions.primary = true;
	doneOptions.shortcut = SDLK_RETURN;
	doneOptions.icon = fe::uiIcon(fe::UIIcon::Check);
	Element actionRow = narrow ? fe::row({fe::expanded(fe::button("customize/cancel", tr("Cancel"), [this] { finishCustomize(false); })),
										  fe::expanded(fe::button("customize/done", tr("Done"), [this] { finishCustomize(true); },
																  doneOptions))},
										 {p.pt(8)})
							   : fe::actions(std::move(actions), p);
	auto parameters = fe::scroll("lobby/customize", fe::column(std::move(groups), {p.pt(18)}));

	// The map stays in view while its parameters change: beside them when there is room,
	// pinned above the scrolling list on a screen tall enough to leave that list some height.
	const bool beside = !narrow || p.shortLandscape() || (p.safe.h < p.pt(620) && p.safe.w >= p.pt(520));
	std::vector<Element> side = previewPane(p, !narrow ? 440 : beside ? 150 : 130, false);
	side.erase(side.begin()); // The page title already names the landscape.
	Element body;
	if (beside)
		side.push_back(fe::center(rerollButton()));
	if (beside)
		body = fe::row({fe::expanded(parameters, 11), fe::expanded(fe::scroll("lobby/customize/side", fe::column(std::move(side), {p.pt(8)})), narrow ? 7 : 9)},
					   {p.pt(narrow ? 10 : 24), fe::CrossAlign::Stretch});
	else
	{
		// A phone held upright: a small map with its size and reroll beside it leaves the
		// parameters most of the screen.
		// Large text needs the full width for the reroll's label.
		const bool roomy = p.textGrowth <= 1.2;
		auto pinned = roomy ? fe::row({side[1], fe::expanded(fe::column({side[0], rerollButton()}, {p.pt(8)}))},
									  {p.pt(12), fe::CrossAlign::Center})
							: fe::column({fe::row({side[1], fe::expanded(side[0])}, {p.pt(12), fe::CrossAlign::Center}), rerollButton()},
										 {p.pt(8)});
		body = fe::column({pinned, fe::divider(), fe::expanded(parameters)}, {p.pt(8)});
	}
	std::vector<Element> parts{fe::heading(tr("Customize") + ": " + generatorName(g)), fe::expanded(body)};
	if (!message.empty())
		parts.push_back(fe::hint(message));
	parts.push_back(fe::divider());
	parts.push_back(actionRow);
	fe::CardOptions cardOptions;
	cardOptions.padding = p.pt(narrow ? 10 : 16);
	return framed(p, fe::card(fe::column(std::move(parts), {p.pt(8)}), cardOptions));
}

CustomGameScreen::ColonyFields CustomGameScreen::colonyFields(int i, const Presentation &p, const std::string &catalogIdentity)
{
	auto &c = setup.colonies[i];
	const auto controllerNames = localized({"You", "AI", "You + AI", "Closed"});
	const GAGCore::Color color = i < int(preview->starts.size()) ? preview->starts[std::size_t(i)].color : theme().palette.neutral;
	const std::string id = "colony/" + std::to_string(i);
	std::vector<bool> enabled;
	for (int j = 0; j < 4; ++j)
	{
		auto draft = setup;
		enabled.push_back(draft.setController(i, (CustomGameSetup::Controller)j));
	}
	fe::ChoiceOptions controllerOptions;
	controllerOptions.enabled = enabled;
	controllerOptions.help = tr("Shared control needs a free controller slot (maximum %0).");
	for (auto icon : {fe::UIIcon::Player, fe::UIIcon::Robot, fe::UIIcon::Users, fe::UIIcon::Lock})
		controllerOptions.icons.push_back(fe::uiIcon(icon));
	auto controller = fe::choice(id + "/controller", controllerNames, c.controller,
								 [this, i](int value) { setup.setController(i, (CustomGameSetup::Controller)value); }, controllerOptions);
	controller->help = fe::tooltip("controller");
	std::vector<std::string> teams;
	for (int j = 0; j < setup.capacity; ++j)
		teams.push_back(tr("Team") + " " + std::to_string(j + 1));
	auto team = fe::choice(id + "/team", teams, c.alliance,
						   [this, i](int value) { setup.colonies[i].alliance = value; });
	team->help = fe::tooltip("teams");
	const bool hasAI = c.controller == CustomGameSetup::Computer || c.controller == CustomGameSetup::Shared;
	Element aiControls;
	if (hasAI)
	{
		const auto names = aiChoices();
		const int selectedAI = aiSelection(i);
		// The choice and its strategy button share a line only when both fit.
		auto ai = fe::semanticContext(
			fe::choice(id + "/ai", names, selectedAI, [this, i](int value) { selectAI(i, value); }),
			(catalogIdentity.empty() ? aiChoicesIdentity() : catalogIdentity) + ":" + id + ":" + std::to_string(int(c.controller)));
		ai->inheritHelp(fe::tooltip("ai"));
		// The strategy and counterplay behind the chosen AI, as a small (i) beside it.
		fe::ButtonOptions infoOptions;
		infoOptions.tooltip = tr("AI strategy");
		infoOptions.accessibleLabel = infoOptions.tooltip;
		Glob2UI::setHelp(infoOptions, "strategy");
		infoOptions.icon = fe::uiIcon(fe::UIIcon::Info);
		auto info = fe::width(p.pt(p.touch ? 48 : 34), fe::button(id + "/info", "", [this, i] { showAIProfile(i); }, infoOptions));
		aiControls = fe::row({fe::expanded(ai), info}, {p.pt(6), fe::CrossAlign::Center});
	}
	else
		aiControls = fe::caption(tr(c.controller == CustomGameSetup::Human ? "You control this colony." : "Closed"));
	// A colony's colour comes from the map preview; until it exists the swatch is the neutral
	// placeholder, which must not be named as if it were the colony's colour ("Gray").
	const bool colorKnown = i < int(preview->starts.size());
	auto identity = fe::row({fe::swatch(color, 30), fe::expanded(fe::label(std::to_string(i + 1) + "  " +
																			(colorKnown ? colorName(color) : tr("Colony"))))},
							{p.pt(8), fe::CrossAlign::Center});
	return {identity, controller, aiControls, team};
}

Element CustomGameScreen::playersTab(const Presentation &p, bool narrow)
{
	std::vector<Element> parts;
	const auto catalogIdentity = aiChoicesIdentity();
	// Teams: every shape the open colonies can take, read back from the alliances. A shape
	// the list does not hold (set with the colonies' own Team choices) names itself.
	const auto current = setup.teamLayout();
	auto layouts = TeamLayout::offered(setup.activeColonies());
	std::vector<std::string> layoutNames;
	for (auto &layout : layouts)
	{
		if (layout.oneVsAll())
			layout.lone = setup.focusPosition();
		layoutNames.push_back(teamsLabel(layout));
	}
	const int selectedLayout = TeamLayout::indexOf(layouts, current, setup.focusPosition());
	fe::ChoiceOptions layoutOptions;
	for (const auto &layout : layouts)
		layoutOptions.icons.push_back(fe::uiIcon(layout.kind == TeamLayout::Layout::FreeForAll ? fe::UIIcon::FreeForAll
												 : layout.oneVsAll()							   ? fe::UIIcon::Crown
																								   : fe::UIIcon::Users));
	if (selectedLayout < 0)
		layoutOptions.compactLabel = teamsLabel(current);
	layoutOptions.controlEnabled = setup.activeColonies() > 1;
	auto teams = fe::choice("teams", layoutNames, selectedLayout,
							[this, layouts](int i) { setup.applyTeamLayout(layouts[std::size_t(i)]); }, layoutOptions);
	teams->help = fe::tooltip("teams");
	auto controllers = fe::caption(std::to_string(setup.controllerCount()) + " / " + std::to_string(Team::MAX_COUNT) + " " + tr("controllers"));
	// One line led by its label on wide pages, like the colonies' own choices; stacked when narrow.
	if (narrow)
		parts.push_back(fe::column({fe::field(tr("Teams"), teams, {"", 220, true}), controllers}, {p.pt(4)}));
	else
		parts.push_back(fe::row({fe::label(tr("Teams")), fe::width(p.textPt(220), teams), controllers},
								{p.pt(12), fe::CrossAlign::Center}));
	// The same choice applies to every active computer-controlled colony. Keep
	// individual strategies editable below, including mixed human/AI matches.
	const int commonAI = commonAISelection();
	if (commonAI != -2)
	{
		fe::ChoiceOptions aiOptions;
		if (commonAI < 0)
			aiOptions.compactLabel = tr("Mixed");
		std::string subjects;
		for (int i = 0; i < setup.capacity; ++i)
			if (setup.colonies[i].controller == CustomGameSetup::Computer ||
				setup.colonies[i].controller == CustomGameSetup::Shared)
				subjects += ":" + std::to_string(i) + "/" + std::to_string(int(setup.colonies[i].controller));
		auto allAI = fe::semanticContext(
			fe::choice("players/ai", aiChoices(), commonAI,
				[this](int value) { selectAIForComputers(value); }, aiOptions),
			catalogIdentity + ":computer-colonies" + subjects);
		parts.push_back(fe::maxWidth(p.textPt(720),
			fe::field(tr("AI for all computer colonies"), allAI, {.controlWidth = 280, .tooltip = fe::tooltip("all ai")})));
	}
	if (!setup.humanColony())
		parts.push_back(fe::caption(tr("You will watch this match.")));
	for (int i = 0; i < setup.capacity; ++i)
	{
		auto &c = setup.colonies[i];
		const std::string summary =
			c.controller == CustomGameSetup::Human ? username
			: c.controller == CustomGameSetup::Closed
				? tr("This colony will not join the match.")
				: (c.ai == AI::JAVASCRIPT ? aiLabel(i) : AINames::getAISummary(c.ai));
		// Side by side when the offered width holds the columns at the current
		// text size (the desktop page is narrower than the window), else stacked.
		auto layout = [this, i, p, catalogIdentity](bool stacked) -> Element
		{
			auto f = colonyFields(i, p, catalogIdentity);
			if (stacked)
				return fe::column({f.identity, f.controller, f.ai, f.team}, {p.pt(6)});
			return fe::row({fe::width(p.textPt(150), f.identity), fe::width(p.textPt(150), f.controller), fe::expanded(f.ai),
							fe::width(p.textPt(120), f.team)},
						   {p.pt(8), fe::CrossAlign::Center});
		};
		std::vector<Element> body{narrow ? layout(true)
										 : fe::adaptive([layout, p](const fe::LayoutContext &, fe::Size available)
														{ return layout(available.w < p.textPt(560)); })};
		body.push_back(fe::caption(summary));
		if (c.controller == CustomGameSetup::Shared)
			body.push_back(fe::caption(tr("You and the AI both issue orders. Uses two controller slots.")));
		fe::CardOptions cardOptions;
		cardOptions.shadow = false;
		cardOptions.padding = p.pt(10);
		parts.push_back(fe::card(fe::column(std::move(body), {p.pt(6)}), cardOptions));
	}
	// Builds without community AI (the free App Store profile) have no Custom AIs settings page.
	if (!forRoom && ClientFeatures::CommunityAI)
		parts.push_back(fe::caption(tr("Add JavaScript AIs in Settings → Custom AIs. They appear in each colony’s AI selector.")));
	return fe::scroll("lobby/players", fe::column(std::move(parts), {p.pt(8)}));
}

// Game Rules tab ----------------------------------------------------------------------

namespace
{
using CustomGameRules::Group;
using CustomGameRules::Kind;
using CustomGameRules::Rule;

// A ruleset as a tappable card: its name over its one-line description. As the narrow
// layouts' chooser it gains a disclosure mark, since it opens the list of rulesets.
Element rulesetCard(const std::string &key, const Ruleset &ruleset, bool selected, bool chooser,
					std::function<void()> action, const Presentation &p)
{
	const std::string name = fe::tr(ruleset.name), description = fe::tr(ruleset.description);
	fe::ButtonOptions options;
	options.selected = selected;
	options.alignLeft = true;
	options.minHeight = 1;
	options.tooltip = name;
	options.tooltipDetails = description;
	options.accessibleLabel = chooser ? tr("Ruleset") + ": " + name + ", " + description : name + ", " + description;
	Element text = fe::column({fe::label(name), fe::caption(description)}, {p.pt(2)});
	// The selection is marked by more than its fill colour.
	Element mark = chooser ? fe::label("›") : selected ? fe::icon(fe::uiIcon(fe::UIIcon::Check), {16}) : nullptr;
	auto content = fe::padding(fe::Insets::symmetric(p.pt(10), p.pt(5)),
							   fe::row({fe::expanded(text), mark}, {p.pt(8), fe::CrossAlign::Center}));
	return fe::stack({fe::button(key, "", std::move(action), options), content});
}

std::vector<std::string> optionTexts(const Rule &rule)
{
	std::vector<std::string> texts;
	for (int i = 0; i < int(rule.optionIds.size()); ++i)
		texts.push_back(CustomGameRules::optionText(rule, i));
	return texts;
}

fe::UIIcon groupIcon(Group group)
{
	switch (group)
	{
	case Group::Match:
		return fe::UIIcon::Trophy;
	case Group::Start:
		return fe::UIIcon::Campaign;
	case Group::Economy:
		return fe::UIIcon::Economy;
	case Group::Combat:
		break;
	}
	return fe::UIIcon::Combat;
}

// A paragraph led by the warning icon, in the warning colour.
Element warning(const std::string &text, const Presentation &p, const fe::Theme &theme)
{
	fe::TextOptions options{fe::FontRole::Support};
	options.color = theme.palette.warning;
	return fe::row({fe::icon(fe::uiIcon(fe::UIIcon::Warning)), fe::expanded(fe::paragraph(text, options))},
				   {p.pt(8), fe::CrossAlign::Center});
}
} // namespace

Element RulesetChoiceScreen::build(const Presentation &p)
{
	const auto &catalog = RulesetCatalog::shipped();
	std::vector<Element> cards;
	for (int i = 0; i < int(catalog.rulesets.size()); ++i)
	{
		const auto &ruleset = catalog.rulesets[std::size_t(i)];
		cards.push_back(rulesetCard("ruleset/" + ruleset.id, ruleset, ruleset.id == selected, false,
									[this, i] { endExecute(i); }, p));
	}
	return fe::page(tr("Choose a ruleset"), fe::scroll("rulesets/list", fe::column(std::move(cards), {p.pt(6)})),
					fe::actions({{"rulesets/back", tr("Back"), [this] { endExecute(-2); }, false, SDLK_ESCAPE, true, fe::uiIcon(fe::UIIcon::Back)}}, p), p, 720);
}

void RulesetChoiceScreen::onTimer(Uint32)
{
	// Once laid out, open on the current ruleset: in view and focused, so Return keeps it.
	if (!revealed)
	{
		revealed = true;
		host().layoutIfNeeded();
		host().scrollIntoView("ruleset/" + selected);
		host().focus("ruleset/" + selected, true);
	}
}

void CustomGameScreen::selectRuleset(const std::string &id)
{
	if (setup.applyRuleset(id) && setup.random)
		invalidatePreview();
	invalidate();
}

void CustomGameScreen::setRulesView(RulesView view)
{
	rulesView = view;
	invalidate();
}

void CustomGameScreen::chooseRuleset()
{
	// Pushed, not blocking-executed, like the AI profile chooser (browser host).
	screens.push(std::make_unique<RulesetChoiceScreen>(setup.rulesetId),
				 [this](GAGGUI::Screen &, int result)
				 {
					 const auto &rulesets = RulesetCatalog::shipped().rulesets;
					 if (result >= 0 && result < int(rulesets.size()))
						 selectRuleset(rulesets[std::size_t(result)].id);
				 });
}

void CustomGameScreen::setRuleValue(const Rule &rule, int value)
{
	if (setup.setRule(rule, value) && setup.random)
		invalidatePreview();
}

Element CustomGameScreen::ruleRow(const Rule &rule, const Presentation &p, bool help, bool resetColumn)
{
	const std::string key = std::string("rule/") + rule.id;
	const std::string label = tr(rule.label);
	const int value = setup.ruleValue(rule);
	const bool applies = CustomGameRules::appliesTo(rule, setup);
	// Combat off makes the combat tuning moot; the Combat row says so once, the rest dim.
	const bool enabled = !rule.needsCombat || !setup.peacefulMode;
	const bool combatOff = std::string_view(rule.id) == "combat" && setup.peacefulMode;
	std::string note = combatOff ? tr("Combat is off, so the rules below have no effect.") : help ? tr(rule.help) : std::string();
	if (!applies && help)
		note = tr("Premade maps retain their authored starting units.");

	auto change = [this, &rule](int v) { setRuleValue(rule, v); };
	Element control, narrowControl;
	if (!applies)
		control = fe::caption(tr("Map-defined starting units"));
	else if (rule.kind == Kind::Toggle)
		control = fe::toggle(key, label, value != 0, [this, &rule](bool on) { setRuleValue(rule, on); }, enabled);
	else if (rule.kind == Kind::Stepper)
	{
		fe::StepperOptions options;
		options.enabled = enabled;
		control = fe::stepper(key, value, CustomGameRules::minimum(rule, setup), CustomGameRules::maximum(rule, setup), change,
							  options);
	}
	else
	{
		fe::ChoiceOptions options;
		options.controlEnabled = enabled;
		auto choice = fe::choice(key, optionTexts(rule), value, change, options);
		// Segments read best when every option fits on a line; a narrow slot takes the menu.
		control = rule.kind == Kind::Segments
					  ? fe::segments(key, optionTexts(rule), value, change, std::vector<bool>(rule.optionIds.size(), enabled))
					  : choice;
		narrowControl = choice;
	}

	auto tip = Glob2UI::tooltip(std::string("rule ") + rule.id);
	if (tip.summary.empty()) tip = {label, tr(rule.help)};
	if (!applies || !enabled) tip.details = tr(!applies ? "Premade maps retain their authored starting units." : "Combat is off, so the rules below have no effect.");
	control->inheritHelp(tip);
	if (narrowControl) narrowControl->help = tip;
	auto caption = fe::paragraph(label);
	caption->help = tip;

	// Changed from the chosen ruleset: say so in words (not only colour), and offer a reset.
	Element changedNote, reset;
	if (setup.ruleChanged(rule, forRoom))
	{
		const auto &base = setup.baseRuleset();
		const std::string original = CustomGameRules::optionText(rule, base.value(rule, setup));
		fe::TextOptions marked{fe::FontRole::Support};
		marked.color = theme().palette.warning;
		changedNote = fe::paragraph(FormattableString(tr("Changed from %0: %1")).arg(fe::tr(base.name)).arg(original), marked);
		fe::ButtonOptions options;
		options.flat = !p.touch;
		options.tooltip = FormattableString(tr("Reset to %0")).arg(original);
		options.accessibleLabel = label + ": " + options.tooltip;
		options.tooltipDetails = Glob2UI::tooltip("reset").details;
		auto action = [this, &rule] { setRuleValue(rule, setup.baseRuleset().value(rule, setup)); };
		options.icon = fe::uiIcon(fe::UIIcon::Reset);
		// Touch: a 48-point icon; pointer hosts name the action beside it.
		if (p.touch)
		{
			options.minHeight = 48;
			reset = fe::button(key + "/reset", "", action, options);
		}
		else
			reset = fe::button(key + "/reset", tr("Reset"), action, options);
	}
	const int resetWidth = p.touch ? p.pt(48) : p.textPt(70) + p.pt(26);
	Element noteText = note.empty() ? nullptr : fe::hint(note);
	const bool toggle = rule.kind == Kind::Toggle && applies;

	return fe::adaptive(
		[=](const fe::LayoutContext &, fe::Size available) -> Element
		{
			// Every row keeps the reset column while any rule is changed, so controls align.
			Element resetSlot = resetColumn ? fe::width(resetWidth, reset ? reset : fe::spacer()) : nullptr;
			if (toggle)
			{
				// Notes line up with the toggle's text, past its box.
				auto notes = fe::padding({p.textPt(30), 0, 0, 0}, fe::column({noteText, changedNote}, {p.pt(2)}));
				return fe::row({fe::expanded(fe::column({control, noteText || changedNote ? notes : nullptr}, {p.pt(2)})), resetSlot},
							   {p.pt(8), fe::CrossAlign::Center});
			}
			Element labelBlock = fe::column({caption, noteText, changedNote}, {p.pt(2)});
			// Label and control side by side when both fit; otherwise the control goes under
			// its label, and segments give way to a menu if they would wrap.
			const int controlWidth = std::min(p.textPt(270), available.w / 2);
			if (available.w < p.textPt(460))
			{
				Element wide = narrowControl && available.w < p.textPt(320) ? narrowControl : control;
				return fe::column({labelBlock, fe::row({fe::expanded(wide), resetSlot}, {p.pt(8), fe::CrossAlign::Center})}, {p.pt(4)});
			}
			Element fitted = narrowControl && controlWidth < p.textPt(260) ? narrowControl : control;
			// The margin keeps wrapped help clear of the control beside it.
			return fe::row({fe::expanded(fe::padding({0, 0, p.pt(8), 0}, labelBlock)), fe::width(controlWidth, fitted), resetSlot},
						   {p.pt(8), fe::CrossAlign::Center});
		});
}

Element CustomGameScreen::rulesTab(const Presentation &p, bool narrow)
{
	const auto &catalog = RulesetCatalog::shipped();
	const auto &base = setup.baseRuleset();
	const bool changed = !setup.rulesetDiff(forRoom).empty();
	// Wide layouts list every ruleset beside the rules; narrower ones open the list as a screen.
	const bool rail = !narrow && !p.shortLandscape() && p.safe.w >= p.pt(900);
	const bool sidePanel = p.shortLandscape();
	const bool all = rulesView == RulesView::All;
	// Narrow All rules: one group at a time, so a phone never scrolls through every rule.
	const bool groupFilter = all && (narrow || sidePanel);

	// The rules, grouped. Summary shows the Match rules and any rule set away from Standard or
	// from the chosen ruleset; All rules shows every rule.
	std::vector<Element> groups;
	int hidden = 0;
	for (Group group : CustomGameRules::groups)
	{
		if (groupFilter && group != rulesGroup)
			continue;
		// A filtered layout's group menu already names the group.
		std::vector<Element> rows{groupFilter ? nullptr
											  : fe::row({fe::icon(fe::uiIcon(groupIcon(group)), {24}), fe::heading(tr(CustomGameRules::groupLabel(group)))},
														{p.pt(8), fe::CrossAlign::Center})};
		for (const auto &rule : CustomGameRules::rules())
		{
			if (rule.group != group || (forRoom && rule.inRooms == CustomGameRules::InRooms::Hidden))
				continue;
			if (!all && group != Group::Match && !setup.ruleNonStandard(rule, forRoom) && !setup.ruleChanged(rule, forRoom))
			{
				++hidden;
				continue;
			}
			rows.push_back(ruleRow(rule, p, all && !narrow, changed));
		}
		if (rows.size() > 1)
			groups.push_back(fe::column(std::move(rows), {p.pt(6)}));
	}
	// Groups stack with more space between them than between rows.
	auto stackGroups = [p](std::vector<Element> blocks) { return fe::column(std::move(blocks), {p.pt(18)}); };
	std::vector<Element> body;
	if (!setup.prestige && setup.peacefulMode && setup.suddenDeathMinutes == 0 && setup.winProbabilityPermille == 0)
		body.push_back(warning(tr("This match cannot end. Turn on prestige victory or set a time limit."), p, theme()));
	else if (setup.suddenDeathMinutes == 30)
		body.push_back(warning(tr("Prestige usually appears after 13 to 28 minutes, so a 30-minute limit often ends in a tie."), p, theme()));
	if (!setup.random && std::any_of(base.values.begin(), base.values.end(), [](const auto &v) { return v.first->affectsMap; }))
		body.push_back(fe::hint(tr("Premade maps retain their authored starting units.")));
	if (all && !groupFilter)
		// Match and Economy at the left, Start and Combat at the right, when two columns fit.
		body.push_back(fe::adaptive(
			[groups, stackGroups, p](const fe::LayoutContext &, fe::Size available) -> Element
			{
				if (available.w < 2 * p.textPt(460) || groups.size() < 2)
					return stackGroups(groups);
				std::vector<Element> left, right;
				for (std::size_t i = 0; i < groups.size(); ++i)
					(i % 2 ? right : left).push_back(groups[i]);
				return fe::row({fe::expanded(stackGroups(left)), fe::expanded(stackGroups(right))}, {p.pt(24), fe::CrossAlign::Start});
			}));
	else
		body.push_back(stackGroups(std::move(groups)));
	if (!all && hidden > 0)
		body.push_back(fe::row({fe::expanded(fe::hint(FormattableString(tr("%0 more rules are at their Standard values.")).arg(hidden))),
								fe::button("rules/all", tr("Show all rules"), [this] { setRulesView(RulesView::All); },
										   {.icon = rowIcon(p, fe::UIIcon::AllRules)})},
							   {p.pt(8), fe::CrossAlign::Center}));
	auto rulesList = [&body, &p] { return fe::scroll("lobby/rules", fe::column(body, {p.pt(8)})); };

	auto resetAll = [&]
	{
		fe::ButtonOptions options;
		options.flat = !p.touch;
		options.icon = fe::uiIcon(fe::UIIcon::Reset);
		return fe::button("rules/reset", FormattableString(tr("Reset to %0")).arg(fe::tr(base.name)),
						  [this] { selectRuleset(setup.rulesetId); }, options);
	};
	auto setView = [this](int v) { setRulesView(v == 0 ? RulesView::Summary : RulesView::All); };
	const auto views = localized({"Summary", "All rules"});
	const std::vector<fe::IconRef> viewIcons{rowIcon(p, fe::UIIcon::Summary), rowIcon(p, fe::UIIcon::AllRules)};

	if (rail)
	{
		std::vector<Element> cards{fe::caption(tr("Ruleset"))};
		for (const auto &ruleset : catalog.rulesets)
			cards.push_back(rulesetCard("ruleset/" + ruleset.id, ruleset, ruleset.id == base.id, false,
										[this, id = ruleset.id] { selectRuleset(id); }, p));
		auto header = fe::row({fe::expanded(fe::heading(setup.rulesetTitle(forRoom))), changed ? resetAll() : nullptr,
							   fe::width(p.textPt(240) + p.pt(52), fe::segments("rules/view", views, int(rulesView), setView, {}, viewIcons))},
							  {p.pt(10), fe::CrossAlign::Center});
		// Summary rows stay near their labels instead of spanning the whole window.
		Element list = rulesList();
		Element rules = all ? list
							: fe::adaptive([list, p](const fe::LayoutContext &, fe::Size available)
										   { return fe::row({fe::width(std::min(available.w, p.textPt(760)), list), fe::expandedSpacer()},
															{0, fe::CrossAlign::Stretch}); });
		return fe::row({fe::width(p.textPt(250), fe::scroll("rules/rulesets", fe::column(std::move(cards), {p.pt(6)}))),
						fe::expanded(fe::column({header, fe::expanded(rules)}, {p.pt(8)}))},
					   {p.pt(16), fe::CrossAlign::Stretch});
	}

	std::vector<Element> controls{fe::caption(tr("Ruleset")),
								  rulesetCard("rules/ruleset", base, false, true, [this] { chooseRuleset(); }, p)};
	if (changed)
		controls.push_back(fe::row({fe::expanded(fe::caption(setup.rulesetTitle(forRoom))), resetAll()}, {p.pt(8), fe::CrossAlign::Center}));
	Element groupChoice;
	if (groupFilter)
	{
		std::vector<std::string> names;
		fe::ChoiceOptions groupOptions;
		for (Group group : CustomGameRules::groups)
		{
			names.push_back(tr(CustomGameRules::groupLabel(group)));
			groupOptions.icons.push_back(fe::uiIcon(groupIcon(group)));
		}
		groupChoice = fe::choice("rules/group", names, int(rulesGroup),
								 [this](int g)
								 {
									 rulesGroup = CustomGameRules::groups[std::size_t(g)];
									 invalidate();
								 },
								 groupOptions);
	}
	if (sidePanel)
	{
		// Short landscape phones: the ruleset and view at the left, the rules beside them. The
		// view is a menu here; two segments would wrap in the narrow pane.
		fe::ChoiceOptions viewOptions;
		viewOptions.icons = viewIcons;
		controls.push_back(fe::choice("rules/view", views, int(rulesView), setView, viewOptions));
		controls.push_back(groupChoice);
		const int side = std::min(p.textPt(230), p.safe.w * 2 / 5);
		return fe::row({fe::width(side, fe::scroll("rules/controls", fe::column(std::move(controls), {p.pt(6)}))), fe::expanded(rulesList())},
					   {p.pt(12), fe::CrossAlign::Stretch});
	}
	auto viewSegments = fe::segments("rules/view", views, int(rulesView), setView, {}, viewIcons);
	// The group menu shares the view's row when both fit, else goes under it.
	if (groupChoice && p.safe.w < p.textPt(480))
	{
		controls.push_back(viewSegments);
		controls.push_back(groupChoice);
	}
	else
		controls.push_back(fe::row({fe::expanded(viewSegments), groupChoice ? fe::width(p.textPt(140), groupChoice) : nullptr},
								   {p.pt(8), fe::CrossAlign::Center}));
	// A short window cannot spare a fixed header: the ruleset scrolls away with the rules.
	if (p.safe.h < p.pt(640))
	{
		for (auto &part : body)
			controls.push_back(std::move(part));
		return fe::scroll("lobby/rules", fe::column(std::move(controls), {p.pt(8)}));
	}
	controls.push_back(fe::expanded(rulesList()));
	return fe::column(std::move(controls), {p.pt(6)});
}

std::vector<std::string> CustomGameScreen::aiChoices() const
{
	std::vector<std::string> names;
	for (int id : AINames::selectionOrder())
		names.push_back(AINames::getAISelectorText(id));
	if (!forRoom && aiLibrary)
		for (const auto &entry : aiLibrary->entries())
			names.push_back(entry.metadata.name + " · JavaScript #" + entry.id);
	return names;
}
std::string CustomGameScreen::aiChoicesIdentity() const
{
	std::string catalog = forRoom ? "room" : "local";
	for (const int id : AINames::selectionOrder())
		catalog += ":" + std::to_string(id);
	// The registry checkpoint carries stable IDs, ordered entries, source paths
	// with their revisions, and downloaded package provenance. Names alone do
	// not bind the meaning of an index when a strategy is replaced in place.
	if (!forRoom && aiLibrary)
		catalog += "\n" + aiLibrary->checkpoint();
	return Online::Sha256::hex(catalog);
}
int CustomGameScreen::aiSelection(int colony) const
{
	const auto &c = setup.colonies[colony];
	if (c.ai != AI::JAVASCRIPT)
		return AINames::selectionIndex(c.ai);
	if (!forRoom && aiLibrary)
		for (std::size_t i = 0; i < aiLibrary->entries().size(); ++i)
			if (aiLibrary->entries()[i].id == c.aiLibraryId)
				return int(AINames::selectionOrder().size() + i);
	return -1;
}
void CustomGameScreen::selectAI(int colony, int selection)
{
	if (selection < 0)
		return;
	auto &c = setup.colonies[colony];
	const auto builtin = AINames::selectionOrder().size();
	if (std::size_t(selection) < builtin)
	{
		c.ai = AI::ImplementationID(AINames::selectionOrder()[selection]);
		c.aiLibraryId.clear();
	}
	else if (!forRoom && aiLibrary &&
			 std::size_t(selection) - builtin < aiLibrary->entries().size())
	{
		c.ai = AI::JAVASCRIPT;
		c.aiLibraryId = aiLibrary->entries()[selection - builtin].id;
	}
	frozenAIs.clear();
}
int CustomGameScreen::commonAISelection() const
{
	int selected = -2;
	for (int i = 0; i < setup.capacity; ++i)
	{
		const auto controller = setup.colonies[i].controller;
		if (controller != CustomGameSetup::Computer && controller != CustomGameSetup::Shared)
			continue;
		const int next = aiSelection(i);
		if (selected == -2)
			selected = next;
		else if (selected != next)
			return -1;
	}
	return selected;
}
void CustomGameScreen::selectAIForComputers(int selection)
{
	if (selection < 0 || std::size_t(selection) >= aiChoices().size())
		return;
	for (int i = 0; i < setup.capacity; ++i)
	{
		const auto controller = setup.colonies[i].controller;
		if (controller == CustomGameSetup::Computer || controller == CustomGameSetup::Shared)
			selectAI(i, selection);
	}
	invalidate();
}
std::string CustomGameScreen::aiLabel(int colony) const
{
	const auto &c = setup.colonies[colony];
	if (c.ai != AI::JAVASCRIPT)
		return AINames::getAIText(c.ai);
	try
	{
		if (aiLibrary)
			return aiLibrary->get(c.aiLibraryId).metadata.name;
	}
	catch (...)
	{
	}
	return tr("Missing custom AI");
}
void CustomGameScreen::freezeAIs()
{
	bool selected = false;
	for (int i = 0; i < setup.capacity; ++i)
		selected |= (setup.colonies[i].controller == CustomGameSetup::Computer ||
			setup.colonies[i].controller == CustomGameSetup::Shared) &&
			setup.colonies[i].ai == AI::JAVASCRIPT;
	if (!selected)
	{
		frozenAIs.clear();
		return;
	}
	if (!aiLibrary)
	{
		aiStorage = Online::makeUserDirectoryStorage();
		aiLibrary = std::make_unique<Script::Library>(*aiStorage);
	}
	std::map<std::string, std::string> sources;
	for (int i = 0; i < setup.capacity; ++i)
	{
		const auto &c = setup.colonies[i];
		if ((c.controller == CustomGameSetup::Computer ||
			 c.controller == CustomGameSetup::Shared) &&
			c.ai == AI::JAVASCRIPT && !sources.contains(c.aiLibraryId))
			sources.emplace(c.aiLibraryId, aiLibrary->configuration(c.aiLibraryId));
	}
	frozenAIs = std::move(sources);
}
