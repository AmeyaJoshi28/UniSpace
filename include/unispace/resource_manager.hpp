// resource_manager.hpp - per-workspace resource policies.
//
// Two different things are kept apart on purpose:
//   * CONFIGURED limits: numbers stored in config/workspace.conf (a policy).
//   * ENFORCED limits:   what the Linux kernel really applies to a child
//                        process via setrlimit(), verified with getrlimit().
#pragma once
#include <string>

#include "unispace/paths.hpp"

namespace unispace {

struct Limits {
    long memMb = 256;   // -> RLIMIT_AS   (kernel)
    long cpuSec = 5;    // -> RLIMIT_CPU  (kernel)
    long procs = 8;     // -> RLIMIT_NPROC, counted per Linux user
    long wallSec = 10;  // -> UniSpace timer + SIGKILL (NOT a kernel limit)
};

class ResourceManager {
public:
    explicit ResourceManager(const Paths& p) : paths_(p) {}

    bool load(const std::string& ws, Limits& out, std::string& err) const;
    bool save(const std::string& ws, const Limits& l, std::string& err) const;
    bool show(const std::string& ws) const;

    //Checking the range first itself to avoid any extremes.
    static bool validate(const Limits& l, std::string& err);

    // Runs in the forked child just before execve(). Sets the rlimits.
    static bool applyToCurrentProcess(const Limits& l, long baseProcs, std::string& err);

    //Counting the number of processes owned by the current Linux user.
    static long countUserProcesses();

    static constexpr long kFileSizeMb = 10; 
    static constexpr long kOpenFiles = 64;

private:
    const Paths& paths_;
};

}  
