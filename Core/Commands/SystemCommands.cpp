#include "Core/dspch.hpp"

#include "Core/Commands/SystemCommands.hpp"

#include "Core/Commands/SystemCommandEvents.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Core/Utils/Assert.hpp"

#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <cstdlib>
#endif

namespace SST
{
	UndoCommand::UndoCommand(Ref<UndoStack> undoStack)
		: m_UndoStack(std::move(undoStack))
	{
		DS_ASSERT(m_UndoStack != nullptr, "UndoCommand requires an UndoStack");
	}

	Result<void> UndoCommand::Execute(CommandContext &context)
	{
		return m_UndoStack->Undo(std::move(context));
	}

	RedoCommand::RedoCommand(Ref<UndoStack> undoStack)
		: m_UndoStack(std::move(undoStack))
	{
		DS_ASSERT(m_UndoStack != nullptr, "RedoCommand requires an UndoStack");
	}

	Result<void> RedoCommand::Execute(CommandContext &context)
	{
		return m_UndoStack->Redo(std::move(context));
	}

	OpenCommandPaletteCommand::OpenCommandPaletteCommand(Ref<EventBus> eventBus)
		: m_EventBus(std::move(eventBus))
	{
		DS_ASSERT(m_EventBus != nullptr, "OpenCommandPaletteCommand requires EventBus");
	}

	Result<void> OpenCommandPaletteCommand::Execute(CommandContext &)
	{
		m_EventBus->Queue(CoreEvents::OpenCommandPaletteRequested{});
		return Result<void>{};
	}

	QuitCommand::QuitCommand(Ref<EventBus> eventBus)
		: m_EventBus(std::move(eventBus))
	{
		DS_ASSERT(m_EventBus != nullptr, "QuitCommand requires EventBus");
	}

	Result<void> QuitCommand::Execute(CommandContext &)
	{
		m_EventBus->Queue(CoreEvents::ShutdownRequested{});
		return Result<void>{};
	}

	SaveProjectCommand::SaveProjectCommand(Ref<EventBus> eventBus)
		: m_EventBus(std::move(eventBus))
	{
		DS_ASSERT(m_EventBus != nullptr, "SaveProjectCommand requires EventBus");
	}

	Result<void> SaveProjectCommand::Execute(CommandContext &)
	{
		m_EventBus->Queue(CoreEvents::ProjectSaveRequested{});
		return Result<void>{};
	}

	Result<void> OpenFolderCommand::Execute(CommandContext &)
	{
		std::error_code error;
		std::filesystem::create_directories(m_Folder.Native(), error);
#ifdef _WIN32
		const auto opened = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", m_Folder.Native().c_str(), nullptr, nullptr, SW_SHOWNORMAL));
		if (opened > 32)
			return Result<void>{};
#else
		if (std::system(("xdg-open '" + m_Folder.Utf8() + "' >/dev/null 2>&1 &").c_str()) == 0)
			return Result<void>{};
#endif
		return StructuredError{ErrorCategory::IO, Severity::Error, "Could not open the folder.", "Shell open failed for " + m_Folder.Utf8(),
			"Open the folder manually.", "OpenFolderCommand", "command.open_folder.failed"};
	}
} // namespace SST
