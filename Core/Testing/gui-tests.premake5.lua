-- All instrumented objects live separately; normal Release app/dependencies are untouched.
workspace "SSTPrototypes"
    location (_SST_ROOT .. "/build/gui-tests/generated/%{_ACTION}")
    includedirs { _SST_ROOT, _SST_ROOT .. "/Vendor/ImGuiTestEngine" }
    defines { "SST_GUI_TESTS", 'IMGUI_USER_CONFIG="Core/Testing/GuiTestConfig.hpp"' }

project "Core"
    removefiles { _SST_ROOT .. "/Core/Platform/NativeFileDialog.cpp" }

project "ImGuiTestEngine"
    kind "StaticLib"
    language "C++"
    cppdialect "C++17"
    staticruntime "off"
    files { _SST_ROOT .. "/Vendor/ImGuiTestEngine/**.cpp", _SST_ROOT .. "/Vendor/ImGuiTestEngine/**.h" }
    includedirs { _SST_ROOT .. "/Vendor/ImGui" }

if premake.workspace.findproject(premake.api.scope.workspace, "PlotLab") then
project "PlotLabGuiTests"
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    staticruntime "off"
    files { _SST_ROOT .. "/Prototypes/PlotLab/src/**.cpp", _SST_ROOT .. "/Prototypes/PlotLab/gui-tests/**.cpp",
            _SST_ROOT .. "/Core/Testing/GuiTestHarness.cpp", _SST_ROOT .. "/Core/Testing/GuiTestFileDialogs.cpp", _SST_ROOT .. "/Vendor/ImGui/misc/cpp/imgui_stdlib.cpp" }
    includedirs { _SST_ROOT .. "/Core", _SST_ROOT .. "/Prototypes/PlotLab/src",
        _SST_ROOT .. "/Vendor/GLFW/include", _SST_ROOT .. "/Vendor/GLAD/generated/include",
        _SST_ROOT .. "/Vendor/spdlog/include", _SST_ROOT .. "/Vendor/thread-pool/include",
        _SST_ROOT .. "/Vendor/json/include", _SST_ROOT .. "/Vendor/yaml-cpp/include" }
    links { "Core", "ImGuiTestEngine", "GLFW", "GLAD", "opengl32" }
    sst_link_ui()
    sst_link_plotlab()
    sst_link_plotlab_host()
    if _SST_PYTHON_EMBED_AVAILABLE then
        includedirs { _SST_PYTHON_INCLUDE_DIR, _SST_ROOT .. "/Vendor/nanobind/include" }
        libdirs { _SST_PYTHON_LIB_DIR }
        defines { "DS_PYTHON_CAPI_AVAILABLE=1", "Py_NO_LINK_LIB", "NB_STATIC" }
        links { "nanobind", _SST_PYTHON_LIB_NAME }
    else
        defines { "DS_PYTHON_CAPI_AVAILABLE=0" }
    end
    defines { "DS_PLATFORM_WINDOWS", 'SST_PLOTLAB_PYTHON_ROOT="' .. _SST_ROOT .. '/Prototypes/PlotLab/python"' }
    postbuildcommands { '{COPYDIR} "' .. _SST_ROOT .. '/Prototypes/PlotLab/install" "%{cfg.targetdir}/install"',
                        '{COPYDIR} "' .. _SST_ROOT .. '/Prototypes/PlotLab/examples" "%{cfg.targetdir}/examples"' }
    filter "files:**/PlotLab/src/App.cpp"
        defines { "main=SstPlotLabNormalMain" }
    filter {}

end

-- Keep /MP bounded even when building directly with MSBuild.
for _, prj in ipairs(premake.api.scope.workspace.projects) do
    project(prj.name)
    if (prj.name:match("Tests$") and not prj.name:match("GuiTests$")) or prj.name=="ScapsLabHeadless" or prj.name=="PlotLab" or prj.name=="sst_plot_render" then
        files { _SST_ROOT .. "/Core/Testing/GuiTestHarness.cpp", _SST_ROOT .. "/Core/Platform/NativeFileDialog.cpp" }
        includedirs { _SST_ROOT .. "/Core", _SST_ROOT .. "/Vendor/GLFW/include", _SST_ROOT .. "/Vendor/GLAD/generated/include", _SST_ROOT .. "/Vendor/nativefiledialog-extended/src/include" }
        links { "Core", "ImGuiTestEngine", "GLFW", "GLAD", "opengl32", "nfd" }
    end
    location (_SST_ROOT .. "/build/gui-tests/generated/%{_ACTION}/" .. prj.name)
    targetdir (_SST_ROOT .. "/build/gui-tests/bin/%{cfg.buildcfg}/%{prj.name}")
    objdir (_SST_ROOT .. "/build/gui-tests/obj/%{cfg.buildcfg}/%{prj.name}")
    -- /bigobj: PlotLabGuiTests.cpp passed the COFF section limit (C1128) once the plint13 wave tests met.
    buildoptions { "/utf-8", "/MP6", "/bigobj" }
    filter "configurations:Debug"
        runtime "Debug"
    filter "configurations:Release or Dist"
        runtime "Release"
        optimize "On"
    filter {}
end

