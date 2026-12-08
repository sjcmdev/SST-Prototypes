#include "Core/dspch.hpp"
#include "Domain/CapLabBranchTracking.hpp"
#include <sst/math/linear_fit.hpp>
#include <sst/physics/arrhenius.hpp>
#include <sst/physics/capacitance.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace SST::Prototypes::CapLab {
namespace {
double X(const BranchPoint& p){return 1/p.temperature_K;}
double Y(const BranchPoint& p){return std::log(2*std::numbers::pi*p.frequency_Hz/(p.temperature_K*p.temperature_K));}   // ln(omega / T^2)
double Sigma(const BranchPoint& p,const BranchSettings& s) {
    const double se=std::isfinite(p.ln_f_standard_error) && p.ln_f_standard_error>0?p.ln_f_standard_error:0.;
    return std::sqrt(se*se+s.sigma_floor_ln_f*s.sigma_floor_ln_f);
}
struct Line {
    bool ok=false;double intercept=0,slope=0,v00=0,v01=0,v11=0;
    double At(double x) const {return intercept+slope*x;}
    double Variance(double x) const {return v00+2*x*v01+x*x*v11;}
};
Line FitLine(const std::vector<const BranchPoint*>& points,const BranchSettings& s,std::optional<std::size_t> skip={}) {
    std::vector<double> x,y,sigma;
    for(std::size_t i=0;i<points.size();++i){if(skip && *skip==i)continue;x.push_back(X(*points[i]));y.push_back(Y(*points[i]));sigma.push_back(Sigma(*points[i],s));}
    Line line;if(x.size()<2)return line;
    const auto fit=sst::math::weightedLinearFit(x,y,sigma,true);
    if(fit.status!=sst::math::LinearFitStatus::Success || !std::isfinite(fit.slope) || !std::isfinite(fit.covariance[0]))return line;
    line.ok=true;line.intercept=fit.intercept;line.slope=fit.slope;line.v00=fit.covariance[0];line.v01=fit.covariance[1];line.v11=fit.covariance[3];
    return line;
}
std::optional<BranchFit> MakeFit(const std::vector<const BranchPoint*>& points) {
    if(points.size()<3)return std::nullopt;
    std::vector<double> t,rate,sigma;bool weighted=true;
    for(const auto* p:points){
        t.push_back(p->temperature_K);rate.push_back(2*std::numbers::pi*p->frequency_Hz);
        if(std::isfinite(p->ln_f_standard_error) && p->ln_f_standard_error>0)sigma.push_back(p->ln_f_standard_error);else weighted=false;
    }
    const auto fit=sst::physics::fitArrhenius(t,rate,weighted?std::span<const double>(sigma):std::span<const double>{},weighted);
    const auto& l=fit.linearFit;
    if(l.status!=sst::math::LinearFitStatus::Success || !std::isfinite(fit.activationEnergyEv) || !(fit.prefactor>0))return std::nullopt;
    BranchFit out;out.E_a_eV=fit.activationEnergyEv;out.prefactor=fit.prefactor;out.dof=l.degreesOfFreedom;out.weighted=weighted;
    if(std::isfinite(fit.covariance[0]) && fit.covariance[0]>=0)out.E_a_standard_error_eV=std::sqrt(fit.covariance[0]);
    if(std::isfinite(fit.covariance[3]) && fit.covariance[3]>=0)out.prefactor_standard_error=std::sqrt(fit.covariance[3]);
    if(weighted && l.degreesOfFreedom>0)out.reduced_chi2=l.chiSquared/l.degreesOfFreedom;
    return out;
}
struct Layer {Id measurement_id=0;double temperature_K=0;std::vector<std::size_t> points;};
}

const char* BranchStatusName(BranchStatus s) {
    switch(s){case BranchStatus::Proposed:return "proposed";case BranchStatus::NeedsReview:return "needs review";case BranchStatus::TooShort:return "too short";}
    return "?";
}

