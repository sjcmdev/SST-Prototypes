#include <gtest/gtest.h>
#include "Storage/CapLabDocument.hpp"

namespace SST::Prototypes::CapLab {
TEST(CapLabPanelDefaults, SaveAndReopenKeepsAnalysisValues) {
    Project project;
    CapLabPanelDefaults &d=project.panelDefaults;
    d.as.window=7; d.as.gammaSource="gamma-src"; d.as.peakSettings.min_snr=3.5; d.as.manualFrequencies={10.,1e3};
    d.is.topology="R1-p(R2,C2)"; d.is.fitMethod=1; d.is.multistart=6; d.is.shortlistArcs=3; d.is.drtAuto=false; d.is.drtLogLambda=-7.f;
    d.walter.realizations=128; d.walter.material="Silicon"; d.walter.provenance="sample A";
    const Project reopened=Parse(Serialize(project));
    EXPECT_EQ(reopened.panelDefaults,d);
}

TEST(CapLabPanelDefaults, OldFilesLoadWithStaticDefaults) {
    Project project;
    Json file=ProjectJson(project);
    file.erase("panel_defaults");
    const Project old=ProjectFromJson(file);
    EXPECT_EQ(old.panelDefaults,CapLabPanelDefaults{});
    // The defaults equal the values the panels used before they were moved into the project.
    EXPECT_EQ(old.panelDefaults.as.window,5);
    EXPECT_EQ(old.panelDefaults.is.topology,"R0-p(R1,C1)");
    EXPECT_EQ(old.panelDefaults.is.multistart,4);
    EXPECT_EQ(old.panelDefaults.walter.realizations,64);
    // Unknown keys of the panel block are ignored, not stored as project extensions.
    EXPECT_FALSE(old.extensions.contains("panel_defaults"));
}

TEST(CapLabPanelDefaults, ProjectsDoNotShareValues) {
    Project first, second;
    first.panelDefaults.is.topology="X-only-in-first";
    first.panelDefaults.as.smoothing=true;
    EXPECT_EQ(second.panelDefaults.is.topology,"R0-p(R1,C1)");
    EXPECT_FALSE(second.panelDefaults.as.smoothing);
}
}
