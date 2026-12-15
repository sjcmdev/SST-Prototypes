#include "PlotWorkflowState.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <sst/plotlab/edges/ViewJson.hpp>
#include <sst/plotlab/edges/AnalysisJson.hpp>
#include <sst/plotlab/edges/BatchJson.hpp>
#include <nlohmann/json.hpp>
#include <fstream>
#include <cmath>

namespace SST::Prototypes::PlotLab {
namespace {
namespace pl=sst::plotlab;
using Json=nlohmann::json;
using pl::edges::EncodeRecipe;
using pl::edges::DecodeRecipe;

}
WorkflowState LoadWorkflowState(const std::filesystem::path& project) {
    WorkflowState state;if(project.empty())return state;auto file=project;file+=".analysis.json";
    if(!std::filesystem::exists(file))return state; // Projects from before the analysis editor retain their existing graphs/data.
    std::ifstream in(file);Json j;in>>j;
    if(j.at("format")!="sst.plotlab.analysis-editor" || (j.at("version")!=1 && j.at("version")!=2))throw std::invalid_argument("Unsupported PlotLab analysis editor file");
    state.recipe=DecodeRecipe(j.at("recipe"));state.analysisOpen=j.at("open");state.previewView=pl::decodeView(j.at("preview_view"));state.residualView=pl::decodeView(j.at("residual_view"));
    if(j.contains("accepted_recipes"))for(const auto& item:j.at("accepted_recipes")) {const auto id=item.at(item.contains("output_id")?"output_id":"workbook_id").get<pl::Id>();if(!id || !state.acceptedRecipes.emplace(id,std::make_shared<const pl::AnalysisRecipe>(DecodeRecipe(item.at("recipe")))).second)throw std::invalid_argument("Duplicate/invalid accepted analysis workbook ID");}
    if(j.contains("batch_template"))state.batchTemplate=pl::edges::batchTemplateFromJson(j.at("batch_template"));
    if(j.contains("batch_files"))state.batchFiles=j.at("batch_files").get<std::vector<std::string>>();
    if(j.contains("batch_open"))state.batchOpen=j.at("batch_open").get<bool>();
    if(j.contains("batches"))for(const auto& item:j.at("batches")) {const BatchStateKey key{item.at("workbook_id").get<pl::Id>(),item.at("sheet_revision").get<std::uint64_t>()};if(!key.workbook || !state.batches.emplace(key,std::make_shared<const pl::BatchSummary>(pl::edges::batchSummaryFromJson(item.at("summary")))).second)throw std::invalid_argument("Duplicate/invalid batch summary workbook ID");}
    return state;
}
void SaveWorkflowState(const std::filesystem::path& project,const WorkflowState& state) {
    auto file=project;file+=".analysis.json";
    Json j={{"format","sst.plotlab.analysis-editor"},{"version",2},{"recipe",EncodeRecipe(state.recipe)},{"open",state.analysisOpen},{"preview_view",pl::encodeView(state.previewView)},{"residual_view",pl::encodeView(state.residualView)}};
    j["accepted_recipes"]=Json::array();for(const auto& [id,r]:state.acceptedRecipes)j["accepted_recipes"].push_back({{"output_id",id},{"recipe",EncodeRecipe(*r)}});
    j["batch_template"]=pl::edges::batchTemplateJson(state.batchTemplate);j["batch_files"]=state.batchFiles;j["batch_open"]=state.batchOpen;
    j["batches"]=Json::array();for(const auto& [key,s]:state.batches)j["batches"].push_back({{"workbook_id",key.workbook},{"sheet_revision",key.sheetRevision},{"summary",pl::edges::batchSummaryJson(*s)}});
    std::string error;if(!TextFileIO::Save(Path(file),j.dump(2),error))throw std::runtime_error(error);
}
}
