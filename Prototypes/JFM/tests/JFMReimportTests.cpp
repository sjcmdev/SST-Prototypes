#include <gtest/gtest.h>
#include "IO/JFMReimport.hpp"
#include "IO/JFMNativeDat.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"
#include "IO/JFMProjectJobs.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "App/JFMCommands.hpp"
#include "IO/JFMImportScript.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Events/JFMEvents.hpp"
#include <chrono>

namespace SST::Prototypes::JFM {
namespace {
struct ReimportFixture : testing::Test {
    Path source{FileSystem::TempDirectoryPath()/("jfm-reimport-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"_300K.dat")};
    Ref<JFMWorkspaceStore> store=CreateRef<JFMWorkspaceStore>();
    ProjectHandle project=store->GetActiveProjectHandle();CharacteristicId id=0;
    JobContext context{[](float,float){},[](const std::string&){},[](const std::string&){},[](JobLogLevel,const std::string&){},[]{return false;}};
    ~ReimportFixture(){std::error_code e;std::filesystem::remove(source.Native(),e);}
    void Write(const std::string& text){std::string error;ASSERT_TRUE(TextFileIO::Save(source,text,error))<<error;}
    void SetUp() override {
        Write("V [V];I [A]\n0;1\n1;2\n");auto parsed=ImportNativeDat({source},{},{});ASSERT_TRUE(parsed);
        id=store->AddCharacteristics(project,std::move(parsed->characteristics)).at(0);
    }
    Ref<const JFMReimportPlan> Preview() {
        JFMReimportJob job({},project,*store->CaptureProjectState(project),{id},Path{});job.Execute(context);
        EXPECT_TRUE(job.result->errors.empty());return job.result;
    }
    Result<void> Apply(Ref<const JFMReimportPlan> plan,bool local=false,bool grid=false,bool fresh=false) {
        auto command=CreateJFMReimportCommand(store,std::move(plan),local,grid,fresh);CommandContext ctx;return command->Execute(ctx);
    }
};
}
TEST_F(ReimportFixture, NoOpDoesNotDirtyIncrementRevisionOrCreateUndo) {
    auto plan=Preview();ASSERT_EQ(plan->items.size(),1u);EXPECT_TRUE(plan->items[0].diff.unchanged);
    const auto revision=store->GetProjectRevision(project);auto command=CreateJFMReimportCommand(store,plan);CommandContext ctx;
    ASSERT_TRUE(command->Execute(ctx));EXPECT_FALSE(command->IsUndoable());EXPECT_EQ(store->GetProjectRevision(project),revision);
}
TEST_F(ReimportFixture, NativeImportPublicationRecordsTheDomainTransactionAndReopens) {
    auto bus=CreateRef<EventBus>();auto commands=CreateRef<CommandRegistry>();auto undo=CreateRef<UndoStack>();commands->SetUndoStack(undo);
    RegisterJFMCommands({bus,commands,CreateRef<KeymapResolver>(),store,CreateRef<JFMUserSettingsStore>(Path{}),CreateRef<JFMImportDialogState>()});
    auto parsed=ImportNativeDat({source},{},{});ASSERT_TRUE(parsed);
    std::vector<JFMCharacteristicRecord> records;for(auto& c:parsed->characteristics)records.push_back({std::move(c.info),CreateRef<const JFMCharacteristicData>(std::move(c.data))});
    CommandContext ctx;ctx.Set("project",project);ctx.Set("fit_after_import",false);
    ctx.Set("batches",std::vector<ImportCompleted>{{std::move(records),{}, {},{},"Recorded series",true,project}});
    ASSERT_TRUE(commands->Execute(CommandID{JFMImportApplyCommandId},std::move(ctx)));
    const auto after=store->GetProjectSnapshot(project);ASSERT_EQ(after.characteristics.size(),2u);ASSERT_EQ(after.importHistory.size(),1u);
    auto saved=JFMProjectYamlSerializer::Serialize(after);ASSERT_TRUE(saved);auto reopened=JFMProjectYamlSerializer::Deserialize(*saved);ASSERT_TRUE(reopened);
    EXPECT_EQ(ImportHistoryAsPython(after),ImportHistoryAsPython(*reopened));
    ASSERT_TRUE(undo->Undo());EXPECT_EQ(store->GetProjectSnapshot(project).characteristics.size(),1u);EXPECT_TRUE(store->GetProjectSnapshot(project).importHistory.empty());
    ASSERT_TRUE(undo->Redo());EXPECT_EQ(store->GetProjectSnapshot(project).characteristics.size(),2u);EXPECT_EQ(ImportHistoryAsPython(store->GetProjectSnapshot(project)),ImportHistoryAsPython(after));
}
TEST_F(ReimportFixture, ChangedValuesRequireApplyAndPreserveIdsMetadataAndUndo) {
    ASSERT_TRUE(store->SetCharacteristicMetadata(project,{id},"arbitrary_reviewer","owner"));
    auto snapshot=*store->CaptureProjectState(project);sst::plotlab::MetadataField field;field.name="owner_tag";field.value=std::string{"keep"};
    snapshot.project.characteristics[0].importMetadata.push_back(field);store->RestoreProjectState(project,std::move(snapshot));
    Write("V [V];I [A]\n0;3\n1;4\n");auto plan=Preview();ASSERT_FALSE(plan->items[0].diff.unchanged);
    EXPECT_EQ(store->FindCharacteristicRecord({project,id})->data->current[0],1);
    auto command=CreateJFMReimportCommand(store,plan);CommandContext ctx;ASSERT_TRUE(command->Execute(ctx));
    EXPECT_EQ(store->FindCharacteristicRecord({project,id})->data->current[0],3);
    EXPECT_EQ(store->FindCharacteristic({project,id})->info.metadata.at("arbitrary_reviewer"),"owner");
    EXPECT_EQ(store->FindCharacteristic({project,id})->info.importMetadata.back().name,"owner_tag");
    ASSERT_TRUE(command->Undo(ctx));EXPECT_EQ(store->FindCharacteristicRecord({project,id})->data->current[0],1);
    ASSERT_TRUE(command->Redo(ctx));EXPECT_EQ(store->FindCharacteristicRecord({project,id})->data->current[0],3);
    EXPECT_TRUE(Preview()->items[0].diff.unchanged);
}
TEST_F(ReimportFixture, LocalEditsAreProtectedAfterYamlReopen) {
    auto state=*store->CaptureProjectState(project);auto edited=CreateRef<JFMCharacteristicData>(*state.characteristicData.at(id));edited->current[0]=42;
    state.characteristicData[id]=edited;store->RestoreProjectState(project,state);
    auto yaml=JFMProjectYamlSerializer::Serialize(state.project);ASSERT_TRUE(yaml);
    auto reopened=JFMProjectYamlSerializer::Deserialize(*yaml);ASSERT_TRUE(reopened);state.project=std::move(*reopened);
    store->RestoreProjectState(project,state);auto plan=Preview();EXPECT_TRUE(plan->items[0].diff.localEdits);
    EXPECT_FALSE(Apply(plan));EXPECT_EQ(store->FindCharacteristicRecord({project,id})->data->current[0],42);
    ASSERT_TRUE(Apply(plan,true));EXPECT_TRUE(Preview()->items[0].diff.unchanged);
}
TEST_F(ReimportFixture, GridRequiresConsentAndSchemaRequiresNewImport) {
    Write("V [V];I [A]\n0;1\n2;2\n");auto grid=Preview();ASSERT_TRUE(grid->items[0].diff.gridChanged);
    EXPECT_FALSE(Apply(grid));ASSERT_TRUE(Apply(grid,false,true));
    Write("V [V];I [mA]\n0;1\n2;2\n");auto schema=Preview();ASSERT_TRUE(schema->items[0].diff.schemaChanged);
    EXPECT_FALSE(Apply(schema,true,true));ASSERT_TRUE(Apply(schema,false,false,true));
    EXPECT_EQ(store->GetProjectSnapshot(project).characteristics.size(),2u);
    EXPECT_EQ(store->FindCharacteristic({project,id})->info.columns[1].unit,"A");
}
TEST_F(ReimportFixture, BundleReopenKeepsLocalDataAndTheOriginalBaseline) {
    auto state=*store->CaptureProjectState(project);auto edited=CreateRef<JFMCharacteristicData>(*state.characteristicData.at(id));edited->current[0]=42;
    state.characteristicData[id]=edited;store->RestoreProjectState(project,state);
    const Path bundle{source.Utf8()+".jfm"};
    struct Cleanup {Path root;~Cleanup(){std::error_code e;std::filesystem::remove_all(root.Native(),e);}} cleanup{bundle};
    auto saved=JFMProjectBundleSerializer::Save(bundle,*store->CaptureProjectBundle(project));ASSERT_TRUE(saved)<<saved.Error().technicalDetails;
    auto loaded=JFMProjectBundleSerializer::Load(bundle);ASSERT_TRUE(loaded)<<loaded.Error().technicalDetails;
    project=store->AttachProjectBundle(std::move(loaded->snapshot),bundle);
    auto plan=Preview();ASSERT_EQ(plan->items.size(),1u);EXPECT_TRUE(plan->items[0].diff.localEdits);
    EXPECT_EQ(store->FindCharacteristicRecord({project,id})->data->current[0],42);
    EXPECT_FALSE(Apply(plan));ASSERT_TRUE(Apply(plan,true));
}
TEST_F(ReimportFixture, StaleProjectAndSourceAreRejectedAndLegacyNeedsExplicitReplace) {
    auto plan=Preview();Write("V [V];I [A]\n0;3\n1;4\n");EXPECT_FALSE(Apply(plan));
    plan=Preview();store->RenameCharacteristic(project,id,"edited");EXPECT_FALSE(Apply(plan));
    auto state=*store->CaptureProjectState(project);state.project.characteristics[0].importBaseline.reset();store->RestoreProjectState(project,state);
    auto legacy=Preview();EXPECT_TRUE(legacy->items[0].diff.localEdits);EXPECT_FALSE(Apply(legacy));ASSERT_TRUE(Apply(legacy,true));
}
TEST(JFMImportCompatibility, OwnerReviewProjectReportsMissingSourcesAndMaterializesRelinkedCopy) {
    const auto data=std::filesystem::path(__FILE__).parent_path()/"fixtures/compatibility";
    const auto path=data/"synthetic.jfm.yaml";
    std::string original,error;ASSERT_TRUE(TextFileIO::Load(Path{path},original,error))<<error;
    auto parsed=JFMProjectYamlSerializer::Deserialize(original);ASSERT_TRUE(parsed);const auto originalProject=parsed.Value();ASSERT_EQ(originalProject.characteristics.size(),3u);
    auto bus=CreateRef<EventBus>();std::vector<JFMCharacteristicRecord> records;std::vector<std::string> warnings;
    auto subscription=bus->Subscribe<ProjectDataMaterializationCompleted>([&](const auto& event){records=event.characteristics;warnings=event.warnings;});
    JobContext context{[](float,float){},[](const std::string&){},[](const std::string&){},[](JobLogLevel,const std::string&){},[]{return false;}};
    MaterializeProjectDataJob missing(bus,originalProject,Path{"no-python-required"});missing.Execute(context);bus->ProcessQueue();
    const auto missingCount=std::count_if(originalProject.characteristics.begin(),originalProject.characteristics.end(),[](const auto& c){return !std::filesystem::exists(c.sourcePath.Native());});
    EXPECT_EQ(warnings.size(),missingCount);EXPECT_EQ(records.size()+missingCount,3u);
    auto copy=originalProject;
    for(auto& c:copy.characteristics)c.sourcePath=Path::FromResolved(std::filesystem::path(data)/c.sourcePath.filename().Native());
    auto encoded=JFMProjectYamlSerializer::Serialize(copy);ASSERT_TRUE(encoded);auto reopened=JFMProjectYamlSerializer::Deserialize(*encoded);ASSERT_TRUE(reopened);
    MaterializeProjectDataJob materialize(bus,*reopened,Path{"no-python-required"});materialize.Execute(context);bus->ProcessQueue();
    EXPECT_TRUE(warnings.empty());ASSERT_EQ(records.size(),3u);
    for(std::size_t n=0;n<records.size();++n) {
        EXPECT_EQ(records[n].info.id,originalProject.characteristics[n].id);EXPECT_EQ(records[n].info.importOptions,originalProject.characteristics[n].importOptions);
        EXPECT_EQ(records[n].info.metadata,originalProject.characteristics[n].metadata);ASSERT_TRUE(records[n].data);EXPECT_GT(records[n].data->voltage.size(),10u);
        ASSERT_EQ(records[n].data->voltage.size(),21u);
        for(std::size_t row=0;row<21;++row) {
            EXPECT_DOUBLE_EQ(records[n].data->voltage[row],static_cast<double>(row)/20);
            EXPECT_DOUBLE_EQ(records[n].data->current[row],static_cast<double>(row*row+n+1)*1e-6);
        }
    }
    std::string after;ASSERT_TRUE(TextFileIO::Load(Path{path},after,error));EXPECT_EQ(after,original);
}
}
