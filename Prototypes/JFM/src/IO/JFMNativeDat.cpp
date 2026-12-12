#include "Core/dspch.hpp"
#include "IO/JFMNativeDat.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "Core/IO/ImportPreview.hpp"
#include <sst/plotlab/Extensions.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <regex>

namespace SST::Prototypes::JFM {
namespace {
std::optional<double> Temperature(std::string value) {
    static const std::regex pattern(R"((?:^|[^A-Za-z0-9])([-+]?\d+(?:[.,]\d+)?)\s*(?:°|\xC2\xB0)?\s*([KC])\b)", std::regex::icase);
    // Same label rule as JFMLegacyImport FindTemperature (batch_t5 is not a temperature).
    static const std::regex fallback(R"((?:(?:^|[^A-Za-z0-9_])[Tt]|_T|(?:^|[^A-Za-z0-9])[Tt][Ee][Mm][Pp](?:[Ee][Rr][Aa][Tt][Uu][Rr][Ee])?)\s*[_:= -]?\s*([-+]?\d+(?:[.,]\d+)?))");
    std::smatch match;
    const bool unit = std::regex_search(value, match, pattern);
    if (!unit && !std::regex_search(value, match, fallback)) return {};
    auto number = match[1].str();
    std::replace(number.begin(), number.end(), ',', '.');
    double kelvin = 0;
    const auto parsed = std::from_chars(number.data(), number.data() + number.size(), kelvin);
    if (unit && (match[2].str() == "C" || match[2].str() == "c")) kelvin += 273.15;
    if (parsed.ec != std::errc{} || !std::isfinite(kelvin) || kelvin <= 0) return {};
    return kelvin;
}
}
void ApplyJFMImportMetadata(JFMCharacteristicInfo& pi,const Path& path,const std::string& header,const JFMImportOptions& options,bool sampleOnly,bool useParsedTemperature,bool includeHeaderTemperature) {
    namespace pl = sst::plotlab;
    auto recipe = options.measurementProfile.value_or(pl::ImportRecipe{});
    auto unresolvedRecipe = recipe; unresolvedRecipe.resolutions.clear();
    pi.importMetadata = pl::extractImportMetadata(header, path.Utf8(), unresolvedRecipe);
    auto field = std::find_if(pi.importMetadata.begin(),pi.importMetadata.end(),[](const auto& f){return f.name=="temperature" || f.name=="temperature_K";});
    if (field == pi.importMetadata.end() && options.temperatureExtraction != "off" && useParsedTemperature) {
        pi.importMetadata.push_back({"temperature_K","K"}); field=std::prev(pi.importMetadata.end());
        if (pi.temperatureK) field->candidates.push_back({*pi.temperatureK,"jfm.temperature",pi.temperatureSource,pi.temperatureSource=="filename"?pl::MetadataSource::FileStem:pi.temperatureSource=="path"?pl::MetadataSource::ParentFolder:pl::MetadataSource::HeaderKey});
    }
    if (field != pi.importMetadata.end() && options.temperatureExtraction != "off") {
        if(auto t=Temperature(path.filename().Utf8());t && std::none_of(field->candidates.begin(),field->candidates.end(),[&](const auto& c){return c.source==pl::MetadataSource::FileStem && c.value==pl::MetadataValue{*t};}))field->candidates.push_back({*t,"jfm.filename_temperature","filename",pl::MetadataSource::FileStem});
        if (auto t=includeHeaderTemperature?Temperature(header):std::optional<double>{}) field->candidates.push_back({*t,"jfm.header_temperature","header",pl::MetadataSource::HeaderKey});
    }
    if(field!=pi.importMetadata.end())if(auto t=options.seriesTemperaturesK.find(path.Utf8()+"|"+pi.sourceRecordKey);t!=options.seriesTemperaturesK.end()) {
        std::erase_if(recipe.resolutions,[&](const auto& v){return v.path==path.Utf8() && v.field==field->name;});
        recipe.resolutions.push_back({path.Utf8(),field->name,{},"Manual series temperature",pl::MetadataValue{t->second}});
    }
    pi.importMetadata = pl::resolveImportMetadata(std::move(pi.importMetadata),path.Utf8(),recipe);
    if(!sampleOnly)for(const auto& rule:recipe.variables)if(rule.required) {
        const auto f=std::find_if(pi.importMetadata.begin(),pi.importMetadata.end(),[&](const auto& field){return field.name==rule.field;});
        if(f==pi.importMetadata.end() || f->status==pl::MetadataStatus::Missing)throw std::runtime_error("Required metadata missing: "+rule.field);
    }
    for (const auto& f:pi.importMetadata) {
        if (f.status == pl::MetadataStatus::Conflict && !sampleOnly) throw std::runtime_error("Metadata conflict: " + f.name + "; choose a candidate in Import Measurements.");
        if ((f.name=="temperature" || f.name=="temperature_K") && f.value && std::holds_alternative<double>(*f.value)) {
            if(!f.units.empty() && f.units!="K")throw std::invalid_argument("Temperature metadata requires K; explicit unit conversion belongs in the source parser.");
            const double t=std::get<double>(*f.value);
            if (!std::isfinite(t) || t<=0) throw std::invalid_argument("Temperature must be positive in K.");
            const bool changed=!pi.temperatureK || *pi.temperatureK!=t;
            pi.temperatureK=t;
            if(!f.resolution.empty())pi.temperatureSource="reviewed";
            else if(changed)pi.temperatureSource=f.status==pl::MetadataStatus::Confirmed?"profile_confirmed":"profile_extracted";
        }
    }
    if(auto t=options.seriesTemperaturesK.find(path.Utf8()+"|"+pi.sourceRecordKey);t!=options.seriesTemperaturesK.end()) {
        if(!std::isfinite(t->second) || t->second<=0) throw std::invalid_argument("Manual temperature must be positive in K.");
        pi.temperatureK=t->second;pi.temperatureSource="manual";
    }
    pi.qc.hasMissingTemperature=!pi.temperatureK;
    std::erase(pi.qc.warnings,"temperature_missing");
    if(!pi.temperatureK)pi.qc.warnings.push_back("temperature_missing");
    else pi.metadata["T"]=pi.metadata["temperature_K"]=std::to_string(*pi.temperatureK);
    pi.metadata["temperature_source"]=pi.temperatureSource;
}
bool CanImportNativeDat(const std::vector<Path>& paths, const JFMImportOptions& options) {
    if (options.parser != "auto" && options.parser != "dat") return false;
    // Custom naming/variable rules remain with the scripted parser until a shared typed metadata evaluator exists.
    if ((!options.namePattern.empty() && options.namePattern != "{stem}") || !options.shortNamePattern.empty()
        || !options.customVariables.empty() || !options.customScriptPath.empty()) return false;
    return std::all_of(paths.begin(), paths.end(), [](const auto& path) {
        auto extension = path.extension().Utf8();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return std::tolower(c); });
        return extension == ".dat" || extension == ".tsv";
    });
}
Result<JFMImportBatchResult> ImportNativeDat(const std::vector<Path>& paths, const JFMImportOptions& options,
                                           const JFMPythonImportBridge::ProgressCallback& progress, bool sampleOnly) {
    JFMImportBatchResult batch;
    for (const auto& path : paths) try {
        std::string text, error;
        if(options.measurementProfile) {
            const auto& profile=*options.measurementProfile;const bool hzb=profile.reference=="builtin:hzb-ivt-v1";
            if(profile.encoding!="UTF-8" || sst::plotlab::hasImportHooks(profile) || profile.preambleLines || !profile.options.extra.empty() ||
               (!hzb && (!profile.mapping.empty() || profile.options.header!=sst::plotlab::RowMode::Detect || profile.options.units!=sst::plotlab::RowMode::Detect)) ||
               (hzb && (profile.mapping!=sst::plotlab::hzbImportRecipe().mapping || profile.options.header!=sst::plotlab::RowMode::Absent || profile.options.units!=sst::plotlab::RowMode::Absent)))
                throw std::invalid_argument("Unsupported measurement profile layout/hooks for the JFM DAT adapter; use metadata rules or the HZB preset.");
        }
        if (sampleOnly) text = ReadImportSample(path);
        else if (!TextFileIO::Load(path, text, error)) throw std::runtime_error(error);
        std::string numeric, header, columnHeader;
        std::vector<std::size_t> blocks;
        std::vector<std::optional<double>> blockTemperatures(1);
        std::size_t block = 0;
        bool separator = false;
        for (std::size_t begin = 0; begin < text.size();) {
            const auto end = text.find('\n', begin);
            auto line = text.substr(begin, end == std::string::npos ? end : end - begin);
            begin = end == std::string::npos ? text.size() : end + 1;
            const auto first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos) { separator = !blocks.empty() && blocks.back()==block; continue; }
            const char c = line[first];
            if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
                if (separator) { ++block; blockTemperatures.push_back({}); separator = false; }
                blocks.push_back(block); numeric += line + '\n';
                if (sampleOnly && blocks.size() == 512) break;
            }
            else {
                if (!blocks.empty() && blocks.back()==block) separator = true;
                if (auto t = (c=='#' || c=='%' || line.compare(first,2,"//")==0) ? Temperature(line) : std::optional<double>{}) {
                    if (separator) { ++block; blockTemperatures.push_back(t); separator = false; }
                    else blockTemperatures[block] = t;
                }
                header += line + '\n';
                if (numeric.empty() && c != '#' && c != '%' && line.compare(first,2,"//") != 0) columnHeader = line;
                else if (!numeric.empty() && c != '#' && c != '%' && line.compare(first,2,"//") != 0)
                    throw std::runtime_error("Non-numeric line inside data. Choose dat_python for permissive scripted parsing.");
            }
        }
        sst::plotlab::ImportOptions dialect;
        if(options.measurementProfile){dialect.delimiter=options.measurementProfile->options.delimiter;dialect.decimal=options.measurementProfile->options.decimal;}
        if (!options.delimiter.empty()) {
            if (options.delimiter.size() != 1) throw std::invalid_argument("Delimiter must be one character.");
            dialect.delimiter = options.delimiter.front();
        } else if(!dialect.delimiter) dialect.delimiter = numeric.find(';') != std::string::npos ? ';' : ' ';
        if (options.decimalSeparator != "auto") {
            if (options.decimalSeparator != "." && options.decimalSeparator != ",") throw std::invalid_argument("Invalid decimal separator.");
            dialect.decimal = options.decimalSeparator.front();
        }
        dialect.header = columnHeader.empty() ? sst::plotlab::RowMode::Absent : sst::plotlab::RowMode::Present;
        dialect.units = sst::plotlab::RowMode::Absent;
        auto table = sst::plotlab::CsvImporter{}.read(columnHeader.empty() ? numeric : columnHeader + '\n' + numeric, dialect, {});
        if (table.columns.size() < 2) throw std::runtime_error("Expected voltage and current columns.");
        for (const auto& column : table.columns)
            if (!std::holds_alternative<std::vector<double>>(column.values())) throw std::runtime_error("Non-numeric values in a data column.");
        JFMCharacteristic curve;
        auto& info = curve.info;
        info.name = Path::FromResolved(path.Native().stem()).Utf8(); info.sourcePath = path; info.sourceRecordKey = "0"; info.parser = "dat";
        info.importOptions = options; info.importOptions.parser = "dat";
        info.metadata = {{"stem", info.name}, {"file_name", path.filename().Utf8()}, {"source_path", path.Utf8()},
                         {"folder", path.parent_path().filename().Utf8()}, {"folder_path", path.parent_path().Utf8()}, {"parser", "dat"}};
        const auto detect = [&](const std::string& value, const char* source) {
            if(auto t=Temperature(value)) {info.temperatureK=t;info.temperatureSource=source;return true;}
            return false;
        };
        if (options.temperatureExtraction != "off") {
            if (options.temperatureExtraction != "header") {
                auto part = path;
                for (int depth = 0; depth < 9 && !part.Empty(); ++depth) {
                    if (detect(part.filename().Utf8(), depth == 0 ? "filename" : "path")) break;
                    const auto parent = part.parent_path(); if (part == parent) break; part = parent;
                }
            }

        }
        info.qc.hasMissingTemperature = !info.temperatureK;
        if (!info.temperatureK) info.qc.warnings.push_back("temperature_missing");
        std::optional<std::size_t> currentRole, densityRole;
        for (std::size_t i = 0; i < table.columns.size(); ++i) {
            auto name = columnHeader.empty() ? "col_" + std::to_string(i) : table.names[i];
            auto lower = name; std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
            std::string role = "value";
            if (i == 0 || lower.find("volt") != std::string::npos || lower == "v" || lower == "u") { role = "voltage"; }
            else if (lower.find("density") != std::string::npos || lower == "j") { role = "current_density"; if (!densityRole) densityRole = i; }
            else if (lower.find("current") != std::string::npos || lower == "i" || lower == "a") { role = "current"; if (!currentRole) currentRole = i; }
            info.columns.push_back({std::move(name), table.columns[i].units, std::move(role)});
        }
        const auto currentColumn = currentRole.value_or(1);
        const auto values = [&](std::size_t c) -> const std::vector<double>& { return std::get<std::vector<double>>(table.columns[c].values()); };
        std::optional<std::size_t> tcol;
        std::vector<std::size_t> vcols{0};
        for (std::size_t c=1;c<info.columns.size();++c) {
            auto n=info.columns[c].name;
            std::transform(n.begin(),n.end(),n.begin(),[](unsigned char ch){return std::tolower(ch);});
            if (n=="t" || n=="t_k" || n=="t_c" || n.find("temp")==0) tcol=c;
            if (n=="v" || n.find("voltage")==0 || (n.size()>1 && n[0]=='v' && std::isdigit(n[1]))) vcols.push_back(c);
        }
        auto layout=options.measurementProfile && options.measurementProfile->reference=="builtin:hzb-ivt-v1" ? std::string("single") : options.seriesLayout;
        if(layout=="auto") layout=tcol?"long":vcols.size()>1?"pairs":block>0?"blocks":table.columns.size()>2 && !densityRole?"wide":"sweeps";
        if(layout!="single" && layout!="sweeps" && layout!="wide" && layout!="blocks" && layout!="long" && layout!="pairs") throw std::invalid_argument("Unknown series layout.");
        if(layout=="long" && !tcol) throw std::invalid_argument("Long layout requires a T column.");
        if(layout=="pairs" && table.columns.size()%2) throw std::invalid_argument("Column pairs require an even column count.");
        if(blocks.empty() || blocks.size()!=values(0).size()) throw std::runtime_error("Inconsistent numeric rows.");
        std::vector<std::pair<std::size_t,std::size_t>> pairs;
        if(layout=="pairs") for(std::size_t c=0;c<table.columns.size();c+=2) pairs.emplace_back(c,c+1);
        else if(layout=="wide") {
            for(std::size_t c=1;c<table.columns.size();++c) if(c!=tcol && c!=densityRole) pairs.emplace_back(0,c);
        } else pairs.emplace_back(0,currentColumn);
        std::vector<JFMCharacteristic> series;
        for(const auto [vc,ic]:pairs) {
            std::vector<std::vector<std::size_t>> groups;
            std::vector<double> temperatures;
            for(std::size_t r=0;r<values(vc).size();++r) {
                std::size_t g=0;
                if(layout=="long") {
                    const auto t=values(*tcol)[r];
                    if(!std::isfinite(t)) throw std::runtime_error("Invalid temperature column.");
                    for(;g<temperatures.size();++g) if(std::abs(temperatures[g]-t)<=1e-6*std::max(1.0,std::abs(t))) break;
                    if(g==temperatures.size()) {temperatures.push_back(t);groups.emplace_back();}
                } else if(layout=="blocks") {g=blocks[r];if(groups.size()<=g) groups.resize(g+1);}
                else if(groups.empty()) groups.emplace_back();
                groups[g].push_back(r);
            }
            for(std::size_t g=0;g<groups.size();++g) {
                const auto& rows=groups[g];if(rows.empty()) continue;
                std::vector<std::vector<std::size_t>> sweeps(1);
                int direction=0;
                for(std::size_t k=0;k<rows.size();++k) {
                    const auto r=rows[k];
                    if(k && (layout=="sweeps" || layout=="long" || layout=="blocks")) {
                        const double delta=values(vc)[r]-values(vc)[rows[k-1]];
                        const int sign=(delta>1e-12)-(delta< -1e-12);
                        if(sign && direction && sign!=direction) {
                            const bool reset=sweeps.back().size()>1 && std::abs(values(vc)[r]-values(vc)[sweeps.back().front()])<1e-9;
                            if(reset || options.splitForwardReverse) {
                                sweeps.emplace_back();if(!reset) sweeps.back().push_back(rows[k-1]);direction=reset?0:sign;
                                sweeps.back().push_back(r);continue;
                            }
                        }
                        if(sign) direction=sign;
                    }
                    sweeps.back().push_back(r);
                }
                for(std::size_t s=0;s<sweeps.size();++s) {
                    JFMCharacteristic part;part.info=info;
                    auto& pi=part.info;
                    pi.importOptions.seriesLayout=layout;
                    pi.sourceRecordKey=layout+":"+std::to_string(vc)+":"+std::to_string(ic)+":"+std::to_string(g)+":"+std::to_string(s);
                    pi.metadata["series_layout"]=layout;
                    pi.metadata["series_label"]=(pairs.size()>1?info.columns[ic].name+" ":"")+std::string("sweep ")+std::to_string(s+1);
                    if(groups.size()>1) pi.metadata["series_label"]="block "+std::to_string(g+1)+" "+pi.metadata["series_label"];
                    if(options.temperatureExtraction!="off" && options.temperatureExtraction!="filename") {
                        const auto set=[&](std::optional<double> t,const char* source){if(t){pi.temperatureK=t;pi.temperatureSource=source;}};
                        set(Temperature(info.columns[ic].name),"column_header");
                        set(blockTemperatures[blocks[rows.front()]],"block_comment");
                        if(tcol) {
                            double t=values(*tcol)[rows.front()];
                            if(info.columns[*tcol].unit.find('C')!=std::string::npos || info.columns[*tcol].name=="T_C") t+=273.15;
                            if(!std::isfinite(t) || t<=0) throw std::runtime_error("Temperature must be positive in K.");
                            set(t,"column");
                        }
                    }
                    for(auto r:sweeps[s]) {
                        part.data.voltage.push_back(values(vc)[r]);part.data.current.push_back(values(ic)[r]);
                        if (densityRole) part.data.currentDensity.push_back(values(*densityRole)[r]);
                    }
                    pi.sweep.pointCount=part.data.voltage.size();pi.sweep.vStart=part.data.voltage.front();pi.sweep.vStop=part.data.voltage.back();
                    const bool up=std::is_sorted(part.data.voltage.begin(),part.data.voltage.end());
                    const bool down=std::is_sorted(part.data.voltage.rbegin(),part.data.voltage.rend());
                    pi.sweep.direction=up?"increasing":down?"decreasing":"non_monotonic";
                    pi.qc.nonMonotonicSweep=!up && !down;
                    pi.qc.warnings.clear();if(pi.qc.nonMonotonicSweep) pi.qc.warnings.push_back("non_monotonic_sweep");
                    series.push_back(std::move(part));
                }
            }
        }
        for(auto& part:series) {
            auto& pi=part.info;
            if(series.size()==1)pi.sourceRecordKey="0";
            ApplyJFMImportMetadata(pi,path,header,options,sampleOnly,series.size()==1 || pi.temperatureSource=="filename" || pi.temperatureSource=="path",block==0);
            if(series.size()>1) pi.name+=" · "+pi.metadata["series_label"];
            batch.warnings.insert(batch.warnings.end(),pi.qc.warnings.begin(),pi.qc.warnings.end());
            batch.characteristics.push_back(std::move(part));
        }
        if (progress) progress(batch.characteristics.size(), paths.size(), path.filename().Utf8());
    } catch (const std::exception& error) {
        return StructuredError{ErrorCategory::IO, Severity::Error, "Could not import " + path.filename().Utf8(),
            path.Utf8() + ": " + error.what(), "Check the source path, numeric columns and delimiter; choose dat_python for scripted parsing.",
            "JFMNativeDat", std::string_view(error.what()).starts_with("Metadata conflict:") ? "import.metadata_conflict" : "jfm.import.dat"};
    }
    return batch;
}
}
