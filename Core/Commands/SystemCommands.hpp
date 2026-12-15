#pragma once

#include "Core/Commands/Command.hpp"
#include "Core/Utils/Memory.hpp"
#include "Core/Utils/Path.hpp"

namespace SST
{
	class EventBus;
	class UndoStack;

	class UndoCommand final : public ICommand
	{
	public:
		explicit UndoCommand(Ref<UndoStack> undoStack);
		Result<void> Execute(CommandContext &context) override;
		std::string Description() const override { return "Undo"; }

	private:
		Ref<UndoStack> m_UndoStack;
	};

	class RedoCommand final : public ICommand
	{
	public:
		explicit RedoCommand(Ref<UndoStack> undoStack);
		Result<void> Execute(CommandContext &context) override;
		std::string Description() const override { return "Redo"; }

	private:
		Ref<UndoStack> m_UndoStack;
	};

	class OpenCommandPaletteCommand final : public ICommand
	{
	public:
		explicit OpenCommandPaletteCommand(Ref<EventBus> eventBus);
		Result<void> Execute(CommandContext &context) override;
		std::string Description() const override { return "Open Command Palette"; }

	private:
		Ref<EventBus> m_EventBus;
	};

	class QuitCommand final : public ICommand
	{
	public:
		explicit QuitCommand(Ref<EventBus> eventBus);
		Result<void> Execute(CommandContext &context) override;
		std::string Description() const override { return "Quit Application"; }

	private:
		Ref<EventBus> m_EventBus;
	};

	class SaveProjectCommand final : public ICommand
	{
	public:
		explicit SaveProjectCommand(Ref<EventBus> eventBus);
		Result<void> Execute(CommandContext &context) override;
		std::string Description() const override { return "Save Project"; }

	private:
		Ref<EventBus> m_EventBus;
	};

	// cmdtrace1: Help > Open actions log folder; opens the folder of actions-<app>-<date>.log in the file manager.
	class OpenFolderCommand final : public ICommand
	{
	public:
		explicit OpenFolderCommand(Path folder) : m_Folder(std::move(folder)) {}
		Result<void> Execute(CommandContext &context) override;
		std::string Description() const override { return "Open folder"; }

	private:
		Path m_Folder;
	};
} // namespace SST
