#include "unispace/filesystem_manager.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

namespace unispace {

static const std::uintmax_t kMaxFileIo = 64 * 1024;          // cat/write size cap
static const std::size_t kMaxSnapFiles = 2000;              
static const std::uintmax_t kMaxSnapBytes = 20 * 1024 * 1024; 

// ---------------------------------------------------------------- helpers

bool FilesystemManager::parseArea(const std::string& s, Area& a) {
    if (s == "home") { a = Area::Home; return true; }
    if (s == "tmp") { a = Area::Tmp; return true; }
    if (s == "shared") { a = Area::Shared; return true; }
    return false;
}

fs::path FilesystemManager::areaRoot(const std::string& owner, Area a) const {
    switch (a) {
        case Area::Home: return paths_.wsHome(owner);
        case Area::Tmp: return paths_.wsTmp(owner);
        case Area::Shared: return paths_.sharedOf(owner);
    }
    return {};
}

std::map<std::string, std::string> FilesystemManager::grants(const std::string& owner) const {
    return readKeyValues(paths_.sharesFile(owner));  //The file data/metadata/shares/<owner>.shares has one line per friend.
}

bool FilesystemManager::writeGrants(const std::string& owner, const std::map<std::string, std::string>& g) const {
    std::error_code ec;
    if (g.empty()) { fs::remove(paths_.sharesFile(owner), ec); return true; }
    fs::create_directories(paths_.sharesDir(), ec);   //First create the folder if its not there.
    std::vector<std::pair<std::string, std::string>> v(g.begin(), g.end());
    return writeKeyValues(paths_.sharesFile(owner), v);
}

// Rules, in one place:
//   actor == owner            : home, tmp, shared: read and write
//   actor != owner, home/tmp  : always denied (private)
//   actor != owner, shared    : needs a grant; writing needs "readwrite"
bool FilesystemManager::checkAccess(const std::string& actor, const std::string& owner, Area a,
                                    bool wantWrite, std::string& why) const {  //checks whether actor can access the owner's given area.
    if (actor == owner) return true;
    if (a != Area::Shared) {
        why = "'" + actor + "' may not access the private files of '" + owner + "'";
        return false;
    }
    auto g = grants(owner);
    auto it = g.find(actor);
    if (it == g.end()) {
        why = "'" + owner + "' has not shared anything with '" + actor + "'";
        return false;
    }
    if (wantWrite && it->second != "readwrite") {
        why = "share from '" + owner + "' to '" + actor + "' is read-only";
        return false;
    }
    return true;
}

// Access check + path safety. The result is a path that is guaranteed to be inside the requested area
bool FilesystemManager::resolve(const std::string& actor, const std::string& owner, const std::string& areaStr, const std::string& rel, bool wantWrite, fs::path& out) const {
    std::string why;
    for (const std::string* n : {&actor, &owner}) {  //if actor or owner workspace doesnt exist.
        if (!paths_.wsExists(*n)) { std::cerr << "error: workspace '" << *n << "' not found\n"; return false; }
    }
    Area area;
    if (!parseArea(areaStr, area)) {
        std::cerr << "error: unknown area '" << areaStr << "' (use home, tmp or shared)\n";
        return false;
    }
    if (!checkAccess(actor, owner, area, wantWrite, why)) {
        std::cerr << "access denied: " << why << "\n";
        return false;
    }

    fs::path base = areaRoot(owner, area);
    std::error_code ec;
    if (area == Area::Shared) fs::create_directories(base, ec);
    //the area root itself must be a real directory inside data/
    if (fs::is_symlink(base, ec) || !fs::is_directory(base, ec) || !isInside(paths_.data, base)) {
        std::cerr << "error: area '" << areaStr << "' of '" << owner << "' is not a plain directory\n";
        return false;
    }

    fs::path r(rel);
    if (r.is_absolute()) { std::cerr << "error: path must be relative to the area\n"; return false; }
    for (const auto& comp : r) {
        if (comp == "..") { std::cerr << "error: '..' is not allowed in paths\n"; return false; }
    }
    fs::path full = base / r;
    if (!isInsideOrEqual(base, full)) {
        std::cerr << "error: path resolves outside the area (symlink?) - refused\n";
        return false;
    }
    out = full;
    return true;
}

//sharing

bool FilesystemManager::share(const std::string& owner, const std::string& target, const std::string& modeStr) {
    //Shares files under data/shared/<owner>/ with the target.
    for (const std::string* n : {&owner, &target}) {
        if (!paths_.wsExists(*n)) { std::cerr << "error: workspace '" << *n << "' not found\n"; return false; }
    }
    if (owner == target) { std::cerr << "error: a workspace cannot share with itself\n"; return false; }
    std::string mode;
    if (modeStr == "readonly" || modeStr == "ro") mode = "readonly";
    else if (modeStr == "readwrite" || modeStr == "rw") mode = "readwrite";
    else { std::cerr << "error: mode must be 'readonly' or 'readwrite'\n"; return false; }

    std::error_code ec;
    fs::create_directories(paths_.sharedOf(owner), ec);
    fs::permissions(paths_.sharedOf(owner), fs::perms::owner_all, fs::perm_options::replace, ec);
    auto g = grants(owner);
    g[target] = mode;
    if (!writeGrants(owner, g)) { std::cerr << "error: could not save share rule\n"; return false; }
    std::cout << "'" << owner << "' now shares data/shared/" << owner << "/ with '" << target << "' (" << mode << ")\n"
              << "(enforced by UniSpace commands;)\n";
    return true;
}

bool FilesystemManager::unshare(const std::string& owner, const std::string& target) {
    //Unshares a target from the owner.
    if (!paths_.wsExists(owner)) { std::cerr << "error: workspace '" << owner << "' not found\n"; return false; }
    auto g = grants(owner);
    if (!g.erase(target)) { std::cerr << "error: '" << owner << "' does not share with '" << target << "'\n"; return false; }
    writeGrants(owner, g);
    std::cout << "Stopped sharing '" << owner << "' -> '" << target << "'\n";
    return true;
}

bool FilesystemManager::shares(const std::string& ws) const {
    //Shows who shares with whom.
    if (!paths_.wsExists(ws)) { std::cerr << "error: workspace '" << ws << "' not found\n"; return false; }
    std::cout << "Shared BY '" << ws << "':\n";
    auto mine = grants(ws);
    if (mine.empty()) std::cout << "  (none)\n";
    for (const auto& kv : mine) std::cout << "  -> " << kv.first << "  " << kv.second << "\n";

    std::cout << "Shared WITH '" << ws << "':\n";
    bool any = false;
    std::error_code ec;
    std::vector<std::string> owners;
    if (fs::exists(paths_.sharesDir(), ec))
        for (const auto& e : fs::directory_iterator(paths_.sharesDir(), ec))
            if (e.path().extension() == ".shares") owners.push_back(e.path().stem().string());
    std::sort(owners.begin(), owners.end());
    for (const auto& o : owners) {
        auto g = grants(o);
        auto it = g.find(ws);
        if (it != g.end()) { std::cout << "  <- " << o << "  " << it->second << "\n"; any = true; }
    }
    if (!any) std::cout << "  (none)\n";
    return true;
}

//file access

bool FilesystemManager::ls(const std::string& actor, const std::string& owner, const std::string& area, const std::string& rel) const { 
    fs::path p;
    if (!resolve(actor, owner, area, rel, false, p)) return false;  //wantWrite is False as we want only reads.
    std::error_code ec;
    if (!fs::is_directory(p, ec)) { std::cerr << "error: not a directory\n"; return false; }
    std::vector<fs::directory_entry> entries;
    for (const auto& e : fs::directory_iterator(p, ec)) entries.push_back(e);
    std::sort(entries.begin(), entries.end());
    if (entries.empty()) { std::cout << "(empty)\n"; return true; }
    std::size_t shown = 0;
    for (const auto& e : entries) {
        if (++shown > 200) { std::cout << "... (truncated)\n"; break; }
        std::error_code e2;
        if (e.is_symlink(e2)) std::cout << "l  -        " << e.path().filename().string() << "\n";
        else if (e.is_directory(e2)) std::cout << "d  -        " << e.path().filename().string() << "/\n";
        else std::cout << "f  " << e.file_size(e2) << "        " << e.path().filename().string() << "\n";
    }
    return true;
}

bool FilesystemManager::cat(const std::string& actor, const std::string& owner, const std::string& area,
                            const std::string& rel) const {
    fs::path p;
    if (!resolve(actor, owner, area, rel, false, p)) return false;    //wantWrite is False as we want only reads.
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) { std::cerr << "error: not a regular file\n"; return false; }
    if (fs::file_size(p, ec) > kMaxFileIo) { std::cerr << "error: file larger than 64 KB, refusing to print\n"; return false; }
    std::ifstream in(p, std::ios::binary);   //This opens a file for reading in binary mode.
    std::cout << in.rdbuf() << "\n";         //This copies the whole file straight to the screen.
    return true;
}

