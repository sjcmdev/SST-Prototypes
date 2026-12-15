#pragma once

#include <cstdint>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Core/Utils/Path.hpp"

namespace SST
{
	struct CommandExecutionEvent;

	// cmdtrace1 (owner 12-15): user action trace, so an owner remark is replayed from a file instead of guessed.
	// <directory>/actions-<app>-<YYYY-MM-DD>.log, plain tab-separated text, flushed per line (crash-safe).
	// Each session starts with one "#" header line (app, version, commit, build time); then one line per action:
	//   local time (ms) | app | kind | subject | detail | source | context
	// Size cap per day file with numbered rotation (.1 is the newest rotated file).
	class ActionTrace
	{
	public:
		struct Options
		{
			Path directory;
			std::string app;
			std::uintmax_t maxBytes = 4u << 20;
			int keptFiles = 5; // active file + rotated files per day
		};

		explicit ActionTrace(Options options);

		// Off until the application applies config.log.recordActions, so tests and tools write nothing.
		void SetEnabled(bool enabled);
		[[nodiscard]] bool IsEnabled() const;

		// Registered by the host and the app; each returns short "key=value" text appended to every line.
		[[nodiscard]] std::size_t AddContextProvider(std::function<std::string()> provider);
		void RemoveContextProvider(std::size_t id);

		void Write(std::string_view kind, std::string_view subject, std::string_view detail = {}, std::string_view source = {});
		void OnCommand(const CommandExecutionEvent &event);

		[[nodiscard]] const Path &Directory() const { return m_Options.directory; }
		[[nodiscard]] Path CurrentFile() const;

	private:
		[[nodiscard]] Path fileFor(const std::string &day, int index) const;
		void open(const std::string &day, const std::string &time);
		void rotate();

		Options m_Options;
		bool m_Enabled = false;
		std::vector<std::pair<std::size_t, std::function<std::string()>>> m_Providers;
		std::size_t m_NextProvider = 1;
		bool m_InProvider = false;
		std::ofstream m_File;
		std::string m_Day;
		std::uintmax_t m_Bytes = 0;
		mutable std::mutex m_Mutex;
	};
} // namespace SST
