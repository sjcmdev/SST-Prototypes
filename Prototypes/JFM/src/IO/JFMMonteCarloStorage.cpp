#include "Core/dspch.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include <sst/hdf5/storage.hpp>
#include <cmath>
#include <sstream>
#include <iomanip>
#include "Core/IO/TextFileIO.hpp"
#include "Analysis/JFMFitEngine.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "Core/JobSystem/JobSystemTypes.hpp"
#include <limits>

namespace SST::Prototypes::JFM {
namespace {
StructuredError StorageError(const std::exception& e) {
    return {ErrorCategory::IO, Severity::Error, "Monte Carlo samples could not be saved or read.",
        e.what(), "Keep the result open and retry, or save the project to a writable directory.", "JFM", "jfm.mc.storage"};
}
constexpr std::size_t SampleFields = 15;
int Integer(double value) {
    if (!std::isfinite(value) || value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max() || value != std::trunc(value))
        throw std::runtime_error("Invalid integer in MC sample dataset.");
    return static_cast<int>(value);
}
}

Result<void> SaveJFMMonteCarloHdf5(const Path& file, const JFMMonteCarloResult& result, const std::function<void()>& checkpoint) {
    try {
        const auto points = result.voltage.size(), parameters = result.parameterNames.size();
        if (result.samples.empty() || !parameters || parameters > 8 || !points || result.idealCurrent.size() != points
            || (!result.currentSigma.empty() && result.currentSigma.size() != points)
            || (result.noiseSeed && result.noiseAmplitude.size() != points)
            || (!result.noisePointIndices.empty() && (!result.noiseSeed || result.noiseRecipeVersion!=2 || result.noisePointIndices.size()!=points
                || std::any_of(result.noisePointIndices.begin(),result.noisePointIndices.end(),[](int i){return i<0;})))
            || (result.noiseRecipeVersion!=1 && result.noiseRecipeVersion!=2)
            || result.noisyCurrent.size() % points != 0 || result.noisyCurrent.size()/points > result.samples.size())
            throw std::runtime_error("Inconsistent MC sample dimensions.");
        sst::hdf5::Attributes attributes{{"schema", result.firstSampleId ? "jfm.mc.3" : result.noiseSeed && result.noiseRecipeVersion==2 ? "jfm.mc.2" : "jfm.mc.1"}, {"parameter_count", std::to_string(parameters)},
            {"free_parameter_count", std::to_string(result.freeParameterCount)}, {"confidence_available", result.confidenceAvailable ? "1" : "0"},
            {"noise_seed", result.noiseSeed ? std::to_string(*result.noiseSeed) : ""},
            {"noise_recipe_version", std::to_string(result.noiseRecipeVersion)},
            {"has_sigma", result.currentSigma.empty() ? "0" : "1"}, {"has_noise", result.noisyCurrent.empty() ? "0" : "1"}};
        if(result.firstSampleId) {
            if(result.noiseRecipeVersion!=2 || !result.noiseSeed || *result.firstSampleId>INT32_MAX
                || result.samples.size()>std::uint64_t{INT32_MAX}+1-*result.firstSampleId)
                throw std::runtime_error("Invalid campaign chunk RNG range.");
            attributes["first_sample_id"]=std::to_string(*result.firstSampleId);
        }
        // Old readers must reject counter mappings instead of silently replaying different noise.
        if(!result.noisePointIndices.empty())attributes["schema"]="jfm.mc.4";
        if(!result.determinability.empty())attributes["schema"]="jfm.mc.6";
        attributes["point_minimum_status"]=std::to_string(static_cast<int>(result.pointMinimumStatus));
        attributes["estimator_parity"]=result.estimatorParity?"1":"0";
        attributes["adopted_lower_minima"]=std::to_string(result.adoptedLowerMinima);
        if(result.fitPointCount>0)attributes["fit_point_count"]=std::to_string(result.fitPointCount);
        for (std::size_t i=0; i<parameters; ++i) attributes["parameter_"+std::to_string(i)] = result.parameterNames[i];
        std::vector<double> values;
        std::vector<std::int64_t> ids, diagnostics, restarts, minima, counters;
        values.reserve(result.samples.size()*(parameters+SampleFields));
        std::map<std::string, int> reasons, methods;
        auto dictionary = [&](const std::string& value, std::map<std::string,int>& entries, const char* prefix) {
            const auto [entry, added] = entries.try_emplace(value, static_cast<int>(entries.size()));
            if (added) attributes[std::string(prefix)+std::to_string(entry->second)] = value;
            return static_cast<double>(entry->second);
        };
        for (std::size_t id=0; id<result.samples.size(); ++id) {
            if (checkpoint && id%256 == 0) checkpoint();
            const auto& s=result.samples[id];
            restarts.push_back(s.restartCount);
            minima.push_back(static_cast<int>(s.minimumStatus));
            if (s.parameters.size()!=parameters) throw std::runtime_error("Inconsistent MC parameter count.");
            values.insert(values.end(),s.parameters.begin(),s.parameters.end());
            values.insert(values.end(), {static_cast<double>(result.firstSampleId.value_or(0)+id), s.chiSquared, s.reducedChiSquared, static_cast<double>(s.iterations),
                double(s.converged), double(s.accepted), double(s.solverConverged), dictionary(s.stopReason,reasons,"reason_"),
                dictionary(s.fitMethod,methods,"method_"), double(s.flatDirections), double(s.lmStatus), s.objectiveChiSquared,
                double(s.linearPoints), double(s.logPoints), double(s.usedGpu)});
            if(result.firstSampleId) {
                ids.push_back(static_cast<std::int64_t>(*result.firstSampleId+id));
                diagnostics.insert(diagnostics.end(),{s.iterations,s.converged,s.accepted,s.solverConverged,
                    reasons.at(s.stopReason),methods.at(s.fitMethod),s.flatDirections,s.lmStatus,s.linearPoints,s.logPoints,s.usedGpu});
            }
        }
        attributes["has_restart_count"]="1";
        std::vector<sst::hdf5::Dataset> datasets;
        std::vector<double> classification;
        std::vector<double> profileIntervals;
        if(!result.determinability.empty()) {
            if(result.determinability.size()!=parameters)throw std::runtime_error("Invalid determinability dimensions.");
            for(std::size_t j=0;j<parameters;++j) {
                const auto& p=result.determinability[j];const auto key="determinability_"+std::to_string(j)+"_";
                classification.insert(classification.end(),{double(p.classification),p.relativeCrb.value_or(NAN),double(p.fixed),double(p.profiled),double(p.conductance),
                    p.lower.value_or(NAN),p.upper.value_or(NAN),p.confidence,p.deltaChiSquared});
                profileIntervals.insert(profileIntervals.end(),{double(p.nuisanceBoundary),
                    p.profileInterval68?(*p.profileInterval68)[0]:NAN,p.profileInterval68?(*p.profileInterval68)[1]:NAN,
                    p.profileInterval95?(*p.profileInterval95)[0]:NAN,p.profileInterval95?(*p.profileInterval95)[1]:NAN});
                attributes[key+"reason"]=p.reason;attributes[key+"partners"]=std::to_string(p.couplingPartners.size());
                for(std::size_t k=0;k<p.couplingPartners.size();++k)attributes[key+"partner_"+std::to_string(k)]=p.couplingPartners[k];
            }
            datasets.push_back({"/determinability",{parameters,9},classification,"parameter class and profile coordinates",{},{},0});
            datasets.push_back({"/profile_intervals",{parameters,5},profileIntervals,"nuisance boundary; LR68/LR95 in summary coordinate",{},{},0});
            attributes["has_profile_intervals"]="1";
        }
        attributes["has_minimum_status"]="1";
        datasets.push_back({"/minimum_status",{minima.size()},{},"minimum check status",{},{},0,minima});
        if(!result.noisePointIndices.empty()) {
            if(result.noisePointIndices.size()!=points)throw std::runtime_error("Invalid noise counter mapping.");
            counters.assign(result.noisePointIndices.begin(),result.noisePointIndices.end());
            datasets.push_back({"/noise_point_indices",{points},{},"noise counter",{},{},0,counters});
            attributes["has_noise_point_indices"]="1";
        }
        std::vector<double> bounds;
        if(!result.parameterLowerBounds.empty()) {
            if(result.parameterLowerBounds.size()!=parameters || result.parameterUpperBounds.size()!=parameters || result.parameterFree.size()!=parameters)
                throw std::runtime_error("Invalid MC parameter bounds dimensions.");
            for(std::size_t j=0;j<parameters;++j)bounds.insert(bounds.end(),{result.parameterLowerBounds[j],result.parameterUpperBounds[j],double(result.parameterFree[j])});
            datasets.push_back({"/parameter_bounds",{parameters,3},bounds,"parameter units; free mask",{},{},0});
            attributes["has_parameter_bounds"]="1";
        }
        datasets.push_back({"/restart_count",{restarts.size()},{},"attempted restarts",{},{},0,restarts});
        datasets.push_back({"/samples", {result.samples.size(),parameters+SampleFields}, values, "per parameter; fit input units", {}, {}, 0});
        if(result.firstSampleId) {
            datasets.push_back({"/sample_ids",{ids.size()},{},"global sample ID",{},{},0,ids});
            datasets.push_back({"/diagnostics",{ids.size(),11},{},"integer status/counters/dictionary IDs",{},{},0,diagnostics});
        }
        auto add = [&](const char* id, const std::vector<double>& data, const char* units) {
            if (!data.empty()) datasets.push_back({id, {data.size()}, data, units, {}, {}, 0});
        };
        add("/voltage", result.voltage, "V"); add("/ideal_current",result.idealCurrent,"fit input current units");
        add("/sigma", result.currentSigma,"fit input current units");
        if (result.noiseSeed) add("/noise_amplitude",result.noiseAmplitude,"fit input current units");
        // The seeded recipe reproduces every noisy curve; retain legacy unseeded data verbatim.
        if (!result.noiseSeed) add("/noisy_current",result.noisyCurrent,"fit input current units");
        attributes["has_noise"] = !result.noiseSeed && !result.noisyCurrent.empty() ? "1" : "0";
        std::filesystem::create_directories(file.Native().parent_path());
        sst::hdf5::save(file.Native(),datasets,attributes,checkpoint);
        return {};
    } catch (const JobCancelledException&) { throw; }
      catch (const sst::hdf5::Error& e) { return StorageError(e); }
      catch (const std::runtime_error& e) { return StorageError(e); }
}

Result<JFMMonteCarloResult> ReadJFMMonteCarloHdf5(const Path& file) {
    try {
        auto table=sst::hdf5::read(file.Native(),"/samples");
        const auto& a=table.fileAttributes;
        if (a.at("schema")!="jfm.mc.1" && a.at("schema")!="jfm.mc.2" && a.at("schema")!="jfm.mc.3" && a.at("schema")!="jfm.mc.4" && a.at("schema")!="jfm.mc.5" && a.at("schema")!="jfm.mc.6") throw std::runtime_error("Unsupported MC sample schema.");
        const auto parameters=std::stoull(a.at("parameter_count"));
        if (!parameters || parameters>8 || table.shape.size()!=2 || table.shape[1]!=parameters+SampleFields
            || table.shape[0]>64*1024*1024/sizeof(JFMMonteCarloSample)) throw std::runtime_error("Invalid MC table dimensions.");
        JFMMonteCarloResult result;
        if(a.contains("point_minimum_status")) {
            const int status=std::stoi(a.at("point_minimum_status"));
            if(status<0 || status>2)throw std::runtime_error("Invalid point minimum status.");
            result.pointMinimumStatus=static_cast<JFMMinimumStatus>(status);
        }
        result.estimatorParity=a.contains("estimator_parity") && a.at("estimator_parity")=="1";
        if(a.contains("adopted_lower_minima"))result.adoptedLowerMinima=std::max(0,std::stoi(a.at("adopted_lower_minima")));
        result.freeParameterCount=std::stoi(a.at("free_parameter_count"));
        if (result.freeParameterCount<0 || result.freeParameterCount>parameters) throw std::runtime_error("Invalid MC free parameter count.");
        if(a.contains("fit_point_count")) {
            result.fitPointCount=std::stoi(a.at("fit_point_count"));
            if(result.fitPointCount<0) throw std::runtime_error("Invalid MC fit point count.");
        }
        result.confidenceAvailable=a.at("confidence_available")=="1";
        const auto recipe=a.find("noise_recipe_version");
        if ((recipe!=a.end() && recipe->second!="1" && recipe->second!="2")
            || ((a.at("schema")=="jfm.mc.2" || a.at("schema")=="jfm.mc.3" || a.at("schema")=="jfm.mc.4") && (recipe==a.end() || recipe->second!="2")))
            throw std::runtime_error("Unsupported MC noise recipe.");
        result.noiseRecipeVersion=recipe==a.end() || recipe->second=="1" ? 1 : 2;
        if(a.at("schema")=="jfm.mc.4" && (!a.contains("has_noise_point_indices") || a.at("has_noise_point_indices")!="1"))
            throw std::runtime_error("Missing full-curve noise counter mapping.");
        for (std::size_t i=0;i<parameters;++i) result.parameterNames.push_back(a.at("parameter_"+std::to_string(i)));
        if(a.at("schema")=="jfm.mc.5" || a.at("schema")=="jfm.mc.6") {
            const auto data=sst::hdf5::read(file.Native(),"/determinability");
            if(data.shape!=sst::hdf5::Shape{parameters,9})throw std::runtime_error("Invalid determinability dimensions.");
            for(std::size_t j=0;j<parameters;++j) {
                const auto* v=data.values.data()+j*9;JFMParameterDeterminability p;
                const int classification=Integer(v[0]);
                if(classification<0 || classification>3 || (v[2]!=0 && v[2]!=1) || (v[3]!=0 && v[3]!=1) || (v[4]!=0 && v[4]!=1)
                    || !(v[7]>0 && v[7]<1) || !(v[8]>0) || !std::isfinite(v[8]))throw std::runtime_error("Invalid parameter classification.");
                p.classification=static_cast<JFMParameterClass>(classification);p.fixed=v[2]!=0;p.profiled=v[3]!=0;p.conductance=v[4]!=0;
                if(std::isfinite(v[1]))p.relativeCrb=v[1];
                if(std::isfinite(v[5]))p.lower=v[5];
                if(std::isfinite(v[6]))p.upper=v[6];
                if((!std::isfinite(v[1]) && !std::isnan(v[1])) || (!std::isfinite(v[5]) && !std::isnan(v[5])) || (!std::isfinite(v[6]) && !std::isnan(v[6]))
                    || (p.relativeCrb && *p.relativeCrb<0) || (p.lower && p.upper && *p.lower>*p.upper)
                    || (p.conductance && ((p.lower && *p.lower<0) || (p.upper && *p.upper<0))))throw std::runtime_error("Invalid profile interval.");
                p.lowerClosed=p.lower.has_value();p.upperClosed=p.upper.has_value();p.confidence=v[7];p.deltaChiSquared=v[8];
                const auto key="determinability_"+std::to_string(j)+"_";p.reason=a.at(key+"reason");
                const auto partners=std::stoull(a.at(key+"partners"));if(partners>7)throw std::runtime_error("Invalid coupling partners.");
                for(std::size_t k=0;k<partners;++k)p.couplingPartners.push_back(a.at(key+"partner_"+std::to_string(k)));
                result.determinability.push_back(std::move(p));
            }
        }
        auto read=[&](const char* id) { return sst::hdf5::read(file.Native(),id).values; };
        if(a.contains("has_profile_intervals") && a.at("has_profile_intervals")=="1") {
            const auto data=sst::hdf5::read(file.Native(),"/profile_intervals");
            if(result.determinability.size()!=parameters || data.shape!=sst::hdf5::Shape{parameters,5})throw std::runtime_error("Invalid profile interval dimensions.");
            for(std::size_t j=0;j<parameters;++j) {
                auto& p=result.determinability[j];const auto* v=data.values.data()+5*j;
                if(v[0]!=0 && v[0]!=1)throw std::runtime_error("Invalid nuisance boundary flag.");
                p.nuisanceBoundary=v[0]!=0;
                for(int level=0;level<2;++level) {
                    const double lo=v[1+2*level],hi=v[2+2*level];
                    if(std::isnan(lo) && std::isnan(hi))continue;
                    if(!std::isfinite(lo) || !std::isfinite(hi) || lo>hi || (p.conductance && lo<0))throw std::runtime_error("Invalid nuisance profile interval.");
                    (level==0?p.profileInterval68:p.profileInterval95)=std::array<double,2>{lo,hi};
                }
            }
        }
        result.voltage=read("/voltage"); result.idealCurrent=read("/ideal_current");
        if (a.at("has_sigma")=="1") result.currentSigma=read("/sigma");
        if (!a.at("noise_seed").empty()) { result.noiseSeed=std::stoull(a.at("noise_seed")); result.noiseAmplitude=read("/noise_amplitude"); }
        if (a.at("has_noise")=="1") result.noisyCurrent=read("/noisy_current");
        const auto points=result.voltage.size();
        if(a.contains("has_noise_point_indices") && a.at("has_noise_point_indices")=="1") {
            auto counters=sst::hdf5::readIntegers(file.Native(),"/noise_point_indices");
            if(counters.shape!=sst::hdf5::Shape{points})throw std::runtime_error("Invalid noise counter dimensions.");
            for(auto i:counters.values) {
                if(i<0 || i>INT32_MAX)throw std::runtime_error("Invalid noise counter.");
                result.noisePointIndices.push_back(static_cast<int>(i));
            }
        }
        if (!points || result.idealCurrent.size()!=points || (!result.currentSigma.empty() && result.currentSigma.size()!=points)
            || (result.noiseSeed && result.noiseAmplitude.size()!=points) || result.noisyCurrent.size()%points!=0
            || result.noisyCurrent.size()/points>table.shape[0]) throw std::runtime_error("Invalid MC curve dimensions.");
        std::vector<std::int64_t> ids, diagnostics;
        if(a.at("schema")=="jfm.mc.3" || a.contains("first_sample_id")) {
            result.firstSampleId=std::stoull(a.at("first_sample_id"));
            if(!result.noiseSeed || *result.firstSampleId>INT32_MAX || table.shape[0]>std::uint64_t{INT32_MAX}+1-*result.firstSampleId)
                throw std::runtime_error("Invalid campaign sample range.");
            auto idData=sst::hdf5::readIntegers(file.Native(),"/sample_ids");
            auto statusData=sst::hdf5::readIntegers(file.Native(),"/diagnostics");
            if(idData.shape!=sst::hdf5::Shape{table.shape[0]} || statusData.shape!=sst::hdf5::Shape{table.shape[0],11})
                throw std::runtime_error("Invalid campaign integer dataset dimensions.");
            ids=std::move(idData.values);diagnostics=std::move(statusData.values);
        }
        std::vector<std::int64_t> restarts(table.shape[0],0);
        std::vector<std::int64_t> minima(table.shape[0],0);
        if(a.contains("has_minimum_status") && a.at("has_minimum_status")=="1") {
            auto data=sst::hdf5::readIntegers(file.Native(),"/minimum_status");
            if(data.shape!=sst::hdf5::Shape{table.shape[0]})throw std::runtime_error("Invalid minimum status dimensions.");
            minima=std::move(data.values);
        }
        if (a.contains("has_restart_count") && a.at("has_restart_count")=="1") {
            auto data=sst::hdf5::readIntegers(file.Native(),"/restart_count");
            if(data.shape!=sst::hdf5::Shape{table.shape[0]}) throw std::runtime_error("Invalid restart dataset dimensions.");
            restarts=std::move(data.values);
        }
        if(a.contains("has_parameter_bounds") && a.at("has_parameter_bounds")=="1") {
            auto bounds=sst::hdf5::read(file.Native(),"/parameter_bounds");
            if(bounds.shape!=sst::hdf5::Shape{parameters,3})throw std::runtime_error("Invalid MC bounds dimensions.");
            for(std::size_t j=0;j<parameters;++j) {
                const double lo=bounds.values[j*3],hi=bounds.values[j*3+1],free=bounds.values[j*3+2];
                if(!std::isfinite(lo) || !std::isfinite(hi) || !(lo<hi) || (free!=0 && free!=1))throw std::runtime_error("Invalid MC bounds.");
                result.parameterLowerBounds.push_back(lo);result.parameterUpperBounds.push_back(hi);result.parameterFree.push_back(free!=0);
            }
        }
        result.samples.reserve(table.shape[0]);
        for (std::size_t id=0;id<table.shape[0];++id) {
            const auto begin=table.values.begin()+id*(parameters+SampleFields);
            const double* v=&*begin+parameters;
            if (Integer(v[0])!=result.firstSampleId.value_or(0)+id) throw std::runtime_error("Invalid MC sample ID.");
            if(result.firstSampleId) {
                if(ids[id]!=*result.firstSampleId+id)throw std::runtime_error("Invalid global sample ID.");
                std::size_t column=0;
                for(int field:{3,4,5,6,7,8,9,10,12,13,14})
                    if(diagnostics[id*11+column++]!=Integer(v[field]))throw std::runtime_error("Campaign diagnostics differ from sample table.");
            }
            JFMMonteCarloSample s;
            if(minima[id]<0 || minima[id]>2)throw std::runtime_error("Invalid draw minimum status.");
            s.minimumStatus=static_cast<JFMMinimumStatus>(minima[id]);
            if(restarts[id]<0 || restarts[id]>6) throw std::runtime_error("Invalid restart count.");
            s.restartCount=static_cast<int>(restarts[id]);
            s.parameters.assign(begin,begin+parameters); s.chiSquared=v[1]; s.reducedChiSquared=v[2]; s.iterations=Integer(v[3]);
            s.converged=Integer(v[4])!=0; s.accepted=Integer(v[5])!=0; s.solverConverged=Integer(v[6])!=0;
            s.stopReason=a.at("reason_"+std::to_string(Integer(v[7]))); s.fitMethod=a.at("method_"+std::to_string(Integer(v[8])));
            s.flatDirections=Integer(v[9])!=0; s.lmStatus=Integer(v[10]); s.objectiveChiSquared=v[11];
            s.linearPoints=Integer(v[12]); s.logPoints=Integer(v[13]); s.usedGpu=Integer(v[14])!=0;
            result.samples.push_back(std::move(s));
        }
        result.uncertainty=CalculateJFMUncertainty(result);
        return result;
    } catch (const std::exception& e) { return StorageError(e); }
}

