#include "FolderImport.hpp"
#include "TagsYaml.hpp"
#include <algorithm>
#include <set>
#include <charconv>
#include <limits>

namespace SST::Prototypes::PlotLab {
namespace {
std::string utf8(const std::filesystem::path& path) {return Path(path).Utf8();}
bool below(const std::filesystem::path& path,const std::filesystem::path& root) {
    auto relative=path.lexically_relative(root);return !relative.empty() && *relative.begin()!="..";
}
// Memoized full match: wildcard inputs cannot cause exponential backtracking.
struct Pattern {
    struct Token {std::string tag;char literal=0;bool many=false,required=false,directories=false;};
    std::vector<Token> tokens;
    explicit Pattern(std::string_view text,bool names=false) {
        if(text.empty() || text.size()>4096)throw std::invalid_argument("Invalid empty/oversize pattern");
        for(std::size_t i=0;i<text.size();++i) {
            if(names && text[i]=='{') {
                auto end=text.find('}',i+1);if(end==text.npos || end==i+1)throw std::invalid_argument("Invalid {tag} in names pattern");
                tokens.push_back({std::string(text.substr(i+1,end-i-1)),0,true,true});i=end;
            } else if(text[i]=='*') {
                bool deep=i+1<text.size() && text[i+1]=='*';if(deep)++i;
                bool directories=deep && i+1<text.size() && text[i+1]=='/';if(directories)++i;
                tokens.push_back({{},0,true,false,directories});
                if(deep && !directories)tokens.back().tag="/";
            } else tokens.push_back({{},text[i]});
        }
    }
    bool match(std::string_view name,std::vector<std::pair<std::string,std::string>>* captures=nullptr) const {
        if(name.size()>4096)throw std::invalid_argument("Import name/path exceeds 4096 bytes");
        const auto width=name.size()+1;std::vector<signed char> memo((tokens.size()+1)*width,-1);
        std::function<bool(std::size_t,std::size_t)> visit=[&](std::size_t t,std::size_t n) {
            auto& found=memo[t*width+n];if(found>=0)return found!=0;
            bool ok=false;
            if(t==tokens.size())ok=n==name.size();
            else {const auto& token=tokens[t];
                if(!token.many)ok=n<name.size() && name[n]==token.literal && visit(t+1,n+1);
                else for(std::size_t end=n;end<=name.size();++end) {
                    if(end>n && name[end-1]=='/' && token.tag!="/" && !token.directories)break;
                    if(token.required && end==n)continue;
                    if(token.directories && end!=n && name[end-1]!='/')continue;
                    if(visit(t+1,end)){ok=true;break;}
                }
            }
            found=ok?1:0;return ok;
        };
        if(!visit(0,0))return false;
        if(captures) {
            std::size_t n=0;
            for(std::size_t t=0;t<tokens.size();++t) {const auto& token=tokens[t];if(!token.many){++n;continue;}
                auto end=n+(token.required?1:0);for(;end<=name.size();++end)if((!token.directories || end==n || name[end-1]=='/') && visit(t+1,end))break;
                captures->push_back({token.tag,std::string(name.substr(n,end-n))});n=end;
            }
        }
        return true;
    }
};
bool pathMatch(std::string pattern,std::string path) {
    std::replace(path.begin(),path.end(),char(92),'/');
    bool anchored=pattern.starts_with('/');if(anchored)pattern.erase(0,1);Pattern match(pattern);
    if(match.match(path))return true;if(anchored)return false;
    for(auto slash=path.find('/');slash!=path.npos;slash=path.find('/',slash+1))if(match.match(std::string_view(path).substr(slash+1)))return true;
    return false;
}
std::vector<std::filesystem::path> directoriesIn(const std::filesystem::path& root,const pl::WorkContext& work) {
    std::vector<std::filesystem::path> result{root};std::error_code error;
    std::filesystem::recursive_directory_iterator it(root,error),end;
    if(error)throw std::invalid_argument(utf8(root)+": "+error.message());
    while(it!=end) {
        work.check();const auto path=it->path();
        if(it->is_symlink(error)){it.disable_recursion_pending();}
        else if(it->is_directory(error))result.push_back(path);
        it.increment(error);if(error)throw std::invalid_argument(utf8(path)+": "+error.message());
    }
    return result;
}
void merge(std::vector<pl::MetadataField>& fields,pl::MetadataField field) {
    auto previous=std::find_if(fields.begin(),fields.end(),[&](const auto& f){return f.name==field.name;});
    if(previous==fields.end()){fields.push_back(std::move(field));return;}
    if(previous->manual)return;
    auto candidates=std::move(previous->candidates);candidates.insert(candidates.end(),field.candidates.begin(),field.candidates.end());field.candidates=std::move(candidates);*previous=std::move(field);
}
class FolderWorker final:public MeasurementImportJob {
public:
    std::vector<std::filesystem::path> roots;
    std::map<std::filesystem::path,TagFileRules> rules;
    std::unique_ptr<pl::Project> definitions;
    std::vector<pl::ImportFileFingerprint> configs;
    bool folderMode=false;
    std::vector<ImportSourceEntry> Sources(const pl::WorkContext& work) override {
        for(const auto& plan:request.accepted)if(plan)for(const auto& file:plan->constituentFiles) {
            work.check();if(std::filesystem::u8path(file.path).filename()!="tags.yaml")continue;
            if(file.missing){if(std::filesystem::exists(std::filesystem::u8path(file.path)))throw std::invalid_argument(file.path+":1: config appeared since Validate All; preview again");}
            else {pl::ImportPlan config;config.path=file.path;config.fingerprint=file.fingerprint;if(!pl::importSourceUnchanged(config,work))throw std::invalid_argument(file.path+":1: config changed since Validate All; preview again");}
        }
        if(roots.empty() && request.refreshWorksheet) {
            for(auto id=snapshot->object(request.refreshWorksheet).parent;id;id=snapshot->object(id).parent)if(const auto* folder=std::get_if<pl::Folder>(&snapshot->object(id).data);folder && !folder->sourceDirectory.empty())roots={std::filesystem::u8path(folder->sourceDirectory)};
        }
        definitions=snapshot->operationSnapshot();
        std::vector<Path> paths;for(const auto& path:request.paths)paths.emplace_back(path);
        auto sources=CollectMeasurementSources(paths,folderMode || request.recursive);
        std::set<std::filesystem::path> directories;
        auto ancestors=[&](std::filesystem::path folder,const std::filesystem::path& root) {
            while(below(folder,root)){directories.insert(folder);if(folder==root)break;folder=folder.parent_path();}
        };
        for(const auto& source:sources){work.check();auto root=source.source.path.Native().parent_path();for(const auto& r:roots)if(below(source.source.path.Native(),r) && r.native().size()<root.native().size())root=r;ancestors(source.source.path.Native().parent_path(),root);}
        // Preflight even empty or ignored descendants, before any project operation is published.
        for(const auto& root:roots)for(const auto& directory:directoriesIn(root,work))directories.insert(directory);
        for(const auto& directory:directories) {
            work.check();auto path=directory/"tags.yaml";if(!std::filesystem::exists(path)){configs.push_back({utf8(path),{},true});continue;}
            auto rule=ReadTagFileRules(*definitions,path);
            for(const auto& pattern:rule.names)(void)Pattern(pattern,true);
            for(const auto& pattern:rule.ignore)(void)Pattern(pattern.starts_with('/')?pattern.substr(1):pattern);
            for(const auto& file:rule.files)(void)Pattern(file.pattern.starts_with('/')?file.pattern.substr(1):file.pattern);
            auto edit=rule.edit;edit.fields.clear();auto op=pl::editTags(*definitions,edit);op.apply(*definitions);
            auto scratch=definitions->operationSnapshot();edit=rule.edit;edit.target=scratch->root();(void)pl::editTags(*scratch,edit);
            for(const auto& file:rule.files){edit.fields=file.fields;(void)pl::editTags(*scratch,edit);}
            configs.push_back({utf8(path),rule.fingerprint});
            rules.emplace(directory,std::move(rule));
        }
        std::erase_if(sources,[&](const auto& source){if(source.error)return false;for(const auto& [directory,rule]:rules)if(below(source.source.path.Native(),directory))for(const auto& pattern:rule.ignore)if(pathMatch(pattern,utf8(source.source.path.Native().lexically_relative(directory))))return true;return false;});
        return sources;
    }
    pl::ImportPlan Plan(const ImportSource& source,const pl::WorkContext& work) override {
        auto adapter=hooks;std::string namePattern,unread;std::vector<std::pair<std::string,std::string>> groups;
        adapter.metadata=[&](std::vector<pl::MetadataField>& metadata,const pl::ImportHookContext& context) {
            std::vector<const TagFileRules*> inherited;
            for(const auto& [directory,rule]:rules)if(below(source.path.Native(),directory))inherited.push_back(&rule);
            const std::vector<std::string>* patterns=nullptr;
            for(const auto* rule:inherited)if(rule->replacesNames)patterns=&rule->names;
            if(patterns)for(const auto& pattern:*patterns) {
                std::vector<std::pair<std::string,std::string>> captures;Pattern matcher(pattern,true);
                // Extension-free note examples match the complete stem; explicit extensions match the complete filename.
                const auto name=pattern.find('.')==std::string::npos?source.path.Native().stem():source.path.Native().filename();
                if(!matcher.match(utf8(name),&captures))continue;
                namePattern=pattern;
                for(const auto& [name,text]:captures) {
                    if(name.empty() || name=="/"){if(!unread.empty())unread+=" | ";unread+=text;continue;}
                    pl::MetadataField field;field.name=name;
                    if(auto d=pl::tagDefinition(*definitions,name))field.units=d->unit;
                    field.value=ParseTagValue(text,field.units);field.status=pl::MetadataStatus::Extracted;
                    field.candidates.push_back({*field.value,"names:"+name,pattern,pl::MetadataSource::FileStem});
                    auto previous=std::find_if(metadata.begin(),metadata.end(),[&](const auto& f){return f.name==name;});
                    if(previous==metadata.end())metadata.push_back(std::move(field));
                    else {previous->candidates.insert(previous->candidates.begin(),field.candidates.begin(),field.candidates.end());if(previous->units.empty())previous->units=field.units;}
                }
                break;
            }
            metadata=pl::resolveImportMetadata(std::move(metadata),context.path,request.recipe);
            // Deliberate assignments keep all replaced candidates, but require no interactive resolution.
            for(const auto* rule:inherited) {
                for(const auto& field:rule->edit.fields)merge(metadata,field);
                for(const auto& file:rule->files)if(pathMatch(file.pattern,utf8(source.path.Native().lexically_relative(rule->path.parent_path()))))for(const auto& field:file.fields)merge(metadata,field);
            }
            for(auto& field:metadata) {
                if(auto d=pl::tagDefinition(*definitions,field.name)){field.definition=d->id;if(field.units.empty())field.units=d->unit;}
                if(field.status!=pl::MetadataStatus::Conflict)continue;
                std::string signature=field.name+"\n"+field.units;
                for(const auto& candidate:field.candidates){signature+='\n';signature+=candidate.rule;signature+=':';signature+=std::to_string(static_cast<unsigned>(candidate.source));signature+=':';if(const auto* number=std::get_if<double>(&candidate.value)){char text[64];auto result=std::to_chars(text,text+sizeof(text),*number,std::chars_format::general,std::numeric_limits<double>::max_digits10);signature.append(text,result.ptr);}else signature+=std::get<std::string>(candidate.value);}
                const auto group="group:"+pl::importFingerprint(signature);groups.emplace_back(field.name,group);
                for(const auto& resolution:request.recipe.resolutions)if(resolution.path==group && resolution.field==field.name) {
                    if(resolution.reason.empty())throw std::invalid_argument("Conflict group requires a recorded reason");
                    auto choice=std::find_if(field.candidates.begin(),field.candidates.end(),[&](const auto& c){return c.rule==resolution.rule;});
                    if(choice==field.candidates.end())throw std::invalid_argument("Conflict group candidate changed; preview again");
                    field.value=choice->value;field.status=pl::MetadataStatus::Confirmed;field.resolution=resolution.reason;
                }
            }
        };
        auto plan=pl::planImportFile(source.path.Native(),request.recipe,adapter,trusted,work,!request.validate && !request.publish);
        if(request.placement.mode!=pl::ImportDestination::PerFileSheets && !plan.measurement.selected.empty() && plan.measurement.selected!="generic") {
            plan.table.reset();plan.diagnostics.push_back({pl::ImportError::Schema,"Default measurement processing requires New sheets per file; choose Generic Table for append"});
        }
        plan.namePattern=std::move(namePattern);plan.unreadName=std::move(unread);plan.conflictGroups=std::move(groups);
        for(const auto& config:configs)if(below(source.path.Native(),std::filesystem::u8path(config.path).parent_path()))plan.constituentFiles.push_back(config);
        if(plan.table) {
            // Annotate before publication; numeric arrays stay in their existing owner.
            auto table=std::const_pointer_cast<pl::Table>(plan.table);
            table->source["name_pattern"]=plan.namePattern;table->source["unread_name"]=plan.unreadName;
        }
        return plan;
    }
    bool Review(const pl::WorkContext& work) override {
        if(!folderMode || request.placement.mode!=pl::ImportDestination::PerFileSheets || request.placement.worksheet)return false;
        for(auto& item:items)if(item.plan && item.plan->ready() && item.plan->fullyValidated) {
            work.check();
            for(const auto& [id,object]:snapshot->objects())if(const auto* sheet=std::get_if<pl::Worksheet>(&object->data))for(const auto& link:sheet->importLinks)if(std::filesystem::u8path(link.path)==std::filesystem::u8path(item.plan->path)) {
                if(item.diff){item.diagnostics.push_back({pl::ImportError::Conflict,"Ambiguous source; use explicit re-import"});break;}
                try{item.diff=pl::diffImport(*snapshot,id,link.id,*item.plan);}catch(const std::exception& e){work.check();item.diagnostics.push_back({pl::ImportError::Conflict,e.what()});}
            }
        }
        return true;
    }
    bool Publish(const pl::WorkContext& work) override {
        if(!folderMode)return false;
        auto staged=snapshot->operationSnapshot();std::vector<pl::Operation> pending;
        staged->setOperationRecorder([&](pl::Operation op){pending.push_back(std::move(op));});
        auto apply=[&](pl::Operation op){if(!op.empty())op.apply(*staged);};
        auto edit=pl::TagEdit{};edit.target=staged->root();edit.definitions=pl::tagDefinitions(*definitions);
        for(const auto& item:items)if(item.plan)for(const auto& field:item.plan->parsedPreview.metadata)if(std::none_of(edit.definitions.begin(),edit.definitions.end(),[&](const auto& d){return d.name==field.name;}))edit.definitions.push_back({{},field.name,field.units});
        apply(pl::editTags(*staged,edit));
        if(request.placement.mode!=pl::ImportDestination::PerFileSheets || request.placement.worksheet) {
            for(auto& item:items){work.check();if(!item.plan || !item.plan->ready() || !item.plan->fullyValidated || !item.diagnostics.empty())return true;if(!pl::importSourceUnchanged(*item.plan,work)){item.diagnostics.push_back({pl::ImportError::Conflict,"Source/config changed since Validate All"});return true;}}
            std::vector<pl::ImportDataset> datasets;for(const auto& item:items)datasets.push_back({item.plan->outputName,item.plan->table});
            const auto before=staged->children(staged->root());auto name=request.recipe.name;unsigned suffix=2;
            while(std::any_of(before.begin(),before.end(),[&](auto id){return staged->object(id).name==name;}))name=request.recipe.name+" "+std::to_string(suffix++);
            apply(pl::importTables(*staged,staged->root(),name,datasets,request.placement));
            pl::Id book=request.placement.worksheet?staged->object(request.placement.worksheet).parent:0;
            if(!book)for(auto id:staged->children(staged->root()))if(std::find(before.begin(),before.end(),id)==before.end())book=id;
            const auto sheets=staged->children(book);for(std::size_t n=0;n<items.size();++n){items[n].workbook=book;items[n].worksheet=request.placement.worksheet?request.placement.worksheet:sheets.at(request.placement.mode==pl::ImportDestination::PerFileSheets?n:0);}
            work.check();staged->setOperationRecorder({});snapshot=std::move(staged);operations=std::move(pending);return true;
        }
        auto folder=[&](pl::Id parent,const std::filesystem::path& directory) {
            for(auto id:staged->children(parent))if(std::holds_alternative<pl::Folder>(staged->object(id).data) && std::get<pl::Folder>(staged->object(id).data).sourceDirectory==utf8(directory))return id;
            auto id=staged->reserveId();pl::Object object{id,parent,utf8(directory.filename()),0,pl::Folder{}};std::get<pl::Folder>(object.data).sourceDirectory=utf8(directory);apply(staged->change("Import folder",{std::move(object)}));
            return id;
        };
        std::map<std::filesystem::path,pl::Id> folders;
        for(const auto& root:roots) {
            work.check();folders[root]=folder(staged->root(),root);
            for(const auto& child:directoriesIn(root,work)) {
                auto directory=child;std::vector<std::filesystem::path> chain;
                while(below(directory,root) && !folders.contains(directory)){chain.push_back(directory);directory=directory.parent_path();}
                for(auto it=chain.rbegin();it!=chain.rend();++it){work.check();folders[*it]=folder(folders.at(it->parent_path()),*it);}
            }
        }
        for(const auto& [directory,id]:folders) {
            auto object=staged->object(id);auto& own=object.tags;const auto before=own;
            const auto yaml=rules.find(directory);
            std::erase_if(own,[&](const auto& field){return !field.manual && std::any_of(field.candidates.begin(),field.candidates.end(),[](const auto& c){return c.source==pl::MetadataSource::Sidecar;});});
            if(yaml!=rules.end())for(auto field:yaml->second.edit.fields) {
                if(const auto* definition=pl::tagDefinition(*staged,field.name)){field.definition=definition->id;if(field.units.empty())field.units=definition->unit;}
                merge(own,std::move(field));
            }
            if(own!=before)apply(staged->change("Import folder tags",{std::move(object)}));
        }
        for(auto& item:items) {
            work.check();if(!item.plan || !item.plan->ready() || !item.plan->fullyValidated || !item.diagnostics.empty())continue;
            const auto checkpoint=pending.size();
            try {
                if(!pl::importSourceUnchanged(*item.plan,work))throw std::invalid_argument("Source/config changed since Validate All");
                auto directory=std::filesystem::u8path(item.plan->path).parent_path();auto parent=folders.contains(directory)?folders.at(directory):staged->root();
                pl::Id sheet=0,source=0;
                for(const auto& [id,object]:staged->objects())if(const auto* value=std::get_if<pl::Worksheet>(&object->data))for(const auto& link:value->importLinks)if(std::filesystem::u8path(link.path)==std::filesystem::u8path(item.plan->path)){if(sheet)throw std::invalid_argument("Ambiguous source; use explicit re-import");sheet=id;source=link.id;}
                if(sheet) {
                    item.diff=pl::diffImport(*staged,sheet,source,*item.plan);
                    apply(pl::refreshImport(*staged,sheet,source,*item.plan,request.replaceLocal,request.acceptGrid));
                    // Import snapshots must not replace existing derived columns; flag them after source changes.
                    if(!item.diff->unchanged)for(auto id:staged->children(sheet))if(std::get<pl::Column>(staged->object(id).data).comments.starts_with("Import snapshot:")) {
                        auto object=staged->object(sheet);std::get<pl::Worksheet>(object.data).analysisOutdated=true;apply(staged->change("Review preserved import processing",{std::move(object)}));break;
                    }
                    item.worksheet=sheet;item.workbook=staged->object(sheet).parent;item.reused=true;
                } else {
                    auto name=item.plan->outputName;
                    auto before=staged->children(parent);apply(pl::importTables(*staged,parent,name,{{name,item.plan->table}}));
                    pl::Id imported=0;for(auto id:staged->children(parent))if(std::find(before.begin(),before.end(),id)==before.end())imported=id;
                    item.workbook=imported;item.worksheet=staged->children(imported).front();
                }
                if(!item.reused || !item.diff || !item.diff->unchanged)pl::processMeasurement(*staged,item.worksheet,item.plan->measurement,request.recipe.options.extra,work);
            } catch(const std::exception& e){
                // Recorder proposals are unapplied; rebuild the successful prefix only on failure.
                pending.resize(checkpoint);staged=snapshot->operationSnapshot();
                for(auto op:pending){work.check();op.apply(*staged);}
                staged->setOperationRecorder([&](pl::Operation op){pending.push_back(std::move(op));});
                item.workbook=item.worksheet=0;item.reused=false;
                work.check();item.diagnostics.push_back({pl::ImportError::Conflict,e.what()});
            }
        }
        if(std::none_of(items.begin(),items.end(),[](const auto& item){return item.worksheet!=0;}))return true;
        work.check();staged->setOperationRecorder({});snapshot=std::move(staged);operations=std::move(pending);return true;
    }
};
}
Ref<MeasurementImportJob> FolderImportWorker(const ImportRequest& request) {
    auto worker=CreateRef<FolderWorker>();worker->roots=request.folderRoots;worker->folderMode=!worker->roots.empty() || pl::measurementRecognitionEnabled(request.recipe.options.extra,!request.recipe.mapping.empty());return worker;
}
}
