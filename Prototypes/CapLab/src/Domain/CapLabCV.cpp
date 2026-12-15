#include "Core/dspch.hpp"
#include "Domain/CapLabCV.hpp"
#include "Domain/CapLabSpectroscopy.hpp"
#include "IO/CapLabMaterials.hpp"
#include <sst/physics/capacitance.hpp>
#include <sst/physics/materials.hpp>
#include <sst/math/linear_fit.hpp>
#include <algorithm>
#include <numbers>
#include <numeric>
#include <set>
#include <span>

namespace SST::Prototypes::CapLab {
namespace {
using namespace sst::physics;
const std::vector<double>& Column(const AnalysisMeasurementData& m,const char* name,const char* unit) {
    const auto i=std::find(m.metadata.names.begin(),m.metadata.names.end(),name);
    if(i==m.metadata.names.end())throw std::invalid_argument(std::string("Missing CV column: ")+name);
    const auto n=std::distance(m.metadata.names.begin(),i);
    if(m.metadata.units.at(n)!=unit)throw std::invalid_argument(std::string("Invalid SI unit for ")+name);
    const auto& values=*m.columns.at(n);
    if(!m.rowIds || values.size()!=m.rowIds->size())throw std::invalid_argument("CV row/column size mismatch");
    return values;
}
AnalysisConstants Constants(const AnalysisSettings& o,const char* defaultSource="CODATA 2022 / SI") {
    AnalysisConstants c;c.q_C=q;c.eps0_F_m=eps0;c.kappa_eV_K=k_B_over_q;c.k_B_J_K=k_B;c.source=defaultSource;
    c.present={"q_C","eps0_F_m","kappa_eV_K","k_B_J_K","source"};
    if(o.contains("constants")) {
        if(o.constants.contains("q_C"))c.q_C=o.constants.q_C;
        if(o.constants.contains("eps0_F_m"))c.eps0_F_m=o.constants.eps0_F_m;
        if(o.constants.contains("kappa_eV_K"))c.kappa_eV_K=o.constants.kappa_eV_K;
        if(o.constants.contains("k_B_J_K"))c.k_B_J_K=o.constants.k_B_J_K;
        if(o.constants.source)c.source=o.constants.source;
    }
    positiveCapacitanceInput(c.q_C);positiveCapacitanceInput(c.eps0_F_m);positiveCapacitanceInput(c.kappa_eV_K);return c;
}
AnalysisMaterial Material(const AnalysisMeasurementData& m,const AnalysisSettings& o) {
    AnalysisMaterial mat;mat.name=o.material;mat.reference_band=o.reference_band;
    mat.present={"name","eps_r","source","reference_band","N_ref_m3","reference_source"};
    if(o.material=="project") {
        mat=o.project_material;mat.name="project";mat.include("name");
        if(mat.source.empty())throw std::invalid_argument("Project material requires a source");
        if(mat.N_ref_m3 && mat.reference_band!="conduction" && mat.reference_band!="valence" && mat.reference_band!="compat")throw std::invalid_argument("Select reference band");
    } else if(o.material=="ProPho-compat") {
        mat=ReadCapLabCompatMaterial();
    } else {
        if(o.material.empty())throw std::invalid_argument("Select a material");
        MaterialLibrary library;library.mergeProjectFile(MaterialDataPath());const auto& v=library.lookup(o.material);
        if(!v.eps_r)throw std::invalid_argument("Missing material permittivity");
        mat.eps_r=v.eps_r->value;mat.source=v.eps_r->source;
        if(m.metadata.temperature_K) {
            if(o.reference_band=="conduction" && v.Nc300){mat.N_ref_m3=v.Nc(*m.metadata.temperature_K)*1e6;mat.reference_source=v.Nc300->source;}
            if(o.reference_band=="valence" && v.Nv300){mat.N_ref_m3=v.Nv(*m.metadata.temperature_K)*1e6;mat.reference_source=v.Nv300->source;}
        }
    }
    if(!std::isfinite(mat.eps_r) || mat.eps_r<=0)throw std::invalid_argument("Missing/invalid eps_r; select explicit permittivity");if(mat.N_ref_m3)positiveCapacitanceInput(*mat.N_ref_m3);return mat;
}
struct Data { std::vector<double> v,c,y;std::vector<Id> rows,nonpositive_rows;double area=0,epsilon=0;AnalysisMaterial material;AnalysisConstants constants; };
Data Prepare(const AnalysisMeasurementData& m,const AnalysisSettings& o,bool range,bool keepCapacitance=true) {
    Data d;
    if(!m.metadata.area_m2 || !std::isfinite(*m.metadata.area_m2) || *m.metadata.area_m2<=0)throw std::invalid_argument("Missing/invalid area_m2; select explicit sample geometry");
    d.area=*m.metadata.area_m2;d.material=Material(m,o);d.constants=Constants(o);d.epsilon=d.material.eps_r*d.constants.eps0_F_m;
    const auto& v=Column(m,"V","V");
    const bool raw=m.metadata.kind=="CVSweep";
    if(!raw && m.metadata.kind!="DLCPProfile" && m.metadata.kind!="CV-derived")throw std::invalid_argument("Select CV or imported DL/CV");
    const auto& values=Column(m,raw?"C":"A2_C02",raw?"F":"m^4/F^2");
    const double normalization=positiveCapacitanceInput(m.metadata.normalization_area_m2.value_or(d.area));
    std::set<Id> excluded(o.excluded_row_ids.begin(),o.excluded_row_ids.end());
    for(auto id:excluded)if(std::find(m.rowIds->begin(),m.rowIds->end(),id)==m.rowIds->end())throw std::invalid_argument("Mask contains unknown row IDs");
    std::size_t begin=0,end=v.size();
    if(o.cv_range && (o.cv_range->first_row_id || o.cv_range->last_row_id)) {
        const auto a=std::find(m.rowIds->begin(),m.rowIds->end(),o.cv_range->first_row_id),b=std::find(m.rowIds->begin(),m.rowIds->end(),o.cv_range->last_row_id);
        if(a==m.rowIds->end() || b==m.rowIds->end() || b<a)throw std::invalid_argument("Select valid acquisition branch row IDs");
        begin=std::distance(m.rowIds->begin(),a);end=std::distance(m.rowIds->begin(),b)+1;
    }
    if(range && (o.range_V.size()!=2 || !std::isfinite(o.range_V[0]) || !std::isfinite(o.range_V[1]) || o.range_V[0]>o.range_V[1]))throw std::invalid_argument("Invalid voltage range");
    std::set<Id> seen;
    for(std::size_t i=begin;i<end;++i) {
        if(!seen.insert((*m.rowIds)[i]).second)throw std::invalid_argument("Duplicate CV row IDs");
        if(excluded.contains((*m.rowIds)[i]))continue;
        if(!std::isfinite(v[i]))throw std::invalid_argument("Nonfinite CV voltage");
        if(range && (v[i]<o.range_V[0] || v[i]>o.range_V[1]))continue;
        if(raw && std::isfinite(values[i]) && values[i]<=0){d.nonpositive_rows.push_back((*m.rowIds)[i]);continue;}  // excluded automatically, reported as nonpositive_C
        const double c=raw?positiveCapacitanceInput(values[i]):capacitanceFromAreaInverseSquare(values[i],normalization);
        const double y=areaInverseCapacitanceSquared(c,d.area);
        if(!std::isfinite(y))throw std::invalid_argument("Nonfinite inverse capacitance");
        d.v.push_back(v[i]);if(keepCapacitance)d.c.push_back(c);d.y.push_back(y);d.rows.push_back((*m.rowIds)[i]);
    }
    if(d.v.size()<2)throw std::invalid_argument("CV needs distinct voltages in one sweep direction");
    const bool up=d.v[1]>d.v[0];
    for(std::size_t i=1;i<d.v.size();++i)if(std::abs(d.v[i]-d.v[i-1])<=1e-12*std::max({1.,std::abs(d.v[i]),std::abs(d.v[i-1])}) || (d.v[i]>d.v[i-1])!=up)throw std::invalid_argument("Select a single CV branch with distinguishable voltages; duplicates are ambiguous");
    return d;
}
std::string Short(double v){char text[32];std::snprintf(text,sizeof(text),"%.4g",v);return text;}
// Settling wait of the lab C-V program header (imported into metadata extensions as wait_ms); empty when unknown.
std::optional<double> WaitMs(const AnalysisMeasurementData& m) {
    const auto it=m.metadata.extensions.find("wait_ms");if(it==m.metadata.extensions.end())return {};
    return std::visit([](const auto& v)->std::optional<double>{
        using T=std::decay_t<decltype(v)>;
        if constexpr(std::is_same_v<T,double> || std::is_same_v<T,std::int64_t> || std::is_same_v<T,std::uint64_t>)return static_cast<double>(v);else return {};
    },it->second.value);
}
std::string VintCondition(const AnalysisMeasurementData& m) {
    const auto wait=WaitMs(m);
    return !wait || *wait<=0?"Vint conditional: one frequency, no settling time":"Vint conditional: one frequency (settling wait "+Short(*wait)+" ms)";
}
double Extrapolation(double vint,double lo,double hi){return std::max({0.,vint-hi,lo-vint});}
sst::math::LinearFitResult Fit(const Data& d,std::size_t a,std::size_t b) {
    return sst::math::weightedLinearFit(std::span(d.v).subspan(a,b-a),std::span(d.y).subspan(a,b-a),{},false);
}
void ValidateThresholds(const CVRangeSettings& s) {
    if(s.min_points<4 || s.min_dof<2 || s.max_windows<3 || s.max_windows>2048 || s.max_candidates<2 || s.max_candidates>10)throw std::invalid_argument("CV thresholds: points>=4, dof>=2, windows 3..2048, candidates 2..10");
    for(double v:{s.min_span_V,s.max_relative_rms,s.max_relative_residual,s.max_curvature,s.max_slope_relative_se,s.max_density_sensitivity,s.max_vbi_sensitivity,s.max_vint_spread_V})positiveCapacitanceInput(v);
}
CVRangeQuality Quality(const Data& d,std::size_t a,std::size_t b,const CVRangeSettings& s) {
    CVRangeQuality q;const auto f=Fit(d,a,b);q.points=static_cast<int>(b-a);q.dof=q.points-2;q.span_V=std::abs(d.v[b-1]-d.v[a]);
    auto reject=[&](bool fail,const char* reason){if(fail)q.reasons.emplace_back(reason);};
    reject(q.points<s.min_points || q.dof<s.min_dof,"Insufficient points / degrees of freedom");reject(q.span_V<s.min_span_V,"Insufficient voltage span");
    if(!std::isfinite(f.slope) || f.slope>=0 || f.status!=sst::math::LinearFitStatus::Success) {q.reasons.emplace_back("Slope sign / rank inconsistent with depletion model");return q;}
    const double scale=std::abs(f.slope)*q.span_V;
    double largest=0;for(auto i=a;i<b;++i)largest=std::max(largest,std::abs(d.y[i]-f.intercept-f.slope*d.v[i]));
    q.relative_rms=std::sqrt(f.chiSquared/(b-a))/scale;q.relative_residual=largest/scale;
    q.slope_relative_se=std::sqrt(std::max(0.,f.covariance[3]))/std::abs(f.slope);
    if(b-a>=4){const auto mid=a+(b-a)/2;const auto left=Fit(d,a,mid),right=Fit(d,mid,b);q.curvature=std::abs(left.slope-right.slope)/std::abs(f.slope);}
    const double density=cvDensity(f.slope,d.epsilon,d.constants.q_C),vbi=-f.intercept/f.slope;
    if(!std::isfinite(density) || density<=0 || !std::isfinite(vbi)){q.reasons.emplace_back("Nonfinite / nonphysical N or Vbi; check material and voltage scale");return q;}
    for(const auto [x,y]:{std::pair{a+1,b},std::pair{a,b-1},std::pair{a?a-1:a,b},std::pair{a,b<d.v.size()?b+1:b}}) {
        if((x==a && y==b) || y-x<3)continue;
        const auto neighbor=Fit(d,x,y);++q.neighbors;
        if(neighbor.status!=sst::math::LinearFitStatus::Success || !std::isfinite(neighbor.slope) || neighbor.slope>=0){q.reasons.emplace_back("Neighboring boundary has invalid / nonphysical slope");continue;}
        q.density_sensitivity=std::max(q.density_sensitivity,std::abs(cvDensity(neighbor.slope,d.epsilon,d.constants.q_C)/density-1));
        q.vbi_sensitivity=std::max(q.vbi_sensitivity,std::abs(-neighbor.intercept/neighbor.slope-vbi)/q.span_V);
    }
    reject(!std::isfinite(q.relative_rms) || q.relative_rms>s.max_relative_rms,"Residual RMS / fitted voltage-span signal exceeds threshold");
    reject(!std::isfinite(q.relative_residual) || q.relative_residual>s.max_relative_residual,"Large residual; no automatic point removal");
    reject(!std::isfinite(q.curvature) || q.curvature>s.max_curvature,"Curvature: half-window slopes disagree");
    reject(!std::isfinite(q.slope_relative_se) || q.slope_relative_se>s.max_slope_relative_se,"Slope uncertainty exceeds threshold");
    reject(q.neighbors==0 || q.density_sensitivity>s.max_density_sensitivity || q.vbi_sensitivity>s.max_vbi_sensitivity,"Unstable neighboring boundaries");
    q.admissible=q.reasons.empty();if(q.admissible)q.reasons.emplace_back("Admissible experimental window; area / permittivity / calibration held fixed");return q;
}
AnalysisWidth Width(const AnalysisMeasurementData& m,const AnalysisMeasurementData& other,const AnalysisSettings& o,const Data& d,AnalysisResult& result) {
    AnalysisWidth w;w.source=o.xd_source;w.policy=o.xd_policy.empty()?"block":o.xd_policy;w.uncertainty_status="unavailable: no measurement covariance supplied";
    w.present={"source","policy","value_m","standard_error_m","uncertainty_status","measurement_id","temperature_K","frequency_Hz","bias_V"};
    if(w.policy!="block" && w.policy!="linear" && w.policy!="nearest")throw std::invalid_argument("Unknown x_d policy");
    if(o.xd_source=="manual") {
        w.value_m=positiveCapacitanceInput(o.xd_manual_m.value_or(0));w.description=o.xd_description;w.include("description");
        if(w.description.empty())throw std::invalid_argument("Manual x_d requires a description");return w;
    }
    if(o.xd_source!="CV" && o.xd_source!="DLCP")throw std::invalid_argument("Select x_d source");
    const auto& src=other.empty()?m:other;
    if(src.metadata.sample_id!=m.metadata.sample_id)throw std::invalid_argument("x_d source must belong to the same sample");
    if(src.metadata.id!=m.metadata.id)result.inputs.push_back(src);
    double target=0;std::vector<std::pair<double,double>> points;
    if(o.xd_source=="CV") {
        if(!o.as_bias_V || !std::isfinite(*o.as_bias_V))throw std::invalid_argument("Explicit AS bias required for CV x_d");target=*o.as_bias_V;
        auto settings=o;
        if(src.metadata.id!=m.metadata.id){settings.cv_range.reset();settings.excluded_row_ids.clear();}
        const auto data=Prepare(src,settings,false);
        for(std::size_t i=0;i<data.v.size();++i)points.emplace_back(data.v[i],depletionWidth(data.c[i],data.area,d.epsilon));
    } else {
        if(src.metadata.kind=="DLCPProfile") {
            const auto& v=Column(src,"V","V");
            const auto& widths=Column(src,"W","m");
            for(std::size_t i=0;i<v.size();++i)points.emplace_back(v[i],positiveCapacitanceInput(widths[i]));
        } else if(src.metadata.kind=="DLCPRaw" && o.dlcp_fit) {
            const auto& fit=*o.dlcp_fit;
            if(fit.inputs.empty() || fit.inputs[0].id!=src.metadata.id || fit.status!="valid")throw std::invalid_argument("Invalid DLCP width fit source");
            for(const auto& group:fit.groups)points.emplace_back(group.bias_V.value_or(std::numeric_limits<double>::quiet_NaN()),positiveCapacitanceInput(group.x_e_m.value_or(0)));
        } else throw std::invalid_argument("Select a measured DLCP profile for x_d");
    }
    for(auto [v,width]:points)if(!std::isfinite(v) || !std::isfinite(width))throw std::invalid_argument("Invalid x_d profile");
    std::sort(points.begin(),points.end());
    for(std::size_t i=1;i<points.size();++i)if(points[i].first==points[i-1].first)throw std::invalid_argument("Ambiguous duplicate voltages for x_d");
    const auto it=std::lower_bound(points.begin(),points.end(),target,[](const auto& p,double x){return p.first<x;});
    if(it!=points.end() && it->first==target)w.value_m=it->second;
    else if(w.policy=="nearest" && !points.empty()) {const auto n=std::min_element(points.begin(),points.end(),[&](auto a,auto b){return std::abs(a.first-target)<std::abs(b.first-target);});w.value_m=n->second;result.record.diagnostics.emplace_back("Nearest measured voltage used for x_d");}
    else if(w.policy=="linear" && it!=points.begin() && it!=points.end()){const auto a=*(it-1),b=*it;w.value_m=a.second+(b.second-a.second)*(target-a.first)/(b.first-a.first);result.record.diagnostics.emplace_back("Linear interpolation used for x_d");}
    else throw std::invalid_argument("Missing exact V=0 / AS bias point for x_d; extrapolation forbidden");
    w.measurement_id=src.metadata.id;w.temperature_K=src.metadata.temperature_K;w.frequency_Hz=src.metadata.frequency_Hz;w.bias_V=target;return w;
}
}
std::vector<CVBranch> CVBranches(const AnalysisMeasurementData& m) {
    const auto& v=Column(m,"V","V");std::vector<CVBranch> out;
    if(v.size()<2)return out;
    std::size_t start=0;int direction=0;
    auto add=[&](std::size_t end){if(end>start)out.push_back({m.rowIds->at(start),m.rowIds->at(end),v[start],v[end]});};
    for(std::size_t i=1;i<v.size();++i) {
        const int next=(v[i]>v[i-1])-(v[i]<v[i-1]);
        if(next && direction && next!=direction){add(i-1);start=i-1;}
        if(next)direction=next;
    }
    add(v.size()-1);return out;
}
CVRangeProposal SuggestCVRange(const AnalysisMeasurementData& m,const AnalysisSettings& settings,JobContext& context) {
    context.ThrowIfCancellationRequested();
    CVRangeProposal out;out.settings=settings;out.settings.cv_range=settings.cv_range.value_or(CVRangeSettings{});out.settings.include("cv_range");
    auto& s=*out.settings.cv_range;s.decision="auto";s.manual_override=false;s.reason="Experimental bounded scan; widest admissible windows, then residual RMS; never R2 alone";
    try {
        ValidateThresholds(s);
        const auto branches=CVBranches(m);
        if(!s.first_row_id && branches.size()!=1)throw std::invalid_argument("Needs input: select one acquisition branch; hysteresis is not merged");
        if(!s.first_row_id && !branches.empty()){s.first_row_id=branches[0].first_row_id;s.last_row_id=branches[0].last_row_id;}
        const auto d=Prepare(m,out.settings,false,false);
        const auto n=d.v.size();const std::size_t need=std::max(s.min_points,s.min_dof+2);
        if(n<need)throw std::invalid_argument("Needs input: insufficient unmasked points / dof");
        std::size_t boundaries=2;while(boundaries*(boundaries-1)/2<static_cast<std::size_t>(s.max_windows) && boundaries<n+1)++boundaries;
        if(boundaries*(boundaries-1)/2>static_cast<std::size_t>(s.max_windows))--boundaries;
        std::vector<std::size_t> edges;for(std::size_t i=0;i<boundaries;++i)edges.push_back(i*n/(boundaries-1));
        if(!d.nonpositive_rows.empty()) {
            std::string rows;for(auto id:d.nonpositive_rows)rows+=(rows.empty()?"":", ")+std::to_string(id);
            throw std::invalid_argument("Needs input: "+std::to_string(d.nonpositive_rows.size())+" point(s) with raw C <= 0 (row "+rows+") would be hidden by a positive (A/C)^2; mask them explicitly or check the measurement");
        }
        std::vector<std::string> conditions{VintCondition(m)};
        if(s.series_resistance_Ohm) {
            const double rs=positiveCapacitanceInput(*s.series_resistance_Ohm);
            if(!m.metadata.frequency_Hz || !(*m.metadata.frequency_Hz>0))throw std::invalid_argument("Needs input: measurement frequency required for the omega*Rs*C check");
            const double cmax=d.area/std::sqrt(*std::min_element(d.y.begin(),d.y.end()));
            const double wrc=2*std::numbers::pi**m.metadata.frequency_Hz*rs*cmax;
            // ponytail: fixed 0.1 bound for "<< 1" (1 % error in C ~ (wRsC)^2); make it a threshold if the lab calibrates it.
            if(wrc>.1)throw std::invalid_argument("Needs input: omega*Rs*C = "+Short(wrc)+" > 0.1; series resistance distorts the measured C");
            conditions.push_back("omega*Rs*C <= "+Short(wrc)+" (Rs "+Short(rs)+" Ohm)");
        } else conditions.emplace_back("omega*Rs*C not checked: series resistance unknown");
        std::vector<CVRangeCandidate> accepted;std::set<std::string> reasons;
        for(std::size_t i=0;i<edges.size();++i)for(std::size_t j=i+1;j<edges.size();++j) {
            context.ThrowIfCancellationRequested();const auto a=edges[i],b=edges[j];if(b-a<need)continue;++out.scanned_windows;
            auto quality=Quality(d,a,b,s);
            if(!quality.admissible){reasons.insert(quality.reasons.begin(),quality.reasons.end());continue;}
            const auto f=Fit(d,a,b);CVRangeCandidate candidate;candidate.settings=out.settings;
            candidate.settings.range_V={std::min(d.v[a],d.v[b-1]),std::max(d.v[a],d.v[b-1])};candidate.settings.include("range_V");
            candidate.quality=std::move(quality);candidate.N_m3=cvDensity(f.slope,d.epsilon,d.constants.q_C);candidate.V_int_V=-f.intercept/f.slope;candidate.slope=f.slope;
            candidate.extrapolation_V=Extrapolation(candidate.V_int_V,candidate.settings.range_V[0],candidate.settings.range_V[1]);candidate.intercept=f.intercept;
            if(f.degreesOfFreedom>0) {
                auto se=[&](double a,double b){return std::sqrt(std::max(0.,a*a*f.covariance[0]+2*a*b*f.covariance[1]+b*b*f.covariance[3]));};
                candidate.V_int_standard_error_V=se(-1/f.slope,f.intercept/(f.slope*f.slope));candidate.N_standard_error_m3=se(0,-candidate.N_m3/f.slope);
            }
            accepted.push_back(std::move(candidate));
        }
        std::stable_sort(accepted.begin(),accepted.end(),[](const auto& a,const auto& b){if(a.quality.span_V!=b.quality.span_V)return a.quality.span_V>b.quality.span_V;return a.quality.relative_rms<b.quality.relative_rms;});
        for(auto& c:accepted) {
            bool similar=false;
            for(const auto& chosen:out.candidates) {
                const double overlap=std::max(0.,std::min(c.settings.range_V[1],chosen.settings.range_V[1])-std::max(c.settings.range_V[0],chosen.settings.range_V[0]));
                similar|=overlap/(c.quality.span_V+chosen.quality.span_V-overlap)>.85;
            }
            if(similar)continue;
            out.candidates.push_back(std::move(c));if(out.candidates.size()==static_cast<std::size_t>(s.max_candidates))break;
        }
        if(out.candidates.size()>1) {
            const auto [lo,hi]=std::minmax_element(out.candidates.begin(),out.candidates.end(),[](const auto& a,const auto& b){return a.N_m3<b.N_m3;});
            out.N_spread_relative=(hi->N_m3-lo->N_m3)/lo->N_m3;
            const auto [vlo,vhi]=std::minmax_element(out.candidates.begin(),out.candidates.end(),[](const auto& a,const auto& b){return a.V_int_V<b.V_int_V;});
            out.V_int_spread_V=vhi->V_int_V-vlo->V_int_V;
        }
        out.reasons.assign(reasons.begin(),reasons.end());
        if(out.candidates.empty())out.reasons.emplace_back("Needs input: no admissible window; adjust explicit thresholds / mask / manual range");
        else if(out.V_int_spread_V>s.max_vint_spread_V)
            out.reasons.emplace_back("Needs input: admissible windows disagree, Vint spread "+Short(out.V_int_spread_V)+" V > "+Short(s.max_vint_spread_V)+" V; choose a window manually");
        else {
            out.status=CVProposalStatus::Ready;out.conditional=true;out.reasons.emplace_back(s.reason);
            out.reasons.emplace_back("Vint extrapolated "+Short(out.candidates.front().extrapolation_V)+" V beyond the first window; Vbi is not confirmed by accepting a range");
        }
        out.reasons.insert(out.reasons.end(),conditions.begin(),conditions.end());
    } catch(const JobCancelledException&) {throw;}
      catch(const std::exception& e){out.reasons.emplace_back(e.what());}
    return out;
}
AnalysisResult AnalyzeCV(const AnalysisMeasurementData& m,const AnalysisSettings& o,const AnalysisMeasurementData& xd,JobContext& context) {
    context.ThrowIfCancellationRequested();const auto d=Prepare(m,o,true);const auto f=Fit(d,0,d.v.size());
    if(!std::isfinite(f.slope) || f.slope==0)throw std::invalid_argument("Zero CV slope");
    AnalysisResult result;result.inputs.push_back(m);auto& r=result.record;
    r.type="CV";r.model="CV-linear";r.kernel_version=1;r.settings=o;r.constants=d.constants;r.material=d.material;r.status=r.computed_status="valid";
    r.slope=f.slope;r.intercept=f.intercept;r.dof=f.degreesOfFreedom;r.sum_squared_residuals=f.chiSquared;
    r.V_int_V=-f.intercept/f.slope;r.N_m3=cvDensity(f.slope,d.epsilon,d.constants.q_C);r.selected_row_ids=d.rows;if(!d.nonpositive_rows.empty())r.diagnostics.emplace_back("nonpositive_C: "+std::to_string(d.nonpositive_rows.size())+" point(s) with C <= 0 excluded from the fit");
    if(!std::isfinite(*r.N_m3) || !std::isfinite(*r.V_int_V))throw std::invalid_argument("Nonfinite CV density / intercept estimate; check material and voltage scale");
    r.residual_unit="m^4/F^2";r.coefficient_order={"intercept","slope"};r.covariance_scaling="relative residual variance; null when dof=0";
    r.uncertainty_scope="1 standard error from residual covariance; area, material and calibration held fixed";
    auto se=[&](double a,double b)->std::optional<double>{if(f.degreesOfFreedom<=0)return {};return std::sqrt(std::max(0.,a*a*f.covariance[0]+2*a*b*f.covariance[1]+b*b*f.covariance[3]));};
    r.covariance=std::make_shared<const std::vector<double>>(f.covariance.begin(),f.covariance.end());
    r.V_int_standard_error_V=se(-1/f.slope,f.intercept/(f.slope*f.slope));r.N_standard_error_m3=se(0,-*r.N_m3/f.slope);
    r.diagnostics.emplace_back(VintCondition(m));
    if(const double x=Extrapolation(*r.V_int_V,std::min(d.v.front(),d.v.back()),std::max(d.v.front(),d.v.back()));x>0)
        r.diagnostics.emplace_back("Vint extrapolated "+Short(x)+" V beyond the fitted window");
    if(o.vbi_model.empty())r.diagnostics.emplace_back("Vbi: choose a Vbi model (lab setting); Vint is reported");
    else if((r.V_b_V=CVBuiltInVoltage(*r.V_int_V,o.vbi_model,m.metadata.temperature_K,d.constants.kappa_eV_K))){r.V_b_standard_error_V=r.V_int_standard_error_V;r.present.insert({"V_b_V","V_b_standard_error_V"});}
    else r.diagnostics.emplace_back("Vbi ("+o.vbi_model+"): measurement temperature missing");
    if(*r.N_m3<=0){r.status=r.computed_status="invalid";r.diagnostics.emplace_back("Nonphysical CV density sign");}
    else if(d.material.N_ref_m3)r.E_F_eV=bulkFermiEnergy(positiveCapacitanceInput(m.metadata.temperature_K.value_or(0)),*d.material.N_ref_m3,*r.N_m3,d.constants.kappa_eV_K);
    std::vector<double> fitted,residuals,widths,profile;
    for(std::size_t i=0;i<d.v.size();++i) {
        const double y=f.intercept+f.slope*d.v[i];fitted.push_back(y);residuals.push_back(d.y[i]-y);widths.push_back(depletionWidth(d.c[i],d.area,d.epsilon));
        double derivative;
        if(i==0)derivative=(d.y[1]-d.y[0])/(d.v[1]-d.v[0]);
        else if(i+1==d.v.size())derivative=(d.y[i]-d.y[i-1])/(d.v[i]-d.v[i-1]);
        else {const double a=d.v[i]-d.v[i-1],b=d.v[i+1]-d.v[i];derivative=-b*d.y[i-1]/(a*(a+b))+(b-a)*d.y[i]/(a*b)+a*d.y[i+1]/(b*(a+b));}
        const double density=derivative?cvDensity(derivative,d.epsilon,d.constants.q_C):std::numeric_limits<double>::quiet_NaN();profile.push_back(density);r.profile.quality.push_back(!std::isfinite(density)?"zero_slope":density<=0?"nonphysical_density":"valid");
    }
    r.residuals=std::make_shared<const std::vector<double>>(residuals);r.profile.W_m=std::make_shared<const std::vector<double>>(widths);r.profile.N_m3=std::make_shared<const std::vector<double>>(profile);r.profile.present={"W_m","N_m3","quality"};
    const double target=o.as_bias_V.value_or(0),fitY=f.intercept+f.slope*target;
    if(!std::isfinite(target))throw std::invalid_argument("Invalid AS bias");
    r.x_d_fit.bias_V=target;r.x_d_fit.estimator="CV-linear-fit; no extrapolation";
    if(target>=*std::min_element(d.v.begin(),d.v.end()) && target<=*std::max_element(d.v.begin(),d.v.end()) && fitY>0) {
        const double w=d.epsilon*std::sqrt(fitY);r.x_d_fit.value_m=w;r.x_d_fit.standard_error_m=se(d.epsilon*d.epsilon/(2*w),d.epsilon*d.epsilon*target/(2*w));
    }
    r.x_d_fit.uncertainty_status=r.x_d_fit.standard_error_m?"residual_covariance":"unavailable";r.x_d_fit.present={"bias_V","value_m","standard_error_m","uncertainty_status","estimator"};
    r.x_d=Width(m,xd,o,d,result);
    if(o.cv_range) {
        ValidateThresholds(*o.cv_range);const auto full=Prepare(m,o,false,false);
        const auto a=std::find(full.rows.begin(),full.rows.end(),d.rows.front()),b=std::find(full.rows.begin(),full.rows.end(),d.rows.back());
        r.cv_quality=Quality(full,std::distance(full.rows.begin(),a),std::distance(full.rows.begin(),b)+1,*o.cv_range);r.include("cv_quality");
        if(!r.cv_quality->admissible && !o.cv_range->manual_override)throw std::invalid_argument("Needs input: selected Auto window no longer meets thresholds");
        if(o.cv_range->manual_override && (o.cv_range->decision=="auto" || o.cv_range->reason.empty()))throw std::invalid_argument("Manual override requires a reason");
        r.diagnostics.emplace_back("Experimental range assessment; thresholds require lab calibration; boundary sensitivity is not a confidence interval");
    }
    auto plot=[&](const char* name,const char* x,const char* y,std::vector<AnalysisCurveData> curves){AnalysisPlotData p;p.name=name;p.xLabel=x;p.yLabel=y;p.curves=std::move(curves);result.plots.push_back(std::move(p));};
    const auto& rawV=Column(m,"V","V");const bool raw=m.metadata.kind=="CVSweep";
    const auto& values=Column(m,raw?"C":"A2_C02",raw?"F":"m^4/F^2");
    std::vector<double> rawC,rawY;rawC.reserve(values.size());rawY.reserve(values.size());
    for(double value:values){const double c=raw?value:(value>0?m.metadata.normalization_area_m2.value_or(d.area)/std::sqrt(value):std::numeric_limits<double>::quiet_NaN());rawC.push_back(c);rawY.push_back(c>0?areaInverseCapacitanceSquared(c,d.area):std::numeric_limits<double>::quiet_NaN());}
    plot("C-V","Voltage (V)","Capacitance (F)",{{"raw (masks retained)",rawV,std::move(rawC)},{"selected",d.v,d.c}});
    plot("CV fit","Voltage (V)","A2/C2 (m4/F2)",{{"raw (masks retained)",rawV,std::move(rawY)},{"selected",d.v,d.y},{"fit",d.v,std::move(fitted),true}});
    plot("CV profile","Width (m)","N_CV (m^-3)",{{"CV",widths,profile}});
    if(m.metadata.kind=="DLCPProfile")result.plots.back().curves.push_back({"DLCP",Column(m,"W","m"),Column(m,"N_DL","m^-3")});
    plot("CV residuals","Voltage (V)","Residual (m4/F2)",{{"residuals",d.v,std::move(residuals)}});
    r.present.insert({"type","model","kernel_version","settings","constants","material","status","computed_status","diagnostics","slope","intercept","dof","sum_squared_residuals","covariance","V_int_V","V_int_standard_error_V","N_m3","E_F_eV","N_standard_error_m3","selected_row_ids","residuals","profile","residual_unit","coefficient_order","covariance_scaling","x_d_fit","uncertainty_scope","x_d"});
    context.ThrowIfCancellationRequested();return result;
}
std::optional<double> CVBuiltInVoltage(double vint,const std::string& model,std::optional<double> temperature_K,double kappa_eV_K) {
    if(model=="none")return vint;  // depletion approximation: Vbi = Vint
    if(model=="kT/q")return temperature_K && *temperature_K>0?std::optional(vint+kappa_eV_K**temperature_K):std::nullopt;  // Heath-Zabierowski, CVMeasurement.pdf p. 98-99
    if(model.empty())return {};
    throw std::invalid_argument("Unknown Vbi model: "+model+" (use \"kT/q\" or \"none\")");
}
AnalysisConstants CapLabKernelConstants(const AnalysisSettings& o){return Constants(o,"CODATA 2022 / SI; SST-Physics constants.hpp");}
AnalysisMaterial CapLabMaterial(const AnalysisMeasurementData& m,const AnalysisSettings& o){return Material(m,o);}
}
