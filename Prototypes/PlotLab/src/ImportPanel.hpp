#pragma once
#include "ImportWorkflow.hpp"
#include "Core/Utils/Memory.hpp"
#include <sst/ui/Plot/Editor.hpp>
#include <set>
#include "Core/IO/ImportPreview.hpp"

namespace SST::Prototypes::PlotLab {
struct Session;
class ImportPanel {
public:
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
    void AddSources(std::vector<std::filesystem::path>);
    void Changed();
    void Preview(bool validate=false);
};
}
