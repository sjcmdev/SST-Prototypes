#include "Core/dspch.hpp"
#include "Domain/CapLabSpectroscopy.hpp"
#include <sst/math/signal.hpp>
#include <sst/physics/capacitance.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace SST::Prototypes::CapLab {
using namespace SpectroscopySupport;
namespace {
constexpr double kNaN=std::numeric_limits<double>::quiet_NaN();

struct WidthProfile { std::vector<double> v,w; };
// Python cv_data + width: depletion width of every CV point at the source area.
WidthProfile CvWidthProfile(const AnalysisMeasurementData& sm,double area,double epsilon) {
    WidthProfile p;p.v=NamedColumn(sm,"V");
    std::vector<double> c;
    if(sm.metadata.kind=="CVSweep") {
        c=NamedColumn(sm,"C");
        if(std::any_of(c.begin(),c.end(),[](double x){return x<=0;}))throw std::invalid_argument("Nonpositive CV capacitance");
    } else if(sm.metadata.kind=="DLCPProfile" || sm.metadata.kind=="CV-derived") {
        const auto& y=NamedColumn(sm,"A2_C02");
        if(std::any_of(y.begin(),y.end(),[](double x){return x<=0;}))throw std::invalid_argument("Nonpositive CV inverse capacitance");
        const auto& n=sm.metadata.normalization_area_m2;
        const double normalization=Positive((n && *n!=0)?n:sm.metadata.area_m2,"normalization area");
        for(double yi:y)c.push_back(sst::physics::capacitanceFromAreaInverseSquare(yi,normalization));
    } else throw std::invalid_argument("Select CV or imported DL/CV");
    for(double ci:c)p.w.push_back(sst::physics::depletionWidth(ci,area,epsilon));
    return p;
}
}

std::pair<double,std::string> ChooseWidth(std::span<const double> v,std::span<const double> w,double target,const std::string& policy) {
    if(policy!="block" && policy!="linear" && policy!="nearest")throw std::invalid_argument("Unknown x_d policy");
    if(v.size()!=w.size() || v.empty() || std::any_of(v.begin(),v.end(),[](double x){return !std::isfinite(x);}) ||
        std::any_of(w.begin(),w.end(),[](double x){return !std::isfinite(x) || x<=0;}))throw std::invalid_argument("Invalid x_d profile");
    std::vector<std::size_t> order(v.size());std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return v[a]<v[b];});
    std::vector<double> vs,ws;for(auto i:order){vs.push_back(v[i]);ws.push_back(w[i]);}
    for(std::size_t i=1;i<vs.size();++i)if(vs[i]==vs[i-1])throw std::invalid_argument("Ambiguous duplicate voltages for x_d");
    if(const auto exact=std::find(vs.begin(),vs.end(),target);exact!=vs.end())return {ws[std::distance(vs.begin(),exact)],""};
    if(policy=="block")throw std::invalid_argument("Missing exact V=0 / AS bias point for x_d");
    if(policy=="nearest") {
        const auto n=std::min_element(vs.begin(),vs.end(),[&](double a,double b){return std::abs(a-target)<std::abs(b-target);});
        return {ws[std::distance(vs.begin(),n)],"Nearest measured voltage used for x_d"};
    }
    if(!(vs.front()<target && target<vs.back()))throw std::invalid_argument("x_d extrapolation is forbidden");
    const auto j=static_cast<std::size_t>(std::distance(vs.begin(),std::upper_bound(vs.begin(),vs.end(),target)))-1;
    const double slope=(ws[j+1]-ws[j])/(vs[j+1]-vs[j]);  // numpy.interp
    return {slope*(target-vs[j])+ws[j],"Linear interpolation used for x_d"};
}

