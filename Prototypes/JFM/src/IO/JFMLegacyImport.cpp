#include "Core/dspch.hpp"
#include "IO/JFMLegacyImport.hpp"
#include "IO/JFMNativeDat.hpp"
#include <sst/plotlab/Extensions.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <regex>

namespace SST::Prototypes::JFM {
namespace {
namespace fs = std::filesystem;
using Meta = std::map<std::string, std::string>;
constexpr const char *LegacyWhitespace = " \t\n\r\v\f\x1c\x1d\x1e\x1f";

std::string Strip(const std::string &s) {
    const auto b = s.find_first_not_of(LegacyWhitespace);
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(LegacyWhitespace) - b + 1);
}
std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
bool HasAlpha(const std::string &s) {
    return std::any_of(s.begin(), s.end(), [](unsigned char c) { return std::isalpha(c) || c >= 0x80; });
}

// Python float(): sign, inf/infinity/nan, decimal and exponent forms; no hex, no underscores.
std::optional<double> LegacyFloat(const std::string &text) {
    const std::string s = Strip(text);
    if (s.empty()) return {};
    std::size_t i = (s[0] == '+' || s[0] == '-') ? 1 : 0;
    const bool negative = s[0] == '-';
    const std::string rest = Lower(s.substr(i));
    if (rest == "inf" || rest == "infinity") return negative ? -HUGE_VAL : HUGE_VAL;
    if (rest == "nan") return std::nan("");
    if (rest.empty() || !(std::isdigit(static_cast<unsigned char>(rest[0])) || rest[0] == '.')) return {};
    double value = 0;
    const auto result = std::from_chars(rest.data(), rest.data() + rest.size(), value);
    if (result.ptr != rest.data() + rest.size()) return {};
    if (result.ec == std::errc::result_out_of_range) value = std::strtod(rest.c_str(), nullptr);
    else if (result.ec != std::errc{}) return {};
    return negative ? -value : value;
}

// Python repr(float).
std::string LegacyRepr(double v) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v < 0 ? "-inf" : "inf";
    if (v == 0) return std::signbit(v) ? "-0.0" : "0.0";
    char buffer[64];
    const auto end = std::to_chars(buffer, buffer + sizeof buffer, v, std::chars_format::scientific).ptr;
    std::string text(buffer, end);
    const bool negative = text[0] == '-';
    if (negative) text.erase(0, 1);
    const auto e = text.find('e');
    const int exponent = std::stoi(text.substr(e + 1));
    std::string digits = text.substr(0, e);
    digits.erase(std::remove(digits.begin(), digits.end(), '.'), digits.end());
    std::string out;
    if (exponent >= -4 && exponent < 16) {
        if (exponent >= static_cast<int>(digits.size()) - 1) out = digits + std::string(exponent - (digits.size() - 1), '0') + ".0";
        else if (exponent >= 0) out = digits.substr(0, exponent + 1) + "." + digits.substr(exponent + 1);
        else out = "0." + std::string(-exponent - 1, '0') + digits;
    } else {
        out = digits.substr(0, 1) + (digits.size() > 1 ? "." + digits.substr(1) : "");
        char tail[16];
        std::snprintf(tail, sizeof tail, "e%c%02d", exponent < 0 ? '-' : '+', std::abs(exponent));
        out += tail;
    }
    return negative ? "-" + out : out;
}

std::vector<std::string> SplitLines(const std::string &text) {
    std::vector<std::string> lines;
    std::size_t begin = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\n' && text[i] != '\r') continue;
        lines.push_back(text.substr(begin, i - begin));
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
        begin = i + 1;
    }
    if (begin < text.size()) lines.push_back(text.substr(begin));
    return lines;
}

