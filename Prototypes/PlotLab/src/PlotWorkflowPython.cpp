#include "PlotWorkflow.hpp"
#include "PlotLabExport.hpp"
#include "WorksheetPython.hpp"
#include "Core/Utils/Path.hpp"
#include <sst/plotlab/host/GraphExportUi.hpp>
#include <sst/ui/Plot/ExportOptionsJson.hpp>
#include <sst/plotlab/host/PlotEditingPython.hpp>
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/ndarray.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/array.h>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace SST::Prototypes::PlotLab::PythonBinding {
namespace {
namespace nb=nanobind;
const char* Error(pl::AnalysisError);
template<class T>T Field(const nb::dict& d,const char* key,T value) {return d.contains(key)?nb::cast<T>(d[key]):std::move(value);}
void Keys(const nb::dict& d,std::initializer_list<std::string_view> allowed) {for(auto [key,value]:d)if(std::find(allowed.begin(),allowed.end(),nb::cast<std::string>(key))==allowed.end())throw std::invalid_argument("Unknown workflow field: "+nb::cast<std::string>(key));}
nb::dict Success(nb::object value) {nb::dict d;d["ok"]=true;d["result"]=std::move(value);return d;}
nb::dict Failure(const std::exception& e) {nb::dict d,error;const auto* analysis=dynamic_cast<const pl::AnalysisException*>(&e);error["type"]=analysis?Error(analysis->code):"invalid_input";error["message"]=e.what();d["ok"]=false;d["error"]=error;return d;}
template<class F>nb::dict Respond(F&& f) {try{return Success(f());}catch(const std::exception& e){return Failure(e);}}
nb::object Number(double value) {return std::isfinite(value)?nb::cast(value):nb::none();}
nb::list Numbers(const std::vector<double>& values) {nb::list out;for(auto v:values)out.append(Number(v));return out;}
std::vector<pl::AnalysisParameter> Parameters(const nb::list& values) {
    std::vector<pl::AnalysisParameter> out;
    for(auto p:values) {auto a=nb::cast<nb::dict>(p);Keys(a,{"name","units","start_parameter_units","lower_parameter_units","upper_parameter_units","fixed","shared"});
        out.push_back({nb::cast<std::string>(a["name"]),Field<std::string>(a,"units",""),Field<double>(a,"start_parameter_units",0),Field<double>(a,"lower_parameter_units",-1e100),Field<double>(a,"upper_parameter_units",1e100),Field<bool>(a,"fixed",false),Field<bool>(a,"shared",false)});
        const auto& d=out.back();if(!std::isfinite(d.start) || !std::isfinite(d.lower) || !std::isfinite(d.upper) || d.lower>d.upper)throw std::invalid_argument("Invalid parameter values/bounds");
    }return out;
}
nb::list ParameterDicts(const std::vector<pl::AnalysisParameter>& values) {
    nb::list out;for(const auto& p:values){nb::dict a;a["name"]=p.name;a["units"]=p.units;a["start_parameter_units"]=p.start;a["lower_parameter_units"]=p.lower;a["upper_parameter_units"]=p.upper;a["fixed"]=p.fixed;a["shared"]=p.shared;out.append(a);}return out;
}
pl::AnalysisRecipe Recipe(const nb::dict& d) {
    Keys(d,{"graph_curve_id","id","name","version","worksheet_id","x_column_id","y_column_id","sigma_column_id","settings_fraction","destination_folder_id","publish_curves","combined_fit_report","exclude_filtered","settings","view","user_model","global_inputs"});
    pl::AnalysisRecipe r;r.id=Field<std::string>(d,"id","");r.name=Field<std::string>(d,"name",r.id);r.version=Field<unsigned>(d,"version",1);
    r.worksheet=nb::cast<pl::Id>(d["worksheet_id"]);r.xColumn=nb::cast<pl::Id>(d["x_column_id"]);r.yColumn=nb::cast<pl::Id>(d["y_column_id"]);r.sigmaColumn=Field<pl::Id>(d,"sigma_column_id",0);
    r.graphCurve=Field<pl::Id>(d,"graph_curve_id",0);r.settingsFraction=Field<double>(d,"settings_fraction",.58);if(!std::isfinite(r.settingsFraction) || r.settingsFraction<.1 || r.settingsFraction>.9)throw std::invalid_argument("Invalid analysis splitter");
    r.destinationFolder=Field<pl::Id>(d,"destination_folder_id",0);r.publishCurves=Field<bool>(d,"publish_curves",true);r.combinedFitReport=Field<bool>(d,"combined_fit_report",false);
    r.excludeFiltered=Field<bool>(d,"exclude_filtered",false);
    if(d.contains("global_inputs"))for(auto item:nb::cast<nb::list>(d["global_inputs"])) {
        auto a=nb::cast<nb::dict>(item);Keys(a,{"id","worksheet_id","x_column_id","y_column_id","sigma_column_id","parameters"});
        pl::AnalysisDataset input;input.id=nb::cast<std::string>(a["id"]);input.worksheet=nb::cast<pl::Id>(a["worksheet_id"]);input.xColumn=nb::cast<pl::Id>(a["x_column_id"]);input.yColumn=nb::cast<pl::Id>(a["y_column_id"]);input.sigmaColumn=Field<pl::Id>(a,"sigma_column_id",0);
        if(a.contains("parameters"))input.parameters=Parameters(nb::cast<nb::list>(a["parameters"]));r.globalInputs.push_back(std::move(input));
    }
    if(d.contains("view")){auto v=nb::cast<nb::dict>(d["view"]);Keys(v,{"show_residuals","auto_preview"});r.showResiduals=Field<bool>(v,"show_residuals",true);r.autoPreview=Field<bool>(v,"auto_preview",true);}
    if(!d.contains("settings"))return r;auto v=nb::cast<nb::dict>(d["settings"]);auto& s=r.settings;
    Keys(v,{"fit_axis_scale","fit_log_x","fit_log_y","monotonic_branch","row_from","row_to","method","method_version","window_points","derivative_order","log_x","log_y","difference","absolute_area","integral_baseline","drawing","order","x0_x_units","taylor_model","auto_initial_guess","find_x_at_y_y_units","find_y_at_x_x_units","spectrum","window","degree","operation","model_version","user_model_id","weights","parameters","x_from_x_units","x_to_x_units","target_x_units","anchors","max_iterations","tolerance","include_curves","output_from_x_units","output_to_x_units","acknowledge_extrapolation","peaks"});
    auto op=Field<std::string>(v,"operation","linear");auto it=std::find_if(std::begin(pl::scientificOperationIds),std::end(pl::scientificOperationIds),[&](const char* id){return op==id;});
    if(it==std::end(pl::scientificOperationIds))throw std::invalid_argument("Unknown scientific operation: "+op);s.operation=static_cast<pl::ScientificOperation>(it-std::begin(pl::scientificOperationIds));
    if(v.contains("drawing")){auto d=nb::cast<nb::dict>(v["drawing"]);Keys(d,{"color_rgba","line_style","width_pt","points","extend_left_x_units","extend_right_x_units","level_percent","confidence","prediction","parameter_box","box_x_fraction","box_y_fraction"});auto& a=s.drawing;
        a.color=Field<pl::plot::Color>(d,"color_rgba",a.color);a.style=static_cast<pl::plot::LineStyle>(Field<int>(d,"line_style",0));a.width=Field<float>(d,"width_pt",2);a.points=Field<int>(d,"points",300);a.extendLeft=Field<double>(d,"extend_left_x_units",0);a.extendRight=Field<double>(d,"extend_right_x_units",0);a.level=Field<double>(d,"level_percent",95);a.confidence=Field<bool>(d,"confidence",false);a.prediction=Field<bool>(d,"prediction",false);a.parameterBox=Field<bool>(d,"parameter_box",true);a.boxX=Field<double>(d,"box_x_fraction",.05);a.boxY=Field<double>(d,"box_y_fraction",.95);
    }
    const auto method=Field<std::string>(v,"method","default");
    auto methodIt=std::find_if(std::begin(pl::analysisMethodIds),std::end(pl::analysisMethodIds),[&](const char* id){return method==id;});
    if(methodIt==std::end(pl::analysisMethodIds))throw std::invalid_argument("Unknown analysis method");s.method=static_cast<pl::AnalysisMethod>(methodIt-std::begin(pl::analysisMethodIds));
    s.methodVersion=Field<unsigned>(v,"method_version",2);s.smoothingWindow=Field<int>(v,"window_points",5);s.derivativeOrder=Field<int>(v,"derivative_order",1);
    s.fitAxisScale=Field<bool>(v,"fit_axis_scale",false);s.fitLogX=Field<bool>(v,"fit_log_x",false);s.fitLogY=Field<bool>(v,"fit_log_y",false);s.monotonicBranch=Field<bool>(v,"monotonic_branch",false);s.rowFrom=Field<std::size_t>(v,"row_from",0);s.rowTo=Field<std::size_t>(v,"row_to",0);
    s.logX=Field<bool>(v,"log_x",false);s.logY=Field<bool>(v,"log_y",false);s.difference=Field<bool>(v,"difference",false);s.absoluteArea=Field<bool>(v,"absolute_area",false);
    const auto baseline=Field<std::string>(v,"integral_baseline","none");
    if(baseline!="none" && baseline!="endpoints")throw std::invalid_argument("Unknown integral baseline");s.integralBaseline=baseline=="none"?pl::IntegralBaseline::None:pl::IntegralBaseline::Endpoints;
    s.order=Field<int>(v,"order",4);s.x0=Field<double>(v,"x0_x_units",0);s.taylorModel=static_cast<pl::ScientificOperation>(Field<int>(v,"taylor_model",1));
    if(v.contains("find_x_at_y_y_units") && !v["find_x_at_y_y_units"].is_none())s.findXAtY=nb::cast<double>(v["find_x_at_y_y_units"]);if(v.contains("find_y_at_x_x_units") && !v["find_y_at_x_x_units"].is_none())s.findYAtX=nb::cast<double>(v["find_y_at_x_x_units"]);
    s.autoInitialGuess=Field<bool>(v,"auto_initial_guess",true);s.spectrum=Field<int>(v,"spectrum",0);s.window=Field<int>(v,"window",1);
    s.degree=Field<int>(v,"degree",2);if(s.degree<0 || s.degree>64)throw std::invalid_argument("Invalid polynomial degree");
    s.modelVersion=Field<unsigned>(v,"model_version",1);s.userModelId=Field<std::string>(v,"user_model_id","");
    const auto weights=Field<std::string>(v,"weights","unweighted");
    if(weights=="absolute_sigma")s.weights=pl::WeightSemantics::AbsoluteSigma;else if(weights=="relative_sigma")s.weights=pl::WeightSemantics::RelativeSigma;else if(weights!="unweighted")throw std::invalid_argument("Unknown weight semantics");
    if(v.contains("parameters"))s.parameters=Parameters(nb::cast<nb::list>(v["parameters"]));
    if(v.contains("x_from_x_units") && !v["x_from_x_units"].is_none())s.xFrom=nb::cast<double>(v["x_from_x_units"]);
    if(v.contains("x_to_x_units") && !v["x_to_x_units"].is_none())s.xTo=nb::cast<double>(v["x_to_x_units"]);
    s.targetX=Field<std::vector<double>>(v,"target_x_units",{});
    if(v.contains("output_from_x_units") && !v["output_from_x_units"].is_none())s.outputFrom=nb::cast<double>(v["output_from_x_units"]);
    if(v.contains("output_to_x_units") && !v["output_to_x_units"].is_none())s.outputTo=nb::cast<double>(v["output_to_x_units"]);
    s.acknowledgeExtrapolation=Field<bool>(v,"acknowledge_extrapolation",false);
    if(v.contains("peaks"))for(auto item:nb::cast<nb::list>(v["peaks"])) {
        auto a=nb::cast<nb::dict>(item);Keys(a,{"id","shape"});auto shape=nb::cast<std::string>(a["shape"]);
        auto it=std::find_if(std::begin(pl::peakShapeIds),std::end(pl::peakShapeIds),[&](const char* id){return shape==id;});
        if(it==std::end(pl::peakShapeIds))throw std::invalid_argument("Unknown peak shape");s.peaks.push_back({nb::cast<std::string>(a["id"]),static_cast<pl::PeakShape>(it-std::begin(pl::peakShapeIds))});
    }
    if(v.contains("anchors"))for(auto a:nb::cast<nb::list>(v["anchors"])) {auto anchor=nb::cast<nb::dict>(a);Keys(anchor,{"x_x_units","y_y_units"});s.anchors.emplace_back(nb::cast<double>(anchor["x_x_units"]),nb::cast<double>(anchor["y_y_units"]));}
    s.maxIterations=Field<int>(v,"max_iterations",4000);s.tolerance=Field<double>(v,"tolerance",1e-8);s.includeCurves=Field<bool>(v,"include_curves",true);
    for(const auto& p:s.parameters)if(!std::isfinite(p.start) || !std::isfinite(p.lower) || !std::isfinite(p.upper) || p.lower>p.upper)throw std::invalid_argument("Expected finite parameter values and ordered bounds");
    for(auto a:s.anchors)if(!std::isfinite(a.first) || !std::isfinite(a.second))throw std::invalid_argument("Expected finite physical anchors");
    for(double x:s.targetX)if(!std::isfinite(x))throw std::invalid_argument("Expected finite target X values");return r;
}
nb::dict RecipeDict(const pl::AnalysisRecipe& r) {
    nb::dict d,s,view;d["id"]=r.id;d["name"]=r.name;d["version"]=r.version;d["worksheet_id"]=r.worksheet;d["x_column_id"]=r.xColumn;d["y_column_id"]=r.yColumn;d["sigma_column_id"]=r.sigmaColumn;d["exclude_filtered"]=r.excludeFiltered;d["graph_curve_id"]=r.graphCurve;d["settings_fraction"]=r.settingsFraction;d["destination_folder_id"]=r.destinationFolder;d["publish_curves"]=r.publishCurves;d["combined_fit_report"]=r.combinedFitReport;
    const auto& settings=r.settings;s["operation"]=pl::scientificOperationIds[static_cast<unsigned>(settings.operation)];s["model_version"]=settings.modelVersion;s["degree"]=settings.degree;s["order"]=settings.order;s["x0_x_units"]=settings.x0;s["taylor_model"]=static_cast<int>(settings.taylorModel);s["auto_initial_guess"]=settings.autoInitialGuess;s["find_x_at_y_y_units"]=settings.findXAtY?nb::cast(*settings.findXAtY):nb::none();s["find_y_at_x_x_units"]=settings.findYAtX?nb::cast(*settings.findYAtX):nb::none();s["spectrum"]=settings.spectrum;s["window"]=settings.window;s["user_model_id"]=settings.userModelId;
    s["method"]=pl::analysisMethodIds[static_cast<unsigned>(settings.method)];s["method_version"]=settings.methodVersion;s["window_points"]=settings.smoothingWindow;s["derivative_order"]=settings.derivativeOrder;
    s["fit_axis_scale"]=settings.fitAxisScale;s["fit_log_x"]=settings.fitLogX;s["fit_log_y"]=settings.fitLogY;s["monotonic_branch"]=settings.monotonicBranch;s["row_from"]=settings.rowFrom;s["row_to"]=settings.rowTo;
    s["log_x"]=settings.logX;s["log_y"]=settings.logY;s["difference"]=settings.difference;s["absolute_area"]=settings.absoluteArea;s["integral_baseline"]=settings.integralBaseline==pl::IntegralBaseline::None?"none":"endpoints";
    s["weights"]=settings.weights==pl::WeightSemantics::Unweighted?"unweighted":settings.weights==pl::WeightSemantics::AbsoluteSigma?"absolute_sigma":"relative_sigma";
    auto parameters=ParameterDicts(settings.parameters);nb::list anchors;
    for(const auto& [x,y]:settings.anchors){nb::dict a;a["x_x_units"]=x;a["y_y_units"]=y;anchors.append(a);}s["parameters"]=parameters;s["anchors"]=anchors;
    s["x_from_x_units"]=settings.xFrom?nb::cast(*settings.xFrom):nb::none();s["x_to_x_units"]=settings.xTo?nb::cast(*settings.xTo):nb::none();s["target_x_units"]=nb::cast(settings.targetX);s["max_iterations"]=settings.maxIterations;s["tolerance"]=settings.tolerance;s["include_curves"]=settings.includeCurves;
    s["output_from_x_units"]=settings.outputFrom?nb::cast(*settings.outputFrom):nb::none();s["output_to_x_units"]=settings.outputTo?nb::cast(*settings.outputTo):nb::none();s["acknowledge_extrapolation"]=settings.acknowledgeExtrapolation;
    nb::dict drawing;const auto& a=settings.drawing;drawing["color_rgba"]=nb::cast(a.color);drawing["line_style"]=static_cast<int>(a.style);drawing["width_pt"]=a.width;drawing["points"]=a.points;drawing["extend_left_x_units"]=a.extendLeft;drawing["extend_right_x_units"]=a.extendRight;drawing["level_percent"]=a.level;drawing["confidence"]=a.confidence;drawing["prediction"]=a.prediction;drawing["parameter_box"]=a.parameterBox;drawing["box_x_fraction"]=a.boxX;drawing["box_y_fraction"]=a.boxY;s["drawing"]=drawing;
    nb::list peaks,inputs;for(const auto& peak:settings.peaks){nb::dict a;a["id"]=peak.id;a["shape"]=pl::peakShapeIds[static_cast<unsigned>(peak.shape)];peaks.append(a);}s["peaks"]=peaks;
    for(const auto& input:r.globalInputs){nb::dict a;a["id"]=input.id;a["worksheet_id"]=input.worksheet;a["x_column_id"]=input.xColumn;a["y_column_id"]=input.yColumn;a["sigma_column_id"]=input.sigmaColumn;a["parameters"]=ParameterDicts(input.parameters);inputs.append(a);}d["global_inputs"]=inputs;
    view["show_residuals"]=r.showResiduals;view["auto_preview"]=r.autoPreview;d["settings"]=s;d["view"]=view;return d;
}
const char* Error(pl::AnalysisError e) {static const char* names[]={"none","invalid_input","units","insufficient_points","rank_deficient","nonconvergence","cancelled","model","trust","stale"};return names[static_cast<int>(e)];}
struct PythonAnalysisStatus {
    JobId job_id=0;
    float progress_fraction=0;
    std::string stage, error, message;
    bool exact=true, previous_preview=false;
    nb::list items;
    std::vector<pl::Id> worksheet_ids;
};
nb::object AnalysisStatusObject(const AnalysisStatus& s,bool includeArrays=true) {
    static const char* stages[]={"idle","running","preview_ready","accepted","failed","cancelled","stale"};
    PythonAnalysisStatus status;
    status.job_id=s.job;status.progress_fraction=s.progress;status.stage=stages[static_cast<int>(s.stage)];
    status.exact=s.exact;status.error=Error(s.error);status.message=s.message;
    status.previous_preview=s.preview && s.stage!=AnalysisStage::PreviewReady && s.stage!=AnalysisStage::Accepted;
    auto& items=status.items;
    if(s.preview)for(const auto& item:s.preview->items) {const auto& r=*item.result;nb::dict v;
        v["id"]=item.id;v["recipe_id"]=item.recipeId;v["ok"]=r.ok();v["error"]=Error(r.error);v["message"]=r.message;v["model_id"]=r.modelId;v["model_version"]=r.modelVersion;v["method_id"]=r.methodId;v["method_version"]=r.methodVersion;{pl::AnalysisRecipe recipe;recipe.settings=r.settings;v["settings"]=RecipeDict(recipe)["settings"];}
        v["global_fit"]=r.globalFit;v["r_squared"]=Number(r.rSquared);v["taylor_coefficients"]=Numbers(r.taylorCoefficients);
        v["project_id"]=r.project;v["worksheet_id"]=r.worksheet;v["x_column_id"]=r.xColumn;v["y_column_id"]=r.yColumn;v["sigma_column_id"]=r.sigmaColumn;v["revision"]=r.revision;v["x_units"]=r.xUnits;v["y_units"]=r.yUnits;v["output_units"]=r.outputUnits;
        v["point_count"]=r.x.size();v["peak_count"]=r.peakX.size();v["arrays_included"]=includeArrays;
        if(includeArrays) {
            v["curve_x_x_units"]=Numbers(r.curveX);v["curve_y_y_units"]=Numbers(r.curveY);v["confidence_lower_y_units"]=Numbers(r.confidenceLower);v["confidence_upper_y_units"]=Numbers(r.confidenceUpper);v["prediction_lower_y_units"]=Numbers(r.predictionLower);v["prediction_upper_y_units"]=Numbers(r.predictionUpper);
            v["x_x_units"]=Numbers(r.x);v["fitted_y_units"]=Numbers(r.values);v["observed_y_units"]=Numbers(r.observed);v["residual_y_units"]=Numbers(r.residuals);v["normalized_residual"]=Numbers(r.normalizedResiduals);v["baseline_y_units"]=Numbers(r.baseline);
            v["uncertainty_output_units"]=Numbers(r.uncertainties);
            v["observed_x_units"]= Numbers(r.observedX.empty()?r.x:r.observedX);
            v["covariance_parameter_units_squared"]=Numbers(r.covariance);v["row_ids"]=nb::cast(r.rowIds);
            v["peak_x_x_units"]=Numbers(r.peakX);v["peak_y_y_units"]=Numbers(r.peakY);v["peak_height_y_units"]=Numbers(r.peakHeight);v["peak_fwhm_x_units"]=Numbers(r.peakFwhm);v["peak_row_ids"]=nb::cast(r.peakRowIds);
            nb::list components;for(const auto& c:r.components)components.append(Numbers(c));v["component_y_units"]=components;
        }
        v["parameter_values_parameter_units"]=Numbers(r.parameters);v["standard_errors_parameter_units"]=Numbers(r.standardErrors);v["unscaled_standard_errors_parameter_units"]=Numbers(r.unscaledStandardErrors);nb::list definitions;
        static constexpr const char* estimates[]={"available","fixed","active_bound","rank_deficient","insufficient_degrees_of_freedom","unavailable"};v["error_estimate"]=estimates[static_cast<int>(r.errorEstimate)];
        for(const auto& p:r.parameterDefinitions){nb::dict a;a["name"]=p.name;a["units"]=p.units;a["shared"]=p.shared;definitions.append(a);}v["parameters"]=definitions;
        v["find_x_x_units"]=r.foundX.value?Number(*r.foundX.value):nb::none();v["find_y_y_units"]=r.foundY.value?Number(*r.foundY.value):nb::none();v["find_x_status"]=r.foundX.message;v["find_y_status"]=r.foundY.message;
        v["fit_label"]=pl::linearFitLabel(r);v["x_intercept_fit_x_units"]=pl::linearXIntercept(r)?Number(*pl::linearXIntercept(r)):nb::none();v["skipped_points"]=r.skippedPoints;v["used_points"]=r.usedPoints;v["excluded_points"]=r.excludedPoints;v["objective"]=Number(r.objective);v["degrees_of_freedom"]=r.degreesOfFreedom;items.append(v);
    }
    status.worksheet_ids=s.outputWorksheets;return nb::cast(std::move(status));
}
void CheckJob(PlotWorkflow& w,JobId job) {if(!job || w.analysis.Status().job!=job)throw std::invalid_argument("Unknown or replaced analysis job ID");}
pl::UserAnalysisModel UserModel(const nb::dict& d,nb::object callback,Document& doc) {
    pl::UserAnalysisModel m;if(callback.is_none())return m;
    if(!doc.PythonTrusted())throw pl::AnalysisException(pl::AnalysisError::Trust,"Trust this project before executing a user model");
    auto v=nb::cast<nb::dict>(d["user_model"]);m.id=nb::cast<std::string>(v["id"]);m.version=nb::cast<unsigned>(v["version"]);m.xUnits=nb::cast<std::string>(v["x_units"]);m.yUnits=nb::cast<std::string>(v["y_units"]);m.parameterNames=nb::cast<std::vector<std::string>>(v["parameter_names"]);
    auto owner=std::shared_ptr<nb::object>(new nb::object(std::move(callback)),[](nb::object* p){nb::gil_scoped_acquire gil;delete p;});
    m.evaluate=[owner,grids=std::vector<std::shared_ptr<const std::vector<double>>>{}](std::span<const double> x,std::span<const double> parameters,std::span<double> output) mutable {
        nb::gil_scoped_acquire gil;
        try {
            // A job owns its callable copy; retained Python arrays share one immutable copy per input grid.
            auto found=std::find_if(grids.begin(),grids.end(),[&](const auto& grid){return grid->size()==x.size() && std::equal(x.begin(),x.end(),grid->begin());});
            auto values=found==grids.end()?std::make_shared<const std::vector<double>>(x.begin(),x.end()):*found;
            if(found==grids.end())grids.push_back(values);
            auto capsule=nb::capsule(new std::shared_ptr<const std::vector<double>>(values),[](void* p) noexcept{delete static_cast<std::shared_ptr<const std::vector<double>>*>(p);});
            auto xx=nb::cast(nb::ndarray<nb::numpy,const double>(values->data(),{values->size()},capsule));
            auto args=nb::cast(std::vector<double>(parameters.begin(),parameters.end()));
            auto result=nb::module_::import_("sst_plotlab.analysis").attr("evaluate_model")(*owner,xx,args);
            auto array=nb::cast<nb::ndarray<nb::numpy,const double,nb::c_contig>>(result);
            if(array.ndim()!=1 || array.size()!=output.size())throw std::invalid_argument("User model returned the wrong shape");std::copy_n(array.data(),output.size(),output.begin());
        }catch(const nb::python_error& e){throw std::runtime_error(e.what());}
    };return m;
}
pl::MapPlotRequest MapRequest(const nb::dict& d) {
    Keys(d,{"worksheet_id","x_column_id","y_column_id","z_column_id","grid_columns","name","log_color","nonpositive","contour_levels_z_units","contour_labels","colormap","color_range_z_units","mask","kind"});
    pl::MapPlotRequest r;r.worksheet=nb::cast<pl::Id>(d["worksheet_id"]);r.x=nb::cast<pl::Id>(d["x_column_id"]);r.y=nb::cast<pl::Id>(d["y_column_id"]);r.z=nb::cast<pl::Id>(d["z_column_id"]);r.gridColumns=nb::cast<std::size_t>(d["grid_columns"]);r.name=Field<std::string>(d,"name","Map");
    const auto kind=Field<std::string>(d,"kind","heatmap");if(kind=="surface")r.kind=plot::SeriesKind::Surface;else if(kind=="scatter3d")r.kind=plot::SeriesKind::Scatter3D;else if(kind=="line3d")r.kind=plot::SeriesKind::Line3D;else if(kind!="heatmap")throw std::invalid_argument("Expected heatmap/surface/scatter3d/line3d");
    r.mask=Field<std::vector<unsigned char>>(d,"mask",{});r.spec.z.scale=Field<bool>(d,"log_color",false)?plot::AxisScale::Log10:plot::AxisScale::Linear;r.spec.colorScale=true;
    auto policy=Field<std::string>(d,"nonpositive","mask");if(policy!="mask" && policy!="error")throw std::invalid_argument("Expected nonpositive policy mask/error");r.spec.nonpositiveColor=policy=="error"?plot::NonpositiveColorPolicy::Error:plot::NonpositiveColorPolicy::Mask;
    r.spec.contours.levels=Field<std::vector<double>>(d,"contour_levels_z_units",{});r.spec.contours.labels=Field<bool>(d,"contour_labels",true);r.spec.colormap=Field<std::string>(d,"colormap","Viridis");
    if(d.contains("color_range_z_units")) {auto range=nb::cast<std::vector<double>>(d["color_range_z_units"]);if(range.size()!=2)throw std::invalid_argument("Expected two physical Z bounds");r.spec.colorRange=std::array<double,2>{range[0],range[1]};}return r;
}
nb::dict BatchStatusDict(const BatchPlotStatus& s) {
    nb::dict d;d["running"]=s.running;d["cancelled"]=s.cancelled;d["next"]=s.next;d["graph_ids"]=nb::cast(s.graphs);d["errors"]=nb::cast(s.errors);
    static const char* stages[]={"pending","creating","exporting","completed","failed","cancelled"};nb::list items;
    for(const auto& item:s.items) {nb::dict i;i["worksheet_id"]=item.worksheet;i["graph_id"]=item.graph;i["name"]=item.name;i["destination"]=Path(item.destination).Utf8();i["stage"]=stages[static_cast<int>(item.stage)];i["message"]=item.message;items.append(i);}
    d["items"]=items;return d;
}
}
pl::UserAnalysisModel LoadUserAnalysisModel(Document& doc,const std::filesystem::path& path,pl::AnalysisRecipe& recipe) {
    if(!doc.PythonTrusted())throw pl::AnalysisException(pl::AnalysisError::Trust,"Trust this project before loading a Python model");
    nb::gil_scoped_acquire gil;
    try {
        const auto loaded=nb::cast<nb::tuple>(nb::module_::import_("sst_plotlab.analysis").attr("_load_model_file")(Path(path).Utf8()));
        nb::dict request,settings;request["user_model"]=loaded[0];request["id"]=recipe.id;request["worksheet_id"]=recipe.worksheet;request["x_column_id"]=recipe.xColumn;request["y_column_id"]=recipe.yColumn;
        settings["operation"]="user";settings["parameters"]=loaded[2];request["settings"]=settings;
        auto parameters=Recipe(request).settings.parameters;auto model=UserModel(request,nb::borrow<nb::object>(loaded[1]),doc);
        if(parameters.size()!=model.parameterNames.size())throw std::invalid_argument("Model parameter definitions must match its named parameters");
        for(std::size_t i=0;i<parameters.size();++i)if(parameters[i].name!=model.parameterNames[i])throw std::invalid_argument("Model parameter names must match in order");
        recipe.settings.operation=pl::ScientificOperation::UserFit;recipe.settings.userModelId=model.id;recipe.settings.modelVersion=model.version;recipe.settings.parameters=std::move(parameters);return model;
    }catch(const nb::python_error& e){throw std::runtime_error(e.what());}
}
// Batch Processing edge: typed BatchTemplate in, summary rows out; same command/job/publication as the dialog.
pl::BatchTemplate BatchTemplateFrom(const nb::dict& d) {
    Keys(d,{"name","import","x","y","sigma","metadata","analysis","files"});
    pl::BatchTemplate t;t.name=Field<std::string>(d,"name","Batch");t.x=nb::cast<std::string>(d["x"]);t.y=nb::cast<std::string>(d["y"]);t.sigma=Field<std::string>(d,"sigma","");
    if(d.contains("import"))t.import=ImportRecipeFrom(nb::cast<nb::dict>(d["import"]));
    if(d.contains("metadata"))t.metadata=nb::cast<std::vector<std::string>>(d["metadata"]);
    if(d.contains("analysis")){nb::dict recipe;recipe["worksheet_id"]=0;recipe["x_column_id"]=0;recipe["y_column_id"]=0;recipe["settings"]=d["analysis"];t.analysis=Recipe(recipe).settings;}
    return t;
}
nb::object BatchStatusObject(const BatchAnalysisStatus& s) {
    nb::dict out;out["stage"]=batchStageNames[static_cast<unsigned>(s.stage)];out["message"]=s.message;out["workbook_id"]=s.workbook;
    out["analysed"]=s.analysed;out["reused"]=s.reused;out["failed"]=s.failed;nb::list rows;
    if(s.summary)for(const auto& r:s.summary->rows) {
        nb::dict row,parameters,errors,metadata;row["path"]=r.path;row["status"]=pl::batchStatusNames[static_cast<unsigned>(r.status)];row["message"]=r.message;
        for(std::size_t j=0;j<r.parameterDefinitions.size() && j<r.parameters.size();++j){parameters[r.parameterDefinitions[j].name.c_str()]=Number(r.parameters[j]);errors[r.parameterDefinitions[j].name.c_str()]=j<r.standardErrors.size()?Number(r.standardErrors[j]):nb::none();}
        for(const auto& m:r.metadata)metadata[m.name.c_str()]=m.value?std::visit([](const auto& v){return nb::cast(v);},*m.value):nb::none();
        row["parameters"]=parameters;row["standard_errors"]=errors;row["metadata"]=metadata;row["r_squared"]=Number(r.rSquared);row["points"]=r.points;rows.append(row);
    }
    out["rows"]=rows;return out;
}
nb::object TemplateStatusObject(const SnapshotJobStatus& s) {
    nb::dict out;out["stage"]=snapshotStageNames[static_cast<unsigned>(s.stage)];out["message"]=s.message;nb::list files;
    for(const auto& r:s.files) {
        nb::dict row;nb::list steps;row["path"]=r.path;row["status"]=pl::replayStatusNames[static_cast<unsigned>(r.status)];row["message"]=r.message;
        row["workbook_id"]=r.workbook;row["sheet_ids"]=r.sheets;row["report_ids"]=r.reports;row["graph_ids"]=r.graphs;
        for(const auto& step:r.preflight.steps){nb::dict item;item["step"]=step.step;item["expected"]=step.expected;item["actual"]=step.actual;item["blocked"]=step.blocked;steps.append(item);}
        row["preflight"]=steps;files.append(row);
    }
    out["files"]=files;return out;
}
void BindPlotWorkflow(nb::module_& module,nb::class_<Document>& cls) {
    nb::class_<pl::SnapshotSeries>(module,"BatchPreviewSeries")
        .def_ro("plot_id",&pl::SnapshotSeries::plot).def_ro("label",&pl::SnapshotSeries::label)
        .def_prop_ro("x",[](nb::handle owner){const auto& values=nb::cast<const pl::SnapshotSeries&>(owner).x;return nb::ndarray<nb::numpy,const double>(values.data(),{values.size()},owner);})
        .def_prop_ro("y",[](nb::handle owner){const auto& values=nb::cast<const pl::SnapshotSeries&>(owner).y;return nb::ndarray<nb::numpy,const double>(values.data(),{values.size()},owner);})
        .def_prop_ro("z",[](nb::handle owner){const auto& values=nb::cast<const pl::SnapshotSeries&>(owner).z;return nb::ndarray<nb::numpy,const double>(values.data(),{values.size()},owner);});
    nb::class_<pl::GraphSnapshot>(module,"BatchPreview")
        .def_ro("graph_id",&pl::GraphSnapshot::graph).def_ro("width_mm",&pl::GraphSnapshot::widthMm).def_ro("height_mm",&pl::GraphSnapshot::heightMm)
        .def_prop_ro("x_unit",[](const pl::GraphSnapshot& s){return s.spec.x.unit;}).def_prop_ro("y_unit",[](const pl::GraphSnapshot& s){return s.spec.y.unit;})
        .def_prop_ro("series",[](nb::handle owner){nb::list out;for(const auto& series:nb::cast<const pl::GraphSnapshot&>(owner).series)out.append(nb::cast(&series,nb::rv_policy::reference_internal,owner));return out;})
        .def_prop_ro("layers",[](const pl::GraphSnapshot& s){return s.layers;});
    nb::enum_<pl::TemplateIssueCode>(module,"TemplateIssueCode")
        .value("Missing",pl::TemplateIssueCode::Missing).value("Ambiguous",pl::TemplateIssueCode::Ambiguous)
        .value("InvalidBinding",pl::TemplateIssueCode::InvalidBinding).value("Collision",pl::TemplateIssueCode::Collision).value("InvalidDestination",pl::TemplateIssueCode::InvalidDestination);
    nb::class_<pl::TemplateIssue>(module,"TemplateIssue").def_ro("code",&pl::TemplateIssue::code).def_ro("key",&pl::TemplateIssue::key).def_ro("message",&pl::TemplateIssue::message).def_ro("required",&pl::TemplateIssue::required);
    nb::class_<pl::TemplateMapping>(module,"TemplateMapping").def_ro("columns",&pl::TemplateMapping::columns).def_ro("issues",&pl::TemplateMapping::issues).def_prop_ro("valid",&pl::TemplateMapping::valid);
    nb::class_<pl::BatchPlotOptions>(module,"BatchPlotOptions").def(nb::init<>())
        .def_rw("group_tag",&pl::BatchPlotOptions::groupTag).def_rw("order_tag",&pl::BatchPlotOptions::orderTag)
        .def_rw("export_files",&pl::BatchPlotOptions::exportFiles).def_rw("name_pattern",&pl::BatchPlotOptions::namePattern)
        .def_rw("format",&pl::BatchPlotOptions::format).def_rw("size_mm",&pl::BatchPlotOptions::sizeMm)
        .def_prop_rw("output_directory",[](const pl::BatchPlotOptions& o){return Path(o.outputDirectory).Utf8();},[](pl::BatchPlotOptions& o,const std::string& path){o.outputDirectory=std::filesystem::u8path(path);});
    nb::class_<pl::BatchPlotInput>(module,"BatchPlotInput").def(nb::init<>()).def_rw("worksheet_id",&pl::BatchPlotInput::worksheet).def_rw("bindings",&pl::BatchPlotInput::bindings)
        .def_prop_rw("destination",[](const pl::BatchPlotInput& i){return Path(i.destination).Utf8();},[](pl::BatchPlotInput& i,const std::string& path){i.destination=std::filesystem::u8path(path);});
    nb::class_<pl::BatchPlotMember>(module,"BatchPlotMember").def_ro("worksheet_id",&pl::BatchPlotMember::worksheet).def_ro("mapping",&pl::BatchPlotMember::mapping);
    nb::class_<pl::BatchPlotItem>(module,"BatchPlotItem").def_ro("worksheet_id",&pl::BatchPlotItem::worksheet).def_ro("graph_name",&pl::BatchPlotItem::graphName)
        .def_ro("group_value",&pl::BatchPlotItem::groupValue).def_ro("mapping",&pl::BatchPlotItem::mapping).def_ro("members",&pl::BatchPlotItem::members)
        .def_prop_ro("destination",[](const pl::BatchPlotItem& i){return Path(i.destination).Utf8();});
    nb::class_<pl::BatchPlotPlan>(module,"BatchPlotPlan").def_ro("items",&pl::BatchPlotPlan::items).def_ro("source_project_id",&pl::BatchPlotPlan::sourceProject)
        .def_ro("format",&pl::BatchPlotPlan::format).def_ro("source_revision",&pl::BatchPlotPlan::sourceRevision).def_prop_ro("valid",&pl::BatchPlotPlan::valid);
    nb::enum_<BatchItemStage>(module,"BatchItemStage").value("Pending",BatchItemStage::Pending).value("Creating",BatchItemStage::Creating).value("Exporting",BatchItemStage::Exporting)
        .value("Completed",BatchItemStage::Completed).value("Failed",BatchItemStage::Failed).value("Cancelled",BatchItemStage::Cancelled);
    nb::class_<BatchItemStatus>(module,"BatchItemStatus").def_ro("worksheet_id",&BatchItemStatus::worksheet).def_ro("graph_id",&BatchItemStatus::graph)
        .def_ro("name",&BatchItemStatus::name).def_ro("message",&BatchItemStatus::message).def_ro("stage",&BatchItemStatus::stage);
    nb::class_<BatchPlotStatus>(module,"BatchPlotStatus").def_ro("running",&BatchPlotStatus::running).def_ro("cancelled",&BatchPlotStatus::cancelled)
        .def_ro("graph_ids",&BatchPlotStatus::graphs).def_ro("errors",&BatchPlotStatus::errors).def_ro("items",&BatchPlotStatus::items);
    cls.def("template_batch_plan",[](Document& d,const std::string& file,const std::vector<pl::BatchPlotInput>& inputs,const pl::BatchPlotOptions& options){
        return pl::planBatchPlots(*d.project,std::make_shared<const pl::GraphTemplate>(pl::loadGraphTemplate(std::filesystem::u8path(file))),inputs,options);
    },nb::arg("template_file"),nb::arg("inputs"),nb::arg("options"))
    .def("template_batch_run",[](Document& d,const pl::BatchPlotPlan& plan,bool wait){
        auto& workflow=d.Workflow();workflow.StartBatch(plan,plan.format,SST_PLOTLAB_PYTHON_ROOT);if(wait){nb::gil_scoped_release release;workflow.WaitBatch();}return workflow.PollBatch();
    },nb::arg("plan"),nb::arg("wait")=true)
    .def("template_batch_poll",[](Document& d){return d.Workflow().PollBatch();})
    .def("template_batch_plan_preview",[](Document& d,const pl::BatchPlotPlan& plan,std::size_t item){const auto preview=PreviewBatchPlot(*d.project,plan,item);return PublicationSnapshot(*preview.project,preview.graph);},nb::arg("plan"),nb::arg("item")=0)
    .def("apply_graph_style",[](Document& d,pl::Id source,const std::vector<pl::Id>& graphs){d.Execute(pl::pasteFormat(*d.project,pl::getFormat(*d.project,source),graphs,plot::FormatScope::All));});
    nb::class_<PythonAnalysisStatus>(module,"AnalysisStatus")
        .def_ro("job_id",&PythonAnalysisStatus::job_id)
        .def_ro("progress_fraction",&PythonAnalysisStatus::progress_fraction)
        .def_ro("stage",&PythonAnalysisStatus::stage)
        .def_ro("exact",&PythonAnalysisStatus::exact)
        .def_ro("error",&PythonAnalysisStatus::error)
        .def_ro("message",&PythonAnalysisStatus::message)
        .def_ro("previous_preview",&PythonAnalysisStatus::previous_preview)
        .def_ro("items",&PythonAnalysisStatus::items)
        .def_ro("worksheet_ids",&PythonAnalysisStatus::worksheet_ids);
    cls.def("graph_ranges",[](Document& d,pl::Id layer){return Respond([&]()->nb::object {
        nb::list out;for(const auto& r:std::get<pl::Layer>(d.project->object(layer).data).ranges){nb::dict v;v["range_id"]=r.id;v["name"]=r.name;v["x_range_x_units"]=nb::make_tuple(r.lower,r.upper);v["curve_ids"]=nb::cast(r.curves);v["row_from"]=r.rowFrom;v["row_to"]=r.rowTo;v["visible"]=r.visible;v["quick_fit"]=r.linearFit.has_value();v["axis_scale"]=r.linearFit && r.linearFit->axisScale;v["log_x"]=r.linearFit && r.linearFit->logX;v["log_y"]=r.linearFit && r.linearFit->logY;
            if(r.linearFit){const auto& fit=*r.linearFit;v["operation"]=pl::scientificOperationIds[static_cast<unsigned>(fit.operation)];v["degree"]=fit.degree;v["auto_initial_guess"]=fit.autoInitialGuess;v["combined_report"]=fit.combinedReport;v["parameters"]=ParameterDicts(fit.parameters);v["user_model_id"]=fit.userModelId;v["model_version"]=fit.modelVersion;v["find_x_at_y_y_units"]=fit.findXAtY?nb::cast(*fit.findXAtY):nb::none();v["find_y_at_x_x_units"]=fit.findYAtX?nb::cast(*fit.findYAtX):nb::none();}out.append(v);}return out;
    });})
    .def("set_graph_range",[](Document& d,pl::Id layer,nb::dict request){return Respond([&]()->nb::object {
        Keys(request,{"range_id","name","x_range_x_units","curve_ids","row_from","row_to","visible","quick_fit","axis_scale","log_x","log_y","operation","degree","auto_initial_guess","combined_report","parameters","user_model_id","model_version","find_x_at_y_y_units","find_y_at_x_x_units"});
        pl::GraphRange r;r.id=Field<pl::Id>(request,"range_id",0);
        const auto& ranges=std::get<pl::Layer>(d.project->object(layer).data).ranges;
        if(auto it=std::find_if(ranges.begin(),ranges.end(),[&](const auto& a){return a.id==r.id;});it!=ranges.end())r=*it;
        if(!r.id)r.id=d.project->reserveId();
        r.name=Field<std::string>(request,"name",r.name);auto bounds=Field<std::array<double,2>>(request,"x_range_x_units",{r.lower,r.upper});r.lower=bounds[0];r.upper=bounds[1];r.curves=Field<std::vector<pl::Id>>(request,"curve_ids",r.curves);r.rowFrom=Field<std::size_t>(request,"row_from",r.rowFrom);r.rowTo=Field<std::size_t>(request,"row_to",r.rowTo);r.visible=Field<bool>(request,"visible",r.visible);
        if(Field<bool>(request,"quick_fit",r.linearFit.has_value())){auto fit=r.linearFit.value_or(pl::RangeLinearFit{});if(request.contains("axis_scale") && !request.contains("log_x") && !request.contains("log_y")){auto captured=pl::captureRangeFit(std::get<pl::Layer>(d.project->object(layer).data).spec,nb::cast<bool>(request["axis_scale"]));fit.axisScale=captured.axisScale;fit.logX=captured.logX;fit.logY=captured.logY;}
            fit.axisScale=Field<bool>(request,"axis_scale",fit.axisScale);fit.logX=Field<bool>(request,"log_x",fit.logX);fit.logY=Field<bool>(request,"log_y",fit.logY);
            if(request.contains("operation")){const auto op=nb::cast<std::string>(request["operation"]);auto it=std::find_if(std::begin(pl::scientificOperationIds),std::end(pl::scientificOperationIds),[&](const char* id){return op==id;});if(it==std::end(pl::scientificOperationIds) || !pl::isAnalysisFit(static_cast<pl::ScientificOperation>(it-std::begin(pl::scientificOperationIds))))throw std::invalid_argument("Choose a fit function");fit.operation=static_cast<pl::ScientificOperation>(it-std::begin(pl::scientificOperationIds));if(!request.contains("parameters"))fit.parameters.clear();}
            fit.degree=Field<int>(request,"degree",fit.degree);fit.autoInitialGuess=Field<bool>(request,"auto_initial_guess",fit.autoInitialGuess);fit.combinedReport=Field<bool>(request,"combined_report",fit.combinedReport);fit.userModelId=Field<std::string>(request,"user_model_id",fit.userModelId);fit.modelVersion=Field<unsigned>(request,"model_version",fit.modelVersion);
            if(request.contains("parameters"))fit.parameters=Parameters(nb::cast<nb::list>(request["parameters"]));
            if(request.contains("find_x_at_y_y_units"))fit.findXAtY=request["find_x_at_y_y_units"].is_none()?std::nullopt:std::optional(nb::cast<double>(request["find_x_at_y_y_units"]));if(request.contains("find_y_at_x_x_units"))fit.findYAtX=request["find_y_at_x_x_units"].is_none()?std::nullopt:std::optional(nb::cast<double>(request["find_y_at_x_x_units"]));r.linearFit=std::move(fit);}else r.linearFit.reset();
        d.Workflow().SetRange(layer,r);nb::dict result;result["range_id"]=r.id;return result;
    });})
    .def("remove_graph_range",[](Document& d,pl::Id layer,pl::Id range){return Respond([&]()->nb::object {d.Execute(pl::removeGraphRange(*d.project,layer,range));return nb::dict();});})
    .def("quick_fit_range",[](Document& d,pl::Id layer,pl::Id range,bool save,bool wait,nb::object descriptor,nb::object callback){return Respond([&]()->nb::object {
        auto& w=d.Workflow();if(!callback.is_none()){if(descriptor.is_none())throw std::invalid_argument("A named model descriptor is required");nb::dict request;request["user_model"]=descriptor;w.panel.userModel=UserModel(request,std::move(callback),d);}w.RunRange(layer,range,save);if(wait){nb::gil_scoped_release release;w.RangeAnalysis(range).Wait();}w.PollRange();return AnalysisStatusObject(w.RangeAnalysis(range).Status(),true);
    });},nb::arg("layer_id"),nb::arg("range_id"),nb::arg("save")=false,nb::arg("wait")=true,nb::arg("user_model")=nb::none(),nb::arg("model_callable")=nb::none());
    cls.def("analysis_load_model",[](Document& d,const std::string& path){return Respond([&]()->nb::object{auto& w=d.Workflow();auto recipe=w.panel.Recipe();auto model=LoadUserAnalysisModel(d,std::filesystem::u8path(path),recipe);w.panel.SetRecipe(recipe);w.panel.userModel=std::move(model);d.workflowDirty=true;return RecipeDict(recipe);});});
    cls.def_prop_ro("analysis_recipes",[](Document& d){nb::list out;for(const auto& [id,recipe]:d.workflowState.acceptedRecipes){nb::dict item;item["output_id"]=id;if(d.project->objects().contains(id) && std::holds_alternative<pl::Column>(d.project->object(id).data))item["column_id"]=id;else item["workbook_id"]=id;item["recipe"]=RecipeDict(*recipe);out.append(item);}return out;});
    cls.def("analysis_submit",[](Document& d,nb::dict request,nb::object callback,bool preview) {return Respond([&]()->nb::object {
        auto model=UserModel(request,std::move(callback),d);auto& w=d.Workflow();if(!model.evaluate)model=w.panel.userModel;JobId id;
        if(request.contains("items")) {std::vector<std::pair<std::string,pl::AnalysisRecipe>> items;for(auto v:nb::cast<nb::list>(request["items"])) {auto item=nb::cast<nb::dict>(v);items.emplace_back(nb::cast<std::string>(item["id"]),Recipe(nb::cast<nb::dict>(item["recipe"])));}id=w.analysis.SubmitBatch(std::move(items),std::move(model),preview);}
        else {auto recipe=Recipe(request);w.panel.SetRecipe(recipe);d.workflowDirty=true;w.panel.userModel=model;id=w.analysis.Submit(std::move(recipe),std::move(model),preview);}
        nb::dict result;result["job_id"]=id;return result;
    });},nb::arg("request"),nb::arg("model_callable")=nb::none(),nb::arg("preview")=false)
    .def("analysis_status",[](Document& d,JobId id,bool arrays){return Respond([&]()->nb::object {auto& w=d.Workflow();CheckJob(w,id);return AnalysisStatusObject(w.analysis.Poll(),arrays);});},nb::arg("job_id"),nb::arg("include_arrays")=false)
    .def("analysis_wait",[](Document& d,JobId id,bool arrays){return Respond([&]()->nb::object {auto& w=d.Workflow();CheckJob(w,id);{nb::gil_scoped_release release;w.analysis.Wait();}const auto& s=w.analysis.Status();return AnalysisStatusObject(s,arrays && (s.stage==AnalysisStage::PreviewReady || s.stage==AnalysisStage::Accepted));});},nb::arg("job_id"),nb::arg("include_arrays")=true)
    .def("analysis_cancel",[](Document& d,JobId id){return Respond([&]()->nb::object {auto& w=d.Workflow();CheckJob(w,id);w.analysis.Cancel();return AnalysisStatusObject(w.analysis.Status(),false);});})
    .def("analysis_accept",[](Document& d,JobId id,pl::Id folder){return Respond([&]()->nb::object {auto& w=d.Workflow();CheckJob(w,id);w.analysis.Accept(folder);return AnalysisStatusObject(w.analysis.Status(),false);});},nb::arg("job_id"),nb::arg("folder_id")=0)
    .def("batch_run",[](Document& d,nb::dict request){return Respond([&]()->nb::object {
        auto t=BatchTemplateFrom(request);std::vector<std::filesystem::path> files;for(const auto& f:nb::cast<std::vector<std::string>>(request["files"]))files.push_back(std::filesystem::u8path(f));
        auto& w=d.Workflow();w.batchAnalysis.Submit(std::move(t),std::move(files));{nb::gil_scoped_release release;w.batchAnalysis.Wait();}
        const auto& s=w.batchAnalysis.Status();if(s.stage!=BatchStage::Published)throw std::runtime_error(s.message);return BatchStatusObject(s);
    });},nb::arg("request"))
    // Analysis template (plreimp4): capture a sheet's chain to a file; apply a file to new data files (same job as the GUI).
    .def("analysis_template_save",[](Document& d,pl::Id sheet,const std::string& file,const std::string& name,const std::vector<pl::Id>& graphs){return Respond([&]()->nb::object {
        const auto t=CaptureSheetTemplate(d,sheet,name,graphs);pl::saveAnalysisTemplateFile(t,std::filesystem::u8path(file));
        nb::dict out;out["name"]=t.name;out["columns"]=t.columns.size();out["formulas"]=t.formulas.size();out["fits"]=t.fits.size();out["graphs"]=t.graphs.size();return out;
    });},nb::arg("sheet_id"),nb::arg("path"),nb::arg("name"),nb::arg("graph_ids")=std::vector<pl::Id>{})
    .def("analysis_template_apply",[](Document& d,const std::string& file,const std::vector<std::string>& paths,pl::Id folder){return Respond([&]()->nb::object {
        auto t=std::make_shared<const pl::AnalysisTemplate>(pl::loadAnalysisTemplateFile(std::filesystem::u8path(file)));
        std::vector<std::filesystem::path> files;for(const auto& f:paths)files.push_back(std::filesystem::u8path(f));
        auto& jobs=d.Workflow().templateJobs;jobs.ReplayTemplate(std::move(t),std::move(files),folder);{nb::gil_scoped_release release;jobs.Wait();}
        const auto& s=jobs.Status();if(s.stage!=SnapshotStage::Published)throw std::runtime_error(s.message);return TemplateStatusObject(s);
    });},nb::arg("path"),nb::arg("files"),nb::arg("folder_id")=0)
    .def("batch_cancel",[](Document& d){return Respond([&]()->nb::object {d.Workflow().batchAnalysis.Cancel();return BatchStatusObject(d.Workflow().batchAnalysis.Status());});})
    .def("create_map",[](Document& d,nb::dict request){return Respond([&]()->nb::object {nb::dict r;r["graph_id"]=d.Workflow().CreateMap(MapRequest(request));return r;});})
    .def("create_layer",[](Document& d,pl::Id graph,nb::dict request){return Respond([&]()->nb::object {
        Keys(request,{"name","frame_page_fraction","copy_layer_id"});auto& p=*d.project;const auto before=p.children(graph);
        const auto frame=Field<std::array<double,4>>(request,"frame_page_fraction",{0,0,1,1});const auto source=Field<pl::Id>(request,"copy_layer_id",0);const auto name=Field<std::string>(request,"name","Layer");
        if(source){if(p.object(source).parent!=graph)throw std::invalid_argument("Copy source must belong to this graph");d.Execute(pl::duplicateLayer(p,source,name,frame,&d.graphViews));}
        else {pl::Layer l;l.spec=std::get<pl::Layer>(p.object(before.front()).data).spec;l.spec.bounds.reset();l.spec.autoFit=plot::AutoFit::Once;l.frame=frame;d.Execute(pl::createLayer(p,graph,name,std::move(l)));}
        nb::dict result;for(auto key:p.children(graph))if(std::find(before.begin(),before.end(),key)==before.end())result["layer_id"]=key;return result;
    });})
    .def("edit_layer",[](Document& d,pl::Id layer,nb::dict request){return Respond([&]()->nb::object {
        Keys(request,{"frame_page_fraction","shared_x_layer_id","shared_y_layer_id","active"});auto l=std::get<pl::Layer>(d.project->object(layer).data);
        l.frame=Field<std::array<double,4>>(request,"frame_page_fraction",l.frame);l.sharedX=Field<pl::Id>(request,"shared_x_layer_id",l.sharedX);l.sharedY=Field<pl::Id>(request,"shared_y_layer_id",l.sharedY);l.active=Field<bool>(request,"active",l.active);
        d.Execute(pl::editLayer(*d.project,layer,std::move(l)));return nb::dict();
    });})
    .def("arrange_layers",[](Document& d,pl::Id graph,unsigned columns,bool x,bool y){return Respond([&]()->nb::object {d.ArrangeLayers(graph,columns,x,y);return nb::dict();});},nb::arg("graph_id"),nb::arg("columns"),nb::arg("shared_x")=false,nb::arg("shared_y")=false)
    .def("import_image",[](Document& d,const std::string& file,nb::dict calibration){return Respond([&]()->nb::object {
        Keys(calibration,{"first_x_x_units","first_y_y_units","step_x_x_units","step_y_y_units","x_units","y_units","z_units"});
        pl::ImageGrid grid;grid.firstX=nb::cast<double>(calibration["first_x_x_units"]);grid.firstY=nb::cast<double>(calibration["first_y_y_units"]);grid.stepX=nb::cast<double>(calibration["step_x_x_units"]);grid.stepY=nb::cast<double>(calibration["step_y_y_units"]);grid.xUnit=nb::cast<std::string>(calibration["x_units"]);grid.yUnit=nb::cast<std::string>(calibration["y_units"]);grid.zUnit=nb::cast<std::string>(calibration["z_units"]);
        nb::dict r;r["graph_id"]=d.Workflow().CreateImage(LoadIntensityImage(std::filesystem::u8path(file),std::move(grid)));return r;
    });})
    .def("save_graph_template",[](Document& d,pl::Id graph,const std::string& file){return Respond([&]()->nb::object {pl::saveGraphTemplate(pl::captureGraphTemplate(*d.project,graph),std::filesystem::u8path(file));return nb::dict();});})
    .def("template_batch",[](Document& d,const std::string& file,nb::list inputs,const std::string& format,bool wait,nb::dict options){return Respond([&]()->nb::object {
        Keys(options,{"name_pattern","output_directory","width_mm","height_mm","preflight_only","group_tag","order_tag","export_files"});
        pl::BatchPlotOptions settings;settings.namePattern=Field<std::string>(options,"name_pattern","");settings.outputDirectory=std::filesystem::u8path(Field<std::string>(options,"output_directory",""));settings.format=format;
        settings.groupTag=Field<std::string>(options,"group_tag","");settings.orderTag=Field<std::string>(options,"order_tag","");settings.exportFiles=Field<bool>(options,"export_files",true);
        if(options.contains("width_mm")!=options.contains("height_mm"))throw std::invalid_argument("Specify both width_mm and height_mm");
        if(options.contains("width_mm"))settings.sizeMm=std::array<double,2>{nb::cast<double>(options["width_mm"]),nb::cast<double>(options["height_mm"])};
        auto t=std::make_shared<const pl::GraphTemplate>(pl::loadGraphTemplate(std::filesystem::u8path(file)));std::vector<pl::BatchPlotInput> batch;
        for(auto value:inputs){auto v=nb::cast<nb::dict>(value);batch.push_back({nb::cast<pl::Id>(v["worksheet_id"]),std::filesystem::u8path(Field<std::string>(v,"destination","")),Field<std::map<std::string,pl::Id>>(v,"bindings",{})});}
        auto plan=pl::planBatchPlots(*d.project,std::move(t),batch,settings);nb::list items;
        for(const auto& item:plan.items) {nb::dict i;i["worksheet_id"]=item.worksheet;i["graph_name"]=item.graphName;i["destination"]=Path(item.destination).Utf8();i["bindings"]=nb::cast(item.mapping.columns);nb::list issues;for(const auto& issue:item.mapping.issues)issues.append(issue.message);i["issues"]=issues;items.append(i);}
        nb::dict result;result["valid"]=plan.valid();result["items"]=items;
        if(plan.valid() && !Field<bool>(options,"preflight_only",false)) {auto& w=d.Workflow();w.StartBatch(std::move(plan),format,SST_PLOTLAB_PYTHON_ROOT);if(wait){nb::gil_scoped_release release;w.WaitBatch();}result["status"]=BatchStatusDict(w.PollBatch());}return result;
    });},nb::arg("template_file"),nb::arg("inputs"),nb::arg("format")="png",nb::arg("wait")=true,nb::arg("options")=nb::dict())
    .def("template_batch_preview",[](Document& d,const std::string& file,pl::Id sheet,const std::map<std::string,pl::Id>& bindings,nb::dict options){return Respond([&]()->nb::object {
        Keys(options,{"width_mm","height_mm"});
        auto t=std::make_shared<const pl::GraphTemplate>(pl::loadGraphTemplate(std::filesystem::u8path(file)));
        pl::BatchPlotPlan plan{t,{{sheet,t->name,{},pl::mapGraphTemplate(*d.project,sheet,*t,bindings)}}};
        if(options.contains("width_mm")!=options.contains("height_mm"))throw std::invalid_argument("Specify both width_mm and height_mm");
        if(options.contains("width_mm"))plan.sizeMm=std::array<double,2>{nb::cast<double>(options["width_mm"]),nb::cast<double>(options["height_mm"])};
        const auto preview=PreviewBatchPlot(*d.project,plan,0);const auto snapshot=PublicationSnapshot(*preview.project,preview.graph);
        return nb::module_::import_("json").attr("loads")(nb::str(pl::snapshotJson(*snapshot).c_str()));
    });},nb::arg("template_file"),nb::arg("worksheet_id"),nb::arg("bindings")=std::map<std::string,pl::Id>{},nb::arg("options")=nb::dict())
    .def("template_batch_status",[](Document& d){return BatchStatusDict(d.Workflow().PollBatch());})
    .def("template_batch_cancel",[](Document& d){d.Workflow().CancelBatch();})
    .def("export_data",[](Document& d,nb::dict request){return Respond([&]()->nb::object {
        Keys(request,{"worksheet_id","column_ids","row_indices","destination","format","mask_policy","missing_policy"});
        pl::DataExportSelection s;s.worksheet=nb::cast<pl::Id>(request["worksheet_id"]);s.columns=nb::cast<std::vector<pl::Id>>(request["column_ids"]);s.rows=nb::cast<std::vector<std::size_t>>(request["row_indices"]);
        auto masks=Field<std::string>(request,"mask_policy","preserve"),missing=Field<std::string>(request,"missing_policy","empty");
        if(masks=="missing")s.masks=pl::DataMaskPolicy::Missing;else if(masks=="omit_rows")s.masks=pl::DataMaskPolicy::OmitRows;else if(masks!="preserve")throw std::invalid_argument("Invalid mask policy");
        if(missing=="nan")s.missing=pl::DataMissingPolicy::NaN;else if(missing!="empty")throw std::invalid_argument("Invalid missing policy");
        ExportRequest r;r.data=pl::snapshotData(*d.project,s);r.destination=std::filesystem::u8path(nb::cast<std::string>(request["destination"]));r.format=nb::cast<std::string>(request["format"]);r.pythonRoot=SST_PLOTLAB_PYTHON_ROOT;
        auto& w=d.Workflow();auto id=w.Export(std::move(r));{nb::gil_scoped_release release;w.WaitExport(id);}nb::dict result;result["job_id"]=id;return result;
    });})
    .def("export_graph",[](Document& d,pl::Id graph,const std::string& path,nb::dict settings,bool overwrite){return Respond([&]()->nb::object {
        const auto options=plot::DecodeExportOptions(SST::PlotEditingPython::Request(settings));
        auto source=EngineGraphExportSource(d.project,graph,[&](std::array<double,2> size){return d.SnapshotGraph(graph,size);});
        const auto destination=std::filesystem::u8path(path);
        if(source.validateDestination)source.validateDestination(destination);
        auto suffix=destination.extension().string();std::transform(suffix.begin(),suffix.end(),suffix.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        const auto format=options.format=="jpg"?"jpeg":options.format=="tif"?"tiff":options.format;
        if(suffix==".jpg")suffix=".jpeg";if(suffix==".tif")suffix=".tiff";
        if(suffix!="."+std::string(format))throw std::invalid_argument("Destination extension must match the graph image format");
        ExportRequest r;r.graph=CaptureGraphExport(source,options);r.destination=destination;r.format=options.format;
        r.dpi=options.dpi;r.options=options;r.failIfExists=!overwrite;
        auto& w=d.Workflow();const auto job=w.Export(std::move(r));{nb::gil_scoped_release release;w.WaitExport(job);}
        return nb::dict();
    });},nb::arg("graph_id"),nb::arg("destination"),nb::arg("settings"),nb::arg("overwrite")=false)
    .def("export_figure",[](Document& d,pl::Id graph,const std::string& path,const std::string& format,double dpi,std::optional<double> width,std::optional<double> height,const std::vector<double>& background){return Respond([&]()->nb::object {
        if(width.has_value()!=height.has_value())throw std::invalid_argument("Provide both width_mm and height_mm");
        if(background.size()!=3 || std::any_of(background.begin(),background.end(),[](double v){return !std::isfinite(v) || v<0 || v>1;}))throw std::invalid_argument("Expected three finite background_rgb channels in [0,1]");
        ExportRequest r;r.graph=d.SnapshotGraph(graph,width?std::optional<std::array<double,2>>{{*width,*height}}:std::nullopt);r.destination=std::filesystem::u8path(path);r.format=format;r.dpi=dpi;r.pythonRoot=SST_PLOTLAB_PYTHON_ROOT;std::copy(background.begin(),background.end(),r.background.begin());
        auto& w=d.Workflow();auto id=w.Export(std::move(r));{nb::gil_scoped_release release;w.WaitExport(id);}nb::dict result;result["job_id"]=id;return result;
    });},nb::arg("graph_id"),nb::arg("destination"),nb::arg("format"),nb::arg("dpi")=300,nb::arg("width_mm")=nb::none(),nb::arg("height_mm")=nb::none(),nb::arg("background_rgb")=nb::make_tuple(1.,1.,1.));
}
}
#else
namespace SST::Prototypes::PlotLab::PythonBinding {
pl::UserAnalysisModel LoadUserAnalysisModel(Document&,const std::filesystem::path&,pl::AnalysisRecipe&) {throw std::runtime_error("Built without embedded Python (DS_PYTHON_CAPI_AVAILABLE=0): run scripts\\Windows\\Setup.bat, regenerate, rebuild");}
}
#endif
