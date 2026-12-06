#pragma once
#include "Storage/MeasurementMetadata.hpp"

namespace SST::Prototypes::CapLab {
struct DataExportResult : RecordFields {
    std::string format,path,results_path;
    std::size_t metadata_rows=0,result_rows=0;
#define CAPLAB_EXPORT_RESULT_FIELDS(F) F(format) F(path) F(results_path) F(metadata_rows) F(result_rows)
    CAPLAB_RECORD_FIELDS(CAPLAB_EXPORT_RESULT_FIELDS)
};
}
