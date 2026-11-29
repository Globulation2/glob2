// SPDX-License-Identifier: GPL-3.0-or-later
#include <ProcessMemory.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__EMSCRIPTEN__)
#include <malloc.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <malloc/malloc.h>
#else
#include <dirent.h>
#include <malloc.h>
#include <vector>
#endif
#endif

namespace GAGCore::ProcessMemory
{
namespace
{
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
std::optional<std::uint64_t> peakResident()
{
	rusage usage{};
	if (getrusage(RUSAGE_SELF, &usage))
		return std::nullopt;
#ifdef __APPLE__
	return std::uint64_t(usage.ru_maxrss);
#else
	return std::uint64_t(usage.ru_maxrss) * 1024;
#endif
}
#endif

#if defined(__linux__) || defined(__ANDROID__)
void residentSet(Totals &totals)
{
	// statm is one small read without walking the mappings, unlike smaps_rollup.
	FILE *file = std::fopen("/proc/self/statm", "r");
	if (!file)
		return;
	unsigned long long size = 0, resident = 0, shared = 0;
	const int fields = std::fscanf(file, "%llu %llu %llu", &size, &resident, &shared);
	std::fclose(file);
	const long page = sysconf(_SC_PAGESIZE);
	if (fields < 2 || page <= 0)
		return;
	totals.footprint = std::uint64_t(resident) * std::uint64_t(page);
	if (fields == 3)
		totals.fileBacked = std::uint64_t(shared) * std::uint64_t(page);
}

// Sum the DRM fdinfo memory of this process's distinct GPU clients, as
// tools/rendering/memory_scenario.py does: drm-resident-<region> where the kernel
// reports it, else the older drm-memory-<region>.
std::optional<std::uint64_t> drmMemory()
{
	DIR *dir = opendir("/proc/self/fd");
	if (!dir)
		return std::nullopt;
	std::vector<unsigned long long> clients;
	std::uint64_t total = 0;
	bool found = false;
	char path[64], target[128], line[256];
	while (const dirent *entry = readdir(dir))
	{
		if (entry->d_name[0] < '0' || entry->d_name[0] > '9')
			continue;
		std::snprintf(path, sizeof path, "/proc/self/fd/%s", entry->d_name);
		const auto length = readlink(path, target, sizeof target - 1);
		if (length <= 0)
			continue;
		target[length] = 0;
		if (std::strncmp(target, "/dev/dri/", 9))
			continue;
		std::snprintf(path, sizeof path, "/proc/self/fdinfo/%s", entry->d_name);
		FILE *file = std::fopen(path, "r");
		if (!file)
			continue;
		unsigned long long client = ~0ULL;
		std::uint64_t resident = 0, legacy = 0;
		bool haveResident = false, haveLegacy = false;
		while (std::fgets(line, sizeof line, file))
		{
			unsigned long long value = 0;
			char unit[8] = {};
			const char *colon = std::strchr(line, ':');
			if (!colon)
				continue;
			if (!std::strncmp(line, "drm-client-id:", 14))
			{
				client = std::strtoull(colon + 1, nullptr, 10);
				continue;
			}
			const bool isResident = !std::strncmp(line, "drm-resident-", 13);
			const bool isLegacy = !std::strncmp(line, "drm-memory-", 11);
			if ((!isResident && !isLegacy) || std::sscanf(colon + 1, "%llu %7s", &value, unit) < 1)
				continue;
			std::uint64_t bytes = value;
			if (!std::strcmp(unit, "KiB"))
				bytes *= 1024;
			else if (!std::strcmp(unit, "MiB"))
				bytes *= 1024 * 1024;
			else if (!std::strcmp(unit, "GiB"))
				bytes *= 1024ULL * 1024 * 1024;
			(isResident ? resident : legacy) += bytes;
			(isResident ? haveResident : haveLegacy) = true;
		}
		std::fclose(file);
		if (!haveResident && !haveLegacy)
			continue;
		bool seen = false;
		for (const auto known : clients)
			seen |= known == client;
		if (seen && client != ~0ULL)
			continue;
		clients.push_back(client);
		total += haveResident ? resident : legacy;
		found = true;
	}
	closedir(dir);
	return found ? std::optional<std::uint64_t>(total) : std::nullopt;
}
#endif
} // namespace

Totals read()
{
	Totals totals;
#if defined(_WIN32)
	PROCESS_MEMORY_COUNTERS_EX counters{};
	counters.cb = sizeof counters;
	// K32GetProcessMemoryInfo lives in kernel32: no psapi import library needed.
	if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters),
							 sizeof counters))
	{
		totals.footprint = std::uint64_t(counters.PrivateUsage);
		totals.peak = std::uint64_t(counters.PeakWorkingSetSize);
	}
#elif defined(__EMSCRIPTEN__)
	// The wasm linear memory, in 64 KiB pages; a compiler builtin, not a browser API.
	totals.footprint = std::uint64_t(__builtin_wasm_memory_size(0)) * 65536;
	const struct mallinfo info = mallinfo();
	totals.heapInUse = std::uint64_t(unsigned(info.uordblks));
#elif defined(__APPLE__)
	task_vm_info_data_t info{};
	mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
	if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) ==
		KERN_SUCCESS)
		totals.footprint = std::uint64_t(info.phys_footprint);
	totals.peak = peakResident();
	malloc_statistics_t stats{};
	malloc_zone_statistics(nullptr, &stats);
	totals.heapInUse = std::uint64_t(stats.size_in_use);
#elif defined(__linux__) || defined(__ANDROID__)
	residentSet(totals);
	totals.peak = peakResident();
	totals.gpuDriver = drmMemory();
#if defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 33)
	const auto info = mallinfo2();
	totals.heapInUse = std::uint64_t(info.uordblks) + std::uint64_t(info.hblkhd);
#endif
#elif defined(__ANDROID__)
	const auto info = mallinfo();
	totals.heapInUse = std::uint64_t(info.uordblks);
#endif
#else
	totals.peak = peakResident();
#endif
	return totals;
}

bool gpuInProcess()
{
	if (const char *value = std::getenv("GLOB2_PERF_MEMORY_GPU_IN_PROCESS"))
	{
		if (!std::strcmp(value, "1"))
			return true;
		if (!std::strcmp(value, "0"))
			return false;
	}
#if defined(__ANDROID__) || (defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__)))
	return true; // unified memory: the driver charges GPU resources to the process
#else
	return false; // discrete-GPU desktops and browsers keep GPU memory outside the total
#endif
}
} // namespace GAGCore::ProcessMemory
