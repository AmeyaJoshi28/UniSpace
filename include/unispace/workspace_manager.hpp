// workspace_manager.hpp - creates, lists, describes and deletes workspaces.
#pragma once
#include <string>

#include "unispace/util.hpp"

namespace unispace {

class WorkspaceManager {
public:
    // dataRoot is <project>/data. Everything UniSpace writes lives below it.
    explicit WorkspaceManager(fs::path dataRoot);

    bool create(const std::string& name);
    bool list() const;
    bool info(const std::string& name) const;
    bool remove(const std::string& name);

    bool exists(const std::string& name) const;

private:
    fs::path dataRoot_;
    fs::path workspacesDir() const { return dataRoot_ / "workspaces"; }
    fs::path metadataDir() const { return dataRoot_ / "metadata" / "workspaces"; }
    fs::path wsDir(const std::string& n) const { return workspacesDir() / n; }
    fs::path metaFile(const std::string& n) const { return metadataDir() / (n + ".meta"); }

    bool ensureLayout() const;
};

}  // namespace unispace
