#include <gtest/gtest.h>
#include "App/JFMModelDocument.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"
#include "IO/JFMRuntimeProject.hpp"
#include <sst/physics/jfm_model.hpp>
#include <sst/physics/coupled_diode.hpp>
#include <chrono>
#include <thread>
#include <iostream>
#include <cstdlib>

using namespace SST;
using namespace SST::Prototypes::JFM;
using namespace sst::math::model;
namespace {
std::filesystem::path evidenceRoot() {
    if(const auto* root=std::getenv("SST_PORTABLE_ROOT"))return std::filesystem::path(root)/"model-document-evidence";
    return std::filesystem::temp_directory_path()/"sst-model-document-evidence";
}
JFMModelDraft linearDraft() {
    JFMModelDraft d;d.text="V / R - Iph";d.sigmaA=1e-5;
    d.parameters={{ParameterId(20),"Iph",{amp},.0011,-1,1,true},{ParameterId(10),"R",{ohm},450,10,10000,true}};return d;
}
struct DocumentFixture : testing::Test {
    Ref<JFMWorkspaceStore> store=CreateRef<JFMWorkspaceStore>();
    Ref<JobSystem> jobs=CreateRef<JobSystem>(nullptr,2);
    Ref<CommandRegistry> commands=CreateRef<CommandRegistry>();
    Ref<UndoStack> undo=CreateRef<UndoStack>();
    Ref<JFMModelDocuments> docs;
    ProjectHandle project=store->GetActiveProjectHandle();
    void SetUp() override {
        commands->SetUndoStack(undo);docs=CreateRef<JFMModelDocuments>(store,jobs,commands);
        JFMCharacteristic c;c.info.name="Analytic 500 ohm";c.info.temperatureK=300;
        for(int i=0;i<41;++i){double v=-.2+i*.02;c.data.voltage.push_back(v);c.data.current.push_back(v/500-.001);}
        store->AddImportedCharacteristics({std::move(c)});docs->OnUpdate(0);
    }
    bool wait(const std::function<bool()>& predicate) {
        auto end=std::chrono::steady_clock::now()+std::chrono::seconds(15);
        while(std::chrono::steady_clock::now()<end){docs->OnUpdate(0);if(predicate())return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}return false;
    }
    bool ready() {return wait([&]{auto& s=docs->Session(project);return s.draft&&s.valid&&!s.compiling&&s.valid->model.revision==s.draft->revision;});}
};
}
TEST(JFMModelFormula, AllBlocksAndScalarDagRoundTrip) {
    for(int model=0;model<=10;++model) {
        auto d=model==10?sst::physics::coupledDiodeDefinition():sst::physics::jfmModelDefinition(sst::physics::JfmBuiltin(model));
        auto before=CompileJFMRuntime({"test",1,d});
        auto text=PrintJFMFormula(d);auto parsed=ParseJFMFormula(text,d.parameters);auto after=CompileJFMRuntime({"test",2,parsed});
        EXPECT_EQ(JFMModelSemanticHash(*before->compiled),JFMModelSemanticHash(*after->compiled))<<text;
    }
    const auto text="let z = V / 1[V]; 1[A] * (exp(z) + expm1(z) + log(1 + z*z) + log1p(z*z) + sqrt(z*z) + pow(z,2) - (-z))";
    auto d=ParseJFMFormula(text,{});auto r=CompileJFMRuntime({"scalar",1,d});Workspace w;w.prepare(*r->compiled,0);
    double input[]={.2,300},out=0;
    ASSERT_TRUE(evaluate_batch(*r->compiled,{input,1},{},{},{{&out,1},{}},w));
    EXPECT_NEAR(out,std::exp(.2)+std::expm1(.2)+std::log(1.04)+std::log1p(.04)+.2+.04+.2,1e-14);
    auto printed=PrintJFMFormula(d);auto recompiled=CompileJFMRuntime({"scalar",2,ParseJFMFormula(printed,{})});
    EXPECT_EQ(JFMModelSemanticHash(*r->compiled),JFMModelSemanticHash(*recompiled->compiled));
}
TEST(JFMModelFormula, BoundedSyntaxDimensionsAndMappedSpans) {
    try {ParseJFMFormula("V + )",{});FAIL();}catch(const JFMFormulaError& e){EXPECT_EQ(e.source.begin,4);EXPECT_EQ(e.source.end,5);}
    auto wrong=ParseJFMFormula("V + 1[A]",{});
    try {CompileJFMRuntime({"bad",1,wrong});FAIL();}catch(const ModelError& e){EXPECT_EQ(e.code,ErrorCode::Dimension);EXPECT_EQ(wrong.nodes[std::uint32_t(e.node)].source.begin,0);}
    EXPECT_THROW(ParseJFMFormula("exec(V)",{}),JFMFormulaError);
    EXPECT_THROW(ParseJFMFormula("let V = 2; V",{}),JFMFormulaError);
    EXPECT_THROW(ParseJFMFormula(std::string(JFMFormulaLimit+1,'1'),{}),JFMFormulaError);
    std::string nested="1";for(int i=0;i<300;++i)nested+="^1";
    EXPECT_THROW(ParseJFMFormula(nested,{}),JFMFormulaError);
    EXPECT_THROW(ParseJFMFormula("1e999[A]",{}),JFMFormulaError);
}
TEST(JFMModelFormula, FileEdgesRejectRootedPathsAndPreserveLegacyMetadataIDs) {
    JFMProject p;JFMRuntimeRun run;run.id="legacy / readable ID";p.runtimeRuns.push_back(run);
    const auto root=Path::FromResolved(evidenceRoot());
    std::filesystem::create_directories(root.Native());
    EXPECT_TRUE(SaveJFMRuntimeFiles(p,root,Path("sidecars")));
    for(const auto* path:{"C:outside.h5","/outside.h5","../outside.h5"}) {
        p.runtimeRuns[0].inputFile=path;auto result=LoadJFMRuntimeFiles(p,root);
        EXPECT_FALSE(result);if(!result)EXPECT_NE(result.Error().technicalDetails.find("Runtime artifact"),std::string::npos);
    }
}
TEST_F(DocumentFixture, WorkerLastValidAndSingleUndoHistory) {
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());
    auto& s=docs->Session(project);auto pinned=s.valid;auto curve=s.preview;
    ASSERT_TRUE(curve);EXPECT_NE(s.completion->worker,std::this_thread::get_id());
    auto draft=*store->GetModelDraft(project);draft.text="V + )";
    ASSERT_TRUE(docs->Edit({project,draft}));
    ASSERT_TRUE(wait([&]{return !s.compiling&&s.completion->diagnostic.has_value();}));
    EXPECT_EQ(s.valid->model.revision,pinned->model.revision);
    EXPECT_EQ(s.preview->current,curve->current);EXPECT_EQ(s.completion->diagnostic->source.begin,4);
    EXPECT_FALSE(docs->Run(project,false));
    ASSERT_TRUE(undo->Undo());ASSERT_TRUE(ready());EXPECT_EQ(s.draft->text,linearDraft().text);
    ASSERT_TRUE(undo->Redo());ASSERT_TRUE(wait([&]{return s.draft->text=="V + )"&&!s.compiling;}));
    EXPECT_EQ(s.valid->model.definition.parameters.size(),pinned->model.definition.parameters.size());
}
TEST_F(DocumentFixture, LayoutDoesNotCompileAndStaleSlotCannotPublish) {
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());auto& s=docs->Session(project);
    auto revision=s.draft->revision;auto completion=s.completion;auto job=s.compileJob;
    auto draft=*s.draft;draft.layout.push_back({NodeId(1),15,25});ASSERT_TRUE(docs->Edit({project,draft}));docs->OnUpdate(0);
    EXPECT_EQ(s.draft->revision,revision);EXPECT_EQ(s.completion,completion);EXPECT_EQ(s.compileJob,job);
    ASSERT_TRUE(undo->Undo());docs->OnUpdate(0);EXPECT_TRUE(s.draft->layout.empty());EXPECT_EQ(s.compileJob,job);
    JFMModelCompileSlot slot;auto old=slot.Invalidate();auto current=slot.Invalidate();
    auto a=std::make_shared<JFMModelCompilation>(),b=std::make_shared<JFMModelCompilation>();
    slot.Publish(current,b);slot.Publish(old,a);EXPECT_EQ(slot.Snapshot(),b);
    const auto next=slot.Invalidate();EXPECT_FALSE(slot.Snapshot());
    slot.Publish(current,b);EXPECT_FALSE(slot.Snapshot());slot.Publish(next,a);EXPECT_EQ(slot.Snapshot(),a);
}
TEST_F(DocumentFixture, SharedGestureMergesAndUnknownIRStaysReadOnly) {
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());
    const auto depth=undo->GetUndoDepth(),gesture=docs->NextGesture();
    auto draft=*store->GetModelDraft(project);draft.parameters[0].value=.002;
    ASSERT_TRUE(docs->Edit({project,draft,gesture}));draft.parameters[0].value=.003;
    ASSERT_TRUE(docs->Edit({project,draft,gesture}));EXPECT_EQ(undo->GetUndoDepth(),depth+1);
    ASSERT_TRUE(undo->Undo());EXPECT_DOUBLE_EQ(store->GetModelDraft(project)->parameters[0].value,.0011);
    ASSERT_TRUE(ready());auto model=store->GetProjectSnapshot(project);
    auto node=JFMProjectYamlSerializer::ToNode(model);node["runtime_draft"]["ir"]["math"]=999;
    auto read=JFMProjectYamlSerializer::FromNode(node);ASSERT_TRUE(read);
    EXPECT_EQ(read->runtimeDraft->loadStatus,ErrorCode::UnsupportedSchema);
    EXPECT_FALSE(JFMProjectYamlSerializer::Serialize(*read));
}
TEST_F(DocumentFixture, TypedIREditsCompileDirectlyAndShareFormulaHistory) {
    auto draft=linearDraft();draft.authoredIR=ParseJFMFormula(draft.text,draft.parameters);
    draft.text="This is deliberately not a formula";
    ASSERT_TRUE(docs->Edit({project,draft}));ASSERT_TRUE(ready());auto& s=docs->Session(project);
    auto published=*store->GetModelDraft(project);EXPECT_NE(published.text,draft.text);ASSERT_TRUE(published.authoredIR);
    const auto hash=s.completion->semanticHash,revision=published.revision,job=s.compileJob;
    EXPECT_GT(published.ir.nodes.back().source.end,published.ir.nodes.back().source.begin);
    published.layout.push_back({published.ir.output,20,30});ASSERT_TRUE(docs->Edit({project,published}));docs->OnUpdate(0);
    EXPECT_EQ(s.draft->revision,revision);EXPECT_EQ(s.compileJob,job);
    auto edited=*store->GetModelDraft(project);
    for(auto& node:edited.authoredIR->nodes)if(node.id==edited.authoredIR->output)node.op=Op::Add;
    ASSERT_TRUE(docs->Edit({project,edited}));ASSERT_TRUE(ready());EXPECT_NE(s.completion->semanticHash,hash);
    EXPECT_NEAR(s.preview->current.back(),.6/450+.0011,1e-14);
    ASSERT_TRUE(undo->Undo());ASSERT_TRUE(ready());EXPECT_EQ(s.completion->semanticHash,hash);
    auto saved=JFMProjectYamlSerializer::Serialize(store->GetProjectSnapshot(project));ASSERT_TRUE(saved);
    auto loaded=JFMProjectYamlSerializer::Deserialize(*saved);ASSERT_TRUE(loaded);EXPECT_TRUE(loaded->runtimeDraft->authoredIR);
}
TEST_F(DocumentFixture, NodeCommandsBuildSharedIRRefuseInvalidPinsAndKeepPreview) {
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());auto& s=docs->Session(project);
    const auto original=s.preview;const auto hash=s.completion->semanticHash;
    auto d=*s.draft;const auto divide=std::find_if(d.ir.nodes.begin(),d.ir.nodes.end(),[](auto n){return n.op==Op::Divide;})->id;
    const auto iph=std::find_if(d.ir.nodes.begin(),d.ir.nodes.end(),[](auto n){return n.op==Op::Parameter&&n.parameter==ParameterId(20);})->id;
    JFMNodeEdit add;add.op=Op::Subtract;
    ASSERT_TRUE(docs->EditNode(project,add,docs->NextGesture()));
    ASSERT_TRUE(wait([&]{return !s.compiling&&s.completion->diagnostic.has_value();}));
    ASSERT_TRUE(s.completion->diagnostic->pin);EXPECT_EQ(*s.completion->diagnostic->pin,0u);
    EXPECT_EQ(s.preview->revision,original->revision);
    const auto target=s.draft->authoredIR->nodes.back().id;
    const auto gesture=docs->NextGesture(),undoDepth=undo->GetUndoDepth();
    JFMNodeEdit link;link.action=JFMNodeAction::Connect;link.node=target;link.source=divide;
    ASSERT_TRUE(docs->EditNode(project,link,gesture));link.pin=1;link.source=iph;
    ASSERT_TRUE(docs->EditNode(project,link,gesture));ASSERT_TRUE(ready());
    EXPECT_EQ(undo->GetUndoDepth(),undoDepth+1);
    JFMNodeEdit output;output.action=JFMNodeAction::Output;output.node=target;
    ASSERT_TRUE(docs->EditNode(project,output,docs->NextGesture()));ASSERT_TRUE(ready());
    EXPECT_EQ(s.completion->semanticHash,hash);EXPECT_NE(s.draft->text.find("Iph"),std::string::npos);
    const auto revision=s.draft->revision,job=s.compileJob;
    link.pin=0;link.source=NodeId(0);EXPECT_FALSE(docs->EditNode(project,link,docs->NextGesture()));
    ASSERT_TRUE(s.nodeDiagnostic);EXPECT_EQ(s.nodeDiagnostic->node,target);EXPECT_EQ(s.nodeDiagnostic->pin,0u);
    docs->OnUpdate(0);EXPECT_EQ(s.draft->revision,revision);EXPECT_EQ(s.compileJob,job);
    link.source=target;EXPECT_FALSE(docs->EditNode(project,link,docs->NextGesture()));EXPECT_EQ(s.nodeDiagnostic->code,ErrorCode::Cycle);
    auto layout=*s.draft;layout.layout.push_back({target,120,40,true});ASSERT_TRUE(docs->Edit({project,layout,docs->NextGesture()}));docs->OnUpdate(0);
    EXPECT_EQ(s.compileJob,job);EXPECT_EQ(s.draft->revision,revision);EXPECT_EQ(s.completion->semanticHash,hash);
    ASSERT_TRUE(undo->Undo());docs->OnUpdate(0);EXPECT_TRUE(s.draft->layout.empty());EXPECT_EQ(s.compileJob,job);
    ASSERT_TRUE(undo->Redo());docs->OnUpdate(0);
    auto text=JFMProjectYamlSerializer::Serialize(store->GetProjectSnapshot(project));ASSERT_TRUE(text);
    auto loaded=JFMProjectYamlSerializer::Deserialize(*text);ASSERT_TRUE(loaded);EXPECT_TRUE(loaded->runtimeDraft->layout.back().collapsed);
    ASSERT_TRUE(docs->Run(project,false));ASSERT_TRUE(wait([&]{return bool(s.result);}));
    EXPECT_EQ(s.result->fit.revision,revision);EXPECT_NEAR(s.result->fit.parameters[0],500,1e-6);
    auto settings=*s.draft;settings.parameters.push_back({ParameterId(30),"unused",{dimensionless},1});
    ASSERT_TRUE(docs->Edit({project,settings}));ASSERT_TRUE(ready());
    JFMNodeEdit parameter;parameter.op=Op::Parameter;parameter.pin=30;
    ASSERT_TRUE(docs->EditNode(project,parameter,docs->NextGesture()));ASSERT_TRUE(ready());
    settings=*s.draft;settings.parameters.back().signature.unit=volt;
    ASSERT_TRUE(docs->Edit({project,settings}));ASSERT_TRUE(ready());
    const auto& nodes=s.draft->authoredIR->nodes;
    auto changed=std::find_if(nodes.begin(),nodes.end(),[](const auto& n){return n.op==Op::Parameter&&n.parameter==ParameterId(30);});
    ASSERT_NE(changed,nodes.end());EXPECT_EQ(changed->signature.unit,volt);
    EXPECT_EQ(s.result->fit.revision,revision);
}
TEST_F(DocumentFixture, DirtyFormulaCannotBeOverwrittenByNodeEdit) {
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());
    auto d=*store->GetModelDraft(project);d.text="V / )";ASSERT_TRUE(docs->Edit({project,d}));
    ASSERT_TRUE(wait([&]{return !docs->Session(project).compiling&&docs->Session(project).completion->diagnostic.has_value();}));
    JFMNodeEdit add;EXPECT_FALSE(docs->EditNode(project,add,docs->NextGesture()));
    EXPECT_EQ(store->GetModelDraft(project)->text,"V / )");
}
TEST(JFMModelNodes, AllBlocksAndScalarSignaturesUseRuntimeRules) {
    for(int block=0;block<11;++block) {
        auto d=DefaultJFMModelDraft();d.authoredIR=d.ir;
        JFMNodeEdit add;add.action=JFMNodeAction::AddBlock;add.block=block;ApplyJFMNodeEdit(d,add);
        JFMNodeEdit out;out.action=JFMNodeAction::Output;out.node=d.authoredIR->nodes.back().id;ApplyJFMNodeEdit(d,out);
        auto compiled=CompileJFMRuntime({"nodes",1,*d.authoredIR});EXPECT_TRUE(compiled);
        const auto& n=d.authoredIR->nodes.back();EXPECT_EQ(JFMNodeArity(n),JFMNodeCatalog()[block].inputs.size());
        for(std::size_t k=0;k<JFMNodeArity(n);++k)EXPECT_FALSE(JFMNodePinName(n,k).empty());
    }
    auto d=ParseJFMFormula("1[A] * (exp(0) + expm1(0) + log(1) + log1p(0) + sqrt(4) + pow(2,3) - (-2))",{});
    JFMModelDraft draft;draft.authoredIR=d;JFMNodeEdit out;out.action=JFMNodeAction::Output;out.node=d.output;
    EXPECT_NO_THROW(ApplyJFMNodeEdit(draft,out));
    EXPECT_NO_THROW(CompileJFMRuntime({"scalar",1,*draft.authoredIR}));
}
TEST_F(DocumentFixture, GestureUsesCoarsePreviewAndReleaseRefines) {
    auto c=store->GetSelectedCharacteristic();ASSERT_TRUE(c);c->data.voltage.clear();c->data.current.clear();
    for(int i=0;i<1001;++i){double v=-.2+i*.0008;c->data.voltage.push_back(v);c->data.current.push_back(v/500-.001);}
    ASSERT_EQ(store->UpdateCharacteristicData(project,{*c}),1u);
    auto& s=docs->Session(project);s.gesture=true;
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());
    ASSERT_TRUE(s.preview);EXPECT_TRUE(s.preview->coarse);EXPECT_EQ(s.preview->voltage.size(),512u);
    EXPECT_DOUBLE_EQ(s.preview->voltage.front(),-.2);EXPECT_NEAR(s.preview->voltage.back(),.6,1e-14);
    s.gesture=false;docs->RefinePreview(project);
    ASSERT_TRUE(wait([&]{return s.preview&&!s.preview->coarse&&s.preview->voltage.size()==1001;}));
    EXPECT_NEAR(s.preview->current.back(),.6/450-.0011,1e-14);
    EXPECT_FALSE(s.reference);
}
TEST_F(DocumentFixture, FitMCArchiveAndInvalidDraftReopen) {
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());auto& s=docs->Session(project);
    auto settings=*s.draft;settings.samples=12;ASSERT_TRUE(docs->Edit({project,settings}));docs->OnUpdate(0);
    auto beforeRun=store->CaptureProjectState(project);ASSERT_TRUE(beforeRun);
    store->MarkProjectSaved(project,Path::FromResolved(evidenceRoot()/"history.jfm.yaml"),beforeRun->revision);
    ASSERT_TRUE(docs->Run(project,true));ASSERT_TRUE(wait([&]{return bool(s.result);}));
    EXPECT_NEAR(s.result->fit.parameters[0],500,1e-5);EXPECT_NEAR(s.result->fit.parameters[1],.001,1e-10);
    ASSERT_EQ(s.result->monteCarlo.samples.size(),12u);auto run=s.result->fit.id;auto oldRevision=s.valid->model.revision;
    ASSERT_TRUE(store->RestoreProjectState(project,*beforeRun,false));EXPECT_TRUE(store->IsDirty(project));
    EXPECT_EQ(store->GetProjectSnapshot(project).runtimeRuns.size(),1u);docs->OnUpdate(0);
    auto draft=*s.draft;draft.text="V / R - Iph + )";ASSERT_TRUE(docs->Edit({project,draft}));
    ASSERT_TRUE(wait([&]{return s.completion->diagnostic.has_value()&&!s.compiling;}));
    auto snapshot=store->CaptureProjectBundle(project);ASSERT_TRUE(snapshot);
    const auto root=Path::FromResolved((evidenceRoot()/"native-project")/
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto saved=JFMProjectBundleSerializer::Save(root,*snapshot);ASSERT_TRUE(saved)<<saved.Error().technicalDetails;
    auto loaded=JFMProjectBundleSerializer::Load(root);ASSERT_TRUE(loaded)<<loaded.Error().technicalDetails;
    ASSERT_TRUE(loaded->snapshot.project.runtimeDraft);EXPECT_EQ(loaded->snapshot.project.runtimeDraft->text,draft.text);
    ASSERT_EQ(loaded->snapshot.project.runtimeRuns.size(),1u);const auto& persisted=loaded->snapshot.project.runtimeRuns.front();
    EXPECT_EQ(persisted.id,run);EXPECT_EQ(persisted.revision,oldRevision);ASSERT_TRUE(persisted.population);
    EXPECT_EQ(persisted.population->samples.size(),12u);EXPECT_EQ(persisted.population->currentUnit,"A");
    ASSERT_TRUE(persisted.input);EXPECT_EQ(persisted.input->measured.size(),41u);
    auto second=store->AttachProjectBundle(std::move(loaded->snapshot),root,true);docs->OnUpdate(0);
    ASSERT_TRUE(wait([&]{auto& restored=docs->Session(second);return restored.valid&&!restored.compiling;}));
    EXPECT_EQ(docs->Session(second).valid->model.revision,oldRevision);
    auto changed=store->GetSelectedCharacteristic();ASSERT_TRUE(changed);changed->data.voltage={8,9};changed->data.current={.1,.2};
    ASSERT_EQ(store->UpdateCharacteristicData(second,{*changed}),1u);docs->OnUpdate(0);
    docs->ViewRun(second,run);ASSERT_TRUE(wait([&]{return !docs->Session(second).compiling;}));
    EXPECT_EQ(docs->Session(second).preview->revision->model.revision,oldRevision);
    EXPECT_EQ(docs->Session(second).preview->voltage.size(),41u);EXPECT_DOUBLE_EQ(docs->Session(second).preview->voltage.front(),-.2);
}
TEST_F(DocumentFixture, CompileLatencyPerEditAndCancelLatency) {
    ASSERT_TRUE(docs->Edit({project,linearDraft()}));ASSERT_TRUE(ready());auto& s=docs->Session(project);
    for(int i=0;i<11;++i) {
        auto draft=*s.draft;draft.parameters[0].value=.001+(i+1)*1e-6;
        auto start=std::chrono::steady_clock::now();ASSERT_TRUE(docs->Edit({project,draft}));ASSERT_TRUE(ready());
        std::cout<<"MODELRT2 compile_sample="<<i<<" worker_ms="<<s.completion->compileMs<<" edit_to_preview_ms="
            <<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<'\n';
    }
    for(int i=0;i<9;++i) {
        auto draft=*s.draft;draft.samples=30000;ASSERT_TRUE(docs->Edit({project,draft}));docs->OnUpdate(0);
        ASSERT_TRUE(docs->Run(project,true));auto job=s.runJob;
        ASSERT_TRUE(wait([&]{return jobs->TryGetStatus(job)==JobStatus::Running;}));
        auto start=std::chrono::steady_clock::now();docs->Cancel(project);
        ASSERT_TRUE(wait([&]{return jobs->TryGetStatus(job)==JobStatus::Cancelled;}));
        std::cout<<"MODELRT2 cancel_sample="<<i<<" cancel_ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<'\n';
    }
}
