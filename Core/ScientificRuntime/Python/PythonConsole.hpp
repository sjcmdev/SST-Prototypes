#pragma once
#include "PythonInterpreter.hpp"
#include <string>
#include <stdexcept>
namespace SST {
inline std::string EvaluatePythonConsole(const std::string& source) {
#if DS_PYTHON_CAPI_AVAILABLE
    if(!PythonInterpreter::IsRuntimeInitialized())throw std::runtime_error("Embedded Python is unavailable");
    const auto gil=PythonInterpreter::AcquireRuntimeGil();
    auto* module=PyImport_AddModule("sst_console");
    auto* globals=module?PyModule_GetDict(module):nullptr;
    const char* helper=R"py(
import io as _io, contextlib as _contextlib, traceback as _traceback

def _console_run(source):
    stream = _io.StringIO()
    with _contextlib.redirect_stdout(stream), _contextlib.redirect_stderr(stream):
        try:
            try:
                code = compile(source, '<console>', 'eval')
            except SyntaxError:
                exec(compile(source, '<console>', 'exec'), globals())
            else:
                value = eval(code, globals())
                if value is not None: print(repr(value))
        except BaseException:
            _traceback.print_exc()
    return stream.getvalue()
)py";
    auto* initialized=globals?PyRun_String(helper,Py_file_input,globals,globals):nullptr;
    auto* function=initialized?PyDict_GetItemString(globals,"_console_run"):nullptr;
    auto* input=PyUnicode_FromStringAndSize(source.data(),Py_ssize_t(source.size()));
    auto* result=function && input?PyObject_CallOneArg(function,input):nullptr;
    std::string output;
    if(result){const auto* value=PyUnicode_AsUTF8(result);if(value)output=value;}
    const bool failed=!result || PyErr_Occurred();
    if(failed)PyErr_Clear();
    Py_XDECREF(result);Py_XDECREF(input);Py_XDECREF(initialized);
    PythonInterpreter::ReleaseRuntimeGil(gil);
    if(failed)throw std::runtime_error("Python console execution failed");
    return output;
#else
    (void)source;throw std::runtime_error("Embedded Python is unavailable");
#endif
}
}
