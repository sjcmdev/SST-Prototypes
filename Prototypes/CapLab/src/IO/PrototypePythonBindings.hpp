#pragma once
#include "Storage/CapLabDocument.hpp"
#include "Storage/ImportData.hpp"
#include "Storage/DataExportResult.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include <sst/plotlab/GraphSnapshot.hpp>
namespace SST::Prototypes::CapLab {
struct GraphExport { std::shared_ptr<const pl::GraphSnapshot> snapshot; Path path; };
struct GraphExportResult { bool batch = false; std::vector<GraphExport> graphs; };
void ExportGraphs(const GraphExportResult &, double dpi, JobContext &);
Json GraphExportJson(const GraphExportResult &);
void RegisterPrototypePythonModule();
DataExportResult ExportData(const Project &, const Path &, JobContext &);
AnalysisResult ReadAnalysis(const AnalysisMeasurementData &measurement, const AnalysisSettings &options, const AnalysisMeasurementData &xd,
    const std::vector<AnalysisMeasurementData> &measurements, const std::vector<AnalysisMeasurementData> &pointInputs,
    const std::map<pl::Id,std::vector<AnalysisMeasurementData>> &snapshots, JobContext &context);
ImportData ReadLabAS(const std::string &text, const Path &source, char decimal, JobContext &context, const MeasurementImportOptions &options = {}, bool provenanceOnly = false);
}
