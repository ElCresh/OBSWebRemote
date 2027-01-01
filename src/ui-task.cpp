// ui-task.cpp — vedi ui-task.hpp.

#include "ui-task.hpp"

#include <obs.h>

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

static std::mutex              g_task_mu;
static std::condition_variable g_task_cv;
static bool                    g_accepting = false;
// Cambia a ogni annullamento: un task accodato prima di uno stop non viene
// eseguito nemmeno se il server e' gia' ripartito.
static uint64_t                g_epoch = 0;

namespace {
struct Task {
	std::function<void()> fn;
	uint64_t              epoch = 0;
	bool                  done  = false;
};
using TaskPtr = std::shared_ptr<Task>;
} // namespace

// Thread UI.
static void run_task(void *param)
{
	std::unique_ptr<TaskPtr> holder(static_cast<TaskPtr *>(param));
	TaskPtr                  task = *holder;
	{
		std::lock_guard<std::mutex> lk(g_task_mu);
		if (!g_accepting || task->epoch != g_epoch)
			return;
	}
	task->fn();
	{
		std::lock_guard<std::mutex> lk(g_task_mu);
		task->done = true;
	}
	g_task_cv.notify_all();
}

static TaskPtr enqueue(std::function<void()> fn)
{
	auto task = std::make_shared<Task>();
	task->fn  = std::move(fn);
	{
		std::lock_guard<std::mutex> lk(g_task_mu);
		if (!g_accepting)
			return nullptr;
		task->epoch = g_epoch;
	}
	obs_queue_task(OBS_TASK_UI, run_task, new TaskPtr(task), false);
	return task;
}

bool ui_task_run_sync(std::function<void()> fn)
{
	TaskPtr task = enqueue(std::move(fn));
	if (!task)
		return false;

	std::unique_lock<std::mutex> lk(g_task_mu);
	g_task_cv.wait(lk, [&] { return task->done || task->epoch != g_epoch; });
	return task->done;
}

void ui_task_post(std::function<void()> fn)
{
	enqueue(std::move(fn));
}

void ui_tasks_enable()
{
	std::lock_guard<std::mutex> lk(g_task_mu);
	g_accepting = true;
}

void ui_tasks_cancel()
{
	{
		std::lock_guard<std::mutex> lk(g_task_mu);
		g_accepting = false;
		++g_epoch;
	}
	g_task_cv.notify_all();
}
