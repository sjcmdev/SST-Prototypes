#include "Core/dspch.hpp"
#include "Domain/CapLabASPeaks.hpp"
#include <sst/math/gaussian_sum.hpp>
#include <sst/math/signal.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace SST::Prototypes::CapLab {
namespace {
constexpr double kFwhmPerSigma=2.3548200450309493,kLn10=2.302585092994046;

struct Samples { std::vector<double> x,y; std::vector<std::size_t> origin; };
Samples Finite(std::span<const double> f,std::span<const double> s) {
    Samples out;
    for(std::size_t i=0;i<f.size() && i<s.size();++i)if(std::isfinite(s[i]) && f[i]>0 && std::isfinite(f[i])){out.x.push_back(std::log(f[i]));out.y.push_back(s[i]);out.origin.push_back(i);}
    return out;
}
std::vector<double> MovingAverage(const std::vector<double>& y,std::size_t k) {
    std::vector<double> out(y.size());const auto h=k/2;
    for(std::size_t i=0;i<y.size();++i){
        const auto a=i>=h?i-h:0,b=std::min(y.size()-1,i+h);double sum=0;for(auto j=a;j<=b;++j)sum+=y[j];out[i]=sum/static_cast<double>(b-a+1);
    }
    return out;
}
// Fraction of light-smoothing variants in which a peak survives near `index` with at least half the required prominence.
double Persistence(const std::vector<double>& x,const std::vector<double>& y,std::size_t index,double sigma,double minSnr) {
    int survived=0,total=0;
    for(const std::size_t k:{3u,5u}) {
        if(y.size()<k+4)continue;
        ++total;const auto smooth=MovingAverage(y,k);
        const auto peaks=sst::math::findPeaks(smooth,1);const auto prominence=sst::math::peakProminences(smooth,peaks);
        for(std::size_t i=0;i<peaks.size();++i){
            const auto distance=peaks[i]>index?peaks[i]-index:index-peaks[i];
            if(distance<=k/2+1 && prominence[i]>=.5*minSnr*sigma){++survived;break;}
        }
    }
    (void)x;
    return total?static_cast<double>(survived)/total:1.;
}
sst::math::GaussianComponent StartAt(const Samples& s,double lnF,double fwhmDecades,double noise) {
    // Amplitude from the nearest sample (never below the noise floor so the start is inside the bounds).
    std::size_t nearest=0;for(std::size_t i=1;i<s.x.size();++i)if(std::abs(s.x[i]-lnF)<std::abs(s.x[nearest]-lnF))nearest=i;
    return {std::max(s.y[nearest],3*noise),lnF,fwhmDecades*kLn10/kFwhmPerSigma};
}
}

ASPeakDetection DetectASPeaks(std::span<const double> f,std::span<const double> spectrum,const ASPeakSettings& settings) {
    ASPeakDetection out;const auto s=Finite(f,spectrum);
    out.noise_sigma=sst::math::noiseSigmaSecondDifference(s.x,s.y);
    if(s.x.size()<7 || !std::isfinite(out.noise_sigma) || !(out.noise_sigma>0))return out;
    const auto peaks=sst::math::findPeaks(s.y,1);
    const auto prominence=sst::math::peakProminences(s.y,peaks);
    const auto widths=sst::math::peakWidths(s.x,s.y,peaks,prominence);
    for(std::size_t k=0;k<peaks.size();++k) {
        const auto i=peaks[k];ASPeakInfo info;info.index=s.origin[i];info.height=s.y[i];info.prominence=prominence[k];
        info.snr=prominence[k]/out.noise_sigma;info.width_decades=widths[k].width()/kLn10;
        info.f_low_Hz=std::exp(widths[k].left);info.f_high_Hz=std::exp(widths[k].right);
        // Three-point parabola in ln f refines the apex; the sample stays the row anchor.
        double lnF=s.x[i];
        if(i>0 && i+1<s.x.size()) {
            const double x[3]{s.x[i-1]-s.x[i],0.,s.x[i+1]-s.x[i]},y[3]{s.y[i-1],s.y[i],s.y[i+1]};
            const auto fit=sst::math::polynomialFit(x,y,2);
            if(fit.coefficients[2]<0){const double offset=-fit.coefficients[1]/(2*fit.coefficients[2]);if(x[0]<=offset && offset<=x[2])lnF+=offset;}
        }
        info.frequency_Hz=std::exp(lnF);
        info.persistence=Persistence(s.x,s.y,i,out.noise_sigma,settings.min_snr);
        std::string why;
        if(info.snr<settings.min_snr)why="prominence/noise "+std::to_string(info.snr)+" below "+std::to_string(settings.min_snr);
        else if(widths[k].leftClipped || widths[k].rightClipped)why="half-prominence width reaches the data edge (peak not bounded on both sides)";
        else if(info.width_decades<settings.min_width_decades)why="width "+std::to_string(info.width_decades)+" decades below "+std::to_string(settings.min_width_decades);
        else if(info.persistence<settings.min_persistence)why="not stable under light smoothing (persistence "+std::to_string(info.persistence)+")";
        info.reason=why;info.accepted=info.reason.empty();
        if(info.accepted)info.reason="prominence/noise "+std::to_string(info.snr).substr(0,6)+", width "+std::to_string(info.width_decades).substr(0,5)+" decades";
        out.peaks.push_back(std::move(info));
    }
    std::stable_sort(out.peaks.begin(),out.peaks.end(),[](const auto& a,const auto& b){return a.accepted!=b.accepted?a.accepted:a.prominence>b.prominence;});
    int accepted=0;
    for(auto& p:out.peaks)if(p.accepted && ++accepted>settings.max_peaks){p.accepted=false;p.reason="beyond max_peaks (lower prominence)";}
    return out;
}

