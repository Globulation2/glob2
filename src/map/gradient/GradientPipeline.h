// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "field/GradientWorkspace.h"
#include "field/GradientDeviceService.h"
#include "sim/snapshot/WorldSnapshot.h"
#include "SnapshotGradient.h"
#include "ComputeExecutor.h"
#include "AdaptiveGradientState.h"
#include "TeamCapacity.h"
#include "MovementClass.h"
#include <algorithm>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <type_traits>
#include <vector>
#include <unordered_map>

// Owner reserves and publishes at fixed ticks. Workers own private outputs and
// immutable inputs until join; physical completion never selects publication.
class GradientPipeline
{
  public:
	struct DeviceJob
	{
		std::shared_ptr<gradient_kernel::OwnedGradientField> field;
		std::shared_ptr<gradient_kernel::OpenCLRequiredControl> control;
		std::atomic<bool> canceled{false};
	};
	struct Job
	{
		std::optional<SimulationSnapshot::Handle> snapshotLease;
		std::uint16_t **slot = nullptr;
		std::unique_ptr<std::uint16_t[]> data;
		std::shared_ptr<gradient_kernel::OwnedDestinations> destinations;
		int swim = 0;
		std::uint64_t due = 0, executorDue = 0;
		bool superseded = false, done = false;
		std::exception_ptr error;
		gradient_preparation::Request request;
        std::optional<GradientFieldKey> adaptiveKey;
        AdaptiveGradientState::Capture adaptiveCapture;
        std::uint64_t preparedGoalCount=0; // Worker output; read only after join.
        bool legacyAssociation=false; // Only imported pre178 queues may overlap one logical key.
        std::uint8_t workReason=255; // Observer-only, deliberately not persisted.
		gradient_preparation::CrowdingScratch *crowding = nullptr;
		ComputeExecutor::Batch batch;
		GradientPipeline *owner = nullptr;
		std::function<void(Job &)> seed;
		// Allocated only for GPU-configured submissions, never CPU jobs.
		std::unique_ptr<DeviceJob> device;
	};
	struct PendingSnapshot
	{
		std::uint16_t **slot;
		const std::uint16_t *data;
		unsigned remaining;
		bool superseded;
        std::optional<GradientFieldKey> adaptiveKey;
        AdaptiveGradientState::Capture adaptiveCapture;
        std::uint64_t preparedGoalCount=0; // Worker output; read only after join.
        bool legacyAssociation=false; // Only imported pre178 queues may overlap one logical key.
		int swim=0; // Captured preparation cost, independent of the destination access.
        std::shared_ptr<const gradient_kernel::OwnedDestinations> destinations;
	};
	struct RestoredSnapshot
	{
		std::uint16_t **slot;
		int swim;
		unsigned remaining;
		bool superseded;
		std::unique_ptr<std::uint16_t[]> data;
        std::optional<GradientFieldKey> adaptiveKey;
        AdaptiveGradientState::Capture adaptiveCapture;
        std::uint64_t preparedGoalCount=0; // Worker output; read only after join.
        bool legacyAssociation=false; // Only imported pre178 queues may overlap one logical key.
        std::shared_ptr<gradient_kernel::OwnedDestinations> destinations;
	};
	using Work = std::function<void(Job &, GradientWorkspace &)>;
	using AsyncWork = std::function<std::shared_ptr<gradient_kernel::OwnedGradientField>(
		Job &, gradient_kernel::PlanDecision)>;
	std::function<void(Job&)> onPublished;
    std::function<void(Job&)> onSuperseded;
    // Warm natural ground jobs share the batch with one FIFO admission.
    static constexpr unsigned MaxJobsPerTick = TEAM_MAX_COUNT * (2 * MaterialCount + 3) * MOVEMENT_CLASS_COUNT + 1;
    std::function<bool(std::uint16_t **)> validDestination;
	std::function<std::uint64_t(unsigned)> deadline;
	static constexpr unsigned MaxDelay = 16;
	static_assert(MaxDelay <= ComputeExecutor::GradientHorizon);
	struct Metrics
	{
		std::uint64_t jobs = 0, published = 0, discarded = 0, maxPending = 0;
	} metrics;

