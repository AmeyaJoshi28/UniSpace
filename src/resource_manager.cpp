#include "unispace/resource_manager.hpp"

#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <map>

namespace unispace {

bool ResourceManager::validate(const Limits& l, std::string& err) {
    auto range = [&](long v, long lo, long hi, const char* name) {
        if (v < lo || v > hi) {
            err = std::string(name) + " must be between " + std::to_string(lo) + " and " + std::to_string(hi);
            return false;
        }
        return true;
    };
    return range(l.memMb, 16, 1024, "memory (MB)") && range(l.cpuSec, 1, 60, "cpu seconds") &&
           range(l.procs, 1, 32, "processes") && range(l.wallSec, 1, 120, "wall-clock seconds");
}

bool ResourceManager::load(const std::string& ws, Limits& out, std::string& err) const {
    //Reads the limits from the config file.
    if (!paths_.wsExists(ws)) { err = "workspace '" + ws + "' not found"; return false; }
    auto kv = readKeyValues(paths_.wsConf(ws));
    Limits l;  
    auto get = [&](const char* key, long& dst) {
        auto it = kv.find(key);
        if (it == kv.end()) return true;
        long v;
        if (!parseLong(it->second, v)) { err = std::string("invalid value for ") + key + " in workspace.conf"; return false; }
        dst = v;
        return true;
    };
    if (!get("max_memory_mb", l.memMb) || !get("max_cpu_seconds", l.cpuSec) ||
        !get("max_processes", l.procs) || !get("max_wall_seconds", l.wallSec))
        return false;
    std::string why;
    if (!validate(l, why)) { err = "workspace.conf has an out-of-range limit: " + why; return false; }
    out = l;
    return true;
}

bool ResourceManager::save(const std::string& ws, const Limits& l, std::string& err) const {
    //Saves the given limits into the config file.
    if (!validate(l, err)) return false;
    if (!paths_.wsExists(ws)) { err = "workspace '" + ws + "' not found"; return false; }
    auto kv = readKeyValues(paths_.wsConf(ws));
    kv["max_memory_mb"] = std::to_string(l.memMb);
    kv["max_cpu_seconds"] = std::to_string(l.cpuSec);
    kv["max_processes"] = std::to_string(l.procs);
    kv["max_wall_seconds"] = std::to_string(l.wallSec);
    std::vector<std::pair<std::string, std::string>> v(kv.begin(), kv.end());
    if (!writeKeyValues(paths_.wsConf(ws), v)) { err = "could not write workspace.conf"; return false; }
    return true;
}

bool ResourceManager::show(const std::string& ws) const {
    Limits l;
    std::string err;
    if (!load(ws, l, err)) { std::cerr << "error: " << err << "\n"; return false; }
    auto row = [](const std::string& what, const std::string& cfg, const std::string& by) {
        std::cout << std::left << std::setw(17) << what << std::setw(12) << cfg << by << "\n";
    };
    const std::string pad(29, ' ');
    std::cout << "Resource policy for workspace '" << ws << "'\n\n";
    row("LIMIT", "CONFIGURED", "ENFORCED BY");
    row("memory", std::to_string(l.memMb) + " MB", "kernel: RLIMIT_AS (address space), set in the child before exec");
    row("cpu time", std::to_string(l.cpuSec) + " s", "kernel: RLIMIT_CPU (SIGXCPU, then SIGKILL)");
    row("processes", "+" + std::to_string(l.procs), "kernel: RLIMIT_NPROC = (your current process count) + N");
    std::cout << pad << "Coarse: the kernel counts per Linux user, not per workspace.\n"
              << pad << "UniSpace also refuses to start more than N tracked runs.\n";
    row("wall-clock time", std::to_string(l.wallSec) + " s", "UniSpace (timer + SIGKILL). Not a kernel limit.");
    row("file size", std::to_string(kFileSizeMb) + " MB", "kernel: RLIMIT_FSIZE (fixed safety cap)");
    row("open files", std::to_string(kOpenFiles), "kernel: RLIMIT_NOFILE (fixed safety cap)");
    std::cout << "\nThese apply only to programs started with 'unispace run'. Nothing is changed\n"
              << "for your shell, WSL, Windows, or any other process.\n";
    return true;
}

long ResourceManager::countUserProcesses() {
    long n = 0;
    std::error_code ec;
    uid_t me = getuid();    //gets the user id
    for (const auto& e : fs::directory_iterator("/proc", ec)) {  // /proc contains one folder per running process, named by its PID, plus other entries
        const std::string name = e.path().filename().string();
        if (name.empty() || !std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; }))
            continue;
        struct stat st;  //stat stores the information about file
        if (stat(e.path().c_str(), &st) == 0 && st.st_uid == me) ++n;    //.c_str converts path into string
    }       //all those files whose uid is me 
    return n;
}

// Sets one rlimit and reads it back.  Following is the structure of rlimit in POSIX 
// struct rlimit {
//     rlim_t rlim_cur;  // Soft limit
//     rlim_t rlim_max;  // Hard limit
// };
static bool setLimit(int resource, rlim_t soft, rlim_t hard, const char* name, std::string& err) {
    rlimit cur;  //stores the current resource's limit (rlimit)
    if (getrlimit(resource, &cur) != 0) { err = std::string("getrlimit ") + name + ": " + strerror(errno); return false; }
    if (cur.rlim_max != RLIM_INFINITY) {
        hard = std::min(hard, cur.rlim_max);
        soft = std::min(soft, hard);
    }
    rlimit want{soft, hard};    //creating a variable named want of type rlimit
    if (setrlimit(resource, &want) != 0) { err = std::string("setrlimit ") + name + ": " + strerror(errno); return false; } //setrlimit asks the kernel to apply the limit.
    rlimit chk;
    if (getrlimit(resource, &chk) != 0 || chk.rlim_cur != soft || chk.rlim_max != hard) {
        err = std::string("could not verify ") + name + " after setting it";
        return false;
    }   //Cheching whether the limits applied were successful or not.
    return true;
}

bool ResourceManager::applyToCurrentProcess(const Limits& l, long baseProcs, std::string& err) {
    const rlim_t mb = 1024UL * 1024UL;
    return setLimit(RLIMIT_CORE, 0, 0, "RLIMIT_CORE", err) &&
           setLimit(RLIMIT_AS, l.memMb * mb, l.memMb * mb, "RLIMIT_AS", err) &&
           setLimit(RLIMIT_CPU, l.cpuSec, l.cpuSec + 1, "RLIMIT_CPU", err) &&
           setLimit(RLIMIT_FSIZE, kFileSizeMb * mb, kFileSizeMb * mb, "RLIMIT_FSIZE", err) &&
           setLimit(RLIMIT_NOFILE, kOpenFiles, kOpenFiles, "RLIMIT_NOFILE", err) &&
           setLimit(RLIMIT_NPROC, baseProcs + l.procs, baseProcs + l.procs, "RLIMIT_NPROC", err);
}

} 
