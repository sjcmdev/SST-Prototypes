#pragma once
#include "IO/Workflow.hpp"
#include "Presentation/Panels/EditorWindow.hpp"
#include <sst/ui/Plot/ImPlotRenderer.hpp>

namespace SST::Prototypes::SunsVocLab {
	class SunsVocPanel final : public EditorWindow {
	public:
		enum class View { Project, Analysis, Curves, Import, Batch };
		SunsVocPanel(Workflow *, View);
		void RenderContent() override;
		bool IsDirty() const override
		{
			return state->dirty;
		}

	private:
		friend struct SunsVocTestAccess;
		Workflow *state;
		View view;
		std::vector<bool> enabled;
		size_t previewIndex = 0, previewCount = 0;
		std::map<std::string, sst::ui::plot::PlotEditorState> editors;
		sst::ui::plot::RangeSelectorState rangeState;
		std::uint64_t gesture = 1;
		bool wholeSample = false;
		std::string eqeError, importError;
		void ProjectTree();
		void Analysis();
		void Curves();
		void Import();
		void Batch();
		void Plot(const std::string &, std::vector<sst::ui::plot::SeriesEntryView>, const char *, const char *,
		          bool logX = false, const Measurement *range = nullptr);
	};
} // namespace SST::Prototypes::SunsVocLab
