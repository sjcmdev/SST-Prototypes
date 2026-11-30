#include "Core/dspch.hpp"
#include "GraphExportUi.hpp"
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/App/Managers/ConfigManager.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/Notifications/Notifier.hpp"
#include <sst/ui/Plot/ExportOptionsJson.hpp>
#include <sst/plotlab/PlotEditing.hpp>
#include <sst/ui/Widgets/LabelledControls.hpp>
#include <imgui_internal.h>
#include <cctype>
#ifdef _WIN32
#include <Windows.h>
#endif

namespace SST {
namespace {
namespace plot=sst::ui::plot;
namespace pl=sst::plotlab;
GraphExportSource active,dialogSource;
ImGuiID activeWindow=0;
plot::ExportOptions options,storedOptions;
bool requested=false,copyRequested=false,exportAll=false;
std::string status;
JobId lastJob=0;
std::filesystem::path DefaultsPath() {
    const auto config=Application::Get().GetConfigManager().lock();
    if(!config)throw std::runtime_error("Application settings are unavailable");
    return config->GetConfigDirectory().Native()/"graph-export.json";
}
plot::ExportOptions Defaults() {
    std::string text,error;const auto path=DefaultsPath();
    if(!std::filesystem::exists(path))return {};
    if(!TextFileIO::Load(Path(path),text,error))throw std::runtime_error(error);
    return plot::DecodeExportOptions(nlohmann::json::parse(text));
}
void SaveDefaults(const plot::ExportOptions& value) {
    std::string error;
    if(!TextFileIO::Save(Path(DefaultsPath()),plot::EncodeExportOptions(value).dump(2),error))throw std::runtime_error(error);
}
void Open(GraphExportSource source,bool copy=false,bool all=false) {
    dialogSource=std::move(source);options={};requested=true;copyRequested=copy;exportAll=all;status.clear();
    try {
        options=dialogSource.settings();plot::ValidateExportOptions(options);storedOptions=options;
    }catch(const std::exception& e){storedOptions=options;status=e.what();}
}
class GraphExportJob final:public IJob {
public:
    std::vector<PlotExportRequest> requests;
    bool clipboard=false;
    std::string GetName() const override {return clipboard?"Copy graph to clipboard":"Export graphs";}
    std::string GetType() const override {return "plot.export";}
    bool UsesPythonRuntime() const override {return true;}
    void Execute(JobContext& context) override {
        if(!clipboard){ExportPlotsJson(context,requests);return;}
        context.ThrowIfCancellationRequested();
#ifdef _WIN32
        const auto& request=requests.at(0);
        const auto pixels=RenderPlotClipboardDib(*request.snapshot,request.dpi,request.options.background);
        const auto size=pixels.size();HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE,size);
        if(!data)throw std::runtime_error("Cannot allocate clipboard image");
        auto* memory=GlobalLock(data);
        if(!memory){GlobalFree(data);throw std::runtime_error("Cannot lock clipboard image");}
        std::memcpy(memory,pixels.data(),size);GlobalUnlock(data);
        // A non-null owner is required after EmptyClipboard; a message window needs no visible UI.
        const auto owner=CreateWindowExW(0,L"STATIC",L"SST graph clipboard",0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!owner){GlobalFree(data);throw std::runtime_error("Cannot create clipboard owner");}
        if(!OpenClipboard(owner)){DestroyWindow(owner);GlobalFree(data);throw std::runtime_error("Clipboard is busy; try again");}
        const bool ok=EmptyClipboard() && SetClipboardData(CF_DIB,data)!=nullptr;CloseClipboard();DestroyWindow(owner);
        if(!ok){GlobalFree(data);throw std::runtime_error("Cannot copy graph image to clipboard");}
        context.SetProgress(1,1);
#else
        throw std::runtime_error("Image clipboard requires Windows and embedded Python");
#endif
    }
};
struct Submission {Ref<JobSystem> jobs;Ref<GraphExportJob> work;JobId id=0;};
class GraphExportCommand final:public ICommand {
    Ref<Submission> submission;
public:
    explicit GraphExportCommand(Ref<Submission> value):submission(std::move(value)){}
    Result<void> Execute(CommandContext&) override {submission->id=submission->jobs->Submit(submission->work);return {};}
    std::string Description() const override {return "Export graph image";}
};
PlotExportRequest Request(const GraphExportSource& source,const std::filesystem::path& path) {
    plot::ValidateExportOptions(options);
    if(!path.empty() && source.validateDestination)source.validateDestination(path);
    PlotExportRequest request;request.snapshot=source.snapshot({options.widthMm,options.heightMm});
    if(!request.snapshot)throw std::invalid_argument("Graph is no longer available");
    request.destination=path;request.format=options.format;request.dpi=options.dpi;request.options=options;return request;
}
}
plot::ExportOptions GraphExportSettings(const pl::Project& project) {
    const auto& stored=std::get<pl::Folder>(project.object(project.root()).data).exportOptions;
    return stored?*stored:Defaults();
}
plot::ExportOptions DefaultGraphExportSettings(){return Defaults();}
void StoreGraphExportSettings(pl::Project& project,const plot::ExportOptions& options) {
    plot::ValidateExportOptions(options);
    auto root=project.object(project.root());auto& stored=std::get<pl::Folder>(root.data).exportOptions;
    if(stored && *stored==options)return;
    stored=options;project.change("Graph export settings",{std::move(root)}).apply(project);
}
void ClearGraphExportSettings(pl::Project& project) {
    auto root=project.object(project.root());std::get<pl::Folder>(root.data).exportOptions.reset();
    project.change("Clear graph export settings",{std::move(root)}).apply(project);
}
void ClearPlotViewSettings(pl::Project& project) {
    std::vector<pl::Object> changes;
    for(const auto& [id,stored]:project.objects()) {
        auto object=*stored;
        if(auto* layer=std::get_if<pl::Layer>(&object.data)) {
            const auto x=layer->spec.x, y=layer->spec.y;
            layer->spec={};layer->spec.x.label=x.label;layer->spec.y.label=y.label;
            layer->spec.x.scale=x.scale;layer->spec.y.scale=y.scale;layer->spec.autoFit=plot::AutoFit::Once;layer->view={};
        } else if(auto* series=std::get_if<pl::Plot>(&object.data)) {
            series->style={};series->visible=true;
        } else if(auto* graph=std::get_if<pl::Graph>(&object.data)) {
            *graph={};
        } else if(auto* folder=std::get_if<pl::Folder>(&object.data);folder && id==project.root()) folder->exportOptions.reset();
        else continue;
        changes.push_back(std::move(object));
    }
    project.change("Clear plot/view settings",std::move(changes)).apply(project);
}
void ClearPlotViewSettings(GraphExportSource source,bool global) {
    if(global) {
        std::error_code error;std::filesystem::remove(DefaultsPath(),error);
        if(error)throw std::runtime_error(error.message());
        const auto commands=Application::Get().GetRuntimeServices().commandRegistry.lock();
        if(commands) {const auto result=commands->Execute(CommandID{"app.layout.reset"});if(!result)throw std::runtime_error(result.Error().technicalDetails);}
    } else {
        if(source.settingsScope=="project" && Application::Get().GetEditorLayer().GetWindows()->ClearProjectViewSettings())return;
        if(!source.clearView)throw std::invalid_argument("This graph has no plot/view settings adapter");
        source.clearView();
    }
}
GraphExportSource EngineGraphExportSource(WeakRef<pl::Project> owner,pl::Id graph,GraphSnapshotSource current,std::function<void()> changed,bool allGraphs) {
    const auto project=owner.lock();if(!project || !project->objects().contains(graph))throw std::invalid_argument("Graph is no longer available");
    GraphExportSource source;source.name=project->object(graph).name;
    for(auto& c:source.name)if(static_cast<unsigned char>(c)<' ' || std::string_view("<>:\"/\\|?*").find(c)!=std::string_view::npos)c='_';
    source.name+="-"+std::to_string(graph);
    const auto require=[owner]{auto p=owner.lock();if(!p)throw std::invalid_argument("Project is closed");return p;};
    source.settings=[require,graph]{
        auto p=require();auto value=GraphExportSettings(*p);
        if(!std::get<pl::Folder>(p->object(p->root()).data).exportOptions && !std::filesystem::exists(DefaultsPath())) {
            const auto& g=std::get<pl::Graph>(p->object(graph).data);value.widthMm=g.widthMm;value.heightMm=g.heightMm;
        }
        return value;
    };
    source.store=[require,changed](const plot::ExportOptions& value){StoreGraphExportSettings(*require(),value);if(changed)changed();};
    source.clear=[require,changed]{ClearGraphExportSettings(*require());if(changed)changed();};
    source.clearView=[require,changed]{ClearPlotViewSettings(*require());if(changed)changed();};
    source.validateDestination=[require](const std::filesystem::path& destination){
        if(!std::filesystem::exists(destination))return;
        const auto project=require();
        for(const auto& [id,o]:project->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&o->data)) {
            for(const auto& [key,text]:sheet->source)if(key=="path" || key=="file" || key=="filename") {
                const auto source=std::filesystem::path(std::u8string(text.begin(),text.end()));std::error_code error;
                if(std::filesystem::equivalent(source,destination,error) && !error)throw std::invalid_argument("Choose a destination other than the graph's source data");
            }
        }
    };
    source.snapshot=current?std::move(current):GraphSnapshotSource{[require,graph](std::array<double,2> size){
        auto p=require();const auto layers=p->children(graph);if(layers.empty())throw std::invalid_argument("Graph has no layers");
        auto view=pl::resolveLayerView(*p,layers.front());
        return pl::snapshotGraph(*p,graph,view,size);
    }};
    if(allGraphs)source.all=[require,changed]{
        auto p=require();std::vector<GraphExportSource> graphs;
        for(const auto& [id,o]:p->objects())if(std::holds_alternative<pl::Graph>(o->data))graphs.push_back(EngineGraphExportSource(p,id,{},changed));
        return graphs;
    };
    return source;
}
void BindGraphExport(plot::PlotEditorState& editor,GraphExportSource source) {
    const auto window=GImGui && GImGui->CurrentWindow?GImGui->CurrentWindow->RootWindow->ID:0;
    if(!active.snapshot || (window!=activeWindow && GImGui && GImGui->CurrentWindow && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) {
        active=source;activeWindow=window;
    }
    editor.activateGraph=[source,window]{active=source;activeWindow=window;};
    editor.exportGraph=[source,window]{active=source;activeWindow=window;Open(source);};
    editor.copyGraph=[source,window]{active=source;activeWindow=window;Open(source,true);};
}
void ResetGraphExportUi(){active={};dialogSource={};activeWindow=0;requested=false;lastJob=0;status.clear();}
void OpenGraphExport(GraphExportSource source,bool clipboard,bool allGraphs){Open(std::move(source),clipboard,allGraphs);}
JobId SubmitGraphExports(CommandRegistry& commands,Ref<JobSystem> jobs,std::vector<PlotExportRequest> requests,bool clipboard) {
    if(!jobs || requests.empty() || (clipboard && requests.size()!=1))throw std::invalid_argument("Select graph exports");
    for(const auto& request:requests) {
        plot::ValidateExportOptions(request.options);
        if(!request.snapshot)throw std::invalid_argument("Export requires a typed graph snapshot");
        if(!clipboard) {
            auto suffix=request.destination.extension().string();std::transform(suffix.begin(),suffix.end(),suffix.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
            if(suffix==".jpg")suffix=".jpeg";if(suffix==".tif")suffix=".tiff";
            auto format=request.format;if(format=="jpg")format="jpeg";if(format=="tif")format="tiff";
            if(suffix!="."+format)throw std::invalid_argument("Destination extension must match the graph image format");
        }
    }
    const CommandID id{"plot.export"};
    if(!commands.HasCommand(id)) {
        auto result=commands.Register({id,"Export Graph","File","",{},CommandFlags::AsyncCapable},[](CommandContext& context)->Unique<ICommand>{
            const auto submission=context.TryGet<Ref<Submission>>("plot.export");
            if(!submission)throw std::invalid_argument("Missing graph export submission");
            return CreateUnique<GraphExportCommand>(*submission);
        });
        if(!result)throw std::runtime_error(result.Error().technicalDetails);
    }
    auto submission=CreateRef<Submission>();submission->jobs=std::move(jobs);submission->work=CreateRef<GraphExportJob>();
    submission->work->requests=std::move(requests);submission->work->clipboard=clipboard;
    CommandContext context;context.Set("plot.export",submission);const auto result=commands.Execute(id,std::move(context));
    if(!result)throw std::runtime_error(result.Error().technicalDetails);return submission->id;
}
void RenderGraphExportMenu(Ref<CommandRegistry>,Ref<JobSystem>) {
    if(ImGui::BeginMenu("File")) {
        const bool available=bool(active.snapshot);
        if(ImGui::MenuItem("Export Graph...",nullptr,false,available))Open(active);
        if(available && ImGui::IsItemHovered())ImGui::SetTooltip("Active graph: %s",active.name.c_str());
        if(!available && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("Open and focus a graph first.");
        if(ImGui::MenuItem("Copy graph to clipboard",nullptr,false,available))Open(active,true);
        if(active.all && ImGui::MenuItem("Export all graphs in project..."))Open(active,false,true);
        if(ImGui::BeginMenu("Clear plot/view settings")) {
            if(ImGui::MenuItem(("This "+active.settingsScope).c_str(),nullptr,false,bool(active.clearView))) {
                try {ClearPlotViewSettings(active,false);}catch(const std::exception& e){status=e.what();if(auto notifier=Application::Get().GetRuntimeServices().notifier.lock())notifier->Error("Cannot clear plot/view settings",status);}
            }
            if(ImGui::MenuItem("Global defaults and window layout")) {
                try {ClearPlotViewSettings(active,true);}catch(const std::exception& e){status=e.what();if(auto notifier=Application::Get().GetRuntimeServices().notifier.lock())notifier->Error("Cannot clear global plot/view defaults",status);}
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
}
void RenderGraphExportDialog(Ref<CommandRegistry> commands,Ref<JobSystem> jobs) {
    if(requested){ImGui::OpenPopup("Export Graph");requested=false;}
    ImGui::SetNextWindowSize({34*ImGui::GetFontSize(),0},ImGuiCond_Appearing);
    if(!ImGui::BeginPopupModal("Export Graph",nullptr,ImGuiWindowFlags_AlwaysAutoResize))return;
    namespace w=sst::ui::widgets;
    ImGui::TextUnformatted(exportAll?"All project graphs":dialogSource.name.c_str());
    if(!copyRequested && w::BeginCombo("Format",options.format.c_str())) {
        for(auto format:plot::exportFormats)if(ImGui::Selectable(format,options.format==format))options.format=format;
        w::EndCombo();
    }
    w::Checkbox("Size in pixels",&options.pixels);
    double width=options.pixels?std::floor(options.widthMm*options.dpi/25.4+.5):options.widthMm;
    double height=options.pixels?std::floor(options.heightMm*options.dpi/25.4+.5):options.heightMm;
    if(w::Double(options.pixels?"Width (px)":"Width (mm)",&width,1))options.widthMm=options.pixels?width*25.4/options.dpi:width;
    if(w::Double(options.pixels?"Height (px)":"Height (mm)",&height,1))options.heightMm=options.pixels?height*25.4/options.dpi:height;
    if(w::Double("Resolution (dpi)",&options.dpi,1,"%.6g") && options.pixels && options.dpi>0) {
        options.widthMm=width*25.4/options.dpi;options.heightMm=height*25.4/options.dpi;
    }
    if(!copyRequested && (options.format=="jpeg" || options.format=="jpg" || options.format=="webp"))w::SliderInt("Quality (%)",&options.quality,1,100,"%d%%",0,"Image encoder quality. Ctrl+click to type an exact percentage.");
    const bool alpha=!copyRequested && (options.format=="png" || options.format=="tiff" || options.format=="tif");
    ImGui::BeginDisabled(!alpha);w::Checkbox("Transparent background",&options.transparent);ImGui::EndDisabled();
    if(!alpha && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip(copyRequested?"Clipboard images use the chosen opaque background.":"Transparency is available for PNG and TIFF.");
    if(w::BeginLabelledRow("Background")){ImGui::ColorEdit3("##background",options.background.data(),ImGuiColorEditFlags_NoInputs);w::EndLabelledRow();}
    ImGui::Text("%g x %g mm | %.0f x %.0f px",options.widthMm,options.heightMm,std::floor(options.widthMm*options.dpi/25.4+.5),std::floor(options.heightMm*options.dpi/25.4+.5));
    const auto attempt=[](auto action){try{action();}catch(const std::exception& e){status=e.what();}};
    if(ImGui::Button(("Remember for "+dialogSource.settingsScope).c_str()))attempt([]{dialogSource.store(options);status="Export settings updated";});
    ImGui::SameLine();if(ImGui::Button("Use as global default"))attempt([]{SaveDefaults(options);status="Global export default saved";});
    if(ImGui::Button(("Clear "+dialogSource.settingsScope+" settings").c_str()))attempt([]{options=Defaults();if(dialogSource.clear)dialogSource.clear();else dialogSource.store(options);storedOptions=options;status="Export settings reset to global default";});
    ImGui::SameLine();if(ImGui::Button("Clear global default"))attempt([]{SaveDefaults({});status="Global export default reset";});
    const bool busy=lastJob && jobs && jobs->GetJob(lastJob) && (jobs->GetJob(lastJob)->status==JobStatus::Queued || jobs->GetJob(lastJob)->status==JobStatus::Running);
    ImGui::BeginDisabled(busy);
    if(ImGui::Button(copyRequested?"Copy image":"Export"))attempt([&]{
        plot::ValidateExportOptions(options);std::vector<PlotExportRequest> requests;
        if(exportAll) {
            const auto directories=PickFoldersDialog(false);if(directories.empty())return;
            for(const auto& source:dialogSource.all()) {
                const auto name=source.name+"."+options.format;
                requests.push_back(Request(source,directories.front().Native()/std::filesystem::path(std::u8string(name.begin(),name.end()))));
            }
        }else if(copyRequested) requests.push_back(Request(dialogSource,{}));
        else {
            const auto destination=SaveFileDialog({"Graph image",options.format.c_str()},("figure."+options.format).c_str());
            if(!destination)return;requests.push_back(Request(dialogSource,destination->Native()));
        }
        dialogSource.store(options);lastJob=SubmitGraphExports(*commands,jobs,std::move(requests),copyRequested);status="Export queued";
    });
    ImGui::EndDisabled();ImGui::SameLine();
    if(ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape))ImGui::CloseCurrentPopup();
    if(lastJob && jobs)if(const auto job=jobs->GetJob(lastJob)) {
        if(job->status==JobStatus::Completed)status=copyRequested?"Graph image copied":"Graph export completed";
        if(job->status==JobStatus::Failed || job->status==JobStatus::Cancelled)status=job->errorMessage;
    }
    if(!ImGui::IsAnyItemActive() && !(storedOptions==options))attempt([]{plot::ValidateExportOptions(options);dialogSource.store(options);storedOptions=options;});
    ImGui::TextWrapped("%s",status.c_str());ImGui::EndPopup();
}
}
