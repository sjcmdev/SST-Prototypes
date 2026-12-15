#include <gtest/gtest.h>
#include "AsSeriesFixture.hpp"
#include "ASFixture.hpp"
#include "Domain/CapLabBranchTracking.hpp"
#include <sst/physics/capacitance.hpp>
#include <algorithm>
#include <numbers>
#include <cstdio>
#include <random>
#include <set>

namespace SST::Prototypes::CapLab {
namespace {
JobContext Context(){return JobContext({}, {}, {}, {}, []{return false;});}
constexpr double kB=sst::physics::k_B_over_q;
// y = ln(omega/T^2) is a line in 1/T: y = a - (Ea/kB)/T, so Ea = -kB*slope. f = T^2 exp(y) / (2 pi).
BranchPoint Make(Id measurement,double T,double a,double Ea,double noise,double se=0.03,double snr=10) {
    BranchPoint p;p.measurement_id=measurement;p.analysis_id=measurement+1000;p.row_id=measurement*10;p.temperature_K=T;
    const double y=a-Ea/(kB*T)+noise;p.frequency_Hz=T*T*std::exp(y)/(2*std::numbers::pi);p.ln_f_standard_error=se;p.snr=snr;return p;
}
// y_A(Tc)=y_B(Tc)=yc: both lines pass through the same point, A with Ea 0.30 eV and B with Ea 0.60 eV.
double Intercept(double Ea,double Tc,double yc){return yc+Ea/(kB*Tc);}
std::vector<BranchPoint> TwoBranches(double crossingT,double noiseSigma=0.02,unsigned seed=4) {
    std::mt19937 rng(seed);std::normal_distribution<double> gauss(0,1);
    const double aA=Intercept(0.30,crossingT,20),aB=Intercept(0.60,crossingT,20);
    std::vector<BranchPoint> out;Id measurement=1;
    for(double T=160;T<=300;T+=10){
        out.push_back(Make(measurement,T,aA,0.30,noiseSigma*gauss(rng)));
        out.push_back(Make(measurement,T,aB,0.60,noiseSigma*gauss(rng)));
        ++measurement;
    }
    return out;
}
const ArrheniusBranch* NearestEnergy(const BranchProposal& p,double Ea){
    const ArrheniusBranch* best=nullptr;
    for(const auto& b:p.branches)if(b.fit && (!best || std::abs(b.fit->E_a_eV-Ea)<std::abs(best->fit->E_a_eV-Ea)))best=&b;return best;
}
}

TEST(CapLabBranchTracking, TwoSeparatedBranchesAreRecoveredWithUncertainty) {
    // lines cross far outside the measured range (T = 100 K): two clean branches
    const auto proposal=TrackArrheniusBranches(TwoBranches(100.));
    ASSERT_EQ(proposal.branches.size(),2u);EXPECT_TRUE(proposal.unassigned.empty());EXPECT_EQ(proposal.layers,15);
    const auto* a=NearestEnergy(proposal,0.30);const auto* b=NearestEnergy(proposal,0.60);ASSERT_TRUE(a && b);ASSERT_NE(a,b);
    for(const auto* branch:{a,b}){
        EXPECT_EQ(branch->points.size(),15u);EXPECT_EQ(branch->status,BranchStatus::Proposed)<<branch->notes.size();
        ASSERT_TRUE(branch->fit->E_a_standard_error_eV);EXPECT_GT(*branch->fit->E_a_standard_error_eV,0.);
        std::set<Id> measurements;for(const auto& p:branch->points)measurements.insert(p.point.measurement_id);
        EXPECT_EQ(measurements.size(),15u);                 // one point per temperature
        for(std::size_t i=1;i<branch->points.size();++i)EXPECT_LT(branch->points[i-1].point.temperature_K,branch->points[i].point.temperature_K);
    }
    EXPECT_NEAR(a->fit->E_a_eV,0.30,4*(*a->fit->E_a_standard_error_eV));EXPECT_NEAR(b->fit->E_a_eV,0.60,4*(*b->fit->E_a_standard_error_eV));
    // every point of branch A has the A frequency of its temperature (no mixing)
    for(const auto& info:a->points)EXPECT_NEAR(info.log_rate,Intercept(0.30,100,20)-0.30/(kB*info.point.temperature_K),0.15);
}
TEST(CapLabBranchTracking, CrossingBranchesKeepTheirLinesAndAreFlaggedForReview) {
    const auto proposal=TrackArrheniusBranches(TwoBranches(230.));
    ASSERT_EQ(proposal.branches.size(),2u);
    const auto* a=NearestEnergy(proposal,0.30);const auto* b=NearestEnergy(proposal,0.60);ASSERT_TRUE(a && b);ASSERT_NE(a,b);
    EXPECT_NEAR(a->fit->E_a_eV,0.30,0.03);EXPECT_NEAR(b->fit->E_a_eV,0.60,0.06);
    int ambiguous=0;for(const auto* branch:{a,b})for(const auto& p:branch->points)ambiguous+=p.ambiguous;
    EXPECT_GE(ambiguous,1);   // the layers at the crossing have two equally good components
    EXPECT_TRUE(a->status==BranchStatus::NeedsReview || b->status==BranchStatus::NeedsReview);
    // user seeds pick exactly the requested branch and ignore the other
    BranchSettings seeded;const auto lowA=Make(1,160,Intercept(0.30,230,20),0.30,0);seeded.seeds={{160,lowA.frequency_Hz}};
    const auto only=TrackArrheniusBranches(TwoBranches(230.),seeded);
    ASSERT_EQ(only.branches.size(),1u);EXPECT_NEAR(only.branches[0].fit->E_a_eV,0.30,0.03);EXPECT_EQ(only.unassigned.size(),15u);
}
TEST(CapLabBranchTracking, OneBadPointIsProposedAsOutlierNotRemoved) {
    auto data=TwoBranches(100.);
    for(auto& p:data)if(p.measurement_id==8 && std::abs(1/(kB*p.temperature_K)*0.30-Intercept(0.30,100,20)+std::log(p.frequency_Hz*2*std::numbers::pi/(p.temperature_K*p.temperature_K)))<0.2)
        p.frequency_Hz*=std::exp(0.25);                             // branch A, T = 230 K: +0.25 in ln f (about 2.4 sigma: inside the gate, beyond the outlier limit)
    const auto proposal=TrackArrheniusBranches(data);
    const auto* a=NearestEnergy(proposal,0.30);ASSERT_TRUE(a);EXPECT_EQ(a->points.size(),15u);   // still a branch point, not dropped
    int flagged=0;const BranchPointInfo* bad=nullptr;for(const auto& p:a->points)if(p.proposed_outlier){++flagged;bad=&p;}
    ASSERT_EQ(flagged,1);EXPECT_EQ(bad->point.measurement_id,8u);EXPECT_GT(std::abs(bad->loo_standardised),2.);
    EXPECT_EQ(a->status,BranchStatus::NeedsReview);ASSERT_TRUE(a->fit_without_outliers);
    EXPECT_LT(a->fit_without_outliers->reduced_chi2,a->fit->reduced_chi2);      // the fit without it is better; the user decides
    // approval: the outlier is added enabled by default, or disabled on request, never silently dropped
    const auto keep=MakeBranchApproval(*a,2,"A",true),disable=MakeBranchApproval(*a,2,"A",false);
    ASSERT_EQ(keep.points.size(),15u);ASSERT_EQ(disable.points.size(),15u);
    EXPECT_EQ(std::count_if(keep.points.begin(),keep.points.end(),[](const auto& p){return !p.enabled;}),0);
    EXPECT_EQ(std::count_if(disable.points.begin(),disable.points.end(),[](const auto& p){return !p.enabled;}),1);
}
TEST(CapLabBranchTracking, GapsAreNotBridgedShortBranchesAndBadSeedsAreReported) {
    auto data=TwoBranches(100.);
    data.erase(std::remove_if(data.begin(),data.end(),[](const auto& p){return p.temperature_K==190 || p.temperature_K==200;}),data.end());   // two missing layers
    const auto split=TrackArrheniusBranches(data);
    std::size_t points=split.unassigned.size();for(const auto& b:split.branches)points+=b.points.size();
    EXPECT_EQ(points,data.size());                                   // nothing invented, nothing lost
    EXPECT_GE(split.branches.size(),3u);                             // each branch breaks at the gap
    for(const auto& b:split.branches)for(const auto& p:b.points)EXPECT_TRUE(p.point.temperature_K!=190 && p.point.temperature_K!=200);
    // two temperatures only: a lone pair is not a branch (auto) and is listed as too short when the user seeds it
    std::vector<BranchPoint> two{Make(1,200,30,0.3,0),Make(2,210,30,0.3,0)};
    EXPECT_TRUE(TrackArrheniusBranches(two).branches.empty());
    BranchSettings seeded;seeded.seeds={{200,two[0].frequency_Hz}};
    const auto lone=TrackArrheniusBranches(two,seeded);ASSERT_EQ(lone.branches.size(),1u);EXPECT_EQ(lone.branches[0].status,BranchStatus::TooShort);EXPECT_FALSE(lone.branches[0].fit);
    seeded.seeds={{200,two[0].frequency_Hz*1e4}};
    const auto far=TrackArrheniusBranches(two,seeded);EXPECT_TRUE(far.branches.empty());EXPECT_FALSE(far.warnings.empty());
    // invalid components are ignored with a warning
    two.push_back(Make(3,220,30,0.3,0));two.back().frequency_Hz=-1;
    EXPECT_FALSE(TrackArrheniusBranches(two).warnings.empty());
}
TEST(CapLabBranchTracking, ResultDoesNotDependOnInputOrder) {
    auto data=TwoBranches(230.);
    const auto reference=TrackArrheniusBranches(data);
    std::mt19937 rng(11);std::shuffle(data.begin(),data.end(),rng);
    const auto shuffled=TrackArrheniusBranches(data);
    ASSERT_EQ(reference.branches.size(),shuffled.branches.size());
    for(std::size_t i=0;i<reference.branches.size();++i){
        ASSERT_EQ(reference.branches[i].points.size(),shuffled.branches[i].points.size());
        for(std::size_t k=0;k<reference.branches[i].points.size();++k){
            EXPECT_EQ(reference.branches[i].points[k].point.measurement_id,shuffled.branches[i].points[k].point.measurement_id);
            EXPECT_DOUBLE_EQ(reference.branches[i].points[k].point.frequency_Hz,shuffled.branches[i].points[k].point.frequency_Hz);
        }
        EXPECT_DOUBLE_EQ(reference.branches[i].fit->E_a_eV,shuffled.branches[i].fit->E_a_eV);
    }
}
TEST(CapLabBranchTracking, SyntheticAsSeriesToApprovedDefectKeepsGaussianFrequencyAndMatchesArrhenius) {
    auto project=ASFixture::ProjectWithSeries(6);
    for(const auto& m:project.measurements){
        auto context=Context();AnalysisSettings s;s.type="AS";s.measurement_id=m.id;s.peak_detection=ASPeakSettings{};s.gaussian_fit=ASGaussianSettings{};
        s.present={"type","measurement_id","peak_detection","gaussian_fit"};
        AppendAnalysis(project,AnalyzeAS(AnalysisMeasurement(project,m.id),s,context));
    }
    ASSERT_EQ(project.analyses.size(),6u);
    const Id sample=project.samples.front().id;
    const auto points=CollectBranchPoints(project.analyses,sample);ASSERT_EQ(points.size(),6u);
    const auto proposal=TrackArrheniusBranches(points);
    ASSERT_EQ(proposal.branches.size(),1u);const auto& branch=proposal.branches[0];ASSERT_EQ(branch.points.size(),6u);ASSERT_TRUE(branch.fit);
    ApproveBranch(project,MakeBranchApproval(branch,sample,"Branch 1",true));
    ASSERT_EQ(project.defects.size(),1u);const auto& defect=project.defects.back();ASSERT_EQ(defect.points.size(),6u);
    for(std::size_t i=0;i<6;++i) {
        EXPECT_TRUE(defect.points[i].enabled);
        ASSERT_TRUE(defect.points[i].frequency_Hz);EXPECT_DOUBLE_EQ(*defect.points[i].frequency_Hz,branch.points[i].point.frequency_Hz);   // f_t, not the anchor sample frequency
        ASSERT_TRUE(defect.points[i].ln_frequency_standard_error);EXPECT_DOUBLE_EQ(*defect.points[i].ln_frequency_standard_error,branch.points[i].point.ln_f_standard_error);
        EXPECT_NEAR(*defect.points[i].frequency_Hz/ASFixture::SeriesTrueFrequency(*defect.points[i].temperature_K),1.,0.05);
    }
    AnalysisSettings options;options.type="Arrhenius";options.defect=defect;options.present={"type","defect"};
    std::vector<AnalysisMeasurementData> inputs;for(const auto& p:defect.points)inputs.push_back(AnalysisMeasurement(project,*p.measurement_id));
    auto context=Context();const auto arrhenius=AnalyzeArrhenius(options,inputs,context);
    EXPECT_NEAR(arrhenius.record.fits.front().E_a_eV,branch.fit->E_a_eV,1e-9*std::abs(branch.fit->E_a_eV));   // the branch preview is the fit the defect will give
    EXPECT_THROW(ApproveBranch(project,BranchApproval{sample,"",{},{}}),std::runtime_error);
}
TEST(CapLabBranchTracking, RealSeries133ComponentsToBranches) {
    std::vector<AnalysisRecord> records;Id id=1;
    for(const auto& m:AsSeries::LoadAll()){
        auto context=Context();AnalysisSettings s;s.type="AS";s.measurement_id=m.metadata.id;s.peak_detection=ASPeakSettings{};s.gaussian_fit=ASGaussianSettings{};
        s.present={"type","measurement_id","peak_detection","gaussian_fit"};
        auto result=AnalyzeAS(m,s,context);auto record=result.record;record.id=id++;record.sample_id=2;records.push_back(std::move(record));
    }
    const auto points=CollectBranchPoints(records,2);
    const auto proposal=TrackArrheniusBranches(points);
    std::printf("[capauto3] R5 #133: %zu Gaussian components over %d temperatures -> %zu branch(es), %zu unassigned\n",points.size(),proposal.layers,proposal.branches.size(),proposal.unassigned.size());
    for(const auto& b:proposal.branches){
        std::set<Id> measurements;int outliers=0,ambiguous=0;
        for(const auto& p:b.points){measurements.insert(p.point.measurement_id);outliers+=p.proposed_outlier;ambiguous+=p.ambiguous;}
        EXPECT_EQ(measurements.size(),b.points.size());
        for(std::size_t i=1;i<b.points.size();++i)EXPECT_LE(b.points[i-1].point.temperature_K,b.points[i].point.temperature_K);
        if(b.fit)std::printf("[capauto3] R5 branch %d: %s, %zu points (%.0f..%.0f K), Ea=%.4f +/- %s eV, dof %d, outliers %d, ambiguous %d%s\n",b.index,BranchStatusName(b.status),b.points.size(),
            b.points.front().point.temperature_K,b.points.back().point.temperature_K,b.fit->E_a_eV,b.fit->E_a_standard_error_eV?std::to_string(*b.fit->E_a_standard_error_eV).substr(0,7).c_str():"n/a",b.fit->dof,outliers,ambiguous,
            b.fit_without_outliers?(" ; without outliers Ea="+std::to_string(b.fit_without_outliers->E_a_eV).substr(0,7)).c_str():"");
        else std::printf("[capauto3] R5 branch %d: %s, %zu points\n",b.index,BranchStatusName(b.status),b.points.size());
    }
    for(const auto& w:proposal.warnings)std::printf("[capauto3] R5 warning: %s\n",w.c_str());
}
}