namespace {
struct Trial { sst::math::GaussianSumFit fit; bool eligible=false; std::string why; };
ASGaussianComponent Component(const sst::math::GaussianSumFit& fit,std::size_t k) {
    const auto& c=fit.components[k];ASGaussianComponent out;
    out.amplitude_F=c.amplitude;out.mean_ln_f=c.mean;out.sigma_ln_f=c.sigma;out.frequency_Hz=std::exp(c.mean);out.fwhm_decades=kFwhmPerSigma*c.sigma/kLn10;
    if(fit.covarianceStatus==sst::math::GaussianCovariance::Available) {
        out.amplitude_standard_error_F=fit.standardError(3*k);out.mean_standard_error=fit.standardError(3*k+1);out.sigma_standard_error=fit.standardError(3*k+2);
        out.ln_frequency_standard_error=out.mean_standard_error;           // mean is ln f
        out.frequency_standard_error_Hz=out.frequency_Hz*(*out.mean_standard_error); // first-order propagation f=exp(mu)
    } else {
        out.amplitude_standard_error_F=out.mean_standard_error=out.sigma_standard_error=out.ln_frequency_standard_error=out.frequency_standard_error_Hz=std::nullopt;
    }
    return out;
}
const char* CovarianceName(sst::math::GaussianCovariance s) {
    using C=sst::math::GaussianCovariance;
    return s==C::Available?"available":s==C::ActiveBound?"unavailable: parameter on a bound":s==C::RankDeficient?"unavailable: components not separable (singular Jacobian)":"unavailable: no degrees of freedom";
}
}

