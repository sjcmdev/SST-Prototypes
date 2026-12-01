#include "Core/dspch.hpp"

#include <algorithm>
#include <array>
#include <functional>

#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>
#if defined(GLFW_APIENTRY_DEFINED)
#undef APIENTRY
#undef GLFW_APIENTRY_DEFINED
#endif
#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4127 4267 4458 4459)
#endif
#include "ImGuiNotify.hpp"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include "Presentation/ImGuiLayer.hpp"

#include "IconsFontAwesome6.h"
#include "fa-solid-900.h"

#include "Core/Commands/SystemCommandEvents.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/Notifications/NotificationEvents.hpp"
#include "Core/Platform/PlatformFontDiscovery.hpp"
#include "Core/Logging/Logger.hpp"
#include "Core/Utils/Path.hpp"
#include "Events/EditorUiEvents.hpp"
#include "Presentation/EditorUiState.hpp"

namespace SST
{

	namespace
	{
		template <typename EventType>
		SubscriptionHandle subscribeImGuiLayer(
			EventBus &bus,
			ImGuiLayer &layer,
			void (ImGuiLayer::*method)(const EventType &))
		{
			return bus.Subscribe<EventType>(std::bind_front(method, &layer));
		}
	}

	namespace ImGuiLayerDetail
	{
		constexpr float FontPixelSize = 16.0f;
		constexpr const char *FallbackLayoutFileName = "imgui.ini";

		float clamp01(float value)
		{
			return std::clamp(value, 0.0f, 1.0f);
		}

		ImVec4 toImVec4(const std::array<float, 4> &color)
		{
			return ImVec4(color[0], color[1], color[2], color[3]);
		}

		ImVec4 withAlpha(ImVec4 color, float alpha)
		{
			color.w = clamp01(alpha);
			return color;
		}

		ImVec4 mix(const ImVec4 &left, const ImVec4 &right, float amount)
		{
			const float t = clamp01(amount);
			return ImVec4(
				left.x + (right.x - left.x) * t,
				left.y + (right.y - left.y) * t,
				left.z + (right.z - left.z) * t,
				left.w + (right.w - left.w) * t);
		}

		ImVec4 saturate(const ImVec4 &color, float amount)
		{
			const float multiplier = 1.0f + std::max(amount, -0.95f);
			const float grey = (color.x + color.y + color.z) / 3.0f;
			return ImVec4(
				clamp01(grey + (color.x - grey) * multiplier),
				clamp01(grey + (color.y - grey) * multiplier),
				clamp01(grey + (color.z - grey) * multiplier),
				color.w);
		}

		ImGuiToastType toToastType(NotificationSeverity severity)
		{
			switch (severity)
			{
			case NotificationSeverity::Info:
				return ImGuiToastType::Info;
			case NotificationSeverity::Warn:
				return ImGuiToastType::Warning;
			case NotificationSeverity::Error:
			case NotificationSeverity::Critical:
				return ImGuiToastType::Error;
			}

			return ImGuiToastType::Info;
		}