std::string ReadSource(const Path &path, bool sampleOnly) {
    constexpr std::size_t PreviewBytes = 256 * 1024;
    std::ifstream in(path.Native(), std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open " + path.Utf8());
    std::string raw;
    if (!sampleOnly) {
        raw.assign(std::istreambuf_iterator<char>(in), {});
        return raw;
    }
    raw.resize(PreviewBytes + 1);
    raw.resize(static_cast<std::size_t>(in.read(raw.data(), static_cast<std::streamsize>(raw.size())).gcount()));
    if (raw.size() > PreviewBytes) {
        raw.resize(PreviewBytes);
        if (raw.find('\n') == std::string::npos) throw std::runtime_error("Import preview line exceeds the sample byte limit");
        raw.resize(raw.rfind('\n') + 1);
    }
    return raw;
}

std::vector<std::string> SplitOn(const std::string &line, const std::string &delimiter) {
    std::vector<std::string> parts;
    std::size_t begin = 0;
    for (;;) {
        const auto at = line.find(delimiter, begin);
        const auto part = line.substr(begin, at == std::string::npos ? at : at - begin);
        if (!part.empty()) parts.push_back(part);
        if (at == std::string::npos) return parts;
        begin = at + delimiter.size();
    }
}

struct Parse {
    std::string delimiter; // empty = auto
    std::string decimal = "auto";
    const JFMImportOptions &options;
};

std::vector<std::string> SplitColumns(const std::string &line, const Parse &p) {
    if (!p.delimiter.empty()) return SplitOn(line, p.delimiter);
    if (line.find(';') != std::string::npos) return SplitOn(line, ";");
    if (line.find('\t') != std::string::npos) return SplitOn(line, "\t");
    std::vector<std::string> parts;
    const std::string stripped = Strip(line);
    for (std::size_t b = 0; b < stripped.size();) {
        const auto s = stripped.find_first_not_of(LegacyWhitespace, b);
        if (s == std::string::npos) break;
        auto e = stripped.find_first_of(LegacyWhitespace, s);
        if (e == std::string::npos) e = stripped.size();
        parts.push_back(stripped.substr(s, e - s));
        b = e;
    }
    return parts;
}

std::optional<std::vector<double>> ParseNumericLine(const std::string &line, const Parse &p) {
    static const std::regex decimalComma(R"(^[+-]?\d+,\d+(?:[eE][+-]?\d+)?$)");
    std::vector<double> values;
    for (const auto &item : SplitColumns(line, p)) {
        auto normalized = Strip(item);
        if (normalized.empty()) continue;
        if (p.decimal == "," || (normalized.find(',') != std::string::npos && normalized.find('.') == std::string::npos &&
                                 std::regex_match(normalized, decimalComma)))
            std::replace(normalized.begin(), normalized.end(), ',', '.');
        const auto value = LegacyFloat(normalized);
        if (!value) return {};
        values.push_back(*value);
    }
    if (values.empty()) return {};
    return values;
}

bool IsComment(const std::string &line) { return line.starts_with('#') || line.starts_with("//") || line.starts_with('%'); }
std::string CommentText(const std::string &line) {
    const auto b = line.find_first_not_of("#/% ");
    return b == std::string::npos ? std::string{} : line.substr(b);
}

struct Block {
    std::vector<std::vector<double>> rows;
    std::vector<std::string> headerLines, headerColumns, warnings;
};

// One numeric block. Shared by dat (whole file is one block, blank lines skipped) and SCAPS (blank line = new block).
struct Split {
    std::vector<Block> blocks;
    std::vector<std::string> globalHeader;
};

Split SplitBlocks(const std::vector<std::string> &lines, const Parse &p, bool scaps) {
    Split split;
    Block current;
    const auto flush = [&] {
        if (!current.rows.empty()) split.blocks.push_back(std::move(current));
        current = {};
    };
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto line = Strip(lines[index]);
        if (line.empty()) {
            if (scaps) flush();
            continue;
        }
        if (IsComment(line)) {
            (scaps && current.rows.empty() ? split.globalHeader : current.headerLines).push_back(CommentText(line));
            continue;
        }
        auto parsed = ParseNumericLine(line, p);
        if (!parsed) {
            if (current.rows.empty() && HasAlpha(line)) {
                current.headerLines.push_back(line);
                current.headerColumns = SplitColumns(line, p);
                continue;
            }
            current.warnings.push_back("line_" + std::to_string(index + 1) + "_non_numeric");
            continue;
        }
        if (!current.rows.empty() && parsed->size() != current.rows.front().size()) {
            current.warnings.push_back("line_" + std::to_string(index + 1) + "_inconsistent_column_count");
            continue;
        }
        current.rows.push_back(std::move(*parsed));
    }
    flush();
    return split;
}

