#include <gtest/gtest.h>

#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMDeterminabilityYaml.hpp"
#include <limits>
#include <fstream>

namespace SST::Prototypes::JFM
{
    TEST(JFMMonteCarloStatisticsTests, NuisanceLrIntervalsRemainSeparateFromMcSpreadAndPersist) {
        JFMMonteCarloResult r;r.parameterNames={"alpha"};r.freeParameterCount=1;
        r.voltage={.1,.2};r.idealCurrent={1e-8,2e-8};r.parameterLowerBounds={.1};r.parameterUpperBounds={10};r.parameterFree={true};
        r.pointMinimumStatus=JFMMinimumStatus::Passed;r.estimatorParity=true;
        JFMParameterDeterminability p;p.classification=JFMParameterClass::Determined;p.nuisanceBoundary=true;
        p.confidence=.99;p.deltaChiSquared=6.6348966010212145;p.profileInterval68=std::array<double,2>{1.2,2.8};p.profileInterval95=std::array<double,2>{.9,3.2};
        r.determinability={p};
        for(double value:{1.9,2.,2.1}) {JFMMonteCarloSample s;s.parameters={value};s.converged=s.solverConverged=true;s.minimumStatus=JFMMinimumStatus::Passed;r.samples.push_back(s);}
        auto q=CalculateJFMUncertainty(r);ASSERT_EQ(q.size(),1);EXPECT_EQ(q[0].interval68,p.profileInterval68);EXPECT_EQ(q[0].interval95,p.profileInterval95);
        EXPECT_TRUE(q[0].profileLikelihood);EXPECT_EQ(q[0].sampleCount,3);EXPECT_EQ(q[0].finiteCount,3);EXPECT_NEAR(q[0].standardDeviation,.1,1e-14);
        EXPECT_GT(q[0].quantiles[1],1.9);EXPECT_LT(q[0].quantiles[3],2.1);
        JFMDeterminability diagnostics;diagnostics.parameters["alpha"]=p;
        EXPECT_EQ(ReadJFMDeterminability(JFMDeterminabilityNode(diagnostics)).parameters.at("alpha"),p);
        const auto file=Path::FromResolved(std::filesystem::temp_directory_path()/"fitfix5-lr.h5");
        ASSERT_TRUE(SaveJFMMonteCarloHdf5(file,r));const auto restored=ReadJFMMonteCarloHdf5(file);ASSERT_TRUE(restored);
        EXPECT_EQ(restored->determinability,r.determinability);EXPECT_EQ(restored->uncertainty[0].interval95,p.profileInterval95);EXPECT_TRUE(restored->uncertainty[0].profileLikelihood);
        std::filesystem::remove(file.Native());
        r.determinability[0].profileInterval68.reset();q=CalculateJFMUncertainty(r);
        EXPECT_FALSE(q[0].interval68);EXPECT_EQ(q[0].interval95,p.profileInterval95);EXPECT_EQ(q[0].sampleCount,3);EXPECT_EQ(q[0].intervalUnavailableReason,"nuisance_profile_unavailable");
        r.samples[0].minimumStatus=JFMMinimumStatus::Failed;q=CalculateJFMUncertainty(r);
        EXPECT_FALSE(q[0].interval95);EXPECT_EQ(q[0].sampleCount,3);EXPECT_EQ(q[0].finiteCount,3);
        r.determinability[0].classification=JFMParameterClass::NotDeterminable;q=CalculateJFMUncertainty(r);EXPECT_FALSE(q[0].interval95);EXPECT_EQ(q[0].sampleCount,3);
    }

    TEST(JFMMonteCarloStatisticsTests, DeterminedParameterReportsProfileIntervalsWithoutNuisanceBoundary) {
        JFMMonteCarloResult r;r.parameterNames={"alpha"};r.freeParameterCount=1;
        r.voltage={.1,.2};r.idealCurrent={1e-8,2e-8};r.parameterLowerBounds={.1};r.parameterUpperBounds={10};r.parameterFree={true};
        r.pointMinimumStatus=JFMMinimumStatus::Passed;r.estimatorParity=true;r.confidenceAvailable=true;
        JFMParameterDeterminability p;p.classification=JFMParameterClass::Determined;p.nuisanceBoundary=false;
        p.confidence=.99;p.deltaChiSquared=6.6348966010212145;p.profileInterval68=std::array<double,2>{1.2,2.8};p.profileInterval95=std::array<double,2>{.9,3.2};
        r.determinability={p};
        for(double value:{1.9,2.,2.1}) {JFMMonteCarloSample s;s.parameters={value};s.converged=s.solverConverged=true;s.minimumStatus=JFMMinimumStatus::Passed;r.samples.push_back(s);}
        auto q=CalculateJFMUncertainty(r);ASSERT_EQ(q.size(),1);
        EXPECT_EQ(q[0].interval68,p.profileInterval68);EXPECT_EQ(q[0].interval95,p.profileInterval95);EXPECT_TRUE(q[0].profileLikelihood);
    }

