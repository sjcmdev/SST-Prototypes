#pragma once
#include <sst/plotlab/ImportWorkflow.hpp>

namespace SST::Prototypes::CapLab {
struct ImportSourceDiff {
    sst::plotlab::Id measurementId=0;
    sst::plotlab::ImportDiff changes;
    std::size_t oldRows=0,newRows=0;
    std::string source,oldSha256,newSha256;
    std::vector<std::string> names,units;
};
}
