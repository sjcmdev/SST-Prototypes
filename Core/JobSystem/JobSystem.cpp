#include "Core/dspch.hpp"
#include "Core/JobSystem/JobOutcome.hpp"

#include "Core/Utils/Time.hpp"
#include "Core/Utils/Memory.hpp"

#include "Core/JobSystem/JobSystem.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/JobSystem/JobEvents.hpp"
#include "Core/JobSystem/JobSystemConfig.hpp"
#include "Core/Logging/Logger.hpp"

#include "Core/EventSystem/BusEventSystem/EventBus.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#undef GetJob
#endif

namespace SST
{
	namespace {
#ifdef _WIN32
		std::mutex g_PowerMutex;
		std::size_t g_PoweredJobs = 0;
		thread_local std::size_t g_PoweredThreadDepth = 0;

		// A process-wide count also covers overlapping JobSystem instances and nested child jobs.
		struct JobPowerGuard
		{
			THREAD_POWER_THROTTLING_STATE previousThread{THREAD_POWER_THROTTLING_CURRENT_VERSION, 0, 0};
			JobPowerGuard()
			{
				std::lock_guard lock(g_PowerMutex);
				if (g_PoweredJobs++ == 0) {
					PROCESS_POWER_THROTTLING_STATE state{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
						PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
					if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)))
						DS_LOG_WARN("Could not disable process power throttling: {}", GetLastError());
				}
				if (g_PoweredThreadDepth++ == 0) {
					GetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &previousThread, sizeof(previousThread));
					THREAD_POWER_THROTTLING_STATE state{THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED, 0};
					if (!SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &state, sizeof(state)))
						DS_LOG_WARN("Could not disable worker power throttling: {}", GetLastError());
				}
			}
			~JobPowerGuard()
			{
				std::lock_guard lock(g_PowerMutex);
				if (--g_PoweredThreadDepth == 0 && !SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &previousThread, sizeof(previousThread)))
					DS_LOG_WARN("Could not restore worker power throttling: {}", GetLastError());
				if (--g_PoweredJobs == 0) {
					PROCESS_POWER_THROTTLING_STATE state{PROCESS_POWER_THROTTLING_CURRENT_VERSION, 0, 0};
					if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)))
						DS_LOG_WARN("Could not restore process power throttling: {}", GetLastError());
				}
			}
		};
