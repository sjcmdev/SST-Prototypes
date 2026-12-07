#pragma once

#include <optional>
#include <chrono>

#include "Core/Diagnostics/StructuredError.hpp"
#include "Core/Input/KeymapResolver.hpp"

namespace SST
{
	class ContextManager;

	struct KeyInputResult
	{
		bool handled = false;
		std::optional<CommandID> commandId;
	};

	class KeyInputProcessor
	{
	public:
		KeyInputProcessor(KeymapResolver &resolver, ContextManager &contextManager);

		using Clock=std::chrono::steady_clock;
		[[nodiscard]] Result<KeyInputResult> HandleKeyPressed(const KeyChord &chord,bool rightAlt=false,bool textInput=false,Clock::time_point now=Clock::now()) const;
		[[nodiscard]] std::string PendingHint(Clock::time_point now=Clock::now()) const;

	private:
		KeymapResolver &m_Resolver;
		ContextManager &m_ContextManager;
		mutable std::optional<KeyChord> m_Prefix;
		mutable Clock::time_point m_Deadline;
	};
} // namespace SST