std::string InferRole(const std::string &name, std::size_t index) {
    const auto lowered = Lower(name);
    if (index == 0 || lowered.find("volt") != std::string::npos || lowered == "v" || lowered == "u") return "voltage";
    if (lowered.find('j') != std::string::npos || lowered.find("density") != std::string::npos) return "current_density";
    if (lowered.find("current") != std::string::npos || lowered == "i" || lowered == "a") return "current";
    return "value";
}
std::string InferUnit(const std::string &name) {
    static const std::regex unit(R"(\(([^)]+)\)|\[([^\]]+)\])");
    std::smatch match;
    if (!std::regex_search(name, match, unit)) return {};
    return match[1].matched ? match[1].str() : match[2].str();
}

std::optional<double> FindTemperature(const std::string &text) {
    static const std::regex kelvin(R"((?:^|[^A-Za-z0-9])(\d+(?:[.,]\d+)?)\s*K\b)", std::regex::icase);
    // A lone t after "_" is not a label (batch_t5); _T300 and _temp300 are. Case-sensitive on purpose.
    static const std::regex labelled(R"((?:(?:^|[^A-Za-z0-9_])[Tt]|_T|(?:^|[^A-Za-z0-9])[Tt][Ee][Mm][Pp](?:[Ee][Rr][Aa][Tt][Uu][Rr][Ee])?)\s*[_:= -]?\s*(\d+(?:[.,]\d+)?))");
    std::smatch match;
    for (const auto *pattern : {&kelvin, &labelled})
        if (std::regex_search(text, match, *pattern)) {
            auto number = match[1].str();
            std::replace(number.begin(), number.end(), ',', '.');
            return LegacyFloat(number);
        }
    return {};
}

// Python Path semantics for the parts the parser needs.
fs::path LegacyParent(const fs::path &p) {
    if (p == ".") return p;
    auto parent = p.parent_path();
    if (parent.empty() && !p.empty() && !p.has_root_path()) parent = ".";
    return parent;
}
std::string U8(const fs::path &p) { const auto s = p.u8string(); return {s.begin(), s.end()}; }
std::string LegacyName(const fs::path &p) { return p == "." ? std::string{} : U8(p.filename()); }
std::string LegacyStr(fs::path p) { return U8(p.make_preferred()); }

// str.format(**values) restricted to plain "{name}" fields; anything Python would reject (or that needs format
// specs) returns nullopt and the caller falls back exactly like build_curve_name does.
std::optional<std::string> LegacyFormat(const std::string &pattern, const Meta &values) {
    std::string out;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const char c = pattern[i];
        if (c == '}') {
            if (i + 1 < pattern.size() && pattern[i + 1] == '}') { out += '}'; ++i; continue; }
            return {};
        }
        if (c != '{') { out += c; continue; }
        if (i + 1 < pattern.size() && pattern[i + 1] == '{') { out += '{'; ++i; continue; }
        const auto close = pattern.find('}', i);
        if (close == std::string::npos) return {};
        auto field = pattern.substr(i + 1, close - i - 1);
        if (field.find('{') != std::string::npos) return {};
        if (field.size() >= 2 && field[field.size() - 2] == '!' && field.back() == 's') field.resize(field.size() - 2);
        const auto found = values.find(field);
        if (found == values.end()) return {};
        out += found->second;
        i = close;
    }
    return out;
}
std::string CurveName(const Meta &meta, const std::string &pattern) {
    if (auto formatted = LegacyFormat(pattern, meta)) return *formatted;
    for (const char *key : {"stem", "source_path"})
        if (const auto f = meta.find(key); f != meta.end() && !f->second.empty()) return f->second;
    return "curve";
}

