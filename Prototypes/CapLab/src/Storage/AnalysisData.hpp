#pragma once
#include <memory>
#include <optional>
#include <vector>
#include "Storage/AnalysisRecord.hpp"
#include "Storage/MeasurementMetadata.hpp"
#include "Storage/CircuitData.hpp"
#include <sst/plotlab/Extensions.hpp>
#include "Storage/ImportOptions.hpp"
#include "Storage/SampleMetadata.hpp"
#include "Storage/SourceColumnData.hpp"

namespace SST::Prototypes::CapLab {
// Metadata retains the extensible import schema; numeric columns never enter it.
struct AnalysisMeasurementData {
    MeasurementMetadata metadata;
    std::shared_ptr<const SourceColumnData> sourceColumns;
    std::optional<SampleMetadata> sampleMetadata;
    std::vector<std::shared_ptr<const std::vector<double>>> columns;
    std::shared_ptr<const std::vector<sst::plotlab::Id>> rowIds;
    std::optional<MeasurementImportOptions> parserOptions;
    bool empty() const { return metadata.kind.empty(); }
};
struct AnalysisCurveData {
    std::string name;
    std::vector<double> x,y;
    bool fit=false, candidates=false;
    std::optional<double> temperature_K;
    std::optional<std::uint64_t> integerTemperature;
    sst::ui::plot::Color color{.12f,.45f,.78f,1};
};
struct AnalysisPlotData {
    std::string name,xLabel,yLabel;
    bool logX=false,logY=false,equalAspect=false;
    std::vector<AnalysisCurveData> curves;
};
struct AnalysisResult {
    AnalysisRecord record;
    AnalysisCircuitData circuitData;
    std::vector<AnalysisMeasurementData> inputs;
    std::vector<AnalysisPlotData> plots;
};
}
