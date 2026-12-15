#pragma once
#include "PlotLabDocument.hpp"
#include <sst/plotlab/Lookup.hpp>
#include "Core/ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/string.h>
#include <vector>
#include <cstdint>
// Python edge for sheet variables and column lookups; the typed functions live in PlotLab-Engine.
namespace SST::Prototypes::PlotLab {
namespace nb=nanobind;
template <class T>
nb::object OwnedArray(std::vector<T> values) {
    auto* owned=new std::vector<T>(std::move(values));
    auto owner=nb::capsule(owned,[](void* p)noexcept{delete static_cast<std::vector<T>*>(p);});
    return nb::cast(nb::ndarray<nb::numpy,const T>(owned->data(),{owned->size()},owner));
}
inline void BindSheetVariablesPython(nb::class_<Document>& cls) {
    // Sheet variables and column lookups: the same typed functions the formulas use (Lookup.hpp / Engine.hpp).
    cls.def("sheet_variables",[](Document& d,pl::Id sheet){
        nb::list out;
        for(const auto& v:std::get<pl::Worksheet>(d.project->object(sheet).data).variables) {
            nb::dict item;item["id"]=v.id;item["name"]=v.name;item["unit"]=v.unit;item["comment"]=v.comment;
            item["value"]=std::visit([](const auto& stored)->nb::object{return nb::cast(stored);},v.value);
            out.append(item);
        }
        return out;
    });
    cls.def("set_variable",[](Document& d,pl::Id sheet,pl::Id variable,const std::string& name,nb::object value,const std::string& unit,const std::string& comment){
        pl::CellValue stored=nb::isinstance<nb::str>(value)?pl::CellValue(nb::cast<std::string>(value)):pl::CellValue(nb::cast<double>(value));
        d.Execute(d.project->worksheetEdit(pl::SetVariable{sheet,variable,name,stored,unit,comment}));
        pl::Id found=0;
        for(const auto& v:std::get<pl::Worksheet>(d.project->object(sheet).data).variables) if(v.name==name) found=v.id;
        return found;
    });
    cls.def("remove_variable",[](Document& d,pl::Id sheet,pl::Id variable){d.Execute(d.project->worksheetEdit(pl::RemoveVariable{sheet,variable}));});
    cls.def("lookup_value",[](Document& d,pl::Id column,std::size_t row)->nb::object{
        const auto& c=std::get<pl::Column>(d.project->object(column).data);
        if(c.values().index()!=0) throw std::invalid_argument("Lookup needs a numeric column");
        const auto value=sst::plotlab::lookup::valueAt(std::get<std::vector<double>>(c.values()),pl::lookupRowSkip(*d.project,column),row);
        return value?nb::cast(*value):nb::none();
    });
    cls.def("lookup_indexof",[](Document& d,pl::Id column,double x,double atol,double rtol,std::size_t maxResults){
        const auto result=pl::lookupIndexOf(*d.project,column,x,atol,rtol,maxResults);
        std::vector<std::uint64_t> rows(result.rows.begin(),result.rows.end());
        return nb::make_tuple(OwnedArray(std::move(rows)),OwnedArray(result.values),OwnedArray(result.distances),result.total);
    });
}
}
#endif
