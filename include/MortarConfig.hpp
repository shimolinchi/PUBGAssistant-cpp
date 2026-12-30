#pragma once
#include "MortarControl.hpp"
#include <nlohmann/json_fwd.hpp>
namespace pubg { MortarSettings parseMortarSettings(const nlohmann::json& document); }
