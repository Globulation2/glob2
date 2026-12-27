#include "GenerationWork.h"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "WalkBandStarts.h"
#include "GenerationContext.h"
#include "Geometry.h"
#include "Growth.h"
#include "LatticeNoise.h"
#include "Points.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <unordered_map>
namespace MapGeneration
{
namespace
{
// One site a sector round the request's centre (WalkBandRequest::sectorLean), at the turn of the cut
// whose closest pair walks farthest, stopping at the first that reaches `enough`. Empty when no turn
// has an acceptable site in every sector.
std::vector<int> sectorSites(const Torus &t, const std::vector<unsigned char> &candidates,
							 const std::vector<unsigned char> &walkable, int teams, int enough,
							 GenerationContext &context, const std::string &stream,
							 const WalkBandRequest &request, const std::function<bool(int)> *prefer,
							 const std::function<std::int64_t(int)> &yieldAt, std::int64_t yieldWanted)
{
	const int cx = t.remainderX(request.centre), cy = request.centre / t.w;
	const double sector = 2 * kPi / teams;
	std::vector<std::pair<double, int>> round;
	for (int i = 0; i < t.size(); ++i)
	{
		::MapGeneration::generationCheckpoint();
		if (candidates.at(i))
			round.emplace_back(std::atan2(t.offsetY(cy, i / t.w), t.offsetX(cx, t.remainderX(i))) + kPi, i);
	}
	std::sort(round.begin(), round.end());
	const double first = context.bounded(stream, 1000) / 1000.0 * sector;
	std::vector<int> best;
	int bestSpacing = -1;
	for (int turn = 0; turn < request.turns; ++turn)
	{
		std::vector<int> sites;
		for (int k = 0; k < teams && int(sites.size()) == k; ++k)
		{
			const double middle = std::fmod(first + sector * (k + double(turn) / request.turns), 2 * kPi);
			std::vector<int> lane;
			for (const double wrap : {-2 * kPi, 0.0, 2 * kPi})
			{
				const double low = middle + wrap - request.sectorLean * sector,
							 high = middle + wrap + request.sectorLean * sector;
				for (auto it = std::lower_bound(round.begin(), round.end(), std::make_pair(low, -1));
					 it != round.end() && it->first <= high; ++it)
					lane.push_back(it->second);
			}
			// Of the acceptable sites drawn, the one whose food comes nearest to what every colony is meant
			// to have, so neighbours are fed alike.
			int chosen = -1;
			std::int64_t miss = INT64_MAX;
			for (int attempt = 0; attempt < request.sectorTries && !lane.empty(); ++attempt)
			{
				const int site = lane[context.bounded(stream, std::uint32_t(lane.size()))];
				if (prefer && !(*prefer)(site))
					continue;
				if (const std::int64_t off = std::abs(yieldAt(site) - yieldWanted); off < miss)
				{
					miss = off;
					chosen = site;
				}
			}
			if (chosen >= 0)
				sites.push_back(chosen);
		}
		if (int(sites.size()) < teams)
			continue;
		const int spacing = closestWalk(t, sites, walkable);
		if (spacing > bestSpacing)
		{
			bestSpacing = spacing;
			best = sites;
		}
		if (bestSpacing >= enough)
			break;
	}
	return best;
}
} // namespace

WalkBandStarts spreadInWalkBand(const Torus &t, const std::vector<unsigned char> &roomy,
								const std::vector<unsigned char> &walkable,
								const std::vector<int> &toGoal, const std::vector<int> &swimToGoal,
								const Fertility::Field &field, int teams, double mapScale,
								double ringRadius, GenerationContext &context, const std::string &stream,
								std::string_view candidatesKey, const WalkBandRequest &request)
{
	const int n = t.size();
	WalkBandStarts found;
	std::vector<int> distances;
	for (int i = 0; i < n; ++i)
	{
		::MapGeneration::generationCheckpoint();
		if (roomy.at(i))
			distances.push_back(toGoal.at(i));
	}
	if (int(distances.size()) < teams)
		return found;
	// Both preferences flood from the site, and farthestSites asks them of the same tiles again and
	// again across its trials and the walks tried, so the answers are kept (a 512 map with eight
	// colonies spent 10 seconds asking).
	std::unordered_map<int, bool> roomyOf;
	// Which roomy tiles are watered, worked out once: the preferences ask it of the same tiles many
	// times over.
	std::vector<unsigned char> wateredSite(n, 0);
	{
		const std::vector<std::uint32_t> means = meanFertilityField(field, t, request.roomRadius);
		for (int i = 0; i < n; ++i)
		{
			::MapGeneration::generationCheckpoint();
			wateredSite.at(i) = roomy.at(i) && means.at(i) >= request.fertilityFloor;
		}
	}
	const auto watered = [&](int site) { return wateredSite.at(site) != 0; };
	const std::function<bool(int)> roomyEnough = [&](int site)
	{
		if (!watered(site))
			return false;
		if (const auto known = roomyOf.find(site); known != roomyOf.end())
			return known->second;
		const Reach reach = reachFrom(t, {site}, walkable, request.catchmentSteps);
		return roomyOf[site] = int(reach.tiles.size()) >= request.catchmentFloor;
	};
	// A site's yield: the crop growth chance summed over the ground its workers reach within
	// yieldSteps, the measure the growth-potential tool uses (a square's mean fertility let one colony
	// start with a 24-step yield of 15 beside neighbours on 36 to 67).
	std::unordered_map<int, std::int64_t> yieldOf;
	const auto yieldAt = [&](int site)
	{
		if (const auto known = yieldOf.find(site); known != yieldOf.end())
			return known->second;
		const Reach reach = reachFrom(t, {site}, walkable, request.yieldSteps);
		std::int64_t yield = 0;
		for (int i : reach.tiles)
		{
			::MapGeneration::generationCheckpoint();
			yield += field.at(t.remainderX(i), i / t.w);
		}
		return yieldOf[site] = yield;
	};
	std::int64_t yieldLow = 0, yieldHigh = INT64_MAX;
	const std::function<bool(int)> evenlyFed = [&](int site)
	{
		if (!watered(site))
			return false;
		const std::int64_t yield = yieldAt(site);
		return yield >= yieldLow && yield <= yieldHigh && roomyEnough(site);
	};
	int lastTarget = -1;
	bool spread = false;
	for (const double stretch : {1.0, request.walkStretch})
	{
		::MapGeneration::generationCheckpoint();
		for (const int percentile : request.percentiles)
		{
			::MapGeneration::generationCheckpoint();
			if (spread)
				break;
			const int greatestWalk = int(
				stretch *
				std::min(int(request.greatestWalkCeiling * (1 + request.walkGrowth * (mapScale - 1))),
						 int(request.greatestWalk * (1 + request.walkGrowth * (mapScale - 1))) +
							 request.walkPerExtraColony * std::max(0, teams - request.extraColoniesFrom)));
			const int target = std::min(greatestWalk, MapGeneration::percentile(distances, percentile));
			if (target == lastTarget)
				continue;
			lastTarget = target;
			const int band = std::max(request.leastBand, target / request.bandDivisor);
			// Searching every walk for the full spacing with twelve colonies took 22 seconds a map on 512.
			const int wantedSpacing =
				std::max(request.leastSpacing,
						 std::min(request.siteSpacing,
								  int(request.ringSpacingShare * 2 * kPi * (target + ringRadius) / teams)));
			std::vector<unsigned char> candidates(n, 0);
			int count = 0;
			for (int i = 0; i < n; ++i)
			{
				::MapGeneration::generationCheckpoint();
				candidates.at(i) = roomy.at(i) && std::abs(toGoal.at(i) - target) <= band &&
								   swimToGoal.at(i) * 100 >= target * request.leastSwimPercent;
				count += candidates.at(i);
			}
			context.telemetry.measure(candidatesKey, count, target);
			if (count < teams)
				continue;
			// The percentiles from an even sample of the candidates, in row order: a flood each is too
			// dear for thousands.
			const int stride = std::max(1, count / request.yieldSamples);
			std::vector<std::int64_t> yields;
			for (int i = 0, seen = 0; i < n; ++i)
			{
				::MapGeneration::generationCheckpoint();
				if (candidates.at(i) && seen++ % stride == 0)
					yields.push_back(yieldAt(i));
			}
			std::sort(yields.begin(), yields.end());
			yieldLow = yields.at((yields.size() - 1) * request.yieldLowPercentile / 100);
			yieldHigh = yields.at((yields.size() - 1) * request.yieldHighPercentile / 100);
			// The picks prefer evenly fed, roomy sites; where that crowds the colonies together (the
			// accepted ground can lie in one part of the band), roomy sites, then any.
			const struct
			{
				const std::function<bool(int)> *prefer;
				const char *name;
			} preferences[] = {{&evenlyFed, "evenly-fed"}, {&roomyEnough, "roomy"}, {nullptr, "any"}};
			for (const auto &preference : preferences)
			{
				::MapGeneration::generationCheckpoint();
				std::vector<int> sites;
				if (request.sectorLean > 0)
				{
					// The sectors weigh food themselves, so the hard band of yields has nothing to add.
					if (preference.prefer == &evenlyFed)
						continue;
					sites = sectorSites(t, candidates, walkable, teams, wantedSpacing, context, stream, request,
										preference.prefer, yieldAt, (yieldLow + yieldHigh) / 2);
				}
				// The last resort for a band with gaps in it (a narrow map holds only its two ends) or
				// sectors that crowd neighbours: spread by walking distance, whatever the sectors.
				const bool crowded = sites.empty() || closestWalk(t, sites, walkable) < request.leastSpacing;
				if (request.sectorLean <= 0 || (crowded && preference.prefer == nullptr))
					sites = farthestSites(t, candidates, walkable, teams, context, stream, request.trials,
										  preference.prefer);
				if (int(sites.size()) < teams)
					continue;
				const int spacing = closestWalk(t, sites, walkable);
				if (spacing > found.spacing)
				{
					found.spacing = spacing;
					found.sites = sites;
					found.distance = target;
					found.band = band;
					found.preference = preference.name;
				}
				if (spacing >= wantedSpacing ||
					(preference.prefer != nullptr &&
					 spacing * 100 >= wantedSpacing * request.goodEnoughSpacingPercent))
				{
					spread = true;
					break;
				}
			}
		}
	}
	return found;
}

std::vector<int> firstWalkTerritories(const Torus &t, const std::vector<unsigned char> &land,
									  const std::vector<int> &sites, int room)
{
	const int n = t.size();
	std::vector<int> territory(n, -1);
	std::vector<int> queue;
	queue.reserve(n);
	for (int k = 0; k < int(sites.size()); ++k)
	{
		::MapGeneration::generationCheckpoint();
		for (int dy = -room; dy <= room; ++dy)
		{
			::MapGeneration::generationCheckpoint();
			for (int dx = -room; dx <= room; ++dx)
			{
				::MapGeneration::generationCheckpoint();
				const int i = t.at(t.remainderX(sites.at(k)) + dx, sites.at(k) / t.w + dy);
				if (land.at(i) && territory.at(i) < 0)
				{
					territory.at(i) = k;
					queue.push_back(i);
				}
			}
		}
	}
	for (size_t head = 0; head < queue.size(); ++head)
	{
		::MapGeneration::generationCheckpoint();
		const int i = queue.at(head);
		for (int dy = -1; dy <= 1; ++dy)
		{
			::MapGeneration::generationCheckpoint();
			for (int dx = -1; dx <= 1; ++dx)
			{
				::MapGeneration::generationCheckpoint();
				const int j = t.at(t.remainderX(i) + dx, i / t.w + dy);
				if (land.at(j) && territory.at(j) < 0)
				{
					territory.at(j) = territory.at(i);
					queue.push_back(j);
				}
			}
		}
	}
	return territory;
}
} // namespace MapGeneration
