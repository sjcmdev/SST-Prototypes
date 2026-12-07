-- Opt-in workspace. All artifacts, including shared libraries, use one build root.
local repo = path.getabsolute("../../..", _SCRIPT_DIR)
os.chdir(repo)
_SST_LIBRARIES_BUILD_ROOT = repo .. "/build"
dofile(repo .. "/premake5.lua")
for _, name in ipairs { "CapLab", "JFM", "PlotLab", "ScapsLab" } do
    project(name .. "Tests")
        defines { "SST_JSONMEAS_BENCH=1" }
        links { "Psapi" }
end
project "ScapsLabTests"
    removefiles { repo .. "/Prototypes/ScapsLab/src/Workflow.cpp" }
project "PlotLabTests"
    files { repo .. "/../SST-Libraries/tests/JsonBoundaryBench.cpp",
            repo .. "/../SST-Libraries/SST-Physics/bindings/dlts.cpp",
            repo .. "/../SST-Libraries/SST-Physics/bindings/module.cpp" }
    includedirs { repo .. "/../SST-Libraries/SST-Physics/bindings" }
    sst_link_libraries()

-- Fallback for an incompatible CapLab/Engine checkout: compile the exact CV
-- binding source without the unrelated project/import UI. No product patch.
local source=assert(io.open(repo .. "/Prototypes/CapLab/src/IO/PrototypePythonBindings.cpp","rb")):read("*a")
local first=assert(source:find('    module.def("cv_linear_fit",',1,true))
local last=assert(source:find('    module.def("arrhenius_fit",',first,true))
local generated=repo .. "/build/generated/jsonmeas"
os.mkdir(generated)
local file=assert(io.open(generated .. "/CapLabCvBinding.generated.hpp","wb"))
file:write('#include "' .. repo .. '/Prototypes/CapLab/src/IO/ScientificPython.hpp"\nusing Json=nlohmann::json;\nnamespace Python=SST::Prototypes::CapLab::Python;\nNB_MODULE(sst_caplab,module) {\nmodule.attr("benchmark_leaf")=true;\n',source:sub(first,last-1),'\n}\n')
file:close()
project "CapLabJsonBench"
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    staticruntime "off"
    location(repo .. "/build/generated/%{_ACTION}/%{prj.name}")
    targetdir(repo .. "/build/bin/" .. outputdir .. "/%{prj.name}")
    objdir(repo .. "/build/bin-int/" .. outputdir .. "/%{prj.name}")
    files { repo .. "/Prototypes/CapLab/tests/JsonBoundaryBench.cpp" }
    includedirs { repo,repo .. "/Core",generated,repo .. "/Vendor/GoogleTest/googletest/include",
        repo .. "/Vendor/spdlog/include",repo .. "/Vendor/thread-pool/include",repo .. "/Vendor/json/include",
        repo .. "/Vendor/nanobind/include",_SST_PYTHON_INCLUDE_DIR }
    libdirs { _SST_PYTHON_LIB_DIR }
    links { "Core","GoogleTest","GoogleTestMain","nanobind",_SST_PYTHON_LIB_NAME }
    defines { "SST_JSONMEAS_BENCH=1","SST_JSONMEAS_CAP_LEAF=1","DS_PYTHON_CAPI_AVAILABLE=1","NB_STATIC","Py_NO_LINK_LIB","DS_PLATFORM_WINDOWS" }
    sst_link_libraries()
    sst_link_plotlab()
    sst_link_plotlab_host()
    sst_link_hdf5()
    filter "system:windows"
        systemversion "latest"
        buildoptions { "/utf-8","/bigobj" }
    filter "configurations:Release or Dist"
        runtime "Release"
        optimize "On"
        defines { "DS_RELEASE" }
    filter {}
