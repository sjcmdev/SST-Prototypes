#pragma once
#include "Domain/CapLabSpectroscopy.hpp"
#include "Domain/CapLabBundleImport.hpp"
#include <cmath>
#include <random>

namespace SST::Prototypes::CapLab::ASFixture {
// C(f) = C_inf + sum dC_k / (1 + (f/f_k)^2): -dC/dln f is sech^2-shaped, symmetric in ln f about f_k (independent of any kernel).
inline AnalysisMeasurementData MeasurementFrom(const std::vector<std::pair<double,double>>& relaxations,double noiseC=2e-12,double temperature=200,unsigned seed=5,Id id=1) {
    std::mt19937 rng(seed);std::normal_distribution<double> gauss(0,1);
    AnalysisMeasurementData m;m.metadata.id=id;m.metadata.sample_id=2;m.metadata.area_m2=1e-6;m.metadata.kind="FrequencySweep";m.metadata.variant="C_G";
    m.metadata.names={"f","C","G"};m.metadata.units={"Hz","F","S"};m.metadata.temperature_K=temperature;m.metadata.profile="synthetic_as";
    m.metadata.source="synthetic.as";m.metadata.sha256="synthetic-as";
    std::vector<double> f,c,g;std::vector<Id> rows;std::vector<std::size_t> source;
    for(int i=0;i<60;++i){
        const double hz=1e2*std::pow(1e5,static_cast<double>(i)/59);double cap=1e-9;
        for(const auto& [fk,delta]:relaxations)cap+=delta/(1+(hz/fk)*(hz/fk));
        f.push_back(hz);c.push_back(cap+noiseC*gauss(rng));g.push_back(1e-6);rows.push_back(100+i);source.push_back(i+1);
    }
    m.metadata.present={"id","sample_id","area_m2","kind","profile","temperature_K","names","units","source","sha256","source_rows","variant","frequency_Hz"};
    m.columns={std::make_shared<const std::vector<double>>(f),std::make_shared<const std::vector<double>>(c),std::make_shared<const std::vector<double>>(g)};
    m.rowIds=std::make_shared<const std::vector<Id>>(rows);m.metadata.source_rows=std::make_shared<const std::vector<std::size_t>>(source);
    return m;
}
// True emission of the synthetic series: an Arrhenius trap, f_t = 3e3 Hz at 200 K, Ea = 0.15 eV, f ~ T^2 exp(-Ea/kT).
inline double SeriesTrueFrequency(double T) {return 3e3*(T/200)*(T/200)*std::exp(0.15/8.617333262e-5*(1./200-1./T));}
// n temperatures of one sample (f_t(T) = SeriesTrueFrequency, amplitude 1 nF): a synthetic AS series for batch / branch tests.
inline Project ProjectWithSeries(int n,std::initializer_list<std::pair<double,double>> extra={},const std::vector<AnalysisMeasurementData>& more={}) {
    ImportedSample sample;sample.name="Synthetic AS series";sample.areaM2=1e-6;
    for(int k=0;k<n;++k) {
        const double t=160+20.*k;std::vector<std::pair<double,double>> relaxations{{SeriesTrueFrequency(t),1e-9}};
        for(const auto& e:extra)relaxations.push_back(e);
        const auto m=MeasurementFrom(relaxations,2e-12,t,static_cast<unsigned>(7+k),static_cast<Id>(1+k));
        ImportedMeasurement imported;imported.metadata=m.metadata;imported.columns=m.columns;sample.measurements.push_back(std::move(imported));
    }
    for(const auto& m:more){ImportedMeasurement imported;imported.metadata=m.metadata;imported.columns=m.columns;sample.measurements.push_back(std::move(imported));}   // e.g. CV sweeps of the same sample
    ImportData data;data.metadata.include("historical");data.bundle=true;data.samples.push_back(std::move(sample));Project p;BundleChange change(p,data);return p;
}
inline AnalysisMeasurementData Measurement(std::initializer_list<std::pair<double,double>> relaxations,double noiseC=2e-12,double temperature=200,unsigned seed=5,Id id=1) {
    return MeasurementFrom(std::vector<std::pair<double,double>>(relaxations),noiseC,temperature,seed,id);
}
inline Project ProjectWithAS(std::initializer_list<std::pair<double,double>> relaxations={{2e3,1e-9},{3e5,8e-10}}) {
    const auto m=Measurement(relaxations);ImportedMeasurement imported;imported.metadata=m.metadata;imported.columns=m.columns;
    ImportedSample sample;sample.name="Synthetic AS";sample.areaM2=1e-6;sample.measurements.push_back(std::move(imported));
    ImportData data;data.metadata.include("historical");data.bundle=true;data.samples.push_back(std::move(sample));Project p;BundleChange change(p,data);return p;
}
}
