// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <optional>

// Process-wide memory totals from the operating system, for performance telemetry.
// Every figure is optional: a platform that does not expose one returns no value,
// never zero. Cheap enough to read once per telemetry window (about a second).
namespace GAGCore::ProcessMemory
{
struct Totals
{
	//! What the OS charges the process: macOS/iOS phys_footprint, Windows private
	//! bytes, Linux and Android resident set, browser wasm memory.
	std::optional<std::uint64_t> footprint;
	//! The part of the footprint that is file-backed or shared memory (Linux statm
	//! "shared": the binary, libraries and mapped files), attributed as non-heap.
	std::optional<std::uint64_t> fileBacked;
	//! The peak resident set (getrusage).
	std::optional<std::uint64_t> peak;
	//! Per-process GPU memory the driver reports (Linux DRM fdinfo); absent elsewhere.
	std::optional<std::uint64_t> gpuDriver;
	//! Bytes the C allocator has handed out and not freed.
	std::optional<std::uint64_t> heapInUse;
};
Totals read();
//! Whether the process total contains GPU resources: unified memory (Apple
//! silicon, phones, browsers) and integrated GPUs. GLOB2_PERF_MEMORY_GPU_IN_PROCESS=0|1
//! overrides the platform default.
bool gpuInProcess();
} // namespace GAGCore::ProcessMemory
