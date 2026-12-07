#pragma once
// C++ port of python/jfm_import (dat_parser, scaps_iv_parser, common, cpp_adapter).
// The Python modules stay only as the user-script API ("custom" parser and script templates).
#include "IO/JFMPythonImportBridge.hpp"

namespace SST::Prototypes::JFM {
struct JFMLegacyCurve {
    JFMCharacteristic characteristic;
    std::string header; // header lines joined by '\n', input of ApplyJFMImportMetadata
};
struct JFMLegacyParse {
    std::vector<JFMLegacyCurve> curves;
    std::vector<std::string> warnings;
};
// Everything except the user-script parser ("custom") is parsed natively.
bool CanImportLegacy(const JFMImportOptions&);
// Parser selection as in cpp_adapter.import_file: auto -> .iv is SCAPS, else dat. Throws on errors.
JFMLegacyParse ParseLegacyFile(const Path&, const JFMImportOptions&, bool sampleOnly);
Result<JFMImportBatchResult> ImportLegacy(const std::vector<Path>&, const JFMImportOptions&,
                                          const JFMPythonImportBridge::ProgressCallback&, bool sampleOnly = false);
}
