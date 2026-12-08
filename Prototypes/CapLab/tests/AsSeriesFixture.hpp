#pragma once
#include "Domain/CapLabSpectroscopy.hpp"
#include "Domain/CapLabBundleImport.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

// Real owner series #133 (annealed 250 C, 10.7 mm^2): 34 AS acquisitions, f / C / Rp, one file per temperature
// (two files at 140 K). Read straight from tests/fixtures/as133; temperature comes from the file name.
namespace SST::Prototypes::CapLab::AsSeries {
inline std::filesystem::path Directory() {
    return std::filesystem::path(SST_PROTOTYPE_PYTHON_ROOT).parent_path()/"tests/fixtures/as133";
}
inline std::vector<std::filesystem::path> Files() {
    std::vector<std::filesystem::path> files;
    for(const auto& entry:std::filesystem::directory_iterator(Directory()))if(entry.path().extension()==".dat")files.push_back(entry.path());
    auto temperature=[](const std::filesystem::path& p){
        std::smatch m;const auto name=p.filename().string();std::regex_search(name,m,std::regex("_(\\d+)K_REL"));return std::stod(m[1]);};
    std::sort(files.begin(),files.end(),[&](const auto& a,const auto& b){
        const double ta=temperature(a),tb=temperature(b);return ta!=tb?ta<tb:a.filename().string()<b.filename().string();});
    return files;
}
inline AnalysisMeasurementData Load(const std::filesystem::path& path,Id id,Id sample=2) {
    AnalysisMeasurementData m;
    m.metadata.id=id;m.metadata.sample_id=sample;m.metadata.area_m2=10.7e-6;m.metadata.kind="FrequencySweep";m.metadata.variant="Cp_Rp";
    m.metadata.names={"f","C","Rp"};m.metadata.units={"Hz","F","Ohm"};m.metadata.profile="lab_as_cp_rp";
    const auto name=path.filename().string();std::smatch match;std::regex_search(name,match,std::regex("_(\\d+)K_REL"));
    m.metadata.temperature_K=std::stod(match[1]);m.metadata.source=name;m.metadata.sha256="as133-"+name;
    m.metadata.present={"id","sample_id","area_m2","kind","profile","temperature_K","names","units","source","sha256","source_rows","variant"};
    std::ifstream in(path);std::string line;std::vector<double> f,c,rp;std::vector<Id> rows;std::vector<std::size_t> source;
    while(std::getline(in,line)) {
        std::istringstream s(line);double a,b,r;
        if(!(s>>a>>b>>r))continue;
        f.push_back(a);c.push_back(b);rp.push_back(r);rows.push_back(id*1000+f.size());source.push_back(f.size());
    }
    m.columns={std::make_shared<const std::vector<double>>(f),std::make_shared<const std::vector<double>>(c),std::make_shared<const std::vector<double>>(rp)};
    m.rowIds=std::make_shared<const std::vector<Id>>(rows);m.metadata.source_rows=std::make_shared<const std::vector<std::size_t>>(source);
    return m;
}
inline std::vector<AnalysisMeasurementData> LoadAll() {
    std::vector<AnalysisMeasurementData> out;Id id=1;
    for(const auto& file:Files())out.push_back(Load(file,id++));
    return out;
}
}
