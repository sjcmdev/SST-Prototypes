#pragma once
#include <sst/plotlab/Tags.hpp>
namespace SST::Prototypes::PlotLab {
struct TagFileRule {std::string pattern;std::vector<sst::plotlab::MetadataField> fields;};
struct TagFileRules {
    std::filesystem::path path;
    std::string fingerprint;
    sst::plotlab::TagEdit edit;
    std::vector<TagFileRule> files;
    std::vector<std::string> ignore, names;
    bool replacesNames = false;
};
TagFileRules ReadTagFileRules(const sst::plotlab::Project&,const std::filesystem::path&);
sst::plotlab::MetadataValue ParseTagValue(std::string text,std::string& unit,bool quoted=false);
struct TagPreviewRow { sst::plotlab::ResolvedTag before, after; };
struct TagsPreview {
    sst::plotlab::TagEdit edit;
    std::vector<TagPreviewRow> rows;
    std::uint64_t project = 0, revision = 0;
    std::filesystem::path path;
};
TagsPreview PreviewTagsYaml(const sst::plotlab::Project&,sst::plotlab::Id,const std::filesystem::path&);
TagsPreview PreviewCurrentTags(const sst::plotlab::Project&,sst::plotlab::Id);
void SaveTagsYaml(const TagsPreview&,const std::filesystem::path&);
}
