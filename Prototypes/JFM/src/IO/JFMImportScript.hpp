#pragma once
#include "IO/JFMImportOptionsJson.hpp"
#include "Core/ScientificRuntime/Python/PythonSource.hpp"

namespace SST::Prototypes::JFM {
inline std::string ImportHistoryAsPython(const JFMProject& project) {
    std::string source="import sst_jfm\n";
    for(const auto& record:project.importHistory)source+="_import = sst_jfm."+std::string(record.reimportIds.empty()?"import_data":"reimport")+"("+SST::PythonSource::Literal(ImportEdge::Record(record))+")\nassert _import['ok'], _import\n";
    return source;
}
}
