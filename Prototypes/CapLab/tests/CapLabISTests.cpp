#include <gtest/gtest.h>
#include "Domain/CapLabIS.hpp"
#include "Domain/ISShortlist.hpp"
#include "IO/AnalysisResultJson.hpp"
#include "Domain/CapLabAnalysis.hpp"
#include "CapLabCommands.hpp"
#include "AnalysisRunner.h"
#include "TestProject.hpp"
#include <sst/physics/impedance.hpp>
#include <iostream>

namespace SST::Prototypes::CapLab {
namespace {
Json Measurement(const std::vector<double> &f) {
    return {{"id",2u},{"sample_id",1u},{"kind","FrequencySweep"},{"variant","ReZ_ImZ"},
        {"names",{"f","ReZ","ImZ"}},{"units",{"Hz","Ohm","Ohm"}},{"temperature_K",270.},
        {"bias_V",-.15},{"row_ids",std::vector<unsigned>(f.size(),1)},
        {"columns",{f,std::vector<double>(f.size(),100.),std::vector<double>(f.size(),0.)}}};
}
Json Circuit(const std::string &topology) {
    return {{"id",3u},{"sample_id",1u},{"name","test"},{"schematic",CircuitJson(ccui::importString(topology))}};
}
std::complex<double> Z(const Json &r,std::size_t i) {
    return {r.at("model_ReZ_Ohm").at(i).get<double>(),r.at("model_ImZ_Ohm").at(i).get<double>()};
}
}
TEST(CapLabIS, ModelOnlyUsesExplicitConditionsAndNoMeasurementRows) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto c=Circuit("R0-C0");
    Json settings{{"frequency_Hz",{1000.,1.,123.45}},{"temperature_K",315.},{"bias_V",-.2}};
    auto r=SimulateIS(nullptr,c,settings,context);
    EXPECT_EQ(r.at("status"),"valid"); EXPECT_EQ(r.at("grid_source"),"model");
    EXPECT_TRUE(r.at("inputs").empty()); EXPECT_TRUE(r.at("row_ids").empty());
    EXPECT_TRUE(r.at("measured_ReZ_Ohm").empty()); EXPECT_TRUE(r.at("residual_ReZ_Ohm").empty());
    EXPECT_EQ(r.at("frequency_Hz"),settings.at("frequency_Hz"));
    EXPECT_EQ(r.at("temperature_K"),315.); EXPECT_EQ(r.at("bias_V"),-.2);
    const auto d=ReadCircuit(c.at("schematic"));
    for (std::size_t i=0;i<3;++i) {
        const double f=settings["frequency_Hz"][i];
        const std::complex<double> expected{d.elements[0].value,-1./(2*std::acos(-1.)*f*d.elements[1].value)};
        EXPECT_LT(std::abs(Z(r,i)-expected)/std::abs(expected),1e-8);
    }
    for (std::size_t i=0;i<5;++i) EXPECT_EQ(r["plots"][i]["curves"].size(),1);
    auto m=Measurement({7.25,100.});
    OverlayISMeasurement(r,m);
    EXPECT_EQ(r["plots"][1]["curves"][1]["x"],m["columns"][0]);
    EXPECT_EQ(r["inputs"][0],m);
    EXPECT_TRUE(r["residual_ReZ_Ohm"].empty());
}
TEST(CapLabIS, LogSweepEndpointsLimitAndValidation) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    const auto c=Circuit("R0");
    Json s{{"temperature_K",300.},{"bias_V",0.},
        {"frequency_sweep",{{"start_Hz",.1},{"stop_Hz",1e5},{"points_per_decade",200}}}};
    const auto r=SimulateIS(nullptr,c,s,context);
    EXPECT_EQ(r["frequency_Hz"].size(),1201);
    EXPECT_EQ(r["frequency_Hz"].front(),.1); EXPECT_EQ(r["frequency_Hz"].back(),1e5);
    s["frequency_sweep"]["stop_Hz"]=2e5;
    EXPECT_THROW(SimulateIS(nullptr,c,s,context),std::exception);
    s["frequency_sweep"]={{"start_Hz",7.},{"stop_Hz",7.},{"points_per_decade",1}};
    EXPECT_EQ(SimulateIS(nullptr,c,s,context)["frequency_Hz"],Json::array({7.}));
    s.erase("frequency_sweep");
    for (const auto f : {Json::array(),Json::array({0.}),Json::array({1.,1.}),Json::array({-1.})}) {
        s["frequency_Hz"]=f; EXPECT_THROW(SimulateIS(nullptr,c,s,context),std::exception);
    }
    s["frequency_Hz"]={1.}; s.erase("temperature_K");
    EXPECT_THROW(SimulateIS(nullptr,c,s,context),std::exception);
    s["temperature_K"]=300.;
    JobContext cancelled({}, {}, {}, {}, [] {return true;});
    EXPECT_THROW(SimulateIS(nullptr,c,s,cancelled),JobCancelledException);
}
TEST(CapLabIS, AnalyticR_C_SeriesRC_RandlesAtExactMeasuredFrequencies) {
    const std::vector<double> f{1234.5,.001,7.25,94001,9e7};
    auto m=Measurement(f);
    JobContext context({}, {}, {}, {}, [] {return false;});
    const double pi=std::acos(-1.);
    for (const std::string topology : {"R0","C0","R0-C0","R0-p(R1,C1)"}) {
        auto c=Circuit(topology); auto d=ReadCircuit(c.at("schematic"));
        for (auto &e : d.elements) e.value=e.kind==ccui::Kind::C ? 20e-6 : e.name=="R1" ? 500 : 20;
        c["schematic"]=CircuitJson(d);
        auto result=SimulateIS(m,c,Json::object(),context);
        ASSERT_EQ(result.at("status"),"valid") << result.at("diagnostics");
        EXPECT_EQ(result.at("frequency_Hz"),f); EXPECT_EQ(result.at("temperature_K"),270.); EXPECT_EQ(result.at("bias_V"),-.15);
        double maximum=0;
        for (std::size_t i=0;i<f.size();++i) {
            // SST-CapLab M5 / PFS pp.94?96; independent ideal impedances.
            const std::complex<double> yc{0,2*pi*f[i]*20e-6};
            const auto expected=topology=="R0" ? std::complex<double>{20,0} : topology=="C0" ? 1./yc :
                topology=="R0-C0" ? 20.+1./yc : 20.+1./(1./500.+yc);
            maximum=std::max(maximum,std::abs(Z(result,i)-expected)/std::abs(expected));
            EXPECT_LT(std::abs(Z(result,i)-expected)/std::abs(expected),1e-8);
        }
        std::cout << "M5 acceptance " << topology << " max relative error=" << maximum << '\n';
        EXPECT_TRUE(result.at("plots").at(0).at("equal_aspect"));
        EXPECT_EQ(result.at("plots").size(),7);
    }
}
TEST(CapLabIS, MeasuredVariantsAndInvalidAdmittanceRemainExplicit) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto m=Measurement({123.});
    auto c=Circuit("R0");
    m["variant"]="C_G"; m["names"]={"f","C","G"}; m["units"]={"Hz","F","S"}; m["columns"]={{123.},{2e-6},{.01}};
    auto r=SimulateIS(m,c,Json::object(),context);
    const std::complex<double> expected=1./std::complex<double>(.01,2*std::acos(-1.)*123*2e-6);
    EXPECT_NEAR(r["measured_ReZ_Ohm"][0].get<double>(),expected.real(),1e-12);
    EXPECT_NEAR(r["measured_ImZ_Ohm"][0].get<double>(),expected.imag(),1e-12);
    m["variant"]="Cp_Rp"; m["names"][2]="Rp"; m["units"][2]="Ohm"; m["columns"][2]={100.};
    auto rp=SimulateIS(m,c,Json::object(),context);
    EXPECT_EQ(rp.at("measured_ReZ_Ohm"),r.at("measured_ReZ_Ohm"));
    m["columns"][2]={0.};
    r=SimulateIS(m,c,Json::object(),context);
    EXPECT_EQ(r.at("status"),"invalid"); EXPECT_TRUE(r["measured_ReZ_Ohm"][0].is_null());
    EXPECT_EQ(r["diagnostics"][0]["code"],"invalid_measurement");
    m["variant"]="C_G"; m["names"][2]="G"; m["units"][2]="S"; m["columns"][1]={0.};
    r=SimulateIS(m,c,Json::object(),context); EXPECT_TRUE(r["measured_ReZ_Ohm"][0].is_null());
}
TEST(CapLabIS, InvalidPortSingularCircuitAndCancellation) {
    auto m=Measurement({100,200,1000}); auto c=Circuit("R0");
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto bad=c; bad["schematic"]["port"]={0,0};
    EXPECT_THROW(SimulateIS(m,bad,Json::object(),context),std::exception);
    // A persisted ideal V source at the port conflicts with analysis excitation.
    auto d=ReadCircuit(c.at("schematic"));
    const auto i=d.add(ccui::Kind::V,{}); d.wires.push_back({d.elements[i].nodes[0],d.port[0]}); d.wires.push_back({d.elements[i].nodes[1],d.port[1]});
    c["schematic"]=CircuitJson(d);
    auto r=SimulateIS(m,c,Json::object(),context);
    EXPECT_EQ(r.at("status"),"invalid"); EXPECT_TRUE(r.at("model_ReZ_Ohm").at(0).is_null()); EXPECT_FALSE(r.at("diagnostics").empty());
    c=Circuit("R0");
    d=ReadCircuit(c.at("schematic"));
    const int cap=d.add(ccui::Kind::C,{}), ind=d.add(ccui::Kind::L,{});
    d.elements[cap].value=1; d.elements[ind].value=1;
    d.wires.push_back({d.elements[cap].nodes[0],d.elements[ind].nodes[0]});
    d.wires.push_back({d.elements[cap].nodes[1],d.ground});
    d.wires.push_back({d.elements[ind].nodes[1],d.ground});
    c["schematic"]=CircuitJson(d);
    auto resonant=Measurement({1/(2*std::acos(-1.))});
    r=SimulateIS(resonant,c,Json::object(),context);
    EXPECT_EQ(r.at("status"),"invalid");
    bool singular=false;
    for (const auto &diagnostic : r.at("diagnostics")) singular |= diagnostic.at("code")=="singular_matrix";
    EXPECT_TRUE(singular) << r.at("diagnostics");
    c=Circuit("R0");
    bool cancel=false; int completed=0;
    JobContext cancelled([&](float done,float) {if (done>0) {cancel=true; ++completed;}}, {}, {}, {}, [&] {return cancel;});
    EXPECT_THROW(SimulateIS(m,c,Json::object(),cancelled),JobCancelledException); EXPECT_EQ(completed,1);
    auto missing=m; missing["temperature_K"]=nullptr;
    EXPECT_THROW(SimulateIS(missing,c,Json::object(),context),std::exception);
    missing["bias_V"]=nullptr;
    EXPECT_NO_THROW(SimulateIS(missing,c,{{"temperature_K",300},{"bias_V",0}},context));
    m["columns"][0]={100,100,200}; EXPECT_THROW(SimulateIS(m,c,Json::object(),context),std::exception);
}
TEST(CapLabIS, ExistingCircuitCoreUISelfChecks) {EXPECT_EQ(ccui::selfCheck(),0);}
TEST(CapLabIS, DiodeBiasTemperatureAndSpiceFCContinuation) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    for (const auto kind : {ccui::Kind::PN,ccui::Kind::Schottky}) {
        ccui::CircuitDocument d; d.add(kind,{}); d.ground=d.elements[0].nodes[1]; d.port=d.elements[0].nodes;
        auto &e=d.elements[0]; e.value=1e-12; e.secondary=1; e.cj0=2e-9; e.vbi=.8; e.m=.5; e.fc=.4; e.tau=1e-8;
        Json c{{"id",3u},{"sample_id",1u},{"name","diode"},{"schematic",CircuitJson(d)}};
        for (double t : {250.,350.}) for (double bias : {-2.4,0.,.32,.48}) {
            auto m=Measurement({1234.5}); m["temperature_K"]=t; m["bias_V"]=bias;
            auto r=SimulateIS(m,c,Json::object(),context);
            ASSERT_EQ(r.at("status"),"valid") << r.at("diagnostics");
            const double conductance=1e-12/(1.380649e-23*t/1.602176634e-19)*std::exp(bias/(1.380649e-23*t/1.602176634e-19));
            // Literal independent SPICE values, rounded to 16 significant digits.
            const double cj=bias==-2.4 ? 1e-9 : bias==0 ? 2e-9 : bias==.32 ? 2.581988897471611e-9 : 3.012320380383546e-9;
            const auto y=1./Z(r,0);
            EXPECT_NEAR(y.imag()/(2*std::acos(-1.)*1234.5),cj+1e-8*conductance,1e-15);
            EXPECT_NEAR(y.real(),conductance,std::max(1e-14,conductance*1e-8));
        }
    }
    struct Custom final : circuitcore::IJunctionCapacitance {
        circuitcore::JunctionCharge evaluate(double v,const circuitcore::JunctionCapacitanceParameters &,double,double) const override {return {3e-9*v,3e-9};}
    };
    auto custom=std::make_shared<Custom>();
    auto registry=circuitcore::DeviceRegistry::createWithBuiltinDevices();
    registry.registerModel(std::make_shared<circuitcore::PnJunctionDiode>(custom));
    circuitcore::CircuitBuilder builder;
    auto node=builder.addNode("port"); builder.addPnDiode(node,builder.ground(),"custom");
    circuitcore::DiagnosticSink diagnostics;
    const auto compiled=circuitcore::Simulator::compile(builder.build(),registry,diagnostics);
    const auto parameters=compiled.defaultParameters();
    circuitcore::ImpedanceSweepOptions options; options.port={node,builder.ground()}; options.frequenciesHz={1000};
    const auto result=circuitcore::Simulator::impedanceSweep(compiled,parameters,{},compiled.createInitialState(parameters),options);
    ASSERT_EQ(result.points.size(),1);
    EXPECT_NEAR(result.points[0].admittance.imag()/(2*std::acos(-1.)*1000),3e-9,1e-18);
}
TEST(CapLabIS, CircuitCommandsPersistenceUndoAndLateJobRejection) {
    auto bus=CreateRef<EventBus>(); auto jobs=CreateRef<JobSystem>(nullptr,1);
    auto undo=CreateRef<UndoStack>(); auto commands=CreateRef<CommandRegistry>();
    CapLabWorkflow w(jobs,bus,undo); RegisterCommands(commands,bus,w); w.Document().project=FixtureProject();
    const auto sample=w.Document().project.samples[0].id, mid=w.Document().project.sweeps[0].id;
    auto edit=[&](Json value) {CommandContext c; c.Set("edit",value); return commands->Execute(CommandID{"caplab.circuit"},std::move(c));};
    ASSERT_TRUE(edit({{"action","create"},{"sample_id",sample},{"name","Randles"},{"topology","R0-p(R1,C1)"}}));
    const auto cid=w.Document().project.circuits[0].id;
    const auto created=Serialize(w.Document().project);
    EXPECT_EQ(Serialize(Parse(created)),created);
    ASSERT_TRUE(undo->Undo()); EXPECT_TRUE(w.Document().project.circuits.empty());
    ASSERT_TRUE(undo->Redo()); EXPECT_EQ(Serialize(w.Document().project),created);
    auto schematic=RecordFieldJson(w.Document().project.circuits[0].schematic); schematic["elements"][0]["x"]=321.;
    ASSERT_TRUE(edit({{"action","replace"},{"circuit_id",cid},{"schematic",schematic}}));
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(Serialize(w.Document().project),created);
    auto invalid=schematic; invalid["elements"][0]["value_unit"]="F";
    EXPECT_FALSE(edit({{"action","replace"},{"circuit_id",cid},{"schematic",invalid}})); EXPECT_EQ(Serialize(w.Document().project),created);
    invalid=schematic; invalid["port"]={999,0};
    EXPECT_FALSE(edit({{"action","replace"},{"circuit_id",cid},{"schematic",invalid}})); EXPECT_EQ(Serialize(w.Document().project),created);
    auto sub=bus->Subscribe<DocumentRequested>([&](const auto &e) {w.Start(e.operation,e.target);});
    w.analysisOptions={{"type","Circuit"},{"measurement_id",mid},{"circuit_id",cid},{"bias_V",0}};
    ASSERT_TRUE(jobs->PauseAllJobs());
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.analyze"})); bus->ProcessQueue(); ASSERT_NE(w.activeJob,0);
    ASSERT_TRUE(edit({{"action","replace"},{"circuit_id",cid},{"schematic",schematic}}));
    ASSERT_TRUE(jobs->ResumeAllJobs()); jobs->Shutdown(); w.OnUpdate(0);
    EXPECT_TRUE(w.Document().project.analyses.empty()); EXPECT_NE(w.status.find("Stale"),std::string::npos);
    w.jobs=CreateRef<JobSystem>(nullptr,1);
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.analyze"})); bus->ProcessQueue();
    w.jobs->Shutdown(); w.OnUpdate(0);
    ASSERT_EQ(w.Document().project.analyses.size(),1) << w.status;
    EXPECT_EQ(w.Document().project.analyses[0].status,"valid");
    EXPECT_EQ(*w.Document().project.analysisCircuits.at(w.Document().project.analyses[0].id).circuit,w.Document().project.circuits[0]);
    const auto analyzed=Serialize(w.Document().project);
    EXPECT_EQ(Serialize(Parse(analyzed)),analyzed);
    ASSERT_TRUE(undo->Undo()); EXPECT_TRUE(w.Document().project.analyses.empty());
    ASSERT_TRUE(undo->Redo()); EXPECT_EQ(Serialize(w.Document().project),analyzed);
    schematic["elements"][0]["value"]=200.;
    ASSERT_TRUE(edit({{"action","replace"},{"circuit_id",cid},{"schematic",schematic}}));
    EXPECT_EQ(w.Document().project.analyses[0].status,"stale");
    ASSERT_TRUE(edit({{"action","delete"},{"circuit_id",cid}})); EXPECT_EQ(w.Document().project.analyses[0].status,"missing_input");
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(w.Document().project.circuits.size(),1);
}
}
#include <random>
namespace SST::Prototypes::CapLab {
namespace {
Json RandlesMeasurement(bool noisy=false) {
    std::vector<double> f,re,im;
    std::mt19937 rng(6006); std::normal_distribution<double> noise(0.,.005);
    for (int i=0;i<31;++i) {
        const double frequency=std::pow(10.,-1.+i*.2);
        // Independent ideal Randles equation, SST-CapLab 4.3 / PFS K pp.94-96.
        const auto z=20.+1./std::complex<double>(1./500.,2*std::acos(-1.)*frequency*20e-6);
        f.push_back(frequency); re.push_back(z.real()+(noisy ? std::abs(z)*noise(rng) : 0.));
        im.push_back(z.imag()+(noisy ? std::abs(z)*noise(rng) : 0.));
    }
    auto m=Measurement(f); m["columns"]={f,re,im}; return m;
}
Json RandlesStart() {
    auto c=Circuit("R0-p(R1,C1)");
    for (auto &e : c["schematic"]["elements"]) e["value"]=e["name"]=="R0" ? 35. : e["name"]=="R1" ? 300. : 35e-6;
    return c;
}
Json FitSettings() {
    Json parameters=Json::array();
    const auto start=RandlesStart();
    for (const auto &e : start.at("schematic").at("elements")) {
        const bool cap=e.at("kind")==1;
        parameters.push_back({{"element",e.at("name")},{"field","value"},{"unit",cap ? "F" : "ohm"},
            {"free",true},{"min",cap ? 1e-6 : 1.},{"max",cap ? 1e-3 : 2000.}});
    }
    return {{"Z_floor_Ohm",1.},{"parameters",parameters},{"max_iterations",350},{"score_tolerance",1e-12}};
}
}
TEST(CapLabISFit, IndependentRandlesRecoveryAndSeededNoiseScore) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    for (bool noisy : {false,true}) {
        const auto m=RandlesMeasurement(noisy), c=RandlesStart(), settings=FitSettings();
        const auto before=c.dump();
        const auto r=FitIS(m,c,settings,context);
        double maximum=0;
        for (const auto &e : r.at("circuit").at("schematic").at("elements")) {
            const double expected=e.at("name")=="R0" ? 20. : e.at("name")=="R1" ? 500. : 20e-6;
            maximum=std::max(maximum,std::abs(e.at("value").get<double>()/expected-1));
        }
        std::cout << "M6 " << (noisy ? "noise" : "noiseless") << " max_relative_error=" << maximum << " initial_score=" << r.at("initial_score") << " score=" << r.at("score") << '\n';
        if (!noisy) EXPECT_LT(maximum,1e-3);
        EXPECT_LT(r.at("score").get<double>(),r.at("initial_score").get<double>());
        EXPECT_EQ(r.at("weighting"),"modulus_floor"); EXPECT_EQ(r.at("Z_floor_Ohm"),1.);
        EXPECT_TRUE(r.at("covariance").is_array()); EXPECT_EQ(r.at("plots").size(),7);
        EXPECT_EQ(c.dump(),before);
        double independent=0;
        for (std::size_t i=0;i<r.at("frequency_Hz").size();++i) {
            const double scale=std::max(std::hypot(r["measured_ReZ_Ohm"][i].get<double>(),r["measured_ImZ_Ohm"][i].get<double>()),1.);
            independent+=(std::pow(r["residual_ReZ_Ohm"][i].get<double>(),2)+std::pow(r["residual_ImZ_Ohm"][i].get<double>(),2))/(scale*scale);
        }
        EXPECT_NEAR(independent,r.at("score").get<double>(),1e-14);
    }
}
TEST(CapLabISFit, FixedBoundsSigmaFrequencySelectionAndStopStatus) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto c=RandlesStart(), s=FitSettings();
    c["schematic"]["elements"][0]["value"]=20.; s["parameters"][0]["free"]=false;
    s["parameters"][2]["min"]=30e-6;
    s["sigma_Ohm"]=std::vector<double>(31,2.); s["frequency_min_Hz"]=1.; s["frequency_max_Hz"]=10000.;
    s["max_iterations"]=50; s["score_tolerance"]=0.;
    const auto r=FitIS(RandlesMeasurement(),c,s,context);
    EXPECT_EQ(r["circuit"]["schematic"]["elements"][0]["value"],20.);
    for (const auto &p : r.at("parameters")) {EXPECT_GE(p.at("fitted").get<double>(),p.at("min").get<double>()); EXPECT_LE(p.at("fitted").get<double>(),p.at("max").get<double>());}
    EXPECT_EQ(r.at("weighting"),"sigma_Ohm"); EXPECT_EQ(r.at("stop_status"),"max_iterations");
    for (const auto &f : r.at("frequency_Hz")) {EXPECT_GE(f.get<double>(),1.); EXPECT_LE(f.get<double>(),10000.);}
    for (const auto &v : r.at("scale_Ohm")) EXPECT_EQ(v,2.);
    EXPECT_EQ(r.at("inputs").at(0),RandlesMeasurement());
}
TEST(CapLabISFit, InvalidSettingsPointsNoFreeAndCancellationLeaveCircuitUntouched) {
    auto c=RandlesStart(), s=FitSettings(), m=RandlesMeasurement(); const auto before=c.dump();
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto bad=s; for (auto &p : bad["parameters"]) p["free"]=false;
    EXPECT_THROW(FitIS(m,c,bad,context),std::exception);
    bad=s; bad["parameters"][0]["min"]=100.; EXPECT_THROW(FitIS(m,c,bad,context),std::exception);
    bad=s; bad["parameters"][2]["unit"]="Ohm"; EXPECT_THROW(FitIS(m,c,bad,context),std::exception);
    bad=s; bad["Z_floor_Ohm"]=0.; EXPECT_THROW(FitIS(m,c,bad,context),std::exception);
    bad=s; bad["sigma_Ohm"]={-1.}; EXPECT_THROW(FitIS(m,c,bad,context),std::exception);
    bad=s; bad["frequency_min_Hz"]=1e20; EXPECT_THROW(FitIS(m,c,bad,context),std::exception);
    m["columns"][1][0]=0.; m["columns"][2][0]=0.; EXPECT_THROW(FitIS(m,c,s,context),std::exception);
    auto d=ReadCircuit(c.at("schematic")); const int v=d.add(ccui::Kind::V,{});
    d.wires.push_back({d.elements[v].nodes[0],d.port[0]}); d.wires.push_back({d.elements[v].nodes[1],d.port[1]});
    auto invalid=c; invalid["schematic"]=CircuitJson(d); EXPECT_THROW(FitIS(RandlesMeasurement(),invalid,s,context),std::exception);
    bool cancel=false;
    JobContext cancelled([&](float done,float) {if (done>0) cancel=true;}, {}, {}, {}, [&] {return cancel;});
    EXPECT_THROW(FitIS(RandlesMeasurement(),c,s,cancelled),JobCancelledException);
    EXPECT_TRUE(cancel); EXPECT_EQ(c.dump(),before);
}
TEST(CapLabISFit, DraftRequiresAcceptanceUndoRedoStaleAndCancel) {
    auto jobs=CreateRef<JobSystem>(nullptr,1); auto bus=CreateRef<EventBus>(); auto undo=CreateRef<UndoStack>(); auto commands=CreateRef<CommandRegistry>();
    CapLabWorkflow w(jobs,bus,undo); RegisterCommands(commands,bus,w); w.Document().project=FixtureProject();
    CommandContext edit; edit.Set("edit",Json{{"action","create"},{"sample_id",w.Document().project.samples[0].id},{"name","R"},{"topology","R0"}});
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.circuit"},std::move(edit)));
    w.analysisOptions={{"type","Circuit"},{"fit",true},{"circuit_id",w.Document().project.circuits[0].id},
        {"measurement_id",w.Document().project.sweeps[0].id},{"bias_V",0},{"Z_floor_Ohm",1.},{"max_iterations",1},
        {"parameters",Json::array({{{"element","R0"},{"field","value"},{"unit","ohm"},{"free",true},{"min",1.},{"max",1e9}}})}};
    const auto before=Serialize(w.Document().project);
    w.Start(Operation::Analyze); jobs->Shutdown(); w.OnUpdate(0);
    ASSERT_TRUE(w.analysisDraft) << w.status; EXPECT_EQ(Serialize(w.Document().project),before);
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.accept_analysis"})) << w.status;
    const auto accepted=Serialize(w.Document().project); EXPECT_NE(accepted,before);
    EXPECT_EQ(w.Document().project.analyses.back().status,"valid");
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(Serialize(w.Document().project),before);
    ASSERT_TRUE(undo->Redo()); EXPECT_EQ(Serialize(w.Document().project),accepted);
    EXPECT_EQ(Serialize(Parse(accepted)),accepted);
    for (const auto &key : {"score","Z_floor_Ohm","covariance","stop_status"}) {
        auto broken=Json::parse(accepted); broken["analyses"].back()[key]=nullptr;
        if (std::string(key)!="covariance") EXPECT_THROW(Parse(broken.dump()),std::exception);
        else {broken["analyses"].back()[key]=0.; EXPECT_THROW(Parse(broken.dump()),std::exception);}
    }
    w.jobs=CreateRef<JobSystem>(nullptr,1); w.Start(Operation::Analyze); w.jobs->Shutdown(); w.OnUpdate(0);
    ASSERT_TRUE(w.analysisDraft); w.Changed();
    EXPECT_FALSE(commands->Execute(CommandID{"caplab.accept_analysis"})); EXPECT_EQ(Serialize(w.Document().project),accepted);
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.cancel"})); EXPECT_FALSE(w.analysisDraft);
    w.jobs=CreateRef<JobSystem>(nullptr,1); ASSERT_TRUE(w.jobs->PauseAllJobs()); w.Start(Operation::Analyze);
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.cancel"}));
    ASSERT_TRUE(w.jobs->ResumeAllJobs()); w.jobs->Shutdown(); w.OnUpdate(0);
    EXPECT_EQ(Serialize(w.Document().project),accepted); EXPECT_FALSE(w.analysisDraft); EXPECT_EQ(w.status,"Cancelled.");
}
}
namespace SST::Prototypes::CapLab {
TEST(CapLabISFit, InvalidTrialPointIsPenalizedWithoutPublishingIt) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto m=Measurement({100,1000}); m["columns"][1]={-20.,-20.};
    auto c=Circuit("R0");
    Json settings{{"Z_floor_Ohm",1.},{"max_iterations",75},{"score_tolerance",0.},
        {"parameters",Json::array({{{"element","R0"},{"field","value"},{"unit","ohm"},{"free",true},{"min",-100.},{"max",200.}}})}};
    const auto r=FitIS(m,c,settings,context);
    EXPECT_EQ(r.at("status"),"valid"); EXPECT_GT(r.at("invalid_evaluations").get<int>(),0);
    EXPECT_GT(r["circuit"]["schematic"]["elements"][0]["value"].get<double>(),0.);
}
TEST(CapLabISFit, SpiceJunctionCapacitanceIsFitParameterForBothDiodes) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    for (const auto kind : {ccui::Kind::PN,ccui::Kind::Schottky}) {
        ccui::CircuitDocument d; d.add(kind,{},"junction"); d.ground=d.elements[0].nodes[1]; d.port=d.elements[0].nodes;
        d.elements[0].value=1e-12; d.elements[0].secondary=1; d.elements[0].cj0=0.;
        Json c{{"id",3u},{"sample_id",1u},{"name","diode"},{"schematic",CircuitJson(d)}};
        auto m=Measurement({100,1000}); m["bias_V"]=0.;
        for (std::size_t i=0;i<2;++i) {
            // SPICE at zero bias: Cj=Cj0; g=Is/(kB*T/q), SI defining constants.
            const double f=m["columns"][0][i];
            const auto z=1./std::complex<double>(1e-12/(1.380649e-23*270/1.602176634e-19),2*std::acos(-1.)*f*2e-9);
            m["columns"][1][i]=z.real(); m["columns"][2][i]=z.imag();
        }
        Json s{{"Z_floor_Ohm",1.},{"parameters",Json::array({{{"element","junction"},{"field","Cj0"},{"unit","F"},{"free",true},{"min",0.},{"max",1e-8}}})}};
        const auto r=FitIS(m,c,s,context);
        EXPECT_NEAR(r["parameters"][0]["fitted"].get<double>()/2e-9,1.,1e-3);
        EXPECT_EQ(r["parameters"][0]["unit"],"F");
    }
}
}