		void applyAppearanceToImGui(const AppearanceConfig &appearance)
		{
			if (ImGui::GetCurrentContext() == nullptr)
				return;

			ImGuiStyle &style = ImGui::GetStyle();
			const bool viewportsEnabled = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0;
			style.WindowRounding = viewportsEnabled ? 0.0f : appearance.windowRounding;
			style.ChildRounding = appearance.windowRounding;
			style.PopupRounding = appearance.popupRounding;
			style.FrameRounding = appearance.frameRounding;
			style.GrabRounding = appearance.grabRounding;
			style.ScrollbarRounding = appearance.scrollbarRounding;
			style.TabRounding = appearance.tabRounding;
			style.WindowBorderSize = 1.0f;
            style.FrameBorderSize = 1.0f;
            style.ChildBorderSize = 1.0f;
            style.DockingSeparatorSize = 3.0f;
            style.GrabMinSize = std::max(14.0f, style.GrabMinSize);
			style.WindowPadding = ImVec2(appearance.windowPaddingX, appearance.windowPaddingY);
			style.FramePadding = ImVec2(appearance.framePaddingX, std::max(6.0f, appearance.framePaddingY));
			style.ItemSpacing = ImVec2(appearance.itemSpacingX, appearance.itemSpacingY);
			style.DisabledAlpha = appearance.stateRules.disabledAlpha;

			const ImVec4 background = toImVec4(appearance.backgroundColor);
			const ImVec4 surface = toImVec4(appearance.surfaceColor);
			const ImVec4 raised = toImVec4(appearance.raisedSurfaceColor);
			const ImVec4 border = toImVec4(appearance.borderColor);
			const ImVec4 collapsible = toImVec4(appearance.collapsibleColor);
			const ImVec4 text = toImVec4(appearance.textColor);
			const ImVec4 mutedText = toImVec4(appearance.mutedTextColor);
			const ImVec4 accent = toImVec4(appearance.accentColor);
			const ImVec4 white(1.0f, 1.0f, 1.0f, 1.0f);
			const ImVec4 black(0.0f, 0.0f, 0.0f, 1.0f);
			const ImVec4 neutralHover = mix(surface, white, appearance.stateRules.neutralHoverLighten);
			const ImVec4 neutralActive = mix(surface, white, appearance.stateRules.neutralActiveLighten);
			const ImVec4 collapsibleHover = saturate(mix(collapsible, white, appearance.stateRules.accentHoverLighten),
			                                         appearance.stateRules.accentHoverSaturation);
			const ImVec4 collapsibleActive = saturate(mix(collapsible, black, appearance.stateRules.accentActiveDarken),
			                                          appearance.stateRules.accentActiveSaturation);
			const ImVec4 accentHover = saturate(mix(accent, white, appearance.stateRules.accentHoverLighten),
			                                    appearance.stateRules.accentHoverSaturation);
			const ImVec4 accentActive = saturate(mix(accent, black, appearance.stateRules.accentActiveDarken),
			                                     appearance.stateRules.accentActiveSaturation);

			ImVec4 *colors = style.Colors;
			colors[ImGuiCol_Text] = text;
			colors[ImGuiCol_TextDisabled] = mutedText;
			colors[ImGuiCol_WindowBg] = background;
			colors[ImGuiCol_ChildBg] = background;
			colors[ImGuiCol_PopupBg] = surface;
			colors[ImGuiCol_Border] = withAlpha(mix(border, white, .18f), 1.f);
			colors[ImGuiCol_BorderShadow] = withAlpha(black, 0.0f);
			colors[ImGuiCol_FrameBg] = raised;
			colors[ImGuiCol_FrameBgHovered] = neutralHover;
			colors[ImGuiCol_FrameBgActive] = neutralActive;
			colors[ImGuiCol_TitleBg] = mix(surface, white, .08f);
			colors[ImGuiCol_TitleBgActive] = mix(raised, white, .12f);
			colors[ImGuiCol_TitleBgCollapsed] = background;
			colors[ImGuiCol_MenuBarBg] = surface;
			colors[ImGuiCol_ScrollbarBg] = background;
			colors[ImGuiCol_ScrollbarGrab] = raised;
			colors[ImGuiCol_ScrollbarGrabHovered] = neutralHover;
			colors[ImGuiCol_ScrollbarGrabActive] = neutralActive;
			colors[ImGuiCol_CheckMark] = accent;
			colors[ImGuiCol_SliderGrab] = accent;
			colors[ImGuiCol_SliderGrabActive] = accentActive;
			colors[ImGuiCol_Button] = raised;
			colors[ImGuiCol_ButtonHovered] = accentHover;
			colors[ImGuiCol_ButtonActive] = accentActive;
			colors[ImGuiCol_Header] = withAlpha(collapsible, appearance.stateRules.selectedAlpha);
			colors[ImGuiCol_HeaderHovered] = withAlpha(collapsibleHover, appearance.stateRules.selectedHoverAlpha);
			colors[ImGuiCol_HeaderActive] = withAlpha(collapsibleActive, appearance.stateRules.selectedActiveAlpha);
			colors[ImGuiCol_Separator] = withAlpha(mix(border, white, .18f), 1.f);
			colors[ImGuiCol_SeparatorHovered] = accentHover;
			colors[ImGuiCol_SeparatorActive] = accentActive;
			colors[ImGuiCol_ResizeGrip] = withAlpha(accent, 0.22f);
			colors[ImGuiCol_ResizeGripHovered] = withAlpha(accentHover, 0.45f);
			colors[ImGuiCol_ResizeGripActive] = withAlpha(accentActive, 0.70f);
			colors[ImGuiCol_Tab] = mix(surface, white, .08f);
			colors[ImGuiCol_TabHovered] = withAlpha(accentHover, 0.48f);
			colors[ImGuiCol_TabActive] = mix(raised, white, .12f);
			colors[ImGuiCol_TabSelectedOverline] = withAlpha(accent, 0.90f);
			colors[ImGuiCol_TabUnfocused] = surface;
			colors[ImGuiCol_TabUnfocusedActive] = raised;
			colors[ImGuiCol_TabDimmed] = mix(surface, white, .04f);
			colors[ImGuiCol_TabDimmedSelected] = mix(raised, white, .08f);
			colors[ImGuiCol_TabDimmedSelectedOverline] = withAlpha(accent, 0.55f);
			colors[ImGuiCol_DockingPreview] = withAlpha(accent, 0.45f);
			colors[ImGuiCol_DockingEmptyBg] = background;
			colors[ImGuiCol_PlotLines] = accent;
			colors[ImGuiCol_PlotLinesHovered] = accentHover;
			colors[ImGuiCol_PlotHistogram] = accent;
			colors[ImGuiCol_PlotHistogramHovered] = accentHover;
			colors[ImGuiCol_TableHeaderBg] = raised;
			colors[ImGuiCol_TableBorderStrong] = border;
			colors[ImGuiCol_TableBorderLight] = mix(border, background, 0.35f);
			colors[ImGuiCol_TableRowBg] = withAlpha(background, 0.0f);
			colors[ImGuiCol_TableRowBgAlt] = withAlpha(raised, 0.18f);
			colors[ImGuiCol_TextSelectedBg] = withAlpha(accent, 0.30f);
			colors[ImGuiCol_DragDropTarget] = accentHover;
			colors[ImGuiCol_NavHighlight] = accent;
			colors[ImGuiCol_NavCursor] = accent;
			colors[ImGuiCol_NavWindowingHighlight] = withAlpha(white, 0.65f);
			colors[ImGuiCol_NavWindowingDimBg] = withAlpha(black, 0.20f);
			colors[ImGuiCol_ModalWindowDimBg] = withAlpha(black, 0.45f);
			if (viewportsEnabled)
				colors[ImGuiCol_WindowBg].w = 1.0f;
		}
	} // namespace ImGuiLayerDetail

