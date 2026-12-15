#include "Core/dspch.hpp"
#include "Core/App/Managers/ConfigManager.hpp"
#include "Core/App/Managers/SettingsReset.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/JobSystem/JobSystem.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Input/KeyBindingEvents.hpp"
#include "Core/Utils/Input.hpp"
#include "Core/App/Application.hpp"
#include "Core/App/Managers/ConfigManager.hpp"
#include "Core/Logging/Logger.hpp"
#include "App/Serialization/YamlConfigSerializer.hpp"
#include "Events/EditorUiEvents.hpp"
#include "Presentation/Panels/SettingsPanel.hpp"

namespace SST
{
	namespace
	{
		template <std::size_t N>
		void copyToBuffer(std::array<char, N> &buffer, std::string_view value)
		{
			std::snprintf(buffer.data(), buffer.size(), "%s", std::string(value).c_str());
		}

		void sliderRule(const char *label, float &value, float minValue, float maxValue)
		{
			ImGui::SliderFloat(label, &value, minValue, maxValue, "%.3f");
		}

		std::string resolveFontLabel(const Ref<EditorUiState> &uiState, std::string_view fontPath)
		{
			if (uiState == nullptr)
				return "<editor unavailable>";

			for (const EditorFontOption &option : uiState->fontOptions)
			{
				if (option.path == fontPath)
					return option.label;
			}

			return fontPath.empty() ? "<default font>" : "Custom path";
		}

		constexpr std::array<LogLevel, 6> LogLevels = {
			LogLevel::Trace,
			LogLevel::Debug,
			LogLevel::Info,
			LogLevel::Warn,
			LogLevel::Error,
			LogLevel::Critical,
		};

		template <typename EventType>
		bool queueEvent(const Ref<EventBus> &eventBus, const EventType &event)
		{
			if (eventBus == nullptr)
				return false;

			eventBus->Queue(event);
			return true;
		}

		template <typename EventType>
		SubscriptionHandle subscribeSettings(
			EventBus &bus,
			SettingsPanel &settings,
			void (SettingsPanel::*method)(const EventType &))
		{
			return bus.Subscribe<EventType>(std::bind_front(method, &settings));
		}

		constexpr std::size_t kSettingsUndoHistoryLimit = 256;
	} // namespace

	SettingsPanel::SettingsPanel(Ref<EventBus> eventBus,
	                   WeakRef<JobSystem> jobSystem,
	                   WeakRef<EditorUiState> uiState,
	                   WeakRef<KeymapResolver> keymapResolver,
	                   WeakRef<CommandRegistry> commandRegistry,
	                   ApplicationConfig initialConfig,
	                   std::vector<SettingsTabExtension> tabExtensions,
	                   std::string title,
	                   bool visibleByDefault)
		: EditorWindow("core.settings", std::move(title), visibleByDefault, {.duplicable=true,.home=DockZone::Bottom}),
		  m_DraftConfig(std::move(initialConfig)),
		  m_TabExtensions(std::move(tabExtensions)),
		  m_EventBus(std::move(eventBus)),
		  m_JobSystem(std::move(jobSystem)),
		  m_UiState(std::move(uiState)),
		  m_KeymapResolver(std::move(keymapResolver)),
		  m_CommandRegistry(std::move(commandRegistry))
	{
		bindConfigEvents();
		if (m_DraftInitialized)
			m_ProfileManager.Bind(m_EventBus);
	}

	SettingsPanel::SettingsPanel(const SettingsPanel &other)
		: EditorWindow(other),
		  m_DraftInitialized(other.m_DraftInitialized),
		  m_DraftDirty(other.m_DraftDirty),
		  m_LayoutListRequested(other.m_LayoutListRequested),
		  m_ShowSidebar(other.m_ShowSidebar),
		  m_IsApplyingHistory(other.m_IsApplyingHistory),
		  m_BlockHistoryCaptureForFrame(other.m_BlockHistoryCaptureForFrame),
 		m_SelectedTab(other.m_SelectedTab),
		  m_DraftConfig(other.m_DraftConfig),
		  m_WindowTitleBuffer(other.m_WindowTitleBuffer),
		  m_LogFilePathBuffer(other.m_LogFilePathBuffer),
		  m_FontPathBuffer(other.m_FontPathBuffer),
		  m_ThemeSavePathBuffer(other.m_ThemeSavePathBuffer),
		  m_ThemeLoadPathBuffer(other.m_ThemeLoadPathBuffer),
		  m_LayoutPathBuffer(other.m_LayoutPathBuffer),
		  m_KeyBindingSearchBuffer(other.m_KeyBindingSearchBuffer),
		  m_UndoHistory(other.m_UndoHistory),
		  m_RedoHistory(other.m_RedoHistory),
		  m_PendingUndoSnapshot(other.m_PendingUndoSnapshot),
		  m_StatusMessage(other.m_StatusMessage),
		  m_TabExtensions(other.m_TabExtensions),
		  m_SelectedExtensionTab(other.m_SelectedExtensionTab),
		  m_EventBus(other.m_EventBus),
		  m_JobSystem(other.m_JobSystem),
		  m_UiState(other.m_UiState),
		  m_KeymapResolver(other.m_KeymapResolver),
		  m_CommandRegistry(other.m_CommandRegistry)
	{
		bindConfigEvents();
	}

	WindowDuplicate SettingsPanel::Duplicate() const
	{
		return {CreateRef<SettingsPanel>(*this), {}};
	}

	bool SettingsPanel::IsUrgentWorkerReserved() const
	{
		return m_DraftInitialized ? m_DraftConfig.jobs.reserveUrgentWorker : true;
	}

	float SettingsPanel::GetFontScaleStep() const
	{
		return m_DraftInitialized ? m_DraftConfig.ui.fontScaleStep : 0.1f;
	}

	float SettingsPanel::GetFontScale() const
	{
		return m_DraftInitialized ? m_DraftConfig.ui.fontScale : 1.0f;
	}

