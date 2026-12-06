#include "PlotLabDocument.hpp"
#include <gtest/gtest.h>
#include <fstream>
#include <cstdlib>

using namespace SST;
using namespace SST::Prototypes::PlotLab;
namespace {
const auto fixtures=std::filesystem::path(__FILE__).parent_path()/"fixtures/pltag3";
pl::ImportRecipe confirmed() {
    pl::ImportRecipe recipe;
    for(const auto& profile:pl::measurementProfiles())recipe.options.extra["measurement.confirm."+profile.id]="1";
    return recipe;
}
class RecognitionTest:public testing::Test {
protected:
    Document doc{CreateRef<CommandRegistry>(),CreateRef<UndoStack>(),CreateRef<EventBus>()};
    std::filesystem::path root;
    void SetUp() override {root=std::filesystem::path(std::getenv("PLOTINT1_RUN")?std::getenv("PLOTINT1_RUN"):".")/"recognition-tests"/std::to_string(doc.project->id());std::filesystem::create_directories(root);}
    void write(std::string name,std::string text) {std::ofstream(root/name)<<text;}
    std::shared_ptr<const ImportResult> preview(pl::ImportRecipe recipe=confirmed()) {ImportRequest request;request.paths={root};request.recipe=std::move(recipe);request.validate=true;doc.ImportCommand(std::move(request));return doc.WaitImport();}
    std::shared_ptr<const ImportResult> commit(std::shared_ptr<const ImportResult> p) {doc.CommitImport(p);return doc.WaitImport();}
};
}
TEST(MeasurementRecognition, RealCounterexamplesAndExtensionlessSuns) {
    auto recipe=confirmed();
    for(const auto& [name,expected]:std::vector<std::pair<std::string,std::string>>{{"as-modified.dat","as"},{"dlcp-contradiction.dat",""},{"fit-parameters.csv",""},{"suns-no-extension","suns-voc"},{"iv-existing-j.dat","iv"},{"as-raw.dat",""},{"dlcp-raw.dat",""}}) {
        auto plan=pl::planImportFile(fixtures/name,recipe);
        EXPECT_EQ(plan.measurement.selected,expected)<<name;
        EXPECT_EQ(plan.ready(),!expected.empty())<<name;
        EXPECT_FALSE(plan.measurement.candidates.empty());
        if(name=="as-modified.dat")EXPECT_EQ(plan.table->columns.size(),7u);
        if(name=="dlcp-contradiction.dat")EXPECT_TRUE(plan.measurement.candidates.front().contradiction);
    }
}
TEST(MeasurementRecognition, ConfirmationGenericAndManualHeaderlessSchema) {
    pl::ImportRecipe r;auto plan=pl::planImportFile(fixtures/"as-modified.dat",r);EXPECT_FALSE(plan.ready());EXPECT_EQ(plan.measurement.selected,"as");EXPECT_FALSE(plan.measurement.processingConfirmed);
    r.options.extra["measurement.profile"]="generic";plan=pl::planImportFile(fixtures/"dlcp-contradiction.dat",r);ASSERT_TRUE(plan.ready());EXPECT_EQ(plan.table->names[0],"Frequency");
    r=confirmed();r.options.extra["measurement.profile"]="dlcp";plan=pl::planImportFile(fixtures/"dlcp-raw.dat",r);ASSERT_TRUE(plan.ready());EXPECT_EQ(plan.table->names[0],"W");EXPECT_EQ(plan.table->columns[0].units,"um");
    EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(plan.table->columns[0].values())[0],.481113);
    r.options.extra["measurement.profile"]="as";plan=pl::planImportFile(fixtures/"dlcp-contradiction.dat",r);EXPECT_FALSE(plan.ready());
}
TEST(MeasurementRecognition, InstrumentRanksFirstButNeverOverridesContradiction) {
    auto r=confirmed();
    auto plan=pl::planImport("Keithley 2400\nU\tI\nV\tA\n1\t.01\n2\t.02\n","test.dat","test",r);ASSERT_TRUE(plan.ready());EXPECT_EQ(plan.measurement.candidates.front().profile,"iv");EXPECT_EQ(plan.measurement.candidates.front().evidence.front().kind,pl::MeasurementEvidenceKind::Instrument);
    r.preambleLines=1;plan=pl::planImport("Keithley 2400\nFrequency [Hz]\tCapacitance [F]\n1\t1e16\n2\t2e16\n","bad.dat","bad",r);EXPECT_FALSE(plan.ready());EXPECT_TRUE(plan.measurement.selected.empty());
}
TEST(MeasurementRecognition, CustomProfileIsDataAndValidatorWithoutImporterBranch) {
    pl::MeasurementProfile custom;custom.id="owner-profile";custom.label="Owner profile";custom.columns={{"Exposure","s",{},true},{"Signal","V",{}}};
    custom.validate=[](const pl::Table&,pl::MeasurementCandidate& c){c.evidence.push_back({pl::MeasurementEvidenceKind::Values,"Owner validator ran"});};
    auto t=pl::CsvImporter{}.read("Exposure\tSignal\ns\tV\n1\t2\n3\t4\n",{});
    auto result=pl::recognizeMeasurement(t,"",std::span<const pl::MeasurementProfile>(&custom,1));EXPECT_EQ(result.selected,custom.id);EXPECT_EQ(result.candidates[0].evidence[result.candidates[0].evidence.size()-2].message,"Owner validator ran");
}
TEST_F(RecognitionTest, CommandJobProcessingUsesRolesPreservesDataAndOneUndo) {
    write("tags.yaml","define: {Footprint: {unit: cm2, use_as: area}, Thermometer: {unit: K, use_as: temperature}}\ntags: {Footprint: 0.5, Thermometer: 300}\n");
    for(auto name:{"one.dat","two.dat"})write(name,"U\tI\nV\tA\n1\t.1\n2\t.1\n3\t.1\n4\t.08\n");
    auto p=preview();ASSERT_TRUE(p->validated);EXPECT_EQ(doc.undo->GetUndoDepth(),0u);auto result=commit(p);ASSERT_EQ(doc.undo->GetUndoDepth(),1u);
    for(const auto& item:result->items) {
        ASSERT_NE(item.worksheet,0u);auto ids=doc.project->children(item.worksheet);ASSERT_EQ(ids.size(),4u);
        EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(ids[1]).data).values())[0],.1);
        EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(ids[2]).data).values())[0],.2);
        EXPECT_TRUE(std::get<pl::Column>(doc.project->object(ids[1]).data).masks.empty());
    }
    unsigned graphs=0;for(const auto& [id,o]:doc.project->objects())graphs+=std::holds_alternative<pl::Graph>(o->data);EXPECT_EQ(graphs,1u);
    const auto count=doc.project->objects().size();doc.Save(root/"measurement.plotlab");auto loaded=pl::Project::load(root/"measurement.plotlab");EXPECT_EQ(loaded.objects().size(),count);
    ASSERT_TRUE(doc.undo->Undo());EXPECT_EQ(doc.project->objects().size(),1u);ASSERT_TRUE(doc.undo->Redo());EXPECT_EQ(doc.project->objects().size(),count);
    auto repeat=commit(preview());EXPECT_EQ(doc.undo->GetUndoDepth(),1u);EXPECT_EQ(doc.project->objects().size(),count);for(const auto& item:repeat->items)EXPECT_TRUE(item.diff->unchanged);
    write("one.dat","U\tI\nV\tA\n1\t.2\n2\t.2\n3\t.2\n4\t.16\n");
    auto changed=commit(preview());const auto sheet=changed->items[0].worksheet;ASSERT_NE(sheet,0u);
    EXPECT_TRUE(std::get<pl::Worksheet>(doc.project->object(sheet).data).analysisOutdated);
    const auto columns=doc.project->children(sheet);EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(std::get<pl::Column>(doc.project->object(columns[2]).data).values())[0],.2);
}
TEST_F(RecognitionTest, InstrumentRuleIsRequiredForMasking) {
    write("source.dat","Keithley 2400\nU\tI\nV\tA\n1\t.1\n2\t.1\n3\t.1\n4\t.08\n");
    auto r=confirmed();r.options.extra["measurement.mask.keithley"]="1";
    auto result=commit(preview(r));ASSERT_NE(result->items[0].worksheet,0u);const auto ids=doc.project->children(result->items[0].worksheet);
    EXPECT_EQ(std::get<pl::Column>(doc.project->object(ids[1]).data).masks.size(),3u);
    EXPECT_TRUE(doc.undo->Undo());EXPECT_EQ(doc.project->objects().size(),1u);
}
TEST_F(RecognitionTest, AppendDoesNotSilentlySkipConfirmedProcessing) {
    write("source.dat","U\tI\nV\tA\n1\t.1\n2\t.2\n");
    ImportRequest request;request.paths={root};request.recipe=confirmed();request.validate=true;request.placement.mode=pl::ImportDestination::AppendRows;
    doc.ImportCommand(request);auto p=doc.WaitImport();ASSERT_FALSE(p->validated);EXPECT_FALSE(p->items[0].plan->ready());
    request.recipe.options.extra["measurement.profile"]="generic";doc.ImportCommand(request);p=doc.WaitImport();ASSERT_TRUE(p->validated);auto result=commit(p);EXPECT_NE(result->items[0].worksheet,0u);EXPECT_EQ(doc.undo->GetUndoDepth(),1u);
}
TEST_F(RecognitionTest, ExistingDensityNeverOverwrittenAndInvalidAreaRollsBack) {
    std::filesystem::copy_file(fixtures/"iv-existing-j.dat",root/"source.dat",std::filesystem::copy_options::overwrite_existing);
    auto result=commit(preview());ASSERT_NE(result->items[0].worksheet,0u);auto ids=doc.project->children(result->items[0].worksheet);EXPECT_EQ(doc.project->object(ids[2]).name,"j");
    EXPECT_EQ(std::get<pl::Column>(doc.project->object(ids[2]).data).units,"mA/cm2");
    doc.undo->Undo();write("source.dat","U\tI\nV\tA\n1\t.1\n2\t.2\n");
    write("tags.yaml","define: {Footprint: {unit: cm2, use_as: area}}\ntags: {Footprint: -1}\n");
    result=commit(preview());EXPECT_EQ(result->items[0].worksheet,0u);EXPECT_FALSE(result->items[0].diagnostics.empty());EXPECT_EQ(doc.project->objects().size(),1u);
}
