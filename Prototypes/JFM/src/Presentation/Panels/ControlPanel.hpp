#pragma once

#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/Commands/CommandContext.hpp"
#include "Core/Utils/Memory.hpp"
#include "App/JFMUserSettings.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

#include <array>
#include <vector>

namespace SST
{
	class CommandRegistry;
	class UndoStack;
}

namespace SST::Prototypes::JFM
{
	class ControlPanel final : public EditorWindow
	{
	public:
		ControlPanel(
			Ref<JFMWorkspaceStore> store,
			Ref<JFMUserSettingsStore> settings,
			Ref<EventBus> eventBus,
			WeakRef<CommandRegistry> commandRegistry,
			WeakRef<UndoStack> undoStack);

		[[nodiscard]] WindowDuplicate Duplicate() const override;
		void RenderContent() override;
        void OnContentSkipped() override;

	private:
		float m_TemperatureK = 300.0f;
        bool m_TemperatureHeld = false;
        void Execute(const char *commandId, CommandContext context = {}) const;
		void FinishRangeUndoGroup(bool cancel = false);
		void FinishTunedUndoGroup(bool cancel = false);
		void ResetTuning(ProjectHandle project, const std::vector<CharacteristicId> &ids);
		void RenderModelControls(ProjectHandle project, const std::vector<CharacteristicId> &ids);
		void RenderPrefitDisplayControls();
		void RenderColorControls(ProjectHandle project, const std::vector<CharacteristicId> &ids, const JFMCharacteristicInfo &activeInfo);
		void RenderRangeControls(ProjectHandle project, const std::vector<CharacteristicId> &ids, const JFMCharacteristicRecord &activeRecord);
		void RenderSolverControls(ProjectHandle project, const std::vector<CharacteristicId> &ids, const JFMCharacteristicInfo &activeInfo);
		void RenderTunedControls(ProjectHandle project, const std::vector<CharacteristicId> &ids, const JFMCharacteristicInfo &activeInfo);
		void RenderParameterTable(ProjectHandle project, const JFMCharacteristicInfo &activeInfo);

		Ref<JFMWorkspaceStore> m_Store;
		Ref<JFMUserSettingsStore> m_Settings;
		Ref<EventBus> m_EventBus;
		WeakRef<CommandRegistry> m_CommandRegistry;
		WeakRef<UndoStack> m_UndoStack;
		CharacteristicId m_RangeCharacteristic = InvalidCharacteristicId;
		int m_LowerIndex = 0;
		int m_UpperIndex = 0;
		bool m_RangeUndoGroupOpen = false;
		bool m_RangeHeldLastFrame = false;
		bool m_TunedUndoGroupOpen = false;
		bool m_TunedHeldLastFrame = false;
		bool m_AutoFixDuringTuning = true;
		std::string m_TunedAutoFixedParameter;
		bool m_TunedAutoFixedWasFree = false;
		bool m_HidePrefitParameters = false;
		ProjectHandle m_ColorDraftProject = InvalidProjectHandle;
		std::vector<CharacteristicId> m_ColorDraftIds;
		std::optional<sst::ui::plot::Color> m_ColorDraftSource;
		std::array<float, 4> m_ColorDraft = {0.95f, 0.45f, 0.08f, 1.0f};
	};
} // namespace SST::Prototypes::JFM
