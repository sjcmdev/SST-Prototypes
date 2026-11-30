#include "Core/dspch.hpp"
#include "Core/Presentation/ProjectRecoveryLayer.hpp"
#include "IO/JFMProjectBundleSerializer.hpp"
#include "IO/JFMProjectJobs.hpp"

#include "App/Application.hpp"
#include "App/JFMCommands.hpp"
#include "IO/JFMPlotExport.hpp"
#include "IO/JFMFitJobs.hpp"
#include "App/JFMUserSettings.hpp"
#include "Core/EntryPoint.hpp"
#include "Core/Commands/CommandRegistry.hpp"
#include "Core/Utils/Assert.hpp"
#include "Core/Utils/Memory.hpp"
#include "Domain/JFMDomainLayer.hpp"
#include "IO/IOLayer.hpp"
#include "IO/JFMIORegistration.hpp"
#include "IO/JFMImportPaths.hpp"
#include "IO/JFMPythonBindings.hpp"
#include "Presentation/EditorLayer.hpp"
#include "Presentation/JFMMenu.hpp"
#include "Presentation/Panels/ArrheniusPlotPanel.hpp"
#include "Presentation/Panels/CharacteristicDetailsPanel.hpp"
#include "Presentation/Panels/ControlPanel.hpp"
#include "Presentation/Panels/ImportStatusPanel.hpp"
#include "Presentation/Panels/JFMImportDialogPanel.hpp"
#include "Presentation/Panels/JFMOverviewPanel.hpp"
#include "Presentation/Panels/JFMSettingsPanel.hpp"
#include "Presentation/JFMWorkspaces.hpp"
#include "Core/PlotExport/PlotTools.hpp"
#include "Core/Presentation/PlotTransferUi.hpp"
#include "Core/Presentation/EditablePlotWindow.hpp"
#include "Core/Presentation/PythonConsolePanel.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/Events/EditorUiEvents.hpp"
#include "Presentation/Panels/MonteCarloScatterPanel.hpp"
#include "Presentation/Panels/MonteCarloSettingsPanel.hpp"
#include "Presentation/Panels/ProjectTreePanel.hpp"
#include "Presentation/Panels/RawPlotPanel.hpp"
#include "Workspace/JFMWorkspaceStore.hpp"
#include "Presentation/Panels/WindowWorkspace.hpp"
#include <imgui_internal.h>

namespace SST
{	
	using namespace Prototypes::JFM;

