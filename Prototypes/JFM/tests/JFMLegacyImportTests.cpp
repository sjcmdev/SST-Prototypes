#include <gtest/gtest.h>
#include "IO/JFMLegacyImport.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstring>
#include <fstream>

// Parity of the C++ legacy import (dat / scaps_iv) with the Python jfm_import reference.
// tests/fixtures/legacy-import/golden.json is produced by gen_golden.py from the Python parsers.
namespace SST::Prototypes::JFM {
namespace {
using Json = nlohmann::json;
namespace fs = std::filesystem;

Json LoadJson(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return Json::parse(in);
}
std::string Fnv(const std::vector<double> &values) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (double v : values) {
        unsigned char bytes[8];
        std::memcpy(bytes, &v, 8);
        for (unsigned char b : bytes) h = (h ^ b) * 0x100000001B3ull;
    }
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(h));
    return text;
}
std::string Normalize(std::string text, std::string root) {
    const auto lower = [](std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); }); return s; };
    const auto lowerRoot = lower(root);
    for (std::size_t at = lower(text).find(lowerRoot); at != std::string::npos; at = lower(text).find(lowerRoot, at + 6))
        text.replace(at, root.size(), "<ROOT>");
    return text;
}
JFMImportOptions ToOptions(const Json &o) {
    JFMImportOptions options;
    options.parser = o.value("parser", "auto");
    options.namePattern = o.value("name_pattern", "{stem}");
    options.shortNamePattern = o.value("short_name_pattern", "");
    options.variableDelimiter = o.value("variable_delimiter", "_");
    options.decimalSeparator = o.value("decimal_separator", "auto");
    options.delimiter = o.value("delimiter", "");
    for (const auto &r : o.value("custom_variables", Json::array()))
        options.customVariables.push_back({r.value("name", ""), r.value("source", "stem"), r.value("token_index", -1),
                                           r.value("substring_start", 0), r.value("substring_length", -1)});
    return options;
}
// Ancestor metadata above the repository differs per machine: compare an ancestor only when it lies under <ROOT>.
std::map<std::string, std::string> Comparable(std::map<std::string, std::string> meta) {
    for (int i = 1; i < 6; ++i) {
        const auto path = "parent_path_" + std::to_string(i);
        if (meta[path].rfind("<ROOT>", 0) != 0) { meta.erase(path); meta.erase("parent_folder_" + std::to_string(i)); }
    }
    return meta;
}
}

TEST(JFMLegacyImportParity, MatchesPythonReferenceOnExamplesAndFixtures) {
    const fs::path fixtures = fs::path(__FILE__).parent_path() / "fixtures" / "legacy-import";
    const fs::path jfm = fs::path(__FILE__).parent_path().parent_path();
    const auto cases = LoadJson(fixtures / "cases.json");
    const auto golden = LoadJson(fixtures / "golden.json");
    const auto rootU8 = jfm.lexically_normal().make_preferred().u8string();
    const std::string root(rootU8.begin(), rootU8.end());
    std::size_t compared = 0;
    for (const auto &item : cases) {
        const std::string id = item.at("id");
        SCOPED_TRACE(id);
        const auto &expected = golden.at(id);
        const auto options = ToOptions(item.at("options"));
        JFMLegacyParse actual;
        bool failed = false;
        try { actual = ParseLegacyFile(Path::FromResolved(jfm / std::string(item.at("file"))), options, item.value("sample", false)); }
        catch (const std::exception &) { failed = true; }
        ASSERT_EQ(failed, expected.value("error", false));
        if (failed) { ++compared; continue; }
        EXPECT_EQ(actual.warnings, expected.at("warnings").get<std::vector<std::string>>());
        ASSERT_EQ(actual.curves.size(), expected.at("curves").size());
        for (std::size_t i = 0; i < actual.curves.size(); ++i) {
            const auto &curve = actual.curves[i].characteristic;
            const auto &info = curve.info;
            const auto &want = expected.at("curves")[i];
            EXPECT_EQ(info.parser, expected.at("parser").get<std::string>());
            EXPECT_EQ(Normalize(info.name, root), want.at("name").get<std::string>());
            EXPECT_EQ(info.sourceRecordKey, want.at("record_key").get<std::string>());
            ASSERT_EQ(info.temperatureK.has_value(), !want.at("temperature").is_null());
            if (info.temperatureK) EXPECT_EQ(*info.temperatureK, want.at("temperature").get<double>());
            EXPECT_EQ(info.temperatureSource, want.at("temperature_source").get<std::string>());
            std::map<std::string, std::string> meta, wantMeta = want.at("metadata").get<std::map<std::string, std::string>>();
            for (const auto &[k, v] : info.metadata) meta[k] = Normalize(v, root);
            EXPECT_EQ(Comparable(meta), Comparable(wantMeta));
            ASSERT_EQ(info.columns.size(), want.at("columns").size());
            for (std::size_t c = 0; c < info.columns.size(); ++c)
                EXPECT_EQ((std::vector<std::string>{info.columns[c].name, info.columns[c].unit, info.columns[c].role}),
                          want.at("columns")[c].get<std::vector<std::string>>());
            const auto &sweep = want.at("sweep");
            EXPECT_EQ(info.sweep.direction, sweep[0].get<std::string>());
            ASSERT_EQ(info.sweep.vStart.has_value(), !sweep[1].is_null());
            if (info.sweep.vStart) { EXPECT_EQ(*info.sweep.vStart, sweep[1].get<double>()); EXPECT_EQ(*info.sweep.vStop, sweep[2].get<double>()); }
            EXPECT_EQ(info.sweep.pointCount, sweep[3].get<std::size_t>());
            EXPECT_EQ(info.qc.warnings, want.at("warnings").get<std::vector<std::string>>());
            EXPECT_EQ(actual.curves[i].header, want.at("header").get<std::string>());
            EXPECT_EQ(curve.data.voltage.size(), want.at("rows").get<std::size_t>());
            EXPECT_EQ(Fnv(curve.data.voltage), want.at("voltage").get<std::string>());
            EXPECT_EQ(Fnv(curve.data.current), want.at("current").get<std::string>());
            EXPECT_EQ(Fnv(curve.data.currentDensity), want.at("density").get<std::string>());
        }
        ++compared;
    }
    EXPECT_EQ(compared, cases.size());
    EXPECT_GE(compared, 90u);
}
}
