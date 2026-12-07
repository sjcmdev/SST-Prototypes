#pragma once
#include "Storage/SourceColumnData.hpp"
#include <nlohmann/json.hpp>
#include <limits>

namespace SST::Prototypes::CapLab {
inline std::shared_ptr<const SourceColumnData> SourceColumnsFromJson(const nlohmann::json& j) {
    if(!j.contains("source_columns") && !j.contains("source_column_rows"))return {};
    SourceColumnData data;
    if(j.contains("source_columns")) {
        const auto& columns=j.at("source_columns");
        if(!columns.is_array())throw std::invalid_argument("Source columns must be an array.");
        data.columns.emplace();
        for(const auto& column:columns) {
            if(!column.is_array())throw std::invalid_argument("Source column must be an array.");
            std::vector<double> values;values.reserve(column.size());
            for(const auto& value:column) {
                if(!value.is_null() && !value.is_number())throw std::invalid_argument("Source column must be numeric.");
                values.push_back(value.is_null()?std::numeric_limits<double>::quiet_NaN():value.get<double>());
            }
            data.columns->push_back(std::make_shared<const std::vector<double>>(std::move(values)));
        }
    }
    if(j.contains("source_column_rows")) {
        const auto& rows=j.at("source_column_rows");
        if(!rows.is_array())throw std::invalid_argument("Source row indices must be an array.");
        data.rows.emplace();
        for(const auto& row:rows) {
            if(!row.is_number_integer() || (!row.is_number_unsigned() && row.get<std::int64_t>()<0))throw std::invalid_argument("Invalid source row index.");
            data.rows->push_back(row.get<std::size_t>());
        }
    }
    return std::make_shared<const SourceColumnData>(std::move(data));
}
inline void WriteSourceColumns(nlohmann::json& j,const std::shared_ptr<const SourceColumnData>& data) {
    if(!data)return;
    if(data->columns) {
        auto columns=nlohmann::json::array();
        for(const auto& column:*data->columns) {
            auto values=nlohmann::json::array();
            for(double value:*column)values.push_back(std::isfinite(value)?nlohmann::json(value):nlohmann::json(nullptr));
            columns.push_back(std::move(values));
        }
        j["source_columns"]=std::move(columns);
    }
    if(data->rows)j["source_column_rows"]=*data->rows;
}
}
