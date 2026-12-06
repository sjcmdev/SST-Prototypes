#include <gtest/gtest.h>
#include "Domain/CapLabSourceOperations.hpp"
#include "CapLabCommands.hpp"
#include "TestProject.hpp"
namespace SST::Prototypes::CapLab {
namespace {
Json SourcePreview() {
    auto m=FixturePreview(); m["kind"]="FrequencySweep"; m["variant"]="Cp_Rp";
    m["names"]={"f","C","Rp"}; m["units"]={"Hz","F","Ohm"}; m["frequency_Hz"]=nullptr;
    m["temperature_K"]=200; m["columns"][1][0]=2e-9;
    return {{"samples",Json::array({{{"name","sample"},{"area_m2",nullptr},{"metadata",Json::object()},
        {"measurements",Json::array({m})}}})},{"historical",Json::array()}};
}
}
TEST(CapLabSources, ReplaceAndUndoKeepIdentityAndRejectStaleDiff) {
    auto jobs=CreateRef<JobSystem>(nullptr,1); auto bus=CreateRef<EventBus>(); auto undo=CreateRef<UndoStack>();
    auto commands=CreateRef<CommandRegistry>(); CapLabWorkflow state(jobs,bus,undo); RegisterCommands(commands,bus,state);
    state.Document().project=FixtureProject();
    const auto before=Json::parse(Serialize(state.Document().project));
    const auto id=state.Document().project.sweeps[0].id;
    auto draft=state.EditSnapshot(); state.sourceDiff=ReplaceMeasurement(draft,id,SourcePreview());
    state.sourceImported=ImportDataFromJson(SourcePreview()); state.sourceDraft=draft; state.sourceRevision=state.Document().revision;
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.accept_source"}));
    ASSERT_EQ(state.Document().project.measurements.size(),1);
    EXPECT_EQ(state.Document().project.measurements[0].id,id);
    const auto &engine=*state.Document().project.engine;
    const auto plot=engine.children(engine.children(state.Document().project.graph).at(0)).at(0);
    EXPECT_NE(engine.object(plot).name.find("T = 200"),std::string::npos);
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(Json::parse(Serialize(state.Document().project)),before);
    ASSERT_TRUE(undo->Redo()); EXPECT_EQ(state.Document().project.measurements[0].id,id);
    state.sourceDraft=draft; state.sourceRevision=state.Document().revision; state.Changed();
    EXPECT_FALSE(commands->Execute(CommandID{"caplab.accept_source"}));
}
TEST(CapLabSources, ReimportPreservesUserCurveLabels) {
    auto project=FixtureProject();
    const auto plot=project.engine->children(project.engine->children(project.graph).at(0)).at(0);
    auto object=project.engine->object(plot); object.name="My measured C-f";
    project.engine->change("Custom label",{std::move(object)}).apply(*project.engine);
    ReplaceMeasurement(project,project.sweeps[0].id,SourcePreview());
    EXPECT_EQ(project.engine->object(plot).name,"My measured C-f");
}
TEST(CapLabSources, ReimportKeepsArbitraryMeasurementAndProvenanceMetadataAfterReopen) {
    auto p=FixtureProject();const auto id=p.sweeps[0].id;auto preview=SourcePreview();ReplaceMeasurement(p,id,preview);
    p.measurements[0].metadata.extensions["owner_tag"]=ImportExtensionFromJson(Json{{"name","reviewed"},{"flags",{1,2}}});
    auto provenance=*p.sources.at(id).provenance;provenance.extensions["instrument_extra"].value=std::string("keep");
    p.sources.at(id).provenance=std::make_shared<const MeasurementMetadata>(std::move(provenance));
    p=Parse(Serialize(p));preview["samples"][0]["measurements"][0]["columns"][1][1]=3e-9;
    const auto diff=ReplaceMeasurement(p,id,preview);EXPECT_EQ(diff.changes.changedCells,1u);
    EXPECT_EQ(std::get<std::string>(std::get<SampleMetadata>(p.measurements[0].metadata.extensions.at("owner_tag").value).at("name").value),"reviewed");
    EXPECT_EQ(std::get<std::string>(SourceMetadata(p,id).extensions.at("instrument_extra").value),"keep");
    EXPECT_EQ(Json::parse(Serialize(Parse(Serialize(p)))),Json::parse(Serialize(p)));
}
TEST(CapLabSources, RelinkKeepsTypedAnalysisSnapshotsFreshAndSharesValues) {
    auto p=FixtureProject();const auto mid=p.sweeps[0].id;
    ReplaceMeasurement(p,mid,SourcePreview());
    const auto measurement=AnalysisMeasurement(p,mid);
    Json circuit{{"id",p.engine->reserveId()},{"sample_id",p.samples[0].id},{"name","R"},{"schematic",CircuitJson(ccui::importString("R0"))}};
    p.circuits.push_back(CircuitRecordFromJson(circuit));JobContext context({},{},{},{},[]{return false;});
    AppendAnalysis(p,SimulateIS(measurement,circuit,{{"temperature_K",200.},{"bias_V",0.}},context));
    const auto aid=p.analyses[0].id;
    const auto column=p.analysisInputs.at(aid)[0].columns[0];
    ImportData moved;moved.metadata.source="moved/cf_100K_7.dat";moved.metadata.sha256=SourceMetadata(p,mid).sha256;moved.metadata.present={"source","sha256"};
    RelinkSource(p,mid,moved);
    RefreshAnalyses(p);
    EXPECT_EQ(p.analyses[0].status,"valid");
    EXPECT_EQ(p.analysisInputs.at(aid)[0].metadata.source,"moved/cf_100K_7.dat");
    EXPECT_EQ(p.analysisInputs.at(aid)[0].columns[0],column);
    EXPECT_EQ(Serialize(Parse(Serialize(p))),Serialize(p));
}
TEST(CapLabSources, ImportAndSourceDiffRequireSeparateMetadataConfirmation) {
    auto jobs=CreateRef<JobSystem>(nullptr,1); auto bus=CreateRef<EventBus>(); auto undo=CreateRef<UndoStack>();
    auto commands=CreateRef<CommandRegistry>(); CapLabWorkflow state(jobs,bus,undo); RegisterCommands(commands,bus,state);
    state.Document().project=FixtureProject();
    const auto before=Serialize(state.Document().project);
    auto preview=SourcePreview();
    preview["samples"][0]["measurements"][0]["metadata_conflicts"]=Json::array({{{"field","temperature_K"},{"header",200},{"candidate",300}}});
    auto draft=state.EditSnapshot(); state.sourceDiff=ReplaceMeasurement(draft,draft.sweeps[0].id,preview);
    state.sourceImported=ImportDataFromJson(preview); state.sourceDraft=draft; state.sourceRevision=state.Document().revision;
    state.metadataConfirmed=true;
    EXPECT_FALSE(commands->Execute(CommandID{"caplab.accept_source"}));
    EXPECT_EQ(Serialize(state.Document().project),before);
    state.sourceMetadataConfirmed=true;
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.accept_source"}));
    ASSERT_TRUE(undo->Undo()); EXPECT_EQ(Serialize(state.Document().project),before);
    state.metadataConfirmed=false; state.preview=preview; state.previewRevision=state.Document().revision;
    EXPECT_FALSE(commands->Execute(CommandID{"caplab.import"}));
    EXPECT_EQ(Serialize(state.Document().project),before);
}
TEST(CapLabSources, LegacyPreviewConflictsRequireConfirmation) {
    auto jobs=CreateRef<JobSystem>(nullptr,1); auto bus=CreateRef<EventBus>(); auto undo=CreateRef<UndoStack>();
    auto commands=CreateRef<CommandRegistry>(); CapLabWorkflow state(jobs,bus,undo); RegisterCommands(commands,bus,state);
    auto preview=FixturePreview();
    preview["metadata_conflicts"]=Json::array({{{"field","temperature_K"},{"header",200},{"candidate",100}}});
    state.preview=preview; state.temperature=200;
    EXPECT_FALSE(commands->Execute(CommandID{"caplab.import"}));
    EXPECT_TRUE(state.Document().project.samples.empty());
    state.metadataConfirmed=true;
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.import"}));
    EXPECT_EQ(state.Document().project.sweeps[0].temperature_K,200);
    ASSERT_TRUE(undo->Undo()); EXPECT_TRUE(state.Document().project.samples.empty());
}
TEST(CapLabSources, PlatformDropQueuesSamePreviewCommandAndOwnsUnicodePaths) {
    auto jobs=CreateRef<JobSystem>(nullptr,1); auto bus=CreateRef<EventBus>(); auto undo=CreateRef<UndoStack>();
    auto commands=CreateRef<CommandRegistry>(); CapLabWorkflow state(jobs,bus,undo); RegisterCommands(commands,bus,state);
    std::vector<Path> received; auto subscription=bus->Subscribe<DocumentRequested>([&](const auto &event) {
        EXPECT_EQ(event.operation,Operation::Preview); received=event.sources;
    });
    FilesDroppedEvent event({Path{std::filesystem::path(u8"D:/測定/żółć.dat")}});
    EventVariant queued=event; auto &owned=std::get<FilesDroppedEvent>(queued);
    state.OnEvent(owned); EXPECT_TRUE(owned.handled); EXPECT_TRUE(received.empty());
    bus->ProcessQueue(); ASSERT_EQ(received.size(),1); EXPECT_EQ(received[0],event.paths[0]);
    EXPECT_FALSE(state.preview); EXPECT_TRUE(state.Document().project.samples.empty());
}
TEST(CapLabSources, NamedProfileUsesEngineOptionsAndUndo) {
    pl::ImportOptions options; options.decimal=','; options.extra={{"options",R"({"profile":"lab_is_z","imaginary_sign":"-ImZ"})"}};
    const auto text=pl::importProfilesJson({{"lab",options}});
    EXPECT_EQ(pl::importProfilesJson(pl::importProfilesFromJson(text)),text);
    EXPECT_THROW(pl::importProfilesFromJson(R"({"x":{"delimiter":"xx","decimal":".","header":0,"units":0,"extra":{}}})"),std::exception);
    EXPECT_THROW(pl::importProfilesJson({{"",options}}),std::exception);
    auto invalid=FixtureProject(); auto broken=options; broken.extra["options"]="[";
    EXPECT_THROW(ReadImportProfiles(pl::importProfilesJson({{"broken",broken}})),std::exception);
    invalid.importProfiles["broken"]={broken,{}};
    invalid.importProfiles["broken"].options.nullFields.insert("profile");
    EXPECT_THROW(Serialize(invalid),std::exception);
    auto jobs=CreateRef<JobSystem>(nullptr,1); auto bus=CreateRef<EventBus>(); auto undo=CreateRef<UndoStack>();
    auto commands=CreateRef<CommandRegistry>(); CapLabWorkflow state(jobs,bus,undo); RegisterCommands(commands,bus,state);
    state.importOptions=ImportOptionsFromJson(Json::parse(options.extra.at("options"))); state.decimal=',';
    CommandContext context; context.Set("request",Json{{"action","save"},{"name","lab"}});
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.profile"},std::move(context)));
    const auto restored=Parse(Serialize(state.Document().project)).importProfiles.at("lab");
    EXPECT_EQ(restored.parser.decimal,',');
    EXPECT_EQ(ImportOptionsJson(restored.options),Json::parse(options.extra.at("options")));
    ASSERT_TRUE(undo->Undo()); EXPECT_TRUE(state.Document().project.importProfiles.empty());
    ASSERT_TRUE(undo->Redo()); EXPECT_EQ(state.Document().project.importProfiles.size(),1);
}
}