    TEST(JFMMonteCarloStatisticsTests, DeterminedParameterWithoutProfileIntervalsReportsMcPercentiles) {
        JFMMonteCarloResult r;r.parameterNames={"alpha"};r.freeParameterCount=1;
        r.voltage={.1,.2};r.idealCurrent={1e-8,2e-8};r.parameterLowerBounds={.1};r.parameterUpperBounds={10};r.parameterFree={true};
        r.pointMinimumStatus=JFMMinimumStatus::Passed;r.estimatorParity=true;r.confidenceAvailable=true;
        JFMParameterDeterminability p;p.classification=JFMParameterClass::Determined;p.nuisanceBoundary=false;
        r.determinability={p};
        for(double value:{1.9,2.,2.1}) {JFMMonteCarloSample s;s.parameters={value};s.converged=s.solverConverged=true;s.minimumStatus=JFMMinimumStatus::Passed;r.samples.push_back(s);}
        auto q=CalculateJFMUncertainty(r);ASSERT_EQ(q.size(),1);
        ASSERT_TRUE(q[0].interval68);ASSERT_TRUE(q[0].interval95);
        EXPECT_FALSE(q[0].profileLikelihood);
        EXPECT_DOUBLE_EQ((*q[0].interval68)[0],q[0].quantiles[1]);EXPECT_DOUBLE_EQ((*q[0].interval68)[1],q[0].quantiles[3]);
        EXPECT_DOUBLE_EQ((*q[0].interval95)[0],q[0].quantiles[0]);EXPECT_DOUBLE_EQ((*q[0].interval95)[1],q[0].quantiles[4]);
    }

