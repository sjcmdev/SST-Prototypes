#pragma once
#include "PlotLabDocument.hpp"
#include <sst/plotlab/Analysis.hpp>
#include "Core/ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/optional.h>
namespace SST::Prototypes::PlotLab {
inline void BindDerivedPython(nanobind::module_& module,nanobind::class_<Document>& cls) {
    namespace nb=nanobind;
    nb::enum_<pl::ScientificOperation>(module,"ScientificOperation").value("Derivative",pl::ScientificOperation::Differentiate).value("Integral",pl::ScientificOperation::Integrate).value("Smoothing",pl::ScientificOperation::Mean3).value("SavitzkyGolay5",pl::ScientificOperation::SavitzkyGolay5);
    nb::enum_<pl::AnalysisMethod>(module,"AnalysisMethod").value("Default",pl::AnalysisMethod::Default).value("MovingMean",pl::AnalysisMethod::MovingMean).value("MovingMedian",pl::AnalysisMethod::MovingMedian).value("LocalPolynomial",pl::AnalysisMethod::LocalPolynomial).value("ThreePoint",pl::AnalysisMethod::ThreePoint).value("Trapezoid",pl::AnalysisMethod::Trapezoid);
    nb::enum_<pl::IntegralBaseline>(module,"IntegralBaseline").value("None_",pl::IntegralBaseline::None).value("Endpoints",pl::IntegralBaseline::Endpoints);
    nb::class_<pl::AnalysisSettings>(module,"AnalysisSettings").def(nb::init<>())
        .def_rw("operation",&pl::AnalysisSettings::operation).def_rw("method",&pl::AnalysisSettings::method).def_rw("window_points",&pl::AnalysisSettings::smoothingWindow).def_rw("degree",&pl::AnalysisSettings::degree).def_rw("derivative_order",&pl::AnalysisSettings::derivativeOrder)
        .def_rw("log_x",&pl::AnalysisSettings::logX).def_rw("log_y",&pl::AnalysisSettings::logY).def_rw("difference",&pl::AnalysisSettings::difference).def_rw("absolute_area",&pl::AnalysisSettings::absoluteArea).def_rw("row_from",&pl::AnalysisSettings::rowFrom).def_rw("row_to",&pl::AnalysisSettings::rowTo).def_rw("x_from",&pl::AnalysisSettings::xFrom).def_rw("x_to",&pl::AnalysisSettings::xTo).def_rw("integral_baseline",&pl::AnalysisSettings::integralBaseline);
    nb::class_<pl::AnalysisRecipe>(module,"AnalysisRecipe").def(nb::init<>()).def_rw("id",&pl::AnalysisRecipe::id).def_rw("worksheet_id",&pl::AnalysisRecipe::worksheet).def_rw("x_column_id",&pl::AnalysisRecipe::xColumn).def_rw("y_column_id",&pl::AnalysisRecipe::yColumn).def_rw("sigma_column_id",&pl::AnalysisRecipe::sigmaColumn).def_rw("exclude_filtered",&pl::AnalysisRecipe::excludeFiltered).def_rw("settings",&pl::AnalysisRecipe::settings);
    nb::enum_<pl::RecomputeState>(module,"RecomputeState").value("Clean",pl::RecomputeState::Clean).value("Dirty",pl::RecomputeState::Dirty).value("Running",pl::RecomputeState::Running).value("Failed",pl::RecomputeState::Failed).value("Blocked",pl::RecomputeState::Blocked);
    nb::class_<pl::RecomputeInfo>(module,"RecomputeInfo").def_ro("state",&pl::RecomputeInfo::state).def_ro("stale",&pl::RecomputeInfo::stale).def_ro("diagnostic",&pl::RecomputeInfo::diagnostic).def_ro("runs",&pl::RecomputeInfo::runs);
    cls.def("derive",&Document::Derive).def("update_derived",[](Document& d,pl::Id output,const pl::AnalysisRecipe& recipe){d.UpdateDerived(output,recipe);})
        .def("derived_recipe",[](Document& d,pl::Id output){const auto& col=std::get<pl::Column>(d.project->object(output).data);if(!col.producer)throw std::invalid_argument("Column has no linked analysis");return col.producer->recipe;})
        .def("recompute_info",[](Document& d,pl::Id output){d.project->pollRecompute();return pl::RecomputeInfo(d.project->recomputeInfo(output));})
        .def("recalculate",[](Document& d,bool wait){nb::gil_scoped_release release;return d.Recalculate(wait);},nb::arg("wait")=true)
        .def("cancel_recalculation",&Document::CancelRecalculation);
}
}
#endif