	ImGuiLayer::ImGuiLayer(ImGuiLayerRuntime runtime)
		: Layer("ImGuiLayer"),
		  m_NativeWindow(runtime.nativeWindow),
		  m_UiConfig(std::move(runtime.ui)),
		  m_AppearanceConfig(std::move(runtime.appearance)),
		  m_LayoutPath(std::move(runtime.layoutPath)),
		  m_ResetLayoutOnAttach(runtime.resetLayout)
	{
		bindEventBus(std::move(runtime.eventBus));
	}

	void ImGuiLayer::ApplyUiConfig(const UIConfig &uiConfig)
	{
		m_UiConfig = uiConfig;
		applyUiConfigToContext();
	}

	void ImGuiLayer::bindEventBus(Ref<EventBus> eventBus)
	{
		ClearSubscriptions();
		m_EventBus = std::move(eventBus);

		if (m_EventBus == nullptr)
		{
			DS_LOG_WARN("ImGuiLayer event bus binding skipped: EventBus unavailable");
			return;
		}

		using namespace EditorUiEvents;
		AddSubscription(subscribeImGuiLayer<RuntimeConfigApplied>(*m_EventBus, *this, &ImGuiLayer::onRuntimeConfigApplied));
		AddSubscription(subscribeImGuiLayer<ConfigPreviewRequested>(*m_EventBus, *this, &ImGuiLayer::onUiConfigPreviewRequested));
		AddSubscription(subscribeImGuiLayer<FontListRefreshRequested>(*m_EventBus, *this, &ImGuiLayer::onFontListRefreshRequested));
		AddSubscription(subscribeImGuiLayer<FontReloadRequested>(*m_EventBus, *this, &ImGuiLayer::onFontReloadRequested));
		AddSubscription(subscribeImGuiLayer<FontScaleChanged>(*m_EventBus, *this, &ImGuiLayer::onFontScaleChanged));
		AddSubscription(subscribeImGuiLayer<AppearancePreviewRequested>(*m_EventBus, *this, &ImGuiLayer::onAppearancePreviewRequested));
		AddSubscription(subscribeImGuiLayer<AppearanceApplyRequested>(*m_EventBus, *this, &ImGuiLayer::onAppearanceApplyRequested));
		AddSubscription(subscribeImGuiLayer<ThemeSaved>(*m_EventBus, *this, &ImGuiLayer::onThemeSaved));
		AddSubscription(subscribeImGuiLayer<ThemeSaveFailed>(*m_EventBus, *this, &ImGuiLayer::onThemeSaveFailed));
		AddSubscription(subscribeImGuiLayer<ThemeLoaded>(*m_EventBus, *this, &ImGuiLayer::onThemeLoaded));
		AddSubscription(subscribeImGuiLayer<ThemeLoadFailed>(*m_EventBus, *this, &ImGuiLayer::onThemeLoadFailed));
		AddSubscription(subscribeImGuiLayer<LayoutSaveRequested>(*m_EventBus, *this, &ImGuiLayer::onLayoutSaveRequested));
		AddSubscription(subscribeImGuiLayer<LayoutSaved>(*m_EventBus, *this, &ImGuiLayer::onLayoutSaved));
		AddSubscription(subscribeImGuiLayer<LayoutSaveFailed>(*m_EventBus, *this, &ImGuiLayer::onLayoutSaveFailed));
		AddSubscription(subscribeImGuiLayer<LayoutLoaded>(*m_EventBus, *this, &ImGuiLayer::onLayoutLoaded));
		AddSubscription(subscribeImGuiLayer<LayoutLoadFailed>(*m_EventBus, *this, &ImGuiLayer::onLayoutLoadFailed));
		AddSubscription(subscribeImGuiLayer<LayoutResetRequested>(*m_EventBus, *this, &ImGuiLayer::onLayoutResetRequested));
		AddSubscription(subscribeImGuiLayer<NotificationEvent>(*m_EventBus, *this, &ImGuiLayer::onNotificationEvent));
		DS_LOG_INFO("ImGuiLayer UI event handlers bound");
	}

