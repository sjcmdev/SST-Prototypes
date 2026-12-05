#pragma once
#include "Storage/CircuitData.hpp"
#include "IO/MeasurementMetadataJson.hpp"

namespace SST::Prototypes::CapLab {
// Version-1 file and legacy interchange codec; runtime uses CircuitRecord.
inline void CheckCircuitSize(const nlohmann::json& j) {
    if(j.dump().size()>1024*1024)throw std::runtime_error("Oversized circuit JSON");
}
inline void CheckCircuitSchema(const nlohmann::json& j,const CircuitSchematic& s) {
    for(const auto* key:{"version","nodes","ground","port","elements","wires"})if(!s.contains(key))throw std::runtime_error("Missing schematic field");
    for(const auto& w:j.at("wires"))if(!w.is_array() || w.size()!=2)throw std::runtime_error("Invalid circuit wire");
    for(const auto& e:s.elements)for(const auto* key:{"kind","name","nodes","x","y","rotation","value","secondary"})if(!e.contains(key))throw std::runtime_error("Missing circuit element field");
}
inline CircuitSchematic CircuitSchematicFromJson(const nlohmann::json& j) {
    CheckCircuitSize(j);CircuitSchematic s;ReadRecordField(j,s);CheckCircuitSchema(j,s);return s;
}
inline CircuitRecord CircuitRecordFromJson(const nlohmann::json& j) {
    CheckCircuitSize(j.at("schematic"));CircuitRecord result;ReadRecordField(j,result);
    for(const auto* key:{"id","sample_id","name","schematic"})if(!result.contains(key))throw std::runtime_error("Missing circuit field");
    CheckCircuitSchema(j.at("schematic"),result.schematic);
    (void)CircuitDocument(result.schematic);return result;
}
inline nlohmann::json CircuitJson(const ccui::CircuitDocument& d) {
    return RecordFieldJson(CircuitSchematicFromDocument(d));
}
inline ccui::CircuitDocument ReadCircuit(const nlohmann::json& j) {
    return CircuitDocument(CircuitSchematicFromJson(j));
}
inline CircuitEdit CircuitEditFromJson(const nlohmann::json& j) {
    CircuitEdit edit;const std::string action=j.at("action");
    if(action=="create")edit.action=CircuitEditAction::Create;
    else if(action=="delete")edit.action=CircuitEditAction::Delete;
    else if(action=="replace")edit.action=CircuitEditAction::Replace;
    else throw std::runtime_error("Unknown circuit edit");
    if(j.contains("name"))edit.name=j.at("name").get<std::string>();
    if(edit.action==CircuitEditAction::Create) {
        if(j.contains("sample_id"))edit.sample_id=j.at("sample_id").get<sst::plotlab::Id>();
        else edit.sample_name=j.at("sample_name");
        edit.schematic=j.contains("topology") ? CircuitSchematicFromDocument(ccui::importString(j.at("topology"))) : CircuitSchematicFromJson(j.at("schematic"));
    } else {
        edit.circuit_id=j.at("circuit_id");
        if(edit.action==CircuitEditAction::Replace)edit.schematic=CircuitSchematicFromJson(j.at("schematic"));
    }
    return edit;
}
}
