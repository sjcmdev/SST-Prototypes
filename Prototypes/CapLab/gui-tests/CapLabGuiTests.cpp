#include "Core/Testing/GuiTestHarness.hpp"
#include "Core/Testing/GuiTestFileDialogs.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Presentation/CapLabPrototypePanel.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <imgui_internal.h>
#include <imgui_te_context.h>
#include <imgui_capture_tool.h>
#include <thread>
namespace SST { void SetupApplication(Application&); }
using namespace SST;
using namespace SST::Prototypes::CapLab;
namespace {
void Wait(ImGuiTestContext* ctx,const std::function<bool()>& done) {
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while(!ctx->IsError() && !done() && std::chrono::steady_clock::now()<end){ctx->Yield();std::this_thread::sleep_for(std::chrono::milliseconds(2));}
    IM_CHECK(done());
}
void Capture(ImGuiTestContext* ctx,const char* name) {
    ctx->Yield(3);ctx->CaptureReset();ImFormatString(ctx->CaptureArgs->InOutputFile,IM_ARRAYSIZE(ctx->CaptureArgs->InOutputFile),"%s.png",name);IM_CHECK(ctx->CaptureScreenshot());
}
void Register(ImGuiTestEngine* engine,Application& app) {
    auto& io=ImGuiTestEngine_GetIO(engine);io.ConfigWatchdogKillTest=120;io.ConfigWatchdogKillApp=300;
    Ref<CapLabPrototypePanel> panel;
    for(auto& entry:app.GetEditorLayer().PanelsForTesting())if(auto p=std::dynamic_pointer_cast<CapLabPrototypePanel>(entry.panel);p && p->GetTitle()=="Import")panel=p;
    if(!panel)throw std::runtime_error("Normal setup has no CapLab import panel");
    auto* state=panel->WorkflowForTesting();
    auto add=[&](const char* name,ImFuncPtr(ImGuiTestTestFunc) body){auto* test=IM_REGISTER_TEST(engine,"CapLab",name);test->TestFunc=[panel,state,body](ImGuiTestContext* ctx){
        auto layout=panel->GetState();layout.visible=true;layout.dockId=0;layout.x=12;layout.y=32;layout.width=1320;layout.height=710;panel->ApplyState(layout);
        state->ClearPreview();state->importOptions=Json::object();state->measurementProfile={};ctx->Yield(8);ctx->SetRef(panel->ImGuiName().c_str());body(ctx);
    };};
    add("IMP-30",[state](ImGuiTestContext* ctx){
        const Path source{std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/cf_100K_7.dat"};
        GuiTests::SetFileDialogAnswers({source});ctx->ItemClick("**/Read import preview...");Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;
        IM_CHECK(state->preview->fullyValidated);
        const auto& measurement=state->preview->bundle?state->preview->samples.front().measurements.front():state->preview->measurement;
        IM_CHECK_EQ(measurement.columns.size(),3u);IM_CHECK_EQ(measurement.columns[0]->size(),40u);IM_CHECK_EQ(measurement.columns[0]->front(),100.);
        Capture(ctx,"IMP-30-preview");
        ctx->ItemClick("**/Confirm import");ctx->Yield(5);IM_CHECK_EQ(state->Document().project.sweeps.size()+state->Document().project.measurements.size(),1u);
        IM_CHECK(state->undo->Undo().HasValue());IM_CHECK(state->Document().project.sweeps.empty() && state->Document().project.measurements.empty());IM_CHECK(state->undo->Redo().HasValue());
        Capture(ctx,"IMP-30-accepted");
    });
    add("IMP-31",[state](ImGuiTestContext* ctx){
        const Path source{std::filesystem::current_path()/"bounded.dat"};std::string text,error;
        for(int i=1;i<=30000;++i)text+=std::to_string(i)+" 1e-9 1e6\n";text+="broken tail\n";
        IM_CHECK(TextFileIO::Save(source,text,error));state->Start(Operation::Preview,source);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;IM_CHECK(!state->preview->fullyValidated);
        IM_CHECK_LT(state->preview->measurement.columns[0]->size(),30000u);Capture(ctx,"IMP-31-sample");
        ctx->ItemClick("**/Validate All");Wait(ctx,[&]{return state->activeJob==0;});IM_CHECK(!state->preview.has_value());
        IM_CHECK(state->sourcePreviews.front().error.has_value());Capture(ctx,"IMP-31-invalid-tail");
    });
    add("IMP-32",[state](ImGuiTestContext* ctx){
        const Path source{std::filesystem::current_path()/"refresh.dat"};std::string error;
        IM_CHECK(TextFileIO::Save(source,"# T=300 K\n100 1e-9 1e6\n1000 2e-9 1e6\n",error));
        GuiTests::SetFileDialogAnswers({source});ctx->ItemClick("**/Read import preview...");Wait(ctx,[&]{return state->activeJob==0;});
        ctx->ItemClick("**/Confirm import");ctx->Yield(4);
        IM_CHECK(!state->Document().project.measurements.empty());if(ctx->IsError())return;
        const auto id=state->Document().project.measurements.back().at("id").get<pl::Id>();state->sourceMeasurement=id;
        IM_CHECK(TextFileIO::Save(source,"# T=300 K\n100 3e-9 1e6\n1000 2e-9 1e6\n",error));
        state->Start(Operation::Reimport);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->sourceDraft.has_value());IM_CHECK_EQ(state->sourceDiff.changes.changedCells,1u);
        ctx->ItemClick("**/Accept source diff (Undo)");ctx->Yield(4);IM_CHECK(!state->sourceDraft.has_value());
        const auto revision=state->Document().revision;state->sourceMeasurement=id;state->Start(Operation::Reimport);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->sourceDiff.changes.unchanged);Capture(ctx,"IMP-32-no-op");
        ctx->ItemClick("**/Accept source diff (Undo)");ctx->Yield(3);IM_CHECK_EQ(state->Document().revision,revision);
    });
    add("IMP-33",[state](ImGuiTestContext* ctx){
        const auto root=std::filesystem::current_path()/"manifest-guard";std::filesystem::create_directories(root/"data");std::string error;
        for(const auto* name:{"first.dat","last.dat"})IM_CHECK(TextFileIO::Save(Path{root/"data"/name},"100 1e-9 1e6\n",error));
        const Path manifest{root/"manifest.json"};IM_CHECK(TextFileIO::Save(manifest,R"({"textdata":{"samples":[{"name":"Guard","as_data_dir":"data"}]}})",error));
        state->importOptions={{"profile","propho_json"}};state->validateImport=true;state->Start(Operation::Preview,manifest);Wait(ctx,[&]{return state->activeJob==0;});
        IM_CHECK(state->preview.has_value());if(!state->preview)return;
        IM_CHECK_EQ(state->preview->constituentFiles.size(),2u);
        const auto revision=state->Document().revision;
        IM_CHECK(TextFileIO::Save(Path{root/"data/last.dat"},"100 4e-9 1e6\n",error));
        IM_CHECK(!state->commands->Execute(CommandID{"caplab.import"}).HasValue());IM_CHECK_EQ(state->Document().revision,revision);
        Capture(ctx,"IMP-33-stale-bundle-rejected");
    });
}
}
int main(int argc,char** argv){return GuiTests::Run(argc,argv,SetupApplication,Register);}
