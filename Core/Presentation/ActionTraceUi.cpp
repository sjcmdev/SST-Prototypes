#include "Core/dspch.hpp"

#include "Core/Presentation/ActionTraceUi.hpp"

#include <cstdio>

#include <imgui.h>
#include <imgui_internal.h>
#include <sst/ui/Widgets/LabelledControls.hpp>

#include "Core/Diagnostics/ActionTrace.hpp"

namespace SST
{
	namespace
	{
		std::string windowName(const ImGuiWindow *window)
		{
			if (window == nullptr)
				return {};
			const std::string name = window->RootWindow->Name;
			return name.substr(0, name.find("##"));
		}

		std::string position(float x, float y)
		{
			char text[48];
			std::snprintf(text, sizeof(text), "x=%.0f y=%.0f", x, y);
			return text;
		}
	} // namespace

	ActionTraceUi::ActionTraceUi() : m_Items(std::make_unique<sst::ui::widgets::ItemTrace>()) {}

	ActionTraceUi::~ActionTraceUi()
	{
		uninstall();
	}

	void ActionTraceUi::uninstall()
	{
		// write is cleared by the Shutdown hook when the ImGui context goes first; then its hooks are gone already.
		if (m_Context != nullptr && m_Items->write)
		{
			ImGui::RemoveContextHook(m_Context, m_SinkHook);
			ImGui::RemoveContextHook(m_Context, m_FrameHook);
		}
		if (auto trace = m_Trace.lock(); trace && m_Provider)
			trace->RemoveContextProvider(m_Provider);
		m_Items->write = nullptr;
		m_Context = nullptr;
		m_Provider = 0;
	}

	void ActionTraceUi::Install(WeakRef<ActionTrace> trace)
	{
		if (m_Context != nullptr && m_Items->write)
			return;
		auto target = trace.lock();
		ImGuiContext *context = ImGui::GetCurrentContext();
		if (target == nullptr || context == nullptr)
			return;
		uninstall();
		m_Trace = trace;
		m_Context = context;
		m_Items->write = [weak = trace](const char *kind, const std::string &window, const std::string &subject, const std::string &detail) {
			if (auto log = weak.lock())
				log->Write(kind, subject, detail, window);
		};

		ImGuiContextHook sink{};
		sink.Type = ImGuiContextHookType_Shutdown;
		sink.Owner = sst::ui::widgets::ItemTraceHookOwner;
		sink.UserData = m_Items.get();
		sink.Callback = [](ImGuiContext *, ImGuiContextHook *hook) { static_cast<sst::ui::widgets::ItemTrace *>(hook->UserData)->write = nullptr; };
		m_SinkHook = ImGui::AddContextHook(context, &sink);

		ImGuiContextHook frame{};
		frame.Type = ImGuiContextHookType_EndFramePre;
		frame.UserData = this;
		frame.Callback = [](ImGuiContext *, ImGuiContextHook *hook) { static_cast<ActionTraceUi *>(hook->UserData)->onEndFrame(); };
		m_FrameHook = ImGui::AddContextHook(context, &frame);

		m_Provider = target->AddContextProvider([this] { return m_Focus.empty() ? std::string() : "focus=\"" + m_Focus + "\""; });
	}

	void ActionTraceUi::onEndFrame()
	{
		auto trace = m_Trace.lock();
		if (trace == nullptr || !trace->IsEnabled() || m_Context == nullptr)
			return;
		const ImGuiContext &g = *m_Context;
		const ImGuiIO &io = g.IO;

		if (std::string focus = windowName(g.NavWindow); focus != m_Focus)
		{
			m_Focus = std::move(focus);
			trace->Write("focus", m_Focus);
		}

		const ImGuiWindow *hovered = g.HoveredWindow;
		const std::string window = windowName(hovered);
		const float x = hovered ? io.MousePos.x - hovered->RootWindow->Pos.x : io.MousePos.x;
		const float y = hovered ? io.MousePos.y - hovered->RootWindow->Pos.y : io.MousePos.y;
		if (io.MouseClicked[0])
		{
			m_PressWindow = window;
			m_PressX = x;
			m_PressY = y;
		}
		if (!m_Dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			m_Dragging = true;
			trace->Write("drag-start", m_PressWindow, position(m_PressX, m_PressY));
		}
		if (io.MouseDoubleClicked[0])
			trace->Write("double-click", window, position(x, y));
		else if (io.MouseReleased[0])
			trace->Write(m_Dragging ? "drag-end" : "click", window, position(x, y));
		if (io.MouseReleased[0])
			m_Dragging = false;
		if (io.MouseReleased[1] && !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Right))
			trace->Write("right-click", window, position(x, y));
	}
} // namespace SST
