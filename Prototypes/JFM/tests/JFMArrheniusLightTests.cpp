#include <gtest/gtest.h>
#include "Analysis/JFMArrheniusAnalysis.hpp"
#include "App/JFMCommands.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"

using namespace SST;
using namespace SST::Prototypes::JFM;

TEST(JFMArrheniusLight, KnownEnergyAndExclusion)
{
    std::vector<JFMArrheniusPoint> points;
    for (double t : {200., 240., 280., 320., 360.})
        points.push_back({"", t, 1000/t, 5.-0.7/(8.617333262145e-5*t), 0.05});
    auto fit = FitJFMArrhenius(points, JFMArrheniusQuantity::LnI0);
    ASSERT_TRUE(fit); EXPECT_NEAR(fit->eaEv, 0.7, 1e-12);
    EXPECT_NEAR(fit->prefactor, std::exp(5.), 1e-9); EXPECT_NEAR(fit->rSquared, 1, 1e-12);
    EXPECT_GT(fit->slopeStd, 0); EXPECT_GT(fit->interceptStd, 0);
    points[2].y += 100; points[2].excluded = true;
    fit = FitJFMArrhenius(points, JFMArrheniusQuantity::ALnI0);
    ASSERT_TRUE(fit); EXPECT_EQ(fit->count, 4); EXPECT_NEAR(fit->eaEv, 0.7, 1e-12);
    for (auto &p : points) p.uncertainty.reset();
    EXPECT_NEAR(FitJFMArrhenius(points, JFMArrheniusQuantity::LnI0)->eaEv, 0.7, 1e-12);
    for (auto &p : points) p.x = 1;
    EXPECT_FALSE(FitJFMArrhenius(points, JFMArrheniusQuantity::LnI0));
}

static JFMCharacteristicData LightCurve(double polarity = -1)
{
    JFMCharacteristicData data;
    for (int n = -10; n <= 110; ++n) {
        const double v = n/100.; data.voltage.push_back(v); data.current.push_back(polarity*0.02*(1-v));
    }
    return data;
}

TEST(JFMArrheniusLight, LocalLightMetricsAndPolarity)
{
    for (double sign : {-1., 1.}) {
        auto metrics = AnalyzeJFMLight(LightCurve(sign)); ASSERT_TRUE(metrics);
        EXPECT_NEAR(metrics->vocV, 1, 1e-12); EXPECT_NEAR(metrics->iscA, sign*0.02, 1e-12);
        EXPECT_NEAR(metrics->pmaxW, 0.005, 1e-12); EXPECT_NEAR(metrics->vmpV, 0.5, 1e-12);
        EXPECT_NEAR(metrics->impA, sign*0.01, 1e-12); EXPECT_NEAR(metrics->ff, 0.25, 1e-12);
    }
    auto dark = LightCurve(); for (auto &i : dark.current) i = std::abs(i)+0.1;
    EXPECT_FALSE(AnalyzeJFMLight(dark));
}

TEST(JFMArrheniusLight, VocInterceptAndPhotocurrentModel)
{
    std::vector<JFMArrheniusPoint> points;
    for (double t : {220.,260.,300.,340.}) points.push_back({"",t,t,1.2-0.002*t});
    auto fit = FitJFMArrhenius(points, JFMArrheniusQuantity::Voc);
    ASSERT_TRUE(fit); EXPECT_NEAR(fit->eaEv,1.2,1e-12);
    JFMCharacteristicRecord record; record.data = CreateRef<JFMCharacteristicData>(LightCurve());
    record.info.temperatureK=300; record.info.fit.emplace(); record.info.fit->status="completed";
    record.info.fit->modelId="SD-0"; record.info.fit->parameters={{"I0",{1e-12}},{"A",{1}}};
    EXPECT_FALSE(AnalyzeJFMModelLight(record));
    record.info.fit->modelId="SD-0-I_ph"; record.info.fit->parameters["I_ph"].value=0.02;
    auto metrics=AnalyzeJFMModelLight(record); ASSERT_TRUE(metrics);
    EXPECT_NEAR(metrics->iscA,-0.02,1e-8); EXPECT_GT(metrics->ff,0.6);
}

