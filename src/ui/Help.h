// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <ui/TooltipText.h>
#include <StringTable.h>
#include <Toolkit.h>

namespace Glob2UI
{
// Topics belong to the feature defining the control. A mod or optional
// setting may have no catalog entry, in which case keep its ordinary hint.
inline GAGGUI::ui::Tooltip tooltip(const std::string &topic)
{
	auto *strings = GAGCore::Toolkit::getStringTable();
	const auto prefix = "[help " + topic;
	const auto summary = prefix + " summary]";
	if (!strings || !strings->doesStringExist(summary)) return {};
	return {strings->getString(summary), strings->getString(prefix + " details]")};
}

inline void setHelp(auto &options, const std::string &topic)
{
	auto tip = tooltip(topic);
	if (tip.summary.empty()) return;
	options.tooltip = std::move(tip.summary);
	options.tooltipDetails = std::move(tip.details);
}
}
