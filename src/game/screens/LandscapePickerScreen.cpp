#include "ui/DiagnosticText.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/LibraryText.h"
#include "LandscapePickerScreen.h"
#include <StringTable.h>
#include <Toolkit.h>

namespace fe = Glob2UI;
using fe::Element;
using fe::Presentation;

namespace
{
std::string tr(const std::string &s)
{
	return Toolkit::getStringTable()->getString("[" + s + "]");
}
} // namespace

LandscapePickerScreen::LandscapePickerScreen(const std::string &title, std::vector<Entry> entries, int selected)
	: title(title), gallery(*this, std::move(entries), selected)
{
	gallery.onConfirm = [this] { endExecute(gallery.selection()); };
}

LandscapePickerScreen::~LandscapePickerScreen() = default;

Element LandscapePickerScreen::build(const Presentation &p)
{
	const bool compact = p.compact() || p.safe.w < p.pt(800);
	LandscapeGallery::Layout layout;
	layout.compact = compact;
	// Narrow screens scroll the controls away with the grid instead of squeezing it.
	layout.headerScrolls = compact;
	layout.intro = fe::paragraph(Glob2UI::libraryText("Each landscape is shown as a real map at the size and colony count below, which you can change here. "
													  "Use one to play the map shown."),
								 {fe::FontRole::Support});
	const int selected = gallery.selection();
	const bool valid = selected >= 0 && selected < int(gallery.size());
	const bool ready = valid && gallery.chosenSeed().has_value();
	const std::string useLabel = tr("Use") + (valid && !compact ? " " + gallery.entry(selected).name : "");
	// Why Use is unavailable, for inspection: it waits for the shown map of the selection.
	std::string useBlocked;
	if (!valid)
		useBlocked = "Choose a landscape first";
	else if (!ready)
		useBlocked = gallery.selectionFailed()
						 ? "The selected landscape has no map to use (its preview failed); choose "
						   "another or Regenerate all"
						 : "The selected landscape's map is still generating; wait until landscape/use "
						   "is enabled (ui_wait {key: \"landscape/use\", enabled: true})";
	Element actionRow;
	if (compact)
	{
		// Narrow screens keep Back and Use reachable and fold the sheet-wide actions into a menu.
		fe::ChoiceOptions more;
		more.compactLabel = tr("More");
		auto menu = fe::choice("landscape/more", {tr("Regenerate all"), tr("Randomize parameters"), tr("Reset to defaults")}, -1,
							   [this](int index)
							   {
								   if (index == 0)
									   gallery.regenerate();
								   else if (index == 1)
									   randomizeParameters();
								   else
									   resetParameters();
							   },
							   more);
		actionRow =
			fe::row({fe::compactButton("landscape/back", tr("Back"), fe::UIIcon::Back,
									   [this] { endExecute(CANCEL); }, p,
									   {false, false, true, false, false, false, SDLK_ESCAPE}),
					 fe::expanded(menu),
					 fe::expanded(fe::button("landscape/use", useLabel, [this] { confirm(); },
											 {.primary = true, .enabled = ready, .disabledReason = useBlocked}))},
					{p.pt(6), fe::CrossAlign::Stretch});
	}
	else
		actionRow = fe::actions({{"landscape/back", tr("Back"), [this] { endExecute(CANCEL); }, false, SDLK_ESCAPE},
								 {"landscape/regenerate", tr("Regenerate all"), [this] { gallery.regenerate(); }},
								 {"landscape/randomize", tr("Randomize parameters"), [this] { randomizeParameters(); }},
								 {"landscape/reset", tr("Reset to defaults"), [this] { resetParameters(); }},
								 {"landscape/use", useLabel, [this] { confirm(); }, true, SDLK_UNKNOWN, ready, {}, useBlocked}},
								p);
	fe::CardOptions cardOptions;
	cardOptions.padding = p.pt(compact ? 10 : 16);
	return fe::center(fe::maxWidth(p.pt(1120), fe::card(fe::column({fe::heading(title), fe::expanded(gallery.build(p, std::move(layout))), fe::divider(), actionRow}, {p.pt(8)}), cardOptions)));
}
