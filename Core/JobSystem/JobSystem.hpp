#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

#include <BS_thread_pool.hpp>

#include "Core/Utils/Memory.hpp"

#include "Core/JobSystem/JobSystemTypes.hpp"

namespace SST
{
	class EventBus;

	class JobSystem
	{
	public:
		using PreExecuteHook = std::function<Unique<IJobExecutionGuard>(const IJob &job)>;

		explicit JobSystem(Ref<EventBus> eventBus = {}, std::size_t threadCount = 0, bool reserveUrgentWorker = false);
		~JobSystem();

		JobSystem(const JobSystem &) = delete;
		JobSystem &operator=(const JobSystem &) = delete;
		JobSystem(JobSystem &&) = delete;
		JobSystem &operator=(JobSystem &&) = delete;

		[[nodiscard]] JobId Submit(const Ref<IJob> &job, JobPriority priority = JobPriority::Normal);
		[[nodiscard]] JobId SubmitAfter(const Ref<IJob> &job, Time::Milliseconds delay, JobPriority priority = JobPriority::Normal);
		[[nodiscard]] bool RequestCancel(JobId id);
        [[nodiscard]] static bool IsCurrentJobCancellationRequested();
		[[nodiscard]] bool Resume(JobId id);
		[[nodiscard]] bool Reset(JobId id);
		[[nodiscard]] bool Retry(JobId id, JobPriority priority = JobPriority::Normal);
		[[nodiscard]] bool RemoveFromHistory(JobId id);
		[[nodiscard]] std::size_t GetThreadCount() const;
		[[nodiscard]] bool SetThreadCount(std::size_t threadCount);
		void SetReserveUrgentWorker(bool reserve) { m_ReserveUrgentWorker = reserve; }
		
		// Safety features for job queue management
		[[nodiscard]] bool PauseAllJobs();
		[[nodiscard]] bool ResumeAllJobs();
		[[nodiscard]] bool SafeSetThreadCount(std::size_t newThreadCount, std::string &outMessage);
		[[nodiscard]] std::size_t GetQueuedJobCount() const;
		[[nodiscard]] std::size_t GetMaxQueueCapacity() const;
		[[nodiscard]] bool IsQueueFull() const;

		[[nodiscard]] std::optional<JobSnapshot> GetJob(JobId id) const;
        [[nodiscard]] std::optional<JobStatus> TryGetStatus(JobId id) const;
		[[nodiscard]] std::vector<JobSnapshot> GetAllJobs() const;
		[[nodiscard]] std::vector<JobSnapshot> GetActiveJobs() const;
		[[nodiscard]] std::vector<JobSnapshot> GetFinishedJobs() const;
		[[nodiscard]] std::vector<JobLogEntry> GetLogs(JobId id) const;

		void RegisterPreExecuteHook(PreExecuteHook hook);
		void Shutdown(bool cancelJobs = false);

	private:
		// Thread pool helpers.
		static std::size_t resolveThreadCount(std::size_t requested);
		static BS::priority_t toBackendPriority(JobPriority priority);
		static bool isFinishedStatus(JobStatus status);

		// Submission and execution pipeline.
		[[nodiscard]] JobId submitInternal(const Ref<IJob> &job, JobPriority priority, JobId parentId, std::optional<Time::Milliseconds> delay);
		void enqueueForExecution(JobId id, const Ref<IJob> &job, JobPriority priority);
		void recordQueued(JobId id, const Ref<IJob> &job, const Time::TimePoint &now, JobId parentId, JobPriority priority);
		void runJob(JobId id, Ref<IJob> job);
		[[nodiscard]] bool waitForJobCooperative(JobId id);

		// Runtime thread-count reconfiguration worker.
		void threadCountWorkerLoop(std::stop_token stopToken);

		// Job state mutation helpers (records/logs/progress).
		void trimHistory() const; // m_RecordsMutex held; retired children remain waitable.
		void markRunning(JobId id, const Time::TimePoint &startedAt);
		void updateProgress(JobId id, float completedWork, float totalWork);
		void updateStage(JobId id, const std::string &stage);
		void updateMessage(JobId id, const std::string &message);
		void appendLog(JobId id, JobLogLevel level, const std::string &message);
		[[nodiscard]] bool isCancellationRequested(JobId id) const;
		void markFinished(JobId id, JobStatus finalStatus, const std::string &errorMessage, const Time::TimePoint &finishedAt, std::optional<StructuredError> error = std::nullopt);

		// Event publishing boundary.
		[[nodiscard]] std::optional<Ref<EventBus>> lockEventBus() const;
		void publishQueuedEvent(JobId id, const IJob &job, const Time::TimePoint &createdAt, JobId parentId, JobPriority priority) const;
		void publishStartedEvent(JobId id, const IJob &job, const Time::TimePoint &startedAt) const;
		void publishProgressEvent(JobId id, float completedWork, float totalWork, const std::string &stage, const std::string &message) const;
		void publishFinishedEvent(JobId id, const IJob &job, JobStatus status, const std::string &errorMessage, const Time::TimePoint &finishedAt) const;

		// Delayed submission worker.
		void delayedWorkerLoop(std::stop_token stopToken);
		void cancelPendingDelayedSubmissions();
		
		// Queue safety and management helpers.
		void expandJobQueue(std::size_t newCapacity);
		[[nodiscard]] bool validateThreadCountChange(std::size_t newThreadCount) const;
		void storeQueuedJobsTemporarily();
		void restoreQueuedJobsFromTemporary();
		void clearTemporaryJobStorage();
		
	private:
		// Shared external integration.
		Ref<EventBus> m_EventBus;

		// Execution backend.
		BS::thread_pool<BS::tp::priority | BS::tp::pause> m_Pool;
		std::atomic<std::size_t> m_ThreadCount;
		BS::thread_pool<BS::tp::priority | BS::tp::pause> m_UrgentPool{1};
		std::atomic_bool m_ReserveUrgentWorker{false};

		// Runtime thread-count reconfiguration channel.
		mutable std::mutex m_ThreadCountMutex;
		std::condition_variable m_ThreadCountCv;
		std::optional<std::size_t> m_PendingThreadCount;
		std::jthread m_ThreadCountWorker;

		// Job record storage.
		mutable std::mutex m_RecordsMutex;
		mutable std::unordered_map<JobId, JobRecord> m_Records;

		// Delayed submission storage and dispatcher.
		mutable std::mutex m_DelayedMutex;
		std::condition_variable m_DelayedCv;
		std::deque<DelayedSubmission> m_DelayedSubmissions;
		std::jthread m_DelayedWorker;

		// Queue safety and expansion.
		mutable std::mutex m_QueueSafetyMutex;
		std::size_t m_MaxQueueCapacity = 1024;
		std::atomic_bool m_AllJobsPaused{false};
		std::vector<std::pair<Ref<IJob>, JobPriority>> m_TemporaryJobStorage;

		// Per-job execution guards registered by higher-level runtime layers.
		mutable std::mutex m_PreExecuteHooksMutex;
		std::vector<PreExecuteHook> m_PreExecuteHooks;

		// Lifecycle control.
		std::atomic<JobId> m_NextId{1};
		std::atomic_bool m_ShutdownRequested{false};
		std::once_flag m_ShutdownOnce;
	};
} // namespace SST