	void ImGuiLayer::BindUiState(WeakRef<EditorUiState> uiState)
	{
		m_UiState = std::move(uiState);
		DS_LOG_INFO("ImGuiLayer UI state bound: available={}", !m_UiState.expired());
		syncFontsFromSources();
		applySelectedFont();
		auto state = m_UiState.lock();

		if (!state)
			return;

		ImGuiLayerDetail::applyAppearanceToImGui(state->appearance);
		if (m_EventBus != nullptr && !state->layoutPath.empty())
		{
			const Path resolvedPath = Path::FromResolved(std::filesystem::u8path(state->layoutPath));
			m_EventBus->Queue(EditorUiEvents::LayoutLoadRequested{resolvedPath});
			state->layoutStatusMessage = "Layout load queued: " + state->layoutPath;
			DS_LOG_INFO("ImGui layout load queued on UI state bind: {}", state->layoutPath);
		}
		
	}

	bool ImGuiLayer::IsInitialized() const
	{
		return m_Initialized;
	}

	void ImGuiLayer::BeginFrame()
	{
		if (!m_Initialized)
			return;

		ImGui_ImplOpenGL3_NewFrame();
		ImGui_ImplGlfw_NewFrame();
		ImGui::NewFrame();
		ImGui::DockSpaceOverViewport(ImGui::GetMainViewport()->ID,
		                             ImGui::GetMainViewport(),
		                             ImGuiDockNodeFlags_PassthruCentralNode);
	}

	void ImGuiLayer::EndFrame()
	{
		if (!m_Initialized)
			return;
	}