AnalysisWidth ResolveWidth(const AnalysisMeasurementData& m,const AnalysisSettings& options,const AnalysisMeasurementData& xdMeasurement,
    std::optional<double> epsilon,const AnalysisRecord* dlcpFit,std::optional<double> asBias,AnalysisResult& result) {
    AnalysisWidth xd;
    if(!options.xd_source.empty())xd.source=options.xd_source;
    xd.policy=options.xd_policy.empty()?"block":options.xd_policy;
    xd.uncertainty_status="unavailable: no measurement covariance supplied";
    xd.present={"source","policy","value_m","standard_error_m","uncertainty_status","measurement_id","temperature_K","frequency_Hz","bias_V"};
    if(options.xd_source=="manual") {
        xd.value_m=Positive(options.xd_manual_m,"manual x_d");
        xd.description=options.xd_description;xd.include("description");
        if(xd.description.empty())throw std::invalid_argument("Manual x_d requires a description");
        return xd;
    }
    if(options.xd_source!="CV" && options.xd_source!="DLCP")throw std::invalid_argument("Select x_d source");
    const bool own=xdMeasurement.empty();
    const auto& sm=own?m:xdMeasurement;
    if(sm.metadata.sample_id!=m.metadata.sample_id)throw std::invalid_argument("x_d source must belong to the same sample");
    if(std::none_of(result.inputs.begin(),result.inputs.end(),[&](const auto& v){return v.metadata.id==sm.metadata.id;}))result.inputs.push_back(sm);
    const double sourceArea=Positive(sm.metadata.area_m2,"x_d source area");
    std::vector<double> v,w;double target=0.;
    const std::vector<AnalysisGroup>* groups=nullptr;
    if(options.xd_source=="CV") {
        if(!epsilon)throw std::invalid_argument("Missing/invalid epsilon");
        auto profile=CvWidthProfile(sm,sourceArea,*epsilon);v=std::move(profile.v);w=std::move(profile.w);
        if(!asBias || !std::isfinite(*asBias))throw std::invalid_argument("Explicit AS bias required for CV x_d");
        target=*asBias;
    } else if(sm.metadata.kind=="DLCPProfile") {
        v=NamedColumn(sm,"V");w=NamedColumn(sm,"W");
    } else if(sm.metadata.kind=="DLCPRaw" && dlcpFit) {
        if(dlcpFit->inputs.empty() || dlcpFit->inputs[0].id!=sm.metadata.id || dlcpFit->status!="valid")throw std::invalid_argument("Invalid DLCP width fit source");
        groups=&dlcpFit->groups;
    } else if(own && options.type=="DLCPPolynomial")groups=&result.record.groups;
    else throw std::invalid_argument("Select a measured DLCP profile for x_d");
    if(groups)for(const auto& g:*groups){v.push_back(g.bias_V.value_or(kNaN));w.push_back(g.x_e_m.value_or(kNaN));}
    const auto choice=ChooseWidth(v,w,target,xd.policy);
    xd.value_m=choice.first;const std::string& warning=choice.second;
    const auto& policy=xd.policy;
    std::vector<std::size_t> order(v.size());std::iota(order.begin(),order.end(),0);
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return v[a]<v[b];});
    std::vector<double> vs;for(auto i:order)vs.push_back(v[i]);
    const auto exact=std::find(vs.begin(),vs.end(),target);
    const auto nearest=[&]{return static_cast<std::size_t>(std::distance(vs.begin(),std::min_element(vs.begin(),vs.end(),[&](double a,double b){return std::abs(a-target)<std::abs(b-target);})));};
    if(options.xd_source=="DLCP" && sm.metadata.kind=="DLCPRaw" && groups) {
        std::vector<std::optional<double>> errors;for(auto i:order)errors.push_back((*groups)[i].x_e_standard_error_m);
        if(exact!=vs.end() || policy=="nearest")xd.standard_error_m=errors[nearest()];
        else {
            const auto i=static_cast<std::size_t>(std::distance(vs.begin(),std::lower_bound(vs.begin(),vs.end(),target)));
            if(errors[i-1] && errors[i]) {
                const double weight=(target-vs[i-1])/(vs[i]-vs[i-1]);
                xd.standard_error_m=std::hypot((1-weight)*(*errors[i-1]),weight*(*errors[i]));
            }
        }
        xd.uncertainty_status=xd.standard_error_m?"residual_covariance; independent bias groups; calibration held fixed":"unavailable: no residual degrees of freedom";
    }
    xd.measurement_id=sm.metadata.id;xd.temperature_K=sm.metadata.temperature_K;xd.frequency_Hz=sm.metadata.frequency_Hz;xd.bias_V=target;
    for(const char* key:{"temperature_K","frequency_Hz"})if(sm.metadata.integerFields.contains(key))xd.integerFields.insert(key);
    if(!warning.empty())result.record.diagnostics.emplace_back(warning);
    return xd;
}

