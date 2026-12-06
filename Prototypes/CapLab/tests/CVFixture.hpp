#pragma once
#include "Domain/CapLabCV.hpp"
#include "Domain/CapLabBundleImport.hpp"
#include <cmath>

namespace SST::Prototypes::CapLab::CVFixture {
inline AnalysisMeasurementData Measurement(int n=41,double curvature=0,double noise=0) {
    AnalysisMeasurementData m;m.metadata.id=1;m.metadata.sample_id=2;m.metadata.area_m2=1e-6;
    m.metadata.variant="V_C";m.metadata.frequency_Hz=1000;m.metadata.kind="CVSweep";m.metadata.profile="synthetic_cv";m.metadata.temperature_K=300;
    m.metadata.names={"V","C"};m.metadata.units={"V","F"};m.metadata.source="synthetic.cv";m.metadata.sha256="synthetic";
    m.metadata.present={"id","sample_id","area_m2","kind","profile","temperature_K","names","units","source","sha256","source_rows","variant","frequency_Hz"};
    std::vector<double> v,c;std::vector<Id> rows;std::vector<std::size_t> source;
    for(int i=0;i<n;++i) {
        const double x=-.6+i*1.2/(n-1);
        // Independent SI Mott-Schottky example: N=1e21 m^-3, Vbi=.8 V, eps_r=10, A=1e-6 m^2.
        const double y=1.4098433876020193e8*(.8-x)*(1+curvature*x*x+noise*std::sin(17.*i));
        v.push_back(x);c.push_back(1e-6/std::sqrt(y));rows.push_back(100+i);source.push_back(i+1);
    }
    m.columns={std::make_shared<const std::vector<double>>(std::move(v)),std::make_shared<const std::vector<double>>(std::move(c))};
    m.rowIds=std::make_shared<const std::vector<Id>>(std::move(rows));m.metadata.source_rows=std::make_shared<const std::vector<std::size_t>>(std::move(source));return m;
}
inline AnalysisSettings Settings() {
    AnalysisSettings o;o.type="CV";o.measurement_id=1;o.material="ProPho-compat";o.range_V={-.6,.6};o.xd_source="manual";o.xd_manual_m=1e-6;o.xd_description="Independent reference";o.cv_range=CVRangeSettings{};
    o.present={"type","measurement_id","material","range_V","xd_source","xd_manual_m","xd_description","cv_range"};return o;
}
inline Project ProjectWithCV() {
    const auto m=Measurement();ImportedMeasurement imported;imported.metadata=m.metadata;imported.columns=m.columns;
    ImportedSample sample;sample.name="Synthetic CV";sample.areaM2=1e-6;sample.measurements.push_back(std::move(imported));
    ImportData data;data.metadata={{"historical",Json::array()}};data.bundle=true;data.samples.push_back(std::move(sample));Project p;BundleChange change(p,data);return p;
}
}