bool FilesystemManager::write(const std::string& actor, const std::string& owner, const std::string& area,
                              const std::string& rel, const std::string& text) const {
    if (rel.empty()) { std::cerr << "error: give a file path\n"; return false; }
    if (text.size() > kMaxFileIo) { std::cerr << "error: text larger than 64 KB\n"; return false; }
    fs::path p;
    if (!resolve(actor, owner, area, rel, true, p)) return false;  //wantWrite is true as we want to write.
    std::error_code ec;
    if (fs::is_directory(p, ec)) { std::cerr << "error: that path is a directory\n"; return false; }
    fs::create_directories(p.parent_path(), ec);  
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text << "\n";  //Writes data into an output stream.
    if (!out) { std::cerr << "error: could not write file\n"; return false; }
    std::cout << "wrote " << (text.size() + 1) << " byte(s) to " << owner << ":" << area << "/" << rel
              << " (as '" << actor << "')\n";
    return true;
}

//snapshots
//A snapshot is a saved copy of a workspace's home/ and config/ that you can restore later.

struct TreeStats {  //consists of counters
    std::size_t files = 0, dirs = 0, symlinksSkipped = 0, othersSkipped = 0;
    std::uintmax_t bytes = 0;
};


// copy == false : only count what is in src (a dry run).
// copy == true : count and copy everything into dst .
static bool walkTree(const fs::path& src, const fs::path& confine, bool copy, const fs::path& dst, TreeStats& st, std::string& err) {
    //Walks through the directory tree.
    //confine is the folder everything must stay inside.
    std::error_code ec;
    if (copy) {
        fs::create_directory(dst, src, ec);
        if (ec) { err = "cannot create " + dst.string() + ": " + ec.message(); return false; }
    }
    // recursive_directory_iterator walks the whole tree. 
    // it is the current position and end is the finished marker. 
    // skip_permission_denied skips folders we are not allowed to open instead of failing.
    fs::recursive_directory_iterator it(src, fs::directory_options::skip_permission_denied, ec), end;
    if (ec) { err = "cannot read " + src.string() + ": " + ec.message(); return false; }
    for (; it != end; it.increment(ec)) {
        if (ec) { err = "read error: " + ec.message(); return false; }
        const fs::directory_entry& e = *it;
        std::error_code e2;
        if (e.is_symlink(e2)) { ++st.symlinksSkipped; continue; }  
        if (!isInside(confine, e.path())) { ++st.othersSkipped; continue; }
        fs::path rel = e.path().lexically_relative(src);    //entry's path relative to src
        if (e.is_directory(e2)) {
            ++st.dirs;
            if (copy) {
                fs::create_directory(dst / rel, e.path(), e2);
                if (e2) { err = "cannot create directory: " + e2.message(); return false; }
            }
        } else if (e.is_regular_file(e2)) {
            ++st.files;
            st.bytes += e.file_size(e2);
            if (copy) {
                fs::copy_file(e.path(), dst / rel, fs::copy_options::none, e2);
                if (e2) { err = "cannot copy " + rel.string() + ": " + e2.message(); return false; }
            }
        } else {
            ++st.othersSkipped;  // sockets, fifos, devices
        }
    }
    return true;
}

