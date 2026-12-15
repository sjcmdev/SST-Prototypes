#pragma once

#include <cstddef>
#include <string>

#include <sst/ui/Widgets/LabelledControls.hpp>

#include "Core/Utils/Memory.hpp"

struct ImGuiContext;

namespace SST
{
	class ActionTrace;

	// cmdtrace1: ImGui side of the user action trace (all apps). Installs two context hooks: the item-trace sink used by
	// sst::ui::widgets::Trace* (labelled controls, PlotLab panels) and an end-of-frame hook that records focus changes,
	// clicks and drags. Adds the focused window as line context.
	class ActionTraceUi
	{
	public:
		ActionTraceUi() = default;
		ActionTraceUi(const ActionTraceUi &) = delete;
		ActionTraceUi &operator=(const ActionTraceUi &) = delete;
		~ActionTraceUi();

		// Every frame from EditorLayer; installs once per ImGui context, no-op without a trace.
		void Install(WeakRef<ActionTrace> trace);

	private:
		void uninstall();
		void onEndFrame();

		WeakRef<ActionTrace> m_Trace;
		sst::ui::widgets::ItemTrace m_Items;
		ImGuiContext *m_Context = nullptr;
		unsigned m_SinkHook = 0, m_FrameHook = 0;
		std::size_t m_Provider = 0;
		std::string m_Focus;
		bool m_Dragging = false;
		std::string m_PressWindow;
		float m_PressX = 0, m_PressY = 0;
	};
} // namespace SST