        Result<void> ExportJFMUncertaintyTsv(const Path& file,const JFMMonteCarloResult& result) {
            const auto calculated=result.uncertainty.empty()?CalculateJFMUncertainty(result):std::vector<JFMParameterUncertainty>{};
            const auto& summaries=result.uncertainty.empty()?calculated:result.uncertainty;
            std::string error;
            if(!TextFileIO::Save(file,[&](FILE* stream) {
                if(std::fprintf(stream,"parameter\tcoordinate\tquality\tdraws\tfinite\tlower_bound\tupper_bound\tnon_stationary\tmean\tsd_spread\tp025\tp16\tp50\tp84\tp975\tphysical_lower_bound\tR_lower_limit_p975_spread\tminimum_status\tinterval68_low\tinterval68_high\tinterval95_low\tinterval95_high\tinterval_unavailable_reason\tinterval_method\n")<0)return false;
                for(std::size_t j=0;j<summaries.size();++j) {
                    const auto& s=summaries[j];
                    if(std::fprintf(stream,"%s\t%s\t%s\t%zu\t%zu\t%zu\t%zu\t%zu\t%.17g\t%.17g",result.parameterNames[j].c_str(),s.conductance?"1/R":"physical",JFMUncertaintyQualityName(s.quality),
                        s.sampleCount,s.finiteCount,s.lowerBoundCount,s.upperBoundCount,s.nonStationaryCount,s.mean,s.standardDeviation)<0)return false;
                    for(double q:s.quantiles)if(std::fprintf(stream,"\t%.17g",q)<0)return false;
                    if(std::fprintf(stream,"\t%s\t",s.conductance?"0":"")<0)return false;
                    if(s.resistanceLowerLimit && std::fprintf(stream,"%.17g",*s.resistanceLowerLimit)<0)return false;
                    if(std::fprintf(stream,"\t%s",JFMMinimumStatusName(s.minimumStatus))<0)return false;
                    for(const auto& interval:{s.interval68,s.interval95}) {
                        if(interval) {if(std::fprintf(stream,"\t%.17g\t%.17g",(*interval)[0],(*interval)[1])<0)return false;}
                        else if(std::fprintf(stream,"\tunavailable\tunavailable")<0)return false;
                    }
                    if(std::fprintf(stream,"\t%s\t%s",s.intervalUnavailableReason.c_str(),s.profileLikelihood?"profile_likelihood":"mc_percentile")<0)return false;
                    if(std::fputc('\n',stream)==EOF)return false;
                }
                return true;
            },error))return StorageError(std::runtime_error(error));
            return {};
        }

