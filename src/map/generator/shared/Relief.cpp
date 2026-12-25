// SPDX-License-Identifier: GPL-3.0-or-later
#include "Relief.h"
#include "GenerationWork.h"
#include "Morphology.h"
#include "Topology.h"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <queue>
#include <utility>
namespace MapGeneration
{
namespace
{
/// Each component's size, indexed by component id (ids are dense from 0; -1 is impassable).
std::vector<int> componentSizes(const std::vector<int> &components)
{
	std::vector<int> sizes;
	for (int c : components)
	{
		::MapGeneration::generationCheckpoint();
		if (c < 0)
			continue;
		if (size_t(c) >= sizes.size())
			sizes.resize(size_t(c) + 1, 0);
		++sizes[size_t(c)];
	}
	return sizes;
}
} // namespace

RangeWalls wallRanges(const Torus &t, const std::vector<unsigned char> &crest,
					  const std::vector<unsigned char> &ground, const std::vector<int> &height,
					  int passRadius, int minimumPocket)
{
	const int n = t.size();
	RangeWalls result;
	result.pass.assign(size_t(n), 0);
	std::vector<unsigned char> wanted(size_t(n), 0);
	for (int i = 0; i < n; ++i)
	{
		::MapGeneration::generationCheckpoint();
		wanted[size_t(i)] = crest.at(size_t(i)) && ground.at(size_t(i));
	}
	result.wall = closeMask(t, openMask(t, wanted, 1), 1);
	for (int i = 0; i < n; ++i)
	{
		::MapGeneration::generationCheckpoint();
		result.wall[size_t(i)] = result.wall[size_t(i)] && ground[size_t(i)];
	}
	result.wall = bridgeDiagonals(t, result.wall);
	for (int i = 0; i < n; ++i)
	{
		::MapGeneration::generationCheckpoint();
		result.wall[size_t(i)] = result.wall[size_t(i)] && ground[size_t(i)];
	}

	// Which ground was one piece before any wall: a pass only ever rejoins what the walls parted.
	// Pieces are counted over the four cardinal steps, the conservative reading: ground joined
	// that way is joined however the engine treats a diagonal squeeze past a wall's corner.
	const std::vector<int> before = connectedRegions(ground, t.w, t.h, true, GridNeighbors::Cardinal);
	std::vector<unsigned char> open(size_t(n), 0);
	std::vector<std::int64_t> cost(size_t(n), 0);
	std::vector<int> from(size_t(n), -1);
	using Entry = std::pair<std::int64_t, int>;
	// Every pass joins two pieces, so the loop ends; the bound only guards a logic error.
	for (int round = 0; round < n; ++round)
	{
		::MapGeneration::generationCheckpoint();
		for (int i = 0; i < n; ++i)
		{
			::MapGeneration::generationCheckpoint();
			open[size_t(i)] = ground[size_t(i)] && !result.wall[size_t(i)];
		}
		const std::vector<int> pieces = connectedRegions(open, t.w, t.h, true, GridNeighbors::Cardinal);
		const std::vector<int> sizes = componentSizes(pieces);
		// The largest piece of each original landmass is its mainland; the largest other piece big
		// enough to matter is the next to be joined.
		std::vector<int> mainland;
		for (int i = 0; i < n; ++i)
		{
			::MapGeneration::generationCheckpoint();
			if (pieces[size_t(i)] < 0)
				continue;
			const size_t land = size_t(before[size_t(i)]);
			if (land >= mainland.size())
				mainland.resize(land + 1, -1);
			if (mainland[land] < 0 || sizes[size_t(pieces[size_t(i)])] > sizes[size_t(mainland[land])])
				mainland[land] = pieces[size_t(i)];
		}
		int cut = -1;
		for (int i = 0; i < n; ++i)
		{
			::MapGeneration::generationCheckpoint();
			const int piece = pieces[size_t(i)];
			if (piece < 0 || piece == mainland[size_t(before[size_t(i)])] ||
				sizes[size_t(piece)] < minimumPocket)
				continue;
			if (cut < 0 || sizes[size_t(piece)] > sizes[size_t(pieces[size_t(cut)])])
				cut = i;
		}
		if (cut < 0)
		{
			// Nothing left worth a pass: what is still cut off is a pocket, and joins the range.
			for (int i = 0; i < n; ++i)
			{
				::MapGeneration::generationCheckpoint();
				const int piece = pieces[size_t(i)];
				if (piece >= 0 && piece != mainland[size_t(before[size_t(i)])])
				{
					result.wall[size_t(i)] = 1;
					++result.pocketTiles;
				}
			}
			break;
		}
		// The cheapest way out of this piece through wall tiles, to any other piece of the same
		// landmass: Dijkstra over the four cardinal steps, so the pass is a line of tiles sharing
		// edges and its widening leaves no diagonal pinch.
		const int piece = pieces[size_t(cut)], land = before[size_t(cut)];
		std::fill(cost.begin(), cost.end(), -1);
		std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> frontier;
		for (int i = 0; i < n; ++i)
		{
			::MapGeneration::generationCheckpoint();
			if (pieces[size_t(i)] == piece)
			{
				cost[size_t(i)] = 0;
				from[size_t(i)] = -1;
				frontier.push({0, i});
			}
		}
		int reached = -1;
		while (!frontier.empty() && reached < 0)
		{
			::MapGeneration::generationCheckpoint();
			const auto [spent, tile] = frontier.top();
			frontier.pop();
			if (spent != cost[size_t(tile)])
				continue;
			for (const auto &s : kCardinalSteps)
			{
				::MapGeneration::generationCheckpoint();
				const int next = t.at(t.remainderX(tile) + s[0], tile / t.w + s[1]);
				if (before[size_t(next)] != land || pieces[size_t(next)] == piece)
					continue;
				if (pieces[size_t(next)] >= 0)
				{
					if (result.wall[size_t(tile)])
					{
						reached = tile;
						break;
					}
					continue;
				}
				const std::int64_t h = std::max(0, height.at(size_t(next)));
				const std::int64_t total = spent + 1 + h * h;
				if (cost[size_t(next)] < 0 || total < cost[size_t(next)])
				{
					cost[size_t(next)] = total;
					from[size_t(next)] = tile;
					frontier.push({total, next});
				}
			}
		}
		if (reached < 0)
		{
			// No way through at all (the piece touches no wall that leads anywhere): give it up
			// as a pocket rather than loop on it.
			for (int i = 0; i < n; ++i)
			{
				::MapGeneration::generationCheckpoint();
				if (pieces[size_t(i)] == piece)
				{
					result.wall[size_t(i)] = 1;
					++result.pocketTiles;
				}
			}
			continue;
		}
		std::vector<unsigned char> line(size_t(n), 0);
		for (int tile = reached; tile >= 0 && result.wall[size_t(tile)]; tile = from[size_t(tile)])
		{
			::MapGeneration::generationCheckpoint();
			line[size_t(tile)] = 1;
		}
		const std::vector<unsigned char> lane = dilate(t, line, std::max(0, passRadius));
		for (int i = 0; i < n; ++i)
		{
			::MapGeneration::generationCheckpoint();
			if (lane[size_t(i)] && result.wall[size_t(i)])
			{
				result.wall[size_t(i)] = 0;
				result.pass[size_t(i)] = 1;
			}
		}
		++result.passes;
	}
	return result;
}
} // namespace MapGeneration