  private:
	struct Workspace
	{
		GradientWorkspace propagation;
		gradient_preparation::CrowdingScratch crowding;
	};
	std::deque<std::unique_ptr<Job>> pending;
	std::vector<std::unique_ptr<Job>> spare;
	std::vector<Workspace> workspaces;
    struct PublishedDestinations {
        const std::uint16_t* costs;
        std::shared_ptr<const gradient_kernel::OwnedDestinations> destinations;
        std::uint64_t generation = 0;
    };
    std::unordered_map<std::uint16_t* const*, PublishedDestinations> publishedDestinations;
    std::unordered_map<const std::uint16_t*, std::uint16_t* const*> destinationCostSlots;
    std::uint64_t destinationSequence = 0;
	ComputeExecutor *executor = nullptr;
	std::shared_ptr<gradient_kernel::BackendSession> backendSession;
	std::shared_ptr<gradient_kernel::GradientDeviceService> deviceService;
	gradient_kernel::Configuration selected;
	unsigned delay = 0;
	std::uint64_t tick = 0;
    unsigned admitted=0;
	std::size_t cells = 0;
	Work work;
	AsyncWork asyncWork;
	ComputeExecutor::Job callback{runCPU, nullptr};
	using Wait = void (GradientPipeline::*)(Job &, JoinContext);
	Wait waitJob = &GradientPipeline::waitCPU;
	static void releaseInputs(Job &job) noexcept
	{
		job.snapshotLease.reset();
		job.seed = {};
		job.crowding = nullptr;
		job.done = true;
	}
	static void runCPU(void *context, std::size_t) noexcept
	{
		auto &job = *static_cast<Job *>(context);
		auto &self = *job.owner;
		auto &scratch = self.workspaces[self.executor->slot()];
		gradient_kernel::CPUSelectionScope choice(self.selected.backend);
		job.crowding = &scratch.crowding;
		try
		{
			if (job.request.destinations)
				job.destinations = std::make_shared<gradient_kernel::OwnedDestinations>(self.cells);
			if (job.seed)
				job.seed(job);
			self.work(job, scratch.propagation);
		}
		catch (...)
		{
			job.error = std::current_exception();
		}
		releaseInputs(job);
	}
	static void runGPU(void *context, std::size_t) noexcept
	{
		auto &job = *static_cast<Job *>(context);
		auto &self = *job.owner;
		auto &scratch = self.workspaces[self.executor->slot()];
		gradient_kernel::CPUSelectionScope choice(self.selected.backend);
		// Capture before seeding: a readiness change cannot reinterpret this job.
		job.crowding = &scratch.crowding;
		try
		{
			const auto decision = self.backendSession->choose(
				gradient_preparation::backendFamily(job.request.kind), 1, self.selected);
			if (job.request.destinations)
				job.destinations = std::make_shared<gradient_kernel::OwnedDestinations>(self.cells);
			if (job.seed)
				job.seed(job);
			if (decision.plan != gradient_kernel::Plan::CPU && self.asyncWork)
			{
				auto &device = *job.device;
				device.field = self.asyncWork(job, decision);
				if (device.field)
				{
					std::atomic_store_explicit(&device.control, device.field->requiredControl,
											   std::memory_order_release);
					if (device.canceled.load(std::memory_order_acquire) &&
						device.field->requiredControl)
						device.field->requiredControl->requestCancel();
					device.field->completion = self.executor->defer();
					if (!self.deviceService->submit(device.field))
						self.deviceService->recoverOnWorker(device.field);
				}
				else
					self.work(job, scratch.propagation);
			}
			else
				self.work(job, scratch.propagation);
		}
		catch (...)
		{
			job.error = std::current_exception();
		}
		releaseInputs(job);
	}
	void selectExecution()
	{
		// This is configuration work, never part of a CPU simulation job.
		const bool gpu =
			gradient_kernel::isGPU(selected.backend) && backendSession && deviceService;
		callback = {gpu ? runGPU : runCPU, nullptr};
		waitJob = gpu ? &GradientPipeline::waitGPU : &GradientPipeline::waitCPU;
	}
	void waitCPU(Job &job, JoinContext context)
	{
		if (executor)
			executor->join(job.batch, context);
		if (!job.done)
			throw std::logic_error("Unprepared gradient reservation");
	}
	void waitGPU(Job &job, JoinContext context)
	{
		if (job.device && executor && !executor->finished(job.batch))
		{
			job.device->canceled.store(true, std::memory_order_release);
			if (auto control =
					std::atomic_load_explicit(&job.device->control, std::memory_order_acquire))
				control->requestCancel();
		}
		waitCPU(job, context);
		if (job.device && job.device->field)
		{
			auto field = std::move(job.device->field);
			job.data = field->takeData();
			job.destinations = std::move(field->destinations);
			if (field->error)
				job.error = field->error;
		}
	}

