#include <sst/plotlab/edges/ImportRecipeJson.hpp>
#include <sst/plotlab/edges/ImportMetadataJson.hpp>
#include "ProjectFiles.hpp"
#include "Core/IO/TextFileIO.hpp"
#include <array>
#include <fstream>
#include <stdexcept>
#include <cwctype>
#include <nlohmann/json.hpp>
#include <cmath>
#include <set>
#include <algorithm>
#ifdef _WIN32
#include <Windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace SST::Prototypes::PlotLab {
namespace {
constexpr std::string_view withoutImports="sst.plotlab.save-set.v1\nimports=0\n";
constexpr std::string_view withImports="sst.plotlab.save-set.v1\nimports=1\n";
auto Pending(const std::filesystem::path& file) {auto p=file;p+=".pending-save";return p;}
auto Sidecar(const std::filesystem::path& file,const char* suffix) {auto p=file;p+=suffix;return p;}
void Copy(const std::filesystem::path& from,const std::filesystem::path& to) {
    std::ifstream in(from,std::ios::binary);
    if(!in)throw std::runtime_error("Missing prepared project file: "+Path(from).Utf8());
    std::string error;
    if(!TextFileIO::Save(Path(to),[&](FILE* out) {
        std::array<char,65536> buffer;
        while(in) {in.read(buffer.data(),buffer.size());const auto size=static_cast<std::size_t>(in.gcount());if(std::fwrite(buffer.data(),1,size,out)!=size)return false;}
        return in.eof() && !in.bad();
    },error))throw std::runtime_error(error);
}
void Commit(const std::filesystem::path& destination,bool imports,const std::function<void(unsigned)>& afterCommit={}) {
    const auto directory=Pending(destination),staged=directory/destination.filename();
    // Check the entire generation before replacing any destination; recovery keeps these files intact.
    for(const auto* suffix:{"",".analysis.json"})if(!std::filesystem::is_regular_file(Sidecar(staged,suffix)))throw std::runtime_error("Incomplete prepared project generation");
    if(imports && !std::filesystem::is_regular_file(Sidecar(staged,".imports.json")))throw std::runtime_error("Missing prepared import state");
    const auto fonts=Sidecar(staged,".fonts");
    if(std::filesystem::exists(fonts))for(const auto& entry:std::filesystem::directory_iterator(fonts)) {
        if(!entry.is_regular_file())throw std::runtime_error("Invalid prepared font entry");
        Copy(entry.path(),Sidecar(destination,".fonts")/entry.path().filename());
    }
    Copy(Sidecar(staged,".analysis.json"),Sidecar(destination,".analysis.json"));
    if(afterCommit)afterCommit(1);
    if(imports)Copy(Sidecar(staged,".imports.json"),Sidecar(destination,".imports.json"));
    else std::filesystem::remove(Sidecar(destination,".imports.json"));
    if(afterCommit)afterCommit(2);
    Copy(staged,destination);
    if(afterCommit)afterCommit(3);
    // Removing the manifest is the commit point; an interrupted cleanup is harmless.
    std::filesystem::remove(directory/"ready");
    std::error_code ignored;std::filesystem::remove_all(directory,ignored);
}
}
bool RecoverPrepared(const std::filesystem::path& destination) {
    if(destination.empty())return false;
    const auto directory=Pending(destination),manifest=directory/"ready";
    if(!std::filesystem::exists(manifest))return false;
    std::string text,error;
    if(!TextFileIO::Load(Path(manifest),text,error))throw std::runtime_error(error);
    if(text!=withoutImports && text!=withImports)throw std::runtime_error("Unsupported project save manifest; prepared files retained");
    Commit(destination,text==withImports);
    return true;
}
ProjectFilesLock::ProjectFilesLock(const std::filesystem::path& destination) {
    if(destination.empty())return;
#ifdef _WIN32
    auto key=std::filesystem::weakly_canonical(std::filesystem::absolute(destination)).wstring();
    std::uint64_t hash=14695981039346656037ull;
    for(auto c:key){hash^=static_cast<std::uint64_t>(std::towlower(c));hash*=1099511628211ull;}
    const auto name=L"Local\\SST.PlotLab.Save."+std::to_wstring(hash);
    const auto handle=CreateMutexW(nullptr,FALSE,name.c_str());
    if(!handle)throw std::runtime_error("Cannot lock project files");
    const auto result=WaitForSingleObject(handle,0);
    if(result!=WAIT_OBJECT_0 && result!=WAIT_ABANDONED){CloseHandle(handle);throw std::runtime_error("Project files are in use; retry when the other open/save finishes");}
    native=reinterpret_cast<std::intptr_t>(handle);
#else
    native=::open(Sidecar(destination,".save-lock").c_str(),O_CREAT|O_RDWR,0600);
    if(native<0 || flock(static_cast<int>(native),LOCK_EX|LOCK_NB)!=0){if(native>=0)::close(static_cast<int>(native));native=-1;throw std::runtime_error("Project files are in use");}
#endif
    try {recovered=RecoverPrepared(destination);}
    catch(...) {
#ifdef _WIN32
        ReleaseMutex(reinterpret_cast<HANDLE>(native));CloseHandle(reinterpret_cast<HANDLE>(native));
#else
        ::close(static_cast<int>(native));
#endif
        native=-1;throw;
    }
}
ProjectFilesLock::~ProjectFilesLock() {
    if(native==-1)return;
#ifdef _WIN32
    ReleaseMutex(reinterpret_cast<HANDLE>(native));CloseHandle(reinterpret_cast<HANDLE>(native));
#else
    ::close(static_cast<int>(native));
#endif
}
bool RecoverProjectFiles(const std::filesystem::path& destination) {return ProjectFilesLock(destination).Recovered();}
ProjectSidecars LoadProjectSidecars(const std::filesystem::path& source) {
    ProjectSidecars state;state.workflow=LoadWorkflowState(source);
    const auto presets=Sidecar(source,".imports.json");
    if(!source.empty() && std::filesystem::exists(presets))state.presets=LoadImportPresets(presets,&state.ui,&state.recipes);
    return state;
}
void SaveProjectFiles(const std::filesystem::path& destination,const std::function<bool(const std::filesystem::path&)>& writer,
                      const std::function<void(unsigned)>& afterCommit) {
    if(destination.empty() || destination.filename().empty())throw std::invalid_argument("Project path is empty");
    if(!destination.parent_path().empty())std::filesystem::create_directories(destination.parent_path());
    ProjectFilesLock lock(destination);
    const auto directory=Pending(destination);
    // An unprepared generation never touched the previous project and can be discarded.
    if(std::filesystem::exists(directory))std::filesystem::remove_all(directory);
    std::filesystem::create_directory(directory);
    const bool imports=writer(directory/destination.filename());
    std::string error;
    if(!TextFileIO::Save(Path(directory/"ready"),imports?withImports:withoutImports,error))throw std::runtime_error(error);
    if(afterCommit)afterCommit(0);
    Commit(destination,imports,afterCommit);
}
}

