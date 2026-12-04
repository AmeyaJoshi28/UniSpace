#include "unispace/workspace_manager.hpp"

#include <algorithm>
#include <iostream>
#include <vector>

namespace unispace {

WorkspaceManager::WorkspaceManager(fs::path dataRoot) : dataRoot_(std::move(dataRoot)) {}

bool WorkspaceManager::ensureLayout() const {
    std::error_code ec;
    fs::create_directories(workspacesDir(), ec);
    if (ec) { std::cerr << "error: cannot create " << workspacesDir() << ": " << ec.message() << "\n"; return false; }
    fs::create_directories(metadataDir(), ec);
    if (ec) { std::cerr << "error: cannot create " << metadataDir() << ": " << ec.message() << "\n"; return false; }
    fs::create_directories(dataRoot_ / "shared", ec);
    return !ec;
}

bool WorkspaceManager::exists(const std::string& name) const {
    std::error_code ec;
    return fs::exists(metaFile(name), ec);
}

bool WorkspaceManager::create(const std::string& name) {
    std::string why;
    if (!isValidName(name, why)) {
        std::cerr << "error: invalid workspace name '" << name << "': " << why << "\n";
        return false;
    }
    if (!ensureLayout()) return false;

    // create_directory() returns false if the directory already exists, which
    // makes the duplicate check atomic (no check-then-create race).
    std::error_code ec;
    if (!fs::create_directory(wsDir(name), ec)) {
        if (ec) std::cerr << "error: " << ec.message() << "\n";
        else    std::cerr << "error: workspace '" << name << "' already exists\n";
        return false;
    }

    // Private directories: owner-only access (mode 0700).
    fs::permissions(wsDir(name), fs::perms::owner_all, fs::perm_options::replace, ec);
    const char* subdirs[] = {"home", "tmp", "config"};
    for (const char* s : subdirs) {
        fs::path d = wsDir(name) / s;
        fs::create_directory(d, ec);
        if (ec) {
            std::cerr << "error: cannot create " << d << ": " << ec.message() << "\n";
            fs::remove_all(wsDir(name), ec);
            return false;
        }
        fs::permissions(d, fs::perms::owner_all, fs::perm_options::replace, ec);
    }

    // Workspace configuration. Limits are stored as *policy* here; Step 3
    // validates them and Step 4 enforces them on child processes via setrlimit().
    bool ok = writeKeyValues(wsDir(name) / "config" / "workspace.conf", {
        {"max_memory_mb", "256"},
        {"max_cpu_seconds", "5"},
        {"max_processes", "8"},
        {"max_wall_seconds", "10"},
    });

    // Workspace metadata record.
    ok = ok && writeKeyValues(metaFile(name), {
        {"name", name},
        {"created", nowTimestamp()},
    });
    if (!ok) {
        std::cerr << "error: could not write workspace files\n";
        fs::remove_all(wsDir(name), ec);
        fs::remove(metaFile(name), ec);
        return false;
    }

    std::cout << "Created workspace '" << name << "'\n"
              << "  home: " << (wsDir(name) / "home").string() << "\n";
    return true;
}

bool WorkspaceManager::list() const {
    std::vector<std::string> names;
    std::error_code ec;
    if (fs::exists(metadataDir(), ec)) {
        for (const auto& e : fs::directory_iterator(metadataDir(), ec)) {
            if (e.path().extension() == ".meta") names.push_back(e.path().stem().string());
        }
    }
    std::sort(names.begin(), names.end());
    if (names.empty()) {
        std::cout << "No workspaces yet. Create one with: unispace create <name>\n";
        return true;
    }
    std::cout << "NAME                 CREATED\n";
    for (const auto& n : names) {
        auto meta = readKeyValues(metaFile(n));
        std::string created = meta.count("created") ? meta["created"] : "?";
        std::string pad(n.size() < 20 ? 20 - n.size() : 1, ' ');
        std::cout << n << pad << created << "\n";
    }
    return true;
}

bool WorkspaceManager::info(const std::string& name) const {
    std::string why;
    if (!isValidName(name, why) || !exists(name)) {
        std::cerr << "error: workspace '" << name << "' not found\n";
        return false;
    }
    auto meta = readKeyValues(metaFile(name));
    auto conf = readKeyValues(wsDir(name) / "config" / "workspace.conf");

    // Count files/bytes in home/. recursive_directory_iterator does not follow
    // directory symlinks by default, so this stays inside the workspace.
    std::size_t files = 0, dirs = 0;
    std::uintmax_t bytes = 0;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(wsDir(name) / "home", ec)) {
        std::error_code ec2;
        if (e.is_symlink(ec2)) continue;
        if (e.is_directory(ec2)) ++dirs;
        else if (e.is_regular_file(ec2)) { ++files; bytes += e.file_size(ec2); }
    }

    std::cout << "Workspace:  " << name << "\n"
              << "Created:    " << (meta.count("created") ? meta["created"] : "?") << "\n"
              << "Directory:  " << wsDir(name).string() << "\n"
              << "Home:       " << files << " file(s), " << dirs << " dir(s), " << bytes << " byte(s)\n"
              << "Policy (configured limits, applied by 'unispace run'; see 'unispace limits " << name << "'):\n"
              << "  max_memory_mb   = " << conf["max_memory_mb"] << "\n"
              << "  max_cpu_seconds = " << conf["max_cpu_seconds"] << "\n"
              << "  max_processes   = " << conf["max_processes"] << "\n"
              << "  max_wall_seconds = " << (conf.count("max_wall_seconds") ? conf["max_wall_seconds"] : "10") << "\n";
    return true;
}

bool WorkspaceManager::remove(const std::string& name) {
    std::string why;
    if (!isValidName(name, why) || !exists(name)) {
        std::cerr << "error: workspace '" << name << "' not found\n";
        return false;
    }
    fs::path dir = wsDir(name);
    std::error_code ec;

    // Safety: only delete a real directory that resolves inside data/workspaces.
    if (fs::is_symlink(dir, ec) || !isInside(workspacesDir(), dir)) {
        std::cerr << "error: refusing to delete '" << dir.string()
                  << "': it is not a plain directory inside the workspaces folder\n";
        return false;
    }
    fs::remove_all(dir, ec);   // remove_all does not follow symlinks
    if (ec) { std::cerr << "error: " << ec.message() << "\n"; return false; }
    fs::remove(metaFile(name), ec);
    std::cout << "Deleted workspace '" << name << "'\n";
    return true;
}

}  // namespace unispace
