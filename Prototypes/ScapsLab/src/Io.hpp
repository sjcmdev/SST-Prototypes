#pragma once
#include "Core/IO/TextFileIO.hpp"
#include <nlohmann/json.hpp>
#include <yaml-cpp/yaml.h>
#include <cmath>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
// ScapsLab file IO seam: every disk access of the app goes through these helpers so tests can assert that none runs on the UI thread
// (Io::Watch(true) on the thread that plays "UI"; Io::UiCalls() lists what touched the disk from it). Production cost: one relaxed atomic load.
namespace SST::ScapsLab::Io {
inline nlohmann::json FromYaml(const YAML::Node &n) {
    if (n.IsNull()) return nullptr;
    if (n.IsSequence()) { auto a=nlohmann::json::array(); for (const auto &v:n) a.push_back(FromYaml(v)); return a; }
    if (n.IsMap()) { auto o=nlohmann::json::object(); for (const auto &v:n) o[v.first.as<std::string>()]=FromYaml(v.second); return o; }
    const auto s=n.Scalar();
    if (n.Tag()=="!" || n.Tag()=="tag:yaml.org,2002:str") return s;
    if (s=="true") return true;
    if (s=="false") return false;
    try { std::size_t used; const auto v=std::stoll(s,&used); if(used==s.size()) return v; } catch (...) {}
    try { std::size_t used; const double v=std::stod(s,&used); if (used==s.size() && std::isfinite(v)) return v; } catch (...) {}
    return s;
}
inline YAML::Node ToYaml(const nlohmann::json &j) {
    if (j.is_object()) { YAML::Node n(YAML::NodeType::Map); for (auto it=j.begin();it!=j.end();++it) n[it.key()]=ToYaml(it.value()); return n; }
    if (j.is_array()) { YAML::Node n(YAML::NodeType::Sequence); for (const auto &v:j) n.push_back(ToYaml(v)); return n; }
    if (j.is_null()) return YAML::Node(YAML::NodeType::Null);
    if (j.is_string()) { const auto s=j.get<std::string>(); YAML::Node n(s);
        if (s!=".inf" && s!="-.inf" && s!=".nan") n.SetTag("tag:yaml.org,2002:str"); return n; }
    if(j.is_boolean())return YAML::Node(j.get<bool>());
    if(j.is_number_integer())return YAML::Node(j.get<std::int64_t>());
    if(j.is_number_unsigned())return YAML::Node(j.get<std::uint64_t>());
    YAML::Node n(j.get<double>());n.SetTag("tag:yaml.org,2002:float");return n;
}

struct State {std::atomic<bool> on{false};std::thread::id ui;std::mutex m;std::vector<std::string> calls;};
inline State &S() {static State s;return s;}
inline void Watch(bool on) {auto &s=S();if(on)s.ui=std::this_thread::get_id();{std::lock_guard l(s.m);s.calls.clear();}s.on.store(on,std::memory_order_release);}
inline std::vector<std::string> UiCalls() {auto &s=S();std::lock_guard l(s.m);return s.calls;}
inline void Note(const char *what,const std::string &path) {
    auto &s=S();if(!s.on.load(std::memory_order_relaxed) || std::this_thread::get_id()!=s.ui) return;
    std::lock_guard l(s.m);s.calls.push_back(std::string(what)+" "+path);
}
inline bool Load(const std::filesystem::path &p,std::string &text,std::string &error) {Note("load",p.string());return TextFileIO::Load(Path{p},text,error);}
inline bool Save(const std::filesystem::path &p,const std::string &text,std::string &error) {Note("save",p.string());return TextFileIO::Save(Path{p},text,error);}
inline bool Exists(const std::filesystem::path &p) {Note("exists",p.string());std::error_code ec;return std::filesystem::exists(p,ec);}
inline std::filesystem::path BackupOriginal(const std::filesystem::path& p,int version) {
    Note("backup",p.string());auto target=p;target+=".v"+std::to_string(version)+"-original";
    for(unsigned i=1;std::filesystem::exists(target);++i){target=p;target+=".v"+std::to_string(version)+"-original-"+std::to_string(i);}
    std::filesystem::copy_file(p,target);return target;
}
inline void Remove(const std::filesystem::path &p) {Note("remove",p.string());std::error_code ec;std::filesystem::remove(p,ec);}
}
