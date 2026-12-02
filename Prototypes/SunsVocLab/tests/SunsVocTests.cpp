#include "Domain/Analysis.hpp"
#include "IO/Workflow.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sst/math/lm2.hpp>
#include <sst/physics/constants.hpp>
#include <thread>

namespace sv = SST::Prototypes::SunsVocLab;
using namespace SST;
namespace {
	sv::Inputs calibrated()
	{
		sv::Inputs in;
		in.thickness_cm = 2e-4;
		in.generation_cm3_s = 1e21;
		in.jsc_A_cm2 = .035;
		return in;
	}
	sv::Data synthetic()
	{
		sv::Data d;
		auto in = calibrated();
		for (int i = 0; i < 120; ++i) {
			double s = std::pow(10., -3 + 4. * i / 119);
			d.suns.push_back(s);
			d.voltage_V.push_back(sv::recombinationVoltage(s, 1e7, 1e10, in));
			d.jeq_A_cm2.push_back(in.jsc_A_cm2 * (1 - s));
		}
		return d;
	}
	void wait(sv::Workflow &w)
	{
		auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (w.active && std::chrono::steady_clock::now() < deadline) {
			w.OnUpdate(0);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		ASSERT_EQ(w.active, 0u);
	}
	std::filesystem::path artifact(const char *name)
	{
		if (auto *dir = std::getenv("SUNSVOC_TEST_ARTIFACT_DIR"))
			return std::filesystem::path(dir) / name;
		static const auto temporary = [] {
			auto dir =
			    std::filesystem::temp_directory_path() /
			    ("SunsVocLabTests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
			std::filesystem::create_directories(dir);
			return dir;
		}();
		return temporary / name;
	}
} // namespace
TEST(SunsVocModel, BalanceAndExtremeRates)
{
	auto in = calibrated();
	double vt = sst::physics::thermalVoltage(in.temperature_K);
	for (double s : {1e-8, .001, 1., 1000.}) {
		double v = sv::recombinationVoltage(s, 1e7, 1e10, in);
		double balance = 1e7 * std::exp(v / vt) + 1e10 * std::exp(v / (2 * vt));
		EXPECT_NEAR(balance / (s * in.generation_cm3_s * in.thickness_cm), 1., 2e-13);
	}
	EXPECT_TRUE(std::isfinite(sv::recombinationVoltage(1e-100, 1e200, 1e-200, in)));

	EXPECT_THROW(sv::recombinationVoltage(-1, 1, 1, in), sv::AnalysisError);
	in.thickness_cm = 0;
	EXPECT_THROW(sv::recombinationVoltage(1, 1, 1, in), sv::AnalysisError);
}
TEST(SunsVocFit, RecoversRecombinationAndCovariance)
{
	auto d = synthetic();
	auto in = calibrated();
	auto f = sv::fitRecombination(d, in, 0, d.suns.size());
	ASSERT_TRUE(f.converged);
	EXPECT_NEAR(f.first / 1e7, 1, 1e-7);
	EXPECT_NEAR(f.second / 1e10, 1, 1e-7);
	EXPECT_TRUE(f.covariance);
	EXPECT_LT(f.chi2_V2, 1e-20);
	for (size_t i = 0; i < d.suns.size(); ++i)
		d.voltage_V[i] += 1e-5 * std::sin(double(i));
	f = sv::fitRecombination(d, in, 0, d.suns.size());
	EXPECT_GT(f.first_sigma, 0);
	EXPECT_GT(f.second_sigma, 0);
	EXPECT_NEAR(f.first / 1e7, 1, .002);
}
TEST(SunsVocFit, StandardDiodeAndIdeality)
{
	auto in = calibrated();
	auto d = synthetic();
	for (size_t i = 0; i < d.suns.size(); ++i)
		d.voltage_V[i] = sv::diodeVoltage(d.suns[i], 1.45, 2e-10, in);
	auto r = sv::analyze(d, in);
	ASSERT_TRUE(r.diode.converged);
	EXPECT_NEAR(r.diode.first, 1.45, 1e-6);
	EXPECT_NEAR(r.diode.second / 2e-10, 1, 1e-5);
	for (double m : r.ideality)
		EXPECT_NEAR(m, 1.45, .001);
}
TEST(SunsVocRange, TwoBisectionsRejectBothTailsAndConverge)
{
	auto in = calibrated();
	in.chi2_max_V2 = 1e-9;
	auto d = synthetic();
	for (size_t i = 0; i < 20; ++i)
		d.voltage_V[i] += .1;
	for (size_t i = 98; i < 120; ++i)
		d.voltage_V[i] += .15 * ((i % 2) ? 1 : -1);
	auto r = sv::autoRange(d, in);
	EXPECT_EQ(r.begin, 20u);
	EXPECT_EQ(r.end, 98u);
	EXPECT_GT(r.upper_steps, 0);
	EXPECT_GT(r.lower_steps, 0);
	EXPECT_LE(r.upper_steps, 8);
	EXPECT_LE(r.lower_steps, 8);
	EXPECT_LE(r.chi2_V2, in.chi2_max_V2);
	auto repeat = sv::autoRange(d, in);
	EXPECT_EQ(repeat.begin, r.begin);
	EXPECT_EQ(repeat.end, r.end);
}
TEST(SunsVocRange, Chi2ThresholdAndManualOverride)
{
	auto in = calibrated();
	auto d = synthetic();
	for (size_t i = 0; i < 18; ++i)
		d.voltage_V[i] += .01;
	for (size_t i = 100; i < 120; ++i)
		d.voltage_V[i] += .01;
	in.chi2_max_V2 = 1e-9;
	auto strict = sv::autoRange(d, in);
	in.chi2_max_V2 = 1e-4;
	auto relaxed = sv::autoRange(d, in);
	EXPECT_LE(relaxed.begin, strict.begin);
	EXPECT_GE(relaxed.end, strict.end);
	in.automatic = false;
	in.lower_suns = d.suns[30];
	in.upper_suns = d.suns[90];
	auto manual = sv::analyze(d, in);
	EXPECT_EQ(manual.range.begin, 30u);
	EXPECT_EQ(manual.range.end, 91u);
	EXPECT_EQ(manual.range.upper_steps, 0);
	in.upper_suns = in.lower_suns;
	EXPECT_THROW(sv::analyze(d, in), sv::AnalysisError);
}
TEST(SunsVocRange, SmallDataAndUnacceptableAnchorAreExplicit)
{
	auto in = calibrated();
	auto d = synthetic();
	d.suns.resize(5);
	d.voltage_V.resize(5);
	EXPECT_THROW(sv::autoRange(d, in), sv::AnalysisError);
	d = synthetic();
	for (size_t i = 0; i < d.suns.size(); ++i)
		d.voltage_V[i] += (i % 2 ? 1 : -1);
	EXPECT_THROW(sv::autoRange(d, in), sv::AnalysisError);
}
TEST(SunsVocPseudo, MetricsJeqAndNoExtrapolation)
{
	auto in = calibrated();
	auto d = synthetic();
	auto r = sv::analyze(d, in);
	EXPECT_NEAR(r.jeq_rms_A_cm2, 0, 1e-15);
	EXPECT_GT(r.pff, .7);
	EXPECT_LT(r.pff, .9);
	EXPECT_NEAR(r.efficiency, r.pmax_W_cm2 / .1, 1e-15);
	EXPECT_NEAR(r.pff, r.pmax_W_cm2 / (r.voc_1sun_V * in.jsc_A_cm2), 1e-15);
	in.jsc_A_cm2 = 0;
	auto fromFile = sv::analyze(d, in);
	EXPECT_NEAR(fromFile.jsc_A_cm2, .035, 1e-12);
	d.suns.resize(50);
	d.voltage_V.resize(50);
	d.jeq_A_cm2.resize(50);
	r = sv::analyze(d, in);
	EXPECT_TRUE(std::isnan(r.pff));
	EXPECT_FALSE(r.pseudoReason.empty());
}
TEST(SunsVocAdvanced, SplitRequiresIndependentInformation)
{
	auto d = synthetic();
	auto in = calibrated();
	in.bandgap_eV = 1.2;
	in.barrier_eV = .8;
	in.nv_cm3 = 1e19;
	in.nc_cm3 = 2e18;
	in.na_cm3 = 1e16;
	auto r = sv::analyze(d, in);
	EXPECT_TRUE(std::isnan(r.advanced.ri0_cm2_s));
	in.activation_eV = 1.;
	r = sv::analyze(d, in);
	EXPECT_NEAR(r.advanced.ri0_cm2_s / r.recombination.first, .5, 1e-8);
	EXPECT_GT(r.advanced.tau_e_s, 0);
	EXPECT_GT(r.advanced.sh_cm_s, 0);
	in.activation_eV = 2;
	r = sv::analyze(d, in);
	EXPECT_TRUE(std::isnan(r.advanced.ri0_cm2_s));
}
TEST(SunsVocImport, AllTwelveOriginalsAndRealMetrics)
{
	size_t count = 0;
	for (auto &file : std::filesystem::recursive_directory_iterator(SUNSVOC_EXAMPLES))
		if (file.is_regular_file()) {
			auto d = sv::importSinton(Path::FromResolved(file.path()).Utf8());
			EXPECT_GT(d.suns.size(), 90u);
			EXPECT_EQ(d.headers.size(), 10u);
			EXPECT_EQ(d.columns.size(), 10u);
			EXPECT_EQ(d.sunsColumn, "Effective_Suns");
			EXPECT_EQ(d.voltageColumn, "Corrected_Voltage_(V)");
			auto r = sv::analyze(d, {});
			EXPECT_TRUE(r.diode.converged);
			EXPECT_LT(r.jeq_rms_A_cm2, 1e-6);
			++count;
		}
	EXPECT_EQ(count, 12u);
	auto d = sv::importSinton(std::string(SUNSVOC_EXAMPLES) + "/Og002/Og002-001-SunsVoc");
	auto r = sv::analyze(d, {});
	EXPECT_NEAR(r.jsc_A_cm2, .035, 1e-6);
	EXPECT_NEAR(r.pff, .728720895, 1e-7);
	EXPECT_NEAR(r.efficiency, .116039948, 1e-7);
}
TEST(SunsVocImport, ReorderedHeadersInvalidRowsAndDuplicateSuns)
{
	auto file = artifact("reordered.tsv");
	{
		std::ofstream out(file);
		out << "Voc_(V)\tJeq_(A/cm2)\tSuns\n";
		for (int i = 5; i >= 1; --i)
			out << .1 * i << "\t0\t" << i << '\n';
		out << "bad\t0\t6\n0.2\t0\t2\n0.1\t0\t-1\n";
	}
	auto d = sv::importSinton(Path::FromResolved(file).Utf8());
	EXPECT_EQ(d.suns.size(), 5u);
	EXPECT_EQ(d.rejectedRows, 2u);
	EXPECT_EQ(d.duplicateRows, 1u);
	EXPECT_EQ(d.suns.front(), 1);
	EXPECT_NEAR(d.voltage_V.front(), .1, 1e-12);
}
TEST(SunsVocValidation, InvalidTypedDataRejected)
{
	auto in = calibrated();
	auto d = synthetic();
	d.suns[2] = d.suns[1];
	EXPECT_THROW(sv::analyze(d, in), sv::AnalysisError);
	in.temperature_K = 0;
	EXPECT_THROW(sv::validate(in), sv::AnalysisError);
	in = calibrated();
	in.nv_cm3 = -1;
	EXPECT_THROW(sv::validate(in), sv::AnalysisError);
}
TEST(SunsVocFiles, ProjectAndSummaryRoundtrip)
{
	sv::ProjectFile f;
	f.project.samples.push_back({"s1", "Device", calibrated()});
	f.project.measurements.push_back(
	    {"m1", "Curve", "s1", std::make_shared<const sv::Data>(synthetic()), calibrated()});
	f.project.selected = "m1";
	f.layout = "layout";
	f.plots["m1/voc"].spec.x.label = "Suns";
	f.plots["m1/voc"].spec.x.scale = sst::ui::plot::AxisScale::Log10;
	f.plots["m1/voc"].spec.x.labels.format = sst::ui::plot::LabelFormat::Scientific;
	f.plots["m1/voc"].spec.legend.outside = true;
	f.results["m1"] = {std::make_shared<const sv::Result>(sv::analyze(synthetic(), calibrated())), "OK", false};
	auto path = Path::FromResolved(artifact("roundtrip.svoc"));
	sv::saveProject(path, f);
	auto loaded = sv::loadProject(path);
	ASSERT_EQ(loaded.project.measurements.size(), 1u);
	EXPECT_EQ(loaded.project.measurements[0].inputs, calibrated());
	EXPECT_EQ(loaded.project.measurements[0].data->suns, synthetic().suns);
	EXPECT_EQ(loaded.layout, "layout");
	EXPECT_EQ(loaded.plots["m1/voc"].spec.x.scale, sst::ui::plot::AxisScale::Log10);
	EXPECT_EQ(loaded.plots["m1/voc"].spec.x.labels.format, sst::ui::plot::LabelFormat::Scientific);
	EXPECT_TRUE(loaded.plots["m1/voc"].spec.legend.outside);
	ASSERT_NE(loaded.results["m1"].result, nullptr);
	EXPECT_EQ(loaded.results["m1"].result->range.end, f.results["m1"].result->range.end);
	EXPECT_DOUBLE_EQ(loaded.results["m1"].result->range.chi2_V2, f.results["m1"].result->range.chi2_V2);
	auto r = std::make_shared<const sv::Result>(sv::analyze(synthetic(), calibrated()));
	sv::exportSummary(Path::FromResolved(artifact("summary.tsv")),
	                  {{"m1", "Device", "Curve", "OK", r, f.project.measurements[0].data}});
	sv::exportCurve(Path::FromResolved(artifact("curves.tsv")), synthetic(), *r);
}
TEST(SunsVocWorkflow, CommandJobUndoMergeAndStaleRejection)
{
	auto jobs = CreateRef<JobSystem>(nullptr, 1);
	auto registry = CreateRef<CommandRegistry>();
	auto undo = CreateRef<UndoStack>();
	registry->SetUndoStack(undo);
	sv::Workflow w(jobs, registry, undo);
	w.live = false;
	w.RegisterCommands();
	auto p = std::make_shared<sv::Project>();
	p->samples.push_back({"s1", "Sample", calibrated()});
	p->measurements.push_back({"m1", "Curve", "s1", std::make_shared<const sv::Data>(synthetic()), calibrated()});
	p->selected = "m1";
	w.project = p;
	w.Run({sv::Operation::Analyze});
	wait(w);
	ASSERT_NE(w.results["m1"].result, nullptr);
	auto previous = w.results["m1"].result;
	auto in = calibrated();
	in.temperature_K = 310;
	w.ChangeInputs("m1", in, 77);
	in.temperature_K = 320;
	w.ChangeInputs("m1", in, 77);
	EXPECT_EQ(undo->GetUndoDepth(), 1u);
	EXPECT_NE(w.results["m1"].revision, w.revision);
	EXPECT_EQ(w.results["m1"].result, previous);
	ASSERT_TRUE(undo->Undo());
	EXPECT_EQ(w.project->measurements[0].inputs.temperature_K, calibrated().temperature_K);
	ASSERT_TRUE(undo->Redo());
	EXPECT_EQ(w.project->measurements[0].inputs.temperature_K, 320);
	w.Run({sv::Operation::Analyze});
	in.temperature_K = 330;
	w.ChangeInputs("m1", in, 78);
	wait(w);
	EXPECT_EQ(w.results["m1"].result, previous);
	EXPECT_FALSE(registry->Execute(CommandID{"sunsvoc.run"}));
}
TEST(SunsVocWorkflow, SaveSnapshotAndPlotEditDoNotClearNewerChanges)
{
	auto jobs = CreateRef<JobSystem>(nullptr, 1);
	auto commands = CreateRef<CommandRegistry>();
	auto undo = CreateRef<UndoStack>();
	commands->SetUndoStack(undo);
	sv::Workflow w(jobs, commands, undo);
	w.live = false;
	w.RegisterCommands();
	auto p = std::make_shared<sv::Project>();
	p->samples.push_back({"s1", "Sample", calibrated()});
	p->measurements.push_back({"m1", "Curve", "s1", std::make_shared<const sv::Data>(synthetic()), calibrated()});
	w.Apply(p);
	auto path = Path::FromResolved(artifact("save-snapshot.svoc"));
	w.Run({sv::Operation::Save, {path}});
	sv::PlotSettings before, after;
	after.spec.x.label = "Edited during save";
	w.ChangePlot({"m1/voc", before, after, 1});
	wait(w);
	EXPECT_TRUE(w.dirty);
	EXPECT_FALSE(sv::loadProject(path).plots.contains("m1/voc"));
	w.Run({sv::Operation::Save, {path}});
	wait(w);
	EXPECT_FALSE(w.dirty);
	EXPECT_EQ(sv::loadProject(path).plots.at("m1/voc").spec.x.label, "Edited during save");
	auto bad = path.parent_path().Join("missing/failed.svoc");
	w.Run({sv::Operation::Open, {bad}});
	wait(w);
	EXPECT_EQ(w.project->measurements.size(), 1u);
	EXPECT_EQ(w.plots.at("m1/voc").spec.x.label, "Edited during save");
}
TEST(SunsVocWorkflow, FolderPreviewAndBatchShareTheGuiCommandPath)
{
	auto jobs = CreateRef<JobSystem>(nullptr, 1);
	auto commands = CreateRef<CommandRegistry>();
	auto undo = CreateRef<UndoStack>();
	commands->SetUndoStack(undo);
	sv::Workflow w(jobs, commands, undo);
	w.live = false;
	w.RegisterCommands();
	w.Run({sv::Operation::Preview, {Path(SUNSVOC_EXAMPLES)}});
	wait(w);
	ASSERT_EQ(w.preview.size(), 12u);
	EXPECT_TRUE(w.project->measurements.empty());
	for (auto &p : w.preview)
		ASSERT_TRUE(p.value.has_value());
	w.AcceptPreview(std::vector<bool>(12, true));
	ASSERT_EQ(w.project->measurements.size(), 12u);
	EXPECT_EQ(w.project->samples.size(), 4u);
	auto original = w.project->measurements.front().data;
	w.Run({sv::Operation::Analyze});
	wait(w);
	ASSERT_EQ(w.results.size(), 12u);
	for (auto &[id, p] : w.results) {
		ASSERT_NE(p.result, nullptr);
		EXPECT_TRUE(p.result->diode.converged);
	}
	EXPECT_EQ(w.project->measurements.front().data, original);
	EXPECT_EQ(w.Summary().size(), 12u);
}