	void SettingsPanel::RenderContent()
	{
		ensureDraftInitialized();
		if (!IsVisible())
			return;
		const ApplicationConfig frameStartConfig = m_DraftConfig;


		if (m_ShowSidebar)
		{
			ImGui::BeginChild("SettingsSidebar", ImVec2(190.0f, 0.0f), true);
			renderSidebar();
			ImGui::EndChild();
			ImGui::SameLine();
		}

		ImGui::BeginChild("SettingsContent", ImVec2(0.0f, 0.0f), true);
		renderActionBar();
        if (m_SelectedExtensionTab < 0 && (m_SelectedTab == Tab::System || m_SelectedTab == Tab::Interface || m_SelectedTab == Tab::Viewport)) {
            if (ImGui::Button("Reset this section...")) ImGui::OpenPopup("Reset settings section");
            if (ImGui::BeginPopupModal("Reset settings section", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted("Restore built-in defaults for this section? Other settings and project data stay intact.");
                ImGui::TextUnformatted("Use Undo to restore the previous settings. Apply & save persists the reset.");
                if (ImGui::Button("Reset section")) {
                    auto commands=m_CommandRegistry.lock();auto jobs=m_JobSystem.lock();
                    if(commands && jobs) {
                        const auto section=m_SelectedTab==Tab::System ? SettingsSection::System : m_SelectedTab==Tab::Interface ? SettingsSection::Interface : SettingsSection::Viewport;
                        auto result=ResetSettingsSection(*commands,*jobs,m_DraftConfig,section);
                        if(result) {
                            m_DraftConfig=std::move(result.Value()); refreshDraftBuffers();m_DraftDirty=true;
                            m_StatusMessage="Section reset previewed. Apply & save to keep it; Undo to restore.";
                        } else m_StatusMessage=result.Error().userMessage+" "+result.Error().suggestion;
                    } else m_StatusMessage="Settings reset is unavailable. Restart the application and retry.";
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }

		if (m_SelectedExtensionTab >= 0 && m_SelectedExtensionTab < static_cast<int>(m_TabExtensions.size()))
		{
			if (m_TabExtensions[static_cast<std::size_t>(m_SelectedExtensionTab)].renderer)
				m_TabExtensions[static_cast<std::size_t>(m_SelectedExtensionTab)].renderer();
		}
		else switch (m_SelectedTab)
		{
		case SettingsPanel::Tab::System:
			renderSystemTab();
			break;
		case SettingsPanel::Tab::Interface:
			renderDisplayTab();
			break;
		case SettingsPanel::Tab::Profiles:
			renderProfilesTab();
			break;
		case SettingsPanel::Tab::Layout:
			renderLayoutTab();
			break;
		case SettingsPanel::Tab::Viewport:
			renderViewportTab();
			break;
		case SettingsPanel::Tab::Input:
			renderInputTab();
			break;
		case SettingsPanel::Tab::KeyBindings:
			renderKeyBindingsTab();
			break;
		case SettingsPanel::Tab::FilePaths:
			renderFilePathsTab();
			break;
		default:
			ImGui::TextUnformatted("This section is a placeholder for future YAML-backed settings.");
			break;
		}

		maybeApplyPreview();
		captureHistoryAfterRender(frameStartConfig);
		ImGui::EndChild();

	}

	void SettingsPanel::ensureDraftInitialized()
	{
		if (m_DraftInitialized)
			return;

		syncDraftFromCurrentConfig();
		m_ProfileManager.Bind(m_EventBus);
	}

	void SettingsPanel::syncDraftFromCurrentConfig()
	{
		if (auto uiState = m_UiState.lock())
		{
			m_DraftConfig.ui.fontScale = std::clamp(uiState->fontScale, m_DraftConfig.ui.fontScaleMin, m_DraftConfig.ui.fontScaleMax);
			m_DraftConfig.ui.fontScaleStep = std::clamp(uiState->fontScaleStep, m_DraftConfig.ui.fontScaleStepMin, m_DraftConfig.ui.fontScaleStepMax);
			m_DraftConfig.ui.fontPath = uiState->selectedFontPath;
			m_DraftConfig.jobs.defaultWorkerThreadCount = uiState->defaultWorkerThreadCount;
			m_DraftConfig.jobs.reserveUrgentWorker = uiState->reserveUrgentWorkerByDefault;
			m_DraftConfig.appearance = uiState->appearance;
			m_DraftConfig.paths = uiState->paths;
			m_DraftConfig.layout.imGuiIniPath = uiState->layoutPath;
		}
		refreshDraftBuffers();
		m_DraftDirty = false;
		m_DraftInitialized = true;
	}

	void SettingsPanel::refreshDraftBuffers()
	{
		copyToBuffer(m_WindowTitleBuffer, m_DraftConfig.window.title);
		copyToBuffer(m_LogFilePathBuffer, m_DraftConfig.log.filePath.Utf8());
		copyToBuffer(m_FontPathBuffer, m_DraftConfig.ui.fontPath);
	}

	void SettingsPanel::syncDraftFromBuffers()
	{
		m_DraftConfig.window.title = m_WindowTitleBuffer.data();
		m_DraftConfig.log.filePath = Path::FromResolved(std::filesystem::u8path(std::string(m_LogFilePathBuffer.data())));
		m_DraftConfig.ui.fontPath = m_FontPathBuffer.data();
	}

	bool SettingsPanel::configsEquivalent(const ApplicationConfig &left, const ApplicationConfig &right) const
	{
		return left == right;
	}

	void SettingsPanel::pushUndoSnapshot(const ApplicationConfig &snapshot)
	{
		if (!m_UndoHistory.empty() && configsEquivalent(m_UndoHistory.back(), snapshot))
			return;

		m_UndoHistory.push_back(snapshot);
		if (m_UndoHistory.size() > kSettingsUndoHistoryLimit)
			m_UndoHistory.erase(m_UndoHistory.begin());
	}

	void SettingsPanel::clearRedoHistory()
	{
		m_RedoHistory.clear();
	}

	void SettingsPanel::performUndo()
	{
		if (m_UndoHistory.empty())
		{
			DS_LOG_INFO("Settings undo ignored: history is empty");
			return;
		}

		m_IsApplyingHistory = true;
		DS_LOG_INFO(
			"Settings undo begin undo_depth={} redo_depth={}",
			m_UndoHistory.size(),
			m_RedoHistory.size());
		m_RedoHistory.push_back(m_DraftConfig);
		if (m_RedoHistory.size() > kSettingsUndoHistoryLimit)
			m_RedoHistory.erase(m_RedoHistory.begin());

		m_DraftConfig = m_UndoHistory.back();
		m_UndoHistory.pop_back();
		m_PendingUndoSnapshot.reset();
		refreshDraftBuffers();
		m_DraftDirty = true;
		m_BlockHistoryCaptureForFrame = true;
		(void)applyDraft(false);
		m_IsApplyingHistory = false;
		m_StatusMessage = "Undo applied.";
		DS_LOG_INFO(
			"Settings undo complete undo_depth={} redo_depth={}",
			m_UndoHistory.size(),
			m_RedoHistory.size());
	}

	void SettingsPanel::performRedo()
	{
		if (m_RedoHistory.empty())
		{
			DS_LOG_INFO("Settings redo ignored: history is empty");
			return;
		}

		m_IsApplyingHistory = true;
		DS_LOG_INFO(
			"Settings redo begin undo_depth={} redo_depth={}",
			m_UndoHistory.size(),
			m_RedoHistory.size());
		pushUndoSnapshot(m_DraftConfig);

		m_DraftConfig = m_RedoHistory.back();
		m_RedoHistory.pop_back();
		m_PendingUndoSnapshot.reset();
		refreshDraftBuffers();
		m_DraftDirty = true;
		m_BlockHistoryCaptureForFrame = true;
		(void)applyDraft(false);
		m_IsApplyingHistory = false;
		m_StatusMessage = "Redo applied.";
		DS_LOG_INFO(
			"Settings redo complete undo_depth={} redo_depth={}",
			m_UndoHistory.size(),
			m_RedoHistory.size());
	}

	void SettingsPanel::captureHistoryAfterRender(const ApplicationConfig &frameStartConfig)
	{
		if (m_BlockHistoryCaptureForFrame)
		{
			m_BlockHistoryCaptureForFrame = false;
			return;
		}
		if (m_IsApplyingHistory)
			return;

		const bool changedThisFrame = !configsEquivalent(frameStartConfig, m_DraftConfig);
		const bool itemActive = ImGui::IsAnyItemActive();
		if (itemActive)
		{
			if (changedThisFrame && !m_PendingUndoSnapshot.has_value())
			{
				m_PendingUndoSnapshot = frameStartConfig;
				DS_LOG_INFO("Settings undo snapshot staged (interactive edit)");
			}
			return;
		}

		if (m_PendingUndoSnapshot.has_value())
		{
			if (!configsEquivalent(*m_PendingUndoSnapshot, m_DraftConfig))
			{
				pushUndoSnapshot(*m_PendingUndoSnapshot);
				clearRedoHistory();
				DS_LOG_INFO(
					"Settings undo snapshot committed undo_depth={} redo_cleared",
					m_UndoHistory.size());
			}
			m_PendingUndoSnapshot.reset();
			return;
		}

		if (!changedThisFrame)
			return;

		pushUndoSnapshot(frameStartConfig);
		clearRedoHistory();
		DS_LOG_INFO(
			"Settings undo snapshot committed (non-interactive) undo_depth={} redo_cleared",
			m_UndoHistory.size());
	}

	bool SettingsPanel::applyDraft(bool persist)
	{
		using namespace AppEvents::Config;

		syncDraftFromBuffers();

		m_DraftConfig.ui.fontScaleMax = std::max(m_DraftConfig.ui.fontScaleMax, m_DraftConfig.ui.fontScaleMin);
		m_DraftConfig.ui.fontScale = std::clamp(m_DraftConfig.ui.fontScale, m_DraftConfig.ui.fontScaleMin, m_DraftConfig.ui.fontScaleMax);

		m_DraftConfig.ui.fontScaleStepMax = std::max(m_DraftConfig.ui.fontScaleStepMax, m_DraftConfig.ui.fontScaleStepMin);
		m_DraftConfig.ui.fontScaleStep = std::clamp(
			m_DraftConfig.ui.fontScaleStep,
			m_DraftConfig.ui.fontScaleStepMin,
			m_DraftConfig.ui.fontScaleStepMax);
		m_DraftConfig.ui.fontScaleStepSliderMax = std::clamp(
			m_DraftConfig.ui.fontScaleStepSliderMax,
			m_DraftConfig.ui.fontScaleStepMin,
			m_DraftConfig.ui.fontScaleStepMax);

		m_DraftConfig.jobs.defaultWorkerThreadCount = std::max(1, m_DraftConfig.jobs.defaultWorkerThreadCount);
		m_DraftConfig.eventQueue.initialCapacity = std::max<std::size_t>(m_DraftConfig.eventQueue.initialCapacity, 32);
		m_DraftConfig.eventQueue.growthStep = std::max<std::size_t>(m_DraftConfig.eventQueue.growthStep, 32);
		m_DraftConfig.window.width = std::max(320, m_DraftConfig.window.width);
		m_DraftConfig.window.height = std::max(240, m_DraftConfig.window.height);

		if (!queueEvent(m_EventBus, ApplyRequested{m_DraftConfig, persist}))
		{
			m_StatusMessage = "Apply failed: EventBus unavailable.";
			return false;
		}

		m_StatusMessage = persist ? "Apply & save queued." : "Runtime apply queued.";
		return true;
	}

	bool SettingsPanel::saveDraftAsDefaults()
	{
		using namespace AppEvents::Config;

		syncDraftFromBuffers();

		if (!queueEvent(m_EventBus, SaveDefaultsRequested{m_DraftConfig}))
		{
			m_StatusMessage = "Save defaults failed: EventBus unavailable.";
			return false;
		}

		m_StatusMessage = "Default YAML save queued.";
		return true;
	}

	void SettingsPanel::applyRuntimePreview()
	{
		using namespace AppEvents::Config;
		using namespace EditorUiEvents;

		syncDraftFromBuffers();

		if (auto uiState = m_UiState.lock())
		{
			const bool fontPathChanged = uiState->selectedFontPath != m_DraftConfig.ui.fontPath;
			uiState->fontScale = std::clamp(m_DraftConfig.ui.fontScale, m_DraftConfig.ui.fontScaleMin, m_DraftConfig.ui.fontScaleMax);
			uiState->fontScaleStep = std::clamp(m_DraftConfig.ui.fontScaleStep, m_DraftConfig.ui.fontScaleStepMin, m_DraftConfig.ui.fontScaleStepMax);
			uiState->selectedFontPath = m_DraftConfig.ui.fontPath;
			uiState->appearance = m_DraftConfig.appearance;
			(void)queueEvent(m_EventBus, ConfigPreviewRequested{m_DraftConfig.ui});
			(void)queueEvent(m_EventBus, AppearancePreviewRequested{m_DraftConfig.appearance});
			if (fontPathChanged)
				(void)queueEvent(m_EventBus, FontReloadRequested{});
		}

		if (m_DraftConfig.ui.settingsAutoSaveOnPreview)
		{
			if (queueEvent(m_EventBus, SaveUserRequested{m_DraftConfig}))
				m_StatusMessage = "Preview applied; auto-save queued.";
			else
				m_StatusMessage = "Preview applied; auto-save failed: EventBus unavailable.";
		}
	}

	void SettingsPanel::maybeApplyPreview()
	{
		if (!m_DraftDirty || !m_DraftConfig.ui.settingsPreviewEnabled)
			return;

		if (ImGui::IsAnyItemActive())
			return;

		applyRuntimePreview();
		m_DraftDirty = false;
	}

	void SettingsPanel::previewAppearanceIfEnabled()
	{
		using namespace EditorUiEvents;

		if (!m_DraftConfig.ui.settingsPreviewEnabled)
			return;

		if (auto uiState = m_UiState.lock())
		{
			uiState->appearance = m_DraftConfig.appearance;
			(void)queueEvent(m_EventBus, AppearancePreviewRequested{m_DraftConfig.appearance});
		}
	}

	void SettingsPanel::bindConfigEvents()
	{
		if (m_EventBus == nullptr)
			return;

		using namespace AppEvents::Config;

		AddSubscription(subscribeSettings<Applied>(*m_EventBus, *this, &SettingsPanel::onConfigApplied));
		AddSubscription(subscribeSettings<ApplyFailed>(*m_EventBus, *this, &SettingsPanel::onConfigApplyFailed));
		AddSubscription(subscribeSettings<UserSaved>(*m_EventBus, *this, &SettingsPanel::onUserConfigSaved));
		AddSubscription(subscribeSettings<UserSaveFailed>(*m_EventBus, *this, &SettingsPanel::onUserConfigSaveFailed));
		AddSubscription(subscribeSettings<DefaultsSaved>(*m_EventBus, *this, &SettingsPanel::onDefaultsSaved));
		AddSubscription(subscribeSettings<DefaultsSaveFailed>(*m_EventBus, *this, &SettingsPanel::onDefaultsSaveFailed));
		AddSubscription(subscribeSettings<EditorUiEvents::LayoutListLoaded>(*m_EventBus, *this, &SettingsPanel::onLayoutListLoaded));
		AddSubscription(subscribeSettings<EditorUiEvents::LayoutListFailed>(*m_EventBus, *this, &SettingsPanel::onLayoutListFailed));
	}

	void SettingsPanel::onConfigApplied(const AppEvents::Config::Applied &event)
	{
		m_DraftConfig = event.config;
		refreshDraftBuffers();
		m_DraftDirty = false;
		m_DraftInitialized = true;
		m_StatusMessage = event.persisted ? "Settings applied and saved to YAML." : "Settings applied.";
		DS_LOG_INFO("SettingsPanel apply complete persisted={} title=\"{}\"", event.persisted, m_DraftConfig.window.title);
	}

	void SettingsPanel::onConfigApplyFailed(const AppEvents::Config::ApplyFailed &event)
	{
		m_StatusMessage = event.persist ? "Apply & save failed: " + event.error : "Apply failed: " + event.error;
		DS_LOG_WARN("SettingsPanel apply failed persist={} error={}", event.persist, event.error);
	}

	void SettingsPanel::onUserConfigSaved(const AppEvents::Config::UserSaved &event)
	{
		m_DraftConfig = event.config;
		refreshDraftBuffers();
		m_DraftDirty = false;
		m_StatusMessage = "Settings applied and user YAML saved.";
		DS_LOG_INFO("SettingsPanel user config saved title=\"{}\"", m_DraftConfig.window.title);
	}

	void SettingsPanel::onUserConfigSaveFailed(const AppEvents::Config::UserSaveFailed &event)
	{
		(void)event.config;
		m_StatusMessage = "User YAML save failed: " + event.error;
		DS_LOG_ERROR("SettingsPanel user config save failed error={}", event.error);
	}

	void SettingsPanel::onDefaultsSaved(const AppEvents::Config::DefaultsSaved &event)
	{
		(void)event.config;
		m_StatusMessage = "Default YAML saved.";
		DS_LOG_INFO("SettingsPanel default config saved");
	}

	void SettingsPanel::onDefaultsSaveFailed(const AppEvents::Config::DefaultsSaveFailed &event)
	{
		(void)event.config;
		m_StatusMessage = "Save defaults failed: " + event.error;
		DS_LOG_ERROR("SettingsPanel default config save failed error={}", event.error);
	}

	void SettingsPanel::onLayoutListLoaded(const EditorUiEvents::LayoutListLoaded &event)
	{
		if (auto uiState = m_UiState.lock())
		{
			uiState->availableLayouts = event.layouts;
			uiState->layoutStatusMessage = event.layouts.empty()
				? "No .ini layouts found in " + event.directory.Utf8()
				: "Layouts refreshed: " + std::to_string(event.layouts.size());
		}
		m_LayoutListRequested = false;
	}

	void SettingsPanel::onLayoutListFailed(const EditorUiEvents::LayoutListFailed &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->layoutStatusMessage = "Layout refresh failed: " + event.error;
		m_LayoutListRequested = false;
	}

	void SettingsPanel::renderActionBar()
	{
		ImGui::TextUnformatted("Configuration editor");
		ImGui::TextWrapped("This panel edits YAML-backed application settings. Preview updates runtime without touching disk, while Apply & Save also persists the current snapshot.");

		if (ImGui::Button("Reload current config"))
			syncDraftFromCurrentConfig();

		ImGui::SameLine();
		if (ImGui::Button("Preview now"))
			(void)applyDraft(false);

		ImGui::SameLine();
		if (ImGui::Button("Apply & Save YAML"))
			(void)applyDraft(true);

		ImGui::SameLine();
		if (ImGui::Button("Save as defaults"))
			(void)saveDraftAsDefaults();

		ImGui::SameLine();
		ImGui::BeginDisabled(m_UndoHistory.empty());
		if (ImGui::Button("Undo"))
			performUndo();
		ImGui::EndDisabled();

		ImGui::SameLine();
		ImGui::BeginDisabled(m_RedoHistory.empty());
		if (ImGui::Button("Redo"))
			performRedo();
		ImGui::EndDisabled();

		ImGui::SameLine();
		renderSidebarVisibilityToggle();

		ImGuiIO &io = ImGui::GetIO();
		const bool canUseHistoryShortcuts =
			ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
			!io.WantTextInput &&
			!ImGui::IsAnyItemActive();
		if (canUseHistoryShortcuts && io.KeyCtrl)
		{
			const bool redoViaCtrlShiftZ = io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Z, false);
			const bool redoViaCtrlY = ImGui::IsKeyPressed(ImGuiKey_Y, false);
			if (redoViaCtrlShiftZ || redoViaCtrlY)
				performRedo();
			else if (ImGui::IsKeyPressed(ImGuiKey_Z, false))
				performUndo();
		}

		if (ImGui::Checkbox("Application preview", &m_DraftConfig.ui.settingsPreviewEnabled))
			m_DraftDirty = true;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Apply changes to the running app after editing is finished.");

		ImGui::SameLine();
		ImGui::BeginDisabled(!m_DraftConfig.ui.settingsPreviewEnabled);
		if (ImGui::Checkbox("Auto-save with preview", &m_DraftConfig.ui.settingsAutoSaveOnPreview))
			m_DraftDirty = true;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("When preview is enabled, also write YAML automatically after each applied change.");
		ImGui::EndDisabled();

		ImGui::SameLine();
		if (m_DraftDirty)
			ImGui::TextColored(ImVec4(0.94f, 0.54f, 0.14f, 1.0f), "Unsaved changes");
		else
			ImGui::TextDisabled("In sync");

		if (!m_StatusMessage.empty())
			ImGui::TextWrapped("%s", m_StatusMessage.c_str());

		ImGui::Separator();
	}

	void SettingsPanel::renderSidebarVisibilityToggle()
	{
		const ImVec2 size(54.0f, 0.0f);
		const ImGuiStyle &style = ImGui::GetStyle();
		const ImVec4 accent = style.Colors[ImGuiCol_HeaderActive];
		const ImVec4 neutral = style.Colors[ImGuiCol_Button];
		const ImVec4 neutralHovered = style.Colors[ImGuiCol_ButtonHovered];
		const ImVec4 neutralActive = style.Colors[ImGuiCol_ButtonActive];

		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, style.ItemSpacing.y));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
		ImGui::PushStyleColor(ImGuiCol_Button, m_ShowSidebar ? accent : neutral);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, m_ShowSidebar ? accent : neutralHovered);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, m_ShowSidebar ? accent : neutralActive);
		if (ImGui::Button("On", size))
			m_ShowSidebar = true;
		ImGui::PopStyleColor(3);

		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Button, m_ShowSidebar ? neutral : accent);
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, m_ShowSidebar ? neutralHovered : accent);
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, m_ShowSidebar ? neutralActive : accent);
		if (ImGui::Button("Off", size))
			m_ShowSidebar = false;
		ImGui::PopStyleColor(3);

		ImGui::PopStyleVar(2);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
			ImGui::SetTooltip("Toggle category sidebar");
	}

	void SettingsPanel::renderSidebar()
	{
		const char *tabs[] = {
			"System",
			"Interface",
			"Profiles",
			"Layout",
			"Viewport",
			"Editing",
			"Animation",
			"Input",
			"Key Bindings",
			"File Paths",
		};

		const int tabCount = static_cast<int>(SettingsPanel::Tab::Count);
		for (int i = 0; i < tabCount; ++i)
		{
			const auto tab = static_cast<SettingsPanel::Tab>(i);
			const bool selected = m_SelectedExtensionTab < 0 && (m_SelectedTab == tab);
			if (ImGui::Selectable(tabs[i], selected))
			{
				m_SelectedTab = tab;
				m_SelectedExtensionTab = -1;
			}
		}

		if (!m_TabExtensions.empty())
		{
			ImGui::Separator();
			for (std::size_t index = 0; index < m_TabExtensions.size(); ++index)
			{
				const bool selected = m_SelectedExtensionTab == static_cast<int>(index);
				if (ImGui::Selectable(m_TabExtensions[index].title.c_str(), selected))
					m_SelectedExtensionTab = static_cast<int>(index);
			}
		}
	}

	void SettingsPanel::renderSystemTab()
	{
		auto jobSystem = m_JobSystem.lock();

		ImGui::SeparatorText("Logging");
		if (ImGui::BeginTable("SystemLogging", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Log level");
			ImGui::TableSetColumnIndex(1);
			const char *currentLogLevel = ToString(m_DraftConfig.log.level);
			if (ImGui::BeginCombo("##LogLevel", currentLogLevel))
			{
				for (LogLevel level : LogLevels)
				{
					const bool selected = (level == m_DraftConfig.log.level);
					if (ImGui::Selectable(ToString(level), selected))
					{
						m_DraftConfig.log.level = level;
						m_DraftDirty = true;
					}
					if (selected)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Log to file");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::Checkbox("##LogToFile", &m_DraftConfig.log.toFile))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Trace events");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::Checkbox("##TraceEvents", &m_DraftConfig.log.traceEvents))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Record user actions");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::Checkbox("##RecordActions", &m_DraftConfig.log.recordActions))
				m_DraftDirty = true;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Write commands, control edits, focus and mouse actions to actions-<app>-<date>.log (Help > Open actions log folder).");

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Log file path");
			ImGui::TableSetColumnIndex(1);
			ImGui::PushItemWidth(-1.0f);
			if (ImGui::InputText("##LogFilePath", m_LogFilePathBuffer.data(), m_LogFilePathBuffer.size()))
				m_DraftDirty = true;
			ImGui::PopItemWidth();

			ImGui::EndTable();
		}
		ImGui::TextWrapped("Logger is reinitialized when you click Apply & Save.");

		ImGui::SeparatorText("Job system");
		if (ImGui::BeginTable("SystemJobs", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Compute workers");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::SliderInt("##DefaultWorkerThreads", &m_DraftConfig.jobs.defaultWorkerThreadCount, 1,
				std::max(DefaultComputeWorkerCount(), m_DraftConfig.jobs.defaultWorkerThreadCount)))
			{
				m_DraftConfig.jobs.defaultWorkerThreadCount = std::max(1, m_DraftConfig.jobs.defaultWorkerThreadCount);
				m_DraftDirty = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Default: logical CPUs - 1 (%d). Ctrl+click for exact entry. Existing overrides are retained.", DefaultComputeWorkerCount());

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Reserve urgent worker");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::Checkbox("##ReserveUrgentWorker", &m_DraftConfig.jobs.reserveUrgentWorker))
				m_DraftDirty = true;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Keep one separate worker for High/Highest priority jobs while compute workers are busy.");

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Effective threads after apply");
			ImGui::TableSetColumnIndex(1);
			ImGui::Text("%d",
			            m_DraftConfig.jobs.defaultWorkerThreadCount + (m_DraftConfig.jobs.reserveUrgentWorker ? 1 : 0));

			if (jobSystem != nullptr)
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted("Current compute workers");
				ImGui::TableSetColumnIndex(1);
				ImGui::Text("%llu", static_cast<unsigned long long>(jobSystem->GetThreadCount()));
			}

			ImGui::EndTable();
		}
		ImGui::TextWrapped("Worker pool changes are applied live when saved.");

		ImGui::SeparatorText("Event queue");
		int initialCapacity = static_cast<int>(m_DraftConfig.eventQueue.initialCapacity);
		int growthStep = static_cast<int>(m_DraftConfig.eventQueue.growthStep);
		if (ImGui::BeginTable("SystemEventQueue", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Initial capacity");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::InputInt("##EventQueueInitialCapacity", &initialCapacity))
			{
				m_DraftConfig.eventQueue.initialCapacity = static_cast<std::size_t>(std::max(initialCapacity, 32));
				m_DraftDirty = true;
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Growth step");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::InputInt("##EventQueueGrowthStep", &growthStep))
			{
				m_DraftConfig.eventQueue.growthStep = static_cast<std::size_t>(std::max(growthStep, 32));
				m_DraftDirty = true;
			}

			ImGui::EndTable();
		}
		ImGui::TextWrapped("Applying event queue settings reconfigures the queue and clears currently queued platform events.");
	}

	void SettingsPanel::renderDisplayTab()
	{
		using namespace EditorUiEvents;

		auto uiState = m_UiState.lock();

		m_DraftConfig.ui.fontScaleMax = std::max(m_DraftConfig.ui.fontScaleMax, m_DraftConfig.ui.fontScaleMin);
		m_DraftConfig.ui.fontScaleStepMax = std::max(m_DraftConfig.ui.fontScaleStepMax, m_DraftConfig.ui.fontScaleStepMin);
		m_DraftConfig.ui.fontScaleStepSliderMax = std::clamp(
			m_DraftConfig.ui.fontScaleStepSliderMax,
			m_DraftConfig.ui.fontScaleStepMin,
			m_DraftConfig.ui.fontScaleStepMax);

		ImGui::SeparatorText("Display settings");
		if (ImGui::BeginTable("DisplaySettings", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font family");
			ImGui::TableSetColumnIndex(1);

			if (uiState == nullptr)
			{
				ImGui::TextDisabled("Editor UI state unavailable");
			}
			else if (uiState->fontOptions.empty())
			{
				ImGui::TextDisabled("No fonts discovered");
			}
			else
			{
				const std::string currentFontLabel = resolveFontLabel(uiState, m_DraftConfig.ui.fontPath);
				if (ImGui::BeginCombo("##FontFamily", currentFontLabel.c_str()))
				{
					for (const EditorFontOption &option : uiState->fontOptions)
					{
						const bool selected = option.path == m_DraftConfig.ui.fontPath;
						if (ImGui::Selectable(option.label.c_str(), selected))
						{
							m_DraftConfig.ui.fontPath = option.path;
							copyToBuffer(m_FontPathBuffer, option.path);
							m_DraftDirty = true;
						}

						if (ImGui::IsItemHovered() && !option.path.empty())
							ImGui::SetTooltip("%s", option.path.c_str());

						if (selected)
							ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font list");
			ImGui::TableSetColumnIndex(1);
			if (uiState == nullptr)
				ImGui::BeginDisabled();
			if (ImGui::Button("Refresh") && uiState != nullptr)
				(void)queueEvent(m_EventBus, FontListRefreshRequested{});
			if (uiState == nullptr)
				ImGui::EndDisabled();

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font path");
			ImGui::TableSetColumnIndex(1);
			ImGui::PushItemWidth(-1.0f);
			if (ImGui::InputText("##FontPath", m_FontPathBuffer.data(), m_FontPathBuffer.size()))
				m_DraftDirty = true;
			ImGui::PopItemWidth();

			if (uiState != nullptr && !uiState->fontStatusMessage.empty())
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted("Status");
				ImGui::TableSetColumnIndex(1);
				ImGui::TextWrapped("%s", uiState->fontStatusMessage.c_str());
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font scale");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::SliderFloat("##FontScale", &m_DraftConfig.ui.fontScale, m_DraftConfig.ui.fontScaleMin, m_DraftConfig.ui.fontScaleMax, "%.2f"))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font step (Ctrl +/-)");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::SliderFloat("##FontScaleStep",
			                       &m_DraftConfig.ui.fontScaleStep,
			                       m_DraftConfig.ui.fontScaleStepMin,
			                       m_DraftConfig.ui.fontScaleStepSliderMax,
			                       "%.2f"))
			{
				m_DraftDirty = true;
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Shortcut preview");
			ImGui::TableSetColumnIndex(1);
			ImGui::Text("Ctrl + / Ctrl - adjusts by %.2f", m_DraftConfig.ui.fontScaleStep);

			ImGui::EndTable();
		}

		ImGui::SeparatorText("Font range tuning");
		if (ImGui::BeginTable("DisplayRanges", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font scale min");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::DragFloat("##FontScaleMin", &m_DraftConfig.ui.fontScaleMin, 0.01f, 0.1f, 16.0f, "%.2f"))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font scale max");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::DragFloat("##FontScaleMax", &m_DraftConfig.ui.fontScaleMax, 0.05f, 0.1f, 24.0f, "%.2f"))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font step min");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::DragFloat("##FontStepMin", &m_DraftConfig.ui.fontScaleStepMin, 0.005f, 0.001f, 2.0f, "%.3f"))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font step max");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::DragFloat("##FontStepMax", &m_DraftConfig.ui.fontScaleStepMax, 0.01f, 0.001f, 4.0f, "%.3f"))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Font step slider max");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::DragFloat("##FontStepSliderMax", &m_DraftConfig.ui.fontScaleStepSliderMax, 0.01f, 0.001f, 4.0f, "%.3f"))
				m_DraftDirty = true;

			ImGui::EndTable();
		}

		ImGui::SeparatorText("Appearance");
		ImGui::TextWrapped("Appearance values are also stored in YAML. Theme file import/export is part of this panel.");
		renderAppearanceColors();
		renderAppearanceMetrics();
		renderAppearanceStateRules();
		renderAppearanceFiles();
	}

	void SettingsPanel::renderProfilesTab()
	{
		auto uiState = m_UiState.lock();
		(void)m_ProfileManager.Render(uiState.get(), m_DraftConfig);
	}

	void SettingsPanel::renderAppearanceFiles()
		{
			using namespace EditorUiEvents;

			if (!ImGui::CollapsingHeader("Theme and layout files", ImGuiTreeNodeFlags_DefaultOpen))
				return;

			auto uiState = m_UiState.lock();
			if (uiState == nullptr)
			{
				ImGui::TextDisabled("Editor UI state unavailable.");
				return;
			}

			copyToBuffer(m_ThemeSavePathBuffer, uiState->themeSavePath);
			copyToBuffer(m_ThemeLoadPathBuffer, uiState->themeLoadPath);
			copyToBuffer(m_LayoutPathBuffer, uiState->layoutPath);

			ImGui::InputText("Theme save path", m_ThemeSavePathBuffer.data(), m_ThemeSavePathBuffer.size());
			if (ImGui::Button("Save theme YAML"))
			{
				uiState->themeSavePath = m_ThemeSavePathBuffer.data();
				(void)queueEvent(m_EventBus, ThemeSaveRequested{Path::FromResolved(std::filesystem::u8path(uiState->themeSavePath)), uiState->appearance});
			}

			ImGui::InputText("Theme load path", m_ThemeLoadPathBuffer.data(), m_ThemeLoadPathBuffer.size());
			if (ImGui::Button("Load theme YAML"))
			{
				uiState->themeLoadPath = m_ThemeLoadPathBuffer.data();
				(void)queueEvent(m_EventBus, ThemeLoadRequested{Path::FromResolved(std::filesystem::u8path(uiState->themeLoadPath))});
			}

			ImGui::Separator();
			ImGui::InputText("Layout .ini path", m_LayoutPathBuffer.data(), m_LayoutPathBuffer.size());
			if (ImGui::Button("Save ImGui layout"))
			{
				uiState->layoutPath = m_LayoutPathBuffer.data();
				(void)queueEvent(m_EventBus, LayoutSaveRequested{Path::FromResolved(std::filesystem::u8path(uiState->layoutPath))});
			}
			ImGui::SameLine();
			if (ImGui::Button("Load ImGui layout"))
			{
				uiState->layoutPath = m_LayoutPathBuffer.data();
				(void)queueEvent(m_EventBus, LayoutLoadRequested{Path::FromResolved(std::filesystem::u8path(uiState->layoutPath))});
			}
			ImGui::SameLine();
			if (ImGui::Button("Reset runtime layout"))
			{
				uiState->layoutPath = m_LayoutPathBuffer.data();
				(void)queueEvent(m_EventBus, LayoutResetRequested{Path::FromResolved(std::filesystem::u8path(uiState->layoutPath))});
			}

			if (!uiState->layoutStatusMessage.empty())
				ImGui::TextWrapped("%s", uiState->layoutStatusMessage.c_str());
			}

	void SettingsPanel::renderLayoutTab()
	{
		using namespace EditorUiEvents;

		auto uiState = m_UiState.lock();
		if (uiState == nullptr)
		{
			ImGui::TextDisabled("Editor UI state unavailable.");
			return;
		}

		ImGui::TextUnformatted("ImGui layout");
		ImGui::TextWrapped("Layout is saved as ImGui .ini data. Requests go through the event bus.");
		ImGui::TextWrapped("Active layout: %s", uiState->layoutPath.empty() ? "<not configured>" : uiState->layoutPath.c_str());
		if (ImGui::Button("Save current layout"))
			(void)queueEvent(m_EventBus, LayoutSaveRequested{Path::FromResolved(std::filesystem::u8path(uiState->layoutPath))});
		ImGui::SameLine();
		if (ImGui::Button("Load active layout"))
			(void)queueEvent(m_EventBus, LayoutLoadRequested{Path::FromResolved(std::filesystem::u8path(uiState->layoutPath))});
		ImGui::SameLine();
		if (ImGui::Button("Reset runtime layout"))
			(void)queueEvent(m_EventBus, LayoutResetRequested{Path::FromResolved(std::filesystem::u8path(uiState->layoutPath))});

		if (!uiState->layoutStatusMessage.empty())
			ImGui::TextWrapped("%s", uiState->layoutStatusMessage.c_str());

		if (!m_LayoutListRequested && uiState->availableLayouts.empty())
		{
			(void)queueEvent(m_EventBus, LayoutListRequested{m_DraftConfig.paths.layoutsDirectory});
			m_LayoutListRequested = true;
		}

		ImGui::SeparatorText("Available layouts");
		if (ImGui::Button("Refresh layouts"))
		{
			(void)queueEvent(m_EventBus, LayoutListRequested{m_DraftConfig.paths.layoutsDirectory});
			m_LayoutListRequested = true;
		}
		if (uiState->availableLayouts.empty())
		{
			ImGui::TextDisabled("No .ini layouts in %s", m_DraftConfig.paths.layoutsDirectory.Utf8().c_str());
			return;
		}

		for (const Path &layoutPath : uiState->availableLayouts)
		{
			if (ImGui::Selectable(layoutPath.filename().Utf8().c_str(), uiState->layoutPath == layoutPath.Utf8()))
				uiState->layoutPath = layoutPath.Utf8();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", layoutPath.Utf8().c_str());
		}
	}

	void SettingsPanel::renderInputTab()
	{
		auto resolver = m_KeymapResolver.lock();
		auto registry = m_CommandRegistry.lock();
		if (!resolver)
		{
			ImGui::TextDisabled("KeymapResolver not available.");
			return;
		}

		const auto &conflicts = resolver->GetConflicts();
		if (!conflicts.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.65f, 0.2f, 1.0f));
			ImGui::Text("Key binding conflicts: %zu", conflicts.size());
			ImGui::PopStyleColor();
			for (const KeyBindingConflict &conflict : conflicts)
			{
				ImGui::BulletText(
					"%s conflicts with %s on %s",
					conflict.newBinding.id.c_str(),
					conflict.existingBinding.id.c_str(),
					ToString(conflict.newBinding.chord).c_str());
			}
			ImGui::Separator();
		}

		const std::vector<KeyBinding> allBindings = resolver->GetAllBindings();
		constexpr ImGuiTableFlags tableFlags =
			ImGuiTableFlags_Borders |
			ImGuiTableFlags_RowBg |
			ImGuiTableFlags_ScrollY |
			ImGuiTableFlags_SizingStretchProp;

		if (!ImGui::BeginTable("##input_bindings_table", 4, tableFlags, ImVec2(0.0f, ImGui::GetContentRegionAvail().y)))
			return;

		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Chord", ImGuiTableColumnFlags_WidthFixed, 110.0f);
		ImGui::TableSetupColumn("Command", ImGuiTableColumnFlags_WidthStretch, 0.3f);
		ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch, 0.5f);
		ImGui::TableSetupColumn("Context", ImGuiTableColumnFlags_WidthStretch, 0.2f);
		ImGui::TableHeadersRow();

		for (const KeyBinding &binding : allBindings)
		{
			ImGui::TableNextRow();

			ImGui::TableNextColumn();
			ImGui::TextUnformatted(ToString(binding.chord).c_str());

			std::string commandName = binding.commandId.value;
			std::string commandDescription;
			if (registry)
			{
				auto meta = registry->GetMeta(binding.commandId);
				if (meta)
				{
					commandName = meta->name;
					commandDescription = meta->description;
				}
			}

			ImGui::TableNextColumn();
			ImGui::TextUnformatted(commandName.c_str());

			ImGui::TableNextColumn();
			if (!commandDescription.empty())
				ImGui::TextUnformatted(commandDescription.c_str());
			else
				ImGui::TextDisabled("-");

			ImGui::TableNextColumn();
			const std::string &context = binding.when.GetExpression();
			ImGui::TextDisabled("%s", context.empty() ? "global" : context.c_str());
		}

		ImGui::EndTable();
	}

	void SettingsPanel::renderKeyBindingsTab()
	{
		auto resolver = m_KeymapResolver.lock();
		auto registry = m_CommandRegistry.lock();

		if (!resolver)
		{
			ImGui::Spacing();
			ImGui::TextDisabled("KeymapResolver not available.");
			return;
		}

		ImGui::SeparatorText("Command key bindings");
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint(
			"##keybind_search",
			"Search by command name, description or chord (e.g. Ctrl+Z)",
			m_KeyBindingSearchBuffer.data(),
			m_KeyBindingSearchBuffer.size());

		// Only the user's changes are saved; defaults stay owned by the apps, so a later app update still reaches the user.
		const auto saveUserBindings = [&] {
			if(m_EventBus)if(auto config=Application::Get().GetConfigManager().lock())
				m_EventBus->Queue(AppEvents::Keymap::BindingsSaveRequested{resolver->UserBindings(),ConfigManager::GetKeybindingsPath(config->GetConfigDirectory())});
		};
		if(ImGui::Button("Reset all shortcuts")){resolver->ResetAll();saveUserBindings();}
		ImGui::SameLine();ImGui::TextDisabled("Click a shortcut to change it; + adds another shortcut for the same command.");

		const std::string_view searchText{m_KeyBindingSearchBuffer.data()};
		const std::vector<KeyBinding> allBindings = resolver->ListBindings();

		constexpr ImGuiTableFlags tableFlags =
			ImGuiTableFlags_Borders |
			ImGuiTableFlags_RowBg |
			ImGuiTableFlags_ScrollY |
			ImGuiTableFlags_SizingStretchProp;

		const float tableHeight = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing();
		if (!ImGui::BeginTable("##keybindings_table", 5, tableFlags, ImVec2(0.0f, tableHeight)))
			return;

		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthFixed, 210.0f);
		ImGui::TableSetupColumn("Command", ImGuiTableColumnFlags_WidthStretch, 0.3f);
		ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch, 0.5f);
		ImGui::TableSetupColumn("Context", ImGuiTableColumnFlags_WidthStretch, 0.2f);
		ImGui::TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed, 150.0f);
		ImGui::TableHeadersRow();

		for (const KeyBinding &binding : allBindings)
		{
			const std::string chordStr = binding.enabled ? ToString(binding.chord) : ToString(binding.chord) + " (unbound)";

			std::string commandName = binding.commandId.value;
			std::string commandDesc;
			if (registry)
			{
				auto meta = registry->GetMeta(binding.commandId);
				if (meta)
				{
					commandName = meta->name;
					commandDesc = meta->description;
				}
			}

			if (!searchText.empty())
			{
				const auto contains = [](std::string_view haystack, std::string_view needle) {
					auto it = std::search(
						haystack.begin(), haystack.end(),
						needle.begin(), needle.end(),
						[](unsigned char a, unsigned char b) {
							return std::tolower(a) == std::tolower(b);
						});
					return it != haystack.end();
				};

				const bool matches =
					contains(chordStr, searchText) ||
					contains(commandName, searchText) ||
					contains(commandDesc, searchText) ||
					contains(binding.commandId.value, searchText) ||
					contains(binding.when.GetExpression(), searchText);

				if (!matches)
					continue;
			}

			ImGui::TableNextRow();

			ImGui::TableNextColumn();
			ImGui::PushID(binding.id.c_str());
			if(!binding.enabled)ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			if(ImGui::Selectable(chordStr.c_str())) {m_EditingBinding=binding;copyToBuffer(m_KeyBindingEditBuffer,ToString(binding.chord));m_RecordingBinding=false;m_StatusMessage.clear();}
			if(!binding.enabled)ImGui::PopStyleColor();
			ImGui::PopID();

			ImGui::TableNextColumn();
			ImGui::TextUnformatted(commandName.c_str());
			if (commandName != binding.commandId.value)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("(%s)", binding.commandId.value.c_str());
			}

			ImGui::TableNextColumn();
			if (!commandDesc.empty())
				ImGui::TextUnformatted(commandDesc.c_str());
			else
				ImGui::TextDisabled("-");

			ImGui::TableNextColumn();
			const std::string &ctx = binding.when.GetExpression();
			ImGui::TextDisabled("%s", ctx.empty() ? "global" : ctx.c_str());

			ImGui::TableNextColumn();
			ImGui::PushID(binding.id.c_str());
			if(ImGui::SmallButton("+")) {   // another shortcut for the same command: a user binding of its own
				std::size_t n=1;std::string id;
				do id="user."+binding.commandId.value+"."+std::to_string(n++);while(std::any_of(allBindings.begin(),allBindings.end(),[&](const KeyBinding& b){return b.id==id;}));
				KeyBinding extra=binding;extra.id=id;extra.enabled=true;m_EditingBinding=extra;copyToBuffer(m_KeyBindingEditBuffer,"");m_RecordingBinding=true;m_RecordedPrefix.reset();m_StatusMessage.clear();
			}
			if(ImGui::IsItemHovered())ImGui::SetTooltip("Add another shortcut for this command");
			ImGui::SameLine();
			if(ImGui::SmallButton(binding.enabled?"Unbind":"Bind")) {
				auto changed=binding;changed.enabled=!binding.enabled;
				if(auto result=resolver->ReplaceBinding(std::move(changed)))saveUserBindings();else m_StatusMessage=result.Error().userMessage;
			}
			if(resolver->IsUserBinding(binding.id)) {
				ImGui::SameLine();
				if(ImGui::SmallButton(resolver->HasDefault(binding.id)?"Reset":"Remove")){resolver->ResetBinding(binding.id);saveUserBindings();}
			}
			ImGui::PopID();
		}

		ImGui::EndTable();
		if(!m_StatusMessage.empty() && !m_EditingBinding)ImGui::TextWrapped("%s",m_StatusMessage.c_str());

		if(m_EditingBinding) {
			ImGui::OpenPopup("Edit shortcut");
			if(ImGui::BeginPopupModal("Edit shortcut",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
				ImGui::TextUnformatted(m_EditingBinding->commandId.value.c_str());
				ImGui::TextUnformatted("Shortcut");ImGui::SameLine();ImGui::InputText("##chord",m_KeyBindingEditBuffer.data(),m_KeyBindingEditBuffer.size());
				if(ImGui::Button("Record")){m_RecordingBinding=true;m_RecordedPrefix.reset();}
				if(m_RecordingBinding) {
					ImGui::TextUnformatted("Press one or two chords, then Apply. Esc cancels recording.");
					if(ImGui::IsKeyPressed(ImGuiKey_Escape)){m_RecordingBinding=false;m_RecordedPrefix.reset();}
					else if(!Input::IsKeyDown(KeyCode::RightAlt))for(int key=ImGuiKey_NamedKey_BEGIN;key<ImGuiKey_NamedKey_END;++key)if(ImGui::IsKeyPressed(ImGuiKey(key),false)) {
						const auto code=ParseKeyCode(ImGui::GetKeyName(ImGuiKey(key)));if(!code)continue;
						KeyChord chord{*code,Input::GetCurrentKeyModifiers()};
						if(m_RecordedPrefix){m_RecordedPrefix->secondKey=chord.key;m_RecordedPrefix->secondModifiers=chord.modifiers;chord=*m_RecordedPrefix;m_RecordingBinding=false;}
						else m_RecordedPrefix=chord;
						copyToBuffer(m_KeyBindingEditBuffer,ToString(chord));break;
					}
				}
				if(ImGui::Button("Apply")) {
					if(const auto chord=ParseKeyChord(m_KeyBindingEditBuffer.data())) {
						auto binding=*m_EditingBinding;binding.chord=*chord;binding.enabled=true;
						auto result=resolver->ReplaceBinding(std::move(binding));
						if(result) {
							saveUserBindings();m_StatusMessage.clear();
							m_EditingBinding.reset();m_RecordingBinding=false;ImGui::CloseCurrentPopup();
						}else m_StatusMessage=result.Error().userMessage;
					}else m_StatusMessage="Invalid shortcut. Use e.g. Ctrl+E, Ctrl+N.";
				}
				ImGui::SameLine();if(ImGui::Button("Cancel")){m_EditingBinding.reset();m_RecordingBinding=false;ImGui::CloseCurrentPopup();}
				if(!m_StatusMessage.empty())ImGui::TextWrapped("%s",m_StatusMessage.c_str());
				ImGui::EndPopup();
			}
		}

		const auto &conflicts = resolver->GetConflicts();
		if (!conflicts.empty())
		{
			ImGui::Spacing();
			ImGui::Text("! %zu binding conflict(s) detected", conflicts.size());
			if (ImGui::IsItemHovered())
			{
				ImGui::BeginTooltip();
				for (const KeyBindingConflict &conflict : conflicts)
				{
					ImGui::Text("'%s' conflicts with '%s' on %s",
						conflict.newBinding.id.c_str(),
						conflict.existingBinding.id.c_str(),
						ToString(conflict.newBinding.chord).c_str());
				}
				ImGui::EndTooltip();
			}
		}
	}

	void SettingsPanel::renderViewportTab()
	{
		ImGui::TextUnformatted("Window settings");
		ImGui::TextWrapped("These values are stored in YAML. Apply & Save updates the current GLFW window placement, size and maximize state, and also persists them for the next launch.");

		if (ImGui::BeginTable("ViewportSettings", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Window maximized");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::Checkbox("##WindowMaximized", &m_DraftConfig.window.maximized))
				m_DraftDirty = true;

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Window X");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::InputInt("##WindowX", &m_DraftConfig.window.x))
				m_DraftDirty = true;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("-1 keeps the operating system default placement.");

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Window Y");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::InputInt("##WindowY", &m_DraftConfig.window.y))
				m_DraftDirty = true;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("-1 keeps the operating system default placement.");

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Window width");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::InputInt("##WindowWidth", &m_DraftConfig.window.width))
			{
				m_DraftConfig.window.width = std::max(320, m_DraftConfig.window.width);
				m_DraftDirty = true;
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Window height");
			ImGui::TableSetColumnIndex(1);
			if (ImGui::InputInt("##WindowHeight", &m_DraftConfig.window.height))
			{
				m_DraftConfig.window.height = std::max(240, m_DraftConfig.window.height);
				m_DraftDirty = true;
			}

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Window title");
			ImGui::TableSetColumnIndex(1);
			ImGui::PushItemWidth(-1.0f);
			if (ImGui::InputText("##WindowTitle", m_WindowTitleBuffer.data(), m_WindowTitleBuffer.size()))
				m_DraftDirty = true;
			ImGui::PopItemWidth();

			ImGui::EndTable();
		}
	}


	void SettingsPanel::renderFilePathsTab()
	{
		const ApplicationPaths &paths = m_DraftConfig.paths;
		const auto renderPathRow = [](const char *label, const std::string &value) {
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(label);
			ImGui::TableSetColumnIndex(1);
			ImGui::TextWrapped("%s", value.c_str());
		};

		ImGui::TextUnformatted("Portable file layout");
		if (ImGui::BeginTable("PortablePaths", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
		{
			renderPathRow("Install root", paths.installRoot.Utf8());
			renderPathRow("App config", paths.appConfigDirectory.Utf8());
			renderPathRow("User config", paths.userConfigDirectory.Utf8());
			renderPathRow("Profiles", paths.profilesDirectory.Utf8());
			renderPathRow("Themes", paths.themesDirectory.Utf8());
			renderPathRow("Layouts", paths.layoutsDirectory.Utf8());
			renderPathRow("Exports", paths.exportsDirectory.Utf8());
			renderPathRow("Assets", paths.assetsDirectory.Utf8());
			renderPathRow("Fonts", paths.fontsDirectory.Utf8());
			renderPathRow("default.yaml", (paths.appConfigDirectory / Path("default.yaml")).Utf8());
			renderPathRow("ui_settings.yaml", (paths.userConfigDirectory / Path("ui_settings.yaml")).Utf8());
			ImGui::EndTable();
		}
	}

	void SettingsPanel::renderAppearanceColors()
	{
		if (!ImGui::CollapsingHeader("Colors", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		AppearanceConfig &appearance = m_DraftConfig.appearance;
		const auto markDirty = [this]() {
			m_DraftDirty = true;
			previewAppearanceIfEnabled();
		};

		if (ImGui::ColorEdit4("Background", appearance.backgroundColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Surface", appearance.surfaceColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Raised surface", appearance.raisedSurfaceColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Border", appearance.borderColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Collapsible", appearance.collapsibleColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Text", appearance.textColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Muted text", appearance.mutedTextColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Accent controls", appearance.accentColor.data()))
			markDirty();
		if (ImGui::ColorEdit4("Clear color", appearance.clearColor.data()))
			markDirty();
	}

	void SettingsPanel::renderAppearanceMetrics()
	{
		if (!ImGui::CollapsingHeader("Rounding and spacing", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		AppearanceConfig &appearance = m_DraftConfig.appearance;
		const auto markDirty = [this]() {
			m_DraftDirty = true;
			previewAppearanceIfEnabled();
		};

		if (ImGui::SliderFloat("Window rounding", &appearance.windowRounding, 0.0f, 24.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Frame rounding", &appearance.frameRounding, 0.0f, 18.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Grab rounding", &appearance.grabRounding, 0.0f, 18.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Popup rounding", &appearance.popupRounding, 0.0f, 24.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Scrollbar rounding", &appearance.scrollbarRounding, 0.0f, 24.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Tab rounding", &appearance.tabRounding, 0.0f, 18.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Window padding X", &appearance.windowPaddingX, 0.0f, 32.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Window padding Y", &appearance.windowPaddingY, 0.0f, 32.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Frame padding X", &appearance.framePaddingX, 0.0f, 24.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Frame padding Y", &appearance.framePaddingY, 0.0f, 24.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Item spacing X", &appearance.itemSpacingX, 0.0f, 24.0f, "%.1f"))
			markDirty();
		if (ImGui::SliderFloat("Item spacing Y", &appearance.itemSpacingY, 0.0f, 24.0f, "%.1f"))
			markDirty();
	}

	void SettingsPanel::renderAppearanceStateRules()
	{
		if (!ImGui::CollapsingHeader("State rules", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		AppearanceStateRules &rules = m_DraftConfig.appearance.stateRules;
		const auto markDirty = [this]() {
			m_DraftDirty = true;
			previewAppearanceIfEnabled();
		};

		const float beforeNeutralHoverLighten = rules.neutralHoverLighten;
		sliderRule("Neutral hover lighten", rules.neutralHoverLighten, 0.0f, 0.35f);
		if (rules.neutralHoverLighten != beforeNeutralHoverLighten)
			markDirty();

		const float beforeNeutralActiveLighten = rules.neutralActiveLighten;
		sliderRule("Neutral active lighten", rules.neutralActiveLighten, 0.0f, 0.35f);
		if (rules.neutralActiveLighten != beforeNeutralActiveLighten)
			markDirty();

		const float beforeAccentHoverLighten = rules.accentHoverLighten;
		sliderRule("Accent hover lighten", rules.accentHoverLighten, 0.0f, 0.45f);
		if (rules.accentHoverLighten != beforeAccentHoverLighten)
			markDirty();

		const float beforeAccentHoverSaturation = rules.accentHoverSaturation;
		sliderRule("Accent hover saturation", rules.accentHoverSaturation, -0.25f, 0.60f);
		if (rules.accentHoverSaturation != beforeAccentHoverSaturation)
			markDirty();

		const float beforeAccentActiveDarken = rules.accentActiveDarken;
		sliderRule("Accent active darken", rules.accentActiveDarken, 0.0f, 0.45f);
		if (rules.accentActiveDarken != beforeAccentActiveDarken)
			markDirty();

		const float beforeAccentActiveSaturation = rules.accentActiveSaturation;
		sliderRule("Accent active saturation", rules.accentActiveSaturation, -0.25f, 0.60f);
		if (rules.accentActiveSaturation != beforeAccentActiveSaturation)
			markDirty();

		const float beforeSelectedAlpha = rules.selectedAlpha;
		sliderRule("Selected alpha", rules.selectedAlpha, 0.0f, 1.0f);
		if (rules.selectedAlpha != beforeSelectedAlpha)
			markDirty();

		const float beforeSelectedHoverAlpha = rules.selectedHoverAlpha;
		sliderRule("Selected hover alpha", rules.selectedHoverAlpha, 0.0f, 1.0f);
		if (rules.selectedHoverAlpha != beforeSelectedHoverAlpha)
			markDirty();

		const float beforeSelectedActiveAlpha = rules.selectedActiveAlpha;
		sliderRule("Selected active alpha", rules.selectedActiveAlpha, 0.0f, 1.0f);
		if (rules.selectedActiveAlpha != beforeSelectedActiveAlpha)
			markDirty();

		const float beforeDisabledAlpha = rules.disabledAlpha;
		sliderRule("Disabled alpha", rules.disabledAlpha, 0.05f, 1.0f);
		if (rules.disabledAlpha != beforeDisabledAlpha)
			markDirty();

		const float beforeDisabledBackgroundMix = rules.disabledBackgroundMix;
		sliderRule("Disabled background mix", rules.disabledBackgroundMix, 0.0f, 1.0f);
		if (rules.disabledBackgroundMix != beforeDisabledBackgroundMix)
			markDirty();
	}

	void SettingsPanel::SetFontScale(float fontScale)
	{
		ensureDraftInitialized();
		m_DraftConfig.ui.fontScale = std::clamp(fontScale, m_DraftConfig.ui.fontScaleMin, m_DraftConfig.ui.fontScaleMax);
		m_DraftDirty = true;
	}

	void SettingsPanel::SetFontScaleStep(float step)
	{
		ensureDraftInitialized();
		m_DraftConfig.ui.fontScaleStep = std::clamp(step, m_DraftConfig.ui.fontScaleStepMin, m_DraftConfig.ui.fontScaleStepMax);
		m_DraftDirty = true;
	}
} // namespace SST
