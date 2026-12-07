#include "Core/dspch.hpp"
#include "Domain/CapLabSpectroscopy.hpp"
#include <sst/math/signal.hpp>
#include <sst/physics/walter.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <set>

namespace SST::Prototypes::CapLab {
using namespace SpectroscopySupport;
namespace {
constexpr double kNaN=std::numeric_limits<double>::quiet_NaN();
std::pair<double,double> Range(const AnalysisSettings& o,const char* key,const std::vector<double>& value,std::pair<double,double> fallback) {
    std::pair<double,double> r=fallback;
    if(o.contains(key)){if(value.size()!=2)throw std::invalid_argument(std::string("Invalid ")+key);r={value[0],value[1]};}
    if(!std::isfinite(r.first) || !std::isfinite(r.second) || r.first>=r.second)throw std::invalid_argument(std::string("Invalid ")+key);
    return r;
}
AnalysisIntegral Integral(const sst::physics::WalterIntegral& value,double lo,double hi,bool compat) {
    AnalysisIntegral out;out.density_cm3=value.density_cm3;out.range_eV={lo,hi};out.semantics=compat?"ProPho-minus-trapz":"ascending-clipped-trapezoids";
    out.present={"density_cm3","range_eV","semantics"};
    out.extensions["segments"]=ImportExtensionValue{static_cast<std::uint64_t>(value.segments)};out.extensions["gaps"]=ImportExtensionValue{value.gaps};
    return out;
}
void AddInput(AnalysisResult& result,const AnalysisMeasurementData& m) {
    if(std::none_of(result.inputs.begin(),result.inputs.end(),[&](const auto& v){return v.metadata.id==m.metadata.id;}))result.inputs.push_back(m);
}
void ReplaySaved(const AnalysisSettings& options,AnalysisResult& result) {
    auto& r=result.record;
    const auto& h=options.historical;
    if(!h.data.walter)throw std::invalid_argument("Missing frozen historical integration slice; GUI reconstruction unsupported");
    const auto& w=*h.data.walter;
    if(!w.dist_for_integration || !w.dist_for_integration->E_w || !w.dist_for_integration->N_T)throw std::invalid_argument("Missing frozen historical integration slice; GUI reconstruction unsupported");
    const auto& spectrum=*w.dist_for_integration;
    r.sample_id=h.sample_id;r.compatibility="saved-spectrum-integral-only";r.present.insert({"sample_id","compatibility"});
    const auto& energy=*spectrum.E_w;const auto& density=*spectrum.N_T;
    const std::vector<double> saved=w.saved_integration_range?*w.saved_integration_range:std::vector<double>{};
    const auto [lo,hi]=Range(options,"integration_range_eV",options.integration_range_eV,saved.size()==2?std::pair{saved[0],saved[1]}:std::pair{kNaN,kNaN});
    const auto integral=sst::physics::integrateWalter(energy,density,lo,hi,true);
    AnalysisSpectrum s;s.energy_eV=spectrum.E_w;s.density_cm3_eV=spectrum.N_T;
    for(double v:density)s.quality.push_back(std::isfinite(v)?"valid":"historical_nonfinite");
    s.integral=Integral(integral,lo,hi,true);
    if(w.contains("selections")) {
        ImportExtensionValue::Object object;
        for(const auto& [key,id]:w.selections)object[key]=id?ImportExtensionValue{static_cast<std::uint64_t>(*id)}:ImportExtensionValue{};
        s.saved_selection=ImportExtensionValue{std::move(object)};
    } else if(w.contains("saved_idx")) {
        ImportExtensionValue::Object object;
        for(const auto& [key,array]:w.saved_idx)object[key]=ImportExtensionValue{array};
        s.saved_selection=ImportExtensionValue{std::move(object)};
    }
    s.measurement_id=spectrum.measurement_id;s.saved_range_eV=saved;
    s.present={"energy_eV","density_cm3_eV","quality","integral","saved_selection","measurement_id","saved_range_eV"};
    r.spectra.push_back(std::move(s));
    r.diagnostics.emplace_back("Historical slice replay only; full ProPho spectrum reconstruction unsupported");
}
}

std::vector<double> WalterDerivative(std::span<const double> omega,std::span<const double> capacitancePerArea) {
    std::vector<double> logOmega(omega.size());
    for(std::size_t i=0;i<omega.size();++i)logOmega[i]=std::log(omega[i]);
    return sst::math::gradient(capacitancePerArea,logOmega);
}

AnalysisResult AnalyzeWalter(const AnalysisMeasurementData& m,const AnalysisSettings& options,const AnalysisMeasurementData& xdMeasurement,
    const std::vector<AnalysisMeasurementData>& explicitMeasurements,const std::map<Id,std::vector<AnalysisMeasurementData>>& snapshots,JobContext& context) {
    context.ThrowIfCancellationRequested();
    const bool saved=options.type=="WalterSaved";
    const std::string model=saved?"ProPho-compat":options.model.empty()?"Walter1996-linear-field":options.model;
    if(model!="Walter1996-linear-field" && model!="ProPho-compat")throw std::invalid_argument("Unknown Walter model");
    const bool compat=model=="ProPho-compat";
    AnalysisResult result;auto& r=result.record;
    r.type=options.type;r.model=model;r.kernel_version=1;r.constants=CapLabKernelConstants({});r.status=r.computed_status="valid";
    r.quantity="apparent DOS";
    r.interpretation="CL-04: apparent DOS under the selected emission and field model; not a unique microscopic defect density";
    r.historical_limits="W1-W3 validate saved-slice integrals only; full historical spectra and parabolic-field reconstruction unsupported";
    r.present={"type","model","kernel_version","constants","status","computed_status","diagnostics","quantity","interpretation","historical_limits","spectra","settings"};
    r.settings=options;
    if(saved)ReplaySaved(options,result);
    else {
        std::vector<AnalysisMeasurementData> measurements=explicitMeasurements;if(measurements.empty())measurements.push_back(m);
        {std::set<Id> ids;for(const auto& v:measurements)ids.insert(v.metadata.id);if(ids.size()!=measurements.size())throw std::invalid_argument("Select distinct Walter measurements");}
        r.sample_id=m.metadata.sample_id;r.present.insert("sample_id");
        std::optional<double> vb=options.V_b_V,ef=options.E_F_eV;
        std::optional<double> prefactor=compat?options.B_s_1:options.zeta_s_1_K_2;
        for(const auto& a:options.source_analyses) {
            std::optional<Id> sample;
            if(a.contains("sample_id"))sample=a.sample_id;else if(!a.inputs.empty())sample=a.inputs[0].sample_id;
            if(sample!=m.metadata.sample_id || a.status!="valid")throw std::invalid_argument("Walter source analysis must be valid and belong to the same sample");
            if(a.type=="CV") {
                if(!a.V_b_V || !a.E_F_eV)throw std::invalid_argument("CV source analysis lacks V_b_V / E_F_eV");
                vb=a.V_b_V;ef=a.E_F_eV;
            } else if(a.type=="Arrhenius" && !compat) {
                const auto fit=std::find_if(a.fits.begin(),a.fits.end(),[](const auto& f){return f.model=="omega-T2";});
                if(fit==a.fits.end())throw std::invalid_argument("Walter1996 requires omega-T2 Arrhenius prefactor");
                prefactor=fit->prefactor;
            }
            if(const auto found=snapshots.find(a.id);found!=snapshots.end())for(const auto& v:found->second)AddInput(result,v);
        }
        Positive(vb,"V_b_V");Positive(prefactor,compat?"B_s_1":"zeta_s_1_K_2");
        if(!ef || !std::isfinite(*ef))throw std::invalid_argument("Missing/invalid E_F_eV");
        if(options.parameter_source.empty() && (!options.cv_fit_id || (!compat && !options.arrhenius_fit_id)))throw std::invalid_argument("Manual Walter parameters require parameter_source");
        if(compat && options.emission_source.empty())throw std::invalid_argument("Explicit B and emission_source required; never infer B from a compat fit");
        if(!options.xd_policy.empty() && options.xd_policy!="block" && options.xd_policy!="linear" && options.xd_policy!="nearest")throw std::invalid_argument("Unknown x_d policy");
        r.constants.extensions["u_J_eV"]=ImportExtensionValue{r.constants.q_C};
        r.V_b_V=vb;r.E_F_eV=ef;r.emission_unit=compat?"s^-1":"s^-1 K^-2";
        (compat?r.B_s_1:r.zeta_s_1_K_2)=prefactor;
        r.present.insert({"V_b_V","E_F_eV","emission_unit",compat?"B_s_1":"zeta_s_1_K_2"});
        const auto [tlo,thi]=Range(options,"temperature_range_K",options.temperature_range_K,{0,1e6});
        const auto [flo,fhi]=Range(options,"frequency_range_Hz",options.frequency_range_Hz,{0,1e30});
        const auto [elo,ehi]=Range(options,"energy_range_eV",options.energy_range_eV,{-1e6,1e6});
        std::set<Id> allRows;for(const auto& v:measurements){const auto& rows=RowIds(v);allRows.insert(rows.begin(),rows.end());}
        for(auto id:options.excluded_row_ids)if(!allRows.contains(id))throw std::invalid_argument("Unknown excluded row ID");
        const std::set<Id> excluded(options.excluded_row_ids.begin(),options.excluded_row_ids.end());
        for(std::size_t mi=0;mi<measurements.size();++mi) {
            context.ThrowIfCancellationRequested();
            const auto& measurement=measurements[mi];const auto& md=measurement.metadata;
            if(md.sample_id!=m.metadata.sample_id)throw std::invalid_argument("Walter measurements must belong to the same sample");
            const double t=Positive(md.temperature_K,"temperature_K");
            if(!(tlo<=t && t<=thi))continue;
            if(md.kind!="FrequencySweep" || (md.variant!="Cp_Rp" && md.variant!="C_G"))throw std::invalid_argument("Walter requires AS capacitance");
            const std::pair<const char*,const char*> checks[]{{"f","Hz"},{"C","F"}};
            for(const auto& [name,unit]:checks) {
                const auto i=std::find(md.names.begin(),md.names.end(),name);
                if(i==md.names.end() || md.units.at(std::distance(md.names.begin(),i))!=unit)throw std::invalid_argument(std::string("Invalid SI unit for ")+name);
            }
            const double area=Positive(md.area_m2,"area_m2");
            const auto& f0=NamedColumn(measurement,"f");const auto& c0=NamedColumn(measurement,"C");const auto& rows=RowIds(measurement);
            if(f0.size()!=c0.size() || rows.size()!=f0.size() || std::any_of(f0.begin(),f0.end(),[](double v){return v<=0;}) || std::set<Id>(rows.begin(),rows.end()).size()!=rows.size())
                throw std::invalid_argument("Invalid Walter frequency/row arrays");
            std::vector<std::size_t> indices;
            for(std::size_t i=0;i<f0.size();++i)if(flo<=f0[i] && f0[i]<=fhi && !excluded.contains(rows[i]))indices.push_back(i);
            std::stable_sort(indices.begin(),indices.end(),[&](auto a,auto b){return f0[a]<f0[b];});
            bool distinct=true;for(std::size_t i=1;i<indices.size();++i)distinct&=f0[indices[i]]!=f0[indices[i-1]];
            if(indices.size()<2 || !distinct)throw std::invalid_argument("Walter derivative needs at least two distinct selected frequencies");
            std::vector<double> f,c,omega;
            for(auto i:indices){f.push_back(f0[i]);c.push_back(c0[i]/area);omega.push_back(2*std::numbers::pi*f0[i]);}
            const auto derivative=WalterDerivative(omega,c);
            const AnalysisRecord* dlcpFit=nullptr;
            for(const auto& a:options.source_analyses)if(a.type=="DLCPPolynomial")dlcpFit=&a;
            std::optional<double> asBias=options.as_bias_V;
            if(md.bias_V) {
                if(options.contains("as_bias_V") && options.as_bias_V!=md.bias_V)throw std::invalid_argument("AS bias confirmation conflicts with measurement");
                asBias=md.bias_V;
            }
            std::optional<double> epsilon;
            if(options.xd_source.empty() || options.xd_source=="CV") {
                const auto material=CapLabMaterial(measurement,options);
                epsilon=material.eps_r*r.constants.eps0_F_m;r.material=material;r.present.insert("material");
            }
            auto widthOptions=options;if(widthOptions.xd_source.empty())widthOptions.xd_source="CV";
            auto xd=ResolveWidth(measurement,widthOptions,xdMeasurement,epsilon,dlcpFit,asBias,result);
            if(xd.source=="CV" && options.contains("cv_fit_id"))xd.fit_id=options.cv_fit_id;
            else if(xd.source=="DLCP" && options.contains("dlcp_fit_id"))xd.fit_id=options.dlcp_fit_id;
            xd.include("fit_id");
            AddInput(result,measurement);
            std::optional<std::array<double,2>> integrationRange;
            if(options.contains("integration_range_eV")){const auto range=Range(options,"integration_range_eV",options.integration_range_eV,{0,0});integrationRange=std::array<double,2>{range.first,range.second};}
            const auto points=sst::physics::walterMeasurement(omega,derivative,t,*prefactor,*vb,*ef,*xd.value_m,
                compat?sst::physics::WalterModel::ProPhoCompat:sst::physics::WalterModel::LinearField1996,{elo,ehi},integrationRange);
            AnalysisSpectrum s;s.measurement_id=md.id;s.temperature_K=t;
            std::vector<double> energy,density,factor,dc,freq;std::vector<Id> keptRows;
            for(std::size_t k=0;k<points.selectedIndices.size();++k) {
                const auto i=points.selectedIndices[k];const bool valid=points.spectrum.quality[k]=="valid";
                energy.push_back(points.spectrum.energy_eV[k]);density.push_back(valid?points.spectrum.density_cm3_eV[k]:kNaN);
                factor.push_back(valid?points.spectrum.factor[k]:kNaN);dc.push_back(derivative[i]);freq.push_back(f[i]);keptRows.push_back(rows[indices[i]]);
            }
            s.row_ids=std::move(keptRows);s.frequency_Hz=Numbers(freq);s.x_d=std::move(xd);s.energy_eV=Numbers(energy);s.density_cm3_eV=Numbers(density);
            s.D_c_F_m2=Numbers(dc);s.field_factor_V_m_C=Numbers(factor);s.quality=points.spectrum.quality;
            s.integral=Integral(points.integral,points.integrationRange_eV[0],points.integrationRange_eV[1],compat);
            s.present={"measurement_id","temperature_K","row_ids","frequency_Hz","x_d","energy_eV","density_cm3_eV","D_c_F_m2","field_factor_V_m_C","quality","integral"};
            r.spectra.push_back(std::move(s));
            context.SetProgress(static_cast<float>(mi+1)/static_cast<float>(measurements.size()),1);
        }
        if(r.spectra.empty())throw std::invalid_argument("No spectra in selected temperature range");
    }
    for(const auto& s:r.spectra)
        if(std::any_of(s.quality.begin(),s.quality.end(),[](const auto& q){return q!="valid";}) || !s.integral.density_cm3) {
            r.computed_status=r.status="invalid";
            r.diagnostics.emplace_back("Invalid domain / unavailable integral; inspect point quality");break;
        }
    // Null samples stay in the plot: the engine breaks the line at missing cells.
    AnalysisPlotData plot;plot.name="Walter apparent DOS "+model;plot.xLabel="Energy (eV)";plot.yLabel="Apparent DOS (cm^-3 eV^-1)";
    for(const auto& s:r.spectra) {
        AnalysisCurveData c;
        c.name=(s.temperature_K?PhysicalText(s.temperature_K):std::string("historical"))+" K";
        c.x=AnalysisValues(s.energy_eV);c.y=AnalysisValues(s.density_cm3_eV);
        plot.curves.push_back(std::move(c));
    }
    result.plots.push_back(std::move(plot));
    context.ThrowIfCancellationRequested();context.SetProgress(1.f,1);
    return result;
}

AnalysisResult AnalyzeSpectroscopy(const AnalysisMeasurementData& measurement,const AnalysisSettings& options,const AnalysisMeasurementData& xd,
    const std::vector<AnalysisMeasurementData>& measurements,const std::vector<AnalysisMeasurementData>& pointInputs,
    const std::map<Id,std::vector<AnalysisMeasurementData>>& snapshots,JobContext& context) {
    context.ThrowIfCancellationRequested();
    AnalysisResult result;
    if(options.type=="Walter" || options.type=="WalterSaved")result=AnalyzeWalter(measurement,options,xd,measurements,snapshots,context);
    else if(options.type=="AS")result=AnalyzeAS(measurement,options,context);
    else if(options.type=="Arrhenius")result=AnalyzeArrhenius(options,pointInputs,context);
    else if(options.type=="DLCPPolynomial")result=AnalyzeDLCP(measurement,options,xd,context);
    else throw std::invalid_argument("Unknown M3 analysis type");
    auto& record=result.record;
    if(options.contains("historical")){record.historical=options.historical;record.include("historical");}
    record.settings=options;record.include("settings");
    if(options.type=="Walter"||options.type=="WalterSaved"||options.contains("source_analyses")){record.source_analyses=options.source_analyses;record.include("source_analyses");}
    if(!measurements.empty()){auto& saved=record.settings;saved.measurements.clear();for(const auto& m:measurements)saved.measurements.push_back(m.metadata);saved.include("measurements");}
    if(options.type=="Arrhenius"){auto& saved=record.settings;saved.point_inputs.clear();for(const auto& m:pointInputs)saved.point_inputs.push_back(m.metadata);saved.include("point_inputs");}
    return result;
}
}