    TEST(JFMMonteCarloStatisticsTests, ParameterClassesMaskIntervalsAndSurviveHdf5) {
        JFMMonteCarloResult r;r.parameterNames={"A","Rsh","alpha","I0"};r.freeParameterCount=4;
        r.voltage={.1,.2};r.idealCurrent={1e-8,2e-8};r.pointMinimumStatus=JFMMinimumStatus::Passed;r.estimatorParity=true;
        r.determinability.resize(4);
        for(int j=0;j<4;++j) {
            auto& p=r.determinability[j];p.classification=static_cast<JFMParameterClass>(j);p.relativeCrb=.25;
            p.reason="class fixture";p.couplingPartners={"A"};
        }
        r.determinability[1].conductance=true;r.determinability[1].profiled=true;
        r.determinability[1].upper=1e-6;r.determinability[1].upperClosed=true;
        for(int i=0;i<5;++i) {
            JFMMonteCarloSample s;s.parameters={1.5+i*.001,1e15,2.,1e-10};s.minimumStatus=JFMMinimumStatus::Passed;
            s.converged=s.accepted=s.solverConverged=true;r.samples.push_back(s);
        }
        const auto q=CalculateJFMUncertainty(r);ASSERT_TRUE(q[0].interval95);
        for(int j=1;j<4;++j) {
            EXPECT_FALSE(q[j].interval68);EXPECT_FALSE(q[j].interval95);EXPECT_EQ(q[j].intervalUnavailableReason,"class fixture");
            EXPECT_TRUE(std::isnan(q[j].standardDeviation));EXPECT_TRUE(std::isnan(q[j].quantiles[2]));EXPECT_EQ(q[j].quality,JFMUncertaintyQuality::Weak);
        }
        const auto file=Path::FromResolved(std::filesystem::temp_directory_path()/"fitclass1-classes.h5");
        ASSERT_TRUE(SaveJFMMonteCarloHdf5(file,r));const auto read=ReadJFMMonteCarloHdf5(file);ASSERT_TRUE(read);
        EXPECT_EQ(read->determinability,r.determinability);EXPECT_EQ(read->samples.size(),5);
        EXPECT_TRUE(read->uncertainty[0].interval95);EXPECT_FALSE(read->uncertainty[1].interval95);
        std::filesystem::remove(file.Native());
    }
    TEST(JFMMonteCarloStatisticsTests, QualityPreservesDrawsMomentsQuantilesAndBoundCounts) {
        JFMMonteCarloResult r;r.parameterNames={"A","Rsh","Rsh2"};
        r.parameterLowerBounds={0,1,1};r.parameterUpperBounds={10,1e15,1e15};r.parameterFree={true,true,false};
        for(int i=0;i<5;++i){JFMMonteCarloSample s;s.converged=s.accepted=s.solverConverged=true;s.parameters={double(i),i==0?1e15:100.,1e15};r.samples.push_back(s);}
        r.samples.back().solverConverged=false;
        const auto q=CalculateJFMUncertainty(r);ASSERT_EQ(q.size(),3);
        EXPECT_EQ(q[0].sampleCount,5);EXPECT_EQ(q[0].finiteCount,5);EXPECT_EQ(q[0].nonStationaryCount,1);
        EXPECT_EQ(q[0].lowerBoundCount,1);EXPECT_EQ(q[0].quality,JFMUncertaintyQuality::Weak);
        EXPECT_NEAR(q[0].standardDeviation,std::sqrt(2.5),1e-14);EXPECT_DOUBLE_EQ(q[0].quantiles[2],2);
        EXPECT_NEAR(q[0].quantiles[0],.1,1e-14);EXPECT_NEAR(q[0].quantiles[4],3.9,1e-14);
        EXPECT_TRUE(q[1].conductance);EXPECT_EQ(q[1].upperBoundCount,1);ASSERT_TRUE(q[1].resistanceLowerLimit);
        EXPECT_NEAR(*q[1].resistanceLowerLimit,100.,1e-12);EXPECT_EQ(q[2].upperBoundCount,0);
        EXPECT_EQ(r.samples.size(),5);
        r.samples.back().parameters[0]=std::numeric_limits<double>::quiet_NaN();
        const auto invalid=CalculateJFMUncertainty(r);EXPECT_EQ(invalid[0].sampleCount,5);EXPECT_EQ(invalid[0].finiteCount,4);EXPECT_EQ(invalid[0].quality,JFMUncertaintyQuality::Weak);
        EXPECT_TRUE(std::isnan(invalid[0].standardDeviation));EXPECT_TRUE(std::isnan(invalid[0].quantiles[2]));
    }

    TEST(JFMMonteCarloStatisticsTests, QualityDistinguishesInteriorBoundarySeparatedModesAndLegacy) {
        JFMMonteCarloResult r;r.parameterNames={"A"};r.parameterLowerBounds={0};r.parameterUpperBounds={20};r.parameterFree={true};
        for(int i=0;i<40;++i){JFMMonteCarloSample s;s.converged=s.accepted=s.solverConverged=true;s.parameters={1.+i*.1};r.samples.push_back(s);}
        EXPECT_EQ(CalculateJFMUncertainty(r)[0].quality,JFMUncertaintyQuality::Ok);
        r.samples[0].parameters[0]=0;EXPECT_EQ(CalculateJFMUncertainty(r)[0].quality,JFMUncertaintyQuality::Boundary);
        for(int i=0;i<40;++i)r.samples[i].parameters[0]=i<20?1.:10.;
        EXPECT_EQ(CalculateJFMUncertainty(r)[0].quality,JFMUncertaintyQuality::Multimodal);
        r.confidenceAvailable=false;EXPECT_EQ(CalculateJFMUncertainty(r)[0].quality,JFMUncertaintyQuality::Weak);
        r.confidenceAvailable=true;r.parameterLowerBounds.clear();EXPECT_EQ(CalculateJFMUncertainty(r)[0].quality,JFMUncertaintyQuality::Weak);
    }