	void ImGuiLayer::Render()
	{
		if (!m_Initialized)
			return;

		if (ImGui::GetIO().WantSaveIniSettings)
        {
            saveLayout();
            ImGui::GetIO().WantSaveIniSettings = false;
        }
        ImGui::Render();
		ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
		if ((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0)
		{
			GLFWwindow *backupContext = glfwGetCurrentContext();
			ImGui::UpdatePlatformWindows();
			ImGui::RenderPlatformWindowsDefault();
			glfwMakeContextCurrent(backupContext);
		}
	}

	void ImGuiLayer::SetBlockingError(const StructuredError &error)
	{
		m_PendingBlockingError = error;
	}

	void ImGuiLayer::OnAttach()
	{
		if (m_Initialized)
			return;

		if (m_NativeWindow == nullptr)
		{
			DS_LOG_ERROR("ImGuiLayer attach failed: window handle is unavailable");
			return;
		}

		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImPlot::CreateContext();
		ImPlot3D::CreateContext();
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
		io.ConfigWindowsResizeFromEdges = true;
		io.IniFilename = nullptr;

		const Path layoutPath = resolveLayoutPath();
		m_LayoutPath = layoutPath;
		resetLayoutIfRequested(layoutPath);
		applyUiConfigToContext();
		ImGui::StyleColorsDark();
		ImGuiLayerDetail::applyAppearanceToImGui(m_AppearanceConfig);

		const bool glfwBackendInitialized = ImGui_ImplGlfw_InitForOpenGL(m_NativeWindow, true);
		const bool openGlBackendInitialized = ImGui_ImplOpenGL3_Init("#version 330");
		if (!glfwBackendInitialized || !openGlBackendInitialized)
		{
			DS_LOG_ERROR("ImGuiLayer attach failed: backend initialization failed");
			ImGui_ImplOpenGL3_Shutdown();
			ImGui_ImplGlfw_Shutdown();
			ImPlot3D::DestroyContext();
			ImPlot::DestroyContext();
			ImGui::DestroyContext();
			return;
		}

		m_Initialized = true;
		DS_LOG_INFO("ImGuiLayer attached: context and backends initialized");
	}

	void ImGuiLayer::OnDetach()
	{
		saveLayout();
		ClearSubscriptions();
		shutdownImGui();
		m_UiState.reset();
		m_EventBus.reset();
		m_NativeWindow = nullptr;
		DS_LOG_INFO("ImGuiLayer detached");
	}

	void ImGuiLayer::OnUpdate(float)
	{
	}

	void ImGuiLayer::OnImGuiRender()
	{
		if (m_PendingBlockingError.has_value())
			ImGui::OpenPopup("Fatal Error##blocking");

        if(m_PendingBlockingError) {
            const auto *viewport=ImGui::GetMainViewport();
            ImGui::SetNextWindowViewport(viewport->ID);
            ImGui::SetNextWindowPos(viewport->GetCenter(),ImGuiCond_Appearing,ImVec2(.5f,.5f));
            ImGui::SetNextWindowSizeConstraints(ImVec2(500,0),ImVec2(750,1000));
        }
		if (ImGui::BeginPopupModal("Fatal Error##blocking", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextUnformatted(m_PendingBlockingError->userMessage.c_str());
            if(!m_PendingBlockingError->technicalDetails.empty()) ImGui::TextWrapped("%s",m_PendingBlockingError->technicalDetails.c_str());
			if (!m_PendingBlockingError->suggestion.empty())
			{
				ImGui::Separator();
				ImGui::TextWrapped("%s", m_PendingBlockingError->suggestion.c_str());
			}
			ImGui::Spacing();
            const bool recoverable=m_PendingBlockingError->severity!=Severity::Fatal;
            if(recoverable && ImGui::Button("Continue to save project")) {
                m_PendingBlockingError.reset();ImGui::CloseCurrentPopup();ImGui::EndPopup();return;
            }
            if(recoverable)ImGui::SameLine();
			if (ImGui::Button("Quit Application"))
			{
				m_PendingBlockingError.reset();
				if (m_EventBus != nullptr)
					m_EventBus->Queue(CoreEvents::ShutdownRequested{});
			}
			ImGui::EndPopup();
		}

		while (!m_PendingToasts.empty())
		{
			const Notification &notification = m_PendingToasts.front();
			ImGui::InsertNotification({
				ImGuiLayerDetail::toToastType(notification.severity),
				static_cast<int>(notification.timeoutMs),
				"%s",
				notification.message.c_str()});
			m_PendingToasts.pop_front();
		}

		ImGui::RenderNotifications();
	}

	Path ImGuiLayer::resolveLayoutPath() const
	{
		if (!m_LayoutPath.Empty())
			return m_LayoutPath;

		return Path::FromResolved(FileSystem::CurrentPath() / "install" / "users" / "default" / "layouts" / ImGuiLayerDetail::FallbackLayoutFileName);
	}

	void ImGuiLayer::resetLayoutIfRequested(const Path &layoutPath)
	{
		if (!m_ResetLayoutOnAttach)
			return;

		if (m_EventBus == nullptr)
		{
			DS_LOG_WARN("Layout reset requested but EventBus is unavailable");
			return;
		}

		EditorUiEvents::PersistRequested event{EditorUiEvents::PersistKind::Layout, layoutPath, {}};
		m_EventBus->Publish(event);
	}

	void ImGuiLayer::applyUiConfigToContext() const
	{
		if (ImGui::GetCurrentContext() == nullptr)
			return;

		const float fontScale = std::clamp(m_UiConfig.fontScale, m_UiConfig.fontScaleMin, m_UiConfig.fontScaleMax);
		ImGui::GetIO().FontGlobalScale = fontScale;
		DS_LOG_INFO("UI settings loaded: font_scale={}, font_scale_step={}, font_path={}",
		            fontScale,
		            std::clamp(m_UiConfig.fontScaleStep, m_UiConfig.fontScaleStepMin, m_UiConfig.fontScaleStepMax),
		            m_UiConfig.fontPath.empty() ? "<default>" : m_UiConfig.fontPath);
	}

	void ImGuiLayer::saveLayout()
	{
		if (ImGui::GetCurrentContext() == nullptr)
			return;

		Path layoutPath = resolveLayoutPath();
		if (auto uiState = m_UiState.lock())
		{
			if (!uiState->layoutPath.empty())
				layoutPath = Path::FromResolved(std::filesystem::u8path(uiState->layoutPath));
		}

		saveLayoutToPath(layoutPath, "Layout save on detach failed");
	}

	Path ImGuiLayer::resolveRequestedLayoutPath(const Path &requestedPath) const
	{
		if (!requestedPath.Empty())
			return requestedPath;

		return resolveLayoutPath();
	}

	void ImGuiLayer::saveLayoutToPath(const Path &layoutPath, const char *failurePrefix)
	{
		if (ImGui::GetCurrentContext() == nullptr || layoutPath.Empty())
			return;

		if (m_EventBus == nullptr)
		{
			DS_LOG_WARN("{}: EventBus unavailable", failurePrefix);
			return;
		}

		std::size_t size = 0;
		const char *data = ImGui::SaveIniSettingsToMemory(&size);
		std::string contents = (data != nullptr && size > 0) ? std::string(data, size) : std::string{};
		EditorUiEvents::PersistRequested event{EditorUiEvents::PersistKind::Layout, layoutPath, std::move(contents)};
		m_EventBus->Publish(event);

		DS_LOG_INFO("ImGui layout persistence requested: {} bytes={}", layoutPath.Utf8(), size);
	}

	void ImGuiLayer::shutdownImGui()
	{
		if (!m_Initialized)
			return;

		ImGui_ImplOpenGL3_Shutdown();
		ImGui_ImplGlfw_Shutdown();
		ImPlot3D::DestroyContext();
		ImPlot::DestroyContext();
		ImGui::DestroyContext();
		m_Initialized = false;
	}

	void ImGuiLayer::syncFontsFromSources()
	{
		auto uiState = m_UiState.lock();
		if (uiState == nullptr)
			return;

		const Path assetsFontsDirectory = Path::FromResolved(uiState->paths.assetsDirectory.Native() / "fonts");
		auto assetFonts = Platform::GetFontsFromDirectory(assetsFontsDirectory, "Assets");
		auto systemFonts = Platform::GetSystemFonts();
		uiState->fontOptions.clear();
		{
			EditorFontOption option;
			auto defaultFont = Platform::DefaultFontOption(assetsFontsDirectory);
			option.label = std::move(defaultFont.label);
			option.source = std::move(defaultFont.source);
			option.path = std::move(defaultFont.path);
			uiState->fontOptions.push_back(std::move(option));
		}
		for (const Platform::FontOption &fontOption : assetFonts)
		{
			EditorFontOption option;
			option.label = fontOption.label;
			option.source = fontOption.source;
			option.path = fontOption.path;
			uiState->fontOptions.push_back(std::move(option));
		}
		for (const Platform::FontOption &fontOption : systemFonts)
		{
			EditorFontOption option;
			option.label = fontOption.label;
			option.source = fontOption.source;
			option.path = fontOption.path;
			uiState->fontOptions.push_back(std::move(option));
		}

		std::size_t selectedIndex = 0;
		const std::string selectedPath = uiState->selectedFontPath;
		if (!selectedPath.empty())
		{
			for (std::size_t index = 1; index < uiState->fontOptions.size(); ++index)
			{
				if (Platform::FontPathsEqual(uiState->fontOptions[index].path, selectedPath))
				{
					selectedIndex = index;
					break;
				}
			}
		}

		if (!selectedPath.empty() && selectedIndex == 0)
		{
			uiState->selectedFontPath.clear();
			uiState->fontStatusMessage = "Saved font was not found; using " + uiState->fontOptions[0].label;
			DS_LOG_WARN("Saved UI font was not found: {}", selectedPath);
		}
		else
		{
			uiState->fontStatusMessage = "Font list refreshed: local="
				+ std::to_string(assetFonts.size())
				+ ", system="
				+ std::to_string(systemFonts.size())
				+ ".";
		}

		uiState->selectedFontIndex = selectedIndex;
		DS_LOG_INFO("Font scan complete: local={}, system={}, total={}",
		            assetFonts.size(),
		            systemFonts.size(),
		            uiState->fontOptions.size());
	}

	void ImGuiLayer::applySelectedFont()
	{
		auto uiState = m_UiState.lock();
		if (uiState == nullptr)
			return;

		if (uiState->fontOptions.empty())
			syncFontsFromSources();
		if (uiState->fontOptions.empty())
			return;

		if (!uiState->selectedFontPath.empty())
		{
			uiState->selectedFontIndex = 0;
			for (std::size_t index = 1; index < uiState->fontOptions.size(); ++index)
			{
				if (Platform::FontPathsEqual(uiState->fontOptions[index].path, uiState->selectedFontPath))
				{
					uiState->selectedFontIndex = index;
					break;
				}
			}
		}

		if (uiState->selectedFontIndex >= uiState->fontOptions.size())
			uiState->selectedFontIndex = 0;

		EditorFontOption &selectedFont = uiState->fontOptions[uiState->selectedFontIndex];
		const bool loaded = rebuildImGuiFont(selectedFont);
		if (loaded)
		{
			uiState->selectedFontPath = selectedFont.path;
			uiState->fontStatusMessage = "Active font: " + selectedFont.label;
			return;
		}

		uiState->selectedFontIndex = 0;
		uiState->selectedFontPath.clear();
		uiState->fontStatusMessage = "Font load failed; using ImGui default.";
		DS_LOG_WARN("Falling back to ImGui default font after failed UI font load");
		(void)rebuildImGuiFont(uiState->fontOptions[0]);
	}

	bool ImGuiLayer::rebuildImGuiFont(const EditorFontOption &fontOption)
	{
		if (ImGui::GetCurrentContext() == nullptr)
		{
			DS_LOG_WARN("UI font rebuild requested without an active ImGui context");
			return false;
		}

		ImGuiIO &io = ImGui::GetIO();
		io.Fonts->Clear();

		ImFont *font = nullptr;
		bool loadedRequestedFont = fontOption.path.empty();
		if (fontOption.path.empty())
		{
			font = io.Fonts->AddFontDefault();
		}
		else if (!FileSystem::Exists(std::filesystem::u8path(fontOption.path)))
		{
			DS_LOG_WARN("UI font path does not exist: {}", fontOption.path);
		}
		else
		{
			DS_LOG_INFO("Loading UI font: {} [{}]", fontOption.label, fontOption.path);
            static constexpr ImWchar textRanges[] = {0x20, 0xFF, 0x2192, 0x2192, 0};
			font = io.Fonts->AddFontFromFileTTF(fontOption.path.c_str(), ImGuiLayerDetail::FontPixelSize, nullptr, textRanges);
			loadedRequestedFont = font != nullptr;
		}

		if (font == nullptr)
		{
			DS_LOG_ERROR("ImGui failed to load UI font: {} [{}]", fontOption.label, fontOption.path);
			font = io.Fonts->AddFontDefault();
			if (font == nullptr)
				return false;
		}

		ImFontConfig iconsConfig;
		iconsConfig.MergeMode = true;
		iconsConfig.PixelSnapH = true;
		const float iconFontSize = ImGuiLayerDetail::FontPixelSize * 2.0f / 3.0f;
		static constexpr ImWchar iconsRanges[] = {ICON_MIN_FA, ICON_MAX_16_FA, 0};
		if (io.Fonts->AddFontFromMemoryCompressedTTF(
				fa_solid_900_compressed_data,
				static_cast<int>(fa_solid_900_compressed_size),
				iconFontSize,
				&iconsConfig,
				iconsRanges) == nullptr)
		{
			DS_LOG_WARN("Font Awesome 6 icon font could not be merged into ImGui font atlas");
		}

		io.FontDefault = font;

		ImGui_ImplOpenGL3_DestroyDeviceObjects();
		if (!ImGui_ImplOpenGL3_CreateDeviceObjects())
		{
			DS_LOG_ERROR("OpenGL ImGui device objects could not be recreated after font change");
			return false;
		}

		DS_LOG_INFO("Active UI font: {}{}", fontOption.label, fontOption.path.empty() ? "" : " [" + fontOption.path + "]");
		return loadedRequestedFont;
	}

	void ImGuiLayer::onUiConfigPreviewRequested(const EditorUiEvents::ConfigPreviewRequested &event)
	{
		m_UiConfig = event.ui;
		applyUiConfigToContext();
		DS_LOG_INFO("UI config preview applied: font_scale={}", event.ui.fontScale);
	}

	void ImGuiLayer::onFontListRefreshRequested(const EditorUiEvents::FontListRefreshRequested &)
	{
		DS_LOG_INFO("UI font list refresh requested");
		syncFontsFromSources();
		applySelectedFont();
	}

	void ImGuiLayer::onFontReloadRequested(const EditorUiEvents::FontReloadRequested &)
	{
		DS_LOG_INFO("UI font reload requested");
		applySelectedFont();
	}

	void ImGuiLayer::onFontScaleChanged(const EditorUiEvents::FontScaleChanged &event)
	{
		m_UiConfig.fontScale = event.fontScale;
		if (auto uiState = m_UiState.lock())
			uiState->fontScale = event.fontScale;

		applyUiConfigToContext();
		DS_LOG_INFO("UI font scale changed: {}", event.fontScale);
	}

	void ImGuiLayer::onAppearancePreviewRequested(const EditorUiEvents::AppearancePreviewRequested &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->appearance = event.appearance;

		m_AppearanceConfig = event.appearance;
		ImGuiLayerDetail::applyAppearanceToImGui(event.appearance);
		DS_LOG_INFO("Appearance preview applied");
	}

	void ImGuiLayer::onAppearanceApplyRequested(const EditorUiEvents::AppearanceApplyRequested &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->appearance = event.appearance;

		m_AppearanceConfig = event.appearance;
		ImGuiLayerDetail::applyAppearanceToImGui(event.appearance);

		if (auto uiState = m_UiState.lock())
			uiState->appearanceStatusMessage = "Appearance applied.";
		DS_LOG_INFO("Appearance applied");
	}

	void ImGuiLayer::onThemeSaved(const EditorUiEvents::ThemeSaved &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->appearanceStatusMessage = "Theme saved: " + event.path.Utf8();
		DS_LOG_INFO("Appearance theme save confirmed: {}", event.path.Utf8());
	}

	void ImGuiLayer::onThemeSaveFailed(const EditorUiEvents::ThemeSaveFailed &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->appearanceStatusMessage = "Theme save failed: " + event.error;
		DS_LOG_WARN("Appearance theme save failed [{}]: {}", event.path.Utf8(), event.error);
	}

	void ImGuiLayer::onThemeLoaded(const EditorUiEvents::ThemeLoaded &event)
	{
		auto uiState = m_UiState.lock();

		m_AppearanceConfig = event.appearance;
		ImGuiLayerDetail::applyAppearanceToImGui(event.appearance);
		if (uiState != nullptr)
		{
			uiState->appearance = event.appearance;
			uiState->appearanceStatusMessage = "Theme loaded: " + event.path.Utf8();
		}
		DS_LOG_INFO("Appearance theme loaded: {}", event.path.Utf8());
	}

	void ImGuiLayer::onThemeLoadFailed(const EditorUiEvents::ThemeLoadFailed &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->appearanceStatusMessage = "Theme load failed: " + event.error;
		DS_LOG_WARN("Appearance theme load failed [{}]: {}", event.path.Utf8(), event.error);
	}

	void ImGuiLayer::onLayoutSaveRequested(const EditorUiEvents::LayoutSaveRequested &event)
	{
		auto uiState = m_UiState.lock();
		if (m_EventBus == nullptr)
		{
			if (uiState != nullptr)
				uiState->layoutStatusMessage = "Layout save failed: EventBus unavailable.";
			return;
		}

		const Path path = resolveRequestedLayoutPath(event.path);
		std::size_t size = 0;
		const char *data = ImGui::SaveIniSettingsToMemory(&size);
		std::string contents = (data != nullptr && size > 0) ? std::string(data, size) : std::string{};
		m_EventBus->Queue(EditorUiEvents::PersistRequested{EditorUiEvents::PersistKind::Layout, path, std::move(contents)});
		if (uiState != nullptr)
			uiState->layoutStatusMessage = "Layout save queued: " + path.Utf8();
		DS_LOG_INFO("Layout persistence queued from request: {} bytes={}", path.Utf8(), size);
	}

	void ImGuiLayer::onLayoutSaved(const EditorUiEvents::LayoutSaved &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->layoutStatusMessage = "Layout saved: " + event.path.Utf8();
		DS_LOG_INFO("Layout save confirmed: {} bytes={}", event.path.Utf8(), event.bytes);
	}

	void ImGuiLayer::onLayoutSaveFailed(const EditorUiEvents::LayoutSaveFailed &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->layoutStatusMessage = "Layout save failed: " + event.error;
		DS_LOG_WARN("Layout save failed [{}]: {}", event.path.Utf8(), event.error);
	}

	void ImGuiLayer::onLayoutLoaded(const EditorUiEvents::LayoutLoaded &event)
	{
		auto uiState = m_UiState.lock();
		const Path path = resolveRequestedLayoutPath(event.path);
		if (!event.contents.empty())
		{
			ImGui::LoadIniSettingsFromMemory(event.contents.data(), event.contents.size());
			if (uiState != nullptr)
				uiState->layoutStatusMessage = "Layout loaded: " + path.Utf8();
			DS_LOG_INFO("Layout loaded from payload: {} bytes={}", path.Utf8(), event.contents.size());
		}
	}

	void ImGuiLayer::onLayoutLoadFailed(const EditorUiEvents::LayoutLoadFailed &event)
	{
		if (auto uiState = m_UiState.lock())
			uiState->layoutStatusMessage = "Layout load failed: " + event.error;
		DS_LOG_WARN("Layout load failed [{}]: {}", event.path.Utf8(), event.error);
	}

	void ImGuiLayer::onLayoutResetRequested(const EditorUiEvents::LayoutResetRequested &event)
	{
		ImGui::ClearIniSettings();
		const Path path = resolveRequestedLayoutPath(event.path);
		if (m_EventBus != nullptr)
			m_EventBus->Queue(EditorUiEvents::PersistRequested{EditorUiEvents::PersistKind::Layout, path, {}});

		if (auto uiState = m_UiState.lock())
			uiState->layoutStatusMessage = "Runtime layout reset.";
		DS_LOG_INFO("Layout reset requested: {}", path.Utf8());
	}

	void ImGuiLayer::onRuntimeConfigApplied(const EditorUiEvents::RuntimeConfigApplied &event)
	{
		const bool fontPathChanged = m_UiConfig.fontPath != event.ui.fontPath;
		m_UiConfig = event.ui;
		m_AppearanceConfig = event.appearance;
		m_LayoutPath = event.layoutPath;
		applyUiConfigToContext();

		if (fontPathChanged)
		{
			syncFontsFromSources();
			applySelectedFont();
		}

		ImGuiLayerDetail::applyAppearanceToImGui(m_AppearanceConfig);
		DS_LOG_INFO(
			"ImGuiLayer consumed runtime UI config: persisted={} font_path_changed={} font_scale={} layout={}",
			event.persisted,
			fontPathChanged,
			m_UiConfig.fontScale,
			m_LayoutPath.Empty() ? "<default>" : m_LayoutPath.Utf8());
	}

	void ImGuiLayer::onNotificationEvent(const NotificationEvent &event)
	{
		m_PendingToasts.push_back(event.notification);
	}
} // namespace SST
