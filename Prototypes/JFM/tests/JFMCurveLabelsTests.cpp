#include <gtest/gtest.h>
#include "Presentation/JFMCurveLabels.hpp"
#include "Presentation/JFMPlotDocument.hpp"

namespace SST::Prototypes::JFM
{
namespace pl = sst::plotlab;
namespace plot = sst::ui::plot;

namespace {
JFMCurveConditions Curve(CharacteristicId id, std::string name, std::string temperature, std::string light = "0.5 suns", std::string sweep = "forward")
{
    return {id, "Cell A", std::move(name), std::move(temperature), std::move(light), std::move(sweep)};
}
}

TEST(JFMCurveLabels, SharedConditionsGoToTheHeader)
{
    const auto r = LabelJFMCurves({Curve(1, "c1", "300 K"), Curve(2, "c2", "320 K"), Curve(3, "c3", "340 K")});
    EXPECT_EQ(r.header, "Cell A · 0.5 suns · forward");
    EXPECT_EQ(r.labels, (std::vector<std::string>{"300 K", "320 K", "340 K"}));
}

TEST(JFMCurveLabels, RepeatedRunsFallBackToTheNameThenTheId)
{
    const auto r = LabelJFMCurves({Curve(1, "run", "300 K"), Curve(2, "run", "300 K"), Curve(3, "other", "300 K"), Curve(4, "c4", "320 K")});
    EXPECT_EQ(r.labels, (std::vector<std::string>{"300 K · run #1", "300 K · run #2", "300 K · other", "320 K"}));
    const auto one = LabelJFMCurves({Curve(5, "c5", "300 K")});   // everything shared: the name alone tells the curve
    EXPECT_EQ(one.header, "Cell A · 300 K · 0.5 suns · forward");
    EXPECT_EQ(one.labels, std::vector<std::string>{"c5"});
    EXPECT_TRUE(LabelJFMCurves({}).labels.empty());
}

TEST(JFMCurveLabels, UnknownConditionsStayOut)
{
    const auto r = LabelJFMCurves({Curve(1, "c1", "300 K", "", ""), Curve(2, "c2", "", "", "reverse")});
    EXPECT_EQ(r.header, "Cell A");
    EXPECT_EQ(r.labels, (std::vector<std::string>{"300 K", "reverse"}));
}

TEST(JFMCurveLabels, ConditionsComeFromTheSavedMeasurement)
{
    JFMCharacteristicInfo info;
    info.id = 7; info.name = "IV_300K.dat"; info.temperatureK = 300.15; info.sweep.direction = "decreasing";
    info.metadata["suns"] = "0.5suns";
    auto c = JFMConditionsOf(info, "Cell A");
    EXPECT_EQ(c.series, "Cell A"); EXPECT_EQ(c.name, "IV_300K.dat"); EXPECT_EQ(c.temperature, "300.15 K");
    EXPECT_EQ(c.light, "0.5 suns"); EXPECT_EQ(c.sweep, "reverse");
    info.metadata["short_name"] = "A1"; info.metadata["suns"] = "0"; info.sweep.direction = "unknown";
    c = JFMConditionsOf(info, "Cell A");
    EXPECT_EQ(c.name, "A1"); EXPECT_EQ(c.light, "dark"); EXPECT_TRUE(c.sweep.empty());
    info.metadata.erase("suns"); info.metadata["intensity"] = "100"; info.temperatureK.reset(); info.sweep.direction = "increasing";
    c = JFMConditionsOf(info, "");
    EXPECT_EQ(c.light, "intensity 100"); EXPECT_TRUE(c.temperature.empty()); EXPECT_EQ(c.sweep, "forward");
    info.metadata.erase("intensity"); info.metadata["light"] = "AM1.5G";
    EXPECT_EQ(JFMConditionsOf(info, "").light, "AM1.5G");
}

TEST(JFMCurveLabels, SeriesKeyDoesNotDependOnTheLabel)
{
    EXPECT_EQ(JFMCurveSeriesId(JFMCurveRole::Raw, "300 K", "g", 7), "300 K###curve_g_7");
    EXPECT_EQ(JFMCurveSeriesId(JFMCurveRole::Fit, "300 K", "g", 7), "300 K · fit##jfm_raw_fit_g_7");
    EXPECT_EQ(JFMCurveSeriesId(JFMCurveRole::Prefit, "a##b#", "g", 7), "a#b · prefit##jfm_raw_prefit_g_7");
    // The plot document reads the key after the first "##": relabelling must hit the same plot.
    JFMPlotDocument doc;
    const double x[] = {0, 1, 2}, y[] = {1, 2, 3};
    for (const auto role : {JFMCurveRole::Raw, JFMCurveRole::Prefit, JFMCurveRole::Fit, JFMCurveRole::Tuned})
    {
        doc.BeginFrame();
        const auto id = doc.SetSeries({JFMCurveSeriesId(role, "300 K", "g", 7), {x, y, 3}});
        doc.EndFrame({});
        doc.BeginFrame();
        EXPECT_EQ(id, doc.SetSeries({JFMCurveSeriesId(role, "320 K ### a#", "g", 7), {x, y, 3}}));
        doc.EndFrame({});
    }
    EXPECT_EQ(JFMCurveLineStyle(JFMCurveRole::Raw), plot::LineStyle::Solid);
    EXPECT_EQ(JFMCurveLineStyle(JFMCurveRole::Fit), plot::LineStyle::Dashed);
    EXPECT_EQ(JFMCurveLineStyle(JFMCurveRole::Prefit), plot::LineStyle::Dotted);
}

TEST(JFMCurveLabels, SavedHiddenFitJoinsTheLegendOnce)
{
    const plot::Color legacy{.12f, .58f, 1, 1}, measured{.9f, .2f, .1f, 1}, own{0, 0, 0, 1};
    JFMPlotDocument doc;
    const double x[] = {0, 1, 2}, y[] = {1, 2, 3};
    plot::SeriesStyle saved;   // how fits were stored before 12-09
    saved.color = legacy; saved.legend = false;
    auto custom = saved;
    custom.color = own;
    doc.BeginFrame();
    const auto fit = doc.SetSeries({"##jfm_raw_fit_g_7", {x, y, 3}, plot::SeriesKind::Line, saved});
    const auto mine = doc.SetSeries({"##jfm_raw_fit_g_8", {x, y, 3}, plot::SeriesKind::Line, custom});
    doc.EndFrame({});
    plot::SeriesStyle linked;
    linked.color = measured; linked.lineStyle = JFMCurveLineStyle(JFMCurveRole::Fit);
    LinkJFMModelStyle(doc.project, fit, linked, legacy);
    LinkJFMModelStyle(doc.project, mine, linked, legacy);
    const auto style = [&](pl::Id id) { return std::get<pl::Plot>(doc.project.object(id).data).style; };
    EXPECT_TRUE(style(fit).legend); EXPECT_EQ(style(fit).color, measured); EXPECT_EQ(style(fit).lineStyle, plot::LineStyle::Dashed);
    EXPECT_TRUE(style(mine).legend); EXPECT_EQ(style(mine).color, own);   // a colour the user chose survives
    auto object = doc.project.object(fit);
    std::get<pl::Plot>(object.data).style.legend = false;   // later the user hides the fit again
    doc.project.change("Hide fit", {object}).apply(doc.project);
    LinkJFMModelStyle(doc.project, fit, linked, legacy);
    EXPECT_FALSE(style(fit).legend);
}
}
