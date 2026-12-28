// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "GenerationRequest.h"
#include "ui/FrontendUI.h"
#include "LandscapePreviewer.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

/// Every landscape as a freshly generated map, for picking one by sight: the filter row, the
/// grid of cards and the background previews behind them. It is a component, not a screen: the
/// full-window LandscapePickerScreen and the custom game lobby's Map tab both show one, each
/// inside its own layout, and forward their timer and events to it. Entries are a localized
/// name and the request to preview. Indices handed out (selection(), unavailableEntries()) are
/// always in the constructor's order; sorting and tag filtering only change which entries are
/// visible and in what order they are drawn, so a caller's mapping from index back to its own
/// data (a generator method, say) stays valid however the grid was browsed.
class LandscapeGallery
{
	friend struct CustomGameSetupHarness;
	friend struct MobileGallerySetup;

  public:
	struct Entry
	{
		std::string name;
		GenerationRequest request;
		// The generator this entry previews, for the tag filter row and the live compatibility
		// check against the gallery's own size/colony count; -1 if the caller has none (the entry
		// is then never filtered out and never shown disabled).
		int method = -1;
		// This entry's generator's catalog tags (GeneratorDefinition::tags), for the filter row.
		std::vector<std::string> tags;
	};
	/// How the owner wants the gallery laid out inside its own page.
	struct Layout
	{
		// Smaller cards, for a narrow screen or a pane beside other content.
		bool compact = false;
		// The filters scroll away with the grid instead of staying above it. They also do so
		// whenever there are too many filter categories for a fixed header.
		bool headerScrolls = false;
		// Width, height and colony count dropdowns in the filter row. An owner that shows these
		// shared settings itself leaves them out and calls setShared() when they change.
		bool sharedControls = true;
		// Shown above the filters (a line of explanation), or null.
		Glob2UI::Element intro;
	};
	/// `owner` supplies the host the cards live in and is invalidated when the gallery changes.
	LandscapeGallery(GAGGUI::ui::UIScreen &owner, std::vector<Entry> entries, int selected);
	~LandscapeGallery();
	/// The filters and the scrolling grid of cards.
	Glob2UI::Element build(const Glob2UI::Presentation &presentation, Layout layout);
	/// The owner's onTimer, onEvent and interceptEvent, forwarded while the gallery is shown.
	void onTimer(Uint32 tick);
	void onEvent(const SDL_Event &event);
	bool interceptEvent(const SDL_Event &event);
	/// Called when the selected card is activated again (a second tap, or Return on a card)
	/// while its map is ready. Unset, activation does nothing and Return is left to the owner.
	std::function<void()> onConfirm;
	/// Called after a card's "Switch to ..." fix changed the shared settings.
	std::function<void()> onSharedChanged;
	/// Arrow keys move the selection even when nothing has focus (a page that is all gallery).
	bool keysWithoutFocus = true;

	/// Selects entries[index] and reveals its card.
	void select(int index);
	/// Runs onConfirm once the selection's preview is ready.
	void confirm();
	int selection() const { return selected; }
	std::size_t size() const { return entries.size(); }
	const Entry &entry(int index) const { return entries[std::size_t(index)]; }
	/// The seed behind the preview shown for the selection, once that preview is ready.
	std::optional<std::uint32_t> chosenSeed() const;
	/// Whether the selection's preview ended without a map (so chosenSeed() will stay empty).
	bool selectionFailed() const;
	/// The request the selection's preview was rolled with (see randomizeParameters).
	GenerationRequest chosenRequest() const;
	/// Draws every landscape's own controls at random (GenerationRequest::randomizeControls) and
	/// rolls them all again. A random set the world then refuses is drawn again, up to
	/// kRandomDraws times per landscape, so the grid fills with maps that exist.
	void randomizeParameters();
	/// Puts every landscape back on its registered controls, at the gallery's size and colony
	/// count, and rolls them all again (the way back from randomizeParameters).
	void resetParameters();
	/// Rolls every landscape again with fresh seeds.
	void regenerate() { previewer.regenerate(); }
	static constexpr int kRandomDraws = 6;
	/// Includes off-screen slots, which cooperative hosts defer until browsed.
	bool busy() const { return previewer.busy(); }
	bool presentationSettled() const;
	/// The shared width/height (tile exponents) and colony count every entry is currently shown
	/// at - uniform across entries by construction and kept uniform by setShared().
	int sharedWDec() const { return entries.empty() ? 0 : entries.front().request.wDec; }
	int sharedHDec() const { return entries.empty() ? 0 : entries.front().request.hDec; }
	int sharedTeams() const { return entries.empty() ? 0 : entries.front().request.nbTeams; }
	/// Sets one shared control (width/height/teams, from GenerationRequest::sharedControls) to
	/// `value` on every entry, then rerolls every visible preview immediately at the new size or
	/// colony count and recomputes which generators are still compatible with it. FEEDBACK
	/// 2026-09-17: the point is instant comparison across the whole grid of how every landscape
	/// responds, not editing one map's parameters in isolation.
	void setShared(const GeneratorControl &control, int value);
	/// Sets several shared controls at once (by GeneratorControl::id), then rerolls and
	/// rechecks the grid a single time, as setShared does for one.
	void setShared(const std::vector<std::pair<std::string, int>> &changes);
	/// Entries the active filters keep but that cannot generate at the gallery's size and colony
	/// count, sorted by name. They are drawn after the grid in a group that starts collapsed,
	/// so the browsable grid holds only real maps while every landscape stays discoverable.
	const std::vector<int> &unavailableEntries() const { return unavailable; }
	bool unavailableShown() const { return showUnavailable; }
	void setUnavailableShown(bool shown);
	/// The nearest shared settings (colony count alone, or a square size) at which entries[index]
	/// would generate, as (control id, value) pairs and a button label; nullopt when it already can,
	/// or no shared setting makes it valid.
	struct SettingsFix
	{
		std::vector<std::pair<std::string, int>> changes;
		std::string label;
	};
	const std::optional<SettingsFix> &settingsFix(int index) const { return fixes[std::size_t(index)]; }
	/// Applies settingsFix(index) and selects that entry.
	void applySettingsFix(int index);

