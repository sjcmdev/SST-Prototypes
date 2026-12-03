#pragma once
#include "Presentation/JFMPlotDocument.hpp"
#include <sst/plotlab/host/PlotSessionJson.hpp>
#include "Domain/JFMTypes.hpp"
namespace SST::Prototypes::JFM {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(JFMColumn, name, unit, role)
}