bool FilesystemManager::snapshot(const std::string& ws, const std::string& name) {
    std::string why;
    if (!paths_.wsExists(ws)) { std::cerr << "error: workspace '" << ws << "' not found\n"; return false; }
    if (!isValidLabel(name, why)) { std::cerr << "error: invalid snapshot name: " << why << "\n"; return false; }

    fs::path snapDir = paths_.snapRoot(ws) / name;
    std::error_code ec;
    if (fs::exists(snapDir, ec)) { std::cerr << "error: snapshot '" << name << "' already exists\n"; return false; }

    fs::path root = paths_.ws(ws);
    fs::path srcs[2] = {root / "home", root / "config"};
    const char* names[2] = {"home", "config"};

    TreeStats pre;
    std::string err;
    for (auto& s : srcs)
        if (!walkTree(s, root, false, {}, pre, err)) { std::cerr << "error: " << err << "\n"; return false; }
    if (pre.files > kMaxSnapFiles || pre.bytes > kMaxSnapBytes) {
        std::cerr << "error: workspace too large for a snapshot (" << pre.files << " files, " << pre.bytes
                  << " bytes; limit " << kMaxSnapFiles << " files / " << kMaxSnapBytes << " bytes)\n";
        return false;
    }

    fs::create_directories(snapDir / "files", ec);
    TreeStats st;
    for (int i = 0; i < 2; ++i) {
        if (!walkTree(srcs[i], root, true, snapDir / "files" / names[i], st, err)) {
            std::cerr << "error: " << err << "\n";
            if (isInside(paths_.snapRoot(ws), snapDir)) fs::remove_all(snapDir, ec);
            return false;
        }
    }
    writeKeyValues(snapDir / "snapshot.meta", {
        {"name", name},
        {"created", nowTimestamp()},
        {"files", std::to_string(st.files)},
        {"bytes", std::to_string(st.bytes)},
        {"symlinks_skipped", std::to_string(st.symlinksSkipped)},
    });
    std::cout << "Snapshot '" << name << "' of '" << ws << "': " << st.files << " file(s), " << st.bytes
              << " byte(s)";
    if (st.symlinksSkipped) std::cout << ", " << st.symlinksSkipped << " symlink(s) skipped";
    std::cout << "\n(home/ and config/ only; tmp/ and running processes are not captured)\n";
    return true;
}

