#include <gtest/gtest.h>

#include "Core/JobSystem/JobContext.hpp"
#include "Core/Threading/ThreadAffinity.hpp"
#include "IO/JFMPythonBindings.hpp"
#include "IO/JFMReport.hpp"
#include "ScientificRuntime/Python/PythonBridgeBuildConfig.hpp"
#include "ScientificRuntime/Python/PythonGilScope.hpp"
#include "ScientificRuntime/Python/PythonInterpreter.hpp"

#include <sst/plotlab/host/PlotClipboard.hpp>

#include <cmath>
#include <fstream>

namespace SST::Prototypes::JFM
{
namespace
{
std::string Read(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

JobContext Context(std::function<bool()> cancelled = [] { return false; })
{
    return JobContext([](float, float) {}, [](const std::string&) {}, [](const std::string&) {}, [](JobLogLevel, const std::string&) {}, std::move(cancelled));
}

JFMParameterDeterminability Determined()
{
    JFMParameterDeterminability d;
    d.classification = JFMParameterClass::Determined;
    return d;
}

// One measurement with a completed SD-RsRsh fit: n, Rs determined (fit SE), Rsh only bounded from below, I0 not identifiable.
struct Fixture
{
    Ref<JFMWorkspaceStore> store = CreateRef<JFMWorkspaceStore>();
    ProjectHandle project = InvalidProjectHandle;
    CharacteristicId id = InvalidCharacteristicId;

    explicit Fixture(double rs = 1.5)
    {
        project = store->GetActiveProjectHandle();
        JFMCharacteristic c;
        c.info.name = "C002 Z015_6 | dark";
        c.info.temperatureK = 300;
        for (int i = 0; i <= 60; ++i) {
            const double v = 0.01 * i;
            c.data.voltage.push_back(v);
            c.data.current.push_back(1e-12 * std::expm1(v / (1.2 * 0.025852)) + v / 2e5);
        }
        id = store->AddCharacteristics(project, {c}).at(0);
        store->SelectCharacteristic(id);
        Refit(rs);
    }

    void Refit(double rs)
    {
        JFMFitState fit;
        fit.status = "completed";
        fit.modelId = "SD-RsRsh";
        fit.chiSquared = 12.5;
        fit.reducedChiSquared = 1.04;
        fit.converged = fit.accepted = true;
        fit.fitRange = {0, 60, 0.05, 0.6, "automatic"};
        fit.parameters["n"] = {1.2, 0.012};
        fit.parameters["Rs"] = {rs, 0.12};
        fit.parameters["Rsh"] = {1e9, std::nullopt};
        fit.parameters["I0"] = {1e-12, std::nullopt};
        fit.determinability.parameters["n"] = Determined();
        fit.determinability.parameters["Rs"] = Determined();
        auto shunt = JFMParameterDeterminability{};
        shunt.classification = JFMParameterClass::OneSidedLimit;
        shunt.conductance = true;
        shunt.upper = 1e-5; // G <= 1e-5 S  ->  Rsh >= 100 kOhm
        fit.determinability.parameters["Rsh"] = shunt;
        auto saturation = JFMParameterDeterminability{};
        saturation.classification = JFMParameterClass::NotDeterminable;
        fit.determinability.parameters["I0"] = saturation;
        const auto record = store->FindCharacteristic(JFMCharacteristicRef{project, id});
        JFMPrefitState prefit;
        prefit.modelId = "SD-RsRsh";
        prefit.status = "completed";
        const auto prefitGeneration = store->BeginPrefit({project, id});
        ASSERT_TRUE(store->ApplyPrefitResult({project, id}, prefitGeneration, prefit, {record->data.voltage, record->data.current}));
        JFMFitCurve curve{record->data.voltage, record->data.current};
        const auto generation = store->BeginFit({project, id});
        ASSERT_TRUE(store->ApplyFitResult({project, id}, generation, fit, curve));
    }

    JFMProjectStateSnapshot State() const { return *store->CaptureProjectState(project); }
};

sst::report::Plan PlanOf(const JFMProjectStateSnapshot& state, CharacteristicId id, const sst::report::Answers& answers = {})
{
    auto prepared = sst::report::prepareReport(DefaultJFMReportTemplate(), BuildJFMReportScope(state, id, JFMReportBuild()), answers); // same build string as the app and Python
    EXPECT_TRUE(prepared.errors.empty()) << (prepared.errors.empty() ? "" : prepared.errors[0].message);
    EXPECT_TRUE(prepared.plan.has_value());
    return prepared.plan ? *prepared.plan : sst::report::Plan{};
}

std::filesystem::path FreshDirectory(const char* name)
{
    const auto directory = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    return directory;
}
} // namespace

TEST(JFMReport, OneFitBindsWithoutQuestionAndKeepsBoundsAsBounds)
{
    Fixture f;
    const auto plan = PlanOf(f.State(), f.id);
    const auto md = sst::report::renderMarkdown(DefaultJFMReportTemplate(), plan);
    EXPECT_NE(md.find("# JFM measurement report: C002 Z015\\_6 \\| dark"), std::string::npos) << md; // escaped, table-safe
    EXPECT_NE(md.find("| Temperature | 300 K |"), std::string::npos) << md;
    EXPECT_NE(md.find("| n | 1.200 ± 0.012 | determined | fit standard error |"), std::string::npos) << md;
    EXPECT_NE(md.find("| Rs | 1.50 ± 0.12 Ω |"), std::string::npos) << md;
    EXPECT_NE(md.find("| Rsh | \\> 100 kΩ (95 %, one-sided) | one-sided limit |"), std::string::npos) << md;
    EXPECT_NE(md.find("| I0 | not identifiable |"), std::string::npos) << md;
    EXPECT_NE(md.find("](assets/jfm-" + std::to_string(f.id) + "-iv.png)"), std::string::npos) << md;
    EXPECT_EQ(md.find("{{"), std::string::npos);
}

TEST(JFMReport, SeveralFitsAskWithModelTemperatureAndRunId)
{
    Fixture f;
    auto state = f.State();
    JFMRuntimeRun run;
    run.id = "rt-7";
    run.modelId = "SD-RsRsh-rt";
    run.characteristicId = f.id;
    run.parameters = {1.25};
    run.chiSquared = 13;
    state.project.runtimeRuns.push_back(run);
    const auto scope = BuildJFMReportScope(state, f.id, "test-build");
    const auto asked = sst::report::prepareReport(DefaultJFMReportTemplate(), scope, {});
    ASSERT_EQ(asked.questions.size(), 1u);
    ASSERT_EQ(asked.questions[0].options.size(), 2u);
    for (const auto& [id, label] : asked.questions[0].options) {
        EXPECT_NE(label.find("300.0 K"), std::string::npos) << label;
        EXPECT_NE(label.find(id), std::string::npos) << label;
    }
    EXPECT_NE(asked.questions[0].options[1][1].find("SD-RsRsh-rt"), std::string::npos);
    const auto answered = sst::report::prepareReport(DefaultJFMReportTemplate(), scope, {{"fit", "rt-7"}});
    ASSERT_TRUE(answered.plan);
    EXPECT_NE(sst::report::renderMarkdown(DefaultJFMReportTemplate(), *answered.plan).find("## Fit: SD-RsRsh-rt"), std::string::npos);
}

TEST(JFMReport, NewerFitMakesTheSavedReportOutdated)
{
    Fixture f;
    const auto instance = sst::report::instanceOf(PlanOf(f.State(), f.id), "test-build", "2026-12-14T10:00:00Z");
    EXPECT_FALSE(sst::report::updateAvailable(instance, BuildJFMReportScope(f.State(), f.id, "test-build")));
    f.Refit(1.7);
    EXPECT_TRUE(sst::report::updateAvailable(instance, BuildJFMReportScope(f.State(), f.id, "test-build")));
}

TEST(JFMReport, FigureIsTheWysiwygRasterAndSaveIsAllOrNothing)
{
    SST::Threading::SetMainThread();
    Fixture f;
    const auto plan = PlanOf(f.State(), f.id);
    ASSERT_EQ(plan.figures.size(), 1u);
    const auto output = RenderJFMReport(DefaultJFMReportTemplate(), plan, "2026-12-14T10:00:00Z");
    ASSERT_EQ(output.figures.size(), 1u);
    // Golden: the report figure is byte-identical to the PlotLab WYSIWYG raster of the same graph.
    sst::ui::plot::ExportOptions options;
    options.widthMm = 120; options.heightMm = 80; options.dpi = 150;
    const auto reference = SST::PlotClipboard::Render(*plan.figures[0].snapshot, options, SST::PlotClipboard::RenderPurpose::Image);
    EXPECT_EQ(output.figures[0].png, reference.png);
    EXPECT_EQ(output.figures[0].width, reference.width);
    EXPECT_EQ(output.figures[0].height, reference.height);
    EXPECT_NEAR(output.figures[0].width, 120 / 25.4 * 150, 1.0); // 120 mm at 150 dpi

    const auto directory = FreshDirectory("sst-jfm-report-test");
    const auto md = directory / "C002.md";
    WriteJFMReport(output, md);
    EXPECT_EQ(Read(md), output.markdown);
    EXPECT_TRUE(std::filesystem::exists(directory / output.figures[0].path));
    const auto saved = sst::report::loadInstance(directory / "C002.report.json");
    EXPECT_EQ(saved.answers, plan.answers);

    // A cancelled save and a failed save both leave the previous report as it was and no partial files.
    auto changed = output;
    changed.markdown += "\nchanged\n";
    EXPECT_THROW(WriteJFMReport(changed, md, [] { return true; }), JobCancelledException);
    std::filesystem::create_directories(directory / (output.figures[0].path + ".partial")); // blocks the staged figure
    EXPECT_ANY_THROW(WriteJFMReport(changed, md));
    std::filesystem::remove_all(directory / (output.figures[0].path + ".partial"));
    EXPECT_EQ(Read(md), output.markdown);
    for (const auto& entry : std::filesystem::recursive_directory_iterator(directory))
        EXPECT_NE(entry.path().extension(), ".partial") << entry.path();

    // The host job (GUI path) renders and writes the same report.
    auto bus = CreateRef<EventBus>();
    std::optional<JFMReportFinished> finished;
    auto subscription = bus->Subscribe<JFMReportFinished>([&](const JFMReportFinished& event) { finished = event; });
    JFMReportJob job(bus, 1, DefaultJFMReportTemplate(), plan, directory / "job.md");
    auto context = Context();
    job.Execute(context);
    bus->ProcessQueue();
    ASSERT_TRUE(finished && finished->error.empty()) << (finished ? finished->error : "no event");
    EXPECT_EQ(Read(directory / "job.md"), output.markdown);
    std::filesystem::remove_all(directory);
}

#if DS_PYTHON_CAPI_AVAILABLE
TEST(JFMReport, PythonWritesTheSameMarkdownAsTheGuiJob)
{
    SST::Threading::SetMainThread();
    static PythonInterpreter interpreter; // Stop() never finalizes; a second instance in this binary only attaches.
    RegisterJFMPythonBindings();
    ASSERT_TRUE(interpreter.Start());
    Fixture f;
    const auto directory = FreshDirectory("sst-jfm-report-python");
    ConfigureJFMCampaignServices(f.store, {}, Path::FromResolved(directory / "campaigns"));

    auto bus = CreateRef<EventBus>();
    JFMReportJob job(bus, 1, DefaultJFMReportTemplate(), PlanOf(f.State(), f.id), directory / "gui.md");
    auto context = Context();
    job.Execute(context);

    const auto python = directory / "python.md";
    std::string error;
    {
        PythonGilAcquireScope gil;
        ASSERT_TRUE(gil.IsActive());
        auto* module = PyImport_ImportModule("sst_jfm");
        ASSERT_NE(module, nullptr);
        const auto path = python.u8string();
        auto* prepared = PyObject_CallMethod(module, "report_prepare", nullptr);
        if (!prepared) PyErr_Print();
        ASSERT_NE(prepared, nullptr);
        EXPECT_EQ(PyObject_IsTrue(PyDict_GetItemString(prepared, "ready")), 1);
        auto* result = PyObject_CallMethod(module, "report_render", "s", reinterpret_cast<const char*>(path.c_str()));
        if (!result) PyErr_Print();
        EXPECT_NE(result, nullptr);
        Py_XDECREF(result); Py_DECREF(prepared); Py_DECREF(module);
    }
    EXPECT_EQ(Read(python), Read(directory / "gui.md"));
    EXPECT_EQ(Read(directory / "assets" / ("jfm-" + std::to_string(f.id) + "-iv.png")).size() > 1000, true);
    std::filesystem::remove_all(directory);
}
#endif
} // namespace SST::Prototypes::JFM
