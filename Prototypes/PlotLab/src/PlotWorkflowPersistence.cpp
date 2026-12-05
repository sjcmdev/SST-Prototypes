#include "PlotWorkflowState.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <sst/plotlab/edges/ViewJson.hpp>
#include <nlohmann/json.hpp>
#include <fstream>
#include <cmath>

namespace SST::Prototypes::PlotLab {
namespace {
namespace pl=sst::plotlab;
using Json=nlohmann::json;
Json EncodeParameters(const std::vector<pl::AnalysisParameter>& values) {
    Json out=Json::array();for(const auto& p:values)out.push_back({{"name",p.name},{"units",p.units},{"start",p.start},{"lower",p.lower},{"upper",p.upper},{"fixed",p.fixed},{"shared",p.shared}});return out;
}
std::vector<pl::AnalysisParameter> DecodeParameters(const Json& values) {
    std::vector<pl::AnalysisParameter> out;
    for(const auto& p:values) {pl::AnalysisParameter value{p.at("name"),p.at("units"),p.at("start"),p.at("lower"),p.at("upper"),p.at("fixed"),p.value("shared",false)};
        if(!std::isfinite(value.start) || !std::isfinite(value.lower) || !std::isfinite(value.upper) || value.lower>value.upper)throw std::invalid_argument("Invalid analysis parameter bounds");out.push_back(std::move(value));}
    return out;
}
Json EncodeRecipe(const pl::AnalysisRecipe& r) {
    const auto& s=r.settings;Json parameters=EncodeParameters(s.parameters),anchors=Json::array(),peaks=Json::array(),inputs=Json::array();
    for(const auto& peak:s.peaks)peaks.push_back({{"id",peak.id},{"shape",static_cast<int>(peak.shape)}});
    for(const auto& input:r.globalInputs)inputs.push_back({{"id",input.id},{"worksheet_id",input.worksheet},{"x_column_id",input.xColumn},{"y_column_id",input.yColumn},{"sigma_column_id",input.sigmaColumn},{"parameters",EncodeParameters(input.parameters)}});
    for(const auto& [x,y]:s.anchors)anchors.push_back({x,y});
    return {{"id",r.id},{"name",r.name},{"version",r.version},{"worksheet_id",r.worksheet},{"x_column_id",r.xColumn},{"y_column_id",r.yColumn},{"sigma_column_id",r.sigmaColumn},
        {"graph_curve_id",r.graphCurve},{"settings_fraction",r.settingsFraction},{"destination_folder",r.destinationFolder},{"publish_curves",r.publishCurves},{"combined_fit_report",r.combinedFitReport},{"exclude_filtered",r.excludeFiltered},{"show_residuals",r.showResiduals},{"auto_preview",r.autoPreview},{"global_inputs",inputs},
        {"settings",{{"fit_axis_scale",s.fitAxisScale},{"fit_log_x",s.fitLogX},{"fit_log_y",s.fitLogY},{"monotonic_branch",s.monotonicBranch},{"row_from",s.rowFrom},{"row_to",s.rowTo},{"operation",static_cast<int>(s.operation)},{"drawing",{{"color",s.drawing.color},{"style",static_cast<int>(s.drawing.style)},{"width",s.drawing.width},{"points",s.drawing.points},{"left",s.drawing.extendLeft},{"right",s.drawing.extendRight},{"level",s.drawing.level},{"confidence",s.drawing.confidence},{"prediction",s.drawing.prediction},{"box",s.drawing.parameterBox},{"box_x",s.drawing.boxX},{"box_y",s.drawing.boxY}}},{"order",s.order},{"x0",s.x0},{"taylor_model",static_cast<int>(s.taylorModel)},{"degree",s.degree},{"auto_initial_guess",s.autoInitialGuess},{"find_x_at_y_y_units",s.findXAtY?Json(*s.findXAtY):Json(nullptr)},{"find_y_at_x_x_units",s.findYAtX?Json(*s.findYAtX):Json(nullptr)},{"spectrum",s.spectrum},{"window",s.window},{"method",static_cast<int>(s.method)},{"method_version",s.methodVersion},{"window_points",s.smoothingWindow},{"derivative_order",s.derivativeOrder},{"log_x",s.logX},{"log_y",s.logY},{"difference",s.difference},{"absolute_area",s.absoluteArea},{"integral_baseline",static_cast<int>(s.integralBaseline)},{"model_version",s.modelVersion},{"user_model_id",s.userModelId},{"weights",static_cast<int>(s.weights)},
            {"parameters",parameters},{"anchors",anchors},{"x_from",s.xFrom?Json(*s.xFrom):Json(nullptr)},{"x_to",s.xTo?Json(*s.xTo):Json(nullptr)},
            {"target_x",s.targetX},{"max_iterations",s.maxIterations},{"tolerance",s.tolerance},{"include_curves",s.includeCurves},
            {"output_from",s.outputFrom?Json(*s.outputFrom):Json(nullptr)},{"output_to",s.outputTo?Json(*s.outputTo):Json(nullptr)},
            {"acknowledge_extrapolation",s.acknowledgeExtrapolation},{"peaks",peaks}}}};
}
pl::AnalysisRecipe DecodeRecipe(const Json& j) {
    pl::AnalysisRecipe r;r.id=j.at("id");r.name=j.at("name");r.version=j.at("version");
    if(r.version!=1)throw std::invalid_argument("Unsupported analysis recipe version");
    r.worksheet=j.at("worksheet_id");r.xColumn=j.at("x_column_id");r.yColumn=j.at("y_column_id");r.sigmaColumn=j.at("sigma_column_id");
    r.graphCurve=j.value("graph_curve_id",pl::Id{0});r.settingsFraction=j.value("settings_fraction",.58);if(!std::isfinite(r.settingsFraction) || r.settingsFraction<.1 || r.settingsFraction>.9)throw std::invalid_argument("Invalid analysis splitter");r.destinationFolder=j.value("destination_folder",pl::Id{0});r.publishCurves=j.value("publish_curves",true);r.combinedFitReport=j.value("combined_fit_report",false);
    r.excludeFiltered=j.at("exclude_filtered");r.showResiduals=j.at("show_residuals");r.autoPreview=j.at("auto_preview");
    const auto& v=j.at("settings");auto& s=r.settings;int op=v.at("operation"),weights=v.at("weights");
    if(op<0 || op>=static_cast<int>(std::size(pl::scientificOperationIds)) || weights<0 || weights>2)throw std::invalid_argument("Invalid analysis operation or weights");
    s.operation=static_cast<pl::ScientificOperation>(op);s.weights=static_cast<pl::WeightSemantics>(weights);s.modelVersion=v.at("model_version");s.userModelId=v.at("user_model_id");
    if(v.contains("drawing")){const auto& d=v.at("drawing");auto& a=s.drawing;a.color=d.at("color").get<sst::ui::plot::Color>();const int style=d.at("style");if(style<0 || style>3)throw std::invalid_argument("Invalid analysis line style");a.style=static_cast<sst::ui::plot::LineStyle>(style);a.width=d.at("width");a.points=d.at("points");a.extendLeft=d.at("left");a.extendRight=d.at("right");a.level=d.at("level");a.confidence=d.at("confidence");a.prediction=d.at("prediction");a.parameterBox=d.at("box");a.boxX=d.at("box_x");a.boxY=d.at("box_y");}
    const int method=v.value("method",0),baseline=v.value("integral_baseline",0);
    if(method<0 || method>=static_cast<int>(std::size(pl::analysisMethodIds)) || baseline<0 || baseline>1)throw std::invalid_argument("Invalid analysis method/baseline");
    s.method=static_cast<pl::AnalysisMethod>(method);s.methodVersion=v.value("method_version",1u);
    if(s.methodVersion!=1 && s.methodVersion!=2)throw std::invalid_argument("Unsupported analysis method version");
    s.smoothingWindow=v.value("window_points",5);s.derivativeOrder=v.value("derivative_order",1);
    s.logX=v.value("log_x",false);s.logY=v.value("log_y",false);s.difference=v.value("difference",false);s.absoluteArea=v.value("absolute_area",false);s.integralBaseline=static_cast<pl::IntegralBaseline>(baseline);
    s.fitAxisScale=v.value("fit_axis_scale",false);s.fitLogX=v.value("fit_log_x",false);s.fitLogY=v.value("fit_log_y",false);s.monotonicBranch=v.value("monotonic_branch",false);s.rowFrom=v.value("row_from",std::size_t{0});s.rowTo=v.value("row_to",std::size_t{0});
    s.order=v.value("order",4);s.x0=v.value("x0",0.);s.taylorModel=static_cast<pl::ScientificOperation>(v.value("taylor_model",1));
    if(v.contains("find_x_at_y_y_units") && !v.at("find_x_at_y_y_units").is_null())s.findXAtY=v.at("find_x_at_y_y_units");if(v.contains("find_y_at_x_x_units") && !v.at("find_y_at_x_x_units").is_null())s.findYAtX=v.at("find_y_at_x_x_units");
    s.autoInitialGuess=v.value("auto_initial_guess",true);s.spectrum=v.value("spectrum",0);s.window=v.value("window",1);
    s.degree=v.value("degree",2);if(s.degree<0 || s.degree>64)throw std::invalid_argument("Invalid polynomial degree");
    s.parameters=DecodeParameters(v.at("parameters"));
    for(const auto& a:v.at("anchors")) {if(a.size()!=2)throw std::invalid_argument("Expected physical X/Y anchor");s.anchors.emplace_back(a.at(0),a.at(1));}
    if(!v.at("x_from").is_null())s.xFrom=v.at("x_from").get<double>();if(!v.at("x_to").is_null())s.xTo=v.at("x_to").get<double>();
    s.targetX=v.at("target_x").get<std::vector<double>>();s.maxIterations=v.at("max_iterations");s.tolerance=v.at("tolerance");s.includeCurves=v.at("include_curves");
    if(v.contains("output_from") && !v.at("output_from").is_null())s.outputFrom=v.at("output_from").get<double>();
    if(v.contains("output_to") && !v.at("output_to").is_null())s.outputTo=v.at("output_to").get<double>();
    s.acknowledgeExtrapolation=v.value("acknowledge_extrapolation",false);
    if(v.contains("peaks"))for(const auto& peak:v.at("peaks")) {int shape=peak.at("shape");if(shape<0 || shape>=static_cast<int>(std::size(pl::peakShapeIds)))throw std::invalid_argument("Unknown peak shape");s.peaks.push_back({peak.at("id"),static_cast<pl::PeakShape>(shape)});}
    if(j.contains("global_inputs"))for(const auto& input:j.at("global_inputs"))r.globalInputs.push_back({input.at("id"),input.at("worksheet_id"),input.at("x_column_id"),input.at("y_column_id"),input.at("sigma_column_id"),DecodeParameters(input.at("parameters"))});
    if((s.outputFrom && !std::isfinite(*s.outputFrom)) || (s.outputTo && !std::isfinite(*s.outputTo)))throw std::invalid_argument("Invalid extrapolation range");
    if(s.modelVersion!=1 || s.maxIterations<0 || !std::isfinite(s.tolerance) || s.tolerance<=0)throw std::invalid_argument("Invalid analysis model/settings");
    return r;
}
}
WorkflowState LoadWorkflowState(const std::filesystem::path& project) {
    WorkflowState state;if(project.empty())return state;auto file=project;file+=".analysis.json";
    if(!std::filesystem::exists(file))return state; // Projects from before the analysis editor retain their existing graphs/data.
    std::ifstream in(file);Json j;in>>j;
    if(j.at("format")!="sst.plotlab.analysis-editor" || (j.at("version")!=1 && j.at("version")!=2))throw std::invalid_argument("Unsupported PlotLab analysis editor file");
    state.recipe=DecodeRecipe(j.at("recipe"));state.analysisOpen=j.at("open");state.previewView=pl::decodeView(j.at("preview_view"));state.residualView=pl::decodeView(j.at("residual_view"));
    if(j.contains("accepted_recipes"))for(const auto& item:j.at("accepted_recipes")) {const auto id=item.at(item.contains("output_id")?"output_id":"workbook_id").get<pl::Id>();if(!id || !state.acceptedRecipes.emplace(id,std::make_shared<const pl::AnalysisRecipe>(DecodeRecipe(item.at("recipe")))).second)throw std::invalid_argument("Duplicate/invalid accepted analysis workbook ID");}return state;
}
void SaveWorkflowState(const std::filesystem::path& project,const WorkflowState& state) {
    auto file=project;file+=".analysis.json";
    Json j={{"format","sst.plotlab.analysis-editor"},{"version",2},{"recipe",EncodeRecipe(state.recipe)},{"open",state.analysisOpen},{"preview_view",pl::encodeView(state.previewView)},{"residual_view",pl::encodeView(state.residualView)}};
    j["accepted_recipes"]=Json::array();for(const auto& [id,r]:state.acceptedRecipes)j["accepted_recipes"].push_back({{"output_id",id},{"recipe",EncodeRecipe(*r)}});
    std::string error;if(!TextFileIO::Save(Path(file),j.dump(2),error))throw std::runtime_error(error);
}
}