void AddTokens(Meta &meta, const std::string &key, const std::string &text, const std::string &delimiter) {
    if (delimiter.empty()) return;
    std::size_t index = 0, begin = 0;
    for (;;) {
        const auto at = text.find(delimiter, begin);
        meta[key + "_" + std::to_string(index++)] = text.substr(begin, at == std::string::npos ? at : at - begin);
        if (at == std::string::npos) return;
        begin = at + delimiter.size();
    }
}
void AddCustomVariables(Meta &meta, const JFMImportOptions &options) {
    for (const auto &rule : options.customVariables) {
        const auto name = Strip(rule.name);
        const auto source = Strip(rule.source.empty() ? "stem" : rule.source);
        if (name.empty()) continue;
        std::string value = meta.count(source) ? meta[source] : std::string{};
        if (rule.tokenIndex >= 0 && !options.variableDelimiter.empty()) {
            std::vector<std::string> tokens;
            std::size_t begin = 0;
            for (;;) {
                const auto at = value.find(options.variableDelimiter, begin);
                tokens.push_back(value.substr(begin, at == std::string::npos ? at : at - begin));
                if (at == std::string::npos) break;
                begin = at + options.variableDelimiter.size();
            }
            value = static_cast<std::size_t>(rule.tokenIndex) < tokens.size() ? tokens[rule.tokenIndex] : std::string{};
        }
        const auto start = static_cast<std::size_t>(std::max(0, rule.substringStart));
        value = start >= value.size() ? std::string{}
                : rule.substringLength < 0 ? value.substr(start) : value.substr(start, static_cast<std::size_t>(rule.substringLength));
        meta[name] = value;
    }
}

