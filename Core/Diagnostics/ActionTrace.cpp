#include "Core/dspch.hpp"

#include "Core/Diagnostics/ActionTrace.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>

#include "Core/BuildInfo.hpp"
#include "Core/Commands/CommandRegistry.hpp"

namespace SST
{
	namespace
	{
		// Tabs and line breaks would split a record; long values (scripts, paths) are cut.
		void appendField(std::string &line, std::string_view value)
		{
			line += '\t';
			if (value.empty())
			{
				line += '-';
				return;
			}
			constexpr std::size_t Limit = 240;
			for (std::size_t i = 0; i < value.size() && i < Limit; ++i)
				line += (value[i] == '\t' || value[i] == '\r' || value[i] == '\n') ? ' ' : value[i];
			if (value.size() > Limit)
				line += "...";
		}

		// "2026-12-15 18:03:12.345" in local time and the day part for the file name.
		std::pair<std::string, std::string> localNow()
		{
			const auto now = std::chrono::system_clock::now();
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
			const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &seconds);
#else
			localtime_r(&seconds, &local);
#endif
			char day[16]{}, time[40]{};
			std::strftime(day, sizeof(day), "%Y-%m-%d", &local);
			std::snprintf(time, sizeof(time), "%s %02d:%02d:%02d.%03d", day, local.tm_hour, local.tm_min, local.tm_sec, static_cast<int>(ms));
			return {time, day};
		}

		const char *stateName(CommandExecutionState state)
		{
			switch (state)
			{
			case CommandExecutionState::Started: return "Started";
			case CommandExecutionState::Succeeded: return "Succeeded";
			case CommandExecutionState::Failed: return "Failed";
			case CommandExecutionState::Rejected: return "Rejected";
			}
			return "?";
		}
	} // namespace

	ActionTrace::ActionTrace(Options options)
		: m_Options(std::move(options))
	{
		if (m_Options.app.empty())
			m_Options.app = "app";
		m_Options.keptFiles = std::max(1, m_Options.keptFiles);
	}

	void ActionTrace::SetEnabled(bool enabled)
	{
		std::lock_guard lock(m_Mutex);
		m_Enabled = enabled;
		if (!enabled && m_File.is_open())
			m_File.close(); // the next enable starts a new session header
		if (!enabled)
			m_Day.clear();
	}

	bool ActionTrace::IsEnabled() const
	{
		std::lock_guard lock(m_Mutex);
		return m_Enabled;
	}

	std::size_t ActionTrace::AddContextProvider(std::function<std::string()> provider)
	{
		std::lock_guard lock(m_Mutex);
		if (!provider)
			return 0;
		m_Providers.emplace_back(m_NextProvider, std::move(provider));
		return m_NextProvider++;
	}

	void ActionTrace::RemoveContextProvider(std::size_t id)
	{
		std::lock_guard lock(m_Mutex);
		std::erase_if(m_Providers, [id](const auto &entry) { return entry.first == id; });
	}

	Path ActionTrace::fileFor(const std::string &day, int index) const
	{
		const std::string name = "actions-" + m_Options.app + "-" + day + (index ? "." + std::to_string(index) : std::string()) + ".log";
		return m_Options.directory / std::filesystem::u8path(name);
	}

	Path ActionTrace::CurrentFile() const
	{
		std::lock_guard lock(m_Mutex);
		return fileFor(m_Day.empty() ? localNow().second : m_Day, 0);
	}

	void ActionTrace::rotate()
	{
		m_File.close();
		std::error_code error;
		std::filesystem::remove(fileFor(m_Day, m_Options.keptFiles - 1).Native(), error);
		for (int i = m_Options.keptFiles - 2; i >= 0; --i)
			if (std::filesystem::exists(fileFor(m_Day, i).Native(), error))
				std::filesystem::rename(fileFor(m_Day, i).Native(), fileFor(m_Day, i + 1).Native(), error);
	}

	void ActionTrace::open(const std::string &day, const std::string &time)
	{
		m_File.close();
		m_Day = day;
		std::error_code error;
		std::filesystem::create_directories(m_Options.directory.Native(), error);
		const Path file = fileFor(day, 0);
		m_Bytes = std::filesystem::exists(file.Native(), error) ? std::filesystem::file_size(file.Native(), error) : 0;
		if (error)
			m_Bytes = 0;
		m_File.open(file.Native(), std::ios::binary | std::ios::app);
		const auto &build = GetBuildInfo();
		std::string header = "#\t" + time;
		appendField(header, m_Options.app);
		appendField(header, "session");
		appendField(header, "version=" + std::string(build.version));
		appendField(header, "commit=" + std::string(build.revision));
		appendField(header, "built=" + std::string(build.builtUtc));
		appendField(header, std::string(build.configuration) + " " + std::string(build.toolchain));
		header += "\tcolumns: time app kind subject detail source context\n";
		m_File << header << std::flush;
		m_Bytes += header.size();
	}

	void ActionTrace::Write(std::string_view kind, std::string_view subject, std::string_view detail, std::string_view source)
	{
		std::vector<std::function<std::string()>> providers;
		{
			std::lock_guard lock(m_Mutex);
			if (!m_Enabled || m_InProvider)
				return;
			for (const auto &entry : m_Providers)
				providers.push_back(entry.second);
			m_InProvider = true; // a provider that triggers a command must not recurse into the trace
		}
		std::string context;
		for (const auto &provider : providers)
		{
			std::string part;
			try { part = provider(); }
			catch (...) { part = "context=error"; }
			if (!part.empty())
				context += (context.empty() ? "" : " ") + part;
		}

		const auto [time, day] = localNow();
		std::string line = time;
		appendField(line, m_Options.app);
		appendField(line, kind);
		appendField(line, subject);
		appendField(line, detail);
		appendField(line, source);
		appendField(line, context);
		line += '\n';

		std::lock_guard lock(m_Mutex);
		m_InProvider = false;
		if (!m_Enabled)
			return;
		try
		{
			if (!m_File.is_open() || day != m_Day)
				open(day, time);
			else if (m_Bytes + line.size() > m_Options.maxBytes)
			{
				rotate();
				open(day, time);
			}
			m_File << line << std::flush;
			m_Bytes += line.size();
		}
		catch (const std::exception &)
		{
			// Diagnostics never break the action being recorded.
		}
	}

	void ActionTrace::OnCommand(const CommandExecutionEvent &event)
	{
		std::string detail = stateName(event.state);
		if (event.error)
			detail += ": " + event.error->code + " " + event.error->userMessage + " " + event.error->technicalDetails;
		Write("command", event.id.value, detail, event.source);
	}
} // namespace SST
