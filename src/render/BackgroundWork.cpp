// SPDX-License-Identifier: GPL-3.0-or-later
#include "BackgroundWork.h"
#include <ThreadSupport.h>
#include <algorithm>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace BackgroundWork
{
void Queue::push(Task task, Priority priority)
{
	(priority == Priority::First ? first : priority == Priority::Visible ? visible : ahead).push_back(std::move(task));
}

bool Queue::pop(Task &task)
{
	for (auto *queue : {&first, &visible, &ahead})
		if (!queue->empty())
		{
			task = std::move(queue->front());
			queue->pop_front();
			return true;
		}
	return false;
}

std::size_t Queue::purge(std::deque<Task> &dropped)
{
	const std::size_t before = dropped.size();
	for (auto *queue : {&first, &visible, &ahead})
	{
		auto kept = std::stable_partition(queue->begin(), queue->end(), [](const Task &task) { return !task.cancelled(); });
		std::move(kept, queue->end(), std::back_inserter(dropped));
		queue->erase(kept, queue->end());
	}
	return dropped.size() - before;
}

void Queue::clear()
{
	first.clear();
	visible.clear();
	ahead.clear();
}
}

namespace
{
// GLOB2_BACKGROUND_RENDER_WORKERS (1-64) overrides the default for measurements.
unsigned workerCount()
{
	if (const char *value = std::getenv("GLOB2_BACKGROUND_RENDER_WORKERS"))
	{
		char *end = nullptr;
		const unsigned long count = std::strtoul(value, &end, 10);
		if (end != value && !*end && count >= 1 && count <= 64)
			return unsigned(count);
	}
	// At normal speed the simulation needs about a core. Beyond four workers the
	// graphics thread's launch and install budgets, not the workers, set the pace.
	return std::clamp(std::thread::hardware_concurrency() / 2, 2u, 4u);
}

class Pool
{
  public:
	Pool()
	{
		if constexpr (!GAGCore::ThreadSupport::available)
			return;
		const unsigned count = workerCount();
		try
		{
			for (unsigned i = 0; i < count; ++i)
				threads.push_back(GAGCore::ThreadSupport::launch([this] { work(); },
				                                                  GAGCore::ThreadSupport::ThreadRole::Background));
		}
		catch (const std::system_error &)
		{
			// Fewer workers only slow composition; with none, tasks run inline.
		}
	}
	~Pool()
	{
		BackgroundWork::Queue dropped;
		{
			std::lock_guard lock(mutex);
			stop = true;
			std::swap(dropped, queue);
		}
		wake.notify_all();
		for (auto &thread : threads)
			thread.join();
	}
	void submit(std::function<void()> task, BackgroundWork::Priority priority, BackgroundWork::Cancel cancel)
	{
		if (threads.empty())
		{
			if (!cancel || !cancel->load(std::memory_order_relaxed))
				task();
			return;
		}
		{
			std::lock_guard lock(mutex);
			queue.push({std::move(task), std::move(cancel)}, priority);
		}
		wake.notify_one();
	}
	std::size_t purgeCancelled()
	{
		std::deque<BackgroundWork::Queue::Task> dropped;
		{
			std::lock_guard lock(mutex);
			queue.purge(dropped);
		}
		return dropped.size(); // Destroyed here, unlocked.
	}
	unsigned workers() const { return unsigned(threads.size()); }

  private:
	void work()
	{
		for (;;)
		{
			BackgroundWork::Queue::Task task;
			{
				std::unique_lock lock(mutex);
				wake.wait(lock, [&] { return stop || !queue.empty(); });
				if (stop)
					return;
				queue.pop(task);
			}
			if (task.cancelled())
				continue; // Its closure goes here, unlocked.
			try
			{
				task.run();
			}
			catch (...)
			{
				// Tasks report their own failures; a worker never stops for one.
			}
		}
	}
	std::mutex mutex;
	std::condition_variable wake;
	BackgroundWork::Queue queue;
	std::vector<std::thread> threads;
	bool stop = false;
};

Pool &pool()
{
	static Pool instance;
	return instance;
}
}

namespace BackgroundWork
{
void submit(std::function<void()> task, Priority priority, Cancel cancel)
{
	pool().submit(std::move(task), priority, std::move(cancel));
}
std::size_t purgeCancelled() { return pool().purgeCancelled(); }
unsigned workers() { return pool().workers(); }
}
