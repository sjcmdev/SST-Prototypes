#pragma once
#include "ImportWorkflow.hpp"
#include "Core/Utils/Memory.hpp"
#include <sst/ui/Plot/Editor.hpp>
#include <sst/ui/CodeEditor.hpp>
#include <array>
#include <map>
#include <set>
#include "Core/IO/ImportPreview.hpp"

namespace SST::Prototypes::PlotLab {
struct Session;
class ImportPanel {
public:
    // Pipeline order; values are persisted in the project import sidecar.
    enum Tab : int {Source, Format, Columns, Variables, Target, TabCount};
    enum View : int {Raw, Parsed, Result};
    explicit ImportPanel(Session&);
    void Open(std::vector<std::filesystem::path>);
    void OpenLinked(pl::Id worksheet = 0, pl::Id source = 0);
    void Render();
private:
    friend struct WorkspaceTestAccess;
    Session& state;
    bool open = false, refresh = false, stale = true, committing = false;
    double due = 0;
    int renderedFrame = -1;
    std::vector<std::filesystem::path> paths;
    std::string message, selectedPreset;
    pl::ImportRecipe recipe;
    std::shared_ptr<const ImportResult> lastPreview, lastResult;
    std::map<std::string,std::shared_ptr<const pl::Table>> lastValid;
    std::shared_ptr<const pl::Table> plottedTable;
    PreviewGeneration generations;
    std::uint64_t generation=0;
    bool recursive=false;
    int focused=0,selectedFolderFile=0;
    pl::ImportPlacement placement;
    pl::Id refreshSheet=0,refreshSource=0;
    bool replaceLocal=false,acceptGrid=false;
    std::set<std::filesystem::path> excluded;
    std::string overrideField,overrideText,overrideReason;
    double overrideNumber=0;
    bool overrideNumeric=false,overrideSelected=false;
    sst::ui::plot::PlotViewState plotView;
    sst::ui::plot::PlotEditorState plotEditor;
    // View state: active tab, requested switch, preview mode and badges.
    int tab=Source,requestTab=Source,view=Result,staleTab=-1,focusHook=-1;
    std::map<std::string,sst::ui::CodeEditor> codeEditors; // per script field, view state only
    sst::ui::CodeEditor& Code(const std::string& field){return codeEditors.try_emplace(field,sst::ui::HistoryMode::Local,sst::ui::CodeLanguage::Python).first->second;}
    std::array<int,TabCount> errors{};
    std::array<bool,TabCount> scriptPending{};
    std::string focusColumn;
    void AddSources(std::vector<std::filesystem::path>);
    void Changed();
    void HookEdited();
    void Persist();
    void Preview(bool validate=false);
    void Select(std::size_t item,int target,const std::string& column);
    const ImportItemResult* Current() const;
    void RenderSource(const ImportItemResult*,bool running);
    void RenderFormat(const ImportItemResult*);
    void RenderParser(const ImportItemResult*);
    void RenderColumns(const ImportItemResult*);
    void RenderVariables(const ImportItemResult*);
    void RenderTarget(const ImportItemResult*);
    void RenderPreview(const ImportItemResult*,bool running);
    void RenderFooter();
    void HookEditor(pl::ImportStage,const ImportItemResult*);
};
}