BranchProposal TrackArrheniusBranches(std::span<const BranchPoint> points,const BranchSettings& s) {
    BranchProposal out;
    std::vector<BranchPoint> data;
    for(const auto& p:points){
        if(std::isfinite(p.temperature_K) && p.temperature_K>0 && std::isfinite(p.frequency_Hz) && p.frequency_Hz>0)data.push_back(p);
        else out.warnings.push_back("component of measurement "+std::to_string(p.measurement_id)+" ignored: temperature or frequency is not positive and finite");
    }
    std::vector<Layer> layers;
    {
        std::vector<Id> ids;for(const auto& p:data)if(std::find(ids.begin(),ids.end(),p.measurement_id)==ids.end())ids.push_back(p.measurement_id);
        for(auto id:ids){Layer l;l.measurement_id=id;for(std::size_t i=0;i<data.size();++i)if(data[i].measurement_id==id){l.temperature_K=data[i].temperature_K;l.points.push_back(i);}layers.push_back(std::move(l));}
        std::stable_sort(layers.begin(),layers.end(),[](const auto& a,const auto& b){return a.temperature_K!=b.temperature_K?a.temperature_K<b.temperature_K:a.measurement_id<b.measurement_id;});
    }
    out.layers=static_cast<int>(layers.size());
    // Typical spacing of the measured temperatures: a larger jump between neighbouring layers means missing layers (counted as misses, never bridged silently).
    double spacing=0;
    {std::vector<double> steps;for(std::size_t l=1;l<layers.size();++l)if(layers[l].temperature_K>layers[l-1].temperature_K)steps.push_back(layers[l].temperature_K-layers[l-1].temperature_K);
     if(!steps.empty()){std::sort(steps.begin(),steps.end());spacing=steps[steps.size()/2];}}
    std::vector<std::size_t> layerOf(data.size());
    for(std::size_t l=0;l<layers.size();++l)for(auto i:layers[l].points)layerOf[i]=l;
    std::vector<char> used(data.size(),0),tried(data.size(),0),ambiguous(data.size(),0);
    const double kB=sst::physics::k_B_over_q;

    auto grow=[&](std::size_t seed)->std::vector<std::size_t> {
        std::vector<std::size_t> branch{seed};used[seed]=1;
        auto members=[&]{std::vector<const BranchPoint*> v;for(auto i:branch)v.push_back(&data[i]);return v;};
        for(const int direction:{+1,-1}) {
            long layer=static_cast<long>(layerOf[seed])+direction;int misses=0;double previousT=layers[layerOf[seed]].temperature_K;
            while(layer>=0 && layer<static_cast<long>(layers.size()) && misses<=s.max_missing_layers) {
                const double gap=std::abs(layers[layer].temperature_K-previousT);
                if(spacing>0 && gap>1.5*spacing)misses+=static_cast<int>(std::lround(gap/spacing))-1;
                previousT=layers[layer].temperature_K;
                if(misses>s.max_missing_layers)break;
                struct Choice {std::size_t index;double score;};
                std::vector<Choice> valid;
                const auto current=members();
                const Line line=current.size()>=3?FitLine(current,s):Line{};
                for(auto i:layers[layer].points) {
                    if(used[i])continue;
                    const auto& c=data[i];
                    if(current.size()==1) {
                        // first step has no line yet: the implied activation energy must be physical
                        const double dx=X(c)-X(data[seed]),dy=Y(c)-Y(data[seed]);
                        if(dx==0)continue;
                        const double energy=-dy/dx*kB;
                        if(energy>0 && energy<=s.max_activation_energy_eV)valid.push_back({i,std::abs(dy)});
                    } else {
                        double predicted,variance;
                        if(line.ok){predicted=line.At(X(c));variance=line.Variance(X(c));}
                        else {   // two points: straight extrapolation, deliberately wide
                            const auto& a=*current[0];const auto& b=*current[1];
                            if(X(a)==X(b))continue;
                            const double slope=(Y(b)-Y(a))/(X(b)-X(a));predicted=Y(b)+slope*(X(c)-X(b));variance=std::pow(2*s.sigma_floor_ln_f,2);
                        }
                        const double score=std::abs(Y(c)-predicted)/std::sqrt(Sigma(c,s)*Sigma(c,s)+variance);
                        if(score<=s.gate_sigma)valid.push_back({i,score});
                    }
                }
                if(valid.empty()){++misses;layer+=direction;continue;}
                std::stable_sort(valid.begin(),valid.end(),[&](const auto& a,const auto& b){return a.score!=b.score?a.score<b.score:data[a.index].frequency_Hz<data[b.index].frequency_Hz;});
                const bool unclear=valid.size()>1 && (current.size()==1 || valid[1].score-valid[0].score<1.0);
                branch.push_back(valid.front().index);used[valid.front().index]=1;ambiguous[valid.front().index]=unclear;
                misses=0;layer+=direction;
            }
        }
        return branch;
    };
    auto describe=[&](std::vector<std::size_t> branch,int index)->ArrheniusBranch {
        std::sort(branch.begin(),branch.end(),[&](auto a,auto b){
            if(data[a].temperature_K!=data[b].temperature_K)return data[a].temperature_K<data[b].temperature_K;
            if(data[a].measurement_id!=data[b].measurement_id)return data[a].measurement_id<data[b].measurement_id;
            return data[a].row_id!=data[b].row_id?data[a].row_id<data[b].row_id:data[a].frequency_Hz<data[b].frequency_Hz;});
        ArrheniusBranch b;b.index=index;
        std::vector<const BranchPoint*> members;for(auto i:branch)members.push_back(&data[i]);
        const Line line=FitLine(members,s);
        for(std::size_t k=0;k<branch.size();++k) {
            BranchPointInfo info;info.point=data[branch[k]];info.inverse_temperature_K=X(info.point);info.log_rate=Y(info.point);info.ambiguous=ambiguous[branch[k]];
            if(line.ok)info.residual=info.log_rate-line.At(info.inverse_temperature_K);
            if(members.size()>=4) {   // leave-one-out: the point must agree with the line fitted without it
                const Line without=FitLine(members,s,k);
                if(without.ok){
                    const double sigma=Sigma(info.point,s);
                    info.loo_standardised=(info.log_rate-without.At(info.inverse_temperature_K))/std::sqrt(sigma*sigma+without.Variance(info.inverse_temperature_K));
                    info.proposed_outlier=std::abs(info.loo_standardised)>s.outlier_sigma;
                }
            }
            if(info.ambiguous)info.note="another component also fits this temperature";
            if(info.proposed_outlier)info.note+=(info.note.empty()?"":"; ")+std::string("leave-one-out residual ")+std::to_string(info.loo_standardised).substr(0,5)+" sigma";
            b.points.push_back(std::move(info));
        }
        if(static_cast<int>(members.size())<s.min_points){b.status=BranchStatus::TooShort;b.notes.push_back("fewer than "+std::to_string(s.min_points)+" points");return b;}
        b.fit=MakeFit(members);
        std::vector<const BranchPoint*> kept;int outliers=0,ambiguousPoints=0;
        for(std::size_t k=0;k<branch.size();++k){if(b.points[k].proposed_outlier)++outliers;else kept.push_back(members[k]);ambiguousPoints+=b.points[k].ambiguous;}
        if(outliers){
            b.fit_without_outliers=MakeFit(kept);
            b.notes.push_back(std::to_string(outliers)+" proposed outlier(s); they stay enabled until you decide");
        }
        if(members.size()==3)b.notes.push_back("three points: outliers cannot be assessed (needs four)");
        if(ambiguousPoints)b.notes.push_back(std::to_string(ambiguousPoints)+" step(s) had several equally good components");
        if(b.fit && b.fit->E_a_eV<=0)b.notes.push_back("non-positive apparent activation energy: not a thermally activated branch as fitted");
        if(b.fit && b.fit->weighted && b.fit->dof>0 && b.fit->reduced_chi2>5)b.notes.push_back("scatter exceeds the fitted frequency uncertainties (reduced chi^2 "+std::to_string(b.fit->reduced_chi2).substr(0,5)+")");
        b.status=b.notes.empty()?BranchStatus::Proposed:BranchStatus::NeedsReview;
        if(members.size()==3 && b.notes.size()==1 && b.notes.front().rfind("three points",0)==0)b.status=BranchStatus::Proposed;   // the only note is the missing outlier check
        return b;
    };

    if(!s.seeds.empty()) {
        for(const auto& [t,f]:s.seeds) {
            std::optional<std::size_t> best;double bestDistance=1e300;
            for(std::size_t l=0;l<layers.size();++l){
                if(std::abs(layers[l].temperature_K-t)>1.0)continue;
                for(auto i:layers[l].points){
                    if(used[i])continue;const double d=std::abs(std::log(data[i].frequency_Hz/f));
                    if(d<bestDistance){bestDistance=d;best=i;}
                }
            }
            if(!best || bestDistance>s.seed_tolerance_ln_f){
                out.warnings.push_back("seed "+std::to_string(t).substr(0,6)+" K / "+std::to_string(f).substr(0,8)+" Hz: no component within "+std::to_string(s.seed_tolerance_ln_f).substr(0,4)+" in ln f");continue;
            }
            auto branch=grow(*best);
            out.branches.push_back(describe(std::move(branch),static_cast<int>(out.branches.size())+1));
        }
    } else {
        std::vector<std::size_t> order(data.size());std::iota(order.begin(),order.end(),0);
        std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){
            if(data[a].snr!=data[b].snr)return data[a].snr>data[b].snr;
            if(data[a].temperature_K!=data[b].temperature_K)return data[a].temperature_K<data[b].temperature_K;
            if(data[a].measurement_id!=data[b].measurement_id)return data[a].measurement_id<data[b].measurement_id;
            return data[a].row_id!=data[b].row_id?data[a].row_id<data[b].row_id:data[a].frequency_Hz<data[b].frequency_Hz;});
        for(auto seed:order) {
            if(used[seed] || tried[seed])continue;
            if(static_cast<int>(out.branches.size())>=s.max_branches){out.warnings.push_back("branch limit reached; remaining components stay unassigned");break;}
            auto branch=grow(seed);
            if(static_cast<int>(branch.size())<s.min_points){for(auto i:branch){used[i]=0;ambiguous[i]=0;}tried[seed]=1;continue;}   // a lone component is not a branch
            out.branches.push_back(describe(std::move(branch),static_cast<int>(out.branches.size())+1));
        }
    }
    for(std::size_t i=0;i<data.size();++i){
        bool inBranch=false;
        for(const auto& b:out.branches)for(const auto& p:b.points)inBranch|=p.point.measurement_id==data[i].measurement_id && p.point.row_id==data[i].row_id && p.point.analysis_id==data[i].analysis_id && p.point.frequency_Hz==data[i].frequency_Hz;
        if(!inBranch)out.unassigned.push_back(data[i]);
    }
    return out;
}

