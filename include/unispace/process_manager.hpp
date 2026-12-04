// Runs and tracks processes launched through UniSpace.
// There is no background manager. 'run' stays in the foreground, waits for its child with wait4(), and then exits. 
//'processes' and 'stop' (used from another terminal) read small record files under data/metadata/processes/.
#pragma once
#include <sys/types.h>

#include <string>
#include <vector>

#include "unispace/paths.hpp"
#include "unispace/resource_manager.hpp"

namespace unispace {

struct ProcRecord {
    std::string workspace;
    pid_t pid = 0;
    std::string command;
    std::string started;
    unsigned long long startTicks = 0;  // /proc/<pid>/stat field 22; detects PID reuse
};

class ProcessManager {
public:
    ProcessManager(const Paths& p, const ResourceManager& r) : paths_(p), rm_(r) {}

    // fork() + execve() + wait4(). Returns the exit code for the CLI.
    int run(const std::string& ws, const std::vector<std::string>& cmd);
    bool list(const std::string& ws);
    bool stop(pid_t pid, bool force);

    // Live tracked processes of a workspace.
    std::vector<ProcRecord> live(const std::string& ws);
    void forgetWorkspace(const std::string& ws); //Deletes leftover records when a workspace is deleted.

private:
    const Paths& paths_;
    const ResourceManager& rm_;

    fs::path recordFile(pid_t pid) const { return paths_.procDir() / (std::to_string(pid) + ".proc"); }  //gives data/metadata/processes/<pid>.proc
    static bool readProcStat(pid_t pid, char& state, pid_t& ppid, unsigned long long& startTicks);
    std::string resolveProgram(const std::string& ws, const std::string& prog, std::string& err) const;
};

}  
