#include <gtest/gtest.h>
#include "TestProject.hpp"
#include "Domain/CapLabBundleImport.hpp"
namespace SST::Prototypes::CapLab {
TEST(CapLabProject, OpensPlmrg1SavedProjectWithoutLosingUnknownMetadataOrProfileOptions) {
    const auto path=std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/plmrg1-synthetic.caplab.json";
    std::ifstream input(path);ASSERT_TRUE(input);const std::string original((std::istreambuf_iterator<char>(input)),{});
    auto p=Parse(original);ASSERT_EQ(p.sweeps.size(),1u);ASSERT_EQ(p.samples.size(),1u);
    const auto& sweep=p.sweeps.front();
    const auto values=[&](pl::Id id)->const auto& {return std::get<std::vector<double>>(std::get<pl::Column>(p.engine->object(id).data).values());};
    EXPECT_EQ(values(sweep.frequency),(std::vector<double>{100,1000,10000}));
    EXPECT_EQ(values(sweep.capacitance),(std::vector<double>{1e-9,9e-10,8e-10}));
    EXPECT_EQ(values(sweep.resistance),(std::vector<double>{1e5,9e4,8e4}));
    EXPECT_EQ(sweep.temperature_K,300);
    EXPECT_EQ(std::get<std::string>(p.samples[0].metadata.at("arbitrary_owner_key").value),"plmrg1 preserved");
    ASSERT_TRUE(p.importProfiles.contains("Owner baseline"));
    EXPECT_EQ(std::get<std::string>(p.importProfiles.at("Owner baseline").options.extensions.at("custom_owner_option").value),"keep");
    auto expected=Json::parse(original);expected["engine"]["version"]=pl::Project::formatVersion;
    const auto saved=Serialize(p);EXPECT_EQ(Json::parse(saved),expected);
    EXPECT_EQ(Json::parse(Serialize(Parse(saved))),expected);
    std::ifstream unchanged(path);EXPECT_EQ(std::string((std::istreambuf_iterator<char>(unchanged)),{}),original);
}
TEST(CapLabProject, PFSI2AndRoundtripPreserveAllDataAndIDs) {
    auto p = FixtureProject();
    const auto &s = p.sweeps.at(0);
    auto values = [&](pl::Id id) -> const auto & { return std::get<std::vector<double>>(std::get<pl::Column>(p.engine->object(id).data).values()); };
    EXPECT_EQ(values(s.frequency).size(),40);
    EXPECT_DOUBLE_EQ(values(s.frequency)[0],100);
    EXPECT_DOUBLE_EQ(values(s.capacitance)[0],8.8601e-10);
    EXPECT_DOUBLE_EQ(values(s.resistance)[0],134160);
    EXPECT_EQ(s.temperature_K,100);
    EXPECT_EQ(Json::parse(Serialize(Parse(Serialize(p)))),Json::parse(Serialize(p)));
}
TEST(CapLabProject, RejectsBadSchemaReferencesAndMetadata) {
    auto json = Json::parse(Serialize(FixtureProject()));
    auto bad=json; bad["schema_version"]=2; EXPECT_THROW(Parse(bad.dump()),std::exception);
    bad=json; bad["sweeps"][0]["sample_id"]=999; EXPECT_THROW(Parse(bad.dump()),std::exception);
    bad=json; bad["samples"][0]["area_m2"]=0; EXPECT_THROW(Parse(bad.dump()),std::exception);
    bad=json; bad["sweeps"][0]["variant"]="C_G"; EXPECT_THROW(Parse(bad.dump()),std::exception);
    bad=json; bad["samples"].push_back(bad["samples"][0]); EXPECT_THROW(Parse(bad.dump()),std::exception);
}
TEST(CapLabImport, ValidatesPreviewAtCppBoundary) {
    auto v=FixturePreview(); v["columns"][0][0]=0; EXPECT_THROW(PreviewTable(v,100),std::exception);
    v=FixturePreview(); v["columns"][1].erase(0); EXPECT_THROW(PreviewTable(v,100),std::exception);
    v=FixturePreview(); v["columns"][2][0]=-1; EXPECT_THROW(PreviewTable(v,100),std::exception);
    EXPECT_THROW(PreviewTable(FixturePreview(),INFINITY),std::exception);
}
TEST(CapLabImport, UndoRedoAndRepeatedNamesKeepStableReferences) {
    Project p;
    ImportChange first(p,FixturePreview(),100,CFTemplate{});
    const auto sample=p.samples[0].id, sweep=p.sweeps[0].id, graph=p.graph;
    ImportChange second(p,FixturePreview(),200,CFTemplate{});
    EXPECT_EQ(p.samples.size(),2); EXPECT_NE(p.samples[1].id,sample); EXPECT_EQ(p.graph,graph);
    Validate(p);
    second.Undo(); first.Undo(); EXPECT_TRUE(p.samples.empty()); EXPECT_EQ(p.graph,0);
    first.Redo(); second.Redo(); Validate(p);
    EXPECT_EQ(p.samples[0].id,sample); EXPECT_EQ(p.sweeps[0].id,sweep); EXPECT_EQ(p.graph,graph);
}
}

namespace SST::Prototypes::CapLab {
inline Json BundleFixture() {
    auto m = FixturePreview();
    m["kind"]="FrequencySweep"; m["variant"]="Cp_Rp";
    m["names"]={"f","C","Rp"}; m["units"]={"Hz","F","Ohm"}; m["frequency_Hz"]=nullptr;
    return Json{{"source","fixture"},{"profile","lab_as_cp_rp"},{"sha256","fixture"},
        {"samples",Json::array({{{"name","sample"},{"area_m2",3.7e-6},{"metadata",Json::object()},{"measurements",Json::array({m})}}})},
        {"historical",Json::array()}};
}
TEST(CapLabM2, BundleIsOneUndoEntryAndKeepsIDsAcrossRedo) {
    Project p; ImportChange base(p,FixturePreview(),100,CFTemplate{});
    const auto original = Serialize(p);
    BundleChange first(p,BundleFixture()); const auto once = Serialize(p);
    BundleChange second(p,BundleFixture()); const auto twice = Serialize(p);
    EXPECT_EQ(p.samples.size(),3); EXPECT_EQ(p.measurements.size(),2);
    EXPECT_NE(p.samples[1].id,p.samples[2].id);
    second.Undo(); EXPECT_EQ(Serialize(p),once);
    first.Undo(); EXPECT_EQ(Serialize(p),original);
    base.Undo(); EXPECT_TRUE(p.samples.empty());
    base.Redo();
    auto restored=Json::parse(Serialize(p)), baseline=Json::parse(original);
    EXPECT_GT(restored["engine"]["revision"],baseline["engine"]["revision"]);
    restored["engine"]["revision"]=baseline["engine"]["revision"];
    EXPECT_EQ(restored,baseline);
    first.Redo(); second.Redo(); EXPECT_EQ(Serialize(p),twice);
}
TEST(CapLabM2, FailedLastMeasurementLeavesWholeDocumentUnchanged) {
    auto p = FixtureProject(); const auto before = Serialize(p);
    auto bundle = BundleFixture();
    bundle["samples"].push_back(bundle["samples"][0]);
    bundle["samples"][1]["measurements"][0]["columns"][0][0] = 0;
    EXPECT_THROW((BundleChange{p,bundle}),std::exception);
    EXPECT_EQ(Serialize(p),before);
}
}
