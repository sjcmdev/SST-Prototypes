newoption { trigger = "scaps-core", value = "PATH", description = "Read-only scaps_core checkout (default ../scaps_core)" }
local scaps = path.getabsolute(_OPTIONS["scaps-core"] or os.getenv("SST_SCAPS_CORE") or "../scaps_core", _SST_ROOT)
local root = _SST_ROOT .. "/Prototypes/ScapsLab"
-- One versioned source for shipped config and the emergency compiled fallback.
local boundsFile = assert(io.open(root .. "/config/parameter_bounds.yaml", "rb"))
local boundsText = boundsFile:read("*a"); boundsFile:close()
os.mkdir(_SST_ROOT .. "/build/generated/config")
local boundsHeader = assert(io.open(_SST_ROOT .. "/build/generated/config/ScapsLabBounds.inc", "wb"))
boundsHeader:write('(std::string{}')
for i=1,#boundsText,8000 do boundsHeader:write(' + R"bounds(' .. boundsText:sub(i,i+7999) .. ')bounds"') end
boundsHeader:write(')'); boundsHeader:close()
local solverStamp = os.outputof('powershell -NoProfile -Command "$files=Get-ChildItem -Path \'' .. scaps .. '/src\',\'' .. scaps .. '/include\' -Recurse -File | Sort-Object FullName; $joined=($files | Get-FileHash -Algorithm SHA256 | ForEach-Object Hash) -join \'\'; [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($joined))).Replace(\'-\',\'\')"')
if not solverStamp or not solverStamp:match("^%x+") then error("Cannot identify scaps_core source version") end
solverStamp = solverStamp:sub(1,16)

project "ScapsCore"
    location (_SST_ROOT .. "/build/generated/%{_ACTION}/%{prj.name}")
    kind "StaticLib"
    language "C++"
    cppdialect "C++latest"
    staticruntime "off"
    targetdir (_SST_ROOT .. "/build/bin/" .. outputdir .. "/%{prj.name}")
    objdir (_SST_ROOT .. "/build/bin-int/" .. outputdir .. "/%{prj.name}")
    files { scaps .. "/src/**.cpp", scaps .. "/src/**.hpp", scaps .. "/include/**.hpp" }
    removefiles { scaps .. "/src/*_python.cpp" }
    includedirs { scaps .. "/include", _SST_ROOT .. "/Vendor/yaml-cpp/include" }
    defines { "YAML_CPP_STATIC_DEFINE", "SCAPS_BOUNDARY_PROBE" }
    links { "yaml-cpp" }
    filter "system:windows"
        buildoptions { "/fp:precise", "/utf-8", "/permissive-" }
    filter "configurations:Debug"
        runtime "Debug"
        symbols "On"
    filter "configurations:Release or Dist"
        runtime "Release"
        optimize "On"
        vectorextensions "AVX2"          -- numperf2: /arch:AVX2, bit-identical output, ~20% on plain pn
        flags { "LinkTimeOptimization" } -- /GL + lib /LTCG
    filter {}
