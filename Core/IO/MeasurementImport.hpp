#pragma once
#include "Core/IO/ImportPreview.hpp"
#include <sst/plotlab/ImportWorkflow.hpp>
#include <algorithm>
#include <cctype>
#include <stop_token>

namespace SST {
namespace pl=sst::plotlab;
inline std::vector<ImportSourceEntry> CollectMeasurementSources(std::span<const Path> paths,bool recursive) {
    std::vector<ImportSourceEntry> sources;
    for(const auto& path:paths) {
        std::error_code error;const bool folder=std::filesystem::is_directory(path.Native(),error);
        for(auto& entry:CollectSources(std::span<const Path>(&path,1),recursive,[&](const Path& p){return !folder || p.Native().extension().empty() || pl::CsvImporter{}.recognizes(p.Utf8(),"");})) {
            if(!entry.error && !entry.source.path.Native().extension().empty() && !pl::CsvImporter{}.recognizes(entry.source.path.Utf8(),""))entry.error=StructuredError{ErrorCategory::Validation,Severity::Error,"Unsupported import source","Unsupported extension: "+entry.source.path.Utf8(),"Choose CSV, TSV, TXT or DAT.","Import","import.unsupported_source"};
            if(std::none_of(sources.begin(),sources.end(),[&](const auto& previous){return previous.source.path==entry.source.path;}))sources.push_back(std::move(entry));
        }
    }
    return sources;
}
struct MeasurementImportRequest {
    std::vector<std::filesystem::path> paths;
    pl::ImportRecipe recipe;
    std::vector<std::shared_ptr<const pl::ImportPlan>> accepted;
    bool publish = false, validate = false, recursive = false;
    std::optional<std::uint64_t> previewRevision;
    pl::Id previewProject = 0;
    std::uint64_t generation = 0;
    pl::ImportPlacement placement;
    pl::Id refreshWorksheet = 0, refreshSource = 0;
    bool replaceLocal = false, acceptGrid = false;
};
struct MeasurementImportItem {
    std::shared_ptr<const pl::ImportPlan> plan;
    std::vector<pl::ImportDiagnostic> diagnostics;
    pl::Id workbook = 0, worksheet = 0;
    bool reused = false;
    std::optional<pl::ImportDiff> diff;
};

class MeasurementImportJob : public IJob {
public:
    MeasurementImportRequest request;
    bool trusted = false;
    pl::ImportHooks hooks;
    std::stop_token parentStop;
    std::unique_ptr<pl::Project> snapshot;
    std::optional<pl::Operation> operation;
    std::vector<MeasurementImportItem> items;
    std::vector<pl::Operation> operations;
    virtual std::vector<ImportSourceEntry> Sources(const pl::WorkContext&) {
        std::vector<Path> paths;for(const auto& path:request.paths)paths.emplace_back(path);
        return CollectMeasurementSources(paths,request.recursive);
    }
    virtual pl::ImportPlan Plan(const ImportSource& source,const pl::WorkContext& work) {
        return pl::planImportFile(source.path.Native(),request.recipe,hooks,trusted,work,!request.validate && !request.publish);
    }
    virtual bool Review(const pl::WorkContext&) {return false;}
    virtual bool Publish(const pl::WorkContext&) {return false;}
    std::string GetName() const override {return request.publish?"Import measurements":request.validate?"Validate all import sources":"Preview import sample";}
    std::string GetType() const override {return "plotlab.import";}
    bool UsesPythonRuntime() const override {return pl::hasImportHooks(request.recipe);}
    void Execute(JobContext& context) override {
        pl::WorkContext work{[&]{return context.IsCancellationRequested() || parentStop.stop_requested();},[&](double n){context.SetProgress(static_cast<float>(n),1);}};
        auto sources=Sources(work);
        if(sources.empty())throw std::invalid_argument("No supported import sources selected");
        auto previews=PreviewSources<std::shared_ptr<const pl::ImportPlan>>(context,sources,[&](const ImportSource& source)->Result<std::shared_ptr<const pl::ImportPlan>> {
            work.check();
            for(const auto& accepted:request.accepted)if(std::filesystem::u8path(accepted->path)==source.path.Native() && accepted->fullyValidated)return accepted;
            return std::make_shared<const pl::ImportPlan>(Plan(source,work));
        });
        for(auto& preview:previews) {
            MeasurementImportItem item;if(preview.value)item.plan=std::move(*preview.value);
            else {auto plan=std::make_shared<pl::ImportPlan>();plan->path=preview.source.path.Utf8();plan->recipe=request.recipe;plan->fullyValidated=false;plan->diagnostics.push_back({pl::ImportError::File,preview.error?preview.error->technicalDetails:"Import failed"});item.plan=std::move(plan);}
            items.push_back(std::move(item));
        }
        if(snapshot && (request.validate || request.publish) && !Review(work)) {
            if(request.refreshWorksheet) {
                if(items.size()!=1)throw std::invalid_argument("Re-import reviews one source at a time");
                if(items.front().plan->ready())items.front().diff=pl::diffImport(*snapshot,request.refreshWorksheet,request.refreshSource,*items.front().plan);
            } else if(std::all_of(items.begin(),items.end(),[](const auto& item){return item.plan->ready();})) {
                std::vector<pl::ImportDataset> datasets;for(const auto& item:items)datasets.push_back({item.plan->outputName,item.plan->table});
                try{auto diff=pl::previewImportPlacement(*snapshot,datasets,request.placement);for(auto& item:items)item.diff=diff;}
                catch(const std::exception& e){items.front().diagnostics.push_back({pl::ImportError::Schema,e.what()});}
            }
        }
        if(!request.publish)return;
        if(Publish(work))return;
        bool ready=true;
        // Validate every selected source and list every error before constructing one transaction.
        for(auto& item:items) {
            work.check();if(!item.plan->ready() || !item.plan->fullyValidated || !item.diagnostics.empty()){ready=false;continue;}
            try{if(!pl::importSourceUnchanged(*item.plan,work)){item.diagnostics.push_back({pl::ImportError::Conflict,"Source changed since Validate All; validate again"});ready=false;}}
            catch(const std::exception& e){work.check();item.diagnostics.push_back({pl::ImportError::File,e.what()});ready=false;}
        }
        if(!ready)return;
        if(request.refreshWorksheet) {
            try {
                operation=pl::refreshImport(*snapshot,request.refreshWorksheet,request.refreshSource,*items.front().plan,request.replaceLocal,request.acceptGrid);
                if(!operation->empty())snapshot->prepareOperation(*operation);
                items.front().worksheet=request.refreshWorksheet;items.front().workbook=snapshot->object(request.refreshWorksheet).parent;items.front().reused=true;
            }catch(const std::exception& e){items.front().diagnostics.push_back({pl::ImportError::Conflict,e.what()});}
            return;
        }
        std::vector<pl::ImportDataset> datasets;for(const auto& item:items)datasets.push_back({item.plan->outputName,item.plan->table});
        auto name=request.recipe.name;unsigned suffix=2;
        const auto books=snapshot->children(snapshot->root());
        while(std::any_of(books.begin(),books.end(),[&](auto id){return snapshot->object(id).name==name;}))name=request.recipe.name+" "+std::to_string(suffix++);
        operation=pl::importTables(*snapshot,snapshot->root(),name,datasets,request.placement);snapshot->prepareOperation(*operation);
        pl::Id book=0;for(auto id:snapshot->children(snapshot->root()))if(snapshot->object(id).name==name)book=id;
        if(request.placement.worksheet)book=snapshot->object(request.placement.worksheet).parent;
        const auto sheets=snapshot->children(book);for(std::size_t n=0;n<items.size();++n){items[n].workbook=book;items[n].worksheet=request.placement.worksheet?request.placement.worksheet:sheets.at(request.placement.mode==pl::ImportDestination::PerFileSheets?n:0);}
        work.check();
    }
};
}
