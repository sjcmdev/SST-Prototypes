include (_SST_ROOT .. "/../SST-Libraries/sst_libraries.lua")

local jfmCudaPath = os.getenv("CUDA_PATH")
local jfmCudaAvailable = _ACTION == "vs2022"
    and jfmCudaPath ~= nil
    and os.isfile(path.join(jfmCudaPath, "bin/nvcc.exe"))
local jfmSolverRoot = _SST_ROOT .. "/Prototypes/JFM/src/Analysis/Solver"

local function configureJfmCuda()
if jfmCudaAvailable then
    filter { "files:**.cu" }
        buildmessage "NVCC: %{file.relpath}"
        buildoutputs { "$(IntDir)%{file.basename}.obj" }
        buildinputs {
            jfmSolverRoot .. "/solver/lm_core.hpp",
            jfmSolverRoot .. "/solver/lm_policy425.hpp",
            jfmSolverRoot .. "/solver/lm_shared_math.hpp",
            _SST_ROOT .. "/../SST-Libraries/SST-Math/include/sst/math/detail/jfm_scalar_math.hpp",
            _SST_ROOT .. "/../SST-Libraries/SST-Physics/include/sst/physics/detail/jfm_diode_kernel.hpp",
            _SST_ROOT .. "/../SST-Libraries/SST-Physics/include/sst/physics/constants.hpp"
        }

    filter { "files:**.cu", "configurations:Debug" }
        buildcommands {
            '"$(CUDA_PATH)/bin/nvcc" -c -G -g -O0 --fmad=false -allow-unsupported-compiler -std=c++17 -Xcompiler "/MDd /Zi /FS /fp:strict /utf-8"'
            .. ' -I"$(CUDA_PATH)/include"'
            .. ' -I"' .. _SST_ROOT .. '/../SST-Libraries/SST-Math/include"'
            .. ' -I"' .. _SST_ROOT .. '/../SST-Libraries/SST-Physics/include"'
            .. ' -I"' .. jfmSolverRoot .. '"'
            .. ' -I"' .. jfmSolverRoot .. '/gpu"'
            .. ' -I"' .. jfmSolverRoot .. '/lambertw-gpu"'
            .. ' -o "$(IntDir)%{file.basename}.obj" "%{file.abspath}"'
        }

    filter { "files:**.cu", "configurations:Release or Dist" }
        buildcommands {
            '"$(CUDA_PATH)/bin/nvcc" -c -O2 --fmad=false -allow-unsupported-compiler -std=c++17 -Xcompiler "/MD /FS /fp:strict /utf-8" -DNDEBUG'
            .. ' -I"$(CUDA_PATH)/include"'
            .. ' -I"' .. _SST_ROOT .. '/../SST-Libraries/SST-Math/include"'
            .. ' -I"' .. _SST_ROOT .. '/../SST-Libraries/SST-Physics/include"'
            .. ' -I"' .. jfmSolverRoot .. '"'
            .. ' -I"' .. jfmSolverRoot .. '/gpu"'
            .. ' -I"' .. jfmSolverRoot .. '/lambertw-gpu"'
            .. ' -o "$(IntDir)%{file.basename}.obj" "%{file.abspath}"'
        }
end

    filter {}
end

