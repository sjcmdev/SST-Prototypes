#include "Core/dspch.hpp"
#include "Domain/CapLabSpectroscopy.hpp"
#include "Domain/CapLabASPeaks.hpp"
#include <sst/math/gaussian_sum.hpp>
#include <sst/math/signal.hpp>
#include <sst/physics/arrhenius.hpp>
#include <algorithm>
#include <numbers>
#include <numeric>
#include <set>

namespace SST::Prototypes::CapLab {
namespace SpectroscopySupport {
const std::vector<double>& NamedColumn(const AnalysisMeasurementData& m,const std::string& name) {
    const auto i=std::find(m.metadata.names.begin(),m.metadata.names.end(),name);
    if(i==m.metadata.names.end())throw std::invalid_argument("Missing column: "+name);
    const auto n=static_cast<std::size_t>(std::distance(m.metadata.names.begin(),i));
    static const std::map<std::string,std::string> si{{"N_DL","m^-3"},{"V","V"},{"C","F"},{"deltaV","V"},{"V_bias","V"},{"A2_C02","m^4/F^2"},{"W","m"}};
    if(const auto expected=si.find(name);expected!=si.end() && m.metadata.units.at(n)!=expected->second)throw std::invalid_argument("Invalid SI unit for "+name);
    const auto& values=*m.columns.at(n);
    for(double v:values)if(!std::isfinite(v))throw std::invalid_argument("Nonfinite "+name);
    return values;
}
double Positive(std::optional<double> value,const char* name) {
    if(!value || !std::isfinite(*value) || *value<=0)throw std::invalid_argument(std::string("Missing/invalid ")+name);
    return *value;
}
const std::vector<Id>& RowIds(const AnalysisMeasurementData& m) {
    if(m.rowIds)return *m.rowIds;
    static thread_local std::vector<Id> converted;
    converted.clear();if(m.metadata.source_rows)converted.assign(m.metadata.source_rows->begin(),m.metadata.source_rows->end());
    return converted;
}
std::string TemperatureLabel(const AnalysisMeasurementData& m) {
    if(!m.metadata.temperature_K)return "None";
    return PhysicalText(m.metadata.temperature_K,m.metadata.integerFields.contains("temperature_K"));
}
AnalysisCurveData Curve(std::string name,std::span<const double> x,std::span<const double> y,bool fit) {
    AnalysisCurveData c;c.name=std::move(name);c.fit=fit;
    for(std::size_t i=0;i<std::min(x.size(),y.size());++i)if(std::isfinite(x[i]) && std::isfinite(y[i])){c.x.push_back(x[i]);c.y.push_back(y[i]);}
    return c;
}
AnalysisPlotData Plot(std::string name,std::string x,std::string y,std::vector<AnalysisCurveData> curves) {
    AnalysisPlotData p;p.name=std::move(name);p.xLabel=std::move(x);p.yLabel=std::move(y);p.curves=std::move(curves);return p;
}
AnalysisNumbers Numbers(std::vector<double> values){return std::make_shared<const std::vector<double>>(std::move(values));}
std::optional<double> StandardError(const AnalysisCovariance& covariance,std::span<const double> gradient) {
    if(!covariance)return {};
    const auto n=gradient.size();
    std::vector<double> cov;
    if(const auto* flat=std::get_if<AnalysisNumbers>(&*covariance)){if(*flat)cov=**flat;}
    else for(const auto& row:std::get<std::vector<AnalysisNumbers>>(*covariance)){if(row)cov.insert(cov.end(),row->begin(),row->end());}
    if(cov.size()!=n*n)throw std::invalid_argument("Covariance size does not match gradient");
    for(double v:cov)if(!std::isfinite(v))return {};
    std::vector<double> left(n,0.);
    for(std::size_t j=0;j<n;++j)for(std::size_t i=0;i<n;++i)left[j]+=gradient[i]*cov[i*n+j];
    double variance=0;for(std::size_t j=0;j<n;++j)variance+=left[j]*gradient[j];
    return std::sqrt(std::max(0.,variance));
}
}
using namespace SpectroscopySupport;

ASDerivative ComputeASDerivative(std::span<const double> f,std::span<const double> c,const AnalysisSmoothing& smoothing) {
    std::vector<double> logF(f.size());
    for(std::size_t i=0;i<f.size();++i)logF[i]=std::log(f[i]);
    ASDerivative out;
    out.raw=sst::math::gradient(c,logF);
    if(smoothing.method=="Savitzky-Golay") {
        const auto n=static_cast<int>(c.size());
        if(smoothing.window<3 || smoothing.window%2!=1 || smoothing.window>n || smoothing.degree<0 || smoothing.degree>=smoothing.window)throw std::invalid_argument("Invalid Savitzky-Golay window/degree");
        out.processed=sst::math::savitzkyGolay(c,smoothing.window,smoothing.degree);
    } else if(smoothing.method=="none")out.processed.assign(c.begin(),c.end());
    else throw std::invalid_argument("Unknown smoothing method");
    out.derivative=sst::math::gradient(out.processed,logF);
    std::vector<double> negated(out.derivative.size());
    for(std::size_t i=0;i<negated.size();++i)negated[i]=-out.derivative[i];
    for(const auto i:sst::math::findPeaks(negated,2)) {
        // Refine within the bracketing bins; the row ID keeps the source anchor.
        const double x[3]{logF[i-1]-logF[i],logF[i]-logF[i],logF[i+1]-logF[i]},y[3]{out.derivative[i-1],out.derivative[i],out.derivative[i+1]};
        const auto fit=sst::math::polynomialFit(x,y,2);
        const double c0=fit.coefficients[0],b=fit.coefficients[1],a=fit.coefficients[2];
        double offset=a>0?-b/(2*a):0.;
        if(!(logF[i-1]-logF[i]<=offset && offset<=logF[i+1]-logF[i]))offset=0.;
        out.peaks.push_back({i,std::exp(logF[i]+offset),a*offset*offset+b*offset+c0});
    }
    return out;
}

namespace {
AnalysisResult NewResult(const AnalysisSettings& options,const char* defaultType) {
    AnalysisResult result;auto& r=result.record;
    r.type=options.type.empty()?defaultType:options.type;r.kernel_version=1;r.constants=CapLabKernelConstants({});
    r.status=r.computed_status="valid";
    r.present={"type","kernel_version","constants","status","computed_status","diagnostics"};
    return result;
}
}

AnalysisResult AnalyzeAS(const AnalysisMeasurementData& m,const AnalysisSettings& options,JobContext& context) {
    context.ThrowIfCancellationRequested();
    const auto& md=m.metadata;
    if(md.kind!="FrequencySweep" || (md.variant!="Cp_Rp" && md.variant!="C_G"))throw std::invalid_argument("AS requires FrequencySweep with C and Cp/Rp or C/G");
    auto unit=[&](const char* name,const char* expected){
        const auto i=std::find(md.names.begin(),md.names.end(),name);
        if(i==md.names.end() || md.units.at(std::distance(md.names.begin(),i))!=expected)throw std::invalid_argument(std::string("Invalid SI unit for ")+name);
    };
    unit("f","Hz");unit("C","F");
    const auto& f0=NamedColumn(m,"f");const auto& c0=NamedColumn(m,"C");const auto& rows0=RowIds(m);
    const std::set<Id> unique(rows0.begin(),rows0.end());
    if(f0.size()<2 || f0.size()!=c0.size() || f0.size()!=rows0.size() || unique.size()!=rows0.size() || std::any_of(f0.begin(),f0.end(),[](double v){return v<=0;}))
        throw std::invalid_argument("AS needs >=2 positive frequencies and matching unique row IDs");
    std::vector<std::size_t> order(f0.size());std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return f0[a]<f0[b];});
    std::vector<double> f,c;std::vector<Id> rows;
    for(auto i:order){f.push_back(f0[i]);c.push_back(c0[i]);rows.push_back(rows0[i]);}
    for(std::size_t i=1;i<f.size();++i)if(f[i]-f[i-1]==0)throw std::invalid_argument("Resolve duplicate frequencies before derivative");
    AnalysisSmoothing smoothing;smoothing.method="none";smoothing.present={"method"};
    if(options.smoothing)smoothing=*options.smoothing;
    const auto derivative=ComputeASDerivative(f,c,smoothing);
    const bool rp=md.variant=="Cp_Rp";
    const char* gName=rp?"Rp":"G";
    unit(gName,rp?"Ohm":"S");
    const auto& g0=NamedColumn(m,gName);
    if(g0.size()!=f0.size())throw std::invalid_argument("Unequal conductance/resistance length");
    std::vector<double> g;for(auto i:order)g.push_back(g0[i]);
    AnalysisResult result=NewResult(options,"AS");auto& r=result.record;
    if(rp) {
        if(std::any_of(g.begin(),g.end(),[](double v){return v<=0;}))r.diagnostics.emplace_back("Nonpositive Rp: G/omega unavailable at affected rows");
        for(auto& v:g)v=v>0?1./v:std::numeric_limits<double>::quiet_NaN();
    }
    std::vector<double> go(f.size());
    for(std::size_t i=0;i<f.size();++i)go[i]=g[i]/(2*std::numbers::pi*f[i]);
    result.inputs.push_back(m);r.settings=options;r.sample_id=md.sample_id;r.model="AS-ln-frequency-gradient";
    r.frequency_Hz=Numbers(f);r.capacitance_F=Numbers(c);r.processed_capacitance_F=Numbers(derivative.processed);
    r.D_F=Numbers(derivative.derivative);r.raw_D_F=Numbers(derivative.raw);r.row_ids=rows;r.smoothing=smoothing;r.G_over_omega_F=Numbers(go);
    std::optional<ASGaussianFit> gaussian;
    if(options.peak_detection || options.gaussian_fit) {
        // Quality-gated candidates (noise floor / prominence / width / persistence); rejected peaks stay visible with the reason.
        const bool useGo=options.gaussian_fit && options.gaussian_fit->spectrum=="G/omega";
        if(options.gaussian_fit && options.gaussian_fit->spectrum!="G/omega" && options.gaussian_fit->spectrum!="-dC/dlnf")throw std::invalid_argument("AS Gaussian spectrum must be -dC/dlnf or G/omega");
        std::vector<double> spectrum(f.size());
        for(std::size_t i=0;i<f.size();++i)spectrum[i]=useGo?go[i]:-derivative.derivative[i];
        const auto detection=DetectASPeaks(f,spectrum,options.peak_detection.value_or(ASPeakSettings{}));
        r.peak_noise_sigma_F=detection.noise_sigma;r.include("peak_noise_sigma_F");
        for(const auto& p:detection.peaks) {
            AnalysisCandidate k;k.measurement_id=md.id;k.row_id=rows[p.index];k.temperature_K=md.temperature_K;k.frequency_Hz=p.frequency_Hz;k.D_F=derivative.derivative[p.index];
            k.provenance=p.accepted?"AS peak; noise/prominence/width/persistence accepted":"AS peak rejected";
            k.accepted=p.accepted;k.reason=p.reason;k.snr=p.snr;k.prominence_F=p.prominence;k.width_decades=p.width_decades;k.persistence=p.persistence;
            k.present={"measurement_id","row_id","temperature_K","frequency_Hz","D_F","provenance","accepted","reason","snr","prominence_F","width_decades","persistence"};
            if(md.integerFields.contains("temperature_K"))k.integerFields.insert("temperature_K");
            r.candidates.push_back(std::move(k));
        }
        if(options.gaussian_fit) {
            auto fit=FitASGaussians(f,spectrum,detection,*options.gaussian_fit,[&]{return context.IsCancellationRequested();});
            context.ThrowIfCancellationRequested();
            if(fit.status!="ok")r.diagnostics.emplace_back("AS Gaussian fit "+fit.status+": "+(fit.notes.empty()?std::string{}:fit.notes.front()));
            for(std::size_t c=0;c<fit.components.size();++c) {
                const auto& comp=fit.components[c];
                std::size_t nearest=0;for(std::size_t i=1;i<f.size();++i)if(std::abs(std::log(f[i]/comp.frequency_Hz))<std::abs(std::log(f[nearest]/comp.frequency_Hz)))nearest=i;
                AnalysisCandidate k;k.measurement_id=md.id;k.row_id=rows[nearest];k.temperature_K=md.temperature_K;k.frequency_Hz=comp.frequency_Hz;k.D_F=derivative.derivative[nearest];
                k.provenance="Gaussian component "+std::to_string(c+1)+"/"+std::to_string(fit.components.size())+" ("+fit.selection+"); f_t=exp(mean ln f)";
                k.accepted=true;k.reason=fit.covariance_status;k.snr=detection.noise_sigma>0?comp.amplitude_F/detection.noise_sigma:0;k.width_decades=comp.fwhm_decades;
                k.ln_frequency_standard_error=comp.ln_frequency_standard_error;
                k.present={"measurement_id","row_id","temperature_K","frequency_Hz","D_F","provenance","accepted","reason","snr","width_decades"};
                if(k.ln_frequency_standard_error)k.present.insert("ln_frequency_standard_error");
                if(md.integerFields.contains("temperature_K"))k.integerFields.insert("temperature_K");
                r.candidates.push_back(std::move(k));
            }
            gaussian=std::move(fit);
        }
    } else for(const auto& p:derivative.peaks) {
        AnalysisCandidate k;k.measurement_id=md.id;k.row_id=rows[p.index];k.temperature_K=md.temperature_K;k.frequency_Hz=p.frequency_Hz;k.D_F=p.D_F;
        k.provenance="AS candidate; three-point log-frequency refinement";
        k.present={"measurement_id","row_id","temperature_K","frequency_Hz","D_F","provenance"};
        if(md.integerFields.contains("temperature_K"))k.integerFields.insert("temperature_K");
        r.candidates.push_back(std::move(k));
    }
    r.present.insert({"settings","sample_id","model","frequency_Hz","capacitance_F","processed_capacitance_F","D_F","raw_D_F","row_ids","smoothing","G_over_omega_F","candidates"});
    const std::string t=TemperatureLabel(m)+" K";
    std::vector<double> candF,candD;for(const auto& p:derivative.peaks){candF.push_back(p.frequency_Hz);candD.push_back(p.D_F);}
    result.plots.push_back(Plot("C-f "+t,"Frequency (Hz)","Capacitance (F)",{Curve("raw "+t,f,c)}));
    result.plots.push_back(Plot("D-f "+t,"Frequency (Hz)","dC/dln(f) (F)",{Curve("candidates "+t,candF,candD),Curve("raw "+t,f,derivative.raw)}));
    result.plots.push_back(Plot("G/omega "+t,"Frequency (Hz)","G/omega (F)",{Curve(t,f,go)}));
    if(smoothing.method!="none") {
        result.plots[0].curves.push_back(Curve("smoothed "+t,f,derivative.processed));
        result.plots[1].curves.push_back(Curve("smoothed "+t,f,derivative.derivative));
    }
    if(gaussian && gaussian->status=="ok") {
        const std::string tag=gaussian->spectrum+" "+t;
        std::vector<double> hz,model;for(double x:*gaussian->ln_frequency){hz.push_back(std::exp(x));}
        std::vector<AnalysisCurveData> curves{Curve(tag,hz,*gaussian->spectrum_values),Curve("Gaussian sum ("+std::to_string(gaussian->components_selected)+" comp.)",hz,*gaussian->fitted,true)};
        for(std::size_t c=0;c<gaussian->components.size();++c) {
            const auto& comp=gaussian->components[c];std::vector<double> one;
            const sst::math::GaussianComponent g{comp.amplitude_F,comp.mean_ln_f,comp.sigma_ln_f};
            for(double x:*gaussian->ln_frequency)one.push_back(sst::math::gaussianSumValue(std::span(&g,1),gaussian->baseline,x));
            curves.push_back(Curve("component "+std::to_string(c+1),hz,one));
        }
        result.plots.push_back(Plot("AS Gaussian fit "+t,"Frequency (Hz)",gaussian->spectrum=="G/omega"?"G/omega (F)":"-dC/dln(f) (F)",std::move(curves)));
        result.plots.push_back(Plot("AS Gaussian residuals "+t,"Frequency (Hz)","Residual (F)",{Curve("residuals",hz,*gaussian->residuals)}));
        r.gaussian_fit=std::move(gaussian);r.include("gaussian_fit");
    }
    for(auto& p:result.plots)p.logX=true;
    // Shared screen picking breaks equal-distance ties in series order.
    result.plots[1].curves[0].candidates=true;
    context.ThrowIfCancellationRequested();context.SetProgress(1.f,1);
    return result;
}