bool FilesystemManager::snapshots(const std::string& ws) const {
    if (!paths_.wsExists(ws)) { std::cerr << "error: workspace '" << ws << "' not found\n"; return false; }
    std::vector<std::string> names;
    std::error_code ec;
    if (fs::exists(paths_.snapRoot(ws), ec))
        for (const auto& e : fs::directory_iterator(paths_.snapRoot(ws), ec))
            if (e.is_directory(ec)) names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end());
    if (names.empty()) { std::cout << "No snapshots for '" << ws << "'.\n"; return true; }
    std::cout << "NAME                 CREATED              FILES  BYTES\n";
    for (const auto& n : names) {
        auto m = readKeyValues(paths_.snapRoot(ws) / n / "snapshot.meta");
        std::string pad(n.size() < 20 ? 20 - n.size() : 1, ' ');
        std::cout << n << pad << m["created"] << "  " << m["files"] << "      " << m["bytes"] << "\n";
    }
    return true;
}

bool FilesystemManager::restore(const std::string& ws, const std::string& name) {
    std::string why;
    if (!paths_.wsExists(ws)) { std::cerr << "error: workspace '" << ws << "' not found\n"; return false; }
    if (!isValidLabel(name, why)) { std::cerr << "error: invalid snapshot name: " << why << "\n"; return false; }
    fs::path snapDir = paths_.snapRoot(ws) / name;
    std::error_code ec;
    if (!fs::is_directory(snapDir / "files" / "home", ec) || !fs::is_directory(snapDir / "files" / "config", ec)) {
        std::cerr << "error: snapshot '" << name << "' not found for '" << ws << "'\n";
        return false;
    }

    fs::path root = paths_.ws(ws);
    fs::path tmp = root / ".restore_tmp";
    if (fs::exists(tmp, ec) && isInside(root, tmp)) fs::remove_all(tmp, ec);
    fs::create_directory(tmp, ec);
    if (ec) { std::cerr << "error: cannot create staging directory: " << ec.message() << "\n"; return false; }

    // 1. copy the snapshot into a staging area first; the live files are untouched if anything fails here.
    TreeStats st;
    std::string err;
    if (!walkTree(snapDir / "files" / "home", snapDir, true, tmp / "home", st, err) ||
        !walkTree(snapDir / "files" / "config", snapDir, true, tmp / "config", st, err)) {
        std::cerr << "error: " << err << "\n";
        fs::remove_all(tmp, ec);
        return false;
    }

    // 2. swap with renames (atomic within one filesystem); roll back on failure.
    fs::rename(root / "home", tmp / "old_home", ec);
    if (ec) { std::cerr << "error: " << ec.message() << "\n"; fs::remove_all(tmp, ec); return false; }
    fs::rename(root / "config", tmp / "old_config", ec);
    if (ec) {
        std::cerr << "error: " << ec.message() << "\n";
        fs::rename(tmp / "old_home", root / "home", ec);
        fs::remove_all(tmp, ec);
        return false;
    }
    std::error_code e1, e2;
    fs::rename(tmp / "home", root / "home", e1);
    fs::rename(tmp / "config", root / "config", e2);
    if (e1 || e2) {
        std::cerr << "error: swap failed, rolling back\n";
        fs::remove_all(root / "home", ec);
        fs::remove_all(root / "config", ec);
        fs::rename(tmp / "old_home", root / "home", ec);
        fs::rename(tmp / "old_config", root / "config", ec);
        fs::remove_all(tmp, ec);
        return false;
    }
    fs::permissions(root / "home", fs::perms::owner_all, fs::perm_options::replace, ec);
    fs::permissions(root / "config", fs::perms::owner_all, fs::perm_options::replace, ec);
    fs::remove_all(tmp, ec);
    std::cout << "Restored '" << ws << "' from snapshot '" << name << "' (" << st.files << " file(s))\n";
    return true;
}

