// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstddef>
#include <utility>

// Owned-heap estimates for performance telemetry's memory owners: capacities times
// element sizes, plus a per-node overhead of two pointers for node containers.
// Allocator headers and slack land in memory.unattributed. Read-only.
namespace MemorySize
{
template <class Vector> std::size_t vector(const Vector &v)
{
	return v.capacity() * sizeof(typename Vector::value_type);
}
template <class Map> std::size_t hash(const Map &m)
{
	return m.bucket_count() * sizeof(void *) +
		   m.size() * (sizeof(typename Map::value_type) + 2 * sizeof(void *));
}
template <class Nodes> std::size_t nodes(const Nodes &n)
{
	return n.size() * (sizeof(typename Nodes::value_type) + 2 * sizeof(void *));
}
//! A process-wide byte count for caches that worker threads own: each owner
//! reports its own size after it changes, and the total is read with one atomic
//! load, never by walking another thread's containers. A copy starts unreported.
template <class Tag> class Tracked
{
	std::size_t reported = 0;

  public:
	static std::atomic<std::size_t> &total()
	{
		static std::atomic<std::size_t> bytes{0};
		return bytes;
	}
	void report(std::size_t bytes)
	{
		total().fetch_add(bytes - reported, std::memory_order_relaxed);
		reported = bytes;
	}
	Tracked() = default;
	Tracked(const Tracked &) {}
	Tracked(Tracked &&other) noexcept : reported(std::exchange(other.reported, 0)) {}
	Tracked &operator=(const Tracked &)
	{
		report(0);
		return *this;
	}
	Tracked &operator=(Tracked &&other) noexcept
	{
		if (this != &other)
		{
			report(0);
			reported = std::exchange(other.reported, 0);
		}
		return *this;
	}
	~Tracked() { report(0); }
};
} // namespace MemorySize
