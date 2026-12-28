#include <BuildFeatures.h>
#include "ui/DiagnosticText.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "CustomGameRules.h"
#include "OnlineHandoff.h"
#include "MapCache.h"
#include "CustomGameSetup.h"
#include "LandscapeGallery.h"
#include "ScriptLibrary.h"
#include "MapHeader.h"
#include "StartQuality.h"
#include "ui/FrontendUI.h"
#include <ScreenStack.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
class LandscapePickerScreen;
class LandscapePreviewer;
class LobbyMapPreview;

// A titled list of choices with a description for the selected one (AI profiles).
class CustomGameChoiceScreen : public Glob2UI::Screen
{
	friend struct CustomGameSetupHarness;
	std::string title;
	std::vector<std::string> choices;
	int selected;
	bool profiles;
	std::vector<bool> enabled;

  public:
	const char *recordingId() const override { return "custom_game_choice"; }
	CustomGameChoiceScreen(const std::string &, const std::vector<std::string> &, int, bool, const std::vector<bool> &);
	Glob2UI::Element build(const Glob2UI::Presentation &presentation) override;
	void choose(int index) { selected = index; invalidate(); }
	void use() { endExecute(selected); }

  protected:
	void onEscape() override { endExecute(-2); }
};

// The rulesets (data/rulesets.json) as a list of name-and-description cards, for layouts
// too narrow to show them beside the rules. Ends with the chosen ruleset's catalog index.
class RulesetChoiceScreen : public Glob2UI::Screen
{
	friend struct CustomGameSetupHarness;
	std::string selected;
	bool revealed = false;

  public:
	explicit RulesetChoiceScreen(std::string selected) : selected(std::move(selected)) {}
	Glob2UI::Element build(const Glob2UI::Presentation &presentation) override;
	void onTimer(Uint32 tick) override;

  protected:
	void onEscape() override { endExecute(-2); }
};

class CustomGameScreen : public Glob2UI::Screen
{
  public:
	const char *recordingId() const override { return "custom_game"; }
	enum
	{
		OK = 1,
		CANCEL = 2
	};
	explicit CustomGameScreen(GAGGUI::ScreenStack &screens);
	~CustomGameScreen() override;
	Glob2UI::Element build(const Glob2UI::Presentation &presentation) override;
	void onTimer(Uint32 tick) override;
	MapHeader &getMapHeader() { return mapHeader; }
	GameHeader &getGameHeader();
	int getSelectedColor(int) { return setup.humanColony().value_or(0); }
	// A premade map's file path; empty for a generated map (see generatedSnapshot).
	const std::string &sourceFile() const { return source; }
	// Hands over the generated map's serialized bytes (null for a premade map),
	// which the loader reads directly instead of this screen ever holding them.
	std::shared_ptr<std::string> releaseSnapshot();
	void loadCatalogMap(const Online::MapPlayRequest &request);
	void launchFailed()
	{
		message = Glob2UI::bulgarianErrorLocale() ? Glob2UI::nativeSurfaceText("[Could not launch this map. Your setup is retained; try again.]", "Could not launch this map. Your setup is retained; try again.") : "Could not launch this map. Your setup is retained; try again.";
		invalidate();
	}
	int selectedSpeed() const { return setup.speed; }
	// Room setup (RoomScreen): edit an online room's map and rules with this screen.
	// Start becomes "Use in room" and ends with OK without generating or launching;
	// the room's server generates the map.
	void useForRoom(const CustomGameSetup &draft, int tab);
	bool roomMode() const { return forRoom; }
	const CustomGameSetup &draft() const { return setup; }
	// Semantic entry points shared with the harnesses.
	void selectTab(int tab);
	int tab() const { return currentTab; }
	void launch();
	// Game Rules tab: the Match rules and anything changed, or every rule.
	enum class RulesView
	{
		Summary,
		All
	};
	// Start from a ruleset, switch the view, or open the ruleset list narrow layouts use.
	void selectRuleset(const std::string &id);
	void setRulesView(RulesView view);
	void chooseRuleset();
	// The Customize page: a random map's own parameters beside the map they produce, in place
	// of the tabs until Done (keep) or Cancel (put back what it opened with).
	void customize();
	void finishCustomize(bool keep);
	bool customizeOpen() const { return customizing; }

  protected:
	void onEscape() override { customizing ? finishCustomize(false) : endExecute(CANCEL); }
	void onEvent(const SDL_Event &event) override;
	bool interceptEvent(const SDL_Event &event) override;