#endif

		void trimLogs(JobRecord &record)
		{
			// A job retains at most 64 KiB / 256 log messages, including lifecycle entries.
			std::size_t bytes = 0;
			for (const auto &entry : record.logs) bytes += entry.message.size();
			while (!record.logs.empty() && (bytes > 64 * 1024 || record.logs.size() > 256)) {
				bytes -= record.logs.front().message.size();
				record.logs.erase(record.logs.begin());
			}
		}
	}

	namespace
	{
		thread_local const JobSystem *g_CurrentJobSystem = nullptr;
		thread_local JobId g_CurrentJobId = 0;
		std::atomic<std::uint64_t> g_NextRunId{1};

		struct WorkerContextGuard
		{
			const JobSystem* previousSystem = g_CurrentJobSystem;
            JobId previousId = g_CurrentJobId;
            explicit WorkerContextGuard(const JobSystem *jobSystem, JobId jobId)
			{
				g_CurrentJobSystem = jobSystem;
				g_CurrentJobId = jobId;
			}

			~WorkerContextGuard()
			{
				g_CurrentJobSystem = previousSystem;
				g_CurrentJobId = previousId;
			}
		};
	}

	std::size_t JobSystem::resolveThreadCount(std::size_t requested)
	{
		if (requested != 0)
			return requested;

		return static_cast<std::size_t>(DefaultComputeWorkerCount());
	}

	BS::priority_t JobSystem::toBackendPriority(JobPriority priority)
	{
		switch (priority)
		{
		case JobPriority::Highest:
			return BS::pr::highest;
		case JobPriority::High:
			return BS::pr::high;
		case JobPriority::Normal:
			return BS::pr::normal;
		case JobPriority::Low:
			return BS::pr::low;
		case JobPriority::Lowest:
		default:
			return BS::pr::lowest;
		}
	}

	bool JobSystem::isFinishedStatus(JobStatus status)
	{
		return status == JobStatus::Completed || status == JobStatus::Failed || status == JobStatus::Cancelled;
	}

	JobSystem::JobSystem(Ref<EventBus> eventBus, std::size_t threadCount, bool reserveUrgentWorker)
		: m_EventBus(std::move(eventBus)),
		  m_Pool(resolveThreadCount(threadCount)), m_ThreadCount(m_Pool.get_thread_count()),
		  m_ReserveUrgentWorker(reserveUrgentWorker)
	{
		m_ThreadCountWorker = std::jthread([this](std::stop_token stopToken) {
			threadCountWorkerLoop(stopToken);
		});
		m_DelayedWorker = std::jthread([this](std::stop_token stopToken) {
			delayedWorkerLoop(stopToken);
		});
	}

	JobSystem::~JobSystem()
	{
		Shutdown();
	}

	void JobSystem::RegisterPreExecuteHook(PreExecuteHook hook)
	{
		if (!hook)
			return;

		std::lock_guard<std::mutex> lock(m_PreExecuteHooksMutex);
		m_PreExecuteHooks.push_back(std::move(hook));
	}

	JobId JobSystem::Submit(const Ref<IJob> &job, JobPriority priority)
	{
		ZoneScoped;
		return submitInternal(job, priority, 0, std::nullopt);
	}

	JobId JobSystem::SubmitAfter(const Ref<IJob> &job, Time::Milliseconds delay, JobPriority priority)
	{
		ZoneScoped;
		return submitInternal(job, priority, 0, delay);
	}

	JobId JobSystem::submitInternal(const Ref<IJob> &job, JobPriority priority, JobId parentId, std::optional<Time::Milliseconds> delay)
	{
		ZoneScoped;
		if (!job)
			return 0;

		if (m_ShutdownRequested.load(std::memory_order_relaxed))
			return 0;

		const bool hasDelay = delay.has_value() && delay->count() > 0;
		if (delay.has_value() && delay->count() <= 0)
			return submitInternal(job, priority, parentId, std::nullopt);

		const JobId id = m_NextId.fetch_add(1, std::memory_order_relaxed);
		const auto now = Time::Now();
		recordQueued(id, job, now, parentId, priority);
		publishQueuedEvent(id, *job, now, parentId, priority);

		if (hasDelay)
		{
			std::lock_guard<std::mutex> lock(m_DelayedMutex);
			m_DelayedSubmissions.push_back(DelayedSubmission{
				.id = id,
				.job = job,
				.priority = priority,
				.dueAt = Time::NowSteady() + *delay,
			});
			m_DelayedCv.notify_all();
			return id;
		}

		enqueueForExecution(id, job, priority);
		return id;
	}

    bool JobSystem::IsCurrentJobCancellationRequested()
    {
        return g_CurrentJobSystem && g_CurrentJobSystem->isCancellationRequested(g_CurrentJobId);
    }
	bool JobSystem::RequestCancel(JobId id)
	{
		ZoneScoped;
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return false;

		it->second.cancellationRequested->request_stop();
		it->second.snapshot.cancellationRequested = true;
		return true;
	}

	bool JobSystem::Resume(JobId id)
	{
		ZoneScoped;
		Ref<IJob> jobToResume;
		JobPriority priority = JobPriority::Normal;
		bool shouldEnqueue = false;

		{
			std::lock_guard<std::mutex> lock(m_RecordsMutex);
			auto it = m_Records.find(id);
			if (it == m_Records.end())
				return false;

			it->second.cancellationRequested = CreateRef<std::stop_source>();
			it->second.snapshot.cancellationRequested = false;

			if (it->second.snapshot.status == JobStatus::Cancelled)
			{
				jobToResume = it->second.job.lock();
				if (!jobToResume)
					return false;

				priority = it->second.snapshot.priority;
				it->second.snapshot.status = JobStatus::Queued;
				it->second.snapshot.startedAt = Time::TimePoint{};
				it->second.snapshot.finishedAt = Time::TimePoint{};
				it->second.snapshot.errorMessage.clear();
            it->second.snapshot.error.reset();
				it->second.snapshot.completedWork = 0.0f;
				it->second.snapshot.currentStage.clear();
				it->second.snapshot.currentMessage.clear();
				it->second.logs.push_back(JobLogEntry{JobLogLevel::Info, "Resume", Time::Now()});
			trimLogs(it->second);
				shouldEnqueue = true;
			}
			else
			{
				it->second.logs.push_back(JobLogEntry{JobLogLevel::Info, "Resume request cleared cancellation", Time::Now()});
			trimLogs(it->second);
			}
		}

		if (shouldEnqueue)
			enqueueForExecution(id, jobToResume, priority);

		return true;
	}

	bool JobSystem::Reset(JobId id)
	{
		ZoneScoped;
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return false;

		// Only allow reset on finished jobs
		if (!isFinishedStatus(it->second.snapshot.status))
			return false;

		// A reset must not leave an expired request permanently queued.
		if (it->second.job.expired())
			return false;

		// Reset to Queued state
		it->second.snapshot.status = JobStatus::Queued;
		it->second.snapshot.startedAt = Time::TimePoint{};
		it->second.snapshot.finishedAt = Time::TimePoint{};
		it->second.snapshot.errorMessage.clear();
            it->second.snapshot.error.reset();
		it->second.snapshot.cancellationRequested = false;
		it->second.snapshot.completedWork = 0.0f;
		it->second.snapshot.currentStage.clear();
		it->second.snapshot.currentMessage.clear();
		it->second.cancellationRequested = CreateRef<std::stop_source>();
		it->second.logs.push_back(JobLogEntry{JobLogLevel::Info, "Reset", Time::Now()});
			trimLogs(it->second);
		return true;
	}

	bool JobSystem::Retry(JobId id, JobPriority priority)
	{
		ZoneScoped;
		Ref<IJob> jobToRetry;
		{
			std::lock_guard<std::mutex> lock(m_RecordsMutex);
			auto it = m_Records.find(id);
			if (it == m_Records.end())
				return false;

			// Only allow retry on finished jobs
			if (!isFinishedStatus(it->second.snapshot.status))
				return false;

			jobToRetry = it->second.job.lock();
			if (!jobToRetry)
				return false;

			// Reset to Queued state
			it->second.snapshot.status = JobStatus::Queued;
			it->second.snapshot.startedAt = Time::TimePoint{};
			it->second.snapshot.finishedAt = Time::TimePoint{};
			it->second.snapshot.errorMessage.clear();
            it->second.snapshot.error.reset();
			it->second.snapshot.cancellationRequested = false;
			it->second.snapshot.completedWork = 0.0f;
			it->second.snapshot.currentStage.clear();
			it->second.snapshot.currentMessage.clear();
			it->second.cancellationRequested = CreateRef<std::stop_source>();
			it->second.logs.push_back(JobLogEntry{JobLogLevel::Info, "Retry", Time::Now()});
			trimLogs(it->second);
		}

		// Re-enqueue without holding mutex
		enqueueForExecution(id, jobToRetry, priority);
		return true;
	}

	bool JobSystem::RemoveFromHistory(JobId id)
	{
		ZoneScoped;
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return false;

		if (!isFinishedStatus(it->second.snapshot.status))
			return false;

		m_Records.erase(it);
		return true;
	}

	std::size_t JobSystem::GetThreadCount() const
	{
		return m_ThreadCount.load(std::memory_order_relaxed);
	}

	bool JobSystem::SetThreadCount(std::size_t threadCount)
	{
		if (m_ShutdownRequested.load(std::memory_order_relaxed))
			return false;

		const std::size_t resolved = resolveThreadCount(threadCount);

		{
			std::lock_guard<std::mutex> lock(m_ThreadCountMutex);
			m_PendingThreadCount = resolved;
		}
		m_ThreadCountCv.notify_all();
		return true;
	}

	std::optional<JobSnapshot> JobSystem::GetJob(JobId id) const
	{
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return std::nullopt;

		return it->second.snapshot;
	}

	std::optional<JobStatus> JobSystem::TryGetStatus(JobId id) const
	{
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return std::nullopt;

		return it->second.snapshot.status;
	}

	std::vector<JobSnapshot> JobSystem::GetAllJobs() const
	{
		ZoneScoped;
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		// Adoption can release the last owner after the last worker finished.
		trimHistory();
		std::vector<JobSnapshot> jobs;
		jobs.reserve(m_Records.size());
		for (const auto &entry : m_Records)
			jobs.push_back(entry.second.snapshot);

		std::sort(jobs.begin(), jobs.end());
		return jobs;
	}

	std::vector<JobSnapshot> JobSystem::GetActiveJobs() const
	{
		ZoneScoped;
		auto jobs = GetAllJobs();
		jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const JobSnapshot &snapshot) {
			return isFinishedStatus(snapshot.status);
		}), jobs.end());
		return jobs;
	}

	std::vector<JobSnapshot> JobSystem::GetFinishedJobs() const
	{
		ZoneScoped;
		auto jobs = GetAllJobs();
		jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const JobSnapshot &snapshot) {
			return !isFinishedStatus(snapshot.status);
		}), jobs.end());
		return jobs;
	}

	std::vector<JobLogEntry> JobSystem::GetLogs(JobId id) const
	{
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return {};

		return it->second.logs;
	}

	void JobSystem::Shutdown(bool cancelJobs)
	{
		std::call_once(m_ShutdownOnce, [this, cancelJobs]()
		{
			ZoneScoped;
			{
				// Both condition-variable predicates must change under their wait mutexes.
				std::scoped_lock lock(m_ThreadCountMutex, m_DelayedMutex);
				m_ShutdownRequested.store(true, std::memory_order_relaxed);
			}
			if (cancelJobs)
			{
				std::lock_guard lock(m_RecordsMutex);
				for (auto &[id, record] : m_Records)
				{
					if (!isFinishedStatus(record.snapshot.status))
					{
						record.cancellationRequested->request_stop();
						record.snapshot.cancellationRequested = true;
					}
				}
			}
			m_ThreadCountCv.notify_all();

			if (m_ThreadCountWorker.joinable())
				m_ThreadCountWorker.request_stop();

			if (m_ThreadCountWorker.joinable())
				m_ThreadCountWorker.join();

			m_DelayedWorker.request_stop();
			m_DelayedCv.notify_all();

			if (m_DelayedWorker.joinable())
				m_DelayedWorker.join();

			cancelPendingDelayedSubmissions();
			if (cancelJobs)
			{
				m_Pool.unpause();
				m_UrgentPool.unpause();
			}
			m_Pool.wait();
			m_UrgentPool.wait();
			std::lock_guard lock(m_RecordsMutex);
			trimHistory();
		});
	}

	void JobSystem::threadCountWorkerLoop(std::stop_token stopToken)
	{
		ZoneScoped;
		while (true)
		{
			std::size_t requestedThreadCount = 0;
			{
				std::unique_lock<std::mutex> lock(m_ThreadCountMutex);
				m_ThreadCountCv.wait(lock, [&]() {
					return stopToken.stop_requested() || m_ShutdownRequested.load(std::memory_order_relaxed) || m_PendingThreadCount.has_value();
				});

				if (stopToken.stop_requested() || m_ShutdownRequested.load(std::memory_order_relaxed))
					return;

				requestedThreadCount = *m_PendingThreadCount;
				m_PendingThreadCount.reset();
			}

			if (m_ShutdownRequested.load(std::memory_order_relaxed))
				return;

			if (requestedThreadCount == GetThreadCount())
				continue;

			// reset() pauses the backend pool, waits only for currently running tasks,
			// applies the new thread count, and resumes queued work.
			// Executing it on this dedicated jthread keeps caller threads responsive.
			m_Pool.reset(requestedThreadCount);
			m_ThreadCount.store(m_Pool.get_thread_count(), std::memory_order_relaxed);
		}
	}

	void JobSystem::recordQueued(JobId id, const Ref<IJob> &job, const Time::TimePoint &now, JobId parentId, JobPriority priority)
	{
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		JobRecord record;
		record.snapshot.id = id;
		record.snapshot.parentId = parentId;
		record.snapshot.name = JobHistoryText(job->GetName());
		record.snapshot.type = JobHistoryText(job->GetType());
		record.snapshot.status = JobStatus::Queued;
		record.snapshot.priority = priority;
		record.snapshot.createdAt = now;
		record.job = job;
		record.logContext = job->GetLogContext();
		if(record.logContext.runId.empty()) {
			if(parentId != 0) {
				const auto& parent=m_Records.at(parentId).logContext;
				record.logContext.runId=parent.runId;
				if(record.logContext.outputDirectory.Empty()) record.logContext.outputDirectory=parent.outputDirectory;
			}
			else record.logContext.runId = Logger::SessionId() + "-" + std::to_string(g_NextRunId.fetch_add(1));
		}
		record.logContext.jobId = id;
		record.logContext.attempt = 0;
		if(record.logContext.operation.empty()) record.logContext.operation = job->GetType();
		if(record.logContext.engine.empty()) record.logContext.engine = job->GetType();
		if(record.logContext.code.empty()) record.logContext.code = "job.lifecycle";
		record.logs.push_back(JobLogEntry{JobLogLevel::Info, "Queued", now});
		m_Records.emplace(id, std::move(record));
	}

	void JobSystem::runJob(JobId id, Ref<IJob> job)
	{
		ZoneScoped;
		(void)Logger::Get();
#ifdef _WIN32
		JobPowerGuard power;
#endif
		LogContext logContext;
		{ std::lock_guard lock(m_RecordsMutex); auto& stored=m_Records.at(id).logContext; ++stored.attempt; logContext=stored; }
		ScopedLogContext logging(std::move(logContext));
		DS_LOG_INFO("Job started");
		const auto startedAt = Time::Now();
		markRunning(id, startedAt);
		publishStartedEvent(id, *job, startedAt);

		auto onProgress = [this, id](float completedWork, float totalWork) {
			updateProgress(id, completedWork, totalWork);
		};
		auto onStage = [this, id](const std::string &stage) {
			updateStage(id, stage);
		};
		auto onMessage = [this, id](const std::string &message) {
			updateMessage(id, message);
		};
		auto onLog = [this, id](JobLogLevel level, const std::string &message) {
			appendLog(id, level, message);
		};
		std::stop_token cancellation;
        { std::lock_guard lock(m_RecordsMutex); cancellation = m_Records.at(id).cancellationRequested->get_token(); }
        auto onCancelQuery = [cancellation]() { return cancellation.stop_requested(); };
		auto onSubmitChild = [this, id](const Ref<IJob> &childJob, JobPriority priority) {
			return submitInternal(childJob, priority, id, std::nullopt);
		};
		auto onWaitChild = [this](JobId childId) {
			return waitForJobCooperative(childId);
		};

		JobContext context(
			onProgress,
			onStage,
			onMessage,
			onLog,
			onCancelQuery,
			onSubmitChild,
			onWaitChild, GetThreadCount(), cancellation);

		WorkerContextGuard workerContext(this, id);

		JobStatus finalStatus = JobStatus::Completed;
		std::string errorMessage;
        std::optional<StructuredError> error;

		try
		{
			context.ThrowIfCancellationRequested();

			std::vector<PreExecuteHook> preExecuteHooks;
			{
				std::lock_guard<std::mutex> lock(m_PreExecuteHooksMutex);
				preExecuteHooks = m_PreExecuteHooks;
			}

			std::vector<Unique<IJobExecutionGuard>> executionGuards;
			executionGuards.reserve(preExecuteHooks.size());
			for (const PreExecuteHook &hook : preExecuteHooks)
			{
				if (!hook)
					continue;
				if (auto guard = hook(*job))
					executionGuards.push_back(std::move(guard));
			}

			job->Execute(context);
			if (context.IsCancellationRequested())
				finalStatus = JobStatus::Cancelled;
		}
		catch (const JobCancelledException &ex)
		{
			finalStatus = JobStatus::Cancelled;
			errorMessage = ex.what();
		}
        catch (const OperationException &ex)
        {
            error = ex.error;
            finalStatus = error->category == ErrorCategory::Cancelled ? JobStatus::Cancelled : JobStatus::Failed;
            errorMessage = OperationErrorSummary(*error);
        }
        catch (const std::invalid_argument &ex)
        {
            finalStatus = JobStatus::Failed;
            errorMessage = ex.what();
            error = MakeOperationError(ErrorCategory::Validation, errorMessage, job->GetType());
        }
        catch (const std::filesystem::filesystem_error &ex)
        {
            finalStatus = JobStatus::Failed;
            errorMessage = ex.what();
            error = MakeOperationError(ErrorCategory::IO, errorMessage, job->GetType());
        }
        catch (const std::bad_alloc &)
        {
            finalStatus = JobStatus::Failed;
            error = MakeOperationError(ErrorCategory::OutOfMemory, {}, job->GetType());
            errorMessage = error->userMessage;
        }
		catch (const std::exception &ex)
		{
			finalStatus = JobStatus::Failed;
			errorMessage = ex.what();
		}
		catch (...)
		{
			finalStatus = JobStatus::Failed;
			errorMessage = "Unknown error";
		}

		const auto finishedAt = Time::Now();
		if(finalStatus == JobStatus::Failed) DS_LOG_ERROR("Job failed: {}. Review the task details and retry after correcting the input.", errorMessage);
		else DS_LOG_INFO("Job finished status={}", static_cast<int>(finalStatus));
		markFinished(id, finalStatus, errorMessage, finishedAt, std::move(error));
		publishFinishedEvent(id, *job, finalStatus, errorMessage, finishedAt);
	}

	bool JobSystem::waitForJobCooperative(JobId id)
	{
		ZoneScoped;
		while (true)
		{
			if (m_ShutdownRequested.load(std::memory_order_relaxed))
				return false;

			auto child = GetJob(id);
			if (child.has_value() && isFinishedStatus(child->status))
				return true;
            // Only finished IDs can retire: waiting on one does not require keeping every child record.
            if (!child && id > 0 && id < m_NextId.load(std::memory_order_relaxed))
                return true;

            // Claim a queued child before the backend does; its scheduled closure then becomes a no-op.
            if (g_CurrentJobSystem == this && g_CurrentJobId != 0) {
                Ref<IJob> queued;
                Ref<std::atomic_bool> claimed;
                {
                    std::lock_guard lock(m_RecordsMutex);
                    const auto it = m_Records.find(id);
                    if (it != m_Records.end() && it->second.snapshot.status == JobStatus::Queued) {
                        queued = it->second.job.lock(); claimed = it->second.executionClaimed;
                    }
                }
                if (queued && claimed && !claimed->exchange(true)) { runJob(id, std::move(queued)); continue; }
            }

			std::this_thread::sleep_for(Time::Milliseconds(1));
		}
	}

	void JobSystem::markRunning(JobId id, const Time::TimePoint &startedAt)
	{
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return;

		it->second.snapshot.status = JobStatus::Running;
		it->second.snapshot.startedAt = startedAt;
		it->second.logs.push_back(JobLogEntry{JobLogLevel::Info, "Running", startedAt});
			trimLogs(it->second);
	}

	void JobSystem::updateProgress(JobId id, float completedWork, float totalWork)
	{
		ZoneScoped;
		std::string stage;
		std::string message;
		{
			std::lock_guard<std::mutex> lock(m_RecordsMutex);
			auto it = m_Records.find(id);
			if (it == m_Records.end())
				return;

			it->second.snapshot.completedWork = completedWork;
			it->second.snapshot.totalWork = totalWork;
			stage = it->second.snapshot.currentStage;
			message = it->second.snapshot.currentMessage;
		}

		publishProgressEvent(id, completedWork, totalWork, stage, message);
	}

	void JobSystem::updateStage(JobId id, const std::string &stage)
	{
		ZoneScoped;
		float completedWork = 0.0f;
		float totalWork = 0.0f;
		std::string message;
		{
			std::lock_guard<std::mutex> lock(m_RecordsMutex);
			auto it = m_Records.find(id);
			if (it == m_Records.end())
				return;

			it->second.snapshot.currentStage = JobHistoryText(stage);
			completedWork = it->second.snapshot.completedWork;
			totalWork = it->second.snapshot.totalWork;
			message = it->second.snapshot.currentMessage;
		}

		publishProgressEvent(id, completedWork, totalWork, stage, message);
	}

	void JobSystem::updateMessage(JobId id, const std::string &message)
	{
		ZoneScoped;
		float completedWork = 0.0f;
		float totalWork = 0.0f;
		std::string stage;
		{
			std::lock_guard<std::mutex> lock(m_RecordsMutex);
			auto it = m_Records.find(id);
			if (it == m_Records.end())
				return;

			it->second.snapshot.currentMessage = JobHistoryText(message);
			completedWork = it->second.snapshot.completedWork;
			totalWork = it->second.snapshot.totalWork;
			stage = it->second.snapshot.currentStage;
		}

		publishProgressEvent(id, completedWork, totalWork, stage, message);
	}

	void JobSystem::appendLog(JobId id, JobLogLevel level, const std::string &message)
	{
		std::optional<ScopedLogContext> logging;
		if(Logger::Context().jobId != id || Logger::Context().runId.empty()) {
			LogContext context;
			{ std::lock_guard lock(m_RecordsMutex); const auto it=m_Records.find(id); if(it==m_Records.end()) return; context=it->second.logContext; }
			logging.emplace(std::move(context));
		}
		const auto severity = level == JobLogLevel::Error ? spdlog::level::err : level == JobLogLevel::Warning ? spdlog::level::warn : level == JobLogLevel::Debug ? spdlog::level::debug : spdlog::level::info;
		Logger::Get()->log(spdlog::source_loc{__FILE__, __LINE__, SPDLOG_FUNCTION}, severity, "{}", JobHistoryText(message));
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end()) return;
		it->second.logs.push_back(JobLogEntry{level, JobHistoryText(message), Time::Now()});
		trimLogs(it->second);
	}

	bool JobSystem::isCancellationRequested(JobId id) const
	{
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return true;

		return it->second.cancellationRequested->stop_requested();
	}

	void JobSystem::markFinished(JobId id, JobStatus finalStatus, const std::string &errorMessage, const Time::TimePoint &finishedAt, std::optional<StructuredError> error)
	{
		ZoneScoped;
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		auto it = m_Records.find(id);
		if (it == m_Records.end())
			return;

		it->second.snapshot.status = finalStatus;
        if (finalStatus != JobStatus::Completed) {
            if (!error) error = MakeOperationError(finalStatus == JobStatus::Cancelled ? ErrorCategory::Cancelled : ErrorCategory::Internal, errorMessage, it->second.snapshot.type);
            error->jobId = id; error->runId = it->second.logContext.runId;
            error->technicalDetails = JobHistoryText(error->technicalDetails);
            error->userMessage = JobHistoryText(error->userMessage);
            error->suggestion = JobHistoryText(error->suggestion);
            error->source = JobHistoryText(error->source); error->code = JobHistoryText(error->code);
            error->fieldPath = JobHistoryText(error->fieldPath); error->runId = JobHistoryText(error->runId);
        }
        it->second.snapshot.error = std::move(error);
		it->second.snapshot.finishedAt = finishedAt;
		it->second.snapshot.cancellationRequested = it->second.cancellationRequested->stop_requested();

		if (finalStatus == JobStatus::Completed)
		{
			if (it->second.snapshot.totalWork > 0.0f && it->second.snapshot.completedWork < it->second.snapshot.totalWork)
				it->second.snapshot.completedWork = it->second.snapshot.totalWork;

			it->second.logs.push_back(JobLogEntry{JobLogLevel::Info, "Completed", finishedAt});
		}
		else if (finalStatus == JobStatus::Cancelled)
		{
			if (!errorMessage.empty())
				it->second.snapshot.errorMessage = JobHistoryText(errorMessage);

			it->second.logs.push_back(JobLogEntry{JobLogLevel::Warning, "Cancelled", finishedAt});
		}
		else
		{
			it->second.snapshot.errorMessage = JobHistoryText(errorMessage);
			it->second.logs.push_back(JobLogEntry{JobLogLevel::Error, JobHistoryText(errorMessage), finishedAt});
		}
		trimLogs(it->second);
		trimHistory();
	}

	void JobSystem::trimHistory() const
	{
		std::vector<JobId> finished;
		for (const auto &[id, record] : m_Records) {
			if (!isFinishedStatus(record.snapshot.status)) continue;
            // A consumer still awaiting adoption owns its job; keep its status readable without owning the payload.
            if (!record.job.expired()) continue;
			finished.push_back(id);
		}
		if (finished.size() <= JobHistoryLimit) return;
		std::sort(finished.begin(), finished.end(), [this](JobId a, JobId b) {
            const auto ta=m_Records.at(a).snapshot.finishedAt, tb=m_Records.at(b).snapshot.finishedAt;
            return ta==tb ? a<b : ta<tb;
        });
		for (std::size_t i = 0; i < finished.size() - JobHistoryLimit; ++i) m_Records.erase(finished[i]);
	}

	std::optional<Ref<EventBus>> JobSystem::lockEventBus() const
	{
		if (!m_EventBus)
			return std::nullopt;

		return m_EventBus;
	}

	void JobSystem::publishQueuedEvent(JobId id, const IJob &job, const Time::TimePoint &createdAt, JobId parentId, JobPriority priority) const
	{
		auto eventBus = lockEventBus();
		if (!eventBus)
			return;

		(*eventBus)->Queue(JobQueuedEvent{id, JobHistoryText(job.GetName()), JobHistoryText(job.GetType()), createdAt, parentId, priority});
	}

	void JobSystem::publishStartedEvent(JobId id, const IJob &job, const Time::TimePoint &startedAt) const
	{
		auto eventBus = lockEventBus();
		if (!eventBus)
			return;

		(*eventBus)->Queue(JobStartedEvent{id, JobHistoryText(job.GetName()), JobHistoryText(job.GetType()), startedAt});
	}

	void JobSystem::publishProgressEvent(JobId id, float completedWork, float totalWork, const std::string &stage, const std::string &message) const
	{
		ZoneScoped;
		auto eventBus = lockEventBus();
		if (!eventBus)
			return;

		(*eventBus)->Queue(JobProgressEvent{id, completedWork, totalWork, JobHistoryText(stage), JobHistoryText(message), Time::Now()});
	}

	void JobSystem::publishFinishedEvent(
		JobId id,
		const IJob &job,
		JobStatus status,
		const std::string &errorMessage,
		const Time::TimePoint &finishedAt) const
	{
		auto eventBus = lockEventBus();
		if (!eventBus)
			return;

		if (status == JobStatus::Completed)
			(*eventBus)->Queue(JobCompletedEvent{id, JobHistoryText(job.GetName()), JobHistoryText(job.GetType()), finishedAt});
		else if (status == JobStatus::Cancelled)
			(*eventBus)->Queue(JobCancelledEvent{id, JobHistoryText(job.GetName()), JobHistoryText(job.GetType()), finishedAt});
		else
			{
            JobFailedEvent event{id,JobHistoryText(job.GetName()),JobHistoryText(job.GetType()),JobHistoryText(errorMessage),finishedAt};
            if(const auto snapshot=GetJob(id)) event.error=snapshot->error;
            (*eventBus)->Queue(std::move(event));
        }
	}

	void JobSystem::delayedWorkerLoop(std::stop_token stopToken)
	{
		ZoneScoped;
		auto shouldStop = [this, &stopToken]() 
		{
			return stopToken.stop_requested() || m_ShutdownRequested.load(std::memory_order_relaxed);
		};

		auto hasWakeCondition = [this, &shouldStop]() 
		{
			return shouldStop() || !m_DelayedSubmissions.empty();
		};


		while (true)
		{
			if (shouldStop())
				return;

			DelayedSubmission submission;
			bool hasReadySubmission = false;

			{
				std::unique_lock<std::mutex> lock(m_DelayedMutex);
				m_DelayedCv.wait(lock, hasWakeCondition);

				if (shouldStop())
					return;

				auto nextIt = std::min_element(
					m_DelayedSubmissions.begin(),
					m_DelayedSubmissions.end());

				if (nextIt == m_DelayedSubmissions.end())
					continue;

				const auto now = Time::NowSteady();
				if (nextIt->dueAt > now)
				{
					m_DelayedCv.wait_until(lock, nextIt->dueAt, shouldStop);
					continue;
				}

				submission = std::move(*nextIt);
				m_DelayedSubmissions.erase(nextIt);
				hasReadySubmission = true;
			}

			if (hasReadySubmission && !m_ShutdownRequested.load(std::memory_order_relaxed))
				enqueueForExecution(submission.id, submission.job, submission.priority);
		}
	}

	void JobSystem::cancelPendingDelayedSubmissions()
	{
		ZoneScoped;
		std::deque<DelayedSubmission> pending;
		{
			std::lock_guard<std::mutex> lock(m_DelayedMutex);
			pending.swap(m_DelayedSubmissions);
		}

		const auto finishedAt = Time::Now();
		for (const auto &submission : pending)
			markFinished(submission.id, JobStatus::Cancelled, "Cancelled by shutdown before dispatch", finishedAt);
	}

	void JobSystem::enqueueForExecution(JobId id, const Ref<IJob> &job, JobPriority priority)
	{
		ZoneScoped;
		if (!job)
			return;

		// Auto-expand queue if needed
		if (IsQueueFull())
		{
			expandJobQueue(m_MaxQueueCapacity + 256);
		}

        const auto claimed = CreateRef<std::atomic_bool>(false);
        { std::lock_guard lock(m_RecordsMutex); m_Records.at(id).executionClaimed = claimed; }
        auto &pool = m_ReserveUrgentWorker && priority >= JobPriority::High ? m_UrgentPool : m_Pool;
        pool.detach_task(
            [this, id, job, claimed]() { if (!claimed->exchange(true)) runJob(id, job); },
			toBackendPriority(priority));
	}

	bool JobSystem::PauseAllJobs()
	{
		if (m_ShutdownRequested.load(std::memory_order_relaxed))
			return false;

		std::lock_guard<std::mutex> lock(m_QueueSafetyMutex);
		if (m_AllJobsPaused.exchange(true, std::memory_order_relaxed))
			return true; // Already paused

		m_Pool.pause();
		m_UrgentPool.pause();
		return true;
	}

	bool JobSystem::ResumeAllJobs()
	{
		if (m_ShutdownRequested.load(std::memory_order_relaxed))
			return false;

		std::lock_guard<std::mutex> lock(m_QueueSafetyMutex);
		if (!m_AllJobsPaused.exchange(false, std::memory_order_relaxed))
			return true; // Already resumed

		m_Pool.unpause();
		m_UrgentPool.unpause();
		return true;
	}

	std::size_t JobSystem::GetQueuedJobCount() const
	{
		std::lock_guard<std::mutex> lock(m_RecordsMutex);
		std::size_t count = 0;
		for (const auto &entry : m_Records)
		{
			if (entry.second.snapshot.status == JobStatus::Queued)
				++count;
		}
		return count;
	}

	std::size_t JobSystem::GetMaxQueueCapacity() const
	{
		std::lock_guard<std::mutex> lock(m_QueueSafetyMutex);
		return m_MaxQueueCapacity;
	}

	bool JobSystem::IsQueueFull() const
	{
		return GetQueuedJobCount() >= GetMaxQueueCapacity();
	}

	bool JobSystem::validateThreadCountChange(std::size_t newThreadCount) const
	{
		const std::size_t resolved = resolveThreadCount(newThreadCount);
		const std::size_t queuedCount = GetQueuedJobCount();
		
		// Sanity check: new thread count should not be much smaller than queued job count
		// Allow flexibility: if queue has many jobs, we don't restrict thread reduction too much
		if (queuedCount > 0 && resolved < 1)
			return false;

		return true;
	}

	void JobSystem::expandJobQueue(std::size_t newCapacity)
	{
		std::lock_guard<std::mutex> lock(m_QueueSafetyMutex);
		if (newCapacity > m_MaxQueueCapacity)
			m_MaxQueueCapacity = newCapacity;
	}

	void JobSystem::storeQueuedJobsTemporarily()
	{
		// Jobs are kept in m_Records and remain queued
		// The pause() call ensures they won't execute until unpause()
		std::lock_guard<std::mutex> lock(m_QueueSafetyMutex);
		m_TemporaryJobStorage.clear();
	}

	void JobSystem::restoreQueuedJobsFromTemporary()
	{
		// Jobs are already in the queue after unpause()
		std::lock_guard<std::mutex> lock(m_QueueSafetyMutex);
		m_TemporaryJobStorage.clear();
	}

	void JobSystem::clearTemporaryJobStorage()
	{
		std::lock_guard<std::mutex> lock(m_QueueSafetyMutex);
		m_TemporaryJobStorage.clear();
	}

	bool JobSystem::SafeSetThreadCount(std::size_t newThreadCount, std::string &outMessage)
	{
		if (m_ShutdownRequested.load(std::memory_order_relaxed))
		{
			outMessage = "Cannot change thread count: JobSystem is shutting down";
			return false;
		}

		const std::size_t resolved = resolveThreadCount(newThreadCount);
		const std::size_t currentThreadCount = GetThreadCount();

		if (resolved == currentThreadCount)
		{
			outMessage = "Thread count unchanged (already " + std::to_string(resolved) + ")";
			return SetThreadCount(resolved);
		}

		// Step 1: Validate the new thread count
		if (!validateThreadCountChange(resolved))
		{
			outMessage = "Thread count validation failed: new count (" + std::to_string(resolved) +
						 ") is invalid for queued jobs (" + std::to_string(GetQueuedJobCount()) + ")";
			return false;
		}

		// Step 2: Pause all jobs
		if (!PauseAllJobs())
		{
			outMessage = "Failed to pause jobs";
			return false;
		}

		// Step 3: Store queued jobs temporarily
		storeQueuedJobsTemporarily();

		// Step 4: Change thread count
		if (!SetThreadCount(resolved))
		{
			outMessage = "Failed to set thread count";
			(void)ResumeAllJobs(); // Suppress [[nodiscard]] warning
			clearTemporaryJobStorage();
			return false;
		}

		// Wait briefly for the change to take effect
		std::this_thread::sleep_for(std::chrono::milliseconds(50));

		// Step 5: Restore queued jobs
		restoreQueuedJobsFromTemporary();

		// Step 6: Resume jobs
		if (!ResumeAllJobs())
		{
			outMessage = "Failed to resume jobs";
			return false;
		}

		outMessage = "Thread count changed from " + std::to_string(currentThreadCount) + " to " + std::to_string(resolved);
		return true;
	}
} // namespace SST
