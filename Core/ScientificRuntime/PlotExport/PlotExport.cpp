#include "Core/dspch.hpp"
#include "PlotExport.hpp"
#include "Core/JobSystem/JobContext.hpp"
#include "Core/Platform/ProcessRunner.hpp"
#include "Core/ScientificRuntime/Python/PythonApi.hpp"
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#if DS_PYTHON_CAPI_AVAILABLE
#include <nanobind/nanobind.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/string.h>
#endif

namespace SST {
#if DS_PYTHON_CAPI_AVAILABLE
namespace {
namespace nb = nanobind;
nb::module_ PreparePython() {
        // A native app may reach export before any domain module initializes nanobind.
        nb::module_::import_("sst_application");
        auto paths = nb::module_::import_("sys").attr("path");
        auto append = [&](const std::filesystem::path& path) {
            const auto raw = path.u8string();
            const auto text = nb::str(reinterpret_cast<const char*>(raw.c_str()));
            if (!nb::cast<bool>(paths.attr("__contains__")(text))) paths.attr("append")(text);
        };
        const auto executable = Platform::CurrentExecutablePath();
        if (!executable) throw std::runtime_error(executable.Error().technicalDetails);
        const auto local = executable.Value().parent_path().Join("python").Native();
        const auto root = std::filesystem::is_directory(local / "sst_plot_export") ? local : std::filesystem::path(SST_PLOT_EXPORT_PYTHON_ROOT);
        append(root);
        auto parent = std::filesystem::path(SST_PLOT_EXPORT_PYTHON_ROOT);
        for (int depth = 0; depth < 8 && parent.has_parent_path(); ++depth) {
            const auto site = parent / ".venv/Lib/site-packages";
            if (std::filesystem::is_directory(site)) append(site);
            parent = parent.parent_path();
        }
    return nb::module_::import_("sst_plot_export.exporter");
}
}
#endif
std::pair<std::string, std::string> ResolvePlotFont(const std::string& family, const std::string& file) {
#if DS_PYTHON_CAPI_AVAILABLE
    if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python is unavailable");
    nb::gil_scoped_acquire gil;
    try {
        auto result=PreparePython().attr("resolve_font")(family.c_str(),file.c_str());
        return {nb::cast<std::string>(result[0]),nb::cast<std::string>(result[1])};
    } catch (const nb::python_error& error) { throw std::runtime_error(error.what()); }
#else
    (void)family; (void)file;
    throw std::runtime_error("Rebuild with embedded Python to resolve graph fonts");
#endif
}
void ExportPlotsJson(JobContext& context, std::span<const PlotExportRequest> requests) {
    context.ThrowIfCancellationRequested();
#if DS_PYTHON_CAPI_AVAILABLE
    if (!PythonInterpreter::IsRuntimeInitialized()) throw std::runtime_error("Embedded Python is unavailable");
    // Acquire only the GIL: Python callers release it while holding Core's outer scope mutex.
    namespace nb = nanobind;
    nb::gil_scoped_acquire gil;
    try {
        auto exporter=PreparePython();
        auto json = nb::module_::import_("json");
        nb::list exports;
        for (const auto& request : requests) {
            nb::dict item;
            // Conversion belongs to this Python renderer binding, never the C++ job path.
            item["snapshot"] = request.snapshot ? json.attr("loads")(nb::str(sst::plotlab::snapshotJson(*request.snapshot).c_str())) :
                request.pythonSnapshot ? request.pythonSnapshot() : json.attr("loads")(nb::str(request.snapshotJson.c_str()));
            const auto raw = request.destination.u8string();
            item["destination"] = nb::str(reinterpret_cast<const char*>(raw.c_str()));
            item["format"] = nb::str(request.format.c_str());
            item["dpi"] = nb::float_(request.dpi);
            nb::dict options;
            options["quality"]=request.options.quality;options["transparent"]=request.options.transparent;
            item["options"]=options;
            item["background"]=nb::make_tuple(request.options.background[0],request.options.background[1],request.options.background[2]);
            exports.append(item);
        }
        const std::function<bool()> cancelled = [&] { return context.IsCancellationRequested(); };
        exporter.attr("export_plots")(exports, cancelled);
        context.SetProgress(1, 1);
    } catch (const nb::python_error& error) {
        context.ThrowIfCancellationRequested();
        throw std::runtime_error(error.what());
    }
#else
    (void)requests;
    throw std::runtime_error("Rebuild with embedded Python to export graphs");
#endif
}
std::vector<unsigned char> RenderPlotClipboardDib(const sst::plotlab::GraphSnapshot& snapshot,double dpi,const std::array<float,3>& background) {
#if DS_PYTHON_CAPI_AVAILABLE
    if(!PythonInterpreter::IsRuntimeInitialized())throw std::runtime_error("Embedded Python is unavailable");
    nb::gil_scoped_acquire gil;
    try {
        const auto exporter=PreparePython();
        auto value=nb::module_::import_("json").attr("loads")(nb::str(sst::plotlab::snapshotJson(snapshot).c_str()));
        auto bytes=nb::cast<nb::bytes>(exporter.attr("clipboard_dib")(value,dpi,nb::make_tuple(background[0],background[1],background[2])));
        const auto* begin=reinterpret_cast<const unsigned char*>(bytes.c_str());
        return {begin,begin+bytes.size()};
    }catch(const nb::python_error& error){throw std::runtime_error(error.what());}
#else
    (void)snapshot;(void)dpi;(void)background;throw std::runtime_error("Image clipboard requires embedded Python");
#endif
}
}

