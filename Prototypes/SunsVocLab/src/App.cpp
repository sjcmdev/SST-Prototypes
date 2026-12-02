#include "App/Application.hpp"
#include "Core/Commands/SystemCommandEvents.hpp"
#include "Core/IO/IOLayer.hpp"
#include "Core/Input/KeymapResolver.hpp"
#include "Core/Platform/NativeFileDialog.hpp"
#include "Core/dspch.hpp"
#include "IO/PrototypePythonBindings.hpp"
#include "Presentation/EditorLayer.hpp"
#include "Presentation/SunsVocPanel.hpp"
#include <imgui_internal.h>

namespace SST {
	using namespace Prototypes::SunsVocLab;
	static Path startupPath;
	class FileCommand final : public ICommand {
		Workflow *state;
		std::string action;

	public:
		FileCommand(Workflow *s, std::string a) : state(s), action(std::move(a)) {}
		SST::Result<void> Execute(CommandContext &) override
		{
			try {
				if (action == "analyze") {
					state->Dispatch({Operation::Analyze});
					return {};
				}
				if (action == "import") {
					auto files = OpenFilesDialog({"Sinton / text", "*"});
					if (!files.empty())
						state->Dispatch({Operation::Preview, std::move(files)});
				} else if (action == "folder") {
					auto dirs = PickFoldersDialog(true);
					if (!dirs.empty())
						state->Dispatch({Operation::Preview, std::move(dirs)});
				} else {
					Path path = state->path;
					if (action == "open") {
						auto p = OpenFileDialog({"SunsVocLab project", "svoc"});
						if (!p)
							return {};
						path = *p;
					} else if (path.Empty() || action == "save_as") {
						auto p = SaveFileDialog({"SunsVocLab project", "svoc"}, "project.svoc");
						if (!p)
							return {};
						path = *p;
					}
					state->Dispatch({action == "open" ? Operation::Open : Operation::Save, {path}});
				}
			} catch (const std::exception &e) {
				state->status = e.what();
			}
			return {};
		}
		std::string Description() const override
		{
			return "SunsVocLab file action";
		}
	};
	void SetupApplication(Application &application)
	{
		RegisterPrototypePythonModule();
		auto &services = application.GetRuntimeServices();
		auto workflow = CreateUnique<Workflow>(services.jobSystem.lock(), services.commandRegistry.lock(),
		                                       services.undoStack.lock());
		auto *state = workflow.get();
		state->RegisterCommands();
		auto registry = services.commandRegistry.lock();
		for (auto name : {"open", "save_as", "import", "folder", "analyze"}) {
			std::string action = name;
			auto ok = registry->Register(
			    {CommandID{"sunsvoc." + action}, action, "SunsVocLab"},
			    [state, action](CommandContext &) { return CreateUnique<FileCommand>(state, action); });
			if (!ok)
				throw std::runtime_error("Cannot register file command");
		}
		application.GetIOLayer().RegisterHandler<CoreEvents::ProjectSaveRequested>([state](const auto &) {
			CommandContext c;
			FileCommand command(state, "save");
			(void)command.Execute(c);
		});
		(void)services.keymapResolver.lock()->RegisterBinding(
		    {"sunsvoc.open", {KeyCode::O, KeyModifiers::Ctrl}, CommandID{"sunsvoc.open"}});
		(void)services.keymapResolver.lock()->RegisterBinding(
		    {"sunsvoc.analyze", {KeyCode::F5, KeyModifiers::None}, CommandID{"sunsvoc.analyze"}});
		auto &editor = application.GetEditorLayer();
		auto windows = editor.GetWindows();
		state->captureLayout = [windows] { return windows->Save(); };
		state->restoreLayout = [windows](const std::string &layout) {
			auto ok = windows->Load(layout);
			if (!ok)
				throw std::runtime_error(ok.Error().userMessage);
		};
		ImGui::GetIO().ConfigDebugHighlightIdConflicts = true;
		for (auto view : {SunsVocPanel::View::Project, SunsVocPanel::View::Analysis, SunsVocPanel::View::Curves,
		                  SunsVocPanel::View::Import, SunsVocPanel::View::Batch})
			editor.RegisterPanel<SunsVocPanel>(state, view);
		windows->SetDefaultLayout([weak = WeakRef<WindowWorkspace>(windows)] {
			auto w = weak.lock();
			if (!w)
				return;
			auto *vp = ImGui::GetMainViewport();
			auto dock = vp->ID;
			ImGui::DockBuilderRemoveNode(dock);
			ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
			ImGui::DockBuilderSetNodePos(dock, vp->WorkPos);
			ImGui::DockBuilderSetNodeSize(dock, vp->WorkSize);
			auto center = dock;
			auto bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, .28f, nullptr, &center);
			auto left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, .2f, nullptr, &center);
			auto right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, .34f, nullptr, &center);
			for (auto &panel : w->Windows())
				if (panel->GetType().starts_with("sunsvoc.")) {
					auto s = panel->GetState();
					s.dockId = panel->GetType() == "sunsvoc.project"                                         ? left
					           : panel->GetType() == "sunsvoc.analysis"                                      ? right
					           : panel->GetType() == "sunsvoc.batch" || panel->GetType() == "sunsvoc.import" ? bottom
					                                                                                         : center;
					s.mode = s.restoreMode = WindowMode::Normal;
					s.pinned = false;
					s.visible = true;
					panel->ApplyState(s);
					ImGui::DockBuilderDockWindow(panel->ImGuiName().c_str(), s.dockId);
				}
			ImGui::DockBuilderFinish(dock);
		});
		struct Closing {
			bool requested = false, save = false, discard = false;
		};
		auto closing = std::make_shared<Closing>();
		application.SetCloseGuard([state, closing] {
			if (!state->dirty || closing->discard)
				return true;
			closing->requested = true;
			return false;
		});
		editor.RegisterMenuRenderer(
		    "sunsvoc", [state, registry, windows, closing, &editor](EditorServices &) {
			    windows->RestoreDefaultLayoutIfNeeded("sunsvoc.");
			    if (ImGui::BeginMenu("File")) {
				    for (auto [label, id] : {std::pair{"Open SunsVocLab project...", "sunsvoc.open"},
				                             {"Save project", "project.save"},
				                             {"Save project as...", "sunsvoc.save_as"},
				                             {"Import files...", "sunsvoc.import"},
				                             {"Import folder...", "sunsvoc.folder"}})
					    if (ImGui::MenuItem(label))
						    (void)registry->Execute(CommandID{id});
				    if (ImGui::MenuItem("Exit", "Ctrl+Shift+W"))
					    (void)registry->Execute(CommandID{"app.quit"});
				    ImGui::EndMenu();
			    }
			    if (ImGui::BeginMenu("Edit")) {
				    if (ImGui::MenuItem("Undo", "Ctrl+Z", false, state->undo->CanUndo()))
					    (void)registry->Execute(CommandID{"edit.undo"});
				    if (ImGui::MenuItem("Redo", "Ctrl+Y", false, state->undo->CanRedo()))
					    (void)registry->Execute(CommandID{"edit.redo"});
				    ImGui::EndMenu();
			    }
			    if (ImGui::BeginMenu("View")) {
				    editor.RenderCorePanelMenuItems();
				    ImGui::EndMenu();
			    }
			    if (ImGui::BeginMenu("SunsVocLab")) {
				    if (ImGui::MenuItem("Analyze project", "F5"))
					    state->Run({Operation::Analyze});
				    ImGui::EndMenu();
			    }
			    if (closing->requested) {
				    ImGui::OpenPopup("Unsaved SunsVocLab project");
				    closing->requested = false;
			    }
			    if (ImGui::BeginPopupModal("Unsaved SunsVocLab project", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
				    ImGui::TextUnformatted("Save changes before closing?");
				    if (ImGui::Button("Save")) {
					    CommandContext c;
					    FileCommand command(state, "save");
					    (void)command.Execute(c);
					    closing->save = state->active != 0;
					    ImGui::CloseCurrentPopup();
				    }
				    ImGui::SameLine();
				    if (ImGui::Button("Discard")) {
					    closing->discard = true;
					    (void)registry->Execute(CommandID{"app.quit"});
				    }
				    ImGui::SameLine();
				    if (ImGui::Button("Cancel"))
					    ImGui::CloseCurrentPopup();
				    ImGui::EndPopup();
			    }
			    if (closing->save && !state->active) {
				    closing->save = false;
				    if (!state->dirty)
					    (void)registry->Execute(CommandID{"app.quit"});
			    }
		    });
		if (!startupPath.Empty())
			state->Run({Operation::Open, {startupPath}});
		application.InsertLayerBefore(LayerId::ImGui, std::move(workflow));
	}
} // namespace SST
int main(int argc, char **argv)
{
	std::vector<char *> args;
	args.push_back(argv[0]);
	for (int i = 1; i < argc; ++i)
		if (std::string_view(argv[i]) == "--open" && i + 1 < argc)
			SST::startupPath = SST::Path(argv[++i]);
		else if (i == 1 && argv[i][0] != '-')
			SST::startupPath = SST::Path(argv[i]);
		else
			args.push_back(argv[i]);
	args.push_back(nullptr);
	auto app = SST::Application::Create(int(args.size() - 1), args.data(), SST::SetupApplication);
	return app.Run();
}
