#pragma once
#include <sst/plotlab/Tags.hpp>
namespace SST::Prototypes::PlotLab {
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