local jfmApps = _OPTIONS["gui-tests"] and {"JFM", "JFMGuiTests"} or {"JFM"}
for _, appTarget in ipairs(jfmApps) do
project(appTarget)

    location (_SST_ROOT .. "/build/generated/%{_ACTION}/%{prj.name}")
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    staticruntime "off"
    warnings "Extra"
    flags { "MultiProcessorCompile" }
    defines { "YAML_CPP_STATIC_DEFINE" }

    targetdir (_SST_ROOT .. "/build/bin/" .. outputdir .. "/%{prj.name}")
    objdir (_SST_ROOT .. "/build/bin-int/" .. outputdir .. "/%{prj.name}")
    debugdir (_SST_ROOT .. "/Prototypes/JFM")

    files {
        _SST_ROOT .. "/Prototypes/JFM/src/**.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/**.cpp"
    }

    includedirs {
        _SST_ROOT,
        _SST_ROOT .. "/Core",
        _SST_ROOT .. "/Prototypes/JFM/src",
        jfmSolverRoot,
        jfmSolverRoot .. "/gpu",
        jfmSolverRoot .. "/lambertw-gpu",
        _SST_ROOT .. "/Vendor/ImGui",
        _SST_ROOT .. "/Vendor/ImGui/backends",
        _SST_ROOT .. "/Vendor/implot",
        _SST_ROOT .. "/Vendor/GLFW/include",
        _SST_ROOT .. "/Vendor/GLAD/generated/include",
        _SST_ROOT .. "/Vendor/nanobind/include",
        _SST_ROOT .. "/Vendor/nanobind/ext/robin_map/include",
        _SST_ROOT .. "/Vendor/spdlog/include",
        _SST_ROOT .. "/Vendor/thread-pool/include",
        _SST_ROOT .. "/Vendor/json/include",
        _SST_ROOT .. "/Vendor/yaml-cpp/include"
    }

    if jfmCudaAvailable then
        files {
            jfmSolverRoot .. "/gpu/diode_model_device.cuh",
            jfmSolverRoot .. "/gpu/gpu_backend.cu",
            jfmSolverRoot .. "/lambertw-gpu/lambert_w_device.cuh"
        }
        includedirs { jfmCudaPath .. "/include" }
        libdirs { jfmCudaPath .. "/lib/x64" }
        links { "cudart" }
        defines { "JFM_CUDA_AVAILABLE=1" }
    else
        defines { "JFM_CUDA_AVAILABLE=0" }
    end

    sst_link_libraries()
    sst_link_hdf5()

    links {
        "Core",
        "ImPlot",
        "yaml-cpp"
    }

    if _SST_PYTHON_EMBED_AVAILABLE == true then
        includedirs { _SST_PYTHON_INCLUDE_DIR }
        libdirs { _SST_PYTHON_LIB_DIR }
        links { "nanobind", _SST_PYTHON_LIB_NAME }
        defines { "DS_PYTHON_CAPI_AVAILABLE=1", "NB_STATIC", "Py_NO_LINK_LIB" }
        linkoptions { "/NODEFAULTLIB:python313_d.lib", "/NODEFAULTLIB:python313t_d.lib" }
        if _SST_PYTHON_DLL_PATH ~= "" then
            postbuildcommands {
                '{COPYFILE} "' .. _SST_PYTHON_DLL_PATH .. '" "%{cfg.targetdir}"'
            }
        end
    else
        defines { "DS_PYTHON_CAPI_AVAILABLE=0" }
    end

    if _SST_PYTHON_EMBED_AVAILABLE == true and os.host() == "windows" then
        postbuildcommands {
            '"' .. _SST_PYTHON_CONFIG_EXE .. '" "' .. _SST_ROOT .. '/scripts/python/bundle_python.py" --destination "%{cfg.targetdir}/install/app/python"'
        }
    end
    postbuildcommands {
        '{COPYDIR} "' .. _SST_ROOT .. '/Prototypes/JFM/install" "%{cfg.targetdir}/install"',
        '{COPYDIR} "' .. _SST_ROOT .. '/Prototypes/JFM/python" "%{cfg.targetdir}/python"'
    }

    filter { "system:windows", "action:vs2022" }
        kind "WindowedApp"
        entrypoint "mainCRTStartup"
        systemversion "latest"
        -- /bigobj: JFMPythonBindings.cpp exceeds the default COFF section limit (C1128) once modelrt and fitfix bindings meet.
        buildoptions { "/utf-8", "/bigobj" }

    configureJfmCuda()

    filter "system:windows"
        defines { "DS_PLATFORM_WINDOWS" }

    filter "system:linux"
        defines { "DS_PLATFORM_LINUX" }

    filter "system:macosx"
        defines { "DS_PLATFORM_MACOS" }

    filter "configurations:Debug"
        defines { "DS_DEBUG" }
        symbols "On"

    filter "configurations:Release"
        defines { "DS_RELEASE" }
        optimize "On"

    filter "configurations:Dist"
        defines { "DS_DIST" }
        optimize "Full"

    filter {}

