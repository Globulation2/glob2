// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "stats/MetricCatalog.h"
#include <GAGColor.h>
namespace GAGCore { class DrawableSurface; }
#include <string>
#include <vector>


//! Team statistics charts shared by the end-of-game results and the in-match
//! statistics sheet. What is drawn comes from the metric catalog
//! (stats/MetricCatalog.h): lines for levels and rates, one stacked panel per
//! team for metrics shown split into bands.
class TeamStatChart
{
  public:
	struct Team
	{
		int team = 0;
		GAGCore::Color color;
		std::string name;
	};
	struct Options
	{
		const Stats::Metric *metric = nullptr;
		Stats::View view;
		std::vector<Team> teams; //!< Teams drawn, in legend order.
		int highlighted = -1;	 //!< Team number drawn heavier, the others dimmed.
		int hoverX = -1, hoverY = -1; //!< Chart-local point whose values are read out.
	};
	//! Paints the chart for `options.metric` into the rectangle, on the dark plot
	//! background its colours are chosen for (`background`, which the caller fills).
	//! With too little recorded history for the metric it says so instead.
    static void paint(const std::vector<Stats::TeamHistory>& histories, Uint32 tick,
                      GAGCore::DrawableSurface& surface, int left, int top, int width, int height,
                      const Options& options);
	//! The data a chart draws, worked out from the histories once so that a
	//! caller repainting an unchanged chart (hover, every frame) need not
	//! rebuild it: paint(histories, ...) is prepare() then paintPrepared(prepared, ...).
	struct Prepared
	{
		Stats::Chart chart;
		std::vector<Stats::Marker> markers;
		bool recorded = false; //!< Some history holds more than one sample.
	};
	static Prepared prepare(const Stats::Metric &metric, const Stats::View &view,
							const std::vector<Stats::TeamHistory> &histories);
	//! Draws `prepared`, which must have been prepared for options.metric and options.view.
	static void paintPrepared(const Prepared &prepared, Uint32 tick, GAGCore::DrawableSurface &surface, int left, int top,
							  int width, int height, const Options &options);
	//! Translated name of a metric, and the longer explanation of what it measures.
	static std::string title(const Stats::Metric &metric);
	static std::string details(const Stats::Metric &metric);
	static std::string summary(const Stats::Metric &metric);
	static std::string about(const Stats::Metric &metric);
	//! What the value axis shows under this view: "units per minute, 2 min average".
	static std::string axisTitle(const Stats::Metric &metric, const Stats::View &view);
	//! A reading as text, with its percent sign.
	static std::string readingText(const Stats::Reading &reading);
	//! Compact text readout retained for measurement capture fixtures. The in-game
	//! topic panel uses declarative controls and readingText().
	static void paintReadings(GAGCore::DrawableSurface &surface, int left, int top, int width, const TeamStats &stats,
							  Stats::Group group);
	//! Colour of band `index` of a split chart.
	static GAGCore::Color bandColor(const Stats::Chart &chart, std::size_t index);
	//! The plot background the line and band colours are chosen for.
	static const GAGCore::Color background;
	//! Text, axes and tooltip edge on that background, whatever the interface theme.
	static const GAGCore::Color ink, border;
};
