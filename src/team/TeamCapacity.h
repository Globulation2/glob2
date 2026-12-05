// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Shared by Team and the lightweight entity GID helpers. Save-layout and
// generator limits remain separate from the live team/controller capacity.
inline constexpr int TEAM_MAX_COUNT = 16;

/// Bit for `team` in team-mask bitfields (allies, sharedVision*, Tile::forbidden, ...).
/// Masks are 32 bits wide; `1<<31` on a signed int would be UB.
inline constexpr std::uint32_t teamNumberToMask(int team) { return std::uint32_t(1) << team; }

// Unit and building gid spaces are both 1024 slots per team. 0xFFFF is the empty sentinel.
inline constexpr std::uint32_t SAVED_ENTITY_GID_LIMIT = 1024u * static_cast<std::uint32_t>(TEAM_MAX_COUNT);
inline constexpr std::uint32_t SAVED_EMPTY_GID = 0xFFFFu;

inline bool isSavedEntityGid(std::uint32_t gid)
{
	return gid < SAVED_ENTITY_GID_LIMIT || gid == SAVED_EMPTY_GID;
}
