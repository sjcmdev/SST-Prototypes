#pragma once
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/array.h>
#include <sst/math/linear_fit.hpp>
#include <sst/physics/arrhenius.hpp>
#include <memory>
#include <vector>

namespace SST::Prototypes::CapLab::Python {
namespace nb=nanobind;
using Array=nb::ndarray<nb::numpy,const double,nb::ndim<1>,nb::c_contig,nb::device::cpu>;
template<class T> auto View(std::shared_ptr<const std::vector<T>> values) {
    auto* held=new std::shared_ptr<const std::vector<T>>(std::move(values));
    nb::capsule owner(held,[](void* p) noexcept {delete static_cast<std::shared_ptr<const std::vector<T>>*>(p);});
    return nb::ndarray<nb::numpy,const T>((*held)->data(),{(*held)->size()},owner);
}
template<class T> auto Copy(std::span<const T> values) {
    return View(std::make_shared<const std::vector<T>>(values.begin(),values.end()));
}
struct CvFit {
    sst::math::LinearFitResult linear;
};
inline CvFit FitCv(std::span<const double> x,std::span<const double> y) {
    auto f=sst::math::weightedLinearFit(x,y,{},false);
    if(f.status==sst::math::LinearFitStatus::InvalidInput || f.status==sst::math::LinearFitStatus::RankDeficient)
        throw std::invalid_argument("Invalid/rank deficient CV fit (constant V).");
    return {f};
}
struct ArrheniusFit {
    sst::physics::ArrheniusFitResult fit;
    bool compat=false;
    std::shared_ptr<const std::vector<double>> inverseTemperature,logRate;
};
inline ArrheniusFit FitArrhenius(std::span<const double> t,std::span<const double> rate,bool compat) {
    using namespace sst::physics;
    const auto model=compat?ArrheniusTransform::ProPhoLogFrequency:ArrheniusTransform::EmissionOverTemperatureSquared;
    const auto f=fitArrhenius(t,rate,{},false,model);
    const auto& l=f.linearFit;
    if((l.status!=sst::math::LinearFitStatus::Success && l.status!=sst::math::LinearFitStatus::InsufficientDegreesOfFreedom) ||
        !std::isfinite(f.activationEnergyEv) || !std::isfinite(f.prefactor) || f.prefactor<=0)
        throw std::invalid_argument("Arrhenius needs at least two distinct temperatures and finite positive rates.");
    auto x=std::make_shared<std::vector<double>>(),y=std::make_shared<std::vector<double>>();
    x->reserve(t.size());y->reserve(t.size());
    for(std::size_t i=0;i<t.size();++i) {const auto v=transformArrhenius(t[i],rate[i],model);x->push_back(v.inverseTemperature);y->push_back(v.logRate);}
    return {f,compat,std::move(x),std::move(y)};
}
inline nb::dict LinearValues(const sst::math::LinearFitResult& f) {
    nb::dict out;out["slope"]=f.slope;out["intercept"]=f.intercept;
    // Four covariance scalars retain the legacy unavailable-value convention.
    nb::list covariance;for(double v:f.covariance)covariance.append(std::isfinite(v)?nb::cast(v):nb::none());
    out["covariance"]=covariance;out["dof"]=f.degreesOfFreedom;out["sum_squared_residuals"]=f.chiSquared;
    return out;
}
inline nb::dict ArrheniusValues(const ArrheniusFit& f) {
    auto out=LinearValues(f.fit.linearFit);
    out["E_a_eV"]=f.fit.activationEnergyEv;out["prefactor"]=f.fit.prefactor;
    out["covariance"]=f.fit.linearFit.degreesOfFreedom?nb::cast(Copy<double>(f.fit.covariance)):nb::none();
    out["linear_covariance"]=f.fit.linearFit.degreesOfFreedom?nb::cast(Copy<double>(f.fit.linearFit.covariance)):nb::none();
    out["inverse_temperature_K"]=View(f.inverseTemperature);out["log_rate"]=View(f.logRate);
    return out;
}
inline void BindScientific(nb::module_& module) {
    nb::class_<CvFit>(module,"CvFit")
        .def_prop_ro("slope",[](const CvFit& f){return f.linear.slope;})
        .def_prop_ro("intercept",[](const CvFit& f){return f.linear.intercept;})
        .def_prop_ro("covariance",[](const CvFit& f){return Copy<double>(f.linear.covariance);},nb::rv_policy::reference)
        .def_prop_ro("dof",[](const CvFit& f){return f.linear.degreesOfFreedom;})
        .def_prop_ro("sum_squared_residuals",[](const CvFit& f){return f.linear.chiSquared;})
        .def_prop_ro("x_unit",[](const CvFit&){return "V";})
        .def_prop_ro("y_unit",[](const CvFit&){return "m^4/F^2";})
        .def_prop_ro("slope_unit",[](const CvFit&){return "m^4/(F^2 V)";})
        .def("as_dict",[](const CvFit& f){return LinearValues(f.linear);});
    nb::class_<ArrheniusFit>(module,"ArrheniusFit")
        .def_prop_ro("E_a_eV",[](const ArrheniusFit& f){return f.fit.activationEnergyEv;})
        .def_prop_ro("prefactor",[](const ArrheniusFit& f){return f.fit.prefactor;})
        .def_prop_ro("activation_energy_unit",[](const ArrheniusFit&){return "eV";})
        .def_prop_ro("prefactor_unit",[](const ArrheniusFit& f){return f.compat?"Hz":"s^-1 K^-2";})
        .def_prop_ro("inverse_temperature_unit",[](const ArrheniusFit&){return "K^-1";})
        .def_prop_ro("inverse_temperature_K",[](const ArrheniusFit& f){return View(f.inverseTemperature);},nb::rv_policy::reference)
        .def_prop_ro("log_rate",[](const ArrheniusFit& f){return View(f.logRate);},nb::rv_policy::reference)
        .def_prop_ro("covariance",[](const ArrheniusFit& f){return Copy<double>(f.fit.covariance);},nb::rv_policy::reference)
        .def_prop_ro("dof",[](const ArrheniusFit& f){return f.fit.linearFit.degreesOfFreedom;})
        .def("as_dict",&ArrheniusValues);
    module.def("cv_fit",[](Array x,Array y){return FitCv({x.data(),x.size()},{y.data(),y.size()});},nb::arg("voltage_V"),nb::arg("area_inverse_capacitance_squared_m4_F2"));
    module.def("fit_arrhenius",[](Array t,Array rate,bool compat){return FitArrhenius({t.data(),t.size()},{rate.data(),rate.size()},compat);},nb::arg("temperature_K"),nb::arg("rate"),nb::arg("compat")=false);
}
}
