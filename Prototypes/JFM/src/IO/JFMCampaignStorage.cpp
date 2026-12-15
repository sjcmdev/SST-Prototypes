#include "Core/dspch.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "Analysis/JFMMonteCarloStatistics.hpp"
#include "Core/Diagnostics/OperationOutcome.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include <sst/hdf5/Storage.hpp>
#include <unordered_map>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#endif

namespace SST::Prototypes::JFM {
namespace {
void CheckId(const std::string& id) {
    if(id.empty() || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=std::string::npos)
        throw std::runtime_error("Invalid campaign artifact ID.");
}
Path ResolveArtifact(const Path& root,const Path& file) {
    if(file.Empty())throw std::runtime_error("Missing campaign sidecar reference.");
    if(file.Native().is_absolute())return file;
    for(const auto& part:file.Native())if(part=="..")throw std::runtime_error("Campaign sidecar path escapes the project.");
    return root/file;
}
void SaveInput(const Path& file,const JFMRunInput& input) {
    if(std::filesystem::is_regular_file(file.Native()))return;
    if(!input.characteristic.data)throw std::runtime_error("Frozen campaign input sidecar is missing; restore it before saving.");
    std::vector<sst::hdf5::Dataset> datasets;
    const auto& d=*input.characteristic.data;
    for(const auto& [id,data]:std::initializer_list<std::pair<const char*,const std::vector<double>*>>{
        {"/voltage_V",&d.voltage},{"/current_A",&d.current},{"/current_density",&d.currentDensity}})
        if(!data->empty())datasets.push_back({id,{data->size()},*data,id==std::string("/voltage_V")?"V":id==std::string("/current_A")?"A":JFMCampaignCurrentUnit(input.characteristic)});
    std::filesystem::create_directories(file.Native().parent_path());
    sst::hdf5::save(file.Native(),datasets,{{"schema","jfm.campaign.input.1"},{"has_current",d.current.empty()?"0":"1"},{"has_density",d.currentDensity.empty()?"0":"1"}});
}
void CopyImmutable(const Path& source,const Path& target) {
    if(source.Native().lexically_normal()==target.Native().lexically_normal())return;
    if(std::filesystem::is_regular_file(target.Native()) && JFMCampaignArtifactHash(source)==JFMCampaignArtifactHash(target))return;
    std::filesystem::create_directories(target.Native().parent_path());
    std::error_code linkError;
    std::filesystem::create_hard_link(source.Native(),target.Native(),linkError);
    if(!linkError)return;
    auto temporary=target.Native();temporary+=".tmp-"+NewJFMCampaignId("copy");
    struct Cleanup {std::filesystem::path file;~Cleanup(){std::error_code ignored;std::filesystem::remove(file,ignored);}} cleanup{temporary};
    std::filesystem::copy_file(source.Native(),temporary);
#ifdef _WIN32
    if(!MoveFileExW(temporary.c_str(),target.Native().c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot atomically replace campaign artifact: "+std::to_string(GetLastError()));
#else
    std::filesystem::rename(temporary,target.Native());
#endif
}
}
std::string JFMCampaignArtifactHash(const Path& file) {
#ifdef _WIN32
    std::ifstream input(file.Native(),std::ios::binary);
    if(!input)throw std::runtime_error("Sample artifact is missing or unreadable.");
    struct Hash { BCRYPT_HASH_HANDLE handle=nullptr; ~Hash(){if(handle)BCryptDestroyHash(handle);} } hash;
    if(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&hash.handle,nullptr,0,nullptr,0,0)<0)
        throw std::runtime_error("Cannot create sample SHA256 hash.");
    std::array<unsigned char,65536> bytes;
    while(input) {
        input.read(reinterpret_cast<char*>(bytes.data()),bytes.size());
        if(BCryptHashData(hash.handle,bytes.data(),static_cast<ULONG>(input.gcount()),0)<0)
            throw std::runtime_error("Cannot hash sample artifact.");
    }
    if(!input.eof())throw std::runtime_error("Cannot read sample artifact.");
    std::array<unsigned char,32> digest;
    if(BCryptFinishHash(hash.handle,digest.data(),static_cast<ULONG>(digest.size()),0)<0)
        throw std::runtime_error("Cannot finish sample SHA256 hash.");
    std::string text="sha256:";
    for(auto byte:digest){text+="0123456789abcdef"[byte>>4];text+="0123456789abcdef"[byte&15];}
    return text;
#else
    throw std::runtime_error("Sample SHA256 verification requires the Windows build.");
#endif
}
Result<JFMMonteCarloResult> ReadJFMCampaignChunk(const JFMChunkRecord& chunk) {
    try {
        if(!chunk.committed || !chunk.count || chunk.contentHash.empty() || JFMCampaignArtifactHash(chunk.artifact)!=chunk.contentHash)
            throw std::runtime_error("Missing, partial or corrupt campaign chunk.");
        auto loaded=ReadJFMMonteCarloHdf5(chunk.artifact);if(!loaded)return loaded.Error();
        if(loaded->samples.size()!=chunk.count || loaded->firstSampleId.value_or(0)!=chunk.firstSampleId)
            throw std::runtime_error("Campaign chunk global range differs from its manifest.");
        // Legacy standalone MC locators have neither a global range nor backend metadata.
        if((loaded->firstSampleId || !chunk.backend.empty()) && ((chunk.backend!="cpu" && chunk.backend!="cuda")
            || std::any_of(loaded->samples.begin(),loaded->samples.end(),[&](const auto& s){return s.usedGpu!=(chunk.backend=="cuda");})))
            throw std::runtime_error("Campaign chunk sample backend differs from its manifest.");
        return std::move(*loaded);
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.chunk");}
}
Result<Ref<const JFMMonteCarloResult>> ReadJFMCampaignSamples(const JFMRunRecord& run,const Path& artifact) {
    try {
        if(artifact.Empty() && run.result)return run.result;
        if(run.input && run.input->output==JFMCampaignOutput::SummaryOnly)throw std::runtime_error("SummaryOnly does not expose a parameter population.");
        if(!run.chunks.empty() && run.input && run.input->output==JFMCampaignOutput::ParameterSamples
            && run.chunk.contentHash!=run.chunks.front().contentHash)throw std::runtime_error("Run chunk locator differs from its manifest.");
        auto chunks=run.chunks.empty()?std::vector<JFMChunkRecord>{run.chunk}:run.chunks;
        std::string key;
        std::uint64_t next=0;
        for(auto& c:chunks) {
            if(!artifact.Empty())c.artifact=chunks.size()==1?artifact:artifact.parent_path()/c.artifact.filename();
            if((run.input && c.backend!=(run.input->settings.preferGpu?"cuda":"cpu")) || !c.committed || !c.count || c.firstSampleId!=next || c.contentHash.empty()
                || JFMCampaignArtifactHash(c.artifact)!=c.contentHash)
                throw std::runtime_error("Run has a missing, partial or corrupt sample range; latest is never substituted.");
            next+=c.count;key+=c.contentHash;
        }
        if(!next || next>static_cast<std::uint64_t>(run.input?run.input->settings.monteCarloSamples:run.chunk.count))
            throw std::runtime_error("Run sample coverage differs from its manifest.");
        if(run.status==JFMRunStatus::Completed && run.input && next!=run.input->settings.monteCarloSamples)
            throw std::runtime_error("Completed Run has incomplete sample coverage.");
        static std::mutex mutex;
        static std::map<std::pair<std::string,std::string>,WeakRef<const JFMMonteCarloResult>> cache;
        std::scoped_lock lock(mutex);
        std::erase_if(cache,[](const auto& entry){return entry.second.expired();});
        const auto unit=run.input?JFMCampaignCurrentUnit(run.input->characteristic):run.summary.objective.currentUnit;
        auto& cached=cache[{unit,key}];if(auto result=cached.lock())return result;
        JFMMonteCarloResult combined;
        for(const auto& c:chunks) {
            auto loaded=ReadJFMCampaignChunk(c);if(!loaded)return loaded.Error();
            if(combined.samples.empty()) {combined=std::move(*loaded);combined.samples.reserve(next);}
            else {
                if(combined.pointMinimumStatus!=loaded->pointMinimumStatus)combined.pointMinimumStatus=JFMMinimumStatus::Failed;
                combined.estimatorParity=combined.estimatorParity && loaded->estimatorParity;
                if(combined.determinability!=loaded->determinability) {
                    combined.determinability.assign(combined.parameterNames.size(),JFMParameterDeterminability{});
                    for(auto& p:combined.determinability)p.reason="legacy or inconsistent chunk determinability; refit before reporting intervals";
                }
                // Resumed legacy Runs may contain chunks without bounds: keep every draw, mark quality unknown.
                if(combined.parameterLowerBounds!=loaded->parameterLowerBounds || combined.parameterUpperBounds!=loaded->parameterUpperBounds || combined.parameterFree!=loaded->parameterFree) {
                    combined.parameterLowerBounds.clear();combined.parameterUpperBounds.clear();combined.parameterFree.clear();
                }
                if(combined.parameterNames!=loaded->parameterNames || combined.voltage!=loaded->voltage
                    || combined.idealCurrent!=loaded->idealCurrent || combined.noiseSeed!=loaded->noiseSeed
                    || combined.noiseAmplitude!=loaded->noiseAmplitude || combined.currentSigma!=loaded->currentSigma || combined.noisePointIndices!=loaded->noisePointIndices
                    || combined.freeParameterCount!=loaded->freeParameterCount || combined.noiseRecipeVersion!=loaded->noiseRecipeVersion)
                    throw std::runtime_error("Chunk recipe differs within this Run.");
                combined.samples.insert(combined.samples.end(),std::make_move_iterator(loaded->samples.begin()),std::make_move_iterator(loaded->samples.end()));
            }
        }
        combined.currentUnit=unit;
        combined.uncertainty=CalculateJFMUncertainty(combined);
        Ref<const JFMMonteCarloResult> result=CreateRef<const JFMMonteCarloResult>(std::move(combined));cached=result;return result;
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.samples");}
}
Result<void> SaveJFMCampaignFiles(JFMProject& project,const Path& root,const Path& sidecar) {
    try {
        std::unordered_map<std::string,Ref<const JFMRunInput>> inputs;
        for(auto& ptr:project.campaigns) {
            auto campaign=CreateRef<JFMCampaign>(*ptr);CheckId(campaign->definition.id);
            for(auto& cell:campaign->cells) {
                CheckId(cell.id);
                auto input=CreateRef<JFMRunInput>(*cell.input);
                CheckId(campaign->definition.id);
                const auto relative=sidecar/Path("inputs")/Path(campaign->definition.id+"-curve-"+std::to_string(input->characteristic.info.id)+".h5");
                SaveInput(root/relative,*input);input->artifact=relative;inputs[cell.id]=input;cell.input=std::move(input);
            }
            ptr=std::move(campaign);
        }
        for(auto& ptr:project.analysisRuns) {
            CheckId(ptr->id);auto run=CreateRef<JFMRunRecord>(*ptr);
            if(!inputs.contains(run->cellId))throw std::runtime_error("Run has no frozen input.");
            run->input=inputs.at(run->cellId);
            if(!run->chunks.empty() || !run->checkpointDirectory.Empty()) {
                const auto relativeDir=sidecar/Path("runs")/Path(run->id)/Path("attempt-0001");
                for(auto& chunk:run->chunks) {
                    const auto relative=relativeDir/Path("mc-"+std::to_string(chunk.firstSampleId)+"-"+std::to_string(chunk.count)+".h5");
                    const auto source=ResolveArtifact(root,chunk.artifact);
                    if(JFMCampaignArtifactHash(source)!=chunk.contentHash)throw std::runtime_error("Cannot pack a corrupt chunk; resume to recompute it first.");
                    CopyImmutable(source,root/relative);
                    if(JFMCampaignArtifactHash(root/relative)!=chunk.contentHash)throw std::runtime_error("Packed chunk differs from its manifest.");
                    chunk.artifact=relative;
                }
                if(!run->chunks.empty() && run->input->output==JFMCampaignOutput::ParameterSamples)run->chunk=run->chunks.front();
                if(!JFMRunFinished(run->status))run->liveCheckpointDirectory=ptr->checkpointDirectory;
                run->checkpointDirectory=relativeDir;run->summary.outputPath=relativeDir;
                auto checkpoint=*run;
                for(auto& c:checkpoint.chunks)c.artifact=root/c.artifact;
                if(checkpoint.chunk.committed)checkpoint.chunk.artifact=root/checkpoint.chunk.artifact;
                const auto saved=SaveJFMCampaignRun(project,checkpoint,root/relativeDir);if(!saved)return saved.Error();
                ptr=std::move(run);continue;
            }
            const auto expectedHash=run->chunk.contentHash;
            if(run->result && run->input->output==JFMCampaignOutput::ParameterSamples) {
                const auto relative=sidecar/Path("runs")/Path(run->id)/Path("attempt-0001/samples.h5");
                if(!std::filesystem::is_regular_file((root/relative).Native())) {
                    auto saved=SaveJFMMonteCarloHdf5(root/relative,*run->result);
                    if(!saved)return saved.Error();
                }
                run->chunk={run->workId,0,run->result->samples.size(),relative,true,run->summary.backend};
                run->durable=static_cast<int>(run->result->samples.size());run->summary.sampleSaveStatus="saved";
            } else if(run->chunk.committed) {
                const auto relative=sidecar/Path("runs")/Path(run->id)/Path("attempt-0001/samples.h5");
                CopyImmutable(ResolveArtifact(root,run->chunk.artifact),root/relative);run->chunk.artifact=relative;
            }
            if(run->chunk.committed) {
                run->chunk.contentHash=JFMCampaignArtifactHash(root/run->chunk.artifact);
                if(!expectedHash.empty() && expectedHash!=run->chunk.contentHash)throw std::runtime_error("Saved sample artifact differs from the Run manifest.");
                run->summary.outputPath=run->chunk.artifact.parent_path();
            }
            ptr=std::move(run);
        }
        return {};
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.storage");}
}
Result<void> LoadJFMCampaignFiles(JFMProject& project,const Path& root) {
    try {
        std::unordered_map<std::string,Ref<const JFMRunInput>> inputs;
        std::unordered_map<std::string,std::string> missing;
        std::unordered_map<std::string,Ref<const JFMCharacteristicData>> arrays;
        for(auto& ptr:project.campaigns) {
            auto campaign=CreateRef<JFMCampaign>(*ptr);CheckId(campaign->definition.id);
            for(auto& cell:campaign->cells) {
                CheckId(cell.id);auto input=CreateRef<JFMRunInput>(*cell.input);
                try {
                    input->artifact=ResolveArtifact(root,input->artifact);
                    if(arrays.contains(input->artifact.Utf8()))input->characteristic.data=arrays.at(input->artifact.Utf8());
                    else {
                    auto voltage=sst::hdf5::read(input->artifact.Native(),"/voltage_V");
                    if(voltage.fileAttributes.at("schema")!="jfm.campaign.input.1" || voltage.shape.size()!=1)throw std::runtime_error("Unsupported frozen input schema.");
                    auto data=CreateRef<JFMCharacteristicData>();data->voltage=std::move(voltage.values);
                    if(voltage.fileAttributes.at("has_current")=="1")data->current=sst::hdf5::read(input->artifact.Native(),"/current_A").values;
                    if(voltage.fileAttributes.at("has_density")=="1")data->currentDensity=sst::hdf5::read(input->artifact.Native(),"/current_density").values;
                    if(data->voltage.empty() || (!data->current.empty() && data->current.size()!=data->voltage.size())
                        || (!data->currentDensity.empty() && data->currentDensity.size()!=data->voltage.size()))throw std::runtime_error("Invalid frozen input dimensions.");
                    input->characteristic.data=std::move(data);arrays[input->artifact.Utf8()]=input->characteristic.data;
                    }
                }catch(const std::exception& e){missing[cell.id]=e.what();input->characteristic.data.reset();}
                inputs[cell.id]=input;cell.input=std::move(input);
            }
            ptr=std::move(campaign);
        }
        for(auto& ptr:project.analysisRuns) {
            auto run=CreateRef<JFMRunRecord>(*ptr);CheckId(run->id);CheckId(run->campaignId);CheckId(run->cellId);run->input=inputs.at(run->cellId);
            if(missing.contains(run->cellId))run->error="Missing frozen input: "+missing.at(run->cellId)+" Restore or locate the sidecar.";
            for(auto& c:run->chunks)c.artifact=ResolveArtifact(root,c.artifact);
            if(!run->liveCheckpointDirectory.Empty()) {
                auto live=*run;live.checkpointDirectory=ResolveArtifact(root,run->liveCheckpointDirectory);
                if(RecoverJFMCampaignRun(live)) {live.liveCheckpointDirectory={};*run=std::move(live);}
            }
            if(!run->checkpointDirectory.Empty()) {
                run->checkpointDirectory=ResolveArtifact(root,run->checkpointDirectory);
                auto recovered=RecoverJFMCampaignRun(*run);
                if(!recovered)run->error="Checkpoint unavailable: "+recovered.Error().technicalDetails+" Resume will verify existing ranges.";
            }
            if(run->chunk.committed) {
                run->chunk.artifact=ResolveArtifact(root,run->chunk.artifact);
                run->summary.outputPath=run->chunk.artifact.parent_path();
                // Samples stay on disk until a view/export explicitly requests this Run.
                if(!std::filesystem::is_regular_file(run->chunk.artifact.Native())) {
                    run->summary.sampleSaveStatus="missing";run->summary.sampleSaveError="Restore or locate the Run HDF5 sidecar; latest is never substituted.";
                }
            }
            ptr=std::move(run);
        }
        return {};
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.storage");}
}
Result<void> SaveJFMCampaignRun(const JFMProject& project,const JFMRunRecord& run,const Path& directory) {
    try {
    CheckId(run.id);CheckId(run.campaignId);CheckId(run.cellId);
    JFMProject manifest;manifest.id=project.id;manifest.name=project.name;
    auto input=CreateRef<JFMRunInput>(*run.input);
    SaveInput(directory/Path("input.h5"),*input);input->artifact=Path("input.h5");
    for(const auto& campaign:project.campaigns)if(campaign->definition.id==run.campaignId) {
        auto single=CreateRef<JFMCampaign>();single->definition=campaign->definition;
        single->cells.push_back({run.cellId,input});manifest.campaigns.push_back(std::move(single));break;
    }
    auto record=CreateRef<JFMRunRecord>(run);record->input=input;
    record->checkpointDirectory={};record->liveCheckpointDirectory={};record->running=0;
    for(auto& c:record->chunks) {
        const auto name=Path("mc-"+std::to_string(c.firstSampleId)+"-"+std::to_string(c.count)+".h5");
        CopyImmutable(c.artifact,directory/name);c.artifact=name;
    }
    if(!record->chunks.empty()) {
        if(record->input->output==JFMCampaignOutput::ParameterSamples)record->chunk=record->chunks.front();
        record->summary.outputPath=Path(".");
    } else if(record->chunk.committed){CopyImmutable(record->chunk.artifact,directory/Path("samples.h5"));record->chunk.artifact=Path("samples.h5");record->summary.outputPath=Path(".");}
    manifest.analysisRuns.push_back(std::move(record));
    auto text=JFMProjectYamlSerializer::Serialize(manifest);if(!text)return text.Error();
    std::string error;
    if(!TextFileIO::Save(directory/Path("manifest.yaml"),*text,error))return MakeOperationError(ErrorCategory::IO,error,"JFM campaign","jfm.campaign.storage");
    return {};
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.storage");}
}
Result<void> RecoverJFMCampaignHistory(JFMProject& project,const Path& outputRoot) {
    try {
        for(const auto& campaign:project.campaigns) {
            CheckId(campaign->definition.id);const auto directory=outputRoot/Path(campaign->definition.id);
            if(!std::filesystem::is_directory(directory.Native()))continue;
            for(const auto& entry:std::filesystem::directory_iterator(directory.Native())) {
                if(!entry.is_directory() || entry.is_symlink())continue;
                const auto attempt=Path::FromResolved(entry.path())/Path("attempt-0001");
                std::string text,error;
                if(!TextFileIO::Load(attempt/Path("manifest.yaml"),text,error))continue;
                auto manifest=JFMProjectYamlSerializer::Deserialize(text);if(!manifest || manifest->id!=project.id || manifest->analysisRuns.size()!=1)continue;
                auto loaded=LoadJFMCampaignFiles(*manifest,attempt);if(!loaded)continue;
                auto run=CreateRef<JFMRunRecord>(*manifest->analysisRuns[0]);
                if(run->campaignId!=campaign->definition.id || run->id!=entry.path().filename().string())continue;
                if(std::any_of(project.analysisRuns.begin(),project.analysisRuns.end(),[&](const auto& existing){return existing->id==run->id;}))continue;
                for(const auto& cell:campaign->cells)if(cell.id==run->cellId && cell.input && run->input && JFMSamePopulationInput(*cell.input,*run->input)) {
                    run->input=cell.input;run->checkpointDirectory=attempt;project.analysisRuns.push_back(std::move(run));break;
                }
            }
        }
        return {};
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.recovery");}
}
Result<void> RecoverJFMCampaignRun(JFMRunRecord& run) {
    if(run.checkpointDirectory.Empty())return {};
    try {
        std::string text,error;
        if(!TextFileIO::Load(run.checkpointDirectory/Path("manifest.yaml"),text,error))throw std::runtime_error(error);
        auto manifest=JFMProjectYamlSerializer::Deserialize(text);if(!manifest)return manifest.Error();
        auto loaded=LoadJFMCampaignFiles(*manifest,run.checkpointDirectory);if(!loaded)return loaded.Error();
        if(manifest->analysisRuns.size()!=1)throw std::runtime_error("Invalid Attempt checkpoint.");
        auto recovered=*manifest->analysisRuns.front();
        if(recovered.id!=run.id || recovered.attemptId!=run.attemptId || recovered.cellId!=run.cellId || recovered.campaignId!=run.campaignId
            || !recovered.input || !run.input || !JFMSamePopulationInput(*run.input,*recovered.input))
            throw std::runtime_error("Checkpoint identity differs from the frozen Run.");
        recovered.checkpointDirectory=run.checkpointDirectory;recovered.input=run.input;
        run=std::move(recovered);return {};
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.recovery");}
}
Result<void> PurgeJFMCampaignCacheFiles(const JFMProject& project,const std::string& campaignId) {
    try {
        // Run artifacts are history, never disposable cache. Remove only unreferenced temporary/orphan chunks.
        for(const auto& run:project.analysisRuns)if(run->campaignId==campaignId && !run->checkpointDirectory.Empty()) {
            std::set<std::filesystem::path> referenced;
            for(const auto& other:project.analysisRuns) {
                if(other->chunk.committed)referenced.insert(std::filesystem::absolute(other->chunk.artifact.Native()).lexically_normal());
                for(const auto& c:other->chunks)referenced.insert(std::filesystem::absolute(c.artifact.Native()).lexically_normal());
            }
            if(!std::filesystem::is_directory(run->checkpointDirectory.Native()))continue;
            for(const auto& file:std::filesystem::directory_iterator(run->checkpointDirectory.Native())) {
                const auto name=file.path().filename().string();
                if(file.is_regular_file() && !file.is_symlink() && !referenced.contains(std::filesystem::absolute(file.path()).lexically_normal())
                    && (name.find(".tmp-")!=std::string::npos || (name.starts_with("mc-") && file.path().extension()==".h5")))
                    std::filesystem::remove(file.path());
            }
        }
        return {};
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.purge");}
}

}