  public:
	~GradientPipeline() { reset(); }
	bool enabled() const { return delay != 0; }
	unsigned workerCount() const { return executor ? executor->threadCount() - 1 : 0; }
	unsigned delayTicks() const { return delay; }
	std::size_t pendingCount() const { return pending.size(); }
    bool canReserve() const { return enabled() && admitted<MaxJobsPerTick && pending.size()<delay*MaxJobsPerTick; }
	void finish(JoinContext context = {JoinReason::Verification, ComputeTelemetry::NoTick})
	{
		for (auto &job : pending)
		{
			(this->*waitJob)(*job, context);
			if (job->error)
				std::rethrow_exception(job->error);
		}
	}
	void reset() noexcept
	{
		for (auto &job : pending)
			if (!job->batch.empty())
			{
				try
				{
					(this->*waitJob)(*job, {JoinReason::Teardown, ComputeTelemetry::NoTick});
				}
				catch (...)
				{
				}
			}
		pending.clear();
		spare.clear();
		publishedDestinations.clear();
		destinationCostSlots.clear(); destinationSequence=0;
		workspaces.clear();
		delay = 0;
		admitted=0;
	}
	void configure(ComputeExecutor &target, unsigned ticks, std::size_t size, Work fn)
	{
		if (!ticks || ticks > MaxDelay)
			throw std::invalid_argument("gradient delay exceeds its horizon");
		reset();
		executor = &target;
		cells = size;
		work = std::move(fn);
		metrics = {};
		selected = gradient_kernel::configuration();
		resizeWorkspaces();
		delay = ticks;
		selectExecution();
	}
	void setExecutionBackend(gradient_kernel::Configuration value)
	{
		selected = value;
		if (!gradient_kernel::isGPU(value.backend))
		{
			spare.clear();
			for (auto &job : pending)
				job->device.reset();
		}
		selectExecution();
	}
	void setAsyncWork(AsyncWork fn)
	{
		finish({JoinReason::Reconfigure, ComputeTelemetry::NoTick});
		asyncWork = std::move(fn);
	}
	void setDeviceService(std::shared_ptr<gradient_kernel::GradientDeviceService> value)
	{
		finish({JoinReason::Reconfigure, ComputeTelemetry::NoTick});
		deviceService = std::move(value);
		if (deviceService && gradient_kernel::isGPU(selected.backend) && !backendSession)
			setBackendSession(std::make_shared<gradient_kernel::BackendSession>());
		selectExecution();
	}
	void setBackendSession(std::shared_ptr<gradient_kernel::BackendSession> value)
	{
		backendSession = std::move(value);
		selectExecution();
	}
	std::shared_ptr<gradient_kernel::BackendSession> session() const { return backendSession; }
    // A lease is useful only with the exact cost publication it accompanies.
    // Consumers must not pair a retained label lease with a newer cost pointer.
    std::shared_ptr<const gradient_kernel::OwnedDestinations> destinationField(std::uint16_t* const* slot) const
    {
        const auto found = publishedDestinations.find(slot);
        return found != publishedDestinations.end() && found->second.costs == *slot
            ? found->second.destinations : nullptr;
    }
    std::shared_ptr<const gradient_kernel::OwnedDestinations> destinationFieldForCosts(const std::uint16_t* costs) const
    {
        const auto found=destinationCostSlots.find(costs);
        return found==destinationCostSlots.end() ? nullptr : destinationField(found->second);
    }
    std::uint64_t destinationGeneration(std::uint16_t* const* slot) const
    {
        const auto found=publishedDestinations.find(slot);
        return found!=publishedDestinations.end() && found->second.costs==*slot ? found->second.generation : 0;
    }
    std::uint64_t destinationPublicationSequence() const { return destinationSequence; }
    void restoreDestinationSequence(std::uint64_t value) { destinationSequence=value; }
    void forgetDestinations(std::uint16_t* const* slot)
    {
        if (const auto found=publishedDestinations.find(slot);found!=publishedDestinations.end()) {
            destinationCostSlots.erase(found->second.costs);
            publishedDestinations.erase(found);
        }
    }
    void restorePublishedDestinations(std::uint16_t* const* slot,
        std::shared_ptr<const gradient_kernel::OwnedDestinations> output,std::uint64_t generation)
    {
        if (!slot || !*slot || !output || output->cells!=cells || !generation || generation>destinationSequence)
            throw std::invalid_argument("Invalid published gradient destinations");
        forgetDestinations(slot);
        destinationCostSlots.insert_or_assign(*slot,slot);
        publishedDestinations.insert_or_assign(slot,PublishedDestinations{*slot,std::move(output),generation});
    }
    template<class Visitor> void visitPublishedDestinations(Visitor visit) const
    {
        for (const auto& [slot,field]:publishedDestinations)
            if (*slot==field.costs) visit(slot,field.destinations,field.generation);
    }
    struct DestinationMemory {
        std::size_t publishedBytes = 0, pendingReservedBytes = 0;
    };
    //! Owned output buffers of queued and spare jobs (owner-side counts; telemetry).
    std::size_t jobBytes() const { return (pending.size() + spare.size()) * cells * sizeof(std::uint16_t); }
    DestinationMemory destinationMemory() const
    {
        DestinationMemory result;
        for (const auto& [slot, field] : publishedDestinations)
            result.publishedBytes += field.destinations->bytes();
        // Requests are immutable during execution. Do not read worker-written
        // output pointers just to inspect memory while a job is running.
        for (const auto& job : pending) if (job->request.destinations)
            result.pendingReservedBytes += cells * 2 * sizeof(std::uint16_t);
        return result;
    }
	void resizeWorkspaces()
	{
		workspaces.resize(executor ? executor->threadCount() : 1);
		for (auto &scratch : workspaces)
		{
			scratch.crowding.materials = {};
			scratch.crowding.materials.budget = 64 * 1024 * 1024 / workspaces.size();
		}
	}
	template <class Visitor> void visitPendingSnapshots(Visitor visitor)
	{
		finish({JoinReason::Save, ComputeTelemetry::NoTick});
		for (const auto &job : pending)
			visitor(PendingSnapshot{job->slot, job->data.get(), unsigned(job->due - tick),
									job->superseded, job->adaptiveKey,job->adaptiveCapture,job->preparedGoalCount,job->legacyAssociation,job->swim,job->destinations});
	}
	void restoreCompleted(RestoredSnapshot value)
	{
		if (!enabled() || !value.slot || !value.data || !value.remaining ||
			(value.destinations && value.destinations->cells != cells) ||
			value.remaining > delay || pending.size() >= delay*MaxJobsPerTick ||
			(!pending.empty() && pending.back()->due > tick + value.remaining))
			throw std::runtime_error("Invalid saved gradient deadline or destination");
		auto job = std::make_unique<Job>();
		job->slot = value.slot;
		job->swim = value.swim;
		job->due = tick + value.remaining;
		job->superseded = value.superseded;
		job->done = true;
        job->adaptiveKey=value.adaptiveKey;job->adaptiveCapture=value.adaptiveCapture;job->preparedGoalCount=value.preparedGoalCount;job->legacyAssociation=value.legacyAssociation;
		job->data = std::move(value.data);
		job->destinations = std::move(value.destinations);
		job->request.destinations = bool(job->destinations);
		pending.push_back(std::move(job));
	}
	void advance()
	{
		++tick; admitted=0;
		while (!pending.empty() && pending.front()->due <= tick)
		{
			auto &job = *pending.front();
			(this->*waitJob)(job, {JoinReason::TickDeadline, deadline ? deadline(0) / 2 : tick});
			if (job.error)
				std::rethrow_exception(job.error);
			if (!job.superseded && (!validDestination || validDestination(job.slot)))
			{
				auto *old = *job.slot;
				*job.slot = job.data.release();
				job.data.reset(old);
                forgetDestinations(job.slot);
                if (job.destinations) {
                    if (destinationSequence==std::numeric_limits<std::uint64_t>::max())
                        throw std::overflow_error("Gradient destination publication sequence exhausted");
                    restorePublishedDestinations(job.slot,job.destinations,++destinationSequence);
                }
                if(job.adaptiveKey) job.adaptiveCapture.goalCount=job.preparedGoalCount;
                if (onPublished) onPublished(job);
				++metrics.published;
			}
			else
				++metrics.discarded;
			job.destinations.reset();
			spare.push_back(std::move(pending.front()));
			pending.pop_front();
		}
	}
    template<class Visitor> void visitPreparationCosts(Visitor visitor) const
    { for(const auto& job:pending)visitor(job->swim); }
    template<class Visitor> void visitLogical(Visitor visitor) const
    { for (const auto& job:pending) visitor(job->slot, unsigned(job->due-tick), job->superseded); }
    // Metadata is owner-written before launch and immutable during worker work;
    // checksum inspection must never join jobs or inspect incomplete output.
    template<class Identity> void associateLegacy(Identity identity)
    { for(auto& job:pending) {job->adaptiveKey=identity(job->slot);job->adaptiveCapture={};job->preparedGoalCount=0;job->legacyAssociation=job->adaptiveKey.has_value();} }
    template<class Visitor> void visitAdaptiveCaptures(Visitor visitor) const
    { for (const auto& job:pending) if(job->adaptiveKey) {
        if constexpr(std::is_invocable_v<Visitor,GradientFieldKey,bool,const AdaptiveGradientState::Capture&,bool>)
            visitor(*job->adaptiveKey,job->superseded,job->adaptiveCapture,job->legacyAssociation);
        else visitor(*job->adaptiveKey,job->superseded,job->adaptiveCapture);
    } }
    bool contains(GradientFieldKey key,const Job* except=nullptr) const
    { return std::any_of(pending.begin(),pending.end(),[&](const auto& job){return job.get()!=except && !job->superseded && job->adaptiveKey==key;}); }
    template<class Visitor> void forEachDestination(Visitor visitor) const
    { for (const auto& job:pending) if (!job->superseded) visitor(job->slot); }
	void invalidate(std::uint16_t **slot)
	{
		forgetDestinations(slot);
		for (auto &job : pending)
			if (job->slot == slot && !job->superseded) {
                job->superseded=true;
                if(onSuperseded)onSuperseded(*job);
            }
	}
	Job *reserve(std::uint16_t **slot, int swim)
	{
		if (!enabled() || admitted>=MaxJobsPerTick || pending.size() >= delay*MaxJobsPerTick)
			throw std::logic_error("gradient pipeline admission exceeded");
		std::unique_ptr<Job> job;
		if (spare.empty())
		{
			job = std::make_unique<Job>();
			// Seeding initializes every cell on the worker. Value initialization
			// here would retain a map-sized clearing pass on the owner.
			job->data.reset(new std::uint16_t[cells]);
		}
		else
		{
			job = std::move(spare.back());
			spare.pop_back();
		}
        if (!job->data) job->data=std::make_unique_for_overwrite<std::uint16_t[]>(cells);
		if (callback.invoke == runGPU)
			job->device = std::make_unique<DeviceJob>();
        job->adaptiveKey.reset();job->adaptiveCapture={};job->preparedGoalCount=0;job->legacyAssociation=false;job->workReason=255;
        job->destinations.reset();job->request.destinations=false;
        job->slot = slot;
		job->swim = swim;
		job->due = tick + delay;
		job->batch = {};
		job->done = false;
		job->superseded = false;
		job->error = nullptr;
		job->owner = this;
		auto *ptr = job.get();
		pending.push_back(std::move(job));
		++admitted;
		++metrics.jobs;
		metrics.maxPending = std::max<std::uint64_t>(metrics.maxPending, pending.size());
		return ptr;
	}
    template <class Seed> void prepareBatch(std::span<Job* const> jobs, Seed seed)
    {
        if (jobs.empty()) return;
        std::vector<ComputeExecutor::Group> groups;
        groups.reserve(jobs.size());
        const auto remaining=unsigned(jobs.front()->due-tick);
        const auto due=deadline ? deadline(remaining) : ComputeExecutor::advanceDue(jobs.front()->due);
        try {
            for (auto* job : jobs) {
                if (job->due!=jobs.front()->due) throw std::logic_error("Mixed gradient batch deadlines");
                job->seed=seed; job->executorDue=due;
                auto fn=callback; fn.context=job;
                static constexpr PerformanceTelemetry::Id ids[]{PerformanceTelemetry::Id::WorkerGradientMaterials,
                    PerformanceTelemetry::Id::WorkerGradientMarkets, PerformanceTelemetry::Id::WorkerGradientGuard,
                    PerformanceTelemetry::Id::WorkerGradientClear, PerformanceTelemetry::Id::WorkerGradientForbidden};
                groups.push_back({1,fn,ComputeExecutor::NoLane,ids[unsigned(job->request.kind)]});
            }
            const auto batch=executor->submit(groups,due,{ComputeProducer::PeriodicGradient,
                deadline ? due/2-remaining : tick,due/2});
            for (auto* job:jobs) job->batch=batch;
        } catch (...) {
            const auto error=std::current_exception();
            for (auto* job:jobs) { releaseInputs(*job); job->error=error; }
            throw;
        }
    }
    template <class Seed> void prepare(Job* job,Seed seed) { prepareBatch(std::span(&job,1),std::move(seed)); }
	template <class Seed> void submit(std::uint16_t **slot, int swim, Seed &&seed)
	{
		prepare(reserve(slot, swim), std::forward<Seed>(seed));
	}
};