namespace SST::Prototypes::CapLab {
TEST(CapLabSources, SameContentIsNoOpAndLocalEditsRequireExplicitReplacement) {
    auto jobs=CreateRef<JobSystem>(nullptr,1);auto bus=CreateRef<EventBus>();auto undo=CreateRef<UndoStack>();auto commands=CreateRef<CommandRegistry>();
    CapLabWorkflow state(jobs,bus,undo);RegisterCommands(commands,bus,state);state.Document().project=FixtureProject();
    auto& p=state.Document().project;const auto id=p.sweeps[0].id;
    ReplaceMeasurement(p,id,SourcePreview());
    const auto revision=state.Document().revision,engineRevision=p.engine->revision();
    auto draft=state.EditSnapshot();state.sourceDiff=ReplaceMeasurement(draft,id,SourcePreview());
    EXPECT_TRUE(state.sourceDiff.changes.unchanged);state.sourceDraft=std::move(draft);state.sourceRevision=revision;state.sourceImported=SourcePreview();
    ASSERT_TRUE(commands->Execute(CommandID{"caplab.accept_source"}));EXPECT_EQ(state.Document().revision,revision);EXPECT_EQ(p.engine->revision(),engineRevision);EXPECT_FALSE(undo->CanUndo());
    const auto column=p.measurements[0].columns[1];
    p.engine->setCells(column,0,std::vector<double>{3e-9}).apply(*p.engine);
    draft=state.EditSnapshot();state.sourceDiff=ReplaceMeasurement(draft,id,SourcePreview());EXPECT_TRUE(state.sourceDiff.changes.localEdits);
    state.sourceDraft=std::move(draft);state.sourceRevision=state.Document().revision;state.sourceImported=SourcePreview();
    EXPECT_FALSE(commands->Execute(CommandID{"caplab.accept_source"}));
    state.sourceReplaceLocal=true;ASSERT_TRUE(commands->Execute(CommandID{"caplab.accept_source"}));
    ASSERT_TRUE(undo->Undo());EXPECT_DOUBLE_EQ(std::get<std::vector<double>>(std::get<pl::Column>(state.Document().project.engine->object(column).data).values())[0],3e-9);
}
TEST(CapLabSources, SchemaChangeReturnsReviewAndLeavesDraftUntouched) {
    auto p=FixtureProject();const auto before=Serialize(p);auto imported=SourcePreview();imported["samples"][0]["measurements"][0]["names"][1]="different";
    const auto diff=ReplaceMeasurement(p,p.sweeps[0].id,imported);EXPECT_TRUE(diff.changes.schemaChanged);EXPECT_FALSE(diff.changes.canApply);EXPECT_EQ(Serialize(p),before);
}

}
