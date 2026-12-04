// paths.hpp - every location UniSpace touches, in one place.
// All paths are below <project>/data (or UNISPACE_DATA_DIR inside the project).
#pragma once
#include <string>

#include "unispace/util.hpp"

namespace unispace {

struct Paths {
    fs::path data;
    explicit Paths(fs::path d) : data(std::move(d)) {}

    fs::path workspaces() const { return data / "workspaces"; }
    fs::path ws(const std::string& n) const { return workspaces() / n; }
    fs::path wsHome(const std::string& n) const { return ws(n) / "home"; }
    fs::path wsTmp(const std::string& n) const { return ws(n) / "tmp"; }
    fs::path wsConf(const std::string& n) const { return ws(n) / "config" / "workspace.conf"; }
    fs::path wsMeta(const std::string& n) const { return data / "metadata" / "workspaces" / (n + ".meta"); }

    fs::path sharedRoot() const { return data / "shared"; }
    fs::path sharedOf(const std::string& n) const { return sharedRoot() / n; }
    fs::path sharesDir() const { return data / "metadata" / "shares"; }
    fs::path sharesFile(const std::string& n) const { return sharesDir() / (n + ".shares"); }

    fs::path procDir() const { return data / "metadata" / "processes"; }
    fs::path snapRoot(const std::string& n) const { return data / "metadata" / "snapshots" / n; }

    bool wsExists(const std::string& n) const {
        std::error_code ec;
        std::string why;
        return isValidName(n, why) && fs::exists(wsMeta(n), ec);
    }
};

}  // namespace unispace
