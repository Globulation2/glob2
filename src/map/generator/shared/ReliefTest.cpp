// SPDX-License-Identifier: GPL-3.0-or-later
// Mountain walls keep a pass at the lowest saddle, and the baked world atlas decodes to the
// layers its header promises.

#include "Glob2Test.h"
#include "Relief.h"
#include "Topology.h"
#include "WorldAtlas.h"
#include <string>
#include <vector>

using namespace MapGeneration;

namespace
{
constexpr int kSide = 32;

/// An island of ground with sea around it, so nothing joins across the torus seam.
std::vector<unsigned char> island()
{
	std::vector<unsigned char> ground(size_t(kSide * kSide), 0);
	for (int y = 2; y < kSide - 2; ++y)
		for (int x = 2; x < kSide - 2; ++x)
			ground[size_t(y * kSide + x)] = 1;
	return ground;
}
} // namespace

TEST_SUITE("Relief")
{
	TEST_CASE("a range that parts the land gets one pass, at its saddle")
	{
		const Torus t(kSide, kSide);
		const std::vector<unsigned char> ground = island();
		std::vector<unsigned char> crest(ground.size(), 0);
		std::vector<int> height(ground.size(), 0);
		const int saddle = 21;
		for (int y = 0; y < kSide; ++y)
			for (int x = 14; x < 18; ++x)
			{
				crest[size_t(y * kSide + x)] = 1;
				height[size_t(y * kSide + x)] = y == saddle ? 1 : 6;
			}
		const RangeWalls walls = wallRanges(t, crest, ground, height, 1, 20);
		CHECK(walls.passes == 1);
		CHECK(walls.pocketTiles == 0);
		int passTiles = 0;
		for (int i = 0; i < kSide * kSide; ++i)
		{
			if (!walls.pass[size_t(i)])
				continue;
			++passTiles;
			CHECK(!walls.wall[size_t(i)]);
			CHECK(crest[size_t(i)]);
			const int y = i / kSide;
			CHECK(y >= saddle - 1);
			CHECK(y <= saddle + 1);
		}
		CHECK(passTiles == 12);
		std::vector<unsigned char> open(ground.size(), 0);
		for (size_t i = 0; i < open.size(); ++i)
			open[i] = ground[i] && !walls.wall[i];
		const std::vector<int> pieces = connectedRegions(open, kSide, kSide, true, GridNeighbors::Cardinal);
		for (size_t i = 0; i < open.size(); ++i)
			if (open[i])
				CHECK(pieces[i] == pieces[size_t(5 * kSide + 5)]);
	}

	TEST_CASE("a thin crest is no wall, and a small pocket joins the range")
	{
		const Torus t(kSide, kSide);
		const std::vector<unsigned char> ground = island();
		std::vector<unsigned char> crest(ground.size(), 0);
		const std::vector<int> height(ground.size(), 3);
		// Two tiles wide: opened away.
		for (int y = 0; y < kSide; ++y)
			for (int x = 6; x < 8; ++x)
				crest[size_t(y * kSide + x)] = 1;
		// A thick ring round a 2 by 2 hollow.
		for (int y = 12; y < 20; ++y)
			for (int x = 16; x < 24; ++x)
				crest[size_t(y * kSide + x)] = !(x >= 19 && x < 21 && y >= 15 && y < 17);
		const RangeWalls walls = wallRanges(t, crest, ground, height, 1, 20);
		CHECK(walls.passes == 0);
		CHECK(!walls.wall[size_t(10 * kSide + 6)]);
		CHECK(walls.wall[size_t(13 * kSide + 17)]);
		// The hollow is closed by the wall's own gap rule or given up as a pocket: either way wall.
		CHECK(walls.wall[size_t(15 * kSide + 19)]);
	}
}

TEST_SUITE("WorldAtlas")
{
	TEST_CASE("every region decodes every layer to its stated size and value ranges")
	{
		CHECK(kAtlasRegionCount >= 6);
		for (int r = 0; r < kAtlasRegionCount; ++r)
		{
			const AtlasRegion &region = *kAtlasRegions[r];
			CAPTURE(std::string(region.id));
			CHECK(atlasRegion(region.id) == &region);
			const size_t cells = size_t(region.width) * size_t(region.height);
			const std::vector<unsigned char> land = decodeAtlas(region, AtlasLayer::Class);
			const std::vector<unsigned char> relief = decodeAtlas(region, AtlasLayer::Elevation);
			const std::vector<unsigned char> rugged = decodeAtlas(region, AtlasLayer::Rugged);
			const std::vector<unsigned char> water = decodeAtlas(region, AtlasLayer::Water);
			REQUIRE(land.size() == cells);
			REQUIRE(relief.size() == cells);
			REQUIRE(rugged.size() == cells);
			REQUIRE(water.size() == cells);
			size_t dry = 0, bad = 0;
			for (size_t i = 0; i < cells; ++i)
			{
				const bool isLand = atlasLand(land[i]);
				dry += isLand;
				bad += land[i] >= unsigned(LandClass::Count);
				bad += relief[i] >= kAtlasElevationLand + kAtlasElevationBands;
				bad += isLand != (relief[i] >= kAtlasElevationLand);
				bad += atlasRiverRank(water[i]) > kAtlasRiverRanks;
			}
			CHECK(bad == 0);
			CHECK(dry > cells / 10);
		}
		CHECK(atlasRegion("atlantis") == nullptr);
	}
}
