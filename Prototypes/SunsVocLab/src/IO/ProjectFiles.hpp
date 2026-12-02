#pragma once
#include "Core/Utils/Path.hpp"
#include "Domain/Analysis.hpp"
#include <array>
#include <map>
#include <sst/ui/Plot/Model.hpp>

namespace SST::Prototypes::SunsVocLab {
	struct PlotSettings {
		sst::ui::plot::PlotSpec spec;
		sst::ui::plot::PlotViewState view;
		std::map<std::string, sst::ui::plot::SeriesStyle> styles;
		std::map<std::string, std::string> names;
	};
	struct StoredResult {
		std::shared_ptr<const Result> result;
		std::string status;
		bool stale = false;
	};
	struct ProjectFile {
		Project project;
		std::string layout;
		std::map<std::string, PlotSettings> plots;
		std::map<std::string, StoredResult> results;
	};
	void saveProject(const Path &, const ProjectFile &);
	ProjectFile loadProject(const Path &);
	struct SummaryRow {
		std::string id, sample, name, status;
		std::shared_ptr<const Result> result;
		std::shared_ptr<const Data> data;
	};
	void exportSummary(const Path &, const std::vector<SummaryRow> &, char delimiter = '\t');
	void exportCurve(const Path &, const Data &, const Result &);
} // namespace SST::Prototypes::SunsVocLab
