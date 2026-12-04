#pragma once
#include "IO/JFMPythonImportBridge.hpp"

namespace SST::Prototypes::JFM {
void ApplyJFMImportMetadata(JFMCharacteristicInfo&,const Path&,const std::string& header,const JFMImportOptions&,bool sampleOnly,bool useParsedTemperature=true,bool includeHeaderTemperature=true);
bool CanImportNativeDat(const std::vector<Path>&, const JFMImportOptions&);
Result<JFMImportBatchResult> ImportNativeDat(const std::vector<Path>&, const JFMImportOptions&,
                                           const JFMPythonImportBridge::ProgressCallback&, bool sampleOnly = false);
}
