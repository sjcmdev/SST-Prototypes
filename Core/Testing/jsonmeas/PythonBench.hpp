#pragma once
#include "Core/ScientificRuntime/Python/PythonInterpreter.hpp"
#include <gtest/gtest.h>
#include <cstdlib>

inline void RunJsonmeasPython() {
#if DS_PYTHON_CAPI_AVAILABLE
    ASSERT_NE(std::getenv("JSONMEAS_SCRIPT"), nullptr);
    const auto gil = SST::PythonInterpreter::AcquireRuntimeGil();
    const auto result = PyRun_SimpleString(
        "import os, runpy, sys\n"
        "sys.dont_write_bytecode=True\n"
        "sys.path.insert(0, os.environ['JSONMEAS_COMMON'])\n"
        "runpy.run_path(os.environ['JSONMEAS_SCRIPT'], run_name='__main__')\n"
        "sys.stdout.flush(); sys.stderr.flush()\n");
    SST::PythonInterpreter::ReleaseRuntimeGil(gil);
    ASSERT_EQ(result, 0);
#else
    FAIL() << "Benchmark requires embedded Python";
#endif
}