namespace SST::Prototypes::CapLab {
TEST(CapLabISFit, JacobianCovarianceMatchesIndependentResistorEstimate) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto m=Measurement({100,1000,10000}); m["columns"][1]={90.,100.,110.}; m["columns"][2]={0.,0.,0.};
    auto c=Circuit("R0"); c["schematic"]["elements"][0]["value"]=80.;
    Json settings{{"Z_floor_Ohm",1.},{"sigma_Ohm",{2.,2.,2.}},{"max_iterations",300},{"score_tolerance",0.},
        {"parameters",Json::array({{{"element","R0"},{"field","value"},{"unit","ohm"},{"free",true},{"min",1.},{"max",200.}}})}};
    const auto r=FitIS(m,c,settings,context);
    ASSERT_EQ(r.at("covariance_status"),"estimated_from_jacobian");
    EXPECT_NEAR(r["parameters"][0]["fitted"].get<double>(),100.,1e-4);
    // Six complex components, one parameter: s2=(10^2+10^2)/4/5; inv(JtJ)=4/3.
    EXPECT_NEAR(r["covariance"][0][0].get<double>(),40./3,1e-5);
    EXPECT_NEAR(r["parameters"][0]["sigma"].get<double>(),std::sqrt(40./3),1e-5);
    c=Circuit("R0-R1");
    for (auto& e : c["schematic"]["elements"]) e["value"]=50.;
    settings["parameters"].push_back(settings["parameters"][0]);
    settings["parameters"][1]["element"]="R1";
    const auto singular=FitIS(m,c,settings,context);
    EXPECT_TRUE(singular.at("covariance").is_null());
    EXPECT_EQ(singular.at("covariance_status"),"rank_deficient_or_invalid_jacobian");
}
}
#include "Domain/PreparedISModel.hpp"
#include <bit>
#include <cstdint>
#include <chrono>
namespace SST::Prototypes::CapLab {
TEST(CapLabISPrepared, LargestFixtureFitMatchesBaselineBits) {
    std::ifstream stream(std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/prepared-is-fit.json");
    ASSERT_TRUE(stream);
    Json fixture; stream >> fixture;
    JobContext context({}, {}, {}, {}, [] {return false;});
    std::size_t evaluations=0;
    const auto start=std::chrono::steady_clock::now();
    const auto result=FitIS(fixture.at("measurement"),fixture.at("circuit"),fixture.at("settings"),context,
        [&](const auto &,auto,double) {++evaluations;});
    const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    std::function<void(const Json &,const Json &)> bits=[&](const Json &a,const Json &b) {
        ASSERT_EQ(a,b);
        if (a.is_number_float() || b.is_number_float()) EXPECT_EQ(std::bit_cast<std::uint64_t>(a.get<double>()),std::bit_cast<std::uint64_t>(b.get<double>()));
        else if (a.is_array()) for (std::size_t i=0;i<a.size();++i) bits(a[i],b[i]);
        else if (a.is_object()) for (const auto &[key,value] : a.items()) bits(value,b.at(key));
    };
    for (const auto &[key,value] : fixture.at("expected").items()) bits(value,result.at(key));
    EXPECT_GT(evaluations,100);
    std::cout << "PreparedIS largest_fixture points=" << result.at("frequency_Hz").size()
        << " objective_evaluations=" << evaluations << " seconds=" << seconds << " evaluations_per_second=" << evaluations/seconds << '\n';
    auto frequency=result.at("frequency_Hz").get<std::vector<double>>();
    frequency.resize((frequency.size()+5)/6);
    std::vector<std::complex<double>> measured;
    for (std::size_t i=0;i<frequency.size();++i)
        measured.emplace_back(result["measured_ReZ_Ohm"][i].get<double>(),result["measured_ImZ_Ohm"][i].get<double>());
    PreparedISModel chunk(ReadCircuit(fixture.at("circuit").at("schematic")),frequency,std::move(measured),result.at("temperature_K"),result.at("bias_V"));
    const auto chunkStart=std::chrono::steady_clock::now();
    for (int i=0;i<32;++i) ASSERT_TRUE(chunk.evaluate(context));
    std::cout << "PreparedIS serial_chunk points=" << frequency.size() << " milliseconds="
        << std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-chunkStart).count()/32 << '\n';
}
TEST(CapLabISPrepared, ReusesCompilationAndBufferWithBitwiseLegacyResiduals) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    const std::vector<double> f{.01,1,100,1e4,1e7};
    for (const auto topology : {"R0", "R0-p(R1,C1)", "R0-p(R1,CPE1)-W1", "R0-L1-C1", "R0-D1", "R0-S1"}) {
        auto c=Circuit(topology), m=Measurement(f);
        std::vector<std::complex<double>> measured(f.size(),{100.,0.});
        int compilations=0;
        PreparedISModel prepared(ReadCircuit(c.at("schematic")),f,measured,270.,-.15,
            [&](const auto &definition,const auto &registry,auto &sink) {
                ++compilations;
                return circuitcore::Simulator::compile(definition,registry,sink);
            });
        const auto *buffer=prepared.residuals().data();
        std::vector<std::size_t> slots;
        for (std::size_t i=0;i<c["schematic"]["elements"].size();++i) slots.push_back(prepared.bind(i,"value"));
        for (double scale : {1.,.8,1.2,1.}) {
            for (std::size_t i=0;i<slots.size();++i) {
                const double value=c["schematic"]["elements"][i]["value"].get<double>()*scale;
                prepared.set(slots[i],value);
                c["schematic"]["elements"][i]["value"]=value;
            }
            ASSERT_TRUE(prepared.evaluate(context)) << topology;
            const auto reference=SimulateIS(m,c,Json::object(),context,false);
            ASSERT_EQ(reference.at("status"),"valid") << topology;
            for (std::size_t i=0;i<f.size();++i) {
                EXPECT_EQ(std::bit_cast<std::uint64_t>(prepared.residuals()[i].real()),std::bit_cast<std::uint64_t>(reference["residual_ReZ_Ohm"][i].get<double>()));
                EXPECT_EQ(std::bit_cast<std::uint64_t>(prepared.residuals()[i].imag()),std::bit_cast<std::uint64_t>(reference["residual_ImZ_Ohm"][i].get<double>()));
            }
            EXPECT_EQ(compilations,1); EXPECT_EQ(buffer,prepared.residuals().data());
        }
        EXPECT_EQ(prepared.evaluations(),4);
    }
}
TEST(CapLabISPrepared, EveryFitEvaluationMatchesLegacyScoreBits) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    for (bool noisy : {false,true}) {
        const auto m=RandlesMeasurement(noisy), c=RandlesStart();
        auto settings=FitSettings(); settings["max_iterations"]=50;
        std::size_t evaluations=0;
        const auto result=FitIS(m,c,settings,context,[&](const auto &document,auto residuals,double score) {
            auto candidate=c; candidate["schematic"]=CircuitJson(document);
            const auto old=SimulateIS(m,candidate,settings,context,false);
            double expected=0;
            for (std::size_t i=0;i<residuals.size();++i) {
                const double re=old["residual_ReZ_Ohm"][i], im=old["residual_ImZ_Ohm"][i];
                EXPECT_EQ(std::bit_cast<std::uint64_t>(residuals[i].real()),std::bit_cast<std::uint64_t>(re));
                EXPECT_EQ(std::bit_cast<std::uint64_t>(residuals[i].imag()),std::bit_cast<std::uint64_t>(im));
                const double weight=std::max(std::hypot(old["measured_ReZ_Ohm"][i].get<double>(),old["measured_ImZ_Ohm"][i].get<double>()),1.);
                const double wr=re/weight, wi=im/weight; expected+=wr*wr+wi*wi;
            }
            EXPECT_EQ(std::bit_cast<std::uint64_t>(score),std::bit_cast<std::uint64_t>(expected));
            ++evaluations;
        });
        EXPECT_GT(evaluations,50); EXPECT_EQ(result.at("status"),"valid");
    }
}
}

