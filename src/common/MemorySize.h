// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>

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
} // namespace MemorySize
