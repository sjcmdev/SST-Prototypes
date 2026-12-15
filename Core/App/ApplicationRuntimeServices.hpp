#pragma once

#include "App/ApplicationState.hpp"
#include "Core/Utils/Memory.hpp"

namespace SST
{
	class ActionTrace;
	class CommandRegistry;
	class ContextManager;
	class EventBus;
	class JobSystem;
	class KeymapResolver;
	class Notifier;
	class ProgressTracker;
	class UndoStack;

	struct ApplicationRuntimeServices
	{
		WeakRef<EventBus> eventBus;
		WeakRef<JobSystem> jobSystem;
		WeakRef<ProgressTracker> progressTracker;
		WeakRef<CommandRegistry> commandRegistry;
		WeakRef<UndoStack> undoStack;
		WeakRef<KeymapResolver> keymapResolver;
		WeakRef<ContextManager> contextManager;
		WeakRef<Notifier> notifier;
		WeakRef<ActionTrace> actionTrace; // cmdtrace1: apps add context providers (active graph/layer)
		const ApplicationConfig *config = nullptr;
		Path configDirectory;
		ApplicationPaths paths;
	};
} // namespace SST
