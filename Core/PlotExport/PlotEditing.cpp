#include "Core/dspch.hpp"
#include "Core/PlotExport/PlotEditing.hpp"
#include "Core/Logging/Logger.hpp"
#include "Core/ScientificRuntime/PlotExport/PlotExport.hpp"
#include <imgui.h>
#include "Core/App/Application.hpp"
#include "Core/Presentation/EditorLayer.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Core/Notifications/NotificationEvents.hpp"
#include "Core/EventSystem/BusEventSystem/EventBus.hpp"
#include "Core/App/Managers/ConfigManager.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <sst/ui/Plot/AxisJson.hpp>
#include <sst/plotlab/edges/PlotDefaultsJson.hpp>
#include <nlohmann/json.hpp>

namespace SST {
namespace { WeakRef<EventBus> plotEvents; }
void ConfigurePlotEditingNotifications(WeakRef<EventBus> events) {
    plotEvents = std::move(events);
    const auto path=ConfigManager::GetUserSettingsPath(Path{}).Native().parent_path()/"axis-defaults.json";
    if(std::filesystem::exists(path)) try {
        std::string text,error;if(!TextFileIO::Load(Path{path},text,error)) throw std::runtime_error(error);
        const auto defaults=nlohmann::json::parse(text);
        sst::ui::plot::SetDefaultAxisSpecs(sst::ui::plot::DecodeAxis(defaults.at("horizontal")),sst::ui::plot::DecodeAxis(defaults.at("vertical")));
    } catch(const std::exception& error) {DS_LOG_WARN("Cannot load axis defaults: {}",error.what());}
    const auto plotPath=path.parent_path()/"plot-defaults.json";
    if(std::filesystem::exists(plotPath)) try {
        std::string text,error;if(!TextFileIO::Load(Path{plotPath},text,error)) throw std::runtime_error(error);
        sst::ui::plot::SetDefaultPlotDefaults(sst::plotlab::edges::plotDefaults(nlohmann::json::parse(text)));
    } catch(const std::exception& error) {DS_LOG_WARN("Cannot load plot defaults: {}",error.what());}
}
Result<void> SavePlotAxisDefault(sst::ui::plot::AxisSide side,const sst::ui::plot::AxisSpec& axis) {
    namespace plot=sst::ui::plot;
    try {
        auto style=axis;
        style.label.clear();style.unit.clear();style.title.text.clear();style.scale=plot::AxisScale::Linear;
        style.range.reset();style.restoreRange.reset();style.position.reset();style.alignY.reset();style.offset=0;
        style.rescale=plot::RescaleMode::Normal;
        style.formula.clear();style.inverseFormula.clear();style.linked=false;style.referenceLines.clear();style.specialTicks.clear();style.breaks.clear();
        style.ticks.positions.clear();style.ticks.positionColumnId=0;style.labels.columnLabels.clear();style.labels.labelColumnId=0;
        if(style.ticks.mode==plot::TickMode::Positions || style.ticks.mode==plot::TickMode::Column) style.ticks.mode=plot::TickMode::Auto;
        if(style.labels.format==plot::LabelFormat::Column) style.labels.format=plot::LabelFormat::Automatic;
        auto x=plot::DefaultAxisSpec(true),y=plot::DefaultAxisSpec(false);
        (side==plot::AxisSide::Bottom || side==plot::AxisSide::Top?x:y)=std::move(style);
        const auto path=ConfigManager::GetUserSettingsPath(Path{}).Native().parent_path()/"axis-defaults.json";
        const nlohmann::json defaults={{"horizontal",plot::EncodeAxis(x)},{"vertical",plot::EncodeAxis(y)}};
        std::string error;if(!TextFileIO::Save(Path{path},defaults.dump(2),error)) throw std::runtime_error(error);
        plot::SetDefaultAxisSpecs(std::move(x),std::move(y));return {};
    } catch(const std::exception& error) {return StructuredError{ErrorCategory::IO,Severity::Error,"Cannot save axis defaults",error.what(),{},"PlotEditing","plot.defaults.save"};}
}
Result<void> SavePlotDetailsDefault(const sst::ui::plot::PlotEdit& edit) {
    namespace plot=sst::ui::plot;
    const auto before=plot::DefaultPlotDefaults();auto next=before;
    try {
        for(const auto& change:edit.details) std::visit([&](const auto& value) {
            using T=std::decay_t<decltype(value)>;
            if constexpr(std::is_same_v<T,plot::PageSpec>) next.page=value;
            else if constexpr(std::is_same_v<T,plot::LayerAppearance>) {next.background=value.background;next.legend=value.legend;next.equalAspect=value.equalAspect;next.frame=value.frame;}
            else next.style=value.style;
        },change.after);
        plot::SetDefaultPlotDefaults(next);plot::SetDefaultPlotDefaults(before);
        const auto path=ConfigManager::GetUserSettingsPath(Path{}).Native().parent_path()/"plot-defaults.json";
        std::string error;
        if(!TextFileIO::Save(Path{path},sst::plotlab::edges::plotDefaults(next).dump(2),error)) throw std::runtime_error(error);
        plot::SetDefaultPlotDefaults(std::move(next));return {};
    } catch(const std::exception& error) {return StructuredError{ErrorCategory::IO,Severity::Error,"Cannot save plot defaults",error.what(),{},"PlotEditing","plot.defaults.save"};}
}
void ConfigurePlotLayout(const sst::plotlab::Project& project,sst::plotlab::Id layer,sst::ui::plot::PlotEditorState& editor,bool externalFrame) {
    const auto graph=project.object(layer).parent;
    const auto* app=Application::TryGet();
    editor.workspaceLocked=app && Application::Get().GetEditorLayer().GetWindows()->IsLocked();
    editor.layoutLocked=editor.workspaceLocked || std::get<sst::plotlab::Graph>(project.object(graph).data).layoutLocked;
    editor.externalFrame=externalFrame;editor.layerId=layer;editor.layers.clear();
    const auto active=sst::plotlab::activeLayer(project,graph);
    for(auto id:project.children(graph))editor.layers.push_back({id,project.object(id).name,id==active});
}
ImFont* ResolvePlotPreviewFont(const std::string& family, const std::string& file) {
    static std::map<std::string,ImFont*> fonts;
    auto& font=fonts[family+"\n"+file];auto* atlas=ImGui::GetIO().Fonts;
    if(!font || !atlas->Fonts.contains(font)) {
        std::string path;
        if(file.empty()) {
            const std::pair<const char*,const char*> bundled[]={{"DejaVu Sans","DejaVuSans.ttf"},{"DejaVu Serif","DejaVuSerif.ttf"},{"DejaVu Sans Mono","DejaVuSansMono.ttf"}};
            for(const auto& [name,filename]:bundled) if(family==name) {
                if(atlas->Locked && !ImGui::GetIO().BackendRendererName) {
                    // shortcut: headless backends use the preloaded host font; preload the publication font before NewFrame for font-metric checks.
                    return ImGui::GetFont();
                }
                if(const auto executable=Platform::CurrentExecutablePath()) {
                    const auto local=executable->parent_path().Native()/"install/app/assets/fonts"/filename;
                    if(std::filesystem::is_regular_file(local)) path=local.string();
                }
                const auto source=std::filesystem::path(SST_PLOT_EXPORT_PYTHON_ROOT).parent_path().parent_path().parent_path()/"Prototypes/PlotLab/install/app/assets/fonts"/filename;
                if(path.empty() && std::filesystem::is_regular_file(source)) path=source.string();
            }
        }
        if(path.empty()) path=ResolvePlotFont(family,file).first;
        if(atlas->Locked) throw std::runtime_error("Preload the graph font before NewFrame on this backend");
        ImFontConfig config;config.Flags|=ImFontFlags_NoLoadError;
        font=atlas->AddFontFromFileTTF(path.c_str(),0,&config);
        if(!font) throw std::runtime_error("Cannot load graph font");
    }
    return font;
}
namespace {
class PlotEditCommand final : public ICommand {
public:
    PlotEditCommand(Ref<sst::plotlab::Project> p, sst::plotlab::Id layer,
                    const sst::ui::plot::PlotEdit& edit, std::function<void()> notify)
        : project(std::move(p)), layer(layer), gesture(edit.gesture), changed(std::move(notify)), undoable(edit.kind!=sst::ui::plot::PlotEditKind::SelectLayer) {
        operations.push_back(sst::plotlab::editPlot(*project, layer, edit, &status));
    }
    Result<void> Execute(CommandContext&) override { return Apply(false); }
    Result<void> Undo(CommandContext&) override { return Apply(true); }
    bool IsUndoable() const noexcept override { return undoable && !operations.front().empty(); }
    std::string Description() const override { return "Edit plot"; }
    std::size_t ByteSize() const noexcept override {
        std::size_t bytes = sizeof(*this);
        for (const auto& operation : operations) bytes += operation.storedBytes();
        return bytes;
    }
    bool CanMerge(const ICommand& other) const noexcept override {
        auto* next = dynamic_cast<const PlotEditCommand*>(&other);
        return gesture && next && project == next->project && layer == next->layer && gesture == next->gesture;
    }
    Result<void> Merge(std::unique_ptr<ICommand> other) override {
        auto& next = static_cast<PlotEditCommand&>(*other);
        for (auto& operation : next.operations) operations.push_back(std::move(operation));
        return {};
    }
private:
    Result<void> Apply(bool undo) {
        if (operations.front().empty()) {
            const StructuredError info{ErrorCategory::Validation, Severity::Info, "Plot unchanged", status,
                status, "PlotEditing", "plot.rescale.empty"};
            DS_LOG_INFO("{}: {}", info.code, info.technicalDetails);
            if (auto events = plotEvents.lock()) events->Queue(NotificationRequestedEvent{ToNotification(info)});
            return {};
        }
        try {
            if (undo) for (auto i = operations.rbegin(); i != operations.rend(); ++i) i->undo(*project);
            else for (auto& operation : operations) operation.apply(*project);
            if (changed) changed();
            return {};
        } catch (const std::exception& e) {
            return StructuredError{ErrorCategory::Validation, Severity::Error, "Plot edit failed", e.what(), {}, "PlotEditing", "plot.edit.invalid"};
        }
    }
    Ref<sst::plotlab::Project> project;
    sst::plotlab::Id layer;
    std::uint64_t gesture;
    std::vector<sst::plotlab::Operation> operations;
    std::string status;
    std::function<void()> changed;
    bool undoable;
};
}
Result<void> ExecutePlotEdit(CommandRegistry& commands, Ref<sst::plotlab::Project> project,
                             sst::plotlab::Id layer, const sst::ui::plot::PlotEdit& edit,
                             std::function<void()> changed) {
    if(edit.kind==sst::ui::plot::PlotEditKind::DetailsDefault) return SavePlotDetailsDefault(edit);
    if(edit.kind==sst::ui::plot::PlotEditKind::AxisDefault && edit.axis) return SavePlotAxisDefault(edit.side,*edit.axis);
    using K=sst::ui::plot::PlotEditKind;
    if(auto* app=Application::TryGet();app && app->GetEditorLayer().GetWindows()->IsLocked()) {
        const auto& legend=std::get<sst::plotlab::Layer>(project->object(layer).data).spec.legend;
        if(edit.kind==K::Frame || edit.kind==K::LayerFrame || edit.kind==K::ReorderLayer || edit.kind==K::LayoutLock ||
           (edit.kind==K::Legend && (edit.legend.relativePosition!=legend.relativePosition || edit.legend.position!=legend.position ||
            edit.legend.outside!=legend.outside || (edit.preserveFrame && edit.preserveFrame!=std::get<sst::plotlab::Layer>(project->object(layer).data).spec.manualFrame))))
            return StructuredError{ErrorCategory::Validation,Severity::Error,"Application layout locked",{},"Use Window > Lock layout to unlock.","PlotEditing","plot.layout.locked"};
    }
    const CommandID id{"plot.edit"};
    if (!commands.HasCommand(id)) {
        auto result = commands.Register({id, "Edit axes / legend / series", "Plot", "", {}, CommandFlags::Undoable},
            [](CommandContext& context) -> Unique<ICommand> {
                if (!context.TryGet<Ref<sst::plotlab::Project>>("plot.project") || !context.TryGet<sst::plotlab::Id>("plot.layer") || !context.TryGet<sst::ui::plot::PlotEdit>("plot.edit") || !context.TryGet<std::function<void()>>("plot.changed"))
                    throw std::invalid_argument("Missing typed plot edit context");
                return CreateUnique<PlotEditCommand>(*context.TryGet<Ref<sst::plotlab::Project>>("plot.project"),
                    *context.TryGet<sst::plotlab::Id>("plot.layer"), *context.TryGet<sst::ui::plot::PlotEdit>("plot.edit"),
                    *context.TryGet<std::function<void()>>("plot.changed"));
            });
        if (!result) return result.Error();
    }
    CommandContext context;
    context.Set("plot.project", std::move(project)); context.Set("plot.layer", layer);
    context.Set("plot.edit", edit); context.Set("plot.changed", std::move(changed));
    auto result = commands.Execute(id, std::move(context));
    if (!result) {
        DS_LOG_WARN("{}: {}", result.Error().code, result.Error().technicalDetails);
        if (auto events = plotEvents.lock()) events->Queue(NotificationRequestedEvent{ToNotification(result.Error())});
    }
    return result ? Result<void>{} : Result<void>{result.Error()};
}
}
