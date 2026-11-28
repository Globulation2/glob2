// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>

// A few presentation workers for composition that the graphics thread never
// waits on. Tasks read only immutable snapshots or inputs copied for them and
// write only storage they own; the graphics thread collects finished results
// on a later frame. Hosts without threads run each task when it is submitted.
namespace BackgroundWork
{
// Work for what the view shows goes first; work ahead of the camera (pages
// around and beyond the view) runs only while no visible work waits.
// Small work that everything else waits on (such as the overview's whole-map
// base) goes First, ahead of queued visible work.
enum class Priority
{
	First,
	Visible,
	Ahead
};
// A task's cancellation flag, usually its job's own `cancelled` member
// (shared_ptr's aliasing constructor). Once it reads true the task never
// starts: a worker discards it, and purgeCancelled() drops it from the queue,
// releasing whatever its closure holds without waiting for a worker.
using Cancel = std::shared_ptr<const std::atomic<bool>>;
// Queues a task; tasks of one priority start in submission order.
void submit(std::function<void()> task, Priority priority = Priority::Visible, Cancel cancel = {});
// Drops every queued task whose flag is set and returns how many went. Their
// closures are destroyed on the calling thread, outside the queue's lock.
std::size_t purgeCancelled();
// Worker threads available (zero runs tasks inline).
unsigned workers();

// The pool's queue, without threads or locking: one deque per priority, each
// first in first out, served First, then Visible, then Ahead.
class Queue
{
  public:
	struct Task
	{
		std::function<void()> run;
		Cancel cancel;
		bool cancelled() const { return cancel && cancel->load(std::memory_order_relaxed); }
	};
	void push(Task task, Priority priority);
	// Takes the next task; false if none. A cancelled one comes out too, so
	// the caller can destroy it outside its lock instead of running it.
	bool pop(Task &task);
	// Moves cancelled tasks into `dropped` (the caller destroys them unlocked).
	std::size_t purge(std::deque<Task> &dropped);
	bool empty() const { return first.empty() && visible.empty() && ahead.empty(); }
	std::size_t size() const { return first.size() + visible.size() + ahead.size(); }
	void clear();

  private:
	std::deque<Task> first, visible, ahead;
};
}
