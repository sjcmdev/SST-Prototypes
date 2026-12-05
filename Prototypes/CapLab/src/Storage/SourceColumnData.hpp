#pragma once
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

namespace SST::Prototypes::CapLab {
// Original instrument columns may differ from the selected, converted import columns.
struct SourceColumnData {
    std::optional<std::vector<std::shared_ptr<const std::vector<double>>>> columns;
    std::optional<std::vector<std::size_t>> rows;
    bool operator==(const SourceColumnData& other) const {
        if(rows!=other.rows || columns.has_value()!=other.columns.has_value())return false;
        if(!columns)return true;
        if(columns->size()!=other.columns->size())return false;
        for(std::size_t c=0;c<columns->size();++c) {
            const auto& a=*columns->at(c);const auto& b=*other.columns->at(c);
            if(a.size()!=b.size())return false;
            for(std::size_t r=0;r<a.size();++r)if(a[r]!=b[r] && !(std::isnan(a[r]) && std::isnan(b[r])))return false;
        }
        return true;
    }
    std::size_t storedBytes() const {
        std::size_t bytes=sizeof(*this);
        if(rows)bytes+=rows->capacity()*sizeof(std::size_t);
        if(columns)for(const auto& column:*columns)bytes+=sizeof(column)+column->capacity()*sizeof(double);
        return bytes;
    }
};
inline bool SameSourceColumns(const std::shared_ptr<const SourceColumnData>& a,const std::shared_ptr<const SourceColumnData>& b) {
    return a==b || (a && b && *a==*b);
}
}
