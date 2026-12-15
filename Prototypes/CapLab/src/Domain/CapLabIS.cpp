#include "Domain/CapLabIS.hpp"
#include "Domain/PreparedISModel.hpp"
#include "AnalysisRunner.h"
#include <sst/physics/impedance.hpp>
#include <complex>
#include <sst/math/nelder_mead.hpp>
#include "Domain/ISLevenbergMarquardt.hpp"
#include "Domain/ISIdentifiability.hpp"
#include "Domain/ISStarts.hpp"
#include "Domain/ISSpectrum.hpp"

namespace SST::Prototypes::CapLab {
void EditCircuit(Project &p, const CircuitEdit &edit) {
    if(edit.action==CircuitEditAction::Create) {
        if(!edit.schematic || !edit.name)throw std::runtime_error("Missing circuit schematic/name");
        (void)CircuitDocument(*edit.schematic);
        pl::Id sample;
        if(edit.sample_id)sample=*edit.sample_id;
        else {
            if(edit.sample_name.find_first_not_of(" \t\r\n")==std::string::npos)throw std::runtime_error("Sample name is required");
            sample=p.engine->reserveId();
            auto change=p.engine->change("Create circuit sample",{{sample,p.engine->root(),edit.sample_name,0,pl::Workbook{}}});
            change.apply(*p.engine);p.samples.push_back({sample,edit.sample_name,std::nullopt});
        }
        CircuitRecord record;record.id=p.engine->reserveId();record.sample_id=sample;record.name=*edit.name;record.schematic=*edit.schematic;
        record.fields([&](const char* key,const auto&){record.include(key);});p.circuits.push_back(std::move(record));
    } else {
        const auto it=std::find_if(p.circuits.begin(),p.circuits.end(),[&](const auto& c){return c.id==edit.circuit_id;});
        if(it==p.circuits.end())throw std::runtime_error("Missing circuit");
        if(edit.action==CircuitEditAction::Delete)p.circuits.erase(it);
        else if(edit.action==CircuitEditAction::Replace) {
            if(!edit.schematic)throw std::runtime_error("Missing circuit schematic");
            (void)CircuitDocument(*edit.schematic);it->schematic=*edit.schematic;
            if(edit.name)it->name=*edit.name;
        } else throw std::runtime_error("Unknown circuit edit");
    }
    Validate(p);
}

namespace {
const char *Code(circuitcore::DiagnosticCode code) {
    using D=circuitcore::DiagnosticCode;
    switch (code) {
    case D::FloatingNode: return "floating_node";
    case D::DisconnectedSubnetwork: return "disconnected_subnetwork";
    case D::NoPathToGround: return "no_path_to_ground";
    case D::ConflictingVoltageSources: return "conflicting_voltage_sources";
    case D::SingularSystemMatrix: return "singular_matrix";
    case D::IllConditionedSystemMatrix: return "ill_conditioned_matrix";
    case D::NonFiniteValueEncountered: return "nonfinite_value";
    case D::NewtonNonConvergence: return "newton_nonconvergence";
    case D::InvalidParameterValue: return "invalid_parameter";
    case D::InvalidTemperature: return "invalid_temperature";
    case D::InvalidDeviceTopology: return "invalid_topology";
    case D::MinimumTimeStepExceeded: return "minimum_time_step";
    case D::UnknownDeviceType: return "unknown_device";
    default: return "circuit_error";
    }
}
double Condition(const AnalysisMeasurementData &m, const AnalysisSettings &s, const char *key, bool positive) {
    const auto value=m.metadata.physicalValue(key);
    const double v=value?std::get<double>(*value):(std::string_view(key)=="temperature_K"?s.temperature_K:s.bias_V).value();
    if (!std::isfinite(v) || (positive && v<=0)) throw std::runtime_error(std::string("Invalid/missing ")+key);
    return v;
}
const std::vector<double>& ISColumn(const AnalysisMeasurementData &m, const char *name, const char *unit) {
    const auto &names=m.metadata.names;
    const auto it=std::find(names.begin(),names.end(),name);
    if (it==names.end()) throw std::runtime_error(std::string("Missing IS column ")+name);
    const auto i=std::distance(names.begin(),it);
    if (m.metadata.units.at(i)!=unit) throw std::runtime_error("Invalid IS SI units");
    return *m.columns.at(i);
}
std::vector<double> ModelFrequencies(const AnalysisSettings &settings) {
    if (settings.contains("frequency_Hz")==settings.contains("frequency_sweep"))
        throw std::runtime_error("Specify frequency_Hz or frequency_sweep, exclusively");
    if (settings.contains("frequency_Hz")) {
        const auto &f=settings.frequency_Hz;
        if (f.empty() || f.size()>1201) throw std::runtime_error("IS requires 1..1201 frequencies");
        return f;
    }
    const auto &s=settings.frequency_sweep;
    const double start=s.start_Hz, stop=s.stop_Hz, density=s.points_per_decade;
    if (!std::isfinite(start) || !std::isfinite(stop) || !std::isfinite(density) ||
        start<=0 || stop<start || density<1 || density!=std::floor(density))
        throw std::runtime_error("Invalid logarithmic frequency sweep");
    const double intervals=(std::log10(stop)-std::log10(start))*density;
    // Keep exact decade endpoints from gaining a point through floating-point roundoff.
    const double count=std::abs(intervals-std::round(intervals))<1e-10 ? std::round(intervals) : std::ceil(intervals);
    if (!std::isfinite(count) || count>1200) throw std::runtime_error("IS requires 1..1201 frequencies");
    std::vector<double> f{start};
    for (int i=1;i<count;++i) f.push_back(std::pow(10.,std::log10(start)+i/density));
    if (stop>start) f.push_back(stop);
    return f;
}
AnalysisCurveData ISCurve(const std::string &kind, const std::string &name, const std::vector<double> &f,
    const std::vector<double> &real, const std::vector<double> &imaginary, bool model) {
    AnalysisCurveData curve;curve.name=name;curve.fit=model;
    const double nan=std::numeric_limits<double>::quiet_NaN();
    for (std::size_t i=0;i<f.size();++i) {
        const auto &re=real.at(i), &im=imaginary.at(i);
        curve.x.push_back(kind=="Nyquist" ? (std::isnan(re)?nan:re) : f[i]);
        if (std::isnan(re) || std::isnan(im)) {curve.y.push_back(nan); continue;}
        const std::complex<double> z{re,im};
        const double omega=2*std::acos(-1.)*f[i];
        const auto admittance=sst::physics::reciprocalImmittance(z);
        curve.y.push_back(kind=="Nyquist" ? -z.imag() : kind=="Bode magnitude" ? std::abs(z) :
            kind=="Bode phase" ? std::arg(z)*180/std::acos(-1.) : kind=="C-f" ? admittance.imag()/omega : admittance.real()/omega);
    }
    return curve;
}
}
static AnalysisResult SimulateISResult(const AnalysisMeasurementData &m, const CircuitRecord &c, const AnalysisSettings &settings, JobContext &context, bool plots, const PreparedISModel *prepared) {
    using namespace circuitcore;
    using namespace sst::physics;
    const bool measuredGrid=!m.empty();
    if (measuredGrid && (m.metadata.kind!="FrequencySweep" || m.metadata.sample_id!=c.sample_id)) throw std::runtime_error("Circuit requires a same-sample FrequencySweep");
    if (measuredGrid && (settings.contains("frequency_Hz") || settings.contains("frequency_sweep")))
        throw std::runtime_error("Measured grid cannot be combined with an explicit grid");
    const double temperature=Condition(m,settings,"temperature_K",true), bias=Condition(m,settings,"bias_V",false);
    auto column=[&](const char *name,const char *unit) {return ISColumn(m,name,unit);};
    const auto f=measuredGrid ? column("f","Hz") : ModelFrequencies(settings);
    if (f.empty() || f.size()>1201 || (measuredGrid && f.size()!=m.rowIds->size())) throw std::runtime_error("IS requires 1..1201 frequencies");
    std::set<double> unique;
    for (double v : f) if (!std::isfinite(v) || v<=0 || !unique.insert(v).second) throw std::runtime_error("Invalid/duplicate IS frequency");
    const std::string variant=measuredGrid ? m.metadata.variant : "";
    std::vector<double> a,b;
    if (variant=="ReZ_ImZ") {a=column("ReZ","Ohm"); b=column("ImZ","Ohm");}
    else if (variant=="C_G" || variant=="Cp_Rp") {a=column("C","F"); b=variant=="C_G" ? column("G","S") : column("Rp","Ohm");}
    else if (measuredGrid) throw std::runtime_error("Unsupported IS variant");
    if (measuredGrid && (a.size()!=f.size() || b.size()!=f.size())) throw std::runtime_error("Unequal IS columns");
    AnalysisResult output;
    output.circuitData.circuit=std::make_shared<const CircuitRecord>(c);
    if(measuredGrid)output.inputs.push_back(m);
    auto &out=output.record;
    out.type="Circuit";out.model="CircuitCore-AC";out.kernel_version=1;out.sample_id=c.sample_id;
    out.settings=settings;out.temperature_K=temperature;out.bias_V=bias;
    out.frequency_Hz=std::make_shared<const std::vector<double>>(f);
    out.grid_source=measuredGrid?"measurement":"model";
    if(measuredGrid)out.row_ids=*m.rowIds;
    out.status=out.computed_status="valid";
    out.source="CircuitCore-UI compileDocument; CircuitCore AC linearization; PFS pp.94-96 Y=G+j*omega*C";
    out.present={"type","model","kernel_version","sample_id","settings","temperature_K","bias_V","frequency_Hz","grid_source","row_ids","diagnostics","status","computed_status","source",
        "measured_ReZ_Ohm","measured_ImZ_Ohm","model_ReZ_Ohm","model_ImZ_Ohm","residual_ReZ_Ohm","residual_ImZ_Ohm"};
    std::vector<double> measuredRe,measuredIm,modelRe,modelIm,residualRe,residualIm;
    const double missing=std::numeric_limits<double>::quiet_NaN();
    auto diagnostic=[&](const char *code,const std::string &message,std::optional<pl::Id> row={}) {
        out.diagnostics.emplace_back(MakeAnalysisDiagnostic(code,message,"error",row));
        out.status=out.computed_status="invalid";
    };
    // The registry must outlive the compiled circuit. The virtual source applies
    // the measured bias and supplies a unit AC voltage; it is never persisted.
    if (!prepared) {
    auto registry=DeviceRegistry::createWithBuiltinDevices();
    auto built=ccui::compileDocument(CircuitDocument(c.schematic),true);
    DiagnosticSink sink;
    auto compiled=Simulator::compile(built.definition,registry,sink);
    for (const auto &d : sink.entries()) {
        out.diagnostics.emplace_back(MakeAnalysisDiagnostic(Code(d.code),d.message,d.severity==DiagnosticSeverity::Error?"error":"warning"));
    }
    if (sink.hasErrors()) out.status=out.computed_status="invalid";
    auto parameters=compiled.defaultParameters();
    parameters.set(built.portSource,SourceParameters::DcValue,bias);
    parameters.set(built.portSource,SourceParameters::AcMagnitude,1.);
    auto state=compiled.createInitialState(parameters);
    SimulationEnvironment env; env.temperatureK=temperature;
    AcSweepOptions options; options.observations.observeDeviceCurrent(built.portSource);
    for (std::size_t i=0;i<f.size();++i) {
        context.ThrowIfCancellationRequested();
        const std::optional<pl::Id> row=measuredGrid ? std::optional(m.rowIds->at(i)) : std::nullopt;
        std::optional<std::complex<double>> measured,model;
        if (measuredGrid) try {
            measured=variant=="ReZ_ImZ" ? std::complex<double>{a[i],b[i]} :
                reciprocalImmittance(parallelAdmittance(f[i],a[i],variant=="C_G" ? b[i] : parallelConductance(b[i])));
            (void)reciprocalImmittance(*measured);
        } catch (const std::exception &e) { measured.reset(); diagnostic("invalid_measurement",e.what(),row); }
        options.frequenciesHz={f[i]};
        AcSweepResult result;
        if (!sink.hasErrors()) result=Simulator::acSweep(compiled,parameters,env,state,options);
        for (const auto &d : result.diagnostics) {
            out.diagnostics.emplace_back(MakeAnalysisDiagnostic(Code(d.code),d.message,d.severity==DiagnosticSeverity::Error?"error":"warning",row));
        }
        if (!result.points.empty() && isUsableResult(result.points[0].status) && !result.points[0].deviceCurrents.empty()) {
            try { model=reciprocalImmittance(-result.points[0].deviceCurrents[0]); }
            catch (const std::exception &e) { diagnostic("invalid_model",e.what(),row); }
        }
        if (!model) diagnostic("unusable_point","CircuitCore failed AC at requested frequency",row);
        auto append=[&](std::vector<double>& values,std::optional<double> v) {values.push_back(v.value_or(missing));};
        if (measuredGrid) {
            append(measuredRe,measured ? std::optional(measured->real()) : std::nullopt);
            append(measuredIm,measured ? std::optional(measured->imag()) : std::nullopt);
        }
        append(modelRe,model ? std::optional(model->real()) : std::nullopt);
        append(modelIm,model ? std::optional(model->imag()) : std::nullopt);
        if (measuredGrid) {
            append(residualRe,measured && model ? std::optional(model->real()-measured->real()) : std::nullopt);
            append(residualIm,measured && model ? std::optional(model->imag()-measured->imag()) : std::nullopt);
        }
        context.SetProgress(float(i+1)/f.size(),1);
    }
    } else {
        for (const auto &entry : prepared->diagnostics()) {
            const auto &d=entry.value;
            out.diagnostics.emplace_back(MakeAnalysisDiagnostic(Code(d.code),d.message,d.severity==DiagnosticSeverity::Error?"error":"warning",entry.row?std::optional(m.rowIds->at(*entry.row)):std::nullopt));
        }
        for (std::size_t i=0;i<f.size();++i) {
            const auto measured=prepared->measured()[i], model=prepared->model()[i], residual=prepared->residuals()[i];
            measuredRe.push_back(measured.real()); measuredIm.push_back(measured.imag());
            modelRe.push_back(model.real()); modelIm.push_back(model.imag());
            residualRe.push_back(residual.real()); residualIm.push_back(residual.imag());
        }
    }
    if (plots) for (const auto &kind : {"Nyquist","Bode magnitude","Bode phase","C-f","G/omega-f","ReZ residual","ImZ residual"}) {
        const std::string k=kind;
        if (!measuredGrid && k.ends_with("residual")) continue;
        AnalysisPlotData plot;plot.name=k;plot.xLabel=k=="Nyquist" ? "Re Z (Ohm)" : "Frequency (Hz)";
        plot.yLabel=k=="Nyquist" ? "-Im Z (Ohm)" : k=="Bode magnitude" ? "|Z| (Ohm)" : k=="Bode phase" ? "Phase (deg)" :
            k=="C-f" ? "Capacitance (F)" : k=="G/omega-f" ? "G/omega (F)" : "model - measurement (Ohm)";
        plot.logX=k!="Nyquist";plot.equalAspect=k=="Nyquist";
        const bool residual=k=="ReZ residual" || k=="ImZ residual";
        if (residual && measuredGrid) {
            AnalysisCurveData curve;curve.name="residual";curve.x=f;
            curve.y=k=="ReZ residual"?residualRe:residualIm;
            plot.curves.push_back(std::move(curve));
        } else if (!residual) for (const std::string prefix : {"measured","model"}) {
            if (prefix=="measured" && !measuredGrid) continue;
            plot.curves.push_back(ISCurve(k,prefix,f,prefix=="model"?modelRe:measuredRe,prefix=="model"?modelIm:measuredIm,prefix=="model"));
        }
        output.plots.push_back(std::move(plot));
    }
    out.measured_ReZ_Ohm=std::make_shared<const std::vector<double>>(std::move(measuredRe));
    out.measured_ImZ_Ohm=std::make_shared<const std::vector<double>>(std::move(measuredIm));
    out.model_ReZ_Ohm=std::make_shared<const std::vector<double>>(std::move(modelRe));
    out.model_ImZ_Ohm=std::make_shared<const std::vector<double>>(std::move(modelIm));
    out.residual_ReZ_Ohm=std::make_shared<const std::vector<double>>(std::move(residualRe));
    out.residual_ImZ_Ohm=std::make_shared<const std::vector<double>>(std::move(residualIm));
    context.ThrowIfCancellationRequested(); return output;
}
AnalysisResult SimulateIS(const AnalysisMeasurementData &m, const CircuitRecord &c, const AnalysisSettings &settings, JobContext &context, bool plots) {
    return SimulateISResult(m,c,settings,context,plots,nullptr);
}
void OverlayISMeasurement(AnalysisResult &result, const AnalysisMeasurementData &m) {
    auto &out=result.record;
    if (m.metadata.sample_id!=out.sample_id) throw std::runtime_error("Overlay requires the same sample");
    const auto f=ISColumn(m,"f","Hz");
    const std::string variant=m.metadata.variant;
    const auto a=ISColumn(m,variant=="ReZ_ImZ" ? "ReZ" : "C",variant=="ReZ_ImZ" ? "Ohm" : "F");
    const auto b=ISColumn(m,variant=="ReZ_ImZ" ? "ImZ" : variant=="C_G" ? "G" : "Rp",variant=="C_G" ? "S" : "Ohm");
    if (a.size()!=f.size() || b.size()!=f.size()) throw std::runtime_error("Unequal overlay columns");
    std::vector<double> re,im;
    for (std::size_t i=0;i<f.size();++i) {
        try {
            if (!std::isfinite(f[i]) || f[i]<=0) throw std::runtime_error("Invalid overlay frequency");
            const auto z=variant=="ReZ_ImZ" ? std::complex<double>{a[i],b[i]} :
                sst::physics::reciprocalImmittance(sst::physics::parallelAdmittance(f[i],a[i],variant=="C_G" ? b[i] : sst::physics::parallelConductance(b[i])));
            (void)sst::physics::reciprocalImmittance(z);
            re.push_back(z.real()); im.push_back(z.imag());
        } catch (const std::exception &e) {
            re.push_back(std::numeric_limits<double>::quiet_NaN()); im.push_back(std::numeric_limits<double>::quiet_NaN());
            out.diagnostics.emplace_back(MakeAnalysisDiagnostic("invalid_overlay",e.what(),"warning",m.rowIds->at(i),m.metadata.id));
        }
    }
    for (std::size_t i=0;i<5;++i) {
        auto curve=ISCurve(result.plots[i].name,"measured / "+std::to_string(m.metadata.id)+" / T="+PhysicalText(m.metadata.temperature_K)+" K / bias="+PhysicalText(m.metadata.bias_V)+" V",f,re,im,false);
        curve.temperature_K=m.metadata.temperature_K;
        result.plots[i].curves.push_back(std::move(curve));
    }
    result.inputs.push_back(m);
}
}
namespace SST::Prototypes::CapLab {
AnalysisResult FitIS(const AnalysisMeasurementData &measurement, const CircuitRecord &circuit, const AnalysisSettings &settings, JobContext &context, const ISEvaluationObserver &observer) {
    context.ThrowIfCancellationRequested();
    auto m=measurement;
    const double floor=settings.Z_floor_Ohm;
    const int limit=(settings.contains("max_iterations")?settings.max_iterations:500);
    const double tolerance=(settings.contains("score_tolerance")?settings.score_tolerance:1e-12);
    const std::string method=settings.contains("fit_method") ? settings.fit_method : "nelder_mead";
    const int multistart=settings.contains("multistart") ? settings.multistart : 0;
    const bool sigmaAbsolute=settings.contains("sigma_absolute") && settings.sigma_absolute;
    if ((method!="nelder_mead" && method!="lm") || multistart<0 || multistart>8) throw std::runtime_error("Invalid fit_method or multistart");
    if (!std::isfinite(floor) || floor<=0 || limit<1 || limit>10000 || !std::isfinite(tolerance) || tolerance<0)
        throw std::runtime_error("Invalid floor, iteration limit or score tolerance");
    const double lower=(settings.contains("frequency_min_Hz")?settings.frequency_min_Hz:0.), upper=(settings.contains("frequency_max_Hz")?settings.frequency_max_Hz:std::numeric_limits<double>::max());
    if (!std::isfinite(lower) || !std::isfinite(upper) || lower<0 || upper<lower) throw std::runtime_error("Invalid frequency range");
    const auto names=m.metadata.names;
    const auto fi=std::find(names.begin(),names.end(),"f");
    if (fi==names.end()) throw std::runtime_error("Missing frequency column");
    const auto &frequencies=*m.columns.at(std::distance(names.begin(),fi));
    std::set<double> unique;
    for (double f:frequencies) if (!std::isfinite(f) || f<=0 || !unique.insert(f).second) throw std::runtime_error("Invalid/duplicate IS frequency");
    std::vector<double> sigma;
    if (settings.contains("sigma_Ohm")) {
        sigma=settings.sigma_Ohm;
        if (sigma.size()!=frequencies.size()) throw std::runtime_error("sigma_Ohm must match measurement rows");
        for (double s : sigma) if (!std::isfinite(s) || s<=0) throw std::runtime_error("Invalid sigma_Ohm");
    }
    std::vector<double> selectedSigma;
    std::vector<std::vector<double>> columns(names.size());std::vector<pl::Id> selectedRows;
    for(std::size_t i=0;i<frequencies.size();++i)if(frequencies[i]>=lower && frequencies[i]<=upper) {
        for(std::size_t j=0;j<columns.size();++j)columns[j].push_back(measurement.columns[j]->at(i));
        selectedRows.push_back(measurement.rowIds->at(i));if(!sigma.empty())selectedSigma.push_back(sigma[i]);
    }
    m.columns.clear();for(auto &c:columns)m.columns.push_back(std::make_shared<const std::vector<double>>(std::move(c)));
    m.rowIds=std::make_shared<const std::vector<pl::Id>>(std::move(selectedRows));
    const auto& schematic=circuit.schematic;
    const auto document=CircuitDocument(schematic);
    for (const auto &e : document.elements) if (e.kind==ccui::Kind::V || e.kind==ccui::Kind::I)
        throw std::runtime_error("IS fit supports R/C/L/CPE/W and SPICE PN/Schottky; independent sources are unsupported");
    std::vector<sst::math::FitParam> parameters;
    std::vector<std::size_t> elements;
    std::vector<std::string> fields;
    std::vector<double> scales;
    std::set<std::pair<std::string,std::string>> seen;
    bool hasFree=false;
    auto specs=settings.parameters;
    for (auto &spec : specs) {
        const std::string name=spec.element, field=spec.field, unit=spec.unit;
        const auto it=std::find_if(document.elements.begin(),document.elements.end(),[&](const auto &e) {return e.name==name;});
        if (it==document.elements.end() || !seen.emplace(name,field).second) throw std::runtime_error("Missing/duplicate parameter");
        const auto index=std::distance(document.elements.begin(),it);
        const bool diode=it->kind==ccui::Kind::PN || it->kind==ccui::Kind::Schottky;
        std::string expected;
        if (field=="value") expected=ccui::unit(it->kind);
        else if (field=="secondary" && (diode || it->kind==ccui::Kind::CPE)) expected="1";
        else if (diode && CircuitParameterUnits().contains(field)) expected=CircuitParameterUnits().at(field);
        else throw std::runtime_error("Unsupported circuit parameter field");
        if (unit!=expected) throw std::runtime_error("Invalid fit parameter unit");
        const double start=CircuitParameter(circuit.schematic.elements.at(index),field), lo=spec.min, hi=spec.max;
        const bool free=spec.free;
        if (!std::isfinite(start) || !std::isfinite(lo) || !std::isfinite(hi) || lo>start || hi<start || lo>hi || (free && lo==hi))
            throw std::runtime_error("Invalid bounds/start");
        // Scale F/Ohm separately and shift zero starts so the initial simplex has a useful step.
        const double scale=start!=0 ? std::abs(start) : std::max(std::abs(lo),std::abs(hi));
        scales.push_back(scale>0 ? scale : 1.);
        const double offset=start==0 ? 1. : 0.;
        parameters.emplace_back(name+"."+field,start/scales.back()+offset,lo/scales.back()+offset,hi/scales.back()+offset,free);
        elements.push_back(index); fields.push_back(field); hasFree |= free;
        spec.start=start;spec.include("start");
    }
    if (!hasFree) throw std::runtime_error("No free parameters");
    auto candidate=[&](const std::vector<double> &values) {
        auto c=circuit;
        for (std::size_t i=0;i<values.size();++i) if (parameters[i].free) {
            const auto &spec=specs.at(i);
            const double value=(values[i]-(spec.start==0 ? 1. : 0.))*scales[i];
            CircuitParameter(c.schematic.elements[elements[i]],fields[i])=std::clamp(value,spec.min,spec.max);
            c.schematic.elements[elements[i]].include(fields[i]);c.schematic.elements[elements[i]].integerFields.erase(fields[i]);
        }
        return c;
    };
    // SST-CapLab Spec 4.3: modulus-weighted complex residual sum, not statistical chi-squared.
    std::vector<double> weights;
    JobContext evaluation({}, {}, {}, {}, [&] {return context.IsCancellationRequested();});
    if (m.metadata.kind!="FrequencySweep" || m.metadata.sample_id!=circuit.sample_id) throw std::runtime_error("Circuit requires a same-sample FrequencySweep");
    if (settings.contains("frequency_Hz") || settings.contains("frequency_sweep")) throw std::runtime_error("Measured grid cannot be combined with an explicit grid");
    const auto frequency=ISColumn(m,"f","Hz");
    if (frequency.empty() || frequency.size()>1201 || frequency.size()!=m.rowIds->size()) throw std::runtime_error("IS requires 1..1201 frequencies");
    const std::string variant=m.metadata.variant;
    if (variant!="ReZ_ImZ" && variant!="C_G" && variant!="Cp_Rp") throw std::runtime_error("Unsupported IS variant");
    const auto a=ISColumn(m,variant=="ReZ_ImZ" ? "ReZ" : "C",variant=="ReZ_ImZ" ? "Ohm" : "F");
    const auto b=ISColumn(m,variant=="ReZ_ImZ" ? "ImZ" : variant=="C_G" ? "G" : "Rp",variant=="C_G" ? "S" : "Ohm");
    if (a.size()!=frequency.size() || b.size()!=frequency.size()) throw std::runtime_error("Unequal IS columns");
    auto invalidInitial=[&] {
        const auto initial=SimulateIS(m,circuit,settings,evaluation,false);
        std::string detail="Invalid initial simulation/measurement: ";for(const auto& d:initial.record.diagnostics)detail+=AnalysisDiagnosticMessage(d)+"; ";throw std::runtime_error(detail);
    };
    std::vector<std::complex<double>> measured;
    for (std::size_t i=0;i<frequency.size();++i) {
        std::complex<double> z;
        try {
            z=variant=="ReZ_ImZ" ? std::complex<double>{a[i],b[i]} :
                sst::physics::reciprocalImmittance(sst::physics::parallelAdmittance(frequency[i],a[i],variant=="C_G" ? b[i] : sst::physics::parallelConductance(b[i])));
            (void)sst::physics::reciprocalImmittance(z);
        } catch (const std::exception &) {invalidInitial();}
        measured.push_back(z);
        weights.push_back(selectedSigma.empty() ? std::max(std::hypot(z.real(),z.imag()),floor) : selectedSigma[i]);
    }
    PreparedISModel prepared(document,frequency,std::move(measured),Condition(m,settings,"temperature_K",true),Condition(m,settings,"bias_V",false));
    std::vector<std::size_t> slots;
    std::vector<double> minimum,maximum,offsets;
    for (std::size_t i=0;i<specs.size();++i) {
        slots.push_back(prepared.bind(elements[i],fields[i]));
        minimum.push_back(specs[i].min); maximum.push_back(specs[i].max);
        offsets.push_back(specs[i].start==0 ? 1. : 0.);
    }
    bool evaluationValid=false;
    auto evaluate=[&] {
        evaluationValid=prepared.evaluate(evaluation);
        if (!evaluationValid) return std::numeric_limits<double>::infinity();
        double sum=0;
        const auto residuals=prepared.residuals();
        for (std::size_t i=0;i<weights.size();++i) {
            const double re=residuals[i].real()/weights[i], im=residuals[i].imag()/weights[i];
            sum+=re*re+im*im;
        }
        if (observer) observer(prepared.document(),residuals,sum);
        return sum;
    };
    const double initialScore=evaluate();
    if (!evaluationValid) invalidInitial();
    auto score=[&](const AnalysisRecord &r) {
        if (r.status!="valid") return std::numeric_limits<double>::infinity();
        double sum=0;
        for (std::size_t i=0;i<weights.size();++i) {
            const double re=AnalysisValues(r.residual_ReZ_Ohm).at(i)/weights[i], im=AnalysisValues(r.residual_ImZ_Ohm).at(i)/weights[i];
            sum+=re*re+im*im;
        }
        return sum;
    };
    int invalid=0, iterationsDone=0;
    std::string stop="max_iterations", optimizerName="SST-Math SANelderMead", lmNote;
    std::vector<std::string> lmAmbiguity;
    CircuitRecord fitted=circuit;
    bool lmUsed=false;
    auto fromPhysical=[&](const std::vector<double> &p) {
        auto c=circuit;
        for (std::size_t i=0;i<p.size();++i) if (parameters[i].free) {
            CircuitParameter(c.schematic.elements[elements[i]],fields[i])=std::clamp(p[i],specs[i].min,specs[i].max);
            c.schematic.elements[elements[i]].include(fields[i]);c.schematic.elements[elements[i]].integerFields.erase(fields[i]);
        }
        return c;
    };
    if (method=="lm") {
        // Coordinates: ln(p) for positive parameters (R, C, L, Q span decades), p/scale otherwise; bounds map to the same coordinates.
        std::vector<std::size_t> freeSpecs;
        for (std::size_t i=0;i<specs.size();++i) if (parameters[i].free) freeSpecs.push_back(i);
        const auto nFree=freeSpecs.size();
        std::vector<char> logCoordinate(nFree);
        std::vector<double> lowerU(nFree), upperU(nFree), linearScale(nFree,1.);
        for (std::size_t j=0;j<nFree;++j) {
            const auto &sp=specs[freeSpecs[j]];
            logCoordinate[j]=sp.start>0 && sp.max>0;
            if (logCoordinate[j]) {lowerU[j]=std::log(sp.min>0 ? sp.min : sp.max*1e-12); upperU[j]=std::log(sp.max);}
            else {linearScale[j]=std::max({std::abs(sp.min),std::abs(sp.max),1e-300}); lowerU[j]=sp.min/linearScale[j]; upperU[j]=sp.max/linearScale[j];}
        }
        auto physical=[&](std::span<const double> u) {
            std::vector<double> p(specs.size());
            for (std::size_t i=0;i<specs.size();++i) p[i]=specs[i].start;
            for (std::size_t j=0;j<nFree;++j) {
                const auto i=freeSpecs[j];
                p[i]=std::clamp(logCoordinate[j] ? std::exp(u[j]) : u[j]*linearScale[j],specs[i].min,specs[i].max);
            }
            return p;
        };
        auto toU=[&](const std::vector<double> &p) {
            std::vector<double> u(nFree);
            for (std::size_t j=0;j<nFree;++j) {
                const auto i=freeSpecs[j];
                const double v=std::clamp(p[i],specs[i].min,specs[i].max);
                u[j]=std::clamp(logCoordinate[j] ? std::log(std::max(v,1e-300)) : v/linearScale[j],lowerU[j],upperU[j]);
            }
            return u;
        };
        LmResidual residual=[&](std::span<const double> u,std::span<double> r) {
            context.ThrowIfCancellationRequested();
            try {
                const auto p=physical(u);
                for (const auto i : freeSpecs) prepared.set(slots[i],p[i]);
                const double s=evaluate();
                if (!evaluationValid || !std::isfinite(s)) {++invalid; return false;}
            } catch (const JobCancelledException &) {throw;}
            catch (const std::exception &) {++invalid; return false;}
            const auto residuals=prepared.residuals();
            for (std::size_t k=0;k<weights.size();++k) {r[2*k]=residuals[k].real()/weights[k]; r[2*k+1]=residuals[k].imag()/weights[k];}
            return true;
        };
        // Starts: the user's values, then up to multistart-1 assignments of the DRT peaks (computed on the fitted range).
        std::vector<std::vector<double>> starts(1,std::vector<double>(specs.size()));
        for (std::size_t i=0;i<specs.size();++i) starts[0][i]=specs[i].start;
        if (multistart>1) {
            try {
                const auto spectrum=ISSpectrumFromMeasurement(m);
                const auto drt=ComputeDrt(spectrum.frequency_Hz,spectrum.z);
                for (auto &s : DerivedStarts(document,specs,drt,static_cast<std::size_t>(multistart-1))) starts.push_back(std::move(s));
            } catch (const std::exception &) {}   // no DRT starts: the user's start still runs
        }
        context.SetStage("Fitting IS draft (Levenberg-Marquardt)");
        LmOptions lmOptions; lmOptions.maxIterations=std::min(limit,200); lmOptions.targetCost=tolerance;
        LmResult bestLm; int bestIndex=-1, totalIterations=0;
        std::vector<LmResult> runs;
        for (std::size_t s=0;s<starts.size();++s) {
            const auto u0=toU(starts[s]);
            auto run=LevenbergMarquardt(residual,2*weights.size(),u0,lowerU,upperU,lmOptions);
            totalIterations+=run.iterations;
            context.SetProgress(float(s+1)/float(starts.size()),1);
            if (!run.failed && std::isfinite(run.cost) && (bestIndex<0 || run.cost<bestLm.cost)) {bestLm=run; bestIndex=static_cast<int>(s);}
            runs.push_back(std::move(run));
        }
        if (bestIndex>=0 && bestLm.cost<=initialScore) {
            lmUsed=true;
            fitted=fromPhysical(physical(bestLm.x));
            stop=LmStopName(bestLm.stop);
            iterationsDone=totalIterations;
            // Equally good fits from different starts with different parameters: the minimum is not unique.
            // ponytail: 0.1 % score and 5 % (0.05 in ln p) thresholds are provisional, owner to confirm.
            for (std::size_t s=0;s<runs.size();++s) {
                const auto &run=runs[s];
                if (static_cast<int>(s)==bestIndex || !run.converged || !(run.cost<=bestLm.cost*1.001+1e-300)) continue;
                for (std::size_t j=0;j<nFree;++j) {
                    const double d=std::abs(run.x[j]-bestLm.x[j])*(logCoordinate[j] ? 1. : 1./std::max(std::abs(bestLm.x[j]),1e-300));
                    if (d>.05) {
                        lmAmbiguity.push_back(specs[freeSpecs[j]].element+"."+fields[freeSpecs[j]]+": start "+std::to_string(s)+" reaches the same score with a value "+
                            std::to_string(physical(run.x)[freeSpecs[j]])+" vs "+std::to_string(physical(bestLm.x)[freeSpecs[j]]));
                        break;
                    }
                }
            }
            optimizerName="Levenberg-Marquardt (central-difference Jacobian), "+std::to_string(starts.size())+" start(s), best="+
                (bestIndex==0 ? std::string("user start") : "DRT start "+std::to_string(bestIndex));
        } else lmNote=bestIndex<0 ? "no valid start" : "no improvement over the start";
    }
    if (!lmUsed) {
        if (method=="lm") optimizerName="SST-Math SANelderMead (fallback: LM "+lmNote+")";
    sst::math::SANelderMead optimizer(parameters,[&](const auto &values) {
        context.ThrowIfCancellationRequested();
        try {
            for (std::size_t i=0;i<values.size();++i) if (parameters[i].free)
                prepared.set(slots[i],std::clamp((values[i]-offsets[i])*scales[i],minimum[i],maximum[i]));
            const double s=evaluate();
            if (!std::isfinite(s)) ++invalid;
            return s;
        } catch (const JobCancelledException &) {throw;}
        catch (const std::exception &) {++invalid; return std::numeric_limits<double>::infinity();}
    });
    context.SetStage("Fitting IS draft");
    optimizer.initSimplex();
    stop="max_iterations";
    for (int i=0;i<limit;++i) {
        context.ThrowIfCancellationRequested();
        if (optimizer.bestChiSquared()<=tolerance) {stop="score_tolerance"; break;}
        optimizer.step(); context.SetProgress(float(i+1)/limit,1);
    }
    if (optimizer.bestChiSquared()<=tolerance) stop="score_tolerance";
    fitted=candidate(optimizer.bestFullParams());
    iterationsDone=optimizer.iteration();
    }
    for (std::size_t i=0;i<specs.size();++i)
        prepared.set(slots[i],CircuitParameter(fitted.schematic.elements.at(elements[i]),fields[i]));
    if (!prepared.evaluate(evaluation,true)) throw std::runtime_error("No valid fitted simulation");
    auto result=SimulateISResult(m,fitted,settings,evaluation,true,&prepared);
    auto &out=result.record;
    if (out.status!="valid" || !std::isfinite(score(out))) throw std::runtime_error("No valid fitted simulation");
    result.inputs={measurement}; result.circuitData.initial=std::make_shared<const CircuitRecord>(circuit);
    out.model="CircuitCore-AC-fit"; out.optimizer=optimizerName;
    out.weighting=selectedSigma.empty() ? "modulus_floor" : "sigma_Ohm";
    out.Z_floor_Ohm=floor; out.scale_Ohm=std::make_shared<const std::vector<double>>(weights);
    out.score=score(out); out.initial_score=initialScore; out.score_kind="weighted_complex_residual_sum";
    out.stop_status=stop; out.iterations=iterationsDone; out.invalid_evaluations=invalid;
    out.covariance.reset();
    out.covariance_status="insufficient_degrees_of_freedom";
    std::vector<std::size_t> free;
    for (std::size_t i=0;i<specs.size();++i) {
        specs[i].fitted=CircuitParameter(fitted.schematic.elements.at(elements[i]),fields[i]);specs[i].include("fitted");
        specs[i].sigma.reset();specs[i].include("sigma");
        if (parameters[i].free) free.push_back(i);
    }
    const auto n=free.size(), rows=weights.size()*2;
    out.covariance_parameters.clear();
    for (auto i : free) out.covariance_parameters.push_back(specs[i].element+"."+fields[i]);
    if (rows>n) {
        // Differentiate in scaled coordinates; convert covariance back to each parameter's SI units.
        std::vector<std::vector<double>> jacobian(n,std::vector<double>(rows));
        bool valid=true;
        for (std::size_t i=0;i<specs.size();++i) prepared.set(slots[i],specs[i].fitted);
        std::vector<std::complex<double>> leftResiduals(weights.size());
        for (std::size_t j=0;j<n;++j) {
            context.ThrowIfCancellationRequested();
            const auto i=free[j];
            const double value=specs[i].fitted, lo=specs[i].min, hi=specs[i].max;
            const double step=std::cbrt(std::numeric_limits<double>::epsilon())*scales[i];
            const double a=std::max(lo,value-step), b=std::min(hi,value+step);
            bool leftValid=false, rightValid=false;
            try {
                prepared.set(slots[i],a); leftValid=prepared.evaluate(evaluation);
                std::copy(prepared.residuals().begin(),prepared.residuals().end(),leftResiduals.begin());
                prepared.set(slots[i],b); rightValid=prepared.evaluate(evaluation);
                prepared.set(slots[i],value);
            }
            catch (const JobCancelledException&) {throw;}
            catch (const std::exception&) {valid=false; break;}
            if (b<=a || !leftValid || !rightValid) {valid=false; break;}
            for (std::size_t k=0;k<weights.size();++k) for (int part=0;part<2;++part) {
                const auto r=prepared.residuals()[k], l=leftResiduals[k];
                jacobian[j][2*k+part]=((part ? r.imag() : r.real())-(part ? l.imag() : l.real()))*scales[i]/((b-a)*weights[k]);
            }
        }
        if (valid) {
            // Structural identifiability (column-normalised SVD): which parameter combinations the data cannot separate.
            DenseMatrix jm(rows,n);
            for (std::size_t j=0;j<n;++j) for (std::size_t row=0;row<rows;++row) jm(row,j)=jacobian[j][row];
            for (const auto &g : AnalyzeIdentifiability(jm).groups) {
                std::string group;
                for (const auto c : g.columns) group+=(group.empty() ? "" : ", ")+specs[free[c]].element+"."+fields[free[c]];
                out.diagnostics.emplace_back(MakeAnalysisDiagnostic("is_parameters_not_identifiable",
                    "The spectrum cannot separate "+group+" (singular value ratio "+std::to_string(g.singularRatio)+"); fix one of them or use a simpler circuit","warning"));
            }
        }
        std::vector<std::vector<double>> matrix(n,std::vector<double>(2*n));
        double largest=0;
        for (std::size_t j=0;valid && j<n;++j) {
            context.ThrowIfCancellationRequested();
            for (std::size_t k=0;k<n;++k) {
                for (std::size_t row=0;row<rows;++row) matrix[j][k]+=jacobian[j][row]*jacobian[k][row];
                largest=std::max(largest,std::abs(matrix[j][k]));
            }
            matrix[j][n+j]=1;
        }
        for (std::size_t j=0;valid && j<n;++j) {
            context.ThrowIfCancellationRequested();
            auto pivot=j;
            for (std::size_t k=j+1;k<n;++k) if (std::abs(matrix[k][j])>std::abs(matrix[pivot][j])) pivot=k;
            if (!std::isfinite(matrix[pivot][j]) || std::abs(matrix[pivot][j])<=largest*1e-12) {valid=false; break;}
            std::swap(matrix[pivot],matrix[j]);
            const double divisor=matrix[j][j];
            for (auto& value : matrix[j]) value/=divisor;
            for (std::size_t k=0;k<n;++k) if (k!=j) {
                const double factor=matrix[k][j];
                for (std::size_t c=0;c<2*n;++c) matrix[k][c]-=factor*matrix[j][c];
            }
        }
        out.covariance_status=valid ? "estimated_from_jacobian" : "rank_deficient_or_invalid_jacobian";
        if (valid) {
            std::vector<AnalysisNumbers> covariance;
            const double variance=(sigmaAbsolute && !selectedSigma.empty()) ? 1. : score(out)/(rows-n);
            for (std::size_t j=0;j<n;++j) {
                std::vector<double> row;
                for (std::size_t k=0;k<n;++k) row.push_back(matrix[j][n+k]*variance*scales[free[j]]*scales[free[k]]);
                specs[free[j]].sigma=std::sqrt(std::max(0.,row.at(j)));
                covariance.push_back(std::make_shared<const std::vector<double>>(std::move(row)));
            }
            // Practical determinability against the stated noise: relative 1-sigma above 100 % and near-collinear pairs.
            // ponytail: 1.0 and 0.995 are provisional thresholds, owner to confirm.
            for (std::size_t j=0;j<n;++j) {
                const auto &cj=*covariance[j];
                const auto &sj=specs[free[j]];
                if (sj.fitted!=0 && sj.sigma && *sj.sigma>std::abs(sj.fitted))
                    out.diagnostics.emplace_back(MakeAnalysisDiagnostic("is_parameter_not_determined",
                        sj.element+"."+fields[free[j]]+": 1-sigma "+std::to_string(*sj.sigma)+" exceeds the value "+std::to_string(sj.fitted),"warning"));
                for (std::size_t k=j+1;k<n;++k) {
                    const double denominator=std::sqrt(cj[j]*(*covariance[k])[k]);
                    if (denominator>0 && std::abs(cj[k]/denominator)>.995)
                        out.diagnostics.emplace_back(MakeAnalysisDiagnostic("is_parameters_strongly_correlated",
                            sj.element+"."+fields[free[j]]+" and "+specs[free[k]].element+"."+fields[free[k]]+": correlation "+std::to_string(cj[k]/denominator),"warning"));
                }
            }
            out.covariance=std::move(covariance);
        }
    }
    // Noise provenance: only user-stated absolute sigma is treated as known noise; KK or relative sigma is an estimate.
    if (selectedSigma.empty()) {
        out.covariance_scaling="modulus weighting: score is not chi^2; covariance scaled by the residual variance";
        out.uncertainty_scope="1 standard error assuming noise proportional to |Z| at the fitted residual level";
    } else if (sigmaAbsolute) {
        out.covariance_scaling="known noise: sigma_Ohm is the stated 1-sigma per point; covariance not rescaled";
        out.uncertainty_scope="1 standard error from the stated noise; model error not included";
    } else {
        out.covariance_scaling="estimated noise: sigma_Ohm used as relative weights (e.g. Lin-KK residual level); covariance scaled by the residual variance";
        out.uncertainty_scope="1 standard error with the noise scale estimated from the fit residuals";
    }
    for (std::size_t i=0;i<specs.size();++i) if (parameters[i].free && fields[i]=="secondary" && document.elements[elements[i]].kind==ccui::Kind::CPE) {
        const double nExp=specs[i].fitted;
        if (nExp>.98) out.diagnostics.emplace_back(MakeAnalysisDiagnostic("is_cpe_near_capacitor",specs[i].element+": n = "+std::to_string(nExp)+"; compare a refit with an ideal capacitor","warning"));
        if (nExp<.05) out.diagnostics.emplace_back(MakeAnalysisDiagnostic("is_cpe_near_resistor",specs[i].element+": n = "+std::to_string(nExp)+"; the element acts as a resistor","warning"));
    }
    if (stop=="damping_exhausted" || stop=="max_iterations")
        out.diagnostics.emplace_back(MakeAnalysisDiagnostic("is_fit_not_converged","Optimizer stopped without convergence ("+stop+"); the parameters are not at a verified minimum","warning"));
    for (const auto &note : lmAmbiguity)
        out.diagnostics.emplace_back(MakeAnalysisDiagnostic("is_multistart_disagreement","Minimum not unique: "+note,"warning"));
    out.parameters=std::move(specs);
    for(const char* key:{"model","optimizer","weighting","Z_floor_Ohm","scale_Ohm","score","initial_score","score_kind","stop_status","iterations","invalid_evaluations","covariance","covariance_status","covariance_parameters","covariance_scaling","uncertainty_scope","diagnostics","parameters"})out.include(key);
    context.ThrowIfCancellationRequested(); return result;
}
}
