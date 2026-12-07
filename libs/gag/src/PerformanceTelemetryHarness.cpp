// SPDX-License-Identifier: GPL-3.0-or-later
#include "Glob2Test.h"
#include "ScopedEnvironment.h"
#include <algorithm>
#include <string>
#include <cstdint>
#include <PerformanceTelemetry.h>
#include <cmath>
#include <sstream>
#include <iostream>
#include <thread>
#include <vector>
using namespace PerformanceTelemetry;
static std::uint64_t timeNs;
static unsigned clockReads;
static std::uint64_t fakeClock()
{
	++clockReads;
	return timeNs;
}
static Metric &metric(Id id)
{
	return collector().window[unsigned(id)];
}
static void nested(unsigned remaining)
{
	Scope scope(Id::Tasks);
	++timeNs;
	if (remaining)
		nested(remaining - 1);
}
TEST_SUITE("PerformanceTelemetry")
{
	TEST_CASE("moments; nesting; work/sleep/present separation; budgets; jitter; sampling; "
			  "identity; capture and disabled control")
	{
		const auto originalClock = collector().clock;
		Moments a, b;
		a.add(10);
		a.add(20);
		b.add(30);
		b.add(40);
		a.merge(b);
		REQUIRE((a.count == 4 && a.total == 100 && a.mean == 25 && a.m2 == 500 && a.maximum == 40));
		Budget budget;
		for (auto n : {11, 12, 9, 15})
			budget.add(n, 10);
		REQUIRE((budget.exceeded == 3 && budget.excess == 8 && budget.longest == 2 &&
				 budget.worst == 5));
		auto &c = collector();
		c.clock = fakeClock;
		timeNs = 100;
		c.reset();
		c.output = false;
		c.configure(0, 10, 20, "play");
		{
			Scope loop(Id::Loop);
			Scope work(Id::Work);
			timeNs += 3;
			{
				Scope sleep(Id::Sleep);
				timeNs += 20;
			}
			{
				Scope present(Id::Present);
				timeNs += 10;
			}
			timeNs += 8;
		}
		REQUIRE((metric(Id::Loop).time.total == 41 && metric(Id::Work).time.total == 11));
		REQUIRE(c.workBudget.exceeded == 1);
		c.presented();
		timeNs += 20;
		c.presented();
		timeNs += 30;
		c.presented();
		REQUIRE((metric(Id::FrameInterval).time.mean == 25 && metric(Id::Jitter).time.mean == 10));
		REQUIRE(c.frameBudget.exceeded == 1);
		const auto readsBefore = clockReads;
		for (int i = 0; i < 128; ++i)
		{
			Scope query(Id::PathPoint);
			++timeNs;
		}
		REQUIRE(clockReads - readsBefore == 4);
		REQUIRE((metric(Id::PathPoint).calls == 128 && metric(Id::PathPoint).time.count == 2));
		const auto actor = c.actor(3, 2, 5, 0);
		REQUIRE(actor == c.actor(3, 2, 5, 0));
		REQUIRE(actor != c.actor(3, 2, 5, 1));
		{
			Scope ai(Id::AI, actor);
			timeNs += 5;
		}
		REQUIRE(c.actors[actor].window.time.total == 5);
		c.capture(511);
		CHECK_FALSE(c.totals);
		CHECK(c.cumulativeMetric(Id::Loop).calls == 0);
		REQUIRE(metric(Id::Loop).calls == 1);
		c.capture(512);
		REQUIRE((metric(Id::Loop).calls == 0 && c.cumulativeMetric(Id::Loop).calls == 1));
		REQUIRE(c.totals);
		CHECK(c.totals->actors[actor].time.total == 5);
		REQUIRE(c.phase == 1);
		for (int i = 0; i < 64; ++i)
		{
			Scope query(Id::PathPoint);
			++timeNs;
		}
		REQUIRE(metric(Id::PathPoint).time.count == 1);
		c.configure(513, 0, 0, "uncapped");
		REQUIRE((!c.lastPresentation && !c.lastInterval));
		{
			Scope work(Id::Work);
			timeNs += 100;
		}
		REQUIRE(c.workBudget.count == 0);
		timeNs += 5000000000ULL;
		c.capture(513);
		REQUIRE(metric(Id::Work).calls == 0);
		std::ostringstream out;
		c.write(out, "TEST", 513, true);
		REQUIRE(out.str().find("estimated_total_ns=") != std::string::npos);
		REQUIRE(out.str().find("player=3 team=2 implementation=5 generation=0") !=
				std::string::npos);
		c.enabled = false;
		{
			Scope disabled(Id::Loop);
			++timeNs;
		}
		REQUIRE(metric(Id::Loop).calls == 0);

		c.reset();
		c.output = false;
		nested(70);
		REQUIRE((c.depth == 0 && c.droppedScopes == 7 && metric(Id::Tasks).calls == 71));
		REQUIRE((metric(Id::Tasks).time.count == 64 && !metric(Id::Tasks).selfComplete));
		Moments large;
		large.add((std::uint64_t(1) << 55) + 1);
		REQUIRE(large.total == (std::uint64_t(1) << 55) + 1);
		std::ostringstream incomplete;
		c.write(incomplete, "TEST", 0, false);
		REQUIRE(incomplete.str().find("total_ns=na") != std::string::npos);
		MESSAGE("Collector bytes: " << sizeof(Collector));
		c.reset();
		c.clock = originalClock;
	}
	TEST_CASE("a bound simulation collector is absorbed with thread attribution, actors and budget")
	{
		auto &main = collector();
		const auto originalClock = main.clock;
		main.clock = fakeClock;
		timeNs = 1000;
		main.reset();
		main.output = false;
		main.configure(0, 5, 16, "live");
		Collector simulation;
		simulation.clock = fakeClock;
		simulation.reset();
		// The simulation thread records into the collector bound for it.
		std::thread(
			[&]
			{
				bindCollector(&simulation);
				REQUIRE(&collector() == &simulation);
				const int ai = collector().actor(1, 1, 2, 0);
				{
					Scope work(Id::Work);
					Scope tick(Id::Tasks, ai);
					timeNs += 7;
				}
				bindCollector(nullptr);
			})
			.join();
		REQUIRE(&collector() == &main);
		{
			Scope draw(Id::Present);
			timeNs += 2;
		}
		main.absorb(simulation);
		CHECK(main.window[unsigned(Id::Tasks)].calls == 1);
		CHECK(main.window[unsigned(Id::Work)].calls == 1);
		CHECK(simulation.window[unsigned(Id::Tasks)].calls == 0);
		CHECK(main.workBudget.exceeded == 0); // the simulation had no budget yet
		CHECK(simulation.budgetNs == main.budgetNs);
		REQUIRE(main.actorCount == 1);
		CHECK((main.actors[0].player == 1 && main.actors[0].window.calls == 1));
		CHECK(simulation.actors[0].window.calls == 0);
		std::ostringstream out;
		main.write(out, "TEST", 0, false);
		CHECK(out.str().find("scope=simulation.tasks thread=simulation") != std::string::npos);
		CHECK(out.str().find("scope=render.present thread=main") != std::string::npos);
		// With the budget handed over, simulation work is judged against it.
		std::thread(
			[&]
			{
				bindCollector(&simulation);
				{
					Scope work(Id::Work);
					timeNs += 9;
				}
				bindCollector(nullptr);
			})
			.join();
		main.absorb(simulation);
		CHECK(main.workBudget.exceeded == 1);
		main.reset();
		main.clock = originalClock;
	}
}