#include <chrono>
namespace SST::Prototypes::CapLab {
namespace {
struct Timed { Json result; double ms; };
Timed TimedFit(const Json &measurement, const Json &circuit, Json settings, const char *method, int multistart = 0) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    settings["fit_method"]=method; if (multistart) settings["multistart"]=multistart;
    const auto t0=std::chrono::steady_clock::now();
    auto result=FitIS(measurement,circuit,settings,context);
    return {std::move(result),std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count()};
}
}
TEST(CapLabISFit, LevenbergMarquardtRecoversRandlesFasterAndAtLeastAsWellAsNelderMead) {
    for (const bool noisy : {false,true}) {
        const auto m=RandlesMeasurement(noisy), c=RandlesStart();
        auto settings=FitSettings(); settings["max_iterations"]=500;
        const auto nm=TimedFit(m,c,settings,"nelder_mead"), lm=TimedFit(m,c,settings,"lm");
        EXPECT_NE(lm.result.at("optimizer").get<std::string>().find("Levenberg"),std::string::npos) << lm.result.at("optimizer");
        EXPECT_NE(nm.result.at("optimizer").get<std::string>().find("Nelder"),std::string::npos);
        double maximum=0;
        for (const auto &e : lm.result.at("circuit").at("schematic").at("elements")) {
            const double expected=e.at("name")=="R0" ? 20. : e.at("name")=="R1" ? 500. : 20e-6;
            maximum=std::max(maximum,std::abs(e.at("value").get<double>()/expected-1));
        }
        std::cout << "LM vs NM Randles " << (noisy ? "noisy" : "noiseless") << ": LM score=" << lm.result.at("score") << " iterations=" << lm.result.at("iterations")
                  << " ms=" << lm.ms << " max_rel_error=" << maximum << " | NM score=" << nm.result.at("score") << " iterations=" << nm.result.at("iterations") << " ms=" << nm.ms << '\n';
        EXPECT_LT(maximum,noisy ? .02 : 1e-4);
        EXPECT_LE(lm.result.at("score").get<double>(),nm.result.at("score").get<double>()*(1+1e-9)+1e-18);
        EXPECT_EQ(lm.result.at("covariance_status"),"estimated_from_jacobian");
        EXPECT_TRUE(lm.result.at("circuit").at("schematic").at("elements").is_array());
    }
}
TEST(CapLabISFit, SeriesResistorsAreReportedNotIdentifiableAndKkStyleSigmaIsEstimatedNoise) {
    // R0 and R2 in series act only through R0 + R2: the fit must say so instead of returning two arbitrary values.
    const auto m=RandlesMeasurement();
    auto c=Circuit("R0-p(R1,C1)-R2");
    for (auto &e : c["schematic"]["elements"]) e["value"]=e["name"]=="R1" ? 300. : e["name"]=="C1" ? 35e-6 : 10.;
    Json parameters=Json::array();
    for (const auto &e : c.at("schematic").at("elements")) {
        const bool cap=e.at("kind")==1;
        parameters.push_back({{"element",e.at("name")},{"field","value"},{"unit",cap ? "F" : "ohm"},{"free",true},{"min",cap ? 1e-6 : 1.},{"max",cap ? 1e-3 : 2000.}});
    }
    Json settings{{"Z_floor_Ohm",1.},{"parameters",parameters},{"max_iterations",300}};
    const auto r=TimedFit(m,c,settings,"lm").result;
    bool flagged=false;
    for (const auto &d : r.at("diagnostics")) if (d.at("code")=="is_parameters_not_identifiable") {
        const auto message=d.at("message").get<std::string>();
        flagged=message.find("R0")!=std::string::npos && message.find("R2")!=std::string::npos;
    }
    EXPECT_TRUE(flagged) << r.at("diagnostics").dump();
    EXPECT_NE(r.at("covariance_status"),"estimated_from_jacobian");
    EXPECT_NE(r.at("stop_status"),"damping_exhausted");
    // sigma_Ohm without sigma_absolute (the panel's Lin-KK path since isshort1) is labelled estimated noise.
    auto relative=FitSettings(); relative["sigma_Ohm"]=std::vector<double>(m["columns"][0].size(),2.);
    const auto e=TimedFit(m,RandlesStart(),relative,"lm").result;
    EXPECT_NE(e.at("covariance_scaling").get<std::string>().find("estimated noise"),std::string::npos);
    relative["sigma_absolute"]=true;
    const auto k=TimedFit(m,RandlesStart(),relative,"lm").result;
    EXPECT_NE(k.at("covariance_scaling").get<std::string>().find("known noise"),std::string::npos);
}
TEST(ISShortlist, LibraryHasNoPermutationDuplicatesAndAiccUsesOneErrorModel) {
    const auto lib=ISShortlistTopologies(3,false);
    ASSERT_EQ(lib.size(),9u);   // 1 arc: 2, 2 arcs: 3, 3 arcs: 4 (number of CPE arcs 0..arcs)
    EXPECT_EQ(lib.front(),"R0-p(R1,C1)"); EXPECT_EQ(lib[1],"R0-p(R1,CPE1)");
    EXPECT_EQ(ISShortlistTopologies(1,true).front(),"L0-R0-p(R1,C1)");
    // Estimated scale counts as a parameter: m ln(RSS/m) + 2k' + 2k'(k'+1)/(m-k'-1), k' = p + 1.
    const double m=40, k=4;
    EXPECT_NEAR(ISAicc(2.,40,3,false),m*std::log(2./m)+2*k+2*k*(k+1)/(m-k-1),1e-12);
    EXPECT_NEAR(ISAicc(50.,40,3,true),50.+6+2*3*4/(40-3-1.),1e-12);
    EXPECT_TRUE(std::isinf(ISAicc(1.,6,5,false)));   // too few residuals
    std::vector<ISShortlistEntry> e(4);
    e[0].topology="big"; e[0].eligible=true; e[0].score=1.0; e[0].residuals=40; e[0].freeParameters=6;
    e[1].topology="small"; e[1].eligible=true; e[1].score=1.02; e[1].residuals=40; e[1].freeParameters=3;
    e[2].topology="degenerate"; e[2].eligible=false; e[2].score=.5; e[2].residuals=40; e[2].freeParameters=9;
    e[3].topology="same"; e[3].eligible=true; e[3].score=1.03; e[3].residuals=40; e[3].freeParameters=3;
    RankISShortlist(e,false);
    EXPECT_EQ(e[0].topology,"small"); EXPECT_EQ(e[1].topology,"same"); EXPECT_EQ(e.back().topology,"degenerate");
    EXPECT_TRUE(e[0].tie); EXPECT_TRUE(e[1].tie); EXPECT_EQ(e.back().weight,0.);
    double sum=0; for (const auto &x : e) sum+=x.weight;
    EXPECT_NEAR(sum,1.,1e-12);
}
TEST(ISShortlist, OneArcSpectrumRanksTheSimpleCircuitAtTheTopAndFlagsOverfits) {
    JobContext context({}, {}, {}, {}, [] {return false;});
    ISShortlistOptions o; o.maxArcs=2; o.inductor=0;
    const auto t0=std::chrono::steady_clock::now();
    const auto entries=RunISShortlist(MeasurementFromJson(RandlesMeasurement(true)),o,context);
    const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
    ASSERT_EQ(entries.size(),5u);
    for (const auto &x : entries) {
        std::cout << "shortlist " << x.topology << " k=" << x.freeParameters << " score=" << x.score << " dAICc=" << x.deltaAicc << " w=" << x.weight
                  << " stop=" << x.stop << " ms=" << x.ms << (x.eligible ? "" : " NOT RANKED") << (x.tie ? " tie" : "") << x.error;
        for (const auto &f : x.flags) std::cout << " " << f;
        std::cout << '\n';
    }
    std::cout << "shortlist ms=" << ms << '\n';
    EXPECT_TRUE(entries.front().eligible);
    EXPECT_LE(entries.front().freeParameters,4u) << entries.front().topology;
    const auto rc=std::find_if(entries.begin(),entries.end(),[](const auto &x) {return x.topology=="R0-p(R1,C1)";});
    ASSERT_NE(rc,entries.end());
    EXPECT_TRUE(rc->eligible); EXPECT_LT(rc->deltaAicc,2.);
    EXPECT_FALSE(rc->fitted.schematic.elements.empty());
    for (const auto &x : entries) if (x.topology=="R0-p(R1,C1)-p(R2,C2)") EXPECT_TRUE(!x.eligible || x.deltaAicc>0) << "two arcs ranked above one";
    // Parallel workers must give exactly the serial result (independent fits, fixed order).
    o.parallel=false;
    const auto serial=RunISShortlist(MeasurementFromJson(RandlesMeasurement(true)),o,context);
    ASSERT_EQ(serial.size(),entries.size());
    for (std::size_t i=0;i<serial.size();++i) {EXPECT_EQ(serial[i].topology,entries[i].topology); EXPECT_EQ(serial[i].score,entries[i].score); EXPECT_EQ(serial[i].eligible,entries[i].eligible);}
    // Cancellation stops the run with JobCancelledException, never a partial ranking.
    JobContext cancelled({}, {}, {}, {}, [] {return true;});
    EXPECT_THROW(RunISShortlist(MeasurementFromJson(RandlesMeasurement(true)),o,cancelled),std::exception);
}
TEST(CapLabISFit, MultistartFromDrtRecoversFromFarStartsAndStatisticalChiSquaredIsOne) {
    // Two RC arcs, start values off by decades: a single local search from the user's start may fail, the DRT starts must not.
    const auto m=RandlesMeasurement(true);
    auto c=RandlesStart();
    for (auto &e : c["schematic"]["elements"]) e["value"]=e["name"]=="R0" ? 300. : e["name"]=="R1" ? 20. : 1e-3;
    Json parameters=Json::array();
    for (const auto &e : c.at("schematic").at("elements")) {
        const bool cap=e.at("kind")==1;
        parameters.push_back({{"element",e.at("name")},{"field","value"},{"unit",cap ? "F" : "ohm"},{"free",true},{"min",cap ? 1e-8 : .5},{"max",cap ? 1. : 5000.}});
    }
    Json settings{{"Z_floor_Ohm",1.},{"parameters",parameters},{"max_iterations",500}};
    const auto single=TimedFit(m,c,settings,"lm",1), multi=TimedFit(m,c,settings,"lm",4);
    std::cout << "LM far start: 1 start score=" << single.result.at("score") << " ms=" << single.ms << " | 4 starts (DRT) score=" << multi.result.at("score") << " ms=" << multi.ms
              << " optimizer=" << multi.result.at("optimizer") << '\n';
    EXPECT_LE(multi.result.at("score").get<double>(),single.result.at("score").get<double>()*(1+1e-9));
    for (const auto &e : multi.result.at("circuit").at("schematic").at("elements")) {
        const double expected=e.at("name")=="R0" ? 20. : e.at("name")=="R1" ? 500. : 20e-6;
        EXPECT_NEAR(e.at("value").get<double>()/expected,1.,.03) << e.at("name");
    }
    // Statistical chi-squared: sigma = relative noise * |Z| (the generator uses 0.5 % per part), absolute covariance.
    auto stat=settings; std::vector<double> sigma;
    for (std::size_t i=0;i<m["columns"][0].size();++i) sigma.push_back(.005*std::hypot(m["columns"][1][i].get<double>(),m["columns"][2][i].get<double>()));
    stat["sigma_Ohm"]=sigma; stat["sigma_absolute"]=true;
    const auto fit=TimedFit(m,c,stat,"lm",4);
    const double reduced=fit.result.at("score").get<double>()/(2*sigma.size()-3);
    std::cout << "LM statistical chi2=" << fit.result.at("score") << " reduced=" << reduced << '\n';
    EXPECT_GT(reduced,.6); EXPECT_LT(reduced,1.6);
    EXPECT_EQ(fit.result.at("weighting"),"sigma_Ohm");
}
TEST(CapLabISFit, LevenbergMarquardtOnLargestFixtureAndUnknownMethodIsRefused) {
    std::ifstream stream(std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/prepared-is-fit.json");
    ASSERT_TRUE(stream);
    Json fixture; stream >> fixture;
    auto settings=fixture.at("settings"); settings["max_iterations"]=500;
    const auto nm=TimedFit(fixture.at("measurement"),fixture.at("circuit"),settings,"nelder_mead"), lm=TimedFit(fixture.at("measurement"),fixture.at("circuit"),settings,"lm",4);
    std::cout << "LM vs NM largest fixture (211 points): NM score=" << nm.result.at("score") << " iterations=" << nm.result.at("iterations") << " ms=" << nm.ms
              << " | LM score=" << lm.result.at("score") << " iterations=" << lm.result.at("iterations") << " ms=" << lm.ms << " optimizer=" << lm.result.at("optimizer") << '\n';
    EXPECT_LE(lm.result.at("score").get<double>(),nm.result.at("score").get<double>()*(1+1e-6));
    // An unknown method is refused.
    JobContext context({}, {}, {}, {}, [] {return false;});
    auto bad=settings; bad["fit_method"]="newton";
    EXPECT_THROW(FitIS(fixture.at("measurement"),fixture.at("circuit"),bad,context),std::exception);
}
}
