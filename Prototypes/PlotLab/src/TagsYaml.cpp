#include "TagsYaml.hpp"
#include <sst/plotlab/ImportWorkflow.hpp>
#include "Core/IO/TextFileIO.hpp"
#ifndef YAML_CPP_STATIC_DEFINE
#define YAML_CPP_STATIC_DEFINE
#endif
#include <yaml-cpp/yaml.h>
#include <charconv>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>

namespace SST::Prototypes::PlotLab {
namespace pl=sst::plotlab;
namespace {
void Keys(const YAML::Node& node,std::initializer_list<std::string_view> allowed) {
    if(!node.IsMap())throw YAML::RepresentationException(node.Mark(),"expected mapping");
    std::set<std::string> seen;
    for(const auto& item:node) {
        const auto key=item.first.as<std::string>();
        if(!seen.insert(key).second || std::find(allowed.begin(),allowed.end(),key)==allowed.end())throw YAML::RepresentationException(item.first.Mark(),"duplicate or unsupported key "+key);
    }
}
pl::MetadataValue Value(const YAML::Node& node,std::string& unit) {
    if(!node.IsScalar())throw YAML::RepresentationException(node.Mark(),"expected scalar or null");
    return ParseTagValue(node.Scalar(),unit,node.Tag()=="!");
}
void EmitValue(YAML::Emitter& out,const pl::MetadataValue& value) {
    if(const auto* text=std::get_if<std::string>(&value))out<<YAML::DoubleQuoted<<*text;
    else out<<std::get<double>(value);
}
}
pl::MetadataValue ParseTagValue(std::string text,std::string& unit,bool quoted) {
    std::string numberText=text;std::replace(numberText.begin(),numberText.end(),',','.');
    double number=0;const char* start=numberText.data();if(!numberText.empty() && *start=='+')++start;
    const auto parsed=std::from_chars(start,numberText.data()+numberText.size(),number);
    if(parsed.ec!=std::errc{})return text;
    // Identifiers with leading zeroes stay text, even when YAML calls them integers.
    if(start+1<parsed.ptr && *start=='0' && start[1]>='0' && start[1]<='9')return text;
    auto rest=std::string(parsed.ptr,static_cast<const char*>(numberText.data()+numberText.size()));
    const auto begin=rest.find_first_not_of(" \t");rest=begin==rest.npos?"":rest.substr(begin);
    if(!std::isfinite(number))throw std::invalid_argument("tag.yaml: nonfinite value");
    if(quoted && rest.empty())return text;
    if(!rest.empty())unit=std::move(rest);
    return number;
}
TagFileRules ReadTagFileRules(const pl::Project& p,const std::filesystem::path& path) try {
    if(std::filesystem::file_size(path)>1024*1024)throw std::invalid_argument("file exceeds 1 MiB");
    std::string text,error;if(!TextFileIO::Load(Path(path),text,error))throw std::runtime_error(error);
    const auto documents=YAML::LoadAll(text);
    if(documents.size()!=1)throw std::invalid_argument("expected one YAML document");
    const auto& yaml=documents.front();Keys(yaml,{"define","tags","files","ignore","names"});
    TagFileRules result;result.path=path;result.fingerprint=pl::importFingerprint(text);result.edit.target=p.root();
    std::set<std::string> names;
    if(const auto definitions=yaml["define"]) {
        if(!definitions.IsMap())throw std::invalid_argument("define must be a mapping");
        for(const auto& entry:definitions) {
            pl::TagDefinition d;d.name=entry.first.as<std::string>();if(!names.insert(d.name).second)throw YAML::RepresentationException(entry.first.Mark(),"duplicate definition");
            Keys(entry.second,{"id","unit","use_as","values","ask"});
            if(auto old=pl::tagDefinition(p,d.name))d.id=old->id;
            if(entry.second["id"])d.id=entry.second["id"].as<std::string>();
            if(entry.second["unit"])d.unit=entry.second["unit"].as<std::string>();
            if(entry.second["use_as"])d.useAs=entry.second["use_as"].as<std::string>();
            if(entry.second["ask"])d.ask=entry.second["ask"].as<std::string>();
            if(auto values=entry.second["values"]){if(!values.IsSequence())throw YAML::RepresentationException(values.Mark(),"values must be a sequence");for(const auto& v:values){auto u=d.unit;d.values.push_back(Value(v,u));}}
            result.edit.definitions.push_back(std::move(d));
        }
    }
    auto fields=[&](const YAML::Node& tags) {
        std::vector<pl::MetadataField> fields;std::set<std::string> seen;
        if(!tags.IsMap())throw YAML::RepresentationException(tags.Mark(),"tags must be a mapping");
        for(const auto& entry:tags) {
            pl::MetadataField f;f.name=entry.first.as<std::string>();if(!seen.insert(f.name).second)throw YAML::RepresentationException(entry.first.Mark(),"duplicate tag");
            if(const auto* d=pl::tagDefinition(p,f.name))f.units=d->unit;
            for(const auto& d:result.edit.definitions)if(d.name==f.name)f.units=d.unit;
            auto value=entry.second;
            if(value.IsMap()){Keys(value,{"value","unit"});if(value["unit"])f.units=value["unit"].as<std::string>();value=value["value"];if(!value)throw YAML::RepresentationException(entry.second.Mark(),"missing value");}
            f.suppressed=value.IsNull();if(!f.suppressed)f.value=Value(value,f.units);
            f.status=f.value?pl::MetadataStatus::Confirmed:pl::MetadataStatus::Missing;
            f.resolution="Explicit tags.yaml assignment";
            if(f.value)f.candidates.push_back({*f.value,"tags.yaml:"+f.name,Path(path).Utf8()+":"+std::to_string(entry.second.Mark().line+1),pl::MetadataSource::Sidecar});
            fields.push_back(std::move(f));
        }
        return fields;
    };
    if(auto tags=yaml["tags"])result.edit.fields=fields(tags);
    if(auto files=yaml["files"]) {
        if(!files.IsMap())throw YAML::RepresentationException(files.Mark(),"files must be an ordered mapping");
        std::set<std::string> seen;
        for(const auto& entry:files){auto pattern=entry.first.as<std::string>();if(!seen.insert(pattern).second)throw YAML::RepresentationException(entry.first.Mark(),"duplicate files pattern");result.files.push_back({std::move(pattern),fields(entry.second)});}
    }
    auto strings=[&](const YAML::Node& list,std::vector<std::string>& out) {
        if(!list.IsSequence())throw YAML::RepresentationException(list.Mark(),"expected a list");
        for(const auto& value:list){if(!value.IsScalar() || value.Scalar().empty() || value.Scalar().size()>4096)throw YAML::RepresentationException(value.Mark(),"expected a nonempty pattern up to 4096 bytes");out.push_back(value.Scalar());}
    };
    if(auto ignore=yaml["ignore"])strings(ignore,result.ignore);
    if(auto patterns=yaml["names"]){result.replacesNames=true;strings(patterns,result.names);}
    return result;
} catch(const YAML::Exception& e) {throw std::invalid_argument(Path(path).Utf8()+":"+std::to_string(e.mark.line+1)+": "+e.msg);}
  catch(const std::exception& e) {throw std::invalid_argument(Path(path).Utf8()+":1: "+e.what());}
TagsPreview PreviewTagsYaml(const pl::Project& p,pl::Id target,const std::filesystem::path& path) {
    auto rules=ReadTagFileRules(p,path);
    if(!rules.files.empty() || !rules.ignore.empty() || rules.replacesNames)throw std::invalid_argument(Path(path).Utf8()+":1: folder rules require Import a folder");
    TagsPreview preview;preview.edit=std::move(rules.edit);preview.edit.target=target;preview.project=p.id();preview.revision=p.revision();preview.path=path;
    auto snapshot=p.operationSnapshot();auto operation=pl::editTags(*snapshot,preview.edit);operation.apply(*snapshot);
    for(auto& d:preview.edit.definitions)if(const auto* saved=pl::tagDefinition(*snapshot,d.name))d.id=saved->id;
    for(const auto& f:preview.edit.fields)preview.rows.push_back({pl::resolveTag(p,target,f.name),pl::resolveTag(*snapshot,target,f.name)});
    return preview;
}
TagsPreview PreviewCurrentTags(const pl::Project& p,pl::Id target) {
    TagsPreview preview;preview.project=p.id();preview.revision=p.revision();preview.edit.target=target;preview.edit.definitions=pl::tagDefinitions(p);
    for(const auto& key:pl::tagNames(p,target)) {
        auto value=pl::resolveTag(p,target,key);
        if(value.state==pl::TagState::Missing)continue;
        if(value.state==pl::TagState::Conflict || value.state==pl::TagState::InvalidType)throw std::invalid_argument("tag.preview: resolve conflict before saving "+key);
        preview.edit.fields.push_back(value.field);preview.rows.push_back({value,std::move(value)});
    }
    return preview;
}
void SaveTagsYaml(const TagsPreview& preview,const std::filesystem::path& path) {
    YAML::Emitter out;out.SetDoublePrecision(17);out<<YAML::BeginMap<<YAML::Key<<"define"<<YAML::Value<<YAML::BeginMap;
    for(const auto& d:preview.edit.definitions) {
        out<<YAML::Key<<d.name<<YAML::Value<<YAML::BeginMap<<YAML::Key<<"id"<<YAML::Value<<d.id;
        if(!d.unit.empty())out<<YAML::Key<<"unit"<<YAML::Value<<d.unit;
        if(!d.useAs.empty())out<<YAML::Key<<"use_as"<<YAML::Value<<d.useAs;
        if(!d.ask.empty())out<<YAML::Key<<"ask"<<YAML::Value<<d.ask;
        if(!d.values.empty()){out<<YAML::Key<<"values"<<YAML::Value<<YAML::BeginSeq;for(const auto& v:d.values)EmitValue(out,v);out<<YAML::EndSeq;}
        out<<YAML::EndMap;
    }
    out<<YAML::EndMap<<YAML::Key<<"tags"<<YAML::Value<<YAML::BeginMap;
    for(const auto& row:preview.rows) {
        const auto& f=row.after.field;out<<YAML::Key<<f.name<<YAML::Value;
        if(f.suppressed)out<<YAML::Null;
        else if(f.value){out<<YAML::BeginMap<<YAML::Key<<"value"<<YAML::Value;EmitValue(out,*f.value);if(!f.units.empty())out<<YAML::Key<<"unit"<<YAML::Value<<f.units;out<<YAML::EndMap;}
        else throw std::invalid_argument("tag.yaml: cannot save unresolved preview");
    }
    out<<YAML::EndMap<<YAML::EndMap;if(!out.good())throw std::runtime_error("tag.yaml: cannot encode preview");
    std::string error;if(!TextFileIO::Save(Path(path),out.c_str(),error))throw std::runtime_error("tag.yaml: "+error);
}
}
