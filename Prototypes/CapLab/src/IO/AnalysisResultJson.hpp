#pragma once
#include "Storage/AnalysisData.hpp"
#include "IO/MeasurementMetadataJson.hpp"

namespace SST::Prototypes::CapLab {
// Explicit legacy/diagnostic export; runtime circuit snapshots stay native.
inline nlohmann::json AnalysisRecordJson(const AnalysisResult& result) {
    auto record=RecordFieldJson(result.record);
    if(result.circuitData.circuit)record["circuit"]=RecordFieldJson(*result.circuitData.circuit);
    if(result.circuitData.initial)record["initial_circuit"]=RecordFieldJson(*result.circuitData.initial);
    return record;
}
}
