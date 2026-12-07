#include <gtest/gtest.h>
#include "TestProject.hpp"
#include "IO/PrototypeWorkflow.hpp"
#include "CapLabCommands.hpp"
#include "Domain/CapLabSourceOperations.hpp"
#include "sst/plotlab/host/GraphExportUi.hpp"
#include "IO/ImportGroupsJson.hpp"
#include "IO/PythonSession.hpp"

namespace SST::Prototypes::CapLab {
TEST(CapLabTypedBoundary, MeasurementRecordsKeepPresenceNullsIntegersAndExtensions) {
    const Json header{{"kind","CVSweep"},{"names",{"V","C"}},{"units",{"V","F"}},
        {"source_rows",{1,2}},{"temperature_K",300},{"frequency_Hz",nullptr},
        {"future",{{"value",42},{"labels",{"keep","both"}}}},
        {"groups",Json::array({{{"bias_V",nullptr},{"rows",{0,1}},{"future_group",true}}})}};
    auto metadata=MeasurementMetadataFromJson(header);
    EXPECT_EQ(metadata.temperature_K,300.);EXPECT_FALSE(metadata.frequency_Hz);
    EXPECT_TRUE(metadata.contains("frequency_Hz"));EXPECT_FALSE(metadata.contains("bias_V"));
    EXPECT_EQ(MeasurementMetadataJson(metadata),header);
    EXPECT_TRUE(MeasurementMetadataJson(metadata).at("temperature_K").is_number_integer());
    const auto record=MakeMeasurement(11,7,{12,13},metadata);
    MeasurementRecord decoded;ReadRecordField(RecordFieldJson(record),decoded);EXPECT_EQ(decoded,record);
    auto replacement=MeasurementMetadataFromJson(Json{{"kind","CVSweep"},{"temperature_K",nullptr}});
    CompleteMeasurementMetadata(replacement,metadata);
    EXPECT_FALSE(replacement.temperature_K);EXPECT_EQ(replacement.names,metadata.names);
    EXPECT_EQ(replacement.extensions,metadata.extensions);EXPECT_GT(RecordBytes(record),sizeof(record));
    auto bad=header;bad["source_rows"]={-1};EXPECT_THROW(MeasurementMetadataFromJson(bad),std::invalid_argument);
    bad=header;bad["temperature_K"]=true;EXPECT_THROW(MeasurementMetadataFromJson(bad),std::invalid_argument);
}
TEST(CapLabTypedBoundary, TypedMetadataSharesRowsAndRemapsKnownAndExtensionReferences) {
    auto metadata=MeasurementMetadataFromJson(Json{{"id",7u},{"sample_id",3u},{"source","old.dat"},{"source_rows",{1,2}},
        {"groups",Json::array({{{"row_ids",{11u,12u}},{"future",{{"source","old.dat"},{"row_id",11u}}}}})},
        {"future",{{"source","old.dat"},{"measurement_id",7u},{"unrelated",11u}}}});
    auto copy=metadata;EXPECT_EQ(copy.source_rows,metadata.source_rows);
    RelinkMeasurementMetadata(copy,"old.dat","new.dat");
    RemapMeasurementMetadata(copy,[](pl::Id id){return id+100;});
    EXPECT_EQ(copy.source_rows,metadata.source_rows);EXPECT_EQ(copy.sourceRows(),metadata.sourceRows());
    const auto encoded=MeasurementMetadataJson(copy);
    EXPECT_EQ(encoded.at("id"),107);EXPECT_EQ(encoded.at("sample_id"),103);
    EXPECT_EQ(encoded.at("groups")[0].at("row_ids"),Json::array({111u,112u}));
    EXPECT_EQ(encoded.at("future").at("source"),"new.dat");
    EXPECT_EQ(encoded.at("future").at("measurement_id"),107);EXPECT_EQ(encoded.at("future").at("unrelated"),11);
    EXPECT_EQ(encoded.at("groups")[0].at("future").at("row_id"),111);
    EXPECT_EQ(metadata.source,"old.dat");
}
TEST(CapLabTypedBoundary, LiveHistoryDeliversQueuedDocumentEvents) {
    Threading::SetMainThread();PythonSession session;session.state.Document().project=FixtureProject();
    int delivered=0;auto listener=session.bus->Subscribe<DocumentChanged>([&](const auto&){++delivered;});
    CommandContext edit;edit.Set("edit",Json{{"action","rename_sample"},{"sample_id",session.state.Document().project.samples.front().id},{"name","Live history"}});
    ASSERT_TRUE(session.commands->Execute(CommandID{"caplab.tree"},std::move(edit)));
    EXPECT_EQ(delivered,0);
    ASSERT_TRUE(session.Undo());EXPECT_EQ(delivered,2);
    ASSERT_TRUE(session.Redo());EXPECT_EQ(delivered,3);
}
TEST(CapLabTypedBoundary, EngineFileDomUsesTheSameCodecAndValidation) {
    const auto project=FixtureProject();const auto encoded=project.engine->toJsonValue();
    EXPECT_EQ(pl::Project::fromJsonValue(encoded).toJsonValue(),encoded);
    EXPECT_EQ(ProjectFromJson(ProjectJson(project)).engine->toJsonValue(),encoded);
    auto invalid=encoded;invalid["version"]=pl::Project::formatVersion+1;
    EXPECT_THROW(pl::Project::fromJsonValue(invalid),std::runtime_error);
}
TEST(CapLabTypedBoundary, ConfirmedPhysicalMetadataMustBeNumericBeforeGrouping) {
    auto profile=Json{{"schema_version",2},{"index_base",0},{"name","Physical metadata"},
        {"variables",Json::array({{{"id","user.temperature"},{"field","temperature_K"},{"token",1},
            {"suffix","K"},{"numeric",false},{"units","K"},{"confirm",true}}})}};
    auto imported=ImportMeasurementFromJson(FixturePreview());
    imported.metadata.source="wafer_295K.dat";
    const auto textRecipe=pl::edges::importRecipeFromJson(profile);
    EXPECT_THROW(PrepareImportMetadata(imported,textRecipe),std::invalid_argument);
    profile["variables"][0]["numeric"]=true;
    PrepareImportMetadata(imported,pl::edges::importRecipeFromJson(profile));
    EXPECT_EQ(imported.metadata.temperature_K,295);
}
TEST(CapLabTypedBoundary, ImportGroupsKeepNullOverridesRowsAndSourceOrder) {
    CapLabWorkflow state(CreateRef<JobSystem>(nullptr,1));
    state.importTargetSample=42;
    auto measurement=FixturePreview();
    measurement["temperature_K"]=300;
    measurement["bias_V"]=-.5;
    measurement["groups"]=Json::array({{{"rows",{2,0}},{"temperature_K",nullptr}},
        {{"rows",Json::array()},{"temperature_K",300}}});
    ImportPreviewItem<ImportData> source;
    source.source.path=Path{"synthetic.dat"};
    source.value=ImportDataFromJson(measurement);
    state.sourcePreviews.push_back(source);
    state.sourcePreviews.push_back(source);
    auto groups=state.ImportGroups(true);
    ASSERT_EQ(groups.size(),2);
    const auto uiGroups=state.ImportGroups();
    ASSERT_EQ(uiGroups.size(),groups.size());
    EXPECT_EQ(uiGroups[0].key,groups[0].key);
    EXPECT_EQ(uiGroups[0].sources.size(),groups[0].sources.size());
    EXPECT_FALSE(uiGroups[0].sources[0].rowIndices);
    EXPECT_FALSE(uiGroups[1].sources[0].rowIndices);
    EXPECT_EQ(groups[0].key.targetSampleId,42);
    EXPECT_FALSE(groups[0].key.temperatureK);
    EXPECT_EQ(groups[1].key.temperatureK,300);
    EXPECT_EQ(groups[0].key.biasV,-.5);
    ASSERT_EQ(groups[0].sources.size(),2);
    ASSERT_TRUE(groups[0].sources[0].rowIndices);
    EXPECT_EQ(*groups[0].sources[0].rowIndices,(std::vector<std::size_t>{2,0}));
    ASSERT_TRUE(groups[1].sources[0].rowIndices);
    EXPECT_TRUE(groups[1].sources[0].rowIndices->empty());
    const auto json=ImportGroupsJson(groups);
    EXPECT_TRUE(json[0]["temperature_K"].is_null());
    EXPECT_TRUE(json[0]["frequency_Hz"].is_null());
    EXPECT_EQ(json[0]["kind"],"FrequencySweep");
    EXPECT_EQ(json[0]["variant"],"Cp_Rp");
    EXPECT_EQ(json[0]["sources"][0]["source_id"],source.source.path.Utf8());
    measurement.erase("groups");
    state.sourcePreviews[0].value=ImportDataFromJson(measurement);
    state.sourcePreviews.resize(1);
    groups=state.ImportGroups();
    ASSERT_EQ(groups.size(),1);
    EXPECT_FALSE(groups[0].sources[0].rowIndices);
    EXPECT_TRUE(ImportGroupsJson(groups)[0]["sources"][0]["row_indices"].is_null());
}
TEST(CapLabTypedBoundary, OriginalSourceColumnsStaySharedAcrossPublicationSnapshotsAndFileEdges) {
    auto measurement=FixturePreview();
    measurement["kind"]="FrequencySweep";measurement["variant"]="Cp_Rp";
    measurement["names"]={"f","C","Rp"};measurement["units"]={"Hz","F","Ohm"};
    measurement["frequency_Hz"]=nullptr;
    measurement["source_columns"]={{1.,nullptr,3.},{4.,5.,6.}};measurement["source_column_rows"]={1,2,3};
    const Json bundle{{"samples",Json::array({{{"name","synthetic"},{"area_m2",nullptr},{"metadata",Json::object()},
        {"measurements",Json::array({measurement})}}})},{"historical",Json::array()}};
    const auto imported=ImportDataFromJson(bundle);
    const auto raw=imported.samples[0].measurements[0].sourceColumns;
    ASSERT_TRUE(raw);ASSERT_TRUE(raw->columns);ASSERT_TRUE(raw->rows);
    EXPECT_FALSE(imported.samples[0].measurements[0].metadata.contains("source_columns"));
    EXPECT_FALSE(imported.samples[0].measurements[0].metadata.contains("source_column_rows"));
    EXPECT_EQ(ImportDataJson(imported),bundle);
    Project p;BundleChange change(p,imported);
    const auto id=p.measurements[0].id;
    EXPECT_EQ(p.sources.at(id).sourceColumns,raw);
    EXPECT_FALSE(p.measurements[0].metadata.contains("source_columns"));
    EXPECT_FALSE(p.sources.at(id).provenance->contains("source_columns"));
    const auto snapshot=CloneProject(p);auto input=AnalysisMeasurement(p,id);
    EXPECT_EQ(input.sourceColumns,raw);EXPECT_EQ(snapshot.sources.at(id).sourceColumns,raw);
    auto record=Json{{"id",123},{"inputs",Json::array({MeasurementJson(input)})},
        {"settings",{{"measurements",Json::array({MeasurementJson(input)})}}}};
    const auto encodedRecord=record;ReadAnalysisInputs(p,record);
    EXPECT_EQ(p.analysisInputs.at(123)[0].sourceColumns,raw);
    EXPECT_FALSE(record["inputs"][0].contains("source_columns"));
    EXPECT_FALSE(record["settings"]["measurements"][0].contains("source_columns"));
    WriteAnalysisInputs(p,record);EXPECT_EQ(record,encodedRecord);p.analysisInputs.clear();
    const auto text=Serialize(p);auto loaded=Parse(text);
    EXPECT_EQ(Json::parse(Serialize(loaded)),Json::parse(text));
    EXPECT_TRUE(SameSourceColumns(loaded.sources.at(id).sourceColumns,raw));
    EXPECT_EQ(AnalysisMeasurement(loaded,id).sourceColumns,loaded.sources.at(id).sourceColumns);
    auto metadataOnly=Json::parse(text);
    for(auto& object:metadataOnly["engine"]["objects"])if(object["id"]==id)object["source"].erase("provenance");
    const auto metadataOnlyProject=ProjectFromJson(metadataOnly);
    EXPECT_TRUE(SameSourceColumns(metadataOnlyProject.sources.at(id).measurementSourceColumns,raw));
    EXPECT_EQ(ProjectJson(metadataOnlyProject),metadataOnly);
    auto provenanceOnly=Json::parse(text);
    provenanceOnly["measurements"][0]["metadata"].erase("source_columns");
    provenanceOnly["measurements"][0]["metadata"].erase("source_column_rows");
    EXPECT_EQ(ProjectJson(ProjectFromJson(provenanceOnly)),provenanceOnly);
    auto distinctCopies=Json::parse(text);distinctCopies["measurements"][0]["metadata"]["source_columns"][0][0]=42.;
    EXPECT_EQ(ProjectJson(ProjectFromJson(distinctCopies)),distinctCopies);
    change.Undo();EXPECT_TRUE(p.sources.empty());change.Redo();EXPECT_EQ(p.sources.at(id).sourceColumns,raw);
    auto replacement=bundle;replacement["samples"][0]["measurements"][0]["source_columns"][0][0]=42.;
    replacement["samples"][0]["measurements"][0]["sha256"]="changed synthetic source";
    ReplaceMeasurement(p,id,ImportDataFromJson(replacement));
    bool sameSample=false;EXPECT_FALSE(SameAnalysisMeasurement(p,input,sameSample));EXPECT_TRUE(sameSample);
    EXPECT_DOUBLE_EQ(raw->columns->at(0)->at(0),1.);
    EXPECT_EQ(snapshot.sources.at(id).sourceColumns,raw);
    for(const auto& invalid:{Json{{"source_columns",nullptr}},Json{{"source_columns",{1}}},
        Json{{"source_columns",{{"bad"}}}},Json{{"source_column_rows",{-1}}},Json{{"source_column_rows",{1.5}}}})
        EXPECT_THROW(SourceColumnsFromJson(invalid),std::invalid_argument);
    EXPECT_EQ(ImportMeasurementJson(ImportMeasurementFromJson(measurement)),measurement);
    const auto single=ImportMeasurementFromJson(measurement);
    Project legacy;ImportChange singleChange(legacy,single,300,CFTemplate{});
    const auto legacyId=legacy.sweeps[0].id;
    EXPECT_EQ(legacy.sources.at(legacyId).sourceColumns,single.sourceColumns);
    EXPECT_EQ(AnalysisMeasurement(legacy,legacyId).sourceColumns,single.sourceColumns);
    const auto legacySaved=Serialize(legacy);auto reopened=Parse(legacySaved);
    EXPECT_TRUE(SameSourceColumns(reopened.sources.at(legacyId).sourceColumns,single.sourceColumns));
    EXPECT_EQ(Serialize(reopened),legacySaved);
    singleChange.Undo();EXPECT_TRUE(legacy.sources.empty());singleChange.Redo();
    EXPECT_EQ(legacy.sources.at(legacyId).sourceColumns,single.sourceColumns);
}
TEST(CapLabTypedBoundary, SampleMetadataStaysTypedAcrossImportSnapshotsAndFileEdges) {
    const Json metadata{{"notes",std::string("wafer\0A",7)},{"future_tag",{{"nested",{nullptr,true,-5,1.25,"α"}}}},
        {"large_id",std::numeric_limits<std::uint64_t>::max()},{"empty",Json::object()}};
    const Json bundle{{"samples",Json::array({{{"name","sample"},{"area_m2",1e-6},{"metadata",metadata},
        {"future_header",Json::array({1,"keep"})},{"measurements",Json::array({FixturePreview()})}}})},{"historical",Json::array()}};
    const auto imported=ImportDataFromJson(bundle);
    EXPECT_EQ(imported.samples[0].name,"sample");EXPECT_EQ(imported.samples[0].areaM2,1e-6);
    EXPECT_EQ(std::get<std::uint64_t>(imported.samples[0].metadata.at("large_id").value),std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(ImportDataJson(imported),bundle);
    auto publication=bundle;
    auto& measurement=publication["samples"][0]["measurements"][0];
    measurement["kind"]="FrequencySweep";measurement["variant"]="Cp_Rp";
    measurement["names"]={"f","C","Rp"};measurement["units"]={"Hz","F","Ohm"};measurement["frequency_Hz"]=nullptr;
    Project published;BundleChange publish(published,ImportDataFromJson(publication));
    EXPECT_EQ(ProjectJson(published)["samples"][0]["future_header"],bundle["samples"][0]["future_header"]);
    EXPECT_EQ(ProjectJson(Parse(Serialize(published)))["samples"][0]["future_header"],bundle["samples"][0]["future_header"]);
    publish.Undo();publish.Redo();
    EXPECT_EQ(published.samples[0].extensions,imported.samples[0].extensions);
    auto p=FixtureProject();p.samples[0].metadata=imported.samples[0].metadata;
    const auto snapshot=CloneProject(p);const auto id=p.sweeps[0].id;
    const auto input=AnalysisMeasurement(p,id);
    ASSERT_TRUE(input.sampleMetadata);EXPECT_FALSE(input.metadata.contains("sample_metadata"));
    EXPECT_EQ(MeasurementJson(input).at("sample_metadata"),metadata);
    EXPECT_EQ(MeasurementFromJson(MeasurementJson(input)).sampleMetadata,input.sampleMetadata);
    const Json saved{{"id",42},{"inputs",Json::array({MeasurementJson(input)})},
        {"settings",{{"measurements",Json::array({MeasurementJson(input)})}}}};
    auto runtime=saved;ReadAnalysisInputs(p,runtime);
    EXPECT_EQ(p.analysisInputs.at(42)[0].sampleMetadata,input.sampleMetadata);
    EXPECT_FALSE(runtime.at("inputs")[0].contains("sample_metadata"));
    EXPECT_FALSE(runtime.at("settings").at("measurements")[0].contains("sample_metadata"));
    auto conflict=saved;conflict["inputs"][0]["sample_metadata"]["notes"]="different snapshot";
    EXPECT_THROW(ReadAnalysisInputs(p,conflict),std::runtime_error);
    WriteAnalysisInputs(p,runtime);EXPECT_EQ(runtime,saved);
    p.analysisInputs.clear();
    EXPECT_EQ(Serialize(Parse(Serialize(p))),Serialize(p));
    bool sameSample=false;EXPECT_TRUE(SameAnalysisMeasurement(p,input,sameSample));
    p.samples[0].metadata["future_tag"].value=std::string("edited");
    EXPECT_FALSE(SameAnalysisMeasurement(p,input,sameSample));
    EXPECT_EQ(snapshot.samples[0].metadata,*input.sampleMetadata);
    auto invalid=ProjectJson(snapshot);invalid["samples"][0]["metadata"]=Json::array();
    EXPECT_THROW(ProjectFromJson(invalid),std::runtime_error);
    invalid=bundle;invalid["samples"][0]["metadata"]=nullptr;
    EXPECT_THROW(ImportDataFromJson(invalid),std::runtime_error);
}
TEST(CapLabTypedBoundary, UnknownProjectSampleAndSweepFieldsSurviveFrozenProjectRoundtrip) {
    const auto frozen=std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/plmrg1-synthetic.caplab.json";
    std::ifstream file(frozen,std::ios::binary);
    ASSERT_TRUE(file);
    auto encoded=Json::parse(file);
    const Json unknown{{"nested",{nullptr,true,-5,1.25,"α"}},{"uint64",std::numeric_limits<std::uint64_t>::max()},
        {std::string("key\0suffix",10),"retained"},{"empty",Json::object()}};
    encoded["future_project_field"]=unknown;
    encoded["samples"][0]["future_sample_field"]=unknown;
    ASSERT_FALSE(encoded["sweeps"].empty());
    encoded["sweeps"][0]["future_sweep_field"]=unknown;
    const auto project=ProjectFromJson(encoded);
    encoded["engine"]["version"]=pl::Project::formatVersion;
    EXPECT_EQ(ProjectJson(project),encoded);
    EXPECT_EQ(ProjectJson(CloneProject(project)),encoded);
    EXPECT_EQ(ProjectJson(Parse(Serialize(project))),encoded);
    EXPECT_EQ(ProjectJson(Parse(Serialize(Parse(Serialize(project))))),encoded);
}
TEST(CapLabTypedBoundary, ExportSettingsPreserveUndoSnapshotsAndFollowCopyOnWrite) {
    CapLabWorkflow state(CreateRef<JobSystem>(nullptr,1));
    auto& p=state.Document().project;auto& engine=*p.engine;
    const auto graph=engine.reserveId(),layer=engine.reserveId();
    engine.change("Graph",{{graph,engine.root(),"Pomiar żółć",0,pl::Graph{}},{layer,graph,"Layer",0,pl::Layer{}}}).apply(engine);
    p.graph=graph;const auto before=p;
    auto source=CapLabGraphExportSource(state,graph);
    EXPECT_EQ(source.name,"Pomiar żółć-"+std::to_string(graph));
    sst::ui::plot::ExportOptions options;options.widthMm=123;
    source.store(options);
    EXPECT_NE(p.engine,before.engine);
    EXPECT_FALSE(std::get<pl::Folder>(before.engine->object(before.engine->root()).data).exportOptions);
    EXPECT_EQ(source.settings(),options);
    const auto first=p;options.quality=61;source.store(options);
    EXPECT_EQ(std::get<pl::Folder>(first.engine->object(first.engine->root()).data).exportOptions->quality,95);
    EXPECT_EQ(source.settings().quality,61);
    source.clear();
    EXPECT_FALSE(std::get<pl::Folder>(p.engine->object(p.engine->root()).data).exportOptions);
    EXPECT_TRUE(std::get<pl::Folder>(first.engine->object(first.engine->root()).data).exportOptions);
    const auto beforeClear=p;state.view.viewport=sst::ui::plot::Bounds{1,2,3,4};
    source.clearView();EXPECT_NE(p.engine,beforeClear.engine);EXPECT_FALSE(state.view.viewport);
    const auto& reset=std::get<pl::Layer>(p.engine->object(layer).data);
    EXPECT_EQ(reset.spec.autoFit,sst::ui::plot::AutoFit::Once);
    const double x[]{100,1000},y[]{700e-12,900e-12};
    const sst::ui::plot::SeriesEntryView measured{"measurement",{x,y,2}};
    const auto bounds=sst::ui::plot::ResolveBounds(reset.spec,&measured,1,reset.view);
    ASSERT_TRUE(bounds);EXPECT_LT(bounds->minY,y[0]);EXPECT_GT(bounds->maxY,y[1]);
    EXPECT_TRUE(std::get<pl::Folder>(first.engine->object(first.engine->root()).data).exportOptions);
    EXPECT_TRUE(p.engine->objects().contains(graph));EXPECT_TRUE(p.engine->objects().contains(layer));
}
TEST(CapLabTypedBoundary, FreshnessMatchesPackedSnapshotWithoutPackingCurrentColumns) {
    auto p=FixtureProject();
    const auto id=p.sweeps[0].id;
    const auto input=AnalysisMeasurement(p,id);
    auto check=[&] {
        bool sameSample=false;
        EXPECT_EQ(SameAnalysisMeasurement(p,input,sameSample),MeasurementJson(AnalysisMeasurement(p,id))==MeasurementJson(input));
        EXPECT_TRUE(sameSample);
    };
    check();
    p.samples[0].area_m2=2e-6; check(); p.samples[0].area_m2.reset();
    auto object=p.engine->object(p.sweeps[0].capacitance);
    std::get<std::vector<double>>(std::get<pl::Column>(object.data).values())[0]*=2;
    p.engine->change("Edit analysis input",{std::move(object)}).apply(*p.engine);
    check();
    auto missingRow=input;auto rows=std::make_shared<std::vector<pl::Id>>(*input.rowIds);rows->erase(rows->begin());missingRow.rowIds=rows;
    bool sameSample=false;
    EXPECT_FALSE(SameAnalysisMeasurement(p,missingRow,sameSample));
}
TEST(CapLabTypedBoundary, SnapshotMatchesFileRoundtripAndSharesImmutableColumns) {
    auto p=FixtureProject();
    p.engine->reserveId(); // Unused reservations must survive a snapshot.
    auto snapshot=CloneProject(p);
    const auto persisted=Serialize(p);
    EXPECT_EQ(Serialize(snapshot),Serialize(Parse(persisted)));
    EXPECT_NE(snapshot.engine,p.engine);
    const auto column=p.sweeps[0].capacitance;
    EXPECT_EQ(snapshot.engine->objects().at(column),p.engine->objects().at(column));
    auto object=snapshot.engine->object(column);
    std::get<std::vector<double>>(std::get<pl::Column>(object.data).values())[0]=42.;
    snapshot.engine->change("Detached edit",{std::move(object)}).apply(*snapshot.engine);
    EXPECT_EQ(Serialize(p),persisted);
    EXPECT_NE(Serialize(snapshot),persisted);
    EXPECT_EQ(NextEntityId(*p.engine),NextEntityId(*Parse(persisted).engine));
}
TEST(CapLabTypedBoundary, JobTakesProjectWithoutSerializedInput) {
    auto p=FixtureProject();
    DocumentJob job(Operation::Plot,CloneProject(p));
    job.analysisOptions={{"plot_type","C-f"},{"measurement_ids",{p.sweeps[0].id}}};
    JobContext context({},{},{},{},[] {return false;});
    ASSERT_NO_THROW(job.Execute(context));
    ASSERT_TRUE(job.opened);
    EXPECT_NE(job.opened->graph,p.graph);
    EXPECT_EQ(job.opened->sweeps[0].temperature_K,p.sweeps[0].temperature_K);
}
TEST(CapLabTypedBoundary, LegacySourceTextIsLosslessButRuntimeUsesFields) {
    auto p=FixtureProject();
    auto j=ProjectJson(p);
    for (auto &object:j["engine"]["objects"]) if (object["id"]==p.sweeps[0].id) {
        object["source"]["temperature_K"]="1e2";
        object["source"]["source_rows"]="[ 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40 ]";
    }
    auto loaded=ProjectFromJson(j);
    EXPECT_EQ(Serialize(loaded),j.dump());
    EXPECT_EQ(loaded.sources.at(p.sweeps[0].id).rows.size(),40);
    const auto &source=std::get<pl::Worksheet>(loaded.engine->object(p.sweeps[0].id).data).source;
    EXPECT_FALSE(source.contains("source_rows"));
    EXPECT_FALSE(source.contains("temperature_K"));
    EXPECT_EQ(Serialize(CloneProject(loaded)),j.dump());
}
TEST(CapLabTypedBoundary, ViewComparisonUsesStoredFields) {
    sst::ui::plot::PlotViewState a,b;
    a.viewport=b.viewport=sst::ui::plot::Bounds{1,2,3,4};
    EXPECT_TRUE(SameStoredView(a,b));
    a.fitted=true; a.axisState.emplace();
    EXPECT_TRUE(SameStoredView(a,b));
    a.zTicks.push_back({1,"one",false}); EXPECT_FALSE(SameStoredView(a,b));
    b.zTicks=a.zTicks; EXPECT_TRUE(SameStoredView(a,b));
    b.visibility["plot"]=false; EXPECT_FALSE(SameStoredView(a,b));
}
TEST(CapLabTypedBoundary, ExternalHighWaterDoesNotReplayUntrustedReservations) {
    CapLabWorkflow workflow(CreateRef<JobSystem>(nullptr,1));
    auto workspace=workflow.WorkspaceJson();
    const pl::Id high=pl::Id{1}<<50;
    workspace["projects"][0]["next_entity_id"]=high;
    workflow.RestoreWorkspace(workspace);
    EXPECT_EQ(NextEntityId(*workflow.EditSnapshot().engine),high);
    auto exhausted=FixtureProject();
    auto j=ProjectJson(exhausted); j["engine"]["nextId"]=std::numeric_limits<pl::Id>::max();
    exhausted=ProjectFromJson(j);
    EXPECT_EQ(NextEntityId(*exhausted.engine),std::numeric_limits<pl::Id>::max());
}
TEST(CapLabTypedBoundary, PreviewReturnsDataWithoutSerializedTableMetadata) {
    struct Importer final : LabASImporter {
        bool invalid = false;
        ImportData preview(std::string_view,const Path &,char,const MeasurementImportOptions &options,JobContext &) const override {
            EXPECT_TRUE(options.empty());
            auto result=FixturePreview();
            if (invalid) result["columns"][0][0]=0;
            return result;
        }
    };
    DocumentJob job(Operation::Preview,Project{},Path{std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/cf_100K_7.dat"});
    auto importer=std::make_shared<Importer>(); job.importer=importer;
    JobContext context({},{},{},{},[] {return false;});
    ASSERT_NO_THROW(job.Execute(context));
    ASSERT_EQ(job.sourcePreviews.size(),1);
    ASSERT_TRUE(job.sourcePreviews[0].value);
    ASSERT_TRUE(job.imported);
    auto response=ImportDataJson(*job.imported);response.erase("prepared_source");
    EXPECT_EQ(response,FixturePreview());
    EXPECT_FALSE(ImportDataJson(*job.imported).contains("preview_json"));
    importer->invalid=true;
    DocumentJob invalid(Operation::Preview,Project{},job.path); invalid.importer=importer;
    ASSERT_NO_THROW(invalid.Execute(context));
    ASSERT_EQ(invalid.sourcePreviews.size(),1);
    EXPECT_FALSE(invalid.sourcePreviews[0].value);
    EXPECT_TRUE(invalid.sourcePreviews[0].error);
}
TEST(CapLabTypedBoundary, MeasurementMatchesFrozenValuesAndSharesColumnOwnership) {
    auto p=FixtureProject();const auto input=AnalysisMeasurement(p,p.sweeps[0].id);
    ASSERT_EQ(input.columns.size(),3u);ASSERT_TRUE(input.rowIds);EXPECT_EQ(input.rowIds->size(),40u);
    EXPECT_DOUBLE_EQ(input.columns[0]->front(),100.);EXPECT_DOUBLE_EQ(input.columns[1]->front(),8.8601e-10);EXPECT_DOUBLE_EQ(input.columns[2]->front(),134160.);
    const auto &original=std::get<std::vector<double>>(std::get<pl::Column>(p.engine->object(p.sweeps[0].capacitance).data).values());
    EXPECT_EQ(input.columns[1]->data(),original.data());EXPECT_FALSE(input.metadata.contains("columns"));EXPECT_FALSE(input.metadata.contains("row_ids"));
    auto snapshot=CloneProject(p);auto object=p.engine->object(p.sweeps[0].capacitance);
    std::get<std::vector<double>>(std::get<pl::Column>(object.data).values())[0]=42.;p.engine->change("Edit",{std::move(object)}).apply(*p.engine);
    EXPECT_DOUBLE_EQ(input.columns[1]->front(),8.8601e-10);EXPECT_DOUBLE_EQ(AnalysisMeasurement(snapshot,snapshot.sweeps[0].id).columns[1]->front(),8.8601e-10);
}
TEST(CapLabTypedBoundary, AnalysisInputsStayTypedAcrossSaveLoadCloneAndFreshness) {
    auto p=FixtureProject();const auto m=AnalysisMeasurement(p,p.sweeps[0].id);JobContext context({},{},{},{},[]{return false;});
    Json circuit{{"id",p.engine->reserveId()},{"sample_id",p.samples[0].id},{"name","R"},{"schematic",CircuitJson(ccui::importString("R0"))}};
    p.circuits.push_back(CircuitRecordFromJson(circuit));auto result=SimulateIS(m,circuit,{{"temperature_K",100.},{"bias_V",0.}},context);
    ASSERT_EQ(result.inputs.size(),1u);EXPECT_EQ(result.inputs[0].columns[0],m.columns[0]);ASSERT_FALSE(result.plots.empty());
    AppendAnalysis(p,std::move(result));const auto id=p.analyses[0].id;
    EXPECT_FALSE(p.analyses[0].inputs[0].contains("columns"));EXPECT_EQ(p.analysisInputs.at(id)[0].columns[0],m.columns[0]);
    p.analyses[0].settings.extensions["extension"]=ImportExtensionFromJson({{"measurements",Json::array({{{"id",p.sweeps[0].id},{"columns",{{42.}}},{"row_ids",{7u}}}})}});
    const auto text=Serialize(p);auto loaded=Parse(text);EXPECT_EQ(Serialize(loaded),text);
    EXPECT_EQ(loaded.analyses[0].settings.extensions.at("extension"),p.analyses[0].settings.extensions.at("extension"));EXPECT_EQ(Serialize(CloneProject(p)),text);
    bool sameSample=false;EXPECT_TRUE(SameAnalysisMeasurement(loaded,loaded.analysisInputs.at(id)[0],sameSample));EXPECT_TRUE(sameSample);
    EXPECT_EQ(Json::parse(text)["analyses"][0]["inputs"][0],MeasurementJson(m));
    auto conflict=Json::parse(text);auto source=conflict["analyses"][0];source["inputs"][0]["columns"][0][0]=42.;
    conflict["analyses"][0]["source_analyses"]=Json::array({source});
    EXPECT_THROW(ProjectFromJson(conflict),std::runtime_error);
    loaded.samples[0].area_m2=2e-6;RefreshAnalyses(loaded);EXPECT_EQ(loaded.analyses[0].status,"stale");
}
}

TEST(CapLabTypedBoundary, ImportOptionsStayTypedAndKeepUnknownInstrumentFieldsAtEdges) {
    using namespace SST::Prototypes::CapLab;
    static_assert(std::is_same_v<decltype(DocumentJob::importOptions),MeasurementImportOptions>);
    static_assert(std::is_same_v<decltype(ImportProfile::options),MeasurementImportOptions>);
    static_assert(!std::is_constructible_v<MeasurementImportOptions,Json>);
    const Json original={{"profile","lab_is_z"},{"imaginary_sign","-ImZ"},{"area_m2",3.7e-6},
        {"temperature_K",nullptr},{"frequency_Hz",1000.},{"bias_V",-0.1},{"mapping",{{"f",2},{"ReZ",0},{"ImZ",1}}},
        {"units",{{"f","kHz"}}},{"exclude_rows",{2,4}},{"metadata_rules",{{"arbitrary_owner_key","{stem_0}"}}},
        {"custom_variables",Json::array({{{"name","reviewer"},{"source","folder"},{"token_index",1},{"substring_start",2},{"substring_length",3}}})},
        {"future_instrument_field",{{"nested",{true,123,"preserved"}}}}};
    const auto typed=ImportOptionsFromJson(original);
    EXPECT_EQ(typed.profile,"lab_is_z");EXPECT_EQ(typed.mapping->at("f"),2);EXPECT_TRUE(typed.nullFields.contains("temperature_K"));
    EXPECT_EQ(ImportOptionsJson(typed),original);EXPECT_GT(typed.storedBytes(),sizeof(typed));
    auto measurement=FixturePreview();measurement["parser_options"]=original;
    const auto imported=ImportMeasurementFromJson(measurement);ASSERT_TRUE(imported.parserOptions);
    EXPECT_FALSE(imported.metadata.contains("parser_options"));EXPECT_EQ(ImportMeasurementJson(imported),measurement);
    EXPECT_THROW(ImportOptionsFromJson(Json::array()),std::invalid_argument);
    EXPECT_THROW(ImportOptionsFromJson(Json{{"mapping",{{"f","not an index"}}}}),Json::exception);
}

TEST(CapLabTypedBoundary, CircuitSnapshotsAreTypedSharedAndLossless) {
    using namespace SST::Prototypes::CapLab;
    auto p=FixtureProject();
    Json encoded{{"id",p.engine->reserveId()},{"sample_id",p.samples[0].id},{"name","R"},
        {"schematic",CircuitJson(ccui::importString("R0"))},{"owner",{{"future_id",17u},{"note",nullptr}}}};
    auto& schematic=encoded["schematic"];
    schematic.erase("parameter_units");schematic["future"]={{"null",nullptr},{"number",3}};
    schematic["elements"][0].erase("Cj0");schematic["elements"][0]["x"]=0;
    schematic["elements"][0]["future"]="keep";
    const auto c=CircuitRecordFromJson(encoded);
    EXPECT_EQ(RecordFieldJson(c).dump(),encoded.dump());
    p.circuits.push_back(c);
    SST::JobContext context({},{},{},{},[]{return false;});
    auto result=SimulateIS(AnalysisMeasurement(p,p.sweeps[0].id),c,{{"temperature_K",100.},{"bias_V",0.}},context);
    ASSERT_TRUE(result.circuitData.circuit);EXPECT_FALSE(result.record.contains("circuit"));
    const auto owner=result.circuitData.circuit;
    AppendAnalysis(p,std::move(result));const auto aid=p.analyses.back().id;
    EXPECT_EQ(p.analysisCircuits.at(aid).circuit,owner);
    auto copy=CloneProject(p);EXPECT_EQ(copy.analysisCircuits.at(aid).circuit,owner);
    const auto text=Serialize(p);const auto loaded=Parse(text);
    EXPECT_EQ(Serialize(loaded),text);EXPECT_EQ(RecordFieldJson(*loaded.analysisCircuits.at(aid).circuit).dump(),encoded.dump());
    EXPECT_EQ(RecordFieldJson(loaded.circuits[0]).dump(),encoded.dump());
    p.circuits[0].schematic.elements[0].value*=2;RefreshAnalyses(p);
    EXPECT_EQ(p.analyses[0].status,"stale");EXPECT_EQ(*owner,c);
    auto invalid=encoded;invalid["schematic"]["elements"][0]["value_unit"]="F";
    EXPECT_THROW(CircuitRecordFromJson(invalid),std::runtime_error);
    invalid=encoded;invalid["schematic"].erase("nodes");
    EXPECT_THROW(CircuitRecordFromJson(invalid),std::runtime_error);
    invalid=encoded;invalid["schematic"]["wires"]=Json::array({Json::array({schematic["nodes"][0],schematic["nodes"][1],17})});
    EXPECT_THROW(CircuitRecordFromJson(invalid),std::runtime_error);
    invalid=encoded;invalid["schematic"]["future"]=std::string(1024*1024,'x');
    EXPECT_THROW(CircuitRecordFromJson(invalid),std::runtime_error);
}
TEST(CapLabTypedBoundary, TemperatureColorUsesTypedPhysicalIdentity) {
    using namespace SST::Prototypes::CapLab;
    for(double temperature:{20.,100.,297.35,300.}) {
        std::uint64_t hash=14695981039346656037ull;
        const auto key=std::to_string(3)+":"+Json(temperature).dump();
        for(unsigned char c:key){hash^=c;hash*=1099511628211ull;}
        EXPECT_EQ(SampleTemperatureColor(3,temperature),sst::ui::plot::ScientificColor(hash));
    }
    EXPECT_EQ(SampleTemperatureColor(3,std::nullopt),SampleTemperatureColor(3,{}));
}

namespace SST::Prototypes::CapLab {
TEST(CapLabTypedBoundary, AnalysisRecordBuffersRoundTripWithoutRuntimeDom) {
    const Json file{{"id",42u},{"type","Circuit"},{"temperature_K",300},
        {"model_ReZ_Ohm",{1.,nullptr,3.}},{"model_ImZ_Ohm",{0.,0.,0.}},
        {"covariance",{{1.,0.},{0.,2.}}},{"future",{{"flag",true}}},
        {"settings",{{"frequency_Hz",{1.,10.,100.}},{"as_bias_V",nullptr}}}};
    AnalysisRecord native;ReadRecordField(file,native);
    EXPECT_EQ(RecordFieldJson(native),file);
    ASSERT_TRUE(native.model_ReZ_Ohm);EXPECT_TRUE(std::isnan(native.model_ReZ_Ohm->at(1)));
    const auto copy=native;EXPECT_EQ(copy.model_ReZ_Ohm,native.model_ReZ_Ohm);
    AnalysisRecord restored;ReadRecordField(RecordFieldJson(native),restored);
    EXPECT_EQ(native,restored);EXPECT_EQ(RecordFieldJson(restored).at("temperature_K").type(),Json(300).type());
    EXPECT_THROW(ReadRecordField(Json{{"model_ReZ_Ohm",{"bad"}}},restored),std::invalid_argument);
}
}

namespace SST::Prototypes::CapLab {
TEST(CapLabTypedBoundary, LegacyAnalysisIntegerArraysAndMissingFieldsRemainExplicit) {
    const Json file{{"temperature_K",300},{"frequency_Hz",{1,10.,100}},{"covariance",{{1,0.},{0.,2}}},
        {"settings",{{"smoothing",nullptr},{"constants",{{"q_C",1.602e-19},{"source",nullptr},{"owner_note","preserve"}}},{"dlcp_fit",nullptr},{"range_V",{-1,1}},{"frequency_Hz",{1,10,100}}}}};
    AnalysisRecord native;ReadRecordField(file,native);
    EXPECT_EQ(RecordFieldJson(native).dump(),file.dump());
    native.temperature_K=300.5;native.frequency_Hz=std::make_shared<const std::vector<double>>(std::initializer_list<double>{1.5,10.,100.});
    const auto edited=RecordFieldJson(native);EXPECT_DOUBLE_EQ(edited.at("temperature_K").get<double>(),300.5);EXPECT_DOUBLE_EQ(edited.at("frequency_Hz")[0].get<double>(),1.5);
    auto p=FixtureProject();DefectRecord defect;defect.id=p.engine->reserveId();defect.sample_id=p.samples[0].id;defect.name="D";
    defect.present={"id","sample_id","name"};p.defects.push_back(defect);
    EXPECT_THROW(Validate(p),std::runtime_error);
    p.defects[0].include("points");EXPECT_NO_THROW(Validate(p));
}
TEST(CapLabTypedBoundary, HistoricalBuffersKeepLegacyTokensMarkersAndImmutableSnapshots) {
    const Json file{{"sample_id",7u},{"status","historical"},{"future",{{"flag",true}}},
        {"data",{{"defects",nullptr},{"walter",{{"fits",nullptr},{"saved_temps",{300,310.}},
            {"dist_for_integration",{{"E_w",{1,2.}},{"N_T",{3.,{{"value",nullptr},{"reason","historical_nonfinite"}}}},
                {"measurement_id",9u}}},{"selections",{{"fits",nullptr},{"as_for_int",9u}}}}}}}};
    HistoricalRecord native;ReadRecordField(file,native);
    EXPECT_EQ(RecordFieldJson(native).dump(),file.dump());
    const auto copy=native;
    EXPECT_EQ(copy.data.walter->dist_for_integration->E_w,native.data.walter->dist_for_integration->E_w);
    EXPECT_TRUE(std::isnan(native.data.walter->dist_for_integration->N_T->at(1)));
    native.source_data=std::make_shared<const HistoricalData>(native.data);native.include("source_data");
    const auto snapshot=native.source_data;
    RemapAnalysisRecord(native,[](Id id){return id+100;});
    EXPECT_EQ(native.sample_id,107u);
    EXPECT_EQ(native.data.walter->selections.at("as_for_int"),109u);
    EXPECT_EQ(native.data.walter->dist_for_integration->measurement_id,109u);
    EXPECT_EQ(native.source_data->walter->dist_for_integration->E_w,snapshot->walter->dist_for_integration->E_w);
    EXPECT_EQ(snapshot->walter->dist_for_integration->measurement_id,9u);
    EXPECT_EQ(RecordFieldJson(native.source_data).at("walter").at("saved_temps").dump(),"[300,310.0]");
    auto invalid=file;invalid["data"]["walter"]["dist_for_integration"]["E_w"]={true};
    EXPECT_THROW(ReadRecordField(invalid,native),std::invalid_argument);
}
TEST(CapLabTypedBoundary, HistoricalNonfinitePointCoordinatesStayLossless) {
    const Json marker{{"value",nullptr},{"reason","historical_nonfinite"}};
    const Json preview{{"samples",Json::array({{{"name","legacy"},{"area_m2",nullptr},
        {"metadata",Json::object()},{"measurements",Json::array()}}})},
        {"historical",Json::array({{{"sample_index",0},{"status","historical"},{"data",{
            {"defects",Json::array({{{"ft_points",{{marker,500.},{300.,marker}}}}})}}}}})}};
    Project project;BundleChange change(project,ImportDataFromJson(preview));
    const auto& points=project.historical[0].data.defects->at(0).points;
    ASSERT_EQ(points.size(),2u);EXPECT_FALSE(points[0].temperature_K);EXPECT_FALSE(points[1].frequency_Hz);
    EXPECT_FALSE(points[0].measurement_id);EXPECT_FALSE(points[1].measurement_id);
    const auto encoded=RecordFieldJson(project.historical[0]);
    EXPECT_EQ(encoded["data"]["defects"][0]["points"][0]["temperature_K"],marker);
    EXPECT_EQ(encoded["data"]["defects"][0]["points"][1]["frequency_Hz"],marker);
    const auto saved=Serialize(project);EXPECT_EQ(Serialize(Parse(saved)),saved);
    HistoricalRecord decoded;ReadRecordField(encoded,decoded);EXPECT_EQ(decoded,project.historical[0]);
}
TEST(CapLabTypedBoundary, HistoricalMeasurementRawArraysUseSharedBuffersAndKeepLegacyKeys) {
    const Json marker{{"value",nullptr},{"reason","historical_nonfinite"}};
    const Json header{{"historical_source",{{"status","historical"},{"record",{
        {"freq",{100,1000.}},{"1/C^2",{marker,3.}},{"d1/C^2/dV",{5.,marker}},{"owner_note","keep"}}}}}};
    const auto metadata=MeasurementMetadataFromJson(header);const auto copy=metadata;
    const auto& original=std::get<HistoricalMeasurementSource>(*metadata.historical_source).record;
    const auto& shared=std::get<HistoricalMeasurementSource>(*copy.historical_source).record;
    ASSERT_TRUE(original.freq);EXPECT_EQ(shared.freq,original.freq);EXPECT_EQ(shared.inverse_C2,original.inverse_C2);
    EXPECT_TRUE(std::isnan(original.inverse_C2->at(0)));EXPECT_TRUE(std::isnan(original.inverse_C2_derivative->at(1)));
    EXPECT_EQ(MeasurementMetadataJson(metadata).dump(),header.dump());
    EXPECT_EQ(metadata,MeasurementMetadataFromJson(MeasurementMetadataJson(metadata)));
}
}