AnalysisResult AnalyzeDLCP(const AnalysisMeasurementData& m,const AnalysisSettings& options,const AnalysisMeasurementData& xdMeasurement,JobContext& context) {
    context.ThrowIfCancellationRequested();
    const auto area=Positive(m.metadata.area_m2,"area_m2");
    const auto material=CapLabMaterial(m,options);
    const auto constants=CapLabKernelConstants(options);
    const double epsilon=Positive(material.eps_r,"eps_r")*constants.eps0_F_m;
    AnalysisResult result;result.inputs.push_back(m);auto& r=result.record;
    r.type=options.type;r.model="DLCP-polynomial";r.kernel_version=1;r.constants=constants;r.material=material;r.status=r.computed_status="valid";
    r.present={"type","model","kernel_version","constants","material","status","computed_status","diagnostics","settings"};r.settings=options;
    const auto& rowIds=RowIds(m);
    const std::set<Id> excluded(options.excluded_row_ids.begin(),options.excluded_row_ids.end());
    std::map<Id,std::size_t> rowIndex;for(std::size_t i=0;i<rowIds.size();++i)rowIndex.emplace(rowIds[i],i);
    for(auto id:excluded)if(!rowIndex.contains(id))throw std::invalid_argument("Mask contains unknown row IDs");
    if(m.metadata.kind!="DLCPRaw")throw std::invalid_argument("Select raw DLCP");
    const int degree=options.contains("degree")?options.degree:2;
    if(degree!=1 && degree!=2)throw std::invalid_argument("DLCP degree must be 1 or 2");
    const auto& definition=m.metadata.amplitude_definition;
    if(!definition || (*definition!="peak" && *definition!="RMS" && *definition!="peak-to-peak"))throw std::invalid_argument("Explicit amplitude definition required");
    const double factor=*definition=="peak"?1.:*definition=="RMS"?std::sqrt(2.):.5;
    std::vector<double> x=NamedColumn(m,"deltaV");for(auto& v:x)v*=factor;
    const auto& c=NamedColumn(m,"C");
    if(std::any_of(x.begin(),x.end(),[](double v){return v<0;}))throw std::invalid_argument("Negative amplitude");
    if(!m.metadata.groups)throw std::invalid_argument("Missing DLCP groups");
    double lo=0,hi=x.empty()?0.:*std::max_element(x.begin(),x.end());
    if(options.contains("range_amplitude_V")){
        if(options.range_amplitude_V.size()!=2)throw std::invalid_argument("Invalid range_amplitude_V");
        lo=options.range_amplitude_V[0];hi=options.range_amplitude_V[1];
    }
    const auto& groups=*m.metadata.groups;
    const std::size_t count=static_cast<std::size_t>(degree)+1;
    for(std::size_t gi=0;gi<groups.size();++gi) {
        context.ThrowIfCancellationRequested();
        const auto& group=groups[gi];
        std::vector<Id> ids;
        if(group.row_ids)ids=*group.row_ids;else if(group.rows)for(auto i:*group.rows)ids.push_back(rowIds.at(i));
        std::vector<std::size_t> indices;
        for(auto id:ids)if(!excluded.contains(id)){
            const auto found=rowIndex.find(id);if(found==rowIndex.end())throw std::invalid_argument("Unknown DLCP row ID");
            if(lo<=x[found->second] && x[found->second]<=hi)indices.push_back(found->second);
        }
        std::vector<double> xx,yy;for(auto i:indices){xx.push_back(x[i]);yy.push_back(c[i]);}
        if(xx.size()<count || std::set<double>(xx.begin(),xx.end()).size()<count)throw std::invalid_argument("Rank deficient DLCP fit");
        const double scale=Positive(*std::max_element(xx.begin(),xx.end()),"amplitude scale");
        std::vector<double> scaled(xx.size());for(std::size_t i=0;i<xx.size();++i)scaled[i]=xx[i]/scale;
        const auto fit=sst::math::polynomialFit(scaled,yy,degree);
        if(fit.rank!=degree+1)throw std::invalid_argument("Rank deficient DLCP fit");
        std::vector<double> fitted(xx.size()),residual(xx.size());double ssr=0;
        for(std::size_t i=0;i<xx.size();++i){
            double power=1,sum=0;  // design @ coef, ascending powers
            for(std::size_t j=0;j<count;++j){sum+=power*fit.coefficients[j];power*=scaled[i];}
            fitted[i]=sum;residual[i]=yy[i]-fitted[i];ssr+=residual[i]*residual[i];
        }
        std::vector<double> powers(count),coef=fit.coefficients;
        for(std::size_t i=0;i<count;++i){powers[i]=std::pow(scale,static_cast<double>(i));coef[i]/=powers[i];}
        const int dof=static_cast<int>(xx.size())-degree-1;
        AnalysisGroup g;
        if(!group.bias_V || !group.temperature_K || !group.frequency_Hz)throw std::invalid_argument("DLCP group needs bias_V, temperature_K and frequency_Hz");
        g.bias_V=group.bias_V;g.temperature_K=group.temperature_K;g.frequency_Hz=group.frequency_Hz;
        for(const char* key:{"bias_V","temperature_K","frequency_Hz"})if(group.integerFields.contains(key))g.integerFields.insert(key);
        g.coefficients=Numbers(coef);g.coefficient_units={"F","F/V","F/V^2"};g.coefficient_units.resize(count);
        if(dof>0) {
            std::vector<AnalysisNumbers> rows;
            for(std::size_t i=0;i<count;++i){
                std::vector<double> row(count);
                for(std::size_t j=0;j<count;++j)row[j]=fit.inverseGram[i*count+j]*ssr/dof/(powers[i]*powers[j]);
                rows.push_back(Numbers(std::move(row)));
            }
            g.covariance=std::move(rows);
        }
        g.covariance_scaling="relative residual variance; null when dof=0";g.dof=dof;g.residuals=Numbers(residual);g.residual_unit="F";
        for(auto i:indices)g.row_ids.push_back(rowIds[i]);
        g.status="valid";
        g.uncertainty_scope="1 standard error from residual covariance; area, material and calibration held fixed";
        g.present={"bias_V","temperature_K","frequency_Hz","coefficients","coefficient_units","covariance","covariance_scaling","dof","residuals","residual_unit",
            "row_ids","x_e_m","N_DL_m3","status","x_e_standard_error_m","N_DL_standard_error_m3","uncertainty_scope"};
        if(coef[0]<=0)g.status="invalid_C0";
        else {
            g.x_e_m=sst::physics::depletionWidth(coef[0],area,epsilon);
            std::vector<double> gradient(count,0.);gradient[0]=-*g.x_e_m/coef[0];
            g.x_e_standard_error_m=StandardError(g.covariance,gradient);
            double largest=0;for(double v:yy)largest=std::max(largest,std::abs(v));
            // Numerical zero after a floating-point least-squares solve.
            if(std::abs(coef[1])*scale<=std::numeric_limits<double>::epsilon()*64*largest)g.status="invalid_C1";
            else {
                g.N_DL_m3=sst::physics::dlcpDensity(coef[0],coef[1],area,epsilon,constants.q_C);
                std::vector<double> ng(count,0.);ng[0]=3*(*g.N_DL_m3)/coef[0];ng[1]=-*g.N_DL_m3/coef[1];
                g.N_DL_standard_error_m3=StandardError(g.covariance,ng);
                if(*g.N_DL_m3<=0)g.status="nonphysical_density";
            }
        }
        result.plots.push_back(Plot("DLCP "+std::to_string(gi),"Peak amplitude (V)","Capacitance (F)",{Curve("measured",xx,yy),Curve("fit",xx,fitted,true)}));
        result.plots.push_back(Plot("DLCP residuals "+std::to_string(gi),"Peak amplitude (V)","Residual (F)",{Curve("residuals",xx,residual)}));
        r.groups.push_back(std::move(g));
        context.SetProgress(static_cast<float>(gi+1)/static_cast<float>(groups.size()),1);
    }
    r.present.insert("groups");
    if(std::any_of(r.groups.begin(),r.groups.end(),[](const auto& g){return g.status!="valid";})) {
        r.status=r.computed_status="invalid";
        r.diagnostics.emplace_back("Invalid DLCP groups: inspect group status; no density substituted");
    }
    std::vector<double> xe,nd;
    for(const auto& g:r.groups){xe.push_back(g.x_e_m.value_or(kNaN));nd.push_back(g.N_DL_m3.value_or(kNaN));}
    result.plots.push_back(Plot("DLCP profile","x_e (m)","N_DL (m^-3)",{Curve("DLCP",xe,nd)}));
    if(m.metadata.constant_maximum_voltage!=true) {
        r.diagnostics.emplace_back("Conditional DLCP: constant maximum voltage unconfirmed");
        if(r.status=="valid")r.computed_status=r.status="conditional";
    }
    context.SetProgress(.9f,1);
    r.x_d=ResolveWidth(m,options,xdMeasurement,epsilon,options.dlcp_fit.get(),options.as_bias_V,result);r.present.insert("x_d");
    context.ThrowIfCancellationRequested();context.SetProgress(1.f,1);
    return result;
}
}
