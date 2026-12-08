#include "Core/dspch.hpp"
#include "Domain/CapLabWalterAuto.hpp"
#include <sst/math/signal.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <random>

namespace SST::Prototypes::CapLab {
namespace {
constexpr double kNaN=std::numeric_limits<double>::quiet_NaN();
std::size_t Column(const AnalysisMeasurementData& m,const char* name) {
    const auto i=std::find(m.metadata.names.begin(),m.metadata.names.end(),name);
    if(i==m.metadata.names.end())throw std::invalid_argument(std::string("Missing column ")+name);
    return static_cast<std::size_t>(std::distance(m.metadata.names.begin(),i));
}
AnalysisMeasurementData WithColumn(const AnalysisMeasurementData& m,std::size_t index,std::vector<double> values) {
    auto out=m;out.columns[index]=std::make_shared<const std::vector<double>>(std::move(values));return out;
}
// sigma_C from the second differences of C over ln f in the order of increasing frequency.
double EstimateNoise(const AnalysisMeasurementData& m) {
    const auto& f=*m.columns[Column(m,"f")];const auto& c=*m.columns[Column(m,"C")];
    std::vector<std::size_t> order(f.size());for(std::size_t i=0;i<order.size();++i)order[i]=i;
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return f[a]<f[b];});
    std::vector<double> x,y;for(const auto i:order){x.push_back(std::log(f[i]));y.push_back(c[i]);}
    return sst::math::noiseSigmaSecondDifference(x,y);
}
double Quantile(std::vector<double> v,double q) {
    std::sort(v.begin(),v.end());const double pos=q*static_cast<double>(v.size()-1);
    const auto lo=static_cast<std::size_t>(std::floor(pos));const auto hi=std::min(v.size()-1,lo+1);
    return v[lo]+(pos-static_cast<double>(lo))*(v[hi]-v[lo]);
}
WalterAutoWindow Window(const AnalysisSpectrum& s,double fraction) {
    WalterAutoWindow w;w.measurement_id=s.measurement_id.value_or(0);
    const auto& e=AnalysisValues(s.energy_eV);const auto& d=AnalysisValues(s.density_cm3_eV);
    std::size_t peak=0;double best=-1;
    for(std::size_t i=0;i<d.size();++i)if(std::isfinite(d[i]) && d[i]>best){best=d[i];peak=i;}
    if(best<=0)return w;
    std::size_t lo=peak,hi=peak;
    while(lo>0 && std::isfinite(d[lo-1]) && d[lo-1]>=fraction*best)--lo;
    while(hi+1<d.size() && std::isfinite(d[hi+1]) && d[hi+1]>=fraction*best)++hi;
    w.found=true;w.lo_eV=std::min(e[lo],e[hi]);w.hi_eV=std::max(e[lo],e[hi]);
    w.partial=lo==0 || hi+1==d.size();
    return w;
}
}

AnalysisMeasurementData SmoothCapacitance(const AnalysisMeasurementData& m,const AnalysisSmoothing& smoothing) {
    if(smoothing.method.empty() || smoothing.method=="none")return m;
    if(smoothing.method!="Savitzky-Golay")throw std::invalid_argument("Unknown smoothing method");
    const auto ci=Column(m,"C");const auto& f=*m.columns[Column(m,"f")];const auto& c=*m.columns[ci];
    const auto n=static_cast<int>(c.size());
    if(smoothing.window<3 || smoothing.window%2!=1 || smoothing.window>n || smoothing.degree<0 || smoothing.degree>=smoothing.window)
        throw std::invalid_argument("Invalid Savitzky-Golay window/degree");
    // Smoothing runs in ascending-frequency order (the order the Walter kernel uses) and is mapped back to the rows.
    std::vector<std::size_t> order(c.size());for(std::size_t i=0;i<order.size();++i)order[i]=i;
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return f[a]<f[b];});
    std::vector<double> sorted;for(const auto i:order)sorted.push_back(c[i]);
    const auto smooth=sst::math::savitzkyGolay(sorted,smoothing.window,smoothing.degree);
    std::vector<double> out(c.size());for(std::size_t k=0;k<order.size();++k)out[order[k]]=smooth[k];
    return WithColumn(m,ci,std::move(out));
}