ASGaussianFit FitASGaussians(std::span<const double> f,std::span<const double> spectrum,const ASPeakDetection& detection,
    const ASGaussianSettings& settings,const std::function<bool()>& cancelled) {
    ASGaussianFit out;out.spectrum=settings.spectrum;out.noise_sigma=detection.noise_sigma;
    out.uncertainty_scope="1 standard error from residual covariance of the Gaussian fit (relative sigma); noise assumed white, temperature held fixed";
    const auto s=Finite(f,spectrum);
    if(s.x.size()<8 || !std::isfinite(detection.noise_sigma) || !(detection.noise_sigma>0)){out.status="too_few_points";out.notes.emplace_back("Needs at least 8 finite spectrum samples and a noise estimate");return out;}
    const double noise=detection.noise_sigma;
    const int maxK=std::clamp(settings.max_components,1,8);
    sst::math::GaussianSumOptions options;options.baseline=settings.baseline;
    std::vector<const ASPeakInfo*> accepted;for(const auto& p:detection.peaks)if(p.accepted)accepted.push_back(&p);
    auto nearestWidth=[&](double lnF){
        double best=1.,distance=.5*kLn10;
        for(const auto* p:accepted)if(std::abs(std::log(p->frequency_Hz)-lnF)<distance){distance=std::abs(std::log(p->frequency_Hz)-lnF);best=p->width_decades;}
        return best;
    };
    auto run=[&](std::vector<sst::math::GaussianComponent> starts) {
        Trial t;t.fit=sst::math::fitGaussianSum(s.x,s.y,starts,options,cancelled);
        if(t.fit.status==sst::math::GaussianSumStatus::Cancelled){t.why="cancelled";return t;}
        if(t.fit.status==sst::math::GaussianSumStatus::InvalidInput){t.why=t.fit.message;return t;}
        t.eligible=true;
        for(std::size_t a=0;a<t.fit.components.size() && t.eligible;++a) {
            const auto& c=t.fit.components[a];
            if(c.amplitude<3*noise){t.eligible=false;t.why="component amplitude below 3x noise";}
            for(std::size_t b=a+1;b<t.fit.components.size() && t.eligible;++b)
                if(std::abs(c.mean-t.fit.components[b].mean)<std::min(c.sigma,t.fit.components[b].sigma)){t.eligible=false;t.why="components closer than one sigma (not resolvable)";}
        }
        return t;
    };
    std::optional<Trial> chosen;
    if(!settings.component_frequencies_Hz.empty()) {
        std::vector<sst::math::GaussianComponent> starts;
        for(double hz:settings.component_frequencies_Hz) {
            if(!(hz>0) || !std::isfinite(hz)){out.status="fit_failed";out.notes.emplace_back("Component frequencies must be positive");return out;}
            starts.push_back(StartAt(s,std::log(hz),nearestWidth(std::log(hz)),noise));
        }
        if(starts.size()>8){out.status="fit_failed";out.notes.emplace_back("At most 8 components");return out;}
        out.selection="manual";chosen=run(std::move(starts));
        if(chosen->fit.status==sst::math::GaussianSumStatus::Cancelled){out.status="cancelled";return out;}
        if(!chosen->eligible)out.notes.push_back("Manual list kept although: "+chosen->why);
        out.bic_by_count.assign(static_cast<std::size_t>(maxK),std::numeric_limits<double>::quiet_NaN());
    } else {
        if(accepted.empty()){out.status="no_peaks";out.notes.emplace_back("No accepted peak: nothing to start from. Relax the peak thresholds or add a component manually");return out;}
        out.selection="BIC";out.bic_by_count.assign(static_cast<std::size_t>(maxK),std::numeric_limits<double>::quiet_NaN());
        for(int k=1;k<=maxK;++k) {
            std::vector<sst::math::GaussianComponent> starts;
            for(int i=0;i<k && i<static_cast<int>(accepted.size());++i)starts.push_back(StartAt(s,std::log(accepted[i]->frequency_Hz),accepted[i]->width_decades,noise));
            if(static_cast<int>(starts.size())<k)break; // no more accepted peaks to seed a further component
            auto trial=run(std::move(starts));
            if(trial.fit.status==sst::math::GaussianSumStatus::Cancelled){out.status="cancelled";return out;}
            if(trial.fit.status!=sst::math::GaussianSumStatus::Success && trial.fit.status!=sst::math::GaussianSumStatus::Nonconvergence)continue;
            out.bic_by_count[k-1]=trial.fit.bic;
            if(!trial.eligible){out.notes.push_back(std::to_string(k)+" components not eligible: "+trial.why);continue;}
            if(!chosen || trial.fit.bic<chosen->fit.bic)chosen=std::move(trial);
        }
        if(!chosen){out.status="fit_failed";out.notes.emplace_back("No eligible fit for any component count");return out;}
    }
    auto& fit=chosen->fit;
    if(fit.status==sst::math::GaussianSumStatus::Nonconvergence)out.notes.emplace_back("Levenberg-Marquardt did not reach the tolerance; standard errors are indicative");
    // Components ordered by frequency; the covariance blocks follow the same order.
    std::vector<std::size_t> order(fit.components.size());std::iota(order.begin(),order.end(),0);
    std::sort(order.begin(),order.end(),[&](auto a,auto b){return fit.components[a].mean<fit.components[b].mean;});
    for(const auto k:order)out.components.push_back(Component(fit,k));
    out.components_selected=static_cast<int>(fit.components.size());out.status="ok";
    out.dof=fit.dof;out.rss=fit.rss;out.bic=fit.bic;out.baseline=fit.baseline;out.covariance_status=CovarianceName(fit.covarianceStatus);
    if(out.selection=="manual" && out.components_selected<=maxK)out.bic_by_count[static_cast<std::size_t>(out.components_selected-1)]=fit.bic;
    out.ln_frequency=std::make_shared<const std::vector<double>>(s.x);out.spectrum_values=std::make_shared<const std::vector<double>>(s.y);
    out.fitted=std::make_shared<const std::vector<double>>(fit.fitted);out.residuals=std::make_shared<const std::vector<double>>(fit.residuals);
    if(fit.covarianceStatus==sst::math::GaussianCovariance::Available) {
        const auto p=3*fit.components.size()+(settings.baseline?1:0);std::vector<double> sorted(p*p);
        auto index=[&](std::size_t i){return i<3*order.size()?3*order[i/3]+i%3:i;};
        for(std::size_t a=0;a<p;++a)for(std::size_t b=0;b<p;++b)sorted[a*p+b]=fit.covariance[index(a)*p+index(b)];
        out.covariance=std::make_shared<const std::vector<double>>(std::move(sorted));
    }
    else out.notes.push_back(std::string("Standard errors ")+CovarianceName(fit.covarianceStatus)+"; f_t uncertainty not propagated");
    return out;
}
}
