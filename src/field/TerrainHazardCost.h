// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace gradient_kernel
{
// Recovery-time preference, calibrated offline. Health rates are Q8 HP/tick.
// Absolute unit speed cancels when travel + recovery is expressed in field units.
inline constexpr unsigned TERRAIN_DAMAGE_TICKS_PER_HP = 20;
// Retain the compact 256-bucket fields, including their diagonal edges. Extreme
// authored hazards saturate rather than invalidating previously readable maps.
inline constexpr unsigned MAX_TERRAIN_ROUTE_CARDINAL = 181;
constexpr unsigned hazardRouteCost(unsigned travelCost, int healthQ8)
{
    // Promote before negation and multiplication; authored extremes must saturate
    // deterministically rather than overflow. Round once in integer Q8 arithmetic.
    const auto damage = std::uint64_t(std::max<std::int64_t>(0, -std::int64_t(healthQ8)));
    const auto weighted = (std::uint64_t(travelCost) *
        (256u + TERRAIN_DAMAGE_TICKS_PER_HP * damage) + 128u) / 256u;
    return unsigned(std::min<std::uint64_t>(MAX_TERRAIN_ROUTE_CARDINAL, weighted));
}
// A flier with time to spare values its health above speed: it goes a long way
// round before it burns. The surcharge of a hazard counts four times.
constexpr unsigned waryRouteCost(unsigned travelCost, unsigned routeCost)
{
    return routeCost <= travelCost ? routeCost
        : std::min(MAX_TERRAIN_ROUTE_CARDINAL, travelCost + 4 * (routeCost - travelCost));
}
}