JFMCharacteristic MakeCurve(const fs::path &source, const std::string &parser, const std::vector<std::vector<double>> &rows,
                            std::vector<JFMColumn> columns, const std::vector<std::string> &headerLines,
                            std::vector<std::string> warnings, const JFMImportOptions &options, const Meta &extra,
                            std::size_t recordIndex, const Path &sourcePath) {
    std::optional<double> temperature;
    std::string temperatureSource = "missing";
    const auto name = LegacyName(source);
    std::vector<std::string> parts{name};
    {
        auto p = source;
        for (int i = 0; i < 8; ++i) {
            const auto parent = LegacyParent(p);
            if (parent == p) break;
            parts.push_back(LegacyName(parent));
            p = parent;
        }
    }
    for (std::size_t i = 0; i < parts.size() && !temperature; ++i)
        if ((temperature = FindTemperature(parts[i]))) temperatureSource = i == 0 ? "filename" : "path";
    for (const auto &line : headerLines) {
        if (temperature) break;
        if ((temperature = FindTemperature(line))) temperatureSource = "header";
    }
    if (!temperature) warnings.push_back("temperature_missing");

    std::size_t voltageColumn = 0;
    for (std::size_t i = 0; i < columns.size(); ++i)
        if (columns[i].role == "voltage") { voltageColumn = i; break; }
    std::vector<double> voltage;
    for (const auto &row : rows) voltage.push_back(voltageColumn < row.size() ? row[voltageColumn] : 0.0);
    std::string direction = "unknown";
    if (voltage.size() >= 2) {
        const auto sign = [](double d) { return (d > 0) - (d < 0); };
        bool up = true, down = true;
        for (std::size_t i = 1; i < voltage.size(); ++i) {
            up &= voltage[i] - voltage[i - 1] > 0;
            down &= voltage[i] - voltage[i - 1] < 0;
        }
        if (up) direction = "increasing";
        else if (down) direction = "decreasing";
        else {
            direction = sign(voltage[1] - voltage[0]) != sign(voltage.back() - voltage[voltage.size() - 2]) ? "loop" : "non_monotonic";
            warnings.push_back("non_monotonic_sweep");
        }
    }

    const auto stem = U8(source.stem());
    const auto parent = LegacyParent(source);
    const auto grand = LegacyParent(parent);
    Meta meta{{"stem", stem}, {"file_name", name}, {"file_stem", stem}, {"folder", LegacyName(parent)},
              {"parent_folder", grand != parent ? LegacyName(grand) : ""}, {"source_path", LegacyStr(source)},
              {"folder_path", LegacyStr(parent)}, {"parent_path", grand != parent ? LegacyStr(grand) : ""}, {"parser", parser},
              {"temperature_source", temperatureSource}};
    meta["temperature_K"] = meta["T"] = temperature ? LegacyRepr(*temperature) : "";
    std::vector<fs::path> parents;
    for (auto p = LegacyParent(source);;) {
        parents.push_back(p);
        const auto next = LegacyParent(p);
        if (next == p) break;
        p = next;
    }
    for (std::size_t index = 1; index < 6; ++index) {
        meta["parent_folder_" + std::to_string(index)] = index < parents.size() ? LegacyName(parents[index]) : "";
        meta["parent_path_" + std::to_string(index)] = index < parents.size() ? LegacyStr(parents[index]) : "";
    }
    AddTokens(meta, "stem", stem, options.variableDelimiter);
    AddTokens(meta, "folder", LegacyName(parent), options.variableDelimiter);
    for (const auto &[key, value] : extra) meta[key] = value;
    AddCustomVariables(meta, options);
    for (const auto &rule : options.customVariables) {
        const auto customName = Strip(rule.name);
        if (customName.empty() || !meta.count(customName)) continue;
        const auto customValue = meta[customName];
        meta["variable_source." + customName] = "custom";
        if (customName != "T" && customName != "temperature_K") continue;
        auto raw = Strip(customValue);
        if (raw.ends_with('K')) raw = Strip(raw.substr(0, raw.size() - 1));
        std::replace(raw.begin(), raw.end(), ',', '.');
        const auto resolved = LegacyFloat(raw);
        if (!resolved) {
            // Legacy T labels may be text when the physical temperature is already known.
            if (customName == "T" && temperature && std::isfinite(*temperature) && *temperature > 0) continue;
            throw std::runtime_error("Invalid custom temperature '" + meta[customName] + "'");
        }
        if (!std::isfinite(*resolved) || *resolved <= 0) throw std::runtime_error("Invalid custom temperature '" + meta[customName] + "'");
        temperature = *resolved;
        temperatureSource = "custom";
        meta["T"] = meta["temperature_K"] = LegacyRepr(*resolved);
        meta["temperature_source"] = temperatureSource;
        meta["variable_source.T"] = meta["variable_source.temperature_K"] = "custom";
        std::erase(warnings, "temperature_missing");
    }
    const auto shortName = CurveName(meta, options.shortNamePattern);
    if (!options.shortNamePattern.empty() && !shortName.empty()) meta["short_name"] = shortName;

    JFMCharacteristic curve;
    auto &info = curve.info;
    info.name = CurveName(meta, options.namePattern);
    if (info.name.empty()) info.name = stem;
    info.measurement = "IV";
    info.sourcePath = sourcePath;
    info.sourceRecordKey = std::to_string(recordIndex);
    info.parser = parser;
    info.metadata = {meta.begin(), meta.end()};
    info.temperatureK = temperature;
    info.temperatureSource = temperatureSource;
    info.columns = std::move(columns);
    info.sweep.direction = direction;
    if (!voltage.empty()) { info.sweep.vStart = voltage.front(); info.sweep.vStop = voltage.back(); }
    info.sweep.pointCount = rows.size();
    info.qc.hasMissingTemperature = !temperature;
    info.qc.nonMonotonicSweep = std::find(warnings.begin(), warnings.end(), "non_monotonic_sweep") != warnings.end();
    info.qc.warnings = std::move(warnings);

    const auto column = [&](const std::string &role, std::size_t fallback) {
        std::size_t index = fallback;
        for (std::size_t i = 0; i < info.columns.size(); ++i)
            if (info.columns[i].role == role) { index = i; break; }
        std::vector<double> values;
        if (!rows.empty() && index < rows.front().size())
            for (const auto &row : rows) values.push_back(row[index]);
        return std::pair{index, values};
    };
    curve.data.voltage = column("voltage", 0).second;
    const auto current = column("current", 1);
    curve.data.current = current.second;
    curve.data.currentDensity = column("current_density", current.first).second;
    return curve;
}

std::vector<JFMColumn> MakeColumns(const std::vector<std::string> &headerColumns, std::size_t count) {
    std::vector<JFMColumn> columns;
    for (std::size_t i = 0; i < count; ++i) {
        auto name = i < headerColumns.size() ? headerColumns[i] : "col_" + std::to_string(i);
        columns.push_back({name, InferUnit(name), InferRole(name, i)});
    }
    return columns;
}

std::string Join(const std::vector<std::string> &lines) {
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) out += (i ? "\n" : "") + lines[i];
    return out;
}
} // namespace

bool CanImportLegacy(const JFMImportOptions &options) { return options.parser != "custom"; }