    TEST(JFMMonteCarloStatisticsTests, MixedLegacyCampaignChunksKeepEveryDrawAndMarkUnknownBoundsWeak) {
        JFMMonteCarloResult r;r.parameterNames={"A"};r.parameterLowerBounds={0};r.parameterUpperBounds={20};r.parameterFree={true};
        r.voltage={.1};r.idealCurrent={.01};r.noiseSeed=42;r.noiseAmplitude={.001};r.freeParameterCount=1;
        for(double value:{1.,2.}){JFMMonteCarloSample s;s.parameters={value};s.converged=s.accepted=s.solverConverged=true;r.samples.push_back(s);}
        const auto folder=Path::FromResolved(std::filesystem::temp_directory_path()/"fitfix2-legacy-chunks");std::filesystem::create_directories(folder.Native());
        JFMRunRecord run;run.chunk.count=4;
        for(int chunk=0;chunk<2;++chunk) {
            r.firstSampleId=chunk*2;
            if(chunk){r.parameterLowerBounds.clear();r.parameterUpperBounds.clear();r.parameterFree.clear();}
            const auto file=folder/Path(std::to_string(chunk)+".h5");ASSERT_TRUE(SaveJFMMonteCarloHdf5(file,r));
            JFMChunkRecord saved;saved.artifact=file;saved.firstSampleId=chunk*2;saved.count=2;saved.committed=true;saved.backend="cpu";saved.contentHash=JFMCampaignArtifactHash(file);run.chunks.push_back(saved);
        }
        auto read=ReadJFMCampaignSamples(run);ASSERT_TRUE(read);EXPECT_EQ((*read)->samples.size(),4);EXPECT_TRUE((*read)->parameterLowerBounds.empty());
        EXPECT_EQ((*read)->uncertainty[0].quality,JFMUncertaintyQuality::Weak);EXPECT_EQ((*read)->uncertainty[0].sampleCount,4);
        std::filesystem::remove_all(folder.Native());
    }

