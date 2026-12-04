#include "unispace/cli.hpp"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "unispace/filesystem_manager.hpp"
#include "unispace/paths.hpp"
#include "unispace/process_manager.hpp"
#include "unispace/resource_manager.hpp"
#include "unispace/util.hpp"
#include "unispace/workspace_manager.hpp"

namespace unispace {

static void printUsage() {
    std::cout <<
R"(UniSpace - lightweight multi-user workspaces (user space only, no root needed)

Usage: unispace <command> [arguments]

Workspaces:
  create <name>                       Create a workspace (home/, tmp/, config/)
  list                                List workspaces
  info <name>                         Show details and configured limits
  delete <name> [--yes]               Delete a workspace and its shares/snapshots

Files and sharing:
  share <owner> <target> <readonly|readwrite>
                                      Let <target> use <owner>'s shared directory
  unshare <owner> <target>            Remove that permission
  shares <workspace>                  Show shares given and received
  ls    <actor> <owner> <area> [path] List files   (area: home | tmp | shared)
  cat   <actor> <owner> <area> <path> Print a small file
  write <actor> <owner> <area> <path> <text...>
                                      Write a small text file
                                      (<actor> is the workspace performing the action)

Resources and processes:
  limits <name> [--mem MB] [--cpu SEC] [--procs N] [--wall SEC]
                                      Show or change the resource policy
  run <workspace> <command> [args]    Run a program with the policy enforced
  processes <workspace>               List processes started by 'run'
  stop <pid> [--force]                SIGTERM (or SIGKILL) a tracked process

Snapshots:
  snapshot <workspace> <name>         Copy home/ and config/ into a snapshot
  snapshots <workspace>               List snapshots
  restore <workspace> <name> [--yes]  Replace home/ and config/ from a snapshot

Other:
  help                                Show this message
)";
}

static bool needArgs(const std::vector<std::string>& a, std::size_t n, const char* usage) {
    if (a.size() == n + 1) return true;
    std::cerr << "error: wrong number of arguments\nusage: unispace " << usage << "\n";
    return false;
}

//For delete and restore, which destroy the data.
static bool confirm(const std::string& question) {
    std::cout << question << " Type 'yes' to confirm: ";
    std::string reply;
    std::getline(std::cin, reply);
    if (reply != "yes") { std::cout << "Cancelled.\n"; return false; }
    return true;
}