WalterAutoResult RunWalterAuto(const AnalysisMeasurementData& anchor,const AnalysisSettings& options,const AnalysisMeasurementData& xd,
    const std::vector<AnalysisMeasurementData>& measurements,const WalterAutoSettings& settings,JobContext& context) {
    if(settings.realizations<8)throw std::invalid_argument("Walter Auto needs at least 8 noise realisations");
    WalterAutoResult out;
    std::vector<AnalysisMeasurementData> smooth;for(const auto& m:measurements)smooth.push_back(SmoothCapacitance(m,settings.smoothing));
    const auto smoothAnchor=SmoothCapacitance(anchor,settings.smoothing);
    out.result=AnalyzeWalter(smoothAnchor,options,xd,smooth,{},context);
    std::mt19937_64 rng(settings.seed);std::normal_distribution<double> gauss(0,1);
    const double q=(1-settings.band_fraction)/2;
    for(const auto& spectrum:out.result.record.spectra) {
        context.ThrowIfCancellationRequested();
        const auto source=std::find_if(measurements.begin(),measurements.end(),[&](const auto& m){return m.metadata.id==spectrum.measurement_id;});
        if(source==measurements.end())continue;
        WalterAutoBand band;band.measurement_id=spectrum.measurement_id.value_or(0);band.temperature_K=spectrum.temperature_K.value_or(0);
        double sigma=settings.sigma_C_F.value_or(EstimateNoise(*source));
        if(!std::isfinite(sigma) || sigma<=0){out.warnings.push_back("No usable capacitance noise estimate for measurement "+std::to_string(band.measurement_id)+"; no band");sigma=0;}
        band.sigma_C_F=sigma;band.energy_eV=AnalysisValues(spectrum.energy_eV);band.density=AnalysisValues(spectrum.density_cm3_eV);band.row_ids=spectrum.row_ids;
        const auto n=band.row_ids.size();
        band.lower.assign(n,kNaN);band.upper.assign(n,kNaN);band.valid_fraction.assign(n,0);
        if(sigma>0) {
            std::map<Id,std::vector<double>> samples;
            const auto ci=Column(*source,"C");const auto& c=*source->columns[ci];
            for(int r=0;r<settings.realizations;++r) {
                std::vector<double> noisy(c.size());for(std::size_t i=0;i<c.size();++i)noisy[i]=c[i]+sigma*gauss(rng);
                auto perturbed=SmoothCapacitance(WithColumn(*source,ci,std::move(noisy)),settings.smoothing);
                try {
                    const auto run=AnalyzeWalter(perturbed,options,xd,{perturbed},{},context);
                    for(const auto& s:run.record.spectra) {
                        const auto& d=AnalysisValues(s.density_cm3_eV);
                        for(std::size_t k=0;k<s.row_ids.size();++k)if(s.quality[k]=="valid" && std::isfinite(d[k]))samples[s.row_ids[k]].push_back(d[k]);
                    }
                } catch(const JobCancelledException&) {throw;}
                catch(const std::exception&) {}   // a realisation outside the domain counts as invalid for its points
            }
            for(std::size_t k=0;k<n;++k) {
                const auto it=samples.find(band.row_ids[k]);
                band.valid_fraction[k]=it==samples.end()?0.:static_cast<double>(it->second.size())/settings.realizations;
                if(band.valid_fraction[k]<settings.min_valid_fraction){++band.unstable_points;continue;}
                band.lower[k]=Quantile(it->second,q);band.upper[k]=Quantile(it->second,1-q);
            }
        }
        const auto tText=std::to_string(static_cast<int>(band.temperature_K))+" K";
        if(band.unstable_points>0)out.warnings.push_back(std::to_string(band.unstable_points)+" unstable point(s) at "+tText+" have no band (denominator near zero or outside the model domain in many realisations)");
        out.bands.push_back(std::move(band));
        const auto window=Window(spectrum,settings.feature_fraction);
        if(!window.found)out.warnings.push_back("No feature found for the integration window at "+tText);
        else if(window.partial)out.warnings.push_back("The feature at "+tText+" touches the edge of the energy coverage; the integral would be partial");
        out.windows.push_back(window);
    }
    out.warnings.push_back("Band includes capacitance noise only; V_b, E_F and the emission prefactor uncertainty are not propagated");
    return out;
}
}