    TEST(JFMMonteCarloStatisticsTests, QualitySurvivesHdf5AndExportWithAllDraws) {
        JFMMonteCarloResult r;r.parameterNames={"Rsh"};r.parameterLowerBounds={1};r.parameterUpperBounds={1e15};r.parameterFree={true};
        r.voltage={.1,.2};r.idealCurrent={.01,.02};
        for(double value:{100.,200.,1e15}){JFMMonteCarloSample s;s.parameters={value};s.converged=s.accepted=s.solverConverged=true;r.samples.push_back(s);}
        r.uncertainty=CalculateJFMUncertainty(r);
        const auto folder=Path::FromResolved(std::filesystem::temp_directory_path()/"fitfix2-quality");std::filesystem::create_directories(folder.Native());
        ASSERT_TRUE(SaveJFMMonteCarloHdf5(folder/Path("samples.h5"),r));const auto read=ReadJFMMonteCarloHdf5(folder/Path("samples.h5"));ASSERT_TRUE(read);
        ASSERT_EQ(read->samples.size(),3);EXPECT_EQ(read->parameterFree,r.parameterFree);EXPECT_EQ(read->uncertainty[0].upperBoundCount,1);
        EXPECT_EQ(read->uncertainty[0].quality,JFMUncertaintyQuality::Boundary);EXPECT_EQ(read->uncertainty[0].quantiles,r.uncertainty[0].quantiles);
        ASSERT_TRUE(ExportJFMUncertaintyTsv(folder/Path("uncertainty.tsv"),*read));
        std::ifstream input((folder/Path("uncertainty.tsv")).Native());const std::string text((std::istreambuf_iterator<char>(input)),{});
        EXPECT_NE(text.find("R_lower_limit_p975_spread"),std::string::npos);EXPECT_NE(text.find("boundary\t3\t3\t0\t1\t0"),std::string::npos);
        input.close();std::filesystem::remove_all(folder.Native());
    }
	TEST(JFMMonteCarloStatisticsTests, ClassifiesDeltaChiSquaredSigmaBands)
	{
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(1.00, 1), 0);
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(4.00, 1), 1);
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(9.00, 1), 2);
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(9.01, 1), 3);
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(2.30, 2), 0);
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(6.17, 2), 1);
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(11.8, 2), 2);
		EXPECT_EQ(ClassifyJFMDeltaChiSquared(11.9, 2), 3);
	}

	TEST(JFMMonteCarloStatisticsTests, CalculatesKnownMeanAndCovariance)
	{
		JFMMonteCarloResult result;
		result.parameterNames = {"x", "y"};
		result.freeParameterCount = 2;
		for (const auto &parameters : std::vector<std::vector<double>>{{-1.0, -2.0}, {-1.0, 2.0}, {1.0, -2.0}, {1.0, 2.0}})
			result.samples.push_back({parameters, 0.0, 0.0, 1, true});

		const auto statistics = CalculateJFMMonteCarloScatterStatistics(result, 0, 1);
		ASSERT_TRUE(statistics.has_value());
		EXPECT_DOUBLE_EQ(statistics->meanX, 0.0);
		EXPECT_DOUBLE_EQ(statistics->meanY, 0.0);
		EXPECT_NEAR(statistics->covarianceXX, 4.0 / 3.0, 1.0e-12);
		EXPECT_NEAR(statistics->covarianceYY, 16.0 / 3.0, 1.0e-12);
		EXPECT_NEAR(statistics->covarianceXY, 0.0, 1.0e-12);
		EXPECT_EQ(statistics->points.size(), 4);
	}

	TEST(JFMMonteCarloStatisticsTests, UsesDeltaChiSquaredForScatterSigmaClass)
	{
		JFMMonteCarloResult result;
		result.parameterNames = {"x", "y"};
		result.freeParameterCount = 2;
		result.samples.push_back({{0.0, 0.0}, 2.0, 2.0, 1, true});
		result.samples.push_back({{1.0, 0.0}, 5.0, 5.0, 1, true});
		result.samples.push_back({{0.0, 1.0}, 10.0, 10.0, 1, true});
		result.samples.push_back({{1.0, 1.0}, 12.0, 12.0, 1, true});

		const auto statistics = CalculateJFMMonteCarloScatterStatistics(result, 0, 1);
		ASSERT_TRUE(statistics.has_value());
		ASSERT_EQ(statistics->points.size(), 4);
		EXPECT_EQ(statistics->points[0].sigmaClass, 0);
		EXPECT_EQ(statistics->points[1].sigmaClass, 1);
		EXPECT_EQ(statistics->points[2].sigmaClass, 2);
		EXPECT_EQ(statistics->points[3].sigmaClass, 3);
		EXPECT_DOUBLE_EQ(statistics->points[2].deltaChiSquared, 10.0);
	}

    TEST(JFMMonteCarloStatisticsTests, SevenParameterThresholdsIncludeBoundary75)
    {
        EXPECT_EQ(ClassifyJFMDeltaChiSquared(7.5, 6), 1);
        EXPECT_EQ(ClassifyJFMDeltaChiSquared(7.5, 7), 0);
        EXPECT_EQ(ClassifyJFMDeltaChiSquared(8.1762, 7), 0);
        EXPECT_EQ(ClassifyJFMDeltaChiSquared(14.3371, 7), 1);
        EXPECT_EQ(ClassifyJFMDeltaChiSquared(21.8466, 7), 2);
        EXPECT_EQ(ClassifyJFMDeltaChiSquared(21.8467, 7), 3);
    }

    TEST(JFMMonteCarloStatisticsTests, MahalanobisIsUnitInvariantAndHandlesDegenerateAxes)
    {
        for (double scale : {1., 1e-10}) {
            JFMMonteCarloResult result; result.parameterNames = {"I0", "Rsh"};
            for (const auto &v : std::vector<std::vector<double>>{{-1.,-1.},{-1.,1.},{1.,-1.},{1.,1.}})
                result.samples.push_back({{v[0]*scale, v[1]*1000.}, 0., 0., 1, true});
            auto stats = CalculateJFMMonteCarloScatterStatistics(result,0,1);
            ASSERT_TRUE(stats); EXPECT_GT(stats->eigenvalueMinor, 0.);
            for (const auto &point : stats->points) EXPECT_NEAR(point.mahalanobisSquared,1.5,1e-12);
            for (auto &sample : result.samples) sample.parameters[0] = 0.;
            stats = CalculateJFMMonteCarloScatterStatistics(result,0,1);
            ASSERT_TRUE(stats);
            for (const auto &point : stats->points) EXPECT_NEAR(point.mahalanobisSquared,.75,1e-12);
            result.confidenceAvailable = false;
            stats = CalculateJFMMonteCarloScatterStatistics(result,0,1);
            ASSERT_TRUE(stats); EXPECT_EQ(stats->points.front().sigmaClass,4);
            for (auto &sample : result.samples) sample.parameters[1] = 0.;
            stats = CalculateJFMMonteCarloScatterStatistics(result,0,1);
            ASSERT_TRUE(stats); EXPECT_DOUBLE_EQ(stats->points.front().mahalanobisSquared,0.);
        }
    }
    TEST(JFMMonteCarloStatisticsTests, ReportedPercentilesRequireCheckedMinimumAndSurviveStorage) {
        JFMMonteCarloResult r;r.parameterNames={"A","Rsh"};r.parameterLowerBounds={0,1};r.parameterUpperBounds={10,1e15};r.parameterFree={true,true};
        r.voltage={.1,.2};r.idealCurrent={.01,.02};r.noiseSeed=42;r.noiseAmplitude={.001,.002};r.noisePointIndices={1,0};
        r.estimatorParity=true;r.pointMinimumStatus=JFMMinimumStatus::Passed;
        r.determinability.resize(2);for(auto& p:r.determinability)p.classification=JFMParameterClass::Determined;
        for(int i=1;i<=5;++i){JFMMonteCarloSample s;s.parameters={double(i),i==1?1e15:100./i};s.converged=s.accepted=s.solverConverged=true;s.minimumStatus=JFMMinimumStatus::Passed;r.samples.push_back(s);}
        auto q=CalculateJFMUncertainty(r);ASSERT_TRUE(q[0].interval68);ASSERT_TRUE(q[1].interval95);
        EXPECT_DOUBLE_EQ((*q[0].interval68)[0],q[0].quantiles[1]);EXPECT_DOUBLE_EQ((*q[0].interval95)[1],q[0].quantiles[4]);
        EXPECT_GE((*q[1].interval95)[0],0);EXPECT_LE((*q[1].interval95)[1],1/r.parameterLowerBounds[1]);
        const auto folder=Path::FromResolved(std::filesystem::temp_directory_path()/"fitfix3-interval");std::filesystem::create_directories(folder.Native());
        auto legacy=r;legacy.determinability.clear();ASSERT_TRUE(SaveJFMMonteCarloHdf5(folder/Path("legacy.h5"),legacy));
        const auto old=ReadJFMMonteCarloHdf5(folder/Path("legacy.h5"));ASSERT_TRUE(old);EXPECT_EQ(old->samples.size(),5);
        EXPECT_FALSE(old->uncertainty[0].interval95);EXPECT_TRUE(std::isfinite(old->uncertainty[0].standardDeviation));
        EXPECT_EQ(old->uncertainty[0].intervalUnavailableReason,"parameter_determinability_unavailable; refit");
        ASSERT_TRUE(SaveJFMMonteCarloHdf5(folder/Path("samples.h5"),r));auto read=ReadJFMMonteCarloHdf5(folder/Path("samples.h5"));ASSERT_TRUE(read)<<read.Error().technicalDetails;
        EXPECT_EQ(read->uncertainty[1].interval95,q[1].interval95);EXPECT_EQ(read->pointMinimumStatus,r.pointMinimumStatus);EXPECT_EQ(read->noisePointIndices,r.noisePointIndices);
        r.pointMinimumStatus=JFMMinimumStatus::Failed;q=CalculateJFMUncertainty(r);
        EXPECT_FALSE(q[0].interval68);EXPECT_FALSE(q[0].interval95);EXPECT_EQ(q[0].intervalUnavailableReason,"point_minimum_check_failed");
        EXPECT_TRUE(std::isfinite(q[0].standardDeviation));EXPECT_EQ(q[0].sampleCount,5);
        ASSERT_TRUE(ExportJFMUncertaintyTsv(folder/Path("uncertainty.tsv"),r));
        std::ifstream input((folder/Path("uncertainty.tsv")).Native());const std::string text((std::istreambuf_iterator<char>(input)),{});
        input.close();
        EXPECT_NE(text.find("failed\tunavailable\tunavailable\tunavailable\tunavailable\tpoint_minimum_check_failed"),std::string::npos);
        r.pointMinimumStatus=JFMMinimumStatus::Passed;r.samples[0].minimumStatus=JFMMinimumStatus::Failed;q=CalculateJFMUncertainty(r);EXPECT_FALSE(q[0].interval68);
        r.samples[0].minimumStatus=JFMMinimumStatus::Passed;r.estimatorParity=false;q=CalculateJFMUncertainty(r);EXPECT_FALSE(q[0].interval95);EXPECT_EQ(q[0].intervalUnavailableReason,"legacy_mc_estimator");
        std::filesystem::remove_all(folder.Native());
    }

} // namespace SST::Prototypes::JFM
