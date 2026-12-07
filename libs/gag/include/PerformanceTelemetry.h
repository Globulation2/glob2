// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <memory>
#include <vector>
#include <ProcessMemory.h>
#include <limits>
#include <utility>

// Diagnostic wall-clock measurements. Never inputs to simulation or serialization.
namespace PerformanceTelemetry
{
enum class Id : unsigned
{
#define PERF_SCOPE(id, name, stride) id,
#include "PerformanceScopes.inc"
#undef PERF_SCOPE
	Count
};
constexpr unsigned ScopeCount = static_cast<unsigned>(Id::Count);
//! Histogram layout `pow2_half_cap40`: each power of two [2^(b-1), 2^b) is split at
//! its midpoint into two slots, 2b and 2b+1. Slot 0 holds zero, slot 2 holds one,
//! slot 2*MaxPower is the overflow slot for every value >= 2^(MaxPower-1), and the
//! last slot stays empty so the lookup needs no branch.
constexpr unsigned MaxPower = 40;
constexpr unsigned HistogramSlots = 2 * MaxPower + 2;
constexpr unsigned histogramSlot(std::uint64_t v)
{
	const unsigned width = unsigned(std::bit_width(v));
	const unsigned b = width < MaxPower ? width : MaxPower;
	const unsigned half = b >= 2 && b < MaxPower ? unsigned(v >> (b - 2)) & 1u : 0u;
	return 2 * b + half;
}
struct Moments
{
	std::uint64_t count = 0, total = 0, maximum = 0;
	double mean = 0, m2 = 0;
	void add(std::uint64_t ns);
	void merge(const Moments &other);
	std::array<std::uint64_t, HistogramSlots> histogram{};
	//! Geometric middle of the slot holding the quantile, capped at maximum and never
	//! below the slot's lower edge (about +-22% worst case).
	std::uint64_t percentile(double fraction) const;
	//! Upper edge of the slot holding the quantile, capped at maximum: an "at most" bound.
	std::uint64_t percentileUpper(double fraction) const;
	//! Histogram slot holding the quantile.
	unsigned percentileSlot(double fraction) const;
};
//! Inclusive lower and upper edges of a histogram slot, and its reported middle.
std::uint64_t slotLower(unsigned slot);
std::uint64_t slotUpper(unsigned slot);
struct Metric
{
	std::uint64_t calls = 0, self = 0;
	Moments time;
	bool selfComplete = true;
	// Reserved export compatibility fields; always-on collection uses wall time.
	std::uint64_t cpuNs = 0, cpuSamples = 0, selfCPU = 0;
	void merge(const Metric &other);
};
struct Budget
{
	std::uint64_t count = 0, exceeded = 0, excess = 0, worst = 0, streak = 0, longest = 0;
	void add(std::uint64_t duration, std::uint64_t budget);
	void merge(const Budget &other);
};
struct Actor
{
	int player = -1, team = -1, implementation = -1;
	std::uint32_t generation = 0;
	Metric window;
};
using Clock = std::uint64_t (*)();
std::uint64_t now();
struct Descriptor
{
	const char *name;
	unsigned stride;
};
const char *unit(unsigned id);
const char *category(unsigned id);
//! How a memory gauge enters the accounting. Total: an OS figure. Owner: bytes of the
//! process total that one area owns, disjoint from every other owner and summed into
//! memory.attributed. Gpu: device resources, attributed only where the process total
//! contains them (GAGCore::ProcessMemory::gpuInProcess). Subset: an "of which" part of
//! an owner, never summed. Derived: computed by the collector from the others.
enum class MemoryRole : unsigned char
{
	NotMemory,
	Total,
	Owner,
	Gpu,
	Subset,
	Derived
};
MemoryRole memoryRole(unsigned id);
//! The figures memory sources report for one sample. Owner, Gpu and Subset gauges only.
struct MemoryTally
{
	std::array<std::uint64_t, ScopeCount> bytes{};
	std::array<bool, ScopeCount> present{};
	void set(Id scope, std::uint64_t value);
	void add(Id scope, std::uint64_t value);
	//! Move up to `value` bytes reported under `from` to `to`: an owner that a broader
	//! source already counted claims its part. `to` gains the whole value.
	void move(Id from, Id to, std::uint64_t value);
};
//! Called on the main thread during each window's memory sample. A source reads only
//! sizes, never changes what it measures, and must not register or unregister sources.
using MemorySource = void (*)(void *context, MemoryTally &out);
//! Bounded list (16); false when it is full. Main thread only.
bool registerMemorySource(MemorySource source, void *context);
//! Once it returns, the source is no longer called.
void unregisterMemorySource(MemorySource source, void *context);
using MemoryReader = GAGCore::ProcessMemory::Totals (*)();
const Descriptor &descriptor(unsigned id);
struct SlowTick
{
	std::uint64_t tick = 0, wallNs = 0, cpuNs = 0, waitNs = 0, ownerJoinNs = 0, lockNs = 0;
	std::array<std::uint64_t, 8> phaseWall{}, phaseCPU{};
};
enum BoundaryFlag : unsigned
{
	RendererChanged = 1,
	PresentationGap = 2,
	Suspended = 4,
	Resumed = 8
};
struct History;

struct Collector
{
	static constexpr unsigned MaxActors = 128;
	struct Totals
	{
		std::array<Metric, ScopeCount> scopes{};
		std::array<Metric, MaxActors> actors{};
	};
	// Only the collector that captures windows retains cumulative histograms.
	std::unique_ptr<Totals> totals;
	const Metric &cumulativeMetric(Id id) const;
  private:
	Totals &ensureTotals();
  public:
	std::array<Metric, ScopeCount> window{};
	std::array<std::uint64_t, ScopeCount> calls{};
	std::array<Actor, MaxActors> actors{};
	std::array<unsigned, 32> actorCache{};
	unsigned actorCount = 0, droppedActors = 0, phase = 0, depth = 0, droppedScopes = 0;
	std::uint64_t started = 0, windowStart = 0, lastPresentation = 0, lastInterval = 0;
	std::uint64_t session = 0, tickStart = 0, coverageTick = 0, lastTick = 0, budgetNs = 0,
				  presentationBudgetNs = 0;
	std::uint64_t saved = 0, failed = 0, superseded = 0;
	Budget workBudget{}, frameBudget{}, totalWorkBudget{}, totalFrameBudget{}, tickBudget{},
		totalTickBudget{};
	std::uint64_t lastTickBudget = 0;
	bool enabled = true, output = false, described = false, running = false;
	std::string mode = "startup";
	unsigned windowFlags = 0, totalFlags = 0;
	Clock clock = now;
	//! Process totals for the memory sample; tests inject their own.
	MemoryReader memoryReader = GAGCore::ProcessMemory::read;
	//! One memory sample per captured window: OS totals, registered sources and the
	//! attributed and unattributed remainder.
	bool sampleMemory = true;
	std::unique_ptr<History> history;
	std::array<SlowTick, 64> slowTicks{};
	void slowTick(const SlowTick &tick);
	std::array<std::uint64_t, 16> renderCounters{};
	std::uintptr_t renderDevice = 0;
	std::uint64_t renderGeneration = 0, displayedSceneTick = ~std::uint64_t(0);
	Collector();
	~Collector();
	Collector(Collector &&) noexcept;
	Collector &operator=(Collector &&) noexcept;
	//! Per scope: 1 = measured on this collector's thread, 2 = absorbed from the
	//! simulation thread (see absorb); exported as the record's thread attribution.
	std::array<std::uint8_t, ScopeCount> threads{};
	void reset();
	//! Move the simulation thread's current window into this collector and hand it
	//! this session's budget and sampling phase. The other thread must be paused.
	void absorb(Collector &other);
	int actor(int player, int team, int implementation, std::uint32_t generation);
	void record(Id id, std::uint64_t duration);
	void import(Id id, const Metric &metric);
	void gpuResult(std::uint64_t frame, std::uint64_t start, std::uint64_t duration,
				   bool renderPasses = false);
	void merge(Id id, const Moments &durations);
	void configure(std::uint64_t tick, std::uint64_t budget, std::uint64_t frameBudget,
				   const std::string &newMode);
	void presented();
	void capture(std::uint64_t tick, bool force = false, bool final = false);
	//! Record the memory gauges into the current window (capture calls it).
	void recordMemory();
	void describe(const std::string &metadata);
	void write(std::ostream &out, const char *record, std::uint64_t tick, bool cumulative);
};
// Fixed-size history; compaction preserves coverage and mergeable distributions.
struct Window
{
	std::uint64_t tickStart = 0, tickEnd = 0, startNs = 0, endNs = 0, windows = 1;
	std::uint64_t budgetNs = 0, presentationBudgetNs = 0;
	unsigned flags = 0;
	std::array<Metric, ScopeCount> metrics{};
	Budget work, frames, ticks;
	std::array<char, 24> mode{};
	void merge(const Window &other);
};
//! History size budget. The device profile chooses it from the device tier before the
//! first capture: the first choice stands, and returns false once a history exists
//! (that session keeps its size; the next Collector::reset applies the choice).
//! GLOB2_PERF_HISTORY_MIB (a positive integer) overrides it. Default 16 MiB.
constexpr std::size_t DefaultHistoryBytes = 16 * 1024 * 1024;
bool selectHistoryBytes(std::size_t bytes);
std::size_t historyBytes();
//! Forget the selection; tests only.
void resetHistorySelectionForTesting();
//! Windows retained in a history of the given size: at least 8, at most 65,535.
std::size_t historyCapacity(std::size_t bytes);
struct History
{
	std::array<SlowTick, 64> slowTicks{};
	std::size_t size = 0;
	std::uint64_t revision = 0;
	explicit History(std::size_t byteLimit = historyBytes());
	~History();
	History(const History &) = delete;
	History &operator=(const History &) = delete;
	std::size_t capacity() const { return slots.size(); }
	//! Heap and object bytes this history holds.
	std::size_t bytes() const;
	Window &window(std::size_t i) { return slots[order[i]]; }
	const Window &window(std::size_t i) const { return slots[order[i]]; }
	// Reserve a logical tail slot. The caller overwrites the complete window.
	Window &appendSlot();
	void append(Window &&value) { appendSlot() = std::move(value); }