end

project "JFMTests"
    location (_SST_ROOT .. "/build/generated/%{_ACTION}/%{prj.name}")
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    staticruntime "off"
    warnings "Extra"
    flags { "MultiProcessorCompile" }
    defines { "YAML_CPP_STATIC_DEFINE" }

    targetdir (_SST_ROOT .. "/build/bin/" .. outputdir .. "/%{prj.name}")
    objdir (_SST_ROOT .. "/build/bin-int/" .. outputdir .. "/%{prj.name}")

    files {
        _SST_ROOT .. "/Prototypes/JFM/src/Domain/JFMTypes.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMFitEngine.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMFitEngine.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMRuntimeFit.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMRuntimeGpu.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMModelFormula.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMModelNodes.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/App/JFMModelDocument.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMRuntimeJobs.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMRuntimeProject.cpp",
		_SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMMonteCarloStatistics.hpp",
		_SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMMonteCarloStatistics.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/App/JFMUserSettings.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/App/JFMUserSettings.cpp",
		_SST_ROOT .. "/Prototypes/JFM/src/App/JFMProjectEditCommand.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Workspace/JFMWorkspaceStore.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Workspace/JFMWorkspaceStore.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMProjectYamlSerializer.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMProjectYamlSerializer.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMProjectBundleSerializer.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMMonteCarloStorage.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMProjectJobs.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMProjectJobs.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMReimport.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMIORegistration.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMFitJobs.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportPaths.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportPaths.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonImportBridge.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonImportBridge.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMNativeDat.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMLegacyImport.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/ImportStatusPanel.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonRuntime.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonRuntime.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonPrefitBridge.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonPrefitBridge.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonBindings.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPythonBindings.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportJob.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportJob.cpp",
		_SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportPreviewJob.hpp",
		_SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportPreviewJob.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPrefitJob.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPrefitJob.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportSources.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMImportSources.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMExportRawTsvJob.hpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMExportRawTsvJob.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Events/JFMEvents.hpp",
        jfmSolverRoot .. "/solver/objective.hpp",
        jfmSolverRoot .. "/solver/objective.cpp",
		jfmSolverRoot .. "/solver/diode_model.hpp",
		jfmSolverRoot .. "/solver/diode_objective.hpp",
		jfmSolverRoot .. "/solver/diode_objective.cpp",
        jfmSolverRoot .. "/solver/cpu_kernel.cpp",
        jfmSolverRoot .. "/solver/cpu_kernel_avx2.cpp",
        jfmSolverRoot .. "/gpu/gpu_types.hpp",
        jfmSolverRoot .. "/gpu/gpu_backend.hpp",
        jfmSolverRoot .. "/gpu/gpu_backend_stub.cpp",
        _SST_ROOT .. "/Prototypes/JFM/tests/**.hpp",
        _SST_ROOT .. "/Prototypes/JFM/tests/**.cpp"
    }

    includedirs {
        _SST_ROOT .. "/Vendor/GLAD/generated/include",
        _SST_ROOT,
        _SST_ROOT .. "/Core",
        _SST_ROOT .. "/Prototypes/JFM/src",
        jfmSolverRoot,
        jfmSolverRoot .. "/gpu",
        _SST_ROOT .. "/Vendor/GoogleTest/googletest/include",
        _SST_ROOT .. "/Vendor/nativefiledialog-extended/src/include",
        _SST_ROOT .. "/Vendor/nanobind/include",
        _SST_ROOT .. "/Vendor/nanobind/ext/robin_map/include",
        _SST_ROOT .. "/Vendor/spdlog/include",
        _SST_ROOT .. "/Vendor/thread-pool/include",
        _SST_ROOT .. "/Vendor/json/include",
        _SST_ROOT .. "/Vendor/yaml-cpp/include"
    }

    if jfmCudaAvailable then
        files { jfmSolverRoot .. "/gpu/gpu_backend.cu" }
        includedirs { jfmCudaPath .. "/include", jfmSolverRoot .. "/lambertw-gpu" }
        libdirs { jfmCudaPath .. "/lib/x64" }
        links { "cudart" }
        defines { "JFM_CUDA_AVAILABLE=1" }
        configureJfmCuda()
    else
        defines { "JFM_CUDA_AVAILABLE=0" }
    end

    sst_link_libraries()
    sst_link_hdf5()

    links {
        "Core",
        "yaml-cpp",
        "GoogleTest",
        "GoogleTestMain"
    }

    if _SST_PYTHON_EMBED_AVAILABLE == true then
        includedirs { _SST_PYTHON_INCLUDE_DIR }
        libdirs { _SST_PYTHON_LIB_DIR }
        links { "nanobind", _SST_PYTHON_LIB_NAME }
        defines { "DS_PYTHON_CAPI_AVAILABLE=1", "NB_STATIC", "Py_NO_LINK_LIB" }
        linkoptions { "/NODEFAULTLIB:python313_d.lib", "/NODEFAULTLIB:python313t_d.lib" }
        if _SST_PYTHON_DLL_PATH ~= "" then
            postbuildcommands {
                '{COPYFILE} "' .. _SST_PYTHON_DLL_PATH .. '" "%{cfg.targetdir}"'
            }
        end
    else
        defines { "DS_PYTHON_CAPI_AVAILABLE=0" }
    end

    filter { "system:windows", "action:vs2022" }
        systemversion "latest"
        buildoptions { "/utf-8" }

    filter "system:windows"
        defines { "DS_PLATFORM_WINDOWS" }

    filter "system:linux"
        defines { "DS_PLATFORM_LINUX" }

    filter "system:macosx"
        defines { "DS_PLATFORM_MACOS" }

    filter "configurations:Debug"
        defines { "DS_DEBUG" }
        symbols "On"

    filter "configurations:Release"
        defines { "DS_RELEASE" }
        optimize "On"

    filter "configurations:Dist"
        defines { "DS_DIST" }
        optimize "Full"

    filter {}