int runCli(int argc, char** argv) {
    std::vector<std::string> a(argv + 1, argv + argc);  //skip argv[0] which is the program name.
    if (a.empty()) { printUsage(); return 1; }
    const std::string cmd = a[0];
    if (cmd == "help" || cmd == "--help" || cmd == "-h") { printUsage(); return 0; }

    fs::path root = findProjectRoot();
    if (root.empty()) {
        std::cerr << "error: cannot locate the UniSpace project directory (CMakeLists.txt).\n"
                     "Run the binary from inside the project (e.g. build/unispace).\n";
        return 1;
    }
    fs::path dataRoot = root / "data";
    if (const char* env = getenv("UNISPACE_DATA_DIR")) {
        // Used by tests/run_tests.sh. Must stay inside the project directory.
        fs::path p = fs::absolute(env);
        if (!isInside(root, p)) {
            std::cerr << "error: UNISPACE_DATA_DIR must be a directory inside the project\n";
            return 1;
        }
        dataRoot = p;
    }
    Paths paths(dataRoot);
    WorkspaceManager wm(dataRoot);
    FilesystemManager fm(paths);
    ResourceManager rm(paths);
    ProcessManager pm(paths, rm);

    // workspaces
    if (cmd == "create") {
        if (!needArgs(a, 1, "create <name>")) return 1;
        return wm.create(a[1]) ? 0 : 1;
    }
    if (cmd == "list") {
        if (!needArgs(a, 0, "list")) return 1;
        return wm.list() ? 0 : 1;
    }
    if (cmd == "info") {
        if (!needArgs(a, 1, "info <name>")) return 1;
        return wm.info(a[1]) ? 0 : 1;
    }
    if (cmd == "delete") {
        bool yes = (a.size() == 3 && a[2] == "--yes");
        if (!yes && !needArgs(a, 1, "delete <name> [--yes]")) return 1;
        if (!wm.exists(a[1])) { std::cerr << "error: workspace '" << a[1] << "' not found\n"; return 1; }
        if (!pm.live(a[1]).empty()) {
            std::cerr << "error: '" << a[1] << "' still has running tracked processes; stop them first\n";
            return 1;
        }
        if (!yes && !confirm("Delete workspace '" + a[1] + "' and all its files, shares and snapshots?")) return 1;
        if (!wm.remove(a[1])) return 1;
        fm.cleanupWorkspace(a[1]);
        pm.forgetWorkspace(a[1]);
        return 0;
    }

    // sharing and file access
    if (cmd == "share") {
        if (!needArgs(a, 3, "share <owner> <target> <readonly|readwrite>")) return 1;
        return fm.share(a[1], a[2], a[3]) ? 0 : 1;
    }
    if (cmd == "unshare") {
        if (!needArgs(a, 2, "unshare <owner> <target>")) return 1;
        return fm.unshare(a[1], a[2]) ? 0 : 1;
    }
    if (cmd == "shares") {
        if (!needArgs(a, 1, "shares <workspace>")) return 1;
        return fm.shares(a[1]) ? 0 : 1;
    }
    if (cmd == "ls") {
        if (a.size() != 4 && a.size() != 5) { std::cerr << "usage: unispace ls <actor> <owner> <area> [path]\n"; return 1; }
        return fm.ls(a[1], a[2], a[3], a.size() == 5 ? a[4] : "") ? 0 : 1;
    }
    if (cmd == "cat") {
        if (!needArgs(a, 4, "cat <actor> <owner> <area> <path>")) return 1;
        return fm.cat(a[1], a[2], a[3], a[4]) ? 0 : 1;
    }
    if (cmd == "write") {
        if (a.size() < 6) { std::cerr << "usage: unispace write <actor> <owner> <area> <path> <text...>\n"; return 1; }
        std::string text;
        for (std::size_t i = 5; i < a.size(); ++i) text += (i > 5 ? " " : "") + a[i];
        return fm.write(a[1], a[2], a[3], a[4], text) ? 0 : 1;
    }

    // resources and processes
    if (cmd == "limits") {
        if (a.size() < 2) { std::cerr << "usage: unispace limits <name> [--mem MB] [--cpu SEC] [--procs N] [--wall SEC]\n"; return 1; }
        if (a.size() == 2) return rm.show(a[1]) ? 0 : 1;
        Limits l;
        std::string err;
        if (!rm.load(a[1], l, err)) { std::cerr << "error: " << err << "\n"; return 1; }
        if ((a.size() - 2) % 2 != 0) { std::cerr << "error: each option needs a value\n"; return 1; }
        for (std::size_t i = 2; i + 1 < a.size(); i += 2) {
            long v;
            if (!parseLong(a[i + 1], v)) { std::cerr << "error: '" << a[i + 1] << "' is not a valid number\n"; return 1; }
            if (a[i] == "--mem") l.memMb = v;
            else if (a[i] == "--cpu") l.cpuSec = v;
            else if (a[i] == "--procs") l.procs = v;
            else if (a[i] == "--wall") l.wallSec = v;
            else { std::cerr << "error: unknown option '" << a[i] << "'\n"; return 1; }
        }
        if (!rm.save(a[1], l, err)) { std::cerr << "error: " << err << "\n"; return 1; }
        return rm.show(a[1]) ? 0 : 1;
    }
    if (cmd == "run") {
        if (a.size() < 3) { std::cerr << "usage: unispace run <workspace> <command> [args...]\n"; return 1; }
        return pm.run(a[1], std::vector<std::string>(a.begin() + 2, a.end()));
    }
    if (cmd == "processes") {
        if (!needArgs(a, 1, "processes <workspace>")) return 1;
        return pm.list(a[1]) ? 0 : 1;
    }
    if (cmd == "stop") {
        bool force = (a.size() == 3 && a[2] == "--force");
        if (!force && !needArgs(a, 1, "stop <pid> [--force]")) return 1;
        long pid;
        if (!parseLong(a[1], pid) || pid <= 1) { std::cerr << "error: invalid pid\n"; return 1; }
        return pm.stop(static_cast<pid_t>(pid), force) ? 0 : 1;
    }

    // snapshots
    if (cmd == "snapshot") {
        if (!needArgs(a, 2, "snapshot <workspace> <name>")) return 1;
        return fm.snapshot(a[1], a[2]) ? 0 : 1;
    }
    if (cmd == "snapshots") {
        if (!needArgs(a, 1, "snapshots <workspace>")) return 1;
        return fm.snapshots(a[1]) ? 0 : 1;
    }
    if (cmd == "restore") {
        bool yes = (a.size() == 4 && a[3] == "--yes");
        if (!yes && !needArgs(a, 2, "restore <workspace> <name> [--yes]")) return 1;
        if (!wm.exists(a[1])) { std::cerr << "error: workspace '" << a[1] << "' not found\n"; return 1; }
        if (!pm.live(a[1]).empty()) {
            std::cerr << "error: '" << a[1] << "' has running tracked processes; stop them before restoring\n";
            return 1;
        }
        if (!yes && !confirm("Replace home/ and config/ of '" + a[1] + "' with snapshot '" + a[2] + "'?")) return 1;
        return fm.restore(a[1], a[2]) ? 0 : 1;
    }

    std::cerr << "error: unknown command '" << cmd << "'\n\n";
    printUsage();
    return 1;
}

}  
