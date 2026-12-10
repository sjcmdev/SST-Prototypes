#pragma once
#include "App/JFMModelDocument.hpp"
#include "Core/Presentation/Panels/EditorWindow.hpp"
#include "Core/Undo/UndoStack.hpp"
#include "Presentation/Panels/ModelNodesView.hpp"
#include <sst/ui/CodeEditor.hpp>
#include <string>

namespace SST::Prototypes::JFM {
class ModelFormulaPanel final : public EditorWindow {
    Ref<JFMWorkspaceStore> store;
    Ref<JFMModelDocuments> models;
    Ref<UndoStack> undo;
    ModelNodesView nodes;
    // Host history: formula edits live in the shared UndoStack with the nodes (no editor-local undo).
    sst::ui::CodeEditor editor{sst::ui::HistoryMode::Host, sst::ui::CodeLanguage::ModelFormula};
    std::string shown;                 // draft text last loaded into or read from the editor
    std::string markerKey;             // revision + message of the markers on screen
    bool editorFocused = false;
    ProjectHandle project = InvalidProjectHandle;
    bool grouped = false;
    std::uint64_t gesture = 0;
    std::string message;
    std::optional<JFMProject> runArchive;
    std::uint64_t archiveVersion = 0;
    ProjectHandle archiveProject = InvalidProjectHandle;
    void FinishGesture();
    void Apply(JFMModelDraft);
    void Parameters(const JFMModelDraft&);
    void OnContentSkipped() override {FinishGesture();nodes.Deactivate();}
public:
    ModelFormulaPanel(Ref<JFMWorkspaceStore>, Ref<JFMModelDocuments>, Ref<UndoStack>);
    ~ModelFormulaPanel() override;
    void RenderContent() override;
    Ref<JFMModelDocuments> Documents() const {return models;}
    Ref<JFMWorkspaceStore> Workspace() const {return store;}
    ModelNodesView& Nodes() {return nodes;}
};
}