for _, target in ipairs(_OPTIONS["gui-tests"] and {"JFM", "JFMTests", "JFMGuiTests"} or {"JFM", "JFMTests"}) do
    project(target)
    if jfmCudaAvailable then
        files { jfmSolverRoot .. "/gpu/runtime_kernel.cuh", _SST_ROOT .. "/Prototypes/JFM/scripts/bundle_runtime_gpu.py" }
        includedirs { _SST_ROOT .. "/build/generated" }
        local nvrtc = os.matchfiles(path.join(jfmCudaPath, "bin/nvrtc64_*.dll"))
        local compiler = "nvrtc-unavailable.dll"
        for _, dll in ipairs(nvrtc) do
            if path.getbasename(dll):match("^nvrtc64_%d+_%d+$") then compiler = path.getname(dll) end
        end
        defines { 'SST_JFM_NVRTC_DLL=L"' .. compiler .. '"' }
        for _, pattern in ipairs({"nvrtc64_*.dll", "nvrtc-builtins64_*.dll"}) do
            for _, dll in ipairs(os.matchfiles(path.join(jfmCudaPath, "bin/" .. pattern))) do
                if path.getname(dll) == compiler or path.getbasename(dll):match("^nvrtc%-builtins64_%d+$") then
                    postbuildcommands { '{COPYFILE} "' .. dll .. '" "%{cfg.targetdir}"' }
                end
            end
        end
        prebuildcommands { '"' .. _SST_PYTHON_CONFIG_EXE .. '" "' .. _SST_ROOT .. '/Prototypes/JFM/scripts/bundle_runtime_gpu.py" "' .. _SST_ROOT .. '/build/generated/jfm_runtime_headers.hpp"' }
    end
    defines { 'SST_IMPORT_PYTHON_ROOT="' .. _SST_ROOT .. '/Core/ScientificRuntime/Python"' }
    postbuildcommands { '{COPYDIR} "' .. _SST_ROOT .. '/Core/ScientificRuntime/Python/sst_import_metadata" "%{cfg.targetdir}/python/sst_import_metadata"' }
    sst_link_plotlab()
    sst_link_plotlab_host()
    sst_link_reporting()