  private:
	friend struct MapPreviewHarness;
	friend struct MobileGallerySetup;
	friend struct CustomGameSetupHarness;
	GAGGUI::ScreenStack &screens;
	CustomGameSetup setup;
#if GLOB2_HAS_ONLINE
	std::unique_ptr<Online::MapCache::Download> catalogDownload;
#endif
	std::optional<Online::MapPlayRequest> catalogRequest;
	void beginCatalogDownload();
	MapHeader mapHeader;
	GameHeader gameHeader;
	Glob2UI::DiagnosticText validationError, mapDownloadError;
	std::string username, source, message;
	std::unique_ptr<Online::OnlineStorage> aiStorage;
	std::unique_ptr<Script::Library> aiLibrary;
	std::map<std::string, std::string> frozenAIs;
	std::vector<std::string> aiChoices() const;
	std::string aiChoicesIdentity() const;
	int aiSelection(int colony) const;
	void selectAI(int colony, int selection);
	int commonAISelection() const; // -2: no active computer colony; -1: mixed.
	void selectAIForComputers(int selection);
	std::string aiLabel(int colony) const;
	void freezeAIs();
	// Serialized bytes of the last successfully generated map (see generateMap()), read
	// directly by the loader instead of round-tripping through a temporary file.
	std::shared_ptr<std::string> generatedSnapshot;
	std::string lastSavedPreferences;
	Uint32 preferencesRetryAt = 0;
	void savePreferences();
	unsigned previewRevision = ~0u;
	bool previewPending = false;
	Uint32 previewDue = 0;
	// A seed the landscape picker showed a map for: the next preview reproduces that map.
	std::optional<std::uint32_t> chosenSeed;
	// How good a start each colony got on the map in the preview, as GenerationService scored
	// it; measured only while the preview is a generated map.
	MapGeneration::StartQualityReport quality;
	// Random parameters (see randomizeParameters): draws still allowed when the world refuses a
	// set, so the preview keeps redrawing until it shows a map.
	int randomAttempts = 0;
	static constexpr int kRandomAttempts = 6;
	// The preview's candidate rolls run on the previewer's workers; the best-scoring one is then
	// rolled again on this thread for the snapshot. candidateRevision is the draft they were
	// rolled for, so an edit made meanwhile discards them.
	std::unique_ptr<LandscapePreviewer> candidates;
	unsigned candidateRevision = 0;
	void startCandidates();
	bool collectCandidates();
	void finishPreview();
	bool previewBusy() const { return previewPending || candidates != nullptr; }
	bool validMap = false, userMaps = false;
	bool separateMapLibraries = true;
	int currentTab = 0;
	bool forRoom = false;
	std::unique_ptr<LobbyMapPreview> preview;
	std::vector<std::string> mapPaths, mapNames;
	std::string librarySelection[2];
	bool expanded[3] = {false, false, false};
	Glob2UI::Element mapTab(const Glob2UI::Presentation &p, bool narrow);
	Glob2UI::Element customizePage(const Glob2UI::Presentation &p, bool narrow);
	Glob2UI::Element framed(const Glob2UI::Presentation &p, Glob2UI::Element panel) const;
	std::vector<Glob2UI::Element> previewPane(const Glob2UI::Presentation &p, int previewSize, bool withHeading);
	Glob2UI::Element rerollButton();
	Glob2UI::Element sharedControls(const Glob2UI::Presentation &p);
	std::vector<Glob2UI::Element> parameterControls(int section);
	void parameterChanged();
	bool customizing = false;
	GenerationRequest customizeGenerator;
	int customizeCapacity = 0;
	std::optional<std::uint32_t> customizeSeed;
	decltype(CustomGameSetup::mapRevision) customizeRevision = 0;
	// The landscape gallery shown in the Map tab on wide layouts (see ensureGallery), the
	// generator method behind each of its entries, the entry whose map the lobby last took
	// over, and the selection being waited on.
	std::unique_ptr<LandscapeGallery> gallery;
	std::vector<int> galleryMethods;
	int galleryApplied = 0, gallerySelection = 0;
	Uint32 gallerySelectedAt = 0;
	bool galleryShown = false;
	void ensureGallery();
	void syncGallery(Uint32 tick);
	std::vector<LandscapeGallery::Entry> galleryEntries(std::vector<int> &methods, int &selected) const;
	void takeSharedSettings(int wDec, int hDec, int teams);
	Glob2UI::Element playersTab(const Glob2UI::Presentation &p, bool narrow);
	// One colony's identity, controller, AI and team controls, built fresh for
	// whichever arrangement the offered width allows.
	struct ColonyFields
	{
		Glob2UI::Element identity, controller, ai, team;
	};
	ColonyFields colonyFields(int colony, const Glob2UI::Presentation &p, const std::string &catalogIdentity = {});
	// Game Rules tab view state, and the one group a narrow layout shows in All rules.
	RulesView rulesView = RulesView::Summary;
	CustomGameRules::Group rulesGroup = CustomGameRules::Group::Match;
	Glob2UI::Element rulesTab(const Glob2UI::Presentation &p, bool narrow);
	// One rule's label, control, notes and reset. `help` adds its description; `resetColumn`
	// keeps room for a reset button so every row's control lines up.
	Glob2UI::Element ruleRow(const CustomGameRules::Rule &rule, const Glob2UI::Presentation &p, bool help, bool resetColumn);
	void setRuleValue(const CustomGameRules::Rule &rule, int value);
	void setMapMode(bool random);
	void showAIProfile(int colony);
	void listMaps();
	bool loadMap(const std::string &path);
	bool generateMap();
	std::vector<std::pair<int, GenerationRequest>> landscapeEntries() const;
	LandscapePickerScreen *chooseLandscape();
	void applyLandscape(int method, std::optional<std::uint32_t> seed, const GenerationRequest *shown = nullptr);
	void resetParameters();
	void repeatCurrentMap();
	void randomizeParameters();
	bool drawRandomParameters();
	void showStartQuality();
	// Discard the current preview and schedule a new one after the edit settles.
	void invalidatePreview();
	std::string colonyLabel(int) const;
	// The shape of the teams as the Teams choice names it ("2 vs 2", "Red vs all").
	std::string teamsLabel(const TeamLayout::Layout &) const;
};