  private:
	std::vector<Window> slots;
	std::vector<std::uint16_t> order;
};
Collector &collector();
//! Make collector() return c on the calling thread (null restores its own). The
//! simulation thread records into a collector its runner owns, so the main thread
//! can absorb it while the simulation is parked and after the thread ends.
void bindCollector(Collector *c);
// Worker callbacks publish explicit aggregates; suppress implicit thread-local histories.
void bindWorkerCollector();

// Stack is thread-local; background workers publish explicit aggregates instead.
class Scope
{
	Collector *c = nullptr;
	Scope *parent = nullptr;
	Id id;
	std::uint64_t start = 0, children = 0, excluded = 0;
	int actorIndex = -1;
	bool complete = true;

  public:
	explicit Scope(Id id, int actor = -1);
	~Scope();
	Scope(const Scope &) = delete;
	Scope &operator=(const Scope &) = delete;
	void stop();
};
} // namespace PerformanceTelemetry
#define PERF_JOIN_INNER(a, b) a##b
#define PERF_JOIN(a, b) PERF_JOIN_INNER(a, b)
#define PERF_SCOPE_TIME(id)                                                                        \
	PerformanceTelemetry::Scope PERF_JOIN(perfScope_, __LINE__)(PerformanceTelemetry::Id::id)