  private:
	struct Tile
	{
		LandscapePreviewer::Preview preview;
		// Gallery-owned preview (see previews), retained while its replacement rolls.
		MapPreview *widget = nullptr;
		unsigned revision = ~0u;
	};
	GAGGUI::ui::UIScreen &owner;
	std::vector<std::unique_ptr<MapPreview>> previews;
	static std::vector<GenerationRequest> requestsOf(const std::vector<Entry> &);
	Glob2UI::Element tile(int index, const Glob2UI::Presentation &presentation, bool compact);
	std::optional<SettingsFix> nearestFix(const GenerationRequest &request) const;
	void refresh();
	void updatePreviewPriority();
	/// Whether entries[index] matches every active filter except filterCategories[skip] (skip < 0
	/// checks all of them) - the faceted-search rule that keeps a category's own dropdown, and
	/// `rebuild`'s final list, from ever offering a choice that empties the results: a category's
	/// options are drawn only from what the OTHER active filters still allow.
	bool matchesFilters(int index, int skip) const;
	/// Refills `incompatible` from a fresh validateGenerationRequest per entry, against each
	/// entry's own (shared, per setShared) size and colony count.
	void recomputeIncompatible();
	/// Recomputes `visible`: entries[] indices filtered by the active tag choices and sorted
	/// by localized display name. Called at construction and after filter or shared-control edits.
	void rebuild();
	std::vector<Entry> entries;
	std::vector<Tile> tiles;
	/// Per entry, random draws still allowed after a refused set (0 when the parameters are the
	/// entry's own or the draws are spent).
	std::vector<int> redraws;
	/// entries[] indices shown in the main grid: filtered, able to generate at the gallery's
	/// settings, and sorted by localized display name.
	std::vector<int> visible;
	/// Filtered entries that cannot generate at the gallery's settings (see unavailableEntries).
	std::vector<int> unavailable;
	bool showUnavailable = false;
	/// Parallel to entries[]: settingsFix() for each, refilled with incompatible[].
	std::vector<std::optional<SettingsFix>> fixes;
	/// Parallel to entries[]: the live reason this entry cannot generate at the gallery's size and
	/// colony count, or empty when it can. Recomputed at construction and by setShared() whenever
	/// that size or count changes; a validateGenerationRequest check, so it costs no worker time.
	std::vector<std::string> incompatibleText;
	std::vector<std::string> incompatible;
	/// Every tag category present across entries[]'s own tags (each generator's own
	/// GeneratorDefinition::tags, carried in by the caller), fixed at construction in a stable
	/// order, and one chosen filter value per category (empty meaning "Any" - no filter on that
	/// category), parallel to it.
	std::vector<std::string> filterCategories;
	std::vector<std::string> filters;
	int selected, columns = 1;
	bool reveal = true;
	bool layoutReady = false;
	int priorityOffset = 0;
	Uint32 nextPreviewTick = 0;
	std::vector<std::size_t> priorityOrder;
	std::vector<std::size_t> viewportSlots;
	LandscapePreviewer previewer;
};
