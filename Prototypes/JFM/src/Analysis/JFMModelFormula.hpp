#pragma once
#include "Domain/JFMRuntimeTypes.hpp"
#include <string_view>

namespace SST::Prototypes::JFM {
inline constexpr std::size_t JFMFormulaLimit = 65536;
class JFMFormulaError : public sst::math::model::ModelError {
public:
    JFMFormulaError(sst::math::model::ErrorCode code, sst::math::model::SourceSpan span, const char* message)
        : ModelError(code, {}, message), source(span) {}
    sst::math::model::SourceSpan source;
};
sst::math::model::ModelDefinition ParseJFMFormula(std::string_view,
    std::span<const sst::math::model::Parameter>);
std::string PrintJFMFormula(const sst::math::model::ModelDefinition&,
    std::vector<sst::math::model::SourceSpan>* nodeSpans = nullptr);
std::uint64_t JFMModelSemanticHash(const sst::math::model::CompiledModel&);
std::string JFMUnitLabel(sst::math::model::Unit);
sst::math::model::Unit JFMParseUnit(std::string_view);
JFMModelDraft DefaultJFMModelDraft();
}