AnalysisResult AnalyzeArrhenius(const AnalysisSettings& options,const std::vector<AnalysisMeasurementData>& pointInputs,JobContext& context) {
    context.ThrowIfCancellationRequested();
    const auto& defect=options.defect;
    std::vector<double> t,f,sigmaLogF;std::vector<Id> ids;bool allSigma=true;
    for(const auto& p:defect.points)if(p.enabled) {
        t.push_back(Positive(p.temperature_K,"temperature_K"));f.push_back(Positive(p.frequency_Hz,"frequency_Hz"));ids.push_back(p.id);
        // Gaussian-fit sigma(ln f) is the sigma of the transformed y = ln(rate/T^2) (T held fixed).
        if(p.ln_frequency_standard_error && std::isfinite(*p.ln_frequency_standard_error) && *p.ln_frequency_standard_error>0)sigmaLogF.push_back(*p.ln_frequency_standard_error);else allSigma=false;
    }
    const bool weighted=allSigma && !sigmaLogF.empty();
    if(std::set<double>(t.begin(),t.end()).size()<2)throw std::invalid_argument("Arrhenius requires at least two distinct temperatures");
    std::vector<std::string> models=options.contains("models")?options.models:std::vector<std::string>{"omega-T2"};
    if(models.empty() || std::set<std::string>(models.begin(),models.end()).size()!=models.size() ||
        std::any_of(models.begin(),models.end(),[](const auto& v){return v!="omega-T2" && v!="ProPho-compat";}))throw std::invalid_argument("Select valid distinct Arrhenius models");
    AnalysisResult result=NewResult(options,"Arrhenius");auto& r=result.record;
    r.sample_id=defect.sample_id;r.defect=defect;r.model="Arrhenius-comparison";result.inputs=pointInputs;
    r.present.insert({"sample_id","defect","model","fits","settings"});r.settings=options;
    for(const auto& model:models) {
        const bool compat=model=="ProPho-compat";
        std::vector<double> rates=f;if(!compat)for(auto& v:rates)v=2*std::numbers::pi*v;
        const auto transform=compat?sst::physics::ArrheniusTransform::ProPhoLogFrequency:sst::physics::ArrheniusTransform::EmissionOverTemperatureSquared;
        const auto k=sst::physics::fitArrhenius(t,rates,weighted?std::span<const double>(sigmaLogF):std::span<const double>{},weighted,transform);const auto& l=k.linearFit;
        if((l.status!=sst::math::LinearFitStatus::Success && l.status!=sst::math::LinearFitStatus::InsufficientDegreesOfFreedom) ||
            !std::isfinite(k.activationEnergyEv) || !std::isfinite(k.prefactor) || k.prefactor<=0)
            throw std::invalid_argument("Arrhenius needs at least two distinct temperatures and finite positive rates.");
        std::vector<double> x(t.size()),y(t.size()),predicted(t.size()),residuals(t.size());
        for(std::size_t i=0;i<t.size();++i) {
            const auto v=sst::physics::transformArrhenius(t[i],rates[i],transform);x[i]=v.inverseTemperature;y[i]=v.logRate;
            predicted[i]=l.slope*x[i]+l.intercept;residuals[i]=y[i]-predicted[i];
        }
        AnalysisFit fit;fit.model=model;fit.prefactor_unit=compat?"Hz":"s^-1 K^-2";fit.slope=l.slope;fit.intercept=l.intercept;fit.E_a_eV=k.activationEnergyEv;fit.prefactor=k.prefactor;
        fit.dof=l.degreesOfFreedom;fit.sum_squared_residuals=l.chiSquared;fit.inverse_temperature_K=Numbers(x);fit.log_rate=Numbers(y);fit.residuals=Numbers(residuals);
        fit.point_ids=ids;fit.covariance_order={"E_a_eV","prefactor"};fit.linear_covariance_order={"intercept","slope"};
        fit.covariance_scaling=weighted?"absolute: weights are the Gaussian-fit sigma(ln f) of each point":"relative residual variance; unavailable when dof=0";
        fit.uncertainty_scope=weighted?"1 standard error propagated from the AS Gaussian-fit covariance (sigma of ln f per point); temperature held fixed; scatter beyond these errors is reported as reduced chi^2"
            :"1 standard error from residual covariance; temperature and frequency calibration held fixed";
        if(l.degreesOfFreedom) {
            fit.covariance=Numbers(std::vector<double>(k.covariance.begin(),k.covariance.end()));
            fit.linear_covariance=Numbers(std::vector<double>(l.covariance.begin(),l.covariance.end()));
        }
        const double ea[2]{1.,0.},pre[2]{0.,1.};
        fit.E_a_standard_error_eV=StandardError(fit.covariance,ea);fit.prefactor_standard_error=StandardError(fit.covariance,pre);
        fit.present={"slope","intercept","covariance","dof","sum_squared_residuals","E_a_eV","prefactor","linear_covariance","inverse_temperature_K","log_rate",
            "model","prefactor_unit","sigma_cm2","residuals","point_ids","covariance_order","linear_covariance_order","covariance_scaling",
            "E_a_standard_error_eV","prefactor_standard_error","uncertainty_scope"};
        if(compat) {
            const double ncv=2e18,vth=1e7;
            fit.assumptions={{"Ncv_cm3",ImportExtensionValue{ncv}},{"vth_cm_s",ImportExtensionValue{vth}},{"source",ImportExtensionValue{std::string("PCF ASCalc.calc_defect_params; PFS AS")}}};
            fit.sigma_cm2=sst::physics::proPhoCaptureCrossSection(fit.prefactor,ncv,vth);fit.include("assumptions");
        } else if(options.gamma_cm_2_s_K_2) {
            const double gamma=Positive(options.gamma_cm_2_s_K_2,"gamma");
            if(options.gamma_source.empty())throw std::invalid_argument("Explicit gamma source required");
            fit.sigma_cm2=fit.prefactor/gamma;
            fit.assumptions={{"gamma_cm_2_s_K_2",ImportExtensionValue{gamma}},{"source",ImportExtensionValue{options.gamma_source}}};fit.include("assumptions");
        }
        if(weighted && fit.dof>0)r.diagnostics.emplace_back(model+": reduced chi^2 = "+std::to_string(l.chiSquared/fit.dof)+" (>> 1: point scatter exceeds the fitted frequency uncertainties)");
        if(fit.dof==0)r.diagnostics.emplace_back(model+": two points; no residual degrees of freedom"+std::string(weighted?"":", covariance unavailable"));
        std::vector<double> x1000(x.size());for(std::size_t i=0;i<x.size();++i)x1000[i]=1000*x[i];
        const std::string label=compat?"ln(f / Hz)":"ln(omega / T^2 [s^-1 K^-2])";
        result.plots.push_back(Plot(defect.name+" "+model,"1000/T (K^-1)",label,{Curve(defect.name,x1000,y),Curve("fit",x1000,predicted,true)}));
        result.plots.push_back(Plot(defect.name+" "+model+" residuals","1000/T (K^-1)","Log rate residual",{Curve("residuals",x1000,residuals)}));
        r.fits.push_back(std::move(fit));
    }
    context.ThrowIfCancellationRequested();context.SetProgress(1.f,1);
    return result;
}
}
