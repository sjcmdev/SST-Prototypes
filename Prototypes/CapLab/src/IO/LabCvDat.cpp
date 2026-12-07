#include "IO/LabCvDat.hpp"
#include <sst/physics/io/lab_dat.hpp>
#include <stdexcept>

namespace SST::Prototypes::CapLab {
namespace {
namespace io=sst::physics::io;
[[noreturn]] void Fail(const std::string& what){throw std::invalid_argument("Needs input: lab C-V file "+what);}
const io::LabColumn& Column(const io::LabDat& d,std::string_view name,std::string_view unit) {
    const auto* c=d.findColumn(name);if(!c)Fail("has no column "+std::string(name));
    if(c->unit!=unit)Fail("column "+std::string(name)+" must be in "+std::string(unit)+", got '"+c->unit+"'");
    return *c;
}
const io::LabColumn* Optional(const io::LabDat& d,std::string_view name,std::string_view unit) {
    const auto* c=d.findColumn(name);return c && c->unit==unit?c:nullptr;
}
}
bool LooksLikeLabCvDat(std::string_view text) {
    if(!io::looksLikeLabDat(text))return false;
    try {const auto d=io::parseLabDat(text);return d.findColumn("U") && d.findColumn("C");}
    catch(const std::exception&){return false;}
}
LabCvTable ParseLabCvDat(std::string_view text) {
    io::LabDat d;try{d=io::parseLabDat(text);}catch(const std::invalid_argument& e){Fail(e.what());}
    LabCvTable t;
    const auto* area=d.findMeta("Area");if(!area)Fail("has no Area");
    const auto cm2=io::areaCm2(*area);if(!cm2 || *cm2<=0)Fail("Area must be a positive mm^2/cm^2/m^2/um^2 value");
    t.area_m2=*cm2*1e-4;
    const auto* temperature=d.findMeta("T");if(!temperature)Fail("has no T");
    const auto kelvin=io::temperatureK(*temperature);if(!kelvin || *kelvin<=0)Fail("T must be a positive K/C value");
    t.temperature_K=*kelvin;
    const auto* f=d.findMeta("f");if(!f || !f->number || *f->number<=0)Fail("has no positive f");
    const double hz=f->unit=="Hz"?1:f->unit=="kHz"?1e3:f->unit=="MHz"?1e6:0;if(hz==0)Fail("f must be in Hz/kHz/MHz");
    t.frequency_Hz=*f->number*hz;
    const auto eps=d.metaNumber("rEspilon");if(!eps || *eps<=0)Fail("has no positive rEspilon");
    t.eps_r=*eps;t.wait_ms=d.metaNumber("Wait");
    if(const auto* name=d.findMeta("Name"))t.sample_name=name->text;
    t.V=Column(d,"U","V").values;t.C_F=Column(d,"C","F").values;
    // Non-positive C (instrument glitches, e.g. the last point of Cell_3) is kept as measured; the import flags it and analysis refuses it.
    if(t.C_F.size()!=t.V.size())Fail("has columns U and C of different length");
    if(const auto* x=Optional(d,"x","um"))t.instrument_x_um=x->values;
    if(const auto* n=Optional(d,"N","cm^-3"))t.instrument_N_cm3=n->values;
    return t;
}
}