local apps = { "ScapsLab", "ScapsLabTests", "ScapsLabHeadless" }
if _OPTIONS["gui-tests"] then table.insert(apps,"ScapsLabGuiTests") end
for _, name in ipairs(apps) do
    project(name)
    location (_SST_ROOT .. "/build/generated/%{_ACTION}/%{prj.name}")
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    staticruntime "off"
    targetdir (_SST_ROOT .. "/build/bin/" .. outputdir .. "/%{prj.name}")
    objdir (_SST_ROOT .. "/build/bin-int/" .. outputdir .. "/%{prj.name}")
    includedirs { _SST_ROOT, _SST_ROOT .. "/Core", root .. "/src", scaps .. "/include",
        _SST_ROOT .. "/build/generated/config",
        _SST_ROOT .. "/Vendor/ImGui", _SST_ROOT .. "/Vendor/implot", _SST_ROOT .. "/Vendor/GLFW/include",
        _SST_ROOT .. "/Vendor/GLAD/generated/include", _SST_ROOT .. "/Vendor/spdlog/include",
        _SST_ROOT .. "/Vendor/thread-pool/include", _SST_ROOT .. "/Vendor/json/include",
        _SST_ROOT .. "/Vendor/yaml-cpp/include", _SST_ROOT .. "/Vendor/GoogleTest/googletest/include" }
    links { "Core", "ScapsCore" }
    if name ~= "ScapsLabHeadless" then
        files { root .. "/src/Domain/ParameterBounds.cpp" }
        defines { 'SCAPSLAB_LIBRARY_DATA="' .. root .. '/library"' }
        postbuildcommands { '{COPYFILE} "' .. root .. '/config/parameter_bounds.yaml" "%{cfg.targetdir}/parameter_bounds.yaml"' }
        postbuildcommands { '{COPYDIR} "' .. root .. '/library" "%{cfg.targetdir}/library"' }
    end
    if name ~= "ScapsLabHeadless" then
        includedirs { _SST_ROOT .. "/Vendor/Tracy/public" }
        filter "system:windows"
        defines { "TRACY_ENABLE" }
        filter {}
        sst_link_ui(); sst_link_plotlab(); sst_link_libraries()
        sst_link_plotlab_host()
        
    end
    defines { 'SCAPSLAB_HEADLESS="' .. _SST_ROOT .. '/build/bin/' .. outputdir .. '/ScapsLabHeadless/ScapsLabHeadless.exe"', "YAML_CPP_STATIC_DEFINE", 'SCAPSLAB_TUTORIAL_ARTIFACTS="' .. _SST_ROOT .. '/build/tutorial-artifacts"', 'SCAPSLAB_TUTORIALS="' .. root .. '/tutorials"', 'SCAPSLAB_EXAMPLES="' .. root .. '/examples"', 'SCAPSLAB_SOLVER_VERSION="scaps_core-ui-' .. solverStamp .. '"', 'SCAPSLAB_PROJECT="' .. scaps .. '/device_project.yaml"', 'SCAPSLAB_PYTHON="' .. root .. '/python"', 'SCAPSLAB_PYTHON_TEST="' .. root .. '/tests/test_headless.py"' }
    if name == "ScapsLab" or name == "ScapsLabGuiTests" then
        files { root .. "/src/**.cpp", root .. "/src/**.hpp" }
        removefiles { root .. "/src/Headless.cpp" }
        debugdir ("%{cfg.targetdir}")
        postbuildcommands { '{COPYDIR} "' .. _SST_ROOT .. '/../SST-Libraries/PlotLab-Host/python/sst_plot_export" "%{cfg.targetdir}/python/sst_plot_export"' }
        postbuildcommands { '{COPYDIR} "' .. _SST_ROOT .. '/PrototypeTemplate/install" "%{cfg.targetdir}/install"', '{COPYDIR} "' .. root .. '/install" "%{cfg.targetdir}/install"', '{COPYDIR} "' .. root .. '/python" "%{cfg.targetdir}/python"', '{COPYDIR} "' .. root .. '/examples" "%{cfg.targetdir}/examples"', '{COPYDIR} "' .. root .. '/tutorials" "%{cfg.targetdir}/tutorials"' }
    elseif name == "ScapsLabTests" then
        defines { "SCAPS_BOUNDARY_PROBE" }
        files { root .. "/src/PlotUi.cpp", root .. "/src/Dlts.cpp", root .. "/src/DltsCodec.cpp" }
        files { root .. "/tests/**.cpp", root .. "/src/Workflow.cpp", root .. "/src/Commands/*.cpp", root .. "/src/Workspace.cpp", root .. "/src/Python.cpp", root .. "/src/Panel.cpp", root .. "/src/Batch.cpp", root .. "/src/ResultsIO.cpp", root .. "/src/Domain/Results.cpp", root .. "/src/Domain/Packed.cpp", root .. "/src/Tutorials.cpp" }
        files { root .. "/src/Domain/ProjectDraft.cpp", root .. "/src/Domain/BatchDraft.cpp" }
        files { root .. "/src/Library/**.cpp", root .. "/src/Library/**.hpp" }
        links { "GoogleTest", "GoogleTestMain" }
        dependson { "ScapsLabHeadless" } -- EmbeddedPythonRunAndHeadlessCsv runs the headless exe
    else
        files { scaps .. "/apps/scaps_headless.cpp" }
    end
    if _SST_PYTHON_EMBED_AVAILABLE then
        includedirs { _SST_PYTHON_INCLUDE_DIR, _SST_ROOT .. "/Vendor/nanobind/include" }
        libdirs { _SST_PYTHON_LIB_DIR }
        defines { "DS_PYTHON_CAPI_AVAILABLE=1", "Py_NO_LINK_LIB", "NB_STATIC" }
        links { "nanobind", _SST_PYTHON_LIB_NAME }
        if _SST_PYTHON_DLL_PATH ~= "" then
            postbuildcommands { '{COPYFILE} "' .. _SST_PYTHON_DLL_PATH .. '" "%{cfg.targetdir}"' }
        end
    else
        defines { "DS_PYTHON_CAPI_AVAILABLE=0" }
    end
    filter "system:windows"
        files { root .. "/ScapsLab.manifest" }
        defines { "DS_PLATFORM_WINDOWS" }
        systemversion "latest"
        buildoptions { "/utf-8", "/fp:precise", "/bigobj" }
    filter "configurations:Debug"
        defines { "DS_DEBUG" }
        runtime "Debug"
        symbols "On"
    filter "configurations:Release or Dist"
        defines { "DS_RELEASE" }
        runtime "Release"
        optimize "On"
        flags { "LinkTimeOptimization" } -- numperf2: link-time codegen with ScapsCore /GL
    filter {}
end



if _OPTIONS["gui-tests"] then
    project "ScapsLabGuiTests"
        files { root .. "/gui-tests/**.cpp", _SST_ROOT .. "/Core/Testing/GuiTestHarness.cpp", _SST_ROOT .. "/Core/Testing/GuiTestFileDialogs.cpp" }
        includedirs { _SST_ROOT .. "/Vendor/ImGuiTestEngine" }
        links { "ImGuiTestEngine", "GLFW", "GLAD", "opengl32" }
        defines { "main=SstScapsLabNormalMain" }
end