		Result<void> ExportJFMMonteCarloTsv(const Path& directory, const JFMMonteCarloResult &result, double noisePercent, const std::function<void()>& checkpoint)
		{
            const auto parameterPath=directory/Path("parameters.tsv"), noisePath=directory/Path("noise.tsv");
            std::string error;
            auto flush=[](FILE *stream,std::ostringstream &buffer) {
                const auto text=buffer.str(); buffer.str({});
                return std::fwrite(text.data(),1,text.size(),stream)==text.size();
            };
            if (!TextFileIO::Save(parameterPath,[&](FILE *stream) {
			std::ostringstream parameters;
			parameters << std::setprecision(17) << "sample";
			for (const std::string &name : result.parameterNames)
				parameters << '\t' << name;
			// distance_to_ideal_chi_squared: squared residuals of the draw against the noise-free current (not the solver objective).
			// accepted_legacy = accepted (old name "converged"; it used to hold solver_converged, which is the column below);
			// accepted: finite objective and draw; solver_converged: LM/NM stationary point. Readers accept old "chi_squared" headers.
			parameters << "\tdistance_to_ideal_chi_squared\treduced_chi_squared\titerations\taccepted_legacy\taccepted\tsolver_converged\tstop_reason\tconfidence_available\tfit_method\tflat_directions\tlm_status\tobjective_chi_squared\tlinear_points\tlog_points\trestart_count\n";
			for (std::size_t index = 0; index < result.samples.size(); ++index)
			{
				if (checkpoint) checkpoint();
                const JFMMonteCarloSample &sample = result.samples[index];
				parameters << result.firstSampleId.value_or(0)+index;
				for (double value : sample.parameters)
					parameters << '\t' << value;
				parameters << '\t' << sample.chiSquared << '\t' << sample.reducedChiSquared << '\t' << sample.iterations << '\t' << (sample.converged ? 1 : 0) << '\t' << (sample.accepted ? 1 : 0) << '\t' << (sample.solverConverged ? 1 : 0) << '\t' << sample.stopReason << '\t' << (result.confidenceAvailable ? 1 : 0) << '\t' << sample.fitMethod << '\t' << (sample.flatDirections ? 1 : 0) << '\t' << sample.lmStatus << '\t' << sample.objectiveChiSquared << '\t' << sample.linearPoints << '\t' << sample.logPoints << '\t' << sample.restartCount << '\n';
                if(parameters.tellp()>=64*1024 && !flush(stream,parameters))return false;
			}
            return flush(stream,parameters);
            },error))
				return StorageError(std::runtime_error("Monte Carlo parameters TSV could not be saved: "+error));

            if (!TextFileIO::Save(noisePath,[&](FILE *stream) {
			std::ostringstream noise;
			noise << std::setprecision(17) << "sample\tvoltage\tideal_current\tnoisy_current\tnoise\tsigma\n";
			const std::size_t points = result.voltage.size();
			const double factor = std::max(0.0, noisePercent) / 100.0;
			for (std::size_t sample = 0; sample < result.samples.size(); ++sample)
			{
                if (checkpoint) checkpoint();
                const auto curve=JFMMonteCarloNoisyCurve(result,sample);
				for (std::size_t point = 0; point < points; ++point)
				{
					if (point >= curve.size())
						break;
					const double ideal = point < result.idealCurrent.size() ? result.idealCurrent[point] : 0.0;
					const double sigma = point < result.currentSigma.size() ? result.currentSigma[point] : std::abs(ideal * factor);
					const double noisy = curve[point];
					noise << result.firstSampleId.value_or(0)+sample << '\t' << result.voltage[point] << '\t' << ideal << '\t' << noisy << '\t' << noisy - ideal << '\t' << sigma << '\n';
                    if(noise.tellp()>=64*1024 && !flush(stream,noise))return false;
				}
			}
            return flush(stream,noise);
            },error))
				return StorageError(std::runtime_error("Monte Carlo noise TSV could not be saved: "+error));
			return ExportJFMUncertaintyTsv(directory/Path("uncertainty.tsv"),result);
		}

}
