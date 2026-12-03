#include "Core/dspch.hpp"
#include "IO/JFMCampaignJobs.hpp"
#include "IO/JFMMonteCarloStorage.hpp"
#include "Core/Diagnostics/OperationOutcome.hpp"
#include "Core/IO/TextFileIO.hpp"
#include "IO/JFMProjectYamlSerializer.hpp"
#include <sst/hdf5/Storage.hpp>
#include <unordered_map>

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
    if(source.Native().lexically_normal()==target.Native().lexically_normal() || std::filesystem::is_regular_file(target.Native()))return;
    std::filesystem::create_directories(target.Native().parent_path());
    std::error_code linkError;
    std::filesystem::create_hard_link(source.Native(),target.Native(),linkError);
    if(!linkError)return;
    auto temporary=target.Native();temporary+=".tmp";
    std::filesystem::copy_file(source.Native(),temporary,std::filesystem::copy_options::overwrite_existing);
    std::filesystem::rename(temporary,target.Native());
}
}
Result<void> SaveJFMCampaignFiles(JFMProject& project,const Path& root,const Path& sidecar) {
    try {
        std::unordered_map<std::string,Ref<const JFMRunInput>> inputs;
        for(auto& ptr:project.campaigns) {
            auto campaign=CreateRef<JFMCampaign>(*ptr);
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
            if(run->chunk.committed)run->summary.outputPath=run->chunk.artifact.parent_path();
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
            auto campaign=CreateRef<JFMCampaign>(*ptr);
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
            auto run=CreateRef<JFMRunRecord>(*ptr);run->input=inputs.at(run->cellId);
            if(missing.contains(run->cellId))run->error="Missing frozen input: "+missing.at(run->cellId)+" Restore or locate the sidecar.";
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
    JFMProject manifest;manifest.id=project.id;manifest.name=project.name;
    auto input=CreateRef<JFMRunInput>(*run.input);
    SaveInput(directory/Path("input.h5"),*input);input->artifact=Path("input.h5");
    for(const auto& campaign:project.campaigns)if(campaign->definition.id==run.campaignId) {
        auto single=CreateRef<JFMCampaign>();single->definition=campaign->definition;
        single->cells.push_back({run.cellId,input});manifest.campaigns.push_back(std::move(single));break;
    }
    auto record=CreateRef<JFMRunRecord>(run);record->input=input;
    if(record->chunk.committed){CopyImmutable(record->chunk.artifact,directory/Path("samples.h5"));record->chunk.artifact=Path("samples.h5");record->summary.outputPath=Path(".");}
    manifest.analysisRuns.push_back(std::move(record));
    auto text=JFMProjectYamlSerializer::Serialize(manifest);if(!text)return text.Error();
    std::string error;
    if(!TextFileIO::Save(directory/Path("manifest.yaml"),*text,error))return MakeOperationError(ErrorCategory::IO,error,"JFM campaign","jfm.campaign.storage");
    return {};
    }catch(const std::exception& e){return MakeOperationError(ErrorCategory::IO,e.what(),"JFM campaign","jfm.campaign.storage");}
}
}