TEST(JFMArrheniusLight, BulkTemperatureUndoMovesVocPoints)
{
    auto store = CreateRef<JFMWorkspaceStore>();
    auto project = store->GetActiveProjectHandle();
    std::vector<JFMCharacteristic> curves(2);
    for (int n=0; n<2; ++n) { curves[n].info.id=n+1; curves[n].info.temperatureK=250+n*20; curves[n].data=LightCurve(); }
    auto snapshot = store->GetProjectSnapshot();
    for (const auto &c : curves) snapshot.characteristics.push_back(c.info);
    store->ReplaceProject(snapshot, std::nullopt); store->UpdateCharacteristicData(project, curves);
    CommandRegistry registry; auto undo = CreateRef<UndoStack>(); registry.SetUndoStack(undo);
    ASSERT_TRUE(registry.Register(CommandMeta{CommandID{"test.temperature"}, "Temperature", "Test", {}, {}, CommandFlags::Undoable},
        [store, project](CommandContext &) { return CreateJFMProjectEditCommand(store,
            {project, "Temperature", [](JFMWorkspaceStore &s, ProjectHandle h) { s.SetTemperature(h,{1,2},320); return Result<void>{}; }}); }));
    ASSERT_TRUE(registry.Execute(CommandID{"test.temperature"})); EXPECT_EQ(undo->GetUndoDepth(),1);
    auto records = store->GetSelectedCharacteristicRecords();
    for (auto id : {1,2}) {
        auto record = store->FindCharacteristicRecord({project,static_cast<CharacteristicId>(id)}); ASSERT_TRUE(record);
        auto points = BuildJFMArrheniusPoints({*record}, JFMArrheniusQuantity::Voc);
        ASSERT_EQ(points.size(),1); EXPECT_EQ(points[0].x,320); EXPECT_EQ(record->info.temperatureSource,"manual");
    }
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(store->FindCharacteristicRecord({project,1})->info.temperatureK,250);
    ASSERT_TRUE(undo->Redo()); EXPECT_EQ(store->FindCharacteristicRecord({project,2})->info.temperatureK,320);
}

TEST(JFMArrheniusLight, BundlePersistsFitResultsAndExclusions)
{
    JFMProjectBundleSnapshot snapshot;
    snapshot.project.id="arrhenius-test";
    JFMCharacteristicInfo info; info.id=1; info.temperatureK=325; info.temperatureSource="manual";
    info.metadata["arrhenius.excluded"]="true"; snapshot.project.characteristics.push_back(info);
    snapshot.characteristics.push_back({info,CreateRef<JFMCharacteristicData>(LightCurve())});
    snapshot.arrheniusLayout.emplace(); JFMArrheniusPlotLayout plot; JFMArrheniusSeriesLayout series;
    JFMArrheniusFitLayout fit; fit.slope=-8; fit.intercept=5; fit.slopeStd=.1; fit.interceptStd=.2;
    fit.rSquared=.999; fit.eaEv=.7; fit.eaStd=.01; fit.prefactor=150;
    series.fits.push_back(fit); plot.series.push_back(series); snapshot.arrheniusLayout->plots.push_back(plot);
    const Path path=Path::FromResolved(FileSystem::TempDirectoryPath()/"jfmarr1-persistence.jfm");
    ASSERT_TRUE(JFMProjectBundleSerializer::Save(path,snapshot));
    const auto loaded=JFMProjectBundleSerializer::Load(path); ASSERT_TRUE(loaded);
    ASSERT_TRUE(loaded->snapshot.arrheniusLayout);
    const auto &actual=loaded->snapshot.arrheniusLayout->plots.at(0).series.at(0).fits.at(0);
    EXPECT_DOUBLE_EQ(actual.eaEv,.7); EXPECT_DOUBLE_EQ(actual.eaStd,.01); EXPECT_DOUBLE_EQ(actual.rSquared,.999);
    EXPECT_DOUBLE_EQ(actual.slopeStd,.1); EXPECT_DOUBLE_EQ(actual.interceptStd,.2);
    EXPECT_EQ(loaded->snapshot.project.characteristics.at(0).temperatureSource,"manual");
    EXPECT_EQ(loaded->snapshot.project.characteristics.at(0).metadata.at("arrhenius.excluded"),"true");
}
