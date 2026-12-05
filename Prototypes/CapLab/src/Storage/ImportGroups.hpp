#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace SST::Prototypes::CapLab {
struct ImportGroupKey {
    std::uint64_t targetSampleId=0;
    std::string kind="FrequencySweep", variant="Cp_Rp";
    std::optional<double> temperatureK, frequencyHz, biasV;
    bool operator==(const ImportGroupKey&) const = default;
};
struct ImportGroupSource {
    std::string sourceId;
    std::size_t sampleIndex=0, measurementIndex=0;
    std::optional<std::vector<std::size_t>> rowIndices;
};
struct ImportGroup {
    ImportGroupKey key;
    std::vector<ImportGroupSource> sources;
};
}
