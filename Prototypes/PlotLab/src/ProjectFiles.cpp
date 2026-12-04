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
void Keys(const Json& j,std::initializer_list<std::string_view> allowed) {
    if(!j.is_object())throw std::invalid_argument("Expected import settings object");
    for(auto it=j.begin();it!=j.end();++it)if(std::find(allowed.begin(),allowed.end(),it.key())==allowed.end())throw std::invalid_argument("Unknown import field: "+it.key());
}
Json RecipeFile(const pl::ImportRecipe& r) {
    if(!std::isfinite(r.timeoutSeconds) || r.timeoutSeconds<=0)throw std::invalid_argument("Invalid hook timeout");
    if(static_cast<unsigned>(r.options.header)>2 || static_cast<unsigned>(r.options.units)>2)throw std::invalid_argument("Invalid import row mode");
    for(const auto& m:r.mapping)if(static_cast<unsigned>(m.role)>7)throw std::invalid_argument("Invalid mapping role");
    for(const auto& h:r.hooks)for(const auto& [name,value]:h.numbers)if(!std::isfinite(value))throw std::invalid_argument("Hook settings must be finite");
    Json mapping=Json::array(),hooks=Json::object();
    for(const auto& m:r.mapping)mapping.push_back({{"source",m.sourceName},{"name",m.outputName},{"units",m.units},{"role",m.role},{"required",m.required},{"numeric",m.numeric}});
    for(std::size_t i=0;i<r.hooks.size();++i) {const auto& h=r.hooks[i];hooks[pl::importStageNames[i]]={{"source",h.source},{"reference",h.reference},{"version",h.version},{"numbers",h.numbers},{"strings",h.strings}};}
    Json variables=Json::array(),resolutions=Json::array();
    for(const auto& v:r.variables)variables.push_back({{"id",v.id},{"field",v.field},{"delimiter",v.delimiter},{"prefix",v.prefix},{"suffix",v.suffix},{"key",v.key},{"units",v.units},{"source",v.source},{"token",v.token},{"start",v.start},{"length",v.length},{"line",v.line},{"numeric",v.numeric},{"required",v.required},{"confirm",v.confirm}});
    for(const auto& v:r.resolutions)resolutions.push_back({{"path",v.path},{"field",v.field},{"rule",v.rule},{"reason",v.reason},{"manual",v.manual?pl::edges::metadataValueJson(*v.manual):Json(nullptr)}});
    return {{"schema_version",r.schemaVersion},{"index_base",0},{"encoding",r.encoding},{"variables",std::move(variables)},{"resolutions",std::move(resolutions)},{"name",r.name},{"version",r.version},{"reference",r.reference},{"preamble_lines",r.preambleLines},{"timeout_s",r.timeoutSeconds},
        {"delimiter",r.options.delimiter?std::string(1,r.options.delimiter):""},{"decimal",r.options.decimal?std::string(1,r.options.decimal):""},
        {"header",r.options.header},{"units_row",r.options.units},{"extra",r.options.extra},{"mapping",std::move(mapping)},{"hooks",std::move(hooks)}};
}
pl::ImportRecipe RecipeFile(const Json& j) {
    Keys(j,{"name","version","reference","preamble_lines","timeout_s","delimiter","decimal","header","units_row","extra","mapping","hooks","schema_version","index_base","encoding","variables","resolutions"});
    pl::ImportRecipe r;r.schemaVersion=j.value("schema_version",1u);
    if(r.schemaVersion<1 || r.schemaVersion>2 || j.value("index_base",0)!=0)throw std::invalid_argument("Unsupported profile schema_version/index_base");
    r.encoding=j.value("encoding",std::string{"UTF-8"});
    for(const auto& v:j.value("variables",Json::array())) {
        Keys(v,{"id","field","delimiter","prefix","suffix","key","units","source","token","start","length","line","numeric","required","confirm"});
        pl::MetadataRule rule;rule.id=v.at("id");rule.field=v.at("field");rule.delimiter=v.value("delimiter",std::string{"_"});rule.prefix=v.value("prefix",std::string{});rule.suffix=v.value("suffix",std::string{});rule.key=v.value("key",std::string{});rule.units=v.value("units",std::string{});
        const int source=v.value("source",0);if(source<0 || source>3)throw std::invalid_argument("Invalid metadata source");rule.source=static_cast<pl::MetadataSource>(source);
        rule.token=v.value("token",0);rule.start=v.value("start",0);rule.length=v.value("length",-1);rule.line=v.value("line",0);rule.numeric=v.value("numeric",false);rule.required=v.value("required",true);rule.confirm=v.value("confirm",false);r.variables.push_back(std::move(rule));
    }
    for(const auto& v:j.value("resolutions",Json::array())){Keys(v,{"path","field","rule","reason","manual"});pl::MetadataResolution resolution;resolution.path=v.at("path");resolution.field=v.at("field");resolution.rule=v.value("rule",std::string{});resolution.reason=v.at("reason");if(v.contains("manual") && !v.at("manual").is_null())resolution.manual=pl::edges::metadataValueFromJson(v.at("manual"));r.resolutions.push_back(std::move(resolution));}
    r.name=j.value("name",r.name);r.version=j.value("version",r.version);r.reference=j.value("reference",r.reference);
    if(j.contains("preamble_lines") && !j.at("preamble_lines").is_number_integer())throw std::invalid_argument("Preamble lines must be an integer");
    const auto lines=j.value("preamble_lines",std::int64_t{0});if(lines<0)throw std::invalid_argument("Negative preamble lines");r.preambleLines=static_cast<std::size_t>(lines);
    r.timeoutSeconds=j.value("timeout_s",5.);if(!std::isfinite(r.timeoutSeconds) || r.timeoutSeconds<=0)throw std::invalid_argument("Invalid hook timeout");
    const auto separator=[&](const char* key){const auto text=j.value(key,std::string{});if(text.size()>1)throw std::invalid_argument("Separator must be one character or empty for Detect");return text.empty()?char{}:text.front();};
    r.options.delimiter=separator("delimiter");r.options.decimal=separator("decimal");
    const auto row=[&](const char* key){if(j.contains(key) && !j.at(key).is_number_integer())throw std::invalid_argument("Import row mode must be an integer");const int n=j.value(key,0);if(n<0 || n>2)throw std::invalid_argument("Invalid import row mode");return static_cast<pl::RowMode>(n);};
    r.options.header=row("header");r.options.units=row("units_row");r.options.extra=j.value("extra",pl::Parameters{});
    if(j.contains("mapping") && !j.at("mapping").is_array())throw std::invalid_argument("Expected import mapping array");
    if(j.contains("hooks") && !j.at("hooks").is_object())throw std::invalid_argument("Expected import hooks object");
    if(j.contains("mapping"))for(const auto& c:j.at("mapping")) {
        Keys(c,{"source","name","units","role","required","numeric"});pl::ImportMapping m;m.sourceName=c.at("source").get<std::string>();m.outputName=c.value("name",m.sourceName);m.units=c.value("units",std::string{});
        if(c.contains("role") && !c.at("role").is_number_integer())throw std::invalid_argument("Mapping role must be an integer");const int role=c.value("role",2);if(role<0 || role>7)throw std::invalid_argument("Invalid mapping role");m.role=static_cast<pl::Role>(role);m.required=c.value("required",true);m.numeric=c.value("numeric",true);r.mapping.push_back(std::move(m));
    }
    if(j.contains("hooks"))for(auto it=j.at("hooks").begin();it!=j.at("hooks").end();++it) {
        const auto stage=std::find(std::begin(pl::importStageNames),std::end(pl::importStageNames),it.key());if(stage==std::end(pl::importStageNames))throw std::invalid_argument("Unknown hook stage");
        const auto& h=it.value();Keys(h,{"source","reference","version","numbers","strings"});auto& hook=r.hooks[stage-std::begin(pl::importStageNames)];
        hook.source=h.value("source",std::string{});hook.reference=h.value("reference",std::string{});hook.version=h.value("version",std::string{"1"});hook.numbers=h.value("numbers",std::map<std::string,double>{});hook.strings=h.value("strings",pl::Parameters{});
        for(const auto& [name,value]:hook.numbers)if(!std::isfinite(value))throw std::invalid_argument("Hook settings must be finite");
    }
    return r;
}
}
void SaveImportPresets(const std::filesystem::path& path,const std::map<std::string,pl::ImportRecipe>& recipes,const ImportUiState* ui,const ImportRecipes* history) {
    const auto filename=path.filename().string();
    if(!filename.ends_with(".imports.json") && !filename.ends_with(".plotimport.json"))throw std::invalid_argument("Use a .plotimport.json preset file");
    if(filename.ends_with(".imports.json") && !ui && (!history || history->empty()))throw std::invalid_argument("Project sidecars are reserved; use a .plotimport.json preset file");
    Json bundle={{"format","sst.plotlab.imports"},{"version",1},{"presets",Json::object()}};
    for(const auto& [name,r]:recipes){if(name!=r.name)throw std::invalid_argument("Preset key/name mismatch");bundle["presets"][name]=RecipeFile(r);}
    if(ui) {std::vector<std::string> excluded;for(const auto& source:ui->excluded)excluded.push_back(Path(source).Utf8());std::vector<std::string> paths;for(const auto& source:ui->paths)paths.push_back(Path(source).Utf8());bundle["ui"]={{"recipe",RecipeFile(ui->recipe)},{"paths",paths},{"open",ui->open},{"excluded",excluded},{"recursive",ui->recursive},{"focused",ui->focused}};}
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
    Keys(bundle,{"format","version","presets","ui","recipes"});if(bundle.at("format")!="sst.plotlab.imports" || !bundle.at("version").is_number_integer() || bundle.at("version")!=1)throw std::invalid_argument("Unsupported import preset schema");
    if(!bundle.at("presets").is_object())throw std::invalid_argument("Expected named import presets");
    if(bundle.contains("recipes") && !bundle.at("recipes").is_object())throw std::invalid_argument("Expected historical recipes object");
    std::map<std::string,pl::ImportRecipe> result;ImportUiState nextUi;ImportRecipes nextHistory;
    for(auto it=bundle.at("presets").begin();it!=bundle.at("presets").end();++it) {auto r=RecipeFile(it.value());if(r.name!=it.key())throw std::invalid_argument("Preset key/name mismatch");result.emplace(it.key(),std::move(r));}
    if(bundle.contains("recipes"))for(auto it=bundle.at("recipes").begin();it!=bundle.at("recipes").end();++it) {auto r=RecipeFile(it.value());if(it.key()!=pl::importRecipeFingerprint(r))throw std::invalid_argument("Historical recipe fingerprint mismatch");nextHistory.emplace(it.key(),std::make_shared<const pl::ImportRecipe>(std::move(r)));}
    if(bundle.contains("ui")) {const auto& state=bundle.at("ui");Keys(state,{"recipe","paths","open","excluded","recursive","focused","destination","target_worksheet","refresh_worksheet","refresh_source"});if(state.contains("recipe"))nextUi.recipe=RecipeFile(state.at("recipe"));for(const auto& source:state.value("paths",std::vector<std::string>{}))nextUi.paths.push_back(std::filesystem::u8path(source));nextUi.open=state.value("open",false);for(const auto& source:state.value("excluded",std::vector<std::string>{}))nextUi.excluded.push_back(std::filesystem::u8path(source));nextUi.recursive=state.value("recursive",false);nextUi.focused=state.value("focused",0);
        const auto mode=state.value("destination",Json(0));if(!mode.is_number_integer() || mode<0 || mode>2)throw std::invalid_argument("Unknown import destination");nextUi.placement.mode=static_cast<pl::ImportDestination>(mode.get<int>());
        auto id=[&](const char* key)->pl::Id{if(!state.contains(key))return 0;const auto& value=state.at(key);if(!value.is_number_unsigned() && (!value.is_number_integer() || value.get<std::int64_t>()<0))throw std::invalid_argument("Expected nonnegative import object ID");return value.get<pl::Id>();};
        nextUi.placement.worksheet=id("target_worksheet");nextUi.refreshWorksheet=id("refresh_worksheet");nextUi.refreshSource=id("refresh_source");}
    if(result.empty() && !bundle.contains("ui") && nextHistory.empty())throw std::invalid_argument("Expected named import presets");
    if(ui)*ui=std::move(nextUi);if(history)*history=std::move(nextHistory);return result;
}
}
