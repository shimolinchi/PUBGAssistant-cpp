#pragma once
#include "RecoilModel.hpp"
#include <nlohmann/json_fwd.hpp>

namespace pubg {
// Parse an entire candidate first. A rejected reload never partially changes
// the currently active curves, keys or sniper parameters.
RecoilSettings parseRecoilSettings(const nlohmann::json& document);
} // namespace pubg
