#pragma once
#include "Storage/MeasurementMetadata.hpp"
#include "CircuitDocument.h"

namespace SST::Prototypes::CapLab {
struct CircuitElement : RecordFields {
    int kind=0,rotation=0;
    std::string name,value_unit,secondary_unit;
    std::array<int,2> nodes{};
    double x=0,y=0,value=100,secondary=1,Cj0=0,Vbi=.7,m=.5,FC=.5,tau=0;
#define CAPLAB_ELEMENT_FIELDS(F) F(kind) F(name) F(nodes) F(x) F(y) F(rotation) F(value) F(value_unit) F(secondary) F(secondary_unit) F(Cj0) F(Vbi) F(m) F(FC) F(tau)
    CAPLAB_RECORD_FIELDS(CAPLAB_ELEMENT_FIELDS)
    bool operator==(const CircuitElement&) const = default;
};
struct CircuitSchematic : RecordFields {
    int version=1,ground=-1;
    std::vector<int> nodes;
    std::array<int,2> port{-1,-1};
    std::map<std::string,std::string> parameter_units;
    std::vector<CircuitElement> elements;
    std::vector<std::array<int,2>> wires;
#define CAPLAB_SCHEMATIC_FIELDS(F) F(version) F(nodes) F(ground) F(port) F(parameter_units) F(elements) F(wires)
    CAPLAB_RECORD_FIELDS(CAPLAB_SCHEMATIC_FIELDS)
    bool operator==(const CircuitSchematic&) const = default;
};
struct CircuitRecord : RecordFields {
    sst::plotlab::Id id=0,sample_id=0;
    std::string name;
    CircuitSchematic schematic;
#define CAPLAB_CIRCUIT_FIELDS(F) F(id) F(sample_id) F(name) F(schematic)
    CAPLAB_RECORD_FIELDS(CAPLAB_CIRCUIT_FIELDS)
    bool operator==(const CircuitRecord&) const = default;
};
enum class CircuitEditAction { Create,Delete,Replace };
struct CircuitEdit {
    CircuitEditAction action=CircuitEditAction::Create;
    sst::plotlab::Id circuit_id=0;
    std::optional<sst::plotlab::Id> sample_id;
    std::optional<std::string> name;
    std::string sample_name;
    std::optional<CircuitSchematic> schematic;
};
struct AnalysisCircuitData {
    std::shared_ptr<const CircuitRecord> circuit,initial;
};
inline const std::map<std::string,std::string>& CircuitParameterUnits() {
    static const std::map<std::string,std::string> units{{"Cj0","F"},{"Vbi","V"},{"m","1"},{"FC","1"},{"tau","s"}};
    return units;
}
inline ccui::CircuitDocument CircuitDocument(const CircuitSchematic& s) {
    if(s.version!=1)throw std::runtime_error("Unsupported circuit version");
    ccui::CircuitDocument d;d.nodes=s.nodes;d.ground=s.ground;d.port=s.port;
    for(const auto& e:s.elements)d.elements.push_back({static_cast<ccui::Kind>(e.kind),e.name,e.nodes,
        {static_cast<float>(e.x),static_cast<float>(e.y)},e.rotation,e.value,e.secondary,e.Cj0,e.Vbi,e.m,e.FC,e.tau});
    for(const auto& w:s.wires)d.wires.push_back({w[0],w[1]});
    d.validate();
    for(std::size_t i=0;i<s.elements.size();++i) {
        const auto& e=s.elements[i];
        if((e.contains("value_unit") && e.value_unit!=ccui::unit(d.elements[i].kind)) ||
            (e.contains("secondary_unit") && e.secondary_unit!="1"))throw std::runtime_error("Invalid circuit parameter units");
    }
    if(s.contains("parameter_units") && s.parameter_units!=CircuitParameterUnits())throw std::runtime_error("Invalid diode parameter units");
    return d;
}
inline CircuitSchematic CircuitSchematicFromDocument(const ccui::CircuitDocument& d) {
    d.validate();CircuitSchematic s;s.nodes=d.nodes;s.ground=d.ground;s.port=d.port;s.parameter_units=CircuitParameterUnits();
    s.fields([&](const char* key,const auto&){s.include(key);});
    for(const auto& e:d.elements) {
        CircuitElement v;v.kind=static_cast<int>(e.kind);v.name=e.name;v.nodes=e.nodes;v.x=e.position.x;v.y=e.position.y;
        v.rotation=e.rotation;v.value=e.value;v.value_unit=ccui::unit(e.kind);v.secondary=e.secondary;v.secondary_unit="1";
        v.Cj0=e.cj0;v.Vbi=e.vbi;v.m=e.m;v.FC=e.fc;v.tau=e.tau;
        v.fields([&](const char* key,const auto&){v.include(key);});s.elements.push_back(std::move(v));
    }
    for(const auto& w:d.wires)s.wires.push_back({w.a,w.b});return s;
}
template<class E> auto& CircuitParameter(E& e,const std::string& field) {
    if(field=="value")return e.value;
    if(field=="secondary")return e.secondary;
    if(field=="Cj0")return e.Cj0;
    if(field=="Vbi")return e.Vbi;
    if(field=="m")return e.m;
    if(field=="FC")return e.FC;
    if(field=="tau")return e.tau;
    throw std::runtime_error("Unsupported circuit parameter field");
}
template<class F> void RemapCircuitRecord(CircuitRecord& c,F&& mapped) {
    c.id=mapped(c.id);c.sample_id=mapped(c.sample_id);
    auto visit=[&](std::string_view key,ImportExtensionValue& v) {
        if(key=="id" || key.ends_with("_id") || key.ends_with("_ids") || key=="graphs" || key=="columns" || key=="selections" || key=="plot_browser_settings")
            if(auto* id=std::get_if<std::uint64_t>(&v.value))*id=mapped(*id);
    };
    auto fields=[&](SampleMetadata& values){for(auto& [key,v]:values)VisitExtensionValue(v,key,visit);};
    fields(c.extensions);fields(c.schematic.extensions);
    for(auto& e:c.schematic.elements)fields(e.extensions);
}

}