JFMLegacyParse ParseLegacyFile(const Path &path, const JFMImportOptions &options, bool sampleOnly) {
    Parse parse{options.delimiter, options.decimalSeparator, options};
    if (options.measurementProfile) {
        const auto &profile = *options.measurementProfile;
        if (parse.delimiter.empty() && profile.options.delimiter) parse.delimiter = std::string(1, profile.options.delimiter);
        if (parse.decimal == "auto" && profile.options.decimal) parse.decimal = std::string(1, profile.options.decimal);
        if (profile.encoding != "UTF-8" || sst::plotlab::hasImportHooks(profile) || !profile.mapping.empty() || profile.preambleLines ||
            !profile.options.extra.empty() || profile.options.header != sst::plotlab::RowMode::Detect ||
            profile.options.units != sst::plotlab::RowMode::Detect)
            throw std::invalid_argument("Unsupported measurement profile layout/hooks for the scripted adapter; metadata rules are supported.");
    }
    const fs::path source = path.Native();
    const bool scaps = options.parser == "scaps_iv" || (options.parser == "auto" && Lower(source.extension().string()) == ".iv");
    const auto split = SplitBlocks(SplitLines(ReadSource(path, sampleOnly)), parse, scaps);
    if (split.blocks.empty()) throw std::runtime_error(scaps ? "No SCAPS numeric IV blocks found." : "No numeric rows found.");

    JFMLegacyParse result;
    const std::string parser = scaps ? "scaps_iv" : "dat";
    for (std::size_t index = 0; index < split.blocks.size(); ++index) {
        const auto &block = split.blocks[index];
        std::vector<std::string> header = scaps ? split.globalHeader : std::vector<std::string>{};
        header.insert(header.end(), block.headerLines.begin(), block.headerLines.end());
        std::vector<std::string> warnings;
        if (scaps && split.blocks.size() > 1) warnings.push_back("multiple_curves");
        warnings.insert(warnings.end(), block.warnings.begin(), block.warnings.end());
        Meta extra;
        if (scaps) extra["batch_index"] = std::to_string(index + 1);
        auto curve = MakeCurve(source, parser, block.rows, MakeColumns(block.headerColumns, block.rows.front().size()), header,
                               std::move(warnings), options, extra, index, path);
        if (scaps && split.blocks.size() > 1) {
            char suffix[16];
            std::snprintf(suffix, sizeof suffix, "_%03zu", index + 1);
            curve.info.name += suffix;
        }
        result.warnings.insert(result.warnings.end(), curve.info.qc.warnings.begin(), curve.info.qc.warnings.end());
        result.curves.push_back({std::move(curve), Join(header)});
    }
    return result;
}

Result<JFMImportBatchResult> ImportLegacy(const std::vector<Path> &paths, const JFMImportOptions &options,
                                          const JFMPythonImportBridge::ProgressCallback &progress, bool sampleOnly) {
    JFMImportBatchResult batch;
    for (std::size_t index = 0; index < paths.size(); ++index) {
        const auto &path = paths[index];
        if (progress) progress(index, paths.size(), "Importing " + path.filename().Utf8());
        try {
            auto parsed = ParseLegacyFile(path, options, sampleOnly);
            batch.warnings.insert(batch.warnings.end(), parsed.warnings.begin(), parsed.warnings.end());
            for (auto &curve : parsed.curves) {
                ApplyJFMImportMetadata(curve.characteristic.info, path, curve.header, options, sampleOnly);
                curve.characteristic.info.importOptions = options;
                if (options.parser == "auto") curve.characteristic.info.importOptions.parser = curve.characteristic.info.parser;
                batch.characteristics.push_back(std::move(curve.characteristic));
            }
        } catch (const std::exception &error) {
            return StructuredError{ErrorCategory::IO, Severity::Error, "Could not import " + path.filename().Utf8(),
                path.Utf8() + ": " + error.what(), "Check the source path, numeric columns and delimiter; choose custom for a user script.",
                "JFMLegacyImport", std::string_view(error.what()).starts_with("Metadata conflict:") ? "import.metadata_conflict" : "jfm.import.legacy"};
        }
    }
    if (progress) progress(paths.size(), paths.size(), "Import complete");
    return batch;
}
} // namespace SST::Prototypes::JFM
