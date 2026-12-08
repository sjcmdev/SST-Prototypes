#pragma once
#include "Analysis/JFMModelFormula.hpp"

namespace SST::Prototypes::JFM {
enum class JFMNodeAction { Add, AddBlock, Connect, Disconnect, Output, Remove, Constant };
struct JFMNodeEdit {
    JFMNodeAction action = JFMNodeAction::Add;
    sst::math::model::NodeId node{}, source{};
    std::uint32_t pin = 0;
    sst::math::model::Op op = sst::math::model::Op::Constant;
    int block = 0;
    double value = 0;
    sst::math::model::Unit unit{};
};
std::span<const sst::math::model::Primitive> JFMNodeCatalog();
const char* JFMNodeName(const sst::math::model::Node&);
std::size_t JFMNodeArity(const sst::math::model::Node&);
std::string JFMNodePinName(const sst::math::model::Node&, std::size_t);
void UpdateJFMNodeSignatures(sst::math::model::ModelDefinition&);
// Mutates a candidate only; the document publishes it through jfm.model.edit.
void ApplyJFMNodeEdit(JFMModelDraft&, const JFMNodeEdit&);
}