void FilesystemManager::cleanupWorkspace(const std::string& ws) {
    //Called by the CLI after a workspace is removed.
    std::error_code ec;
    // its own shared dir
    if (fs::exists(paths_.sharedOf(ws), ec) && !fs::is_symlink(paths_.sharedOf(ws), ec) &&
        isInside(paths_.sharedRoot(), paths_.sharedOf(ws)))
        fs::remove_all(paths_.sharedOf(ws), ec);
    // grants it gave, and grants others gave to it
    fs::remove(paths_.sharesFile(ws), ec);
    if (fs::exists(paths_.sharesDir(), ec)) {
        std::vector<std::string> owners;
        for (const auto& e : fs::directory_iterator(paths_.sharesDir(), ec))
            if (e.path().extension() == ".shares") owners.push_back(e.path().stem().string());
        for (const auto& o : owners) {
            auto g = grants(o);
            if (g.erase(ws)) writeGrants(o, g);
        }
    }
    // its snapshots
    if (fs::exists(paths_.snapRoot(ws), ec) && !fs::is_symlink(paths_.snapRoot(ws), ec) &&
        isInside(paths_.data / "metadata" / "snapshots", paths_.snapRoot(ws)))
        fs::remove_all(paths_.snapRoot(ws), ec);
}

} 
