#pragma once

#include "Core/Utils/Memory.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"

namespace SST::Prototypes::JFM
{
	class JFMOverviewPanel final : public EditorWindow
	{
	public:
		explicit JFMOverviewPanel(Ref<JFMWorkspaceStore> store, std::string title = "JFM Overview", bool visibleByDefault = true);

		[[nodiscard]] WindowDuplicate Duplicate() const override;
		void RenderContent() override;

	protected:
		std::any CaptureViewState() const override { return m_SeriesVariable; }
		bool RestoreViewState(const std::any &state) override;
		std::string EncodeViewState(const std::any &state) const override;
		std::any DecodeViewState(const std::string &state) const override { return state; }

	private:
		void RenderLightSeries(const JFMProject &project);
		Ref<JFMWorkspaceStore> m_Store;
		std::string m_SeriesVariable;   // metadata key of the light intensity (persisted with the layout)
		// ponytail: scope not persisted; the first eligible series and direction are chosen again after reopen.
		std::string m_LightSeriesId, m_LightDirection;   // light series scope: one JFM series, one sweep direction
	};
} // namespace SST::Prototypes::JFM
