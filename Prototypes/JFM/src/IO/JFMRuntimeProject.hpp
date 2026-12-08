#pragma once
#include "Domain/JFMTypes.hpp"
#include "Core/Diagnostics/StructuredError.hpp"
#include <yaml-cpp/yaml.h>

namespace SST::Prototypes::JFM {
void WriteJFMRuntimeProject(YAML::Node&, const JFMProject&);
void ReadJFMRuntimeProject(const YAML::Node&, JFMProject&);
Result<void> SaveJFMRuntimeFiles(JFMProject&, const Path& root, const Path& relativeDirectory);
Result<void> LoadJFMRuntimeFiles(JFMProject&, const Path& root);
}