std::vector<BranchPoint> CollectBranchPoints(const std::vector<AnalysisRecord>& analyses,Id sample,const std::function<bool(const AnalysisRecord&)>& filter) {
    std::vector<BranchPoint> out;
    for(const auto& a:analyses) {
        if(a.type!="AS" || a.status!="valid" || a.sample_id!=sample || (filter && !filter(a)))continue;
        for(const auto& c:a.candidates) {
            if(c.provenance.rfind("Gaussian component",0)!=0 || !c.accepted.value_or(false) || !c.temperature_K || *c.temperature_K<=0)continue;
            BranchPoint p;p.analysis_id=a.id;p.measurement_id=c.measurement_id;p.row_id=c.row_id;p.temperature_K=*c.temperature_K;p.frequency_Hz=c.frequency_Hz;
            if(c.ln_frequency_standard_error)p.ln_f_standard_error=*c.ln_frequency_standard_error;
            p.snr=c.snr.value_or(0);p.width_decades=c.width_decades.value_or(0);out.push_back(p);
        }
    }
    return out;
}

BranchApproval MakeBranchApproval(const ArrheniusBranch& branch,Id sample,std::string name,bool includeProposedOutliers) {
    BranchApproval approval;approval.sample_id=sample;approval.name=std::move(name);
    approval.provenance="AS branch proposal (Gaussian components); approved by the user";
    for(const auto& info:branch.points) {
        BranchApprovalPoint p;p.analysis_id=info.point.analysis_id;p.measurement_id=info.point.measurement_id;p.row_id=info.point.row_id;
        p.enabled=includeProposedOutliers || !info.proposed_outlier;
        if(std::isfinite(info.point.ln_f_standard_error))p.ln_frequency_standard_error=info.point.ln_f_standard_error;
        approval.points.push_back(p);
    }
    return approval;
}
void ApproveBranch(Project& p,const BranchApproval& approval) {
    if(approval.points.empty())throw std::runtime_error("The approved branch has no points.");
    if(approval.name.empty())throw std::runtime_error("Name the defect before approving the branch.");
    EditDefect(p,Json{{"action","create"},{"sample_id",approval.sample_id},{"name",approval.name}});
    const auto defect=p.defects.back().id;
    for(const auto& point:approval.points) {
        Json edit{{"action","add"},{"defect_id",defect},{"point",{{"measurement_id",point.measurement_id},{"row_id",point.row_id},{"analysis_id",point.analysis_id},{"provenance",approval.provenance}}}};
        if(point.ln_frequency_standard_error)edit["point"]["ln_frequency_standard_error"]=*point.ln_frequency_standard_error;
        EditDefect(p,edit);
        p.defects.back().points.back().enabled=point.enabled;
    }
}
}
