#pragma once
#include "Domain/JFMTypes.hpp"
#include <yaml-cpp/yaml.h>

namespace SST::Prototypes::JFM {
void WriteJFMRuntimeProject(YAML::Node&, const JFMProject&);
void ReadJFMRuntimeProject(const YAML::Node&, JFMProject&);
}
