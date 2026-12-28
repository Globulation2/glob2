#include "ui/DiagnosticText.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "LandscapeGallery.h"

/// A full-window modal around a LandscapeGallery: every landscape as a freshly generated map,
/// for picking one by sight. execute() returns the chosen entry's index, CANCEL, or
/// QUIT_APPLICATION; chosenSeed() then reproduces the map that was shown for it, and
/// chosenRequest() carries the parameters it was rolled with - the entry's own, or a random set
/// when "Randomize parameters" was used, so the caller can take over exactly what was shown.
/// The returned index is always in the constructor's order (see LandscapeGallery).
class LandscapePickerScreen : public Glob2UI::Screen
{
	friend struct CustomGameSetupHarness;
	friend struct MobileGallerySetup;

  public:
	const char *recordingId() const override { return "landscape_picker"; }
	enum
	{
		CANCEL = -2
	};
	using Entry = LandscapeGallery::Entry;
	using SettingsFix = LandscapeGallery::SettingsFix;
	LandscapePickerScreen(const std::string &title, std::vector<Entry> entries, int selected);
	~LandscapePickerScreen() override;
	Glob2UI::Element build(const Glob2UI::Presentation &presentation) override;
	void onTimer(Uint32 tick) override { gallery.onTimer(tick); }
	void select(int index) { gallery.select(index); }
	/// Finishes with the selection once its preview is ready.
	void confirm() { gallery.confirm(); }
	int selection() const { return gallery.selection(); }
	std::optional<std::uint32_t> chosenSeed() const { return gallery.chosenSeed(); }
	GenerationRequest chosenRequest() const { return gallery.chosenRequest(); }
	void randomizeParameters() { gallery.randomizeParameters(); }
	void resetParameters() { gallery.resetParameters(); }
	static constexpr int kRandomDraws = LandscapeGallery::kRandomDraws;
	bool busy() const { return gallery.busy(); }
	bool presentationSettled() const { return gallery.presentationSettled(); }
	/// The shared size and colony count the sheet ended on. A caller reads these back after
	/// execute() returns, on any exit, and applies them to its own setup: the sheet is a live
	/// view onto shared lobby settings.
	int sharedWDec() const { return gallery.sharedWDec(); }
	int sharedHDec() const { return gallery.sharedHDec(); }
	int sharedTeams() const { return gallery.sharedTeams(); }
	void setShared(const GeneratorControl &control, int value) { gallery.setShared(control, value); }
	void setShared(const std::vector<std::pair<std::string, int>> &changes) { gallery.setShared(changes); }
	const std::vector<int> &unavailableEntries() const { return gallery.unavailableEntries(); }
	bool unavailableShown() const { return gallery.unavailableShown(); }
	void setUnavailableShown(bool shown) { gallery.setUnavailableShown(shown); }
	const std::optional<SettingsFix> &settingsFix(int index) const { return gallery.settingsFix(index); }
	void applySettingsFix(int index) { gallery.applySettingsFix(index); }

  protected:
	void onEscape() override { endExecute(CANCEL); }
	void onEvent(const SDL_Event &event) override { gallery.onEvent(event); }
	bool interceptEvent(const SDL_Event &event) override { return gallery.interceptEvent(event); }

  private:
	std::string title;
	LandscapeGallery gallery;
};