namespace SST::Prototypes::PlotLab {
namespace {
using Json=nlohmann::json;
using pl::edges::importRecipeKeys;
Json RecipeFile(const pl::ImportRecipe& recipe) { return pl::edges::importRecipeJson(recipe); }
pl::ImportRecipe RecipeFile(const Json& value) { return pl::edges::importRecipeFromJson(value); }

}
void SaveImportPresets(const std::filesystem::path& path,const std::map<std::string,pl::ImportRecipe>& recipes,const ImportUiState* ui,const ImportRecipes* history) {
    const auto filename=path.filename().string();
    if(!filename.ends_with(".imports.json") && !filename.ends_with(".plotimport.json"))throw std::invalid_argument("Use a .plotimport.json preset file");
    if(filename.ends_with(".imports.json") && !ui && (!history || history->empty()))throw std::invalid_argument("Project sidecars are reserved; use a .plotimport.json preset file");
    Json bundle={{"format","sst.plotlab.imports"},{"version",1},{"presets",Json::object()}};
    for(const auto& [name,r]:recipes){if(name!=r.name)throw std::invalid_argument("Preset key/name mismatch");bundle["presets"][name]=RecipeFile(r);}
    if(ui) {std::vector<std::string> excluded;for(const auto& source:ui->excluded)excluded.push_back(Path(source).Utf8());std::vector<std::string> paths;for(const auto& source:ui->paths)paths.push_back(Path(source).Utf8());bundle["ui"]={{"recipe",RecipeFile(ui->recipe)},{"paths",paths},{"open",ui->open},{"excluded",excluded},{"recursive",ui->recursive},{"focused",ui->focused}};
        // Window view state is written only when it differs from the defaults (older sidecars stay byte-identical).
        if(ui->tab)bundle["ui"]["tab"]=ui->tab;if(ui->folderFile)bundle["ui"]["folder_file"]=ui->folderFile;if(ui->view!=2)bundle["ui"]["preview_view"]=ui->view;}
    if(ui && (ui->placement.mode!=pl::ImportDestination::PerFileSheets || ui->placement.worksheet || ui->refreshWorksheet || ui->refreshSource)) {
        bundle["ui"]["destination"]=static_cast<int>(ui->placement.mode);bundle["ui"]["target_worksheet"]=ui->placement.worksheet;bundle["ui"]["refresh_worksheet"]=ui->refreshWorksheet;bundle["ui"]["refresh_source"]=ui->refreshSource;
    }
    if(history)for(const auto& [key,r]:*history) {if(!r || key!=pl::importRecipeFingerprint(*r))throw std::invalid_argument("Historical recipe fingerprint mismatch");bundle["recipes"][key]=RecipeFile(*r);}
    std::string error;if(!TextFileIO::Save(Path(path),bundle.dump(2),error))throw std::runtime_error(error);
}
std::map<std::string,pl::ImportRecipe> LoadImportPresets(const std::filesystem::path& path,ImportUiState* ui,ImportRecipes* history) {
    std::string text,error;if(!TextFileIO::Load(Path(path),text,error))throw std::runtime_error(error);
    // Reject duplicate fields rather than silently accepting a different recipe.
    std::vector<std::set<std::string>> keys;
    const auto bundle=Json::parse(text,[&](int,Json::parse_event_t event,Json& value){
        if(event==Json::parse_event_t::object_start)keys.emplace_back();
        if(event==Json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)throw std::invalid_argument("Duplicate import preset field");
        if(event==Json::parse_event_t::object_end)keys.pop_back();return true;
    });
    importRecipeKeys(bundle,{"format","version","presets","ui","recipes"});if(bundle.at("format")!="sst.plotlab.imports" || !bundle.at("version").is_number_integer() || bundle.at("version")!=1)throw std::invalid_argument("Unsupported import preset schema");
    if(!bundle.at("presets").is_object())throw std::invalid_argument("Expected named import presets");
    if(bundle.contains("recipes") && !bundle.at("recipes").is_object())throw std::invalid_argument("Expected historical recipes object");
    std::map<std::string,pl::ImportRecipe> result;ImportUiState nextUi;ImportRecipes nextHistory;
    for(auto it=bundle.at("presets").begin();it!=bundle.at("presets").end();++it) {auto r=RecipeFile(it.value());if(r.name!=it.key())throw std::invalid_argument("Preset key/name mismatch");result.emplace(it.key(),std::move(r));}
    if(bundle.contains("recipes"))for(auto it=bundle.at("recipes").begin();it!=bundle.at("recipes").end();++it) {auto r=RecipeFile(it.value());if(it.key()!=pl::importRecipeFingerprint(r))throw std::invalid_argument("Historical recipe fingerprint mismatch");nextHistory.emplace(it.key(),std::make_shared<const pl::ImportRecipe>(std::move(r)));}
    if(bundle.contains("ui")) {const auto& state=bundle.at("ui");importRecipeKeys(state,{"recipe","paths","open","excluded","recursive","focused","destination","target_worksheet","refresh_worksheet","refresh_source","tab","folder_file","preview_view"});if(state.contains("recipe"))nextUi.recipe=RecipeFile(state.at("recipe"));for(const auto& source:state.value("paths",std::vector<std::string>{}))nextUi.paths.push_back(std::filesystem::u8path(source));nextUi.open=state.value("open",false);for(const auto& source:state.value("excluded",std::vector<std::string>{}))nextUi.excluded.push_back(std::filesystem::u8path(source));nextUi.recursive=state.value("recursive",false);nextUi.focused=state.value("focused",0);
        nextUi.tab=state.value("tab",0);nextUi.folderFile=state.value("folder_file",0);nextUi.view=state.value("preview_view",2);
        if(nextUi.tab<0 || nextUi.tab>4 || nextUi.folderFile<0 || nextUi.view<0 || nextUi.view>2)throw std::invalid_argument("Invalid import window state");
        const auto mode=state.value("destination",Json(0));if(!mode.is_number_integer() || mode<0 || mode>2)throw std::invalid_argument("Unknown import destination");nextUi.placement.mode=static_cast<pl::ImportDestination>(mode.get<int>());
        auto id=[&](const char* key)->pl::Id{if(!state.contains(key))return 0;const auto& value=state.at(key);if(!value.is_number_unsigned() && (!value.is_number_integer() || value.get<std::int64_t>()<0))throw std::invalid_argument("Expected nonnegative import object ID");return value.get<pl::Id>();};
        nextUi.placement.worksheet=id("target_worksheet");nextUi.refreshWorksheet=id("refresh_worksheet");nextUi.refreshSource=id("refresh_source");}
    if(result.empty() && !bundle.contains("ui") && nextHistory.empty())throw std::invalid_argument("Expected named import presets");
    if(ui)*ui=std::move(nextUi);if(history)*history=std::move(nextHistory);return result;
}
}