TEST_SUITE("PerformanceTelemetry")
{
	TEST_CASE("nested wall measurements exclude children and leave CPU fields unavailable")
	{
		auto &c = collector();
		const auto original = c.clock;
		c.clock = fakeClock;
		timeNs = 100;
		c.reset();
		c.output = false;
		{
			Scope parent(Id::Tick);
			timeNs += 1000;
			{
				Scope child(Id::Units);
				timeNs += 3000;
			}
			timeNs += 1000;
		}
		const auto &m = metric(Id::Tick);
		CHECK(m.time.total == 5000);
		CHECK(m.self == 2000);
		CHECK(metric(Id::Units).time.total == 3000);
		CHECK(m.cpuSamples == 0);
		CHECK(m.cpuNs == 0);
		CHECK(m.selfCPU == 0);
		std::ostringstream output;
		c.write(output, "GLOB2_PERF_SAMPLE", 1, false);
		CHECK(output.str().find("cpu_samples=0 cpu_total_ns=na") != std::string::npos);
		c.reset();
		c.clock = original;
	}
	TEST_CASE("descriptors distinguish GPU clocks and frame aggregate populations")
	{
		auto c = std::make_unique<Collector>();
		c->output = true;
		std::ostringstream output;
		struct Restore
		{
			std::streambuf *original;
			~Restore() { std::cout.rdbuf(original); }
		} restore{std::cout.rdbuf(output.rdbuf())};
		c->describe("test=descriptors");
		std::istringstream lines(output.str());
		std::string line;
		bool elapsed = false, timestamp = false, latency = false, wall = false;
		while (std::getline(lines, line))
		{
			if (line.find("scope=render.gpu.execution ") != std::string::npos)
			{
				elapsed = true;
				CHECK(line.find("source=gpu_elapsed_query") != std::string::npos);
				CHECK(line.find("population=sampled_gpu_frames") != std::string::npos);
			}
			if (line.find("scope=render.gpu.render_passes ") != std::string::npos)
			{
				timestamp = true;
				CHECK(line.find("source=gpu_timestamp_query") != std::string::npos);
			}
			if (line.find("scope=render.capture_latency ") != std::string::npos)
			{
				latency = true;
				CHECK(line.find("population=presented_frame_counter_deltas") != std::string::npos);
			}
			if (line.find("scope=simulation.units ") != std::string::npos)
			{
				wall = true;
				CHECK(line.find("source=monotonic_wall") != std::string::npos);
			}
		}
		CHECK(elapsed);
		CHECK(timestamp);
		CHECK(latency);
		CHECK(wall);
	}
	TEST_CASE("histogram merges preserve population and percentile estimates")
	{
		Moments a, b;
		for (auto value : {0, 1, 2, 3, 100})
			a.add(value);
		b.add(200);
		a.merge(b);
		std::uint64_t count = 0;
		for (auto n : a.histogram)
			count += n;
		CHECK(count == 6);
		CHECK(a.total == 306);
		CHECK(a.percentile(.5) == 2); // [2, 2]: the slot holds one value (old layout: 3)
		CHECK(a.percentileUpper(.5) == 2);
		CHECK(a.percentile(.99) == 200); // capped at the maximum
		CHECK(a.percentileUpper(.99) == 200);
	}
	TEST_CASE("histogram slots split each power of two at its midpoint and cap at 2^39")
	{
		const std::pair<std::uint64_t, unsigned> cases[] = {
			{0, 0},	  {1, 2},	{2, 4},	  {3, 5},	{4, 6},	  {5, 6},	{6, 7},
			{7, 7},	  {8, 8},	{11, 8},  {12, 9},	{15, 9},  {16, 10}, {23, 10},
			{24, 11}, {31, 11}, {32, 12}, {(std::uint64_t(1) << 39) - 1, 79},
			{std::uint64_t(1) << 39, 80}, {~std::uint64_t(0), 80}};
		for (const auto &[value, slot] : cases)
		{
			CAPTURE(value);
			CHECK(histogramSlot(value) == slot);
			CHECK(slotLower(slot) <= value);
			CHECK(value <= slotUpper(slot));
		}
		static_assert(HistogramSlots == 82);
		static_assert(histogramSlot(~std::uint64_t(0)) < HistogramSlots - 1);
		// Adjacent slots tile the whole range without gaps (slots 1 and 3 never hold values).
		for (unsigned slot = 4; slot < 2 * MaxPower; ++slot)
			CHECK(slotLower(slot + 1) == slotUpper(slot) + 1);
	}
	TEST_CASE("percentiles report the geometric middle within 22.5 percent and never exceed the maximum")
	{
		std::uint64_t state = 0x9e3779b97f4a7c15ULL;
		const auto next = [&]
		{
			state ^= state << 13;
			state ^= state >> 7;
			state ^= state << 17;
			return state;
		};
		for (unsigned trial = 0; trial < 2000; ++trial)
		{
			// One value per trial isolates the slot estimate from rank effects.
			const auto value = (next() >> (next() % 60)) | 1;
			Moments m;
			m.add(value);
			m.maximum = ~std::uint64_t(0); // the cap would hide the estimate
			const auto estimate = m.percentile(.5);
			CAPTURE(value);
			CHECK(estimate >= slotLower(histogramSlot(value)));
			if (value < (std::uint64_t(1) << 39))
				CHECK(std::abs(double(estimate) - double(value)) <= 0.225 * double(value) + 1);
		}
		Moments many;
		std::vector<std::uint64_t> values;
		for (unsigned i = 0; i < 5000; ++i)
		{
			values.push_back(next() % 10000000 + 1);
			many.add(values.back());
		}
		std::sort(values.begin(), values.end());
		for (double f : {.5, .95, .99})
		{
			const auto truth = double(values[std::size_t(std::ceil(f * values.size())) - 1]);
			CHECK(std::abs(double(many.percentile(f)) - truth) <= 0.225 * truth);
			CHECK(many.percentile(f) <= many.maximum);
			CHECK(many.percentileUpper(f) >= truth);
			CHECK(many.percentileUpper(f) <= many.maximum);
		}
	}
	TEST_CASE("merging histograms equals adding every value to one")
	{
		Moments a, b, all;
		for (std::uint64_t v = 0; v < 4000; v += 7)
		{
			(v % 3 ? a : b).add(v * v);
			all.add(v * v);
		}
		a.merge(b);
		CHECK(a.histogram == all.histogram);
		CHECK(a.count == all.count);
		CHECK(a.total == all.total);
		CHECK(a.maximum == all.maximum);
	}
	TEST_CASE("byte and count scopes export value percentiles and histograms")
	{
		auto c = std::make_unique<Collector>();
		c->clock = fakeClock;
		timeNs = 100;
		c->reset();
		c->output = false;
		c->record(Id::RenderMemory, 1000);
		c->record(Id::RenderMemory, 3000);
		std::ostringstream out;
		c->write(out, "GLOB2_PERF_SAMPLE", 1, false);
		const auto text = out.str();
		const auto line = text.substr(text.find("scope=render.resource_bytes"));
		CHECK(line.find(" unit=bytes") != std::string::npos);
		CHECK(line.find(" p50_value=") != std::string::npos);
		CHECK(line.find(" p99_value=") != std::string::npos);
		const auto h = line.find("histogram=\"");
		REQUIRE(h != std::string::npos);
		const auto end = line.find('"', h + 11);
		const auto list = line.substr(h + 11, end - h - 11);
		CHECK(std::count(list.begin(), list.end(), ',') == int(HistogramSlots) - 1);
	}
	TEST_CASE("slow ticks retain the largest observations across absorption and reset")
	{
		auto owner = std::make_unique<Collector>(), worker = std::make_unique<Collector>();
		std::vector<std::pair<std::uint64_t, std::uint64_t>> expected, actual;
		for (unsigned i = 0; i < 512; ++i)
		{
			const auto wall = std::uint64_t((i * 37) % 521 + 1);
			SlowTick tick{i, wall, i + 10};
			(i < 256 ? worker : owner)->slowTick(tick);
			expected.emplace_back(wall, tick.cpuNs);
		}
		owner->absorb(*worker);
		for (const auto &tick : owner->slowTicks)
			actual.emplace_back(tick.wallNs, tick.cpuNs);
		std::sort(expected.rbegin(), expected.rend());
		expected.resize(64);
		std::sort(actual.rbegin(), actual.rend());
		CHECK(actual == expected);
		for (const auto &tick : worker->slowTicks)
			CHECK(tick.wallNs == 0);
		worker->slowTick({600, 1000, 42});
		owner->reset();
		owner->absorb(*worker);
		CHECK(std::count_if(owner->slowTicks.begin(), owner->slowTicks.end(),
							[](const auto &t) { return t.wallNs != 0; }) == 1);
		CHECK(std::find_if(owner->slowTicks.begin(), owner->slowTicks.end(),
						   [](const auto &t) { return t.wallNs == 1000 && t.cpuNs == 42; }) !=
			  owner->slowTicks.end());
	}
	TEST_CASE("bounded history compacts complete coverage without losing counts or moments")
	{
		for (const std::size_t mib : {8, 16, 32})
		{
		CAPTURE(mib);
		auto history = std::make_unique<History>(mib * 1024 * 1024);
		const auto capacity = history->capacity();
		CHECK(history->bytes() <= mib * 1024 * 1024);
		CHECK(capacity >= mib * 3); // about 31, 62 and 124 windows with today's scopes
		const auto n = capacity * 4;
		for (std::size_t i = 0; i < n; ++i)
		{
			Window w;
			w.tickStart = i;
			w.tickEnd = i + 1;
			w.startNs = i * 10;
			w.endNs = (i + 1) * 10;
			auto &m = w.metrics[unsigned(Id::Tick)];
			m.calls = 1;
			m.time.add(10);
			m.cpuSamples = 1;
			m.cpuNs = 4;
			history->append(std::move(w));
			CHECK(history->size <= capacity);
		}
		Moments combined;
		std::uint64_t ticks = 0, calls = 0, cpu = 0, end = 0;
		bool coarsened = false;
		for (std::size_t i = 0; i < history->size; ++i)
		{
			const auto &w = history->window(i);
			CHECK(w.tickStart == end);
			end = w.tickEnd;
			combined.merge(w.metrics[unsigned(Id::Tick)].time);
			calls += w.metrics[unsigned(Id::Tick)].calls;
			cpu += w.metrics[unsigned(Id::Tick)].cpuNs;
			ticks += w.tickEnd - w.tickStart;
			coarsened |= w.windows > 1;
		}
		CHECK(ticks == n);
		CHECK(calls == n);
		CHECK(cpu == n * 4);
		CHECK(combined.total == n * 10);
		CHECK(combined.count == n);
		CHECK(combined.mean == 10);
		CHECK(coarsened);
		CHECK(history->size == capacity);
		}
	}
	TEST_CASE("history capacity has a floor of eight windows and follows the byte budget")
	{
		CHECK(historyCapacity(0) == 8);
		CHECK(historyCapacity(1024) == 8);
		CHECK(historyCapacity(std::size_t(1) << 40) == 65535);
		CHECK(historyCapacity(32u << 20) > historyCapacity(16u << 20));
		CHECK(historyCapacity(16u << 20) > historyCapacity(8u << 20));
		CHECK(std::make_unique<History>(1024)->capacity() == 8);
	}
	TEST_CASE("history budget: environment override, first choice stands, late choice waits for reset")
	{
		resetHistorySelectionForTesting();
		{
			glob2test::ScopedEnvironment env("GLOB2_PERF_HISTORY_MIB", "8");
			CHECK(historyBytes() == 8u << 20);
		}
		CHECK(historyBytes() == DefaultHistoryBytes);
		auto c = std::make_unique<Collector>();
		c->clock = fakeClock;
		timeNs = 100;
		c->reset();
		c->output = false;
		c->capture(1, true);
		REQUIRE(c->history);
		CHECK(c->history->capacity() == historyCapacity(DefaultHistoryBytes));
		// A history exists: the choice is refused for this session but kept.
		CHECK_FALSE(selectHistoryBytes(32u << 20));
		CHECK(c->history->capacity() == historyCapacity(DefaultHistoryBytes));
		c->reset();
		c->capture(2, true);
		CHECK(c->history->capacity() == historyCapacity(32u << 20));
		// The first choice stands.
		CHECK_FALSE(selectHistoryBytes(8u << 20));
		CHECK(historyBytes() == 32u << 20);
		c.reset();
		resetHistorySelectionForTesting();
		CHECK(selectHistoryBytes(8u << 20));
		CHECK(historyBytes() == 8u << 20);
		resetHistorySelectionForTesting();
	}
	TEST_CASE("history compaction preserves surviving physical slots")
	{
		auto history = std::make_unique<History>(8u << 20);
		const auto capacity = history->capacity();
		std::vector<const Window *> addresses(capacity);
		for (std::size_t i = 0; i < capacity; ++i)
		{
			auto w = std::make_unique<Window>();
			w->tickStart = i;
			w->tickEnd = i + 1;
			w->startNs = i * 10;
			w->endNs = (i + 1) * 10;
			history->append(std::move(*w));
			addresses[i] = &history->window(i);
		}
		auto w = std::make_unique<Window>();
		w->tickStart = capacity;
		w->tickEnd = capacity + 1;
		w->startNs = capacity * 10;
		w->endNs = (capacity + 1) * 10;
		history->append(std::move(*w));
		CHECK(&history->window(0) == addresses[0]);
		CHECK(history->window(0).windows == 2);
		for (std::size_t i = 1; i + 1 < capacity; ++i)
			CHECK(&history->window(i) == addresses[i + 1]);
		CHECK(&history->window(capacity - 1) == addresses[1]);
	}
	TEST_CASE("capture fully overwrites recycled slots and late GPU lookup follows logical history")
	{
		auto c = std::make_unique<Collector>();
		c->clock = fakeClock;
		timeNs = 100;
		c->reset();
		c->output = false;
		c->mode = "long previous mode";
		c->budgetNs = 7;
		c->presentationBudgetNs = 11;
		const auto previousWindow = [&](std::size_t tick)
		{
			c->windowFlags = Suspended;
			c->workBudget.add(15, 7);
			c->frameBudget.add(20, 11);
			c->tickBudget.add(30, 7);
			c->record(Id::GPUTime, 10);
			timeNs += 1000000000ULL;
			c->capture(tick, true);
		};
		previousWindow(1);
		const auto capacity = c->history->capacity();
		for (std::size_t i = 1; i < capacity; ++i)
			previousWindow(i + 1);
		c->mode = "live";
		c->budgetNs = 0;
		c->presentationBudgetNs = 0;
		timeNs += 1000000000ULL;
		c->capture(capacity + 1, true);
		const auto &tail = c->history->window(c->history->size - 1);
		CHECK(tail.windows == 1);
		CHECK(tail.flags == 0);
		CHECK(tail.budgetNs == 0);
		CHECK(tail.presentationBudgetNs == 0);
		CHECK(tail.work.count == 0);
		CHECK(tail.frames.count == 0);
		CHECK(tail.ticks.count == 0);
		CHECK(tail.metrics[unsigned(Id::GPUTime)].calls == 0);
		std::array<char, 24> mode{};
		std::copy_n("live", 4, mode.begin());
		CHECK(tail.mode == mode);
		for (std::size_t i = 0; i < capacity * 2; ++i)
		{
			timeNs += 1000000000ULL;
			c->capture(capacity + 2 + i, true);
		}
		// After repeated compaction, logical ordering differs from physical slots.
		// A delayed GPU result must still find the interval containing its timestamp.
		const auto &target = c->history->window(1);
		const auto start = c->started + target.startNs + 1;
		const auto before = target.metrics[unsigned(Id::GPUTime)].time.total;
		c->gpuResult(9, start, 300);
		CHECK(c->history->window(1).metrics[unsigned(Id::GPUTime)].time.total == before + 300);
		CHECK(c->history->window(c->history->size - 1).metrics[unsigned(Id::GPUTime)].calls == 0);
		CHECK(c->cumulativeMetric(Id::GPUTime).time.total == capacity * 10 + 300);
	}
	TEST_CASE("one-second windows retain history without exports and late GPU samples update "
			  "original windows")
	{
		auto &c = collector();
		const auto clock = c.clock;
		c.clock = fakeClock;
		timeNs = 100;
		c.reset();
		c.output = false;
		c.configure(0, 0, 0, "headless");
		c.record(Id::Tick, 10);
		timeNs += 1000000000ULL;
		c.capture(30);
		REQUIRE(c.history);
		REQUIRE(c.history->size == 1);
		// A restored history can receive a late result before its first local capture.
		c.totals.reset();
		c.gpuResult(7, 101, 300);
		CHECK(c.history->window(0).metrics[unsigned(Id::GPUTime)].time.total == 300);
		CHECK(c.cumulativeMetric(Id::GPUTime).time.total == 300);
		c.capture(30, true, true);
		CHECK(c.cumulativeMetric(Id::GPUTime).time.total == 300);
		c.reset();
		CHECK_FALSE(c.history);
		c.clock = clock;
	}
	TEST_CASE("memory sample: attributed and unattributed arithmetic, negative clamp, sources")
	{
		static GAGCore::ProcessMemory::Totals totals;
		struct Owners
		{
			std::uint64_t telemetryless = 0;
			unsigned calls = 0;
		};
		static const auto source = [](void *context, MemoryTally &out)
		{
			auto &owners = *static_cast<Owners *>(context);
			++owners.calls;
			// An owner and a subset of it: only the owner counts.
			out.add(Id::MemoryTelemetry, owners.telemetryless);
			out.set(Id::MemoryAttributed, 999999); // Derived: ignored
		};
		auto c = std::make_unique<Collector>();
		c->clock = fakeClock;
		c->memoryReader = [] { return totals; };
		timeNs = 100;
		c->reset();
		c->output = false;
		Owners owners{1000};
		REQUIRE(registerMemorySource(source, &owners));
		totals = {};
		totals.footprint = std::uint64_t(1) << 30;
		totals.heapInUse = std::uint64_t(1) << 29;
		totals.peak = std::uint64_t(3) << 29;
		totals.fileBacked = std::uint64_t(1) << 20;
		glob2test::ScopedEnvironment gpu("GLOB2_PERF_MEMORY_GPU_IN_PROCESS", "0");
		c->capture(1, true);
		REQUIRE(c->history);
		const auto &w = c->history->window(0).metrics;
		const auto value = [&](Id id) { return w[unsigned(id)].time.maximum; };
		const auto telemetry = value(Id::MemoryTelemetry);
		CHECK(telemetry == 1000 + sizeof(Collector) + sizeof(Collector::Totals) + c->history->bytes());
		CHECK(w[unsigned(Id::MemoryTelemetry)].calls == 1);
		CHECK(value(Id::MemoryAttributed) == telemetry + (std::uint64_t(1) << 20));
		CHECK(value(Id::MemoryFileBacked) == (std::uint64_t(1) << 20));
		CHECK(value(Id::MemoryAttributed) + value(Id::MemoryUnattributed) == value(Id::MemoryFootprint));
		CHECK(value(Id::MemoryNonHeap) == (std::uint64_t(1) << 29));
		CHECK(value(Id::MemoryUnattributedHeap) == (std::uint64_t(1) << 29) - telemetry);
		CHECK(value(Id::MemoryPeak) == (std::uint64_t(3) << 29));
		CHECK(w[unsigned(Id::MemoryUnattributedNegative)].calls == 0);
		CHECK(w[unsigned(Id::MemoryGPUDriver)].calls == 0); // absent, not zero
		CHECK(w[unsigned(Id::MemorySample)].calls == 1);
		CHECK(std::string(unit(unsigned(Id::MemoryFootprint))) == "bytes");
		CHECK(std::string(unit(unsigned(Id::MemoryUnattributedNegative))) == "count");
		CHECK(std::string(unit(unsigned(Id::MemorySample))) == "ns");
		CHECK(std::string(category(unsigned(Id::MemoryFootprint))) == "memory");
		CHECK(memoryRole(unsigned(Id::MemoryTelemetry)) == MemoryRole::Owner);
		CHECK(memoryRole(unsigned(Id::Tick)) == MemoryRole::NotMemory);
		// Double counting: attributed exceeds the footprint; clamp and count it.
		owners.telemetryless = std::uint64_t(2) << 30;
		timeNs += 1000;
		c->capture(2, true);
		const auto &late = c->history->window(1).metrics;
		CHECK(late[unsigned(Id::MemoryUnattributed)].time.maximum == 0);
		CHECK(late[unsigned(Id::MemoryUnattributedNegative)].calls == 1);
		CHECK(late[unsigned(Id::MemoryUnattributedHeap)].time.maximum == 0);
		CHECK(owners.calls == 2); // one sample per window
		// An unregistered source stops contributing.
		unregisterMemorySource(source, &owners);
		timeNs += 1000;
		c->capture(3, true);
		CHECK(owners.calls == 2);
		CHECK(c->history->window(2).metrics[unsigned(Id::MemoryTelemetry)].time.maximum ==
			  sizeof(Collector) + sizeof(Collector::Totals) + c->history->bytes());
		// Without an OS footprint, only what the sources report is recorded.
		totals = {};
		timeNs += 1000;
		c->capture(4, true);
		const auto &none = c->history->window(3).metrics;
		CHECK(none[unsigned(Id::MemoryFootprint)].calls == 0);
		CHECK(none[unsigned(Id::MemoryUnattributed)].calls == 0);
		CHECK(none[unsigned(Id::MemoryAttributed)].calls == 1);
	}
	TEST_CASE("memory sample: GPU bytes count only where the process total contains them")
	{
		struct Gpu
		{
			static void source(void *, MemoryTally &out) { out.set(Id::RenderMemory, 0); }
		};
		CHECK(memoryRole(unsigned(Id::MemoryFootprint)) == MemoryRole::Total);
		{
			glob2test::ScopedEnvironment on("GLOB2_PERF_MEMORY_GPU_IN_PROCESS", "1");
			CHECK(GAGCore::ProcessMemory::gpuInProcess());
		}
		{
			glob2test::ScopedEnvironment off("GLOB2_PERF_MEMORY_GPU_IN_PROCESS", "0");
			CHECK_FALSE(GAGCore::ProcessMemory::gpuInProcess());
		}
		(void)&Gpu::source;
	}
	TEST_CASE("the process memory reader reports this process on Linux")
	{
#if defined(__linux__)
		const auto totals = GAGCore::ProcessMemory::read();
		REQUIRE(totals.footprint);
		CHECK(*totals.footprint > 1024 * 1024);
		REQUIRE(totals.peak);
		CHECK(*totals.peak >= *totals.footprint / 2);
#else
		(void)GAGCore::ProcessMemory::read();
#endif
	}
}
