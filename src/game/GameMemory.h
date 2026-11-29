// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

class Game;
namespace PerformanceTelemetry
{
struct MemoryTally;
}

// The simulation's memory owners for performance telemetry: map grids, claims,
// growth, gradients, pathfinding, units, buildings, teams, statistics and
// snapshots. Read-only size walks: nothing measured is allocated, changed or
// reordered, so the simulation computes the same with or without it. Call on the
// thread that owns the game, between ticks (the simulation thread publishes the
// result; the serial loop calls it directly). Timed as memory.game_walk.
namespace GameMemory
{
void measure(const Game &game, PerformanceTelemetry::MemoryTally &tally);
}
