#pragma once
#include <sst/ui/Plot/Editor.hpp>
#include <map>
#include <set>
#include "Presentation/Panels/EditorWindow.hpp"
#include "CapLabCommands.hpp"
#include "Presentation/CapLabSchematicEditor.hpp"
#include "Domain/ISKramersKronig.hpp"
#include "Domain/ISDrt.hpp"
#include "Domain/ISSpectrum.hpp"
namespace SST::Prototypes::CapLab {
// IS automation (isauto2): Lin-KK validity, DRT and start values for the selected IS measurement.
struct ISAutoState {
    pl::Id measurement=0;
    std::uint64_t project=0,revision=0;
    ISSpectrum full,range;
    std::string error,key;
    float lgLow=0,lgHigh=0;
    bool inductance=true,capacitance=false;
    float muThreshold=.85f,bandPercent=1.f;
    LinKKResult kk;
    sst::ui::plot::PlotViewState kkView;
    int fitMethod=0,multistart=4;   // IS fit: 0 Nelder-Mead, 1 Levenberg-Marquardt with DRT starts
    bool useKkSigma=false;
    int drtData=0,drtOrder=0;
    bool drtAuto=true;
    float drtLogLambda=-5.f;
    std::string drtKey;
    DrtResult drt;
    sst::ui::plot::PlotViewState drtView;
};
class CapLabPrototypePanel final : public EditorWindow {
public:
    enum class View { Project, Plot, CV, AS, Walter, IS, Import };
    CapLabPrototypePanel(CapLabWorkflow *state, Ref<CommandRegistry> commands, View view = View::Project)
        : EditorWindow(view == View::Project ? "caplab.workspace" : view == View::Plot ? "caplab.plot" :
            view == View::CV ? "caplab.analysis" : view == View::AS ? "caplab.as" : view == View::Walter ? "caplab.walter" : view == View::IS ? "caplab.is" : "caplab.import",
            view == View::Project ? "Project / measurements" : view == View::Plot ? "C-f" :
            view == View::CV ? "CV / DLCP" : view == View::AS ? "AS / Arrhenius" : view == View::Walter ? "Walter" : view == View::IS ? "IS / circuits" : "Import", true, {.auxiliary = view == View::Import, .openCommand = "caplab.preview", .closeCommand = "caplab.import"}), state(state), commands(std::move(commands)), view(view) {
        auto layout = GetState();
        layout.x = view == View::Project ? 10.0f : view == View::Plot ? 260.0f : view == View::Import ? 320.0f : 900.0f;
        layout.y = 40.0f;
        layout.width = view == View::Project ? 300.0f : view == View::Plot ? 630.0f : view == View::Import ? 640.0f : 430.0f;
        layout.height = view == View::Plot ? 430.0f : 630.0f;
        ApplyState(layout);
    }
#ifdef SST_GUI_TESTS
    CapLabWorkflow* WorkflowForTesting() const { return state; }
    void SelectISForTesting(pl::Id circuit, pl::Id measurement) { selectedCircuit=circuit; circuitMeasurement=measurement; circuitRecalc=circuitAutoReady=false; circuitEditor.reset(); isHeaderOpenForTesting=true; }
    ISAutoState& ISAutoForTesting() { return isAuto; }
#endif
    bool IsDirty() const override { return view == View::Project && state->IsDirty(); }
    void RenderContent() override;
    void RenderAnalysis();
    void RenderAS();
    void RenderIS();
    void RenderWalter();
    void RenderBatch(BatchRule rule);
    void RenderBranches();
private:
    struct BatchUI {
        std::optional<BatchPlan> plan;
        std::uint64_t project=0,planRevision=0,serial=0;
        int policy=0;
        std::set<std::size_t> checked;
        double maxSpread=0.2;
        ASPeakSettings peaks;
        ASGaussianSettings gauss;
    };
    BatchUI batchUI[2];
    void RenderCV(const AnalysisMeasurementData& measurement);
    // IS automation (isauto2): Lin-KK validity, DRT and start values for the selected IS measurement.
    ISAutoState isAuto;
    bool isHeaderOpenForTesting=false;   // set by the GUI-test hook only
    void RenderISAuto(const AnalysisMeasurementData& measurement);
    AnalysisSettings cvUI;
    std::uint64_t cvUIProject=0;
    int cvBranch=-1;
    bool cvPreviewPending=false;
    char cvOverrideReason[256]="";
    void RenderImport();
    void RenderTree();
    void RenderPlot();
    void RenderBrowser();
    void RenderExport();
    void SelectObject(const char *kind, pl::Id id);
    void PreviewAfterEdit(const Json &options, bool calculate);
    int exportFormat = 0;
    std::set<pl::Id> selectedExportGraphs;
    std::set<pl::Id> compareMeasurements, compareGraphs;
    Json compareColors=Json::object();
    int compareType=0;
    int asMapView=0, asMapGrid=0, asMapPoints=101;
    double asMapMinHz=100, asMapMaxHz=1e6;
    std::string compareFilter;
    void RenderISTabs(Project& project, const AnalysisRecord& analysis, sst::ui::plot::PlotViewState& viewState);
    std::uint64_t shownProject = 0;
    View view;
    std::map<pl::Id, double> areaDraft;
    std::map<pl::Id, sst::ui::plot::PlotEditorState> plotEditors;
    std::uint64_t selectionSeen=UINT64_MAX;
    std::set<pl::Id> treeMeasurements;
    pl::Id detailsSample=0, moveTarget=0;
    std::string sampleName, sampleMaterial, sampleNotes;
    std::map<std::string,Json> previousPreviewOptions;
    std::string savedFormat,selectedImportProfile,profileMessage;
    std::map<std::string,pl::ImportRecipe> importProfiles;
    char formatName[129]="", sampleRule[256]="", treatmentRule[256]="", temperatureRule[256]="", frequencyRule[256]="", biasRule[256]="";
    std::vector<ImportVariableRule> customVariables;
    char variableDelimiter[32]="_";
    bool useMetadataCandidates=false;
    std::set<std::string> previewPending;
    sst::ui::plot::PlotViewState fitView, bodePhaseView;
    Json isParameters=Json::array();
    pl::Id fitCircuit=0;
    ccui::CapLabSchematicEditor circuitEditor;
    pl::Id isPlotAnalysis=0, isPlotGraph=0;
    bool residualOverlay=true, circuitRecalc=false, circuitAutoReady=false, modelAutoReady=false;
    std::string circuitDocument;
    pl::Id selectedCircuit=0, circuitMeasurement=0;
    pl::Id selectedDefect=0;
    CapLabWorkflow *state;
    Ref<CommandRegistry> commands;
};
}
