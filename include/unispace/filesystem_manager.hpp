//private areas, sharing, access checks, snapshots.
// IMPORTANT: access control here is enforced by UniSpace commands only.
// Every workspace belongs to the same Linux user, so other processes running as that user are NOT blocked by it.
#pragma once
#include <string>

#include "unispace/paths.hpp"

namespace unispace {

class FilesystemManager {
public:
    explicit FilesystemManager(const Paths& p) : paths_(p) {}

    // Sharing: <owner> lets <target> use data/shared/<owner>/ (readonly|readwrite).
    //owner is the workspace whose files are touched
    bool share(const std::string& owner, const std::string& target, const std::string& mode);
    bool unshare(const std::string& owner, const std::string& target);
    bool shares(const std::string& ws) const;

    // File access performed as a workspace. Every call goes through the same access-control decision (checkAccess) and path-safety check (resolve).
    bool ls(const std::string& actor, const std::string& owner, const std::string& area, const std::string& rel) const;
    bool cat(const std::string& actor, const std::string& owner, const std::string& area, const std::string& rel) const;
    bool write(const std::string& actor, const std::string& owner, const std::string& area,
               const std::string& rel, const std::string& text) const;

    // Snapshots (plain file copies of home/ and config/).
    bool snapshot(const std::string& ws, const std::string& name);
    bool snapshots(const std::string& ws) const;
    bool restore(const std::string& ws, const std::string& name);

    // Removes shares, shared dir and snapshots of a deleted workspace.
    void cleanupWorkspace(const std::string& ws);

private:
    enum class Area { Home, Tmp, Shared };

    const Paths& paths_;

    static bool parseArea(const std::string& s, Area& a);
    fs::path areaRoot(const std::string& owner, Area a) const;
    std::map<std::string, std::string> grants(const std::string& owner) const;
    bool writeGrants(const std::string& owner, const std::map<std::string, std::string>& g) const;

    bool checkAccess(const std::string& actor, const std::string& owner, Area a, bool wantWrite, std::string& why) const;
    bool resolve(const std::string& actor, const std::string& owner, const std::string& areaStr,
                 const std::string& rel, bool wantWrite, fs::path& out) const;
};

}  
