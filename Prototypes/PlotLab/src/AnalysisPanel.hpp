#pragma once
#include "AnalysisJobs.hpp"
#include <sst/ui/Plot/Model.hpp>
#include <set>

namespace SST::Prototypes::PlotLab {
namespace PythonBinding {pl::UserAnalysisModel LoadUserAnalysisModel(Document&,const std::filesystem::path&,pl::AnalysisRecipe&);}
bool AnalysisParameterRows(std::vector<pl::AnalysisParameter>&,bool local=false,const std::vector<double>* errors=nullptr);
void AnalysisFitStatus(const AnalysisStatus&);
class AnalysisPanel {
public:
    explicit AnalysisPanel(AnalysisController& controller):controller(controller) {}
    void Draw();
    void OpenLinked(pl::Id output) {
        const auto& col=std::get<pl::Column>(controller.document.project->object(output).data);
        if(!col.producer)throw std::invalid_argument("Select a linked analysis output");
        recipe=col.producer->recipe;linkedOutput=output;open=true;exactPending=false;++stateRevision;
    }
    void SetRecipe(pl::AnalysisRecipe value) {linkedOutput=0;recipe=std::move(value);exactPending=false;++stateRevision;}
    std::uint64_t StateRevision() const {return stateRevision;}
    void OpenBatch() {batchOpen=true;}
    void OpenGlobal() {
        globalMode=true;batchOpen=true;batchChecked=false;
    }
    const pl::AnalysisRecipe& Recipe() const {return recipe;}
    // Supplied by the trusted runtime adapter, never reconstructed from project source here.
    pl::UserAnalysisModel userModel;
    // Host persists these typed values with its project view state.
    sst::ui::plot::PlotViewState previewView,residualView;
    bool open=true;
private:
    AnalysisController& controller;
    pl::AnalysisRecipe recipe;
    std::string message;
    bool exactPending=false;
    pl::Id linkedOutput=0;
    std::uint64_t settingsGesture=1ull<<48;
    std::uint64_t stateRevision=0;
    bool batchOpen=false,batchCurves=false,batchChecked=false,globalMode=false;
    std::uint64_t checkedProjectRevision=0,checkedSettingsRevision=0;
    std::map<pl::Id,std::array<pl::Id,3>> batchInputs;
    std::set<pl::Id> batchColumns;
    std::weak_ptr<const AnalysisJobResult> drawnPreview;
    struct PreviewRange {
        std::optional<sst::ui::plot::Bounds> target, applied;
        std::string xUnits, yUnits;
        bool manual=false;
    } previewRange, residualRange;
    void Run(bool preview);
    bool DrawPreview();
    void DrawBatch();
    void DrawGlobal();
};
}
