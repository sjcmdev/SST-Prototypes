#pragma once
#include "Core/IO/MeasurementImport.hpp"
#include "Core/JobSystem/JobSystemTypes.hpp"

namespace SST::Prototypes::PlotLab {
namespace pl = sst::plotlab;
struct ImportRequest : MeasurementImportRequest {std::vector<std::filesystem::path> folderRoots;};
using ImportItemResult = MeasurementImportItem;
struct ImportResult {
    JobId job = 0;
    bool running = true, cancelled = false, validated = false;
    std::size_t total = 0;
    pl::Id project = 0;
    std::uint64_t revision = 0, generation = 0;
    std::vector<ImportItemResult> items;
    std::vector<std::filesystem::path> folderRoots;
    pl::ImportPlacement placement;
    pl::Id refreshWorksheet = 0, refreshSource = 0;
};
class ImportRun;
class Document;
using ImportRecipes = std::map<std::string,std::shared_ptr<const pl::ImportRecipe>>;
struct ImportUiState {pl::ImportRecipe recipe;std::vector<std::filesystem::path> paths;bool open=false;std::vector<std::filesystem::path> excluded;bool recursive=false;int focused=0;pl::ImportPlacement placement;pl::Id refreshWorksheet=0,refreshSource=0;int tab=0,folderFile=0,view=2;};
pl::ImportHooks PythonImportHooks(const pl::ImportRecipe&);
void SaveImportPresets(const std::filesystem::path&, const std::map<std::string,pl::ImportRecipe>&,const ImportUiState* = nullptr,const ImportRecipes* = nullptr);
std::map<std::string,pl::ImportRecipe> LoadImportPresets(const std::filesystem::path&,ImportUiState* = nullptr,ImportRecipes* = nullptr);
}
