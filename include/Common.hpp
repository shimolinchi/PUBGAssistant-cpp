#pragma once

#include "WeaponSlotInfo.hpp"
#include "Geometry.hpp"
#include "MarkerTypes.hpp"
#include "Color.hpp"
#include "FrameTiming.hpp"

#include <atomic>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "VirtualKeys.hpp"
#include "TextEncoding.hpp"
#include <opencv2/opencv.hpp>
#include <nlohmann/json.hpp>

namespace pubg {

using Json = nlohmann::json;

} // namespace pubg
