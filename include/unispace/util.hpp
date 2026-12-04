// util.hpp - small helpers shared by all modules.
#pragma once
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace unispace {
namespace fs = std::filesystem;

// Workspace names become directory names, so they are validated strictly:
// [a-z0-9_-], 1..32 chars, not starting with '-' or '_', not reserved.
bool isValidName(const std::string& name, std::string& why);

// Same character rules as isValidName but without the reserved-word list
// (used for snapshot names).
bool isValidLabel(const std::string& name, std::string& why);

// True if `p` is `root` itself or resolves inside it.
bool isInsideOrEqual(const fs::path& root, const fs::path& p);

// Strict integer parser: digits only (optional leading '-'), no trailing junk.
bool parseLong(const std::string& s, long& out);

// Local time as "YYYY-MM-DD HH:MM:SS".
std::string nowTimestamp();

// True if `p` resolves to a location strictly inside `root`
// (after resolving ".." and symlinks). Used before every destructive operation.
bool isInside(const fs::path& root, const fs::path& p);

// Finds the project root (the directory holding CMakeLists.txt) by walking up
// from the executable's own location. Returns an empty path if not found, so
// the program never guesses a location outside the project.
fs::path findProjectRoot();


std::map<std::string, std::string> readKeyValues(const fs::path& file);
bool writeKeyValues(const fs::path& file,
                    const std::vector<std::pair<std::string, std::string>>& kv);

}  
