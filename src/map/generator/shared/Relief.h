// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Grid.h"
#include <vector>
namespace MapGeneration
{
// Mountain ranges as walls a map can still be played across. A height field (a real one from the
// world atlas, or a noise field) says where the crests are; drawn as rock they would seal every
// valley behind them. wallRanges keeps the crests that are thick enough to be walls, and cuts a
// pass through them wherever ground would otherwise be closed off, at the lowest saddle it can
// find: the walk a column takes over a range is then the walk it would take on the real ground.

/// What wallRanges decided.
struct RangeWalls
{
	/// The tiles that stay wall: draw them as rock with rockVertices (Rock.h).
	std::vector<unsigned char> wall;
	/// The tiles cut out of a crest to make a pass, for a design that paves or marks them.
	std::vector<unsigned char> pass;
	/// How many passes were cut, and how many tiles of ground too small to matter were walled in
	/// and given to the range.
	int passes = 0, pocketTiles = 0;
};

/// Walls from `crest` (the tiles a design would like to be impassable) over `ground` (the tiles a
/// unit could otherwise walk; a crest tile outside it is dropped):
///  - crest narrower than three tiles goes, and gaps in it narrower than three tiles close, so
///    every wall is a wall and every gap takes a column of units;
///  - diagonal-only contacts are joined (bridgeDiagonals), so nothing slips between two wall tiles;
///  - then, counting ground as joined only over the four cardinal steps, while a piece of ground of at least `minimumPocket` tiles is cut off from the largest
///    piece it was joined to before the walls, a pass is cut to it from the nearest other piece:
///    the way through the wall whose tiles' `height` sum is least, each wall tile costing
///    1 + height * height so the pass takes the lowest saddle rather than the shortest tunnel,
///    widened to 2 * passRadius + 1 tiles;
///  - pieces smaller than `minimumPocket` become wall.
/// `height` is any non-negative field, one value a tile (an elevation band, say). Integer
/// arithmetic throughout, wrapping across the torus.
RangeWalls wallRanges(const Torus &, const std::vector<unsigned char> &crest,
					  const std::vector<unsigned char> &ground, const std::vector<int> &height,
					  int passRadius, int minimumPocket);
} // namespace MapGeneration