	void RegisterJFMEditor(
		Application &application,
		Ref<JFMWorkspaceStore> workspace,
		Ref<JFMUserSettingsStore> settings,
		Ref<JFMImportDialogState> importDialog)
	{
		
		EditorLayer &editorLayer = application.GetEditorLayer();

		JFMPanelIds panelIds;
		panelIds.projectTree = editorLayer.RegisterPanel<ProjectTreePanel>(
			workspace,
			settings,
			importDialog,
			application.GetEventBusRef(),
			application.GetRuntimeServices().commandRegistry,
			application.GetRuntimeServices().contextManager);
		panelIds.overview = editorLayer.RegisterPanel<JFMOverviewPanel>(workspace);
		panelIds.importStatus = editorLayer.RegisterPanel<ImportStatusPanel>(workspace, "Import Status", true, application.GetEventBusRef());
		panelIds.rawPlot = editorLayer.RegisterPanel<RawPlotPanel>(
			workspace,
			settings,
			application.GetEventBusRef(),
			application.GetRuntimeServices().commandRegistry,
			application.GetRuntimeServices().undoStack);
		panelIds.details = editorLayer.RegisterPanel<CharacteristicDetailsPanel>(workspace);
		panelIds.control = editorLayer.RegisterPanel<ControlPanel>(
			workspace,
			settings,
			application.GetEventBusRef(),
			application.GetRuntimeServices().commandRegistry,
			application.GetRuntimeServices().undoStack);
		panelIds.monteCarloSettings = editorLayer.RegisterPanel<MonteCarloSettingsPanel>(
			workspace,
			settings,
			application.GetEventBusRef(),
			application.GetRuntimeServices().commandRegistry);
		panelIds.monteCarloScatter = editorLayer.RegisterPanel<MonteCarloScatterPanel>(
			workspace,
			settings,
			application.GetEventBusRef());
        panelIds.monteCarloCurves = panelIds.monteCarloScatter;
		panelIds.arrhenius = editorLayer.RegisterPanel<ArrheniusPlotPanel>(workspace, application.GetRuntimeServices().commandRegistry);
		// Keep analysis tools available from View without occupying the startup plot dock.
		for (auto id : {panelIds.details, panelIds.control, panelIds.monteCarloSettings, panelIds.arrhenius})
			if (auto panel = editorLayer.FindPanel(id).lock()) panel->SetVisible(false);
		editorLayer.RegisterPanel<JFMImportDialogPanel>(
			application.GetEventBusRef(),
			workspace,
			importDialog,
			settings,
			application.GetRuntimeServices().commandRegistry,
			application.GetRuntimeServices().undoStack);
		auto jfmSettingsPanel = CreateRef<JFMSettingsPanel>(settings);
		editorLayer.RegisterSettingsTab(SettingsTabExtension{
			"jfm",
			"JFM",
			[jfmSettingsPanel,workspace,commands=application.GetRuntimeServices().commandRegistry]() {
                const auto project=workspace->GetProjectSnapshot();
                const auto setting=project.metadata.find("auto_refresh");
                bool enabled=setting!=project.metadata.end() && setting->second=="true";
                ImGui::TextUnformatted("Project: auto-refresh source files"); ImGui::SameLine();
                if (ImGui::Checkbox("##jfm_auto_refresh",&enabled)) {
                    CommandContext context; context.Set("enabled",enabled);
                    if (auto registry=commands.lock()) (void)registry->Execute(CommandID{JFMAutoRefreshCommandId},std::move(context));
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Refresh after source files remain stable for one second; saved in this project.");
				jfmSettingsPanel->RenderContent();
			}});
        const auto windows = editorLayer.GetWindows();
        auto layoutSubscriptions=CreateRef<std::vector<SubscriptionHandle>>();
        const auto bus=application.GetEventBusRef();
        const auto saveLayout=[workspace,bus](const auto& event) {
            if (workspace->GetActiveProjectHandle()!=event.project) return;
            auto path=event.path.Native(); path += ".workspace.ini";
            bus->Queue(EditorUiEvents::LayoutSaveRequested{Path::FromResolved(path)});
        };
        layoutSubscriptions->push_back(bus->Subscribe<ProjectSaveCompleted>(saveLayout));
        layoutSubscriptions->push_back(bus->Subscribe<ProjectBundleSaveCompleted>(saveLayout));
        editorLayer.RegisterMenuRenderer("jfm.project-layout", [workspace,bus,layoutSubscriptions,previous=std::optional<Path>{}](EditorServices&) mutable {
            const auto path=workspace->GetProjectPath();
            if (path==previous) return;
            previous=path;
            if (!path) return;
            auto layout=path->Native(); layout += ".workspace.ini";
            std::error_code error;
            if (std::filesystem::is_regular_file(layout,error)) bus->Queue(EditorUiEvents::LayoutLoadRequested{Path::FromResolved(layout)});
        });
        windows->EnableDockZones();
        const auto services=editorLayer.GetServices();
        auto jobs=services.jobSystem.lock(); auto commands=services.commandRegistry.lock();
        RegisterPlotTransferJobs(*commands,*jobs);
        const auto consoleId=editorLayer.RegisterPanel<PythonConsolePanel>(jobs,commands);
        auto console=std::dynamic_pointer_cast<PythonConsolePanel>(editorLayer.FindPanel(consoleId).lock());
        class ShowConsole final:public ICommand {
            Ref<PythonConsolePanel> panel; Ref<WindowWorkspace> windows;
        public: ShowConsole(Ref<PythonConsolePanel> panel,Ref<WindowWorkspace> windows):panel(std::move(panel)),windows(std::move(windows)){}
            Result<void> Execute(CommandContext&) override{panel->FocusInput();return windows->Apply({WindowAction::Activate,panel->GetId()});}
            std::string Description() const override{return "Show Python Console";}
        };
        auto registered=commands->Register({CommandID{"python.console.show"},"Python Console","View"},[console,windows](CommandContext&){return CreateUnique<ShowConsole>(console,windows);});
        if(!registered)throw std::runtime_error(registered.Error().userMessage);
        auto keys=services.keymapResolver.lock();
        registered=keys->RegisterBinding({"python.console.show",*ParseKeyChord("Ctrl+`"),CommandID{"python.console.show"}});
        if(!registered)throw std::runtime_error(registered.Error().userMessage);
        auto transferConfig=CreateRef<PlotClipboard::Json>();
        const auto transferPath=application.GetRuntimeServices().configDirectory/"plot-transfers.json";
        std::string saved,loadError;
        if(TextFileIO::Load(transferPath,saved,loadError))try{*transferConfig=PlotClipboard::Json::parse(saved);}catch(const std::exception& e){DS_LOG_WARN("Plot transfer settings: {}",e.what());}
        auto ready=CreateRef<std::vector<NamedPlot>>();
        auto transfer=CreateRef<PlotTransferUi>(*jobs,*commands,*transferConfig,PlotTransferUi::Host{
            .active=[] {auto doc=PlotDocument::Active.lock();return doc?doc->transferName:std::string{};},
            .names=[](int scope) {std::vector<std::string> names;std::erase_if(PlotDocument::Open,[](const auto& item){return item.second.expired();});
                if(scope<2){if(auto doc=PlotDocument::Active.lock())names.push_back(doc->transferName);}
                else for(const auto& [name,doc]:PlotDocument::Open)names.push_back(name);return names;},
            .capture=[ready](const auto& names) {ready->clear();for(const auto& name:names){auto it=PlotDocument::Open.find(name);if(it==PlotDocument::Open.end())throw std::runtime_error("Activate a plot first");if(auto doc=it->second.lock())ready->push_back({name.substr(0,name.find("###")),doc->TransferSnapshot()});}},
            .take=[ready] {return std::exchange(*ready,{});},
            .open=[&editorLayer](auto snapshot) {editorLayer.RegisterPanel<EditablePlotWindow>(std::move(snapshot));},
            .persist=[transferConfig,transferPath] {std::string error;if(!TextFileIO::Save(transferPath,transferConfig->dump(2),error))throw std::runtime_error(error);},.cancel=[ready] {ready->clear();}});
        transfer->Register(*keys);
        editorLayer.RegisterMenuRenderer("jfm.transfers",[transfer,transferConfig,ready](EditorServices&) {transfer->Draw(false);});
        editorLayer.RegisterPanel<PlotTools>(false);
        editorLayer.RegisterPanel<PlotTools>(true);
        editorLayer.RegisterMenuRenderer("jfm.layout", [windows, panelIds, initialized = false](EditorServices&) mutable {
            if (initialized) return;
            initialized = true;
            const auto* vp = ImGui::GetMainViewport();
            const auto& monitors = ImGui::GetPlatformIO().Monitors;
            const ImVec2 work = monitors.empty() ? vp->WorkSize : monitors[0].WorkSize;
            const float dpi = monitors.empty() ? vp->DpiScale : monitors[0].DpiScale;
            const bool laptop = UseLaptopWorkspace(work.x / dpi, work.y / dpi);
            auto addLaptop = [&] { windows->RegisterBuiltinWorkspace("Laptop", {}, panelIds.rawPlot, WindowAction::Tabbed, {false,false,false}); };
            auto addWide = [&] { windows->RegisterBuiltinWorkspace("Wide", {}, panelIds.rawPlot); };
            if (laptop) { addLaptop(); addWide(); } else { addWide(); addLaptop(); }
            windows->RegisterBuiltinWorkspace("Fitting", {panelIds.rawPlot,panelIds.details,panelIds.arrhenius}, panelIds.control);
            if (windows->ActiveWorkspace().empty()) windows->BuildDefaultDockZones();
        });
		editorLayer.RegisterMenuRenderer(
			"jfm.menu",
			std::bind(&RenderJFMMenu, std::ref(editorLayer), panelIds, workspace, settings, std::placeholders::_1));
	}
	

	void SetupApplication(Application &application)
	{
		const ApplicationRuntimeServices &runtime = application.GetRuntimeServices();
		DS_ASSERT(runtime.config != nullptr, "JFM setup requires application config");
		Ref<EventBus> eventBus = runtime.eventBus.lock();
		Ref<Notifier> notifier = runtime.notifier.lock();
		DS_ASSERT(eventBus != nullptr, "JFM setup requires EventBus");

		RegisterJFMPythonBindings();

		auto workspace = CreateRef<JFMWorkspaceStore>();
        application.InsertLayerBefore(LayerId::ImGui, CreateUnique<ProjectRecoveryLayer>(runtime.configDirectory/"recovery",runtime.jobSystem.lock(),
            [workspace](ProjectRecoveryPlan& recovery) {
                PrepareJFMRecovery(workspace,recovery);
            },
            [workspace](const RecoveryCandidate& candidate) {
                auto restored=JFMProjectBundleSerializer::Load(candidate.snapshot);
                if (!restored) throw std::runtime_error(restored.Error().userMessage+" "+restored.Error().technicalDetails);
                (void)workspace->AttachProjectBundle(std::move(restored.Value().snapshot),{},true,true);
            }));
		auto settings = CreateRef<JFMUserSettingsStore>(runtime.configDirectory);
		settings->Load();
		workspace->EnsureDefaultScripts(settings->GetDefaultScriptsDirectory());
		auto importDialog = CreateRef<JFMImportDialogState>();
		RegisterJFMIOHandlers(
			application.GetIOLayer(),
			JFMIORegistrationContext{
				eventBus,
				workspace,
				notifier,
				settings,
				runtime.commandRegistry,
				ResolveJFMPythonRoot(*runtime.config)});
		application.InsertLayerBefore(LayerId::ImGui, CreateUnique<JFMDomainLayer>(workspace,application.GetEventBusRef()));
		RegisterJFMEditor(application, workspace, settings, importDialog);
		ConfigureJFMPlotServices(runtime.commandRegistry, application.GetJobSystemHandle());
        ConfigureJFMFitServices(runtime.commandRegistry, application.GetJobSystemHandle());
		RegisterJFMCommands(JFMCommandRegistrationContext{
			eventBus,
			runtime.commandRegistry,
			runtime.keymapResolver,
			workspace,
			settings,
			importDialog});
	}
} // namespace SST
