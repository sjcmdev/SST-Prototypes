#pragma once
#include "Storage/CapLabDocument.hpp"
#include "Core/ScientificRuntime/Python/PythonSource.hpp"

namespace SST::Prototypes::CapLab {
inline std::string ImportHistoryAsPython(const Project& project) {
    std::string source="import caplab\nproject = caplab.empty_project()\n";
    if(!project.importProfiles.empty())source+="project['import_profiles'] = "+SST::PythonSource::Literal(Json::parse(WriteImportProfiles(project.importProfiles)))+"\n";
    for(const auto& record:project.importHistory) {
        source+="_import = caplab.execute(project, "+SST::PythonSource::Literal(ImportRecordJson(record))+")\n";
        source+="assert _import['ok'], _import\nproject = _import['project']\n";
        if(record.refreshMeasurement) {
            source+="_import = caplab.execute(project, dict(operation='accept_source', draft=_import['source_draft'], replace_local=";
            source+=record.replaceLocal?"True":"False";source+=", accept_grid=";source+=record.acceptGrid?"True":"False";
            source+=", confirm_metadata_conflicts=";source+=record.confirmMetadata?"True":"False";
            source+="))\nassert _import['ok'], _import\nproject = _import['project']\n";
        }
    }
    return source;
}
}
