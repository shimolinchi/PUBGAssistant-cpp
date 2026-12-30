#pragma once
#include <filesystem>
namespace pubg {
enum class IconMethod { Template, LocalCnn, Official, Mobile, Parser, Hosted };
bool iconTrialAvailable(const std::filesystem::path& dir, IconMethod method);
class IconTrialWorker;
}