end
project "JFMTests"
    files {
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMReport.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/JFMPlotDocument.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/JFMPlotWidgets.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/JFMFitMonteCarloWidgets.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/RawPlotPanel.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/ControlPanel.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/JFMSettingsPanel.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/ArrheniusPlotPanel.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/MonteCarloScatterPanel.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/MonteCarloCurvesPanel.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMPlotExport.cpp"
    }
project "JFM"
    postbuildcommands {
        '{COPYDIR} "' .. _SST_ROOT .. '/../SST-Libraries/PlotLab-Host/python/sst_plot_export" "%{cfg.targetdir}/python/sst_plot_export"',
        '{COPYDIR} "' .. _SST_ROOT .. '/Prototypes/JFM/install/app/assets/fonts" "%{cfg.targetdir}/install/app/assets/fonts"'
    }

for _, target in ipairs(_OPTIONS["gui-tests"] and {"JFM", "JFMTests", "JFMGuiTests"} or {"JFM", "JFMTests"}) do
    project(target)
    filter { "system:windows" }
        includedirs { _SST_ROOT .. "/Vendor/Tracy/public" }
        defines { "TRACY_ENABLE", "TRACY_ONLY_LOCALHOST" }
        links { "Tracy" }
        floatingpoint "Strict"
    filter { "system:windows", "files:**/cpu_kernel_avx2.cpp" }
        vectorextensions "AVX2"
    filter {}
end

project "JFMTests"
    filter "system:windows"
        buildoptions { "/bigobj" }
    filter {}

project "JFMTests"
    files { _SST_ROOT .. "/Prototypes/JFM/src/App/JFMCommands.cpp" }

if _OPTIONS["gui-tests"] then
    project "JFMGuiTests"
        kind "ConsoleApp"
        files { _SST_ROOT .. "/Prototypes/JFM/gui-tests/**.cpp",
            _SST_ROOT .. "/Core/Testing/GuiTestHarness.cpp", _SST_ROOT .. "/Core/Testing/GuiTestFileDialogs.cpp" }
        includedirs { _SST_ROOT .. "/Vendor/ImGuiTestEngine" }
        defines { "SST_GUI_TEST_MAIN" }
        defines { 'SST_JFM_GUI_FIXTURES="' .. _SST_ROOT .. '/Prototypes/JFM/tests/fixtures"' }
        links { "ImGuiTestEngine", "GLFW", "GLAD", "opengl32" }
end

project "JFMTests"
    files { _SST_ROOT .. "/Prototypes/JFM/src/Analysis/JFMCampaign.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMCampaignJobs.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/IO/JFMCampaignStorage.cpp",
        _SST_ROOT .. "/Prototypes/JFM/src/Presentation/Panels/CampaignPanel.cpp" }

-- imnodes is UI-only; keep instrumented and normal objects in their existing targets.
for _, target in ipairs(jfmApps) do
    project(target)
        files { _SST_ROOT .. "/Vendor/imnodes/imnodes.cpp" }
        includedirs { _SST_ROOT .. "/Vendor/imnodes" }
end
