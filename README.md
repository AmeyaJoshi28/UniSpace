# UniSpace - a lightweight multi-user computing environment

UniSpace turns a single Linux user account into several separate **workspaces**,
each with its own home directory, configuration, resource policy, sharing rules,
snapshots.It is written in C++17, runs entirely in user space and exists to demonstrate core Operating
Systems concepts with a small, working program.


An OS must let several users (or tasks) share one machine without interfering with
each other: separate file spaces, controlled sharing, bounded resource use, managed
processes, and the ability to save and restore state. UniSpace models these ideas
on top of an ordinary Linux account so each can be shown, explained and tested in a
classroom demo.

## Features

| Workspaces | `create`, `list`, `info`, `delete` |
| Filesystem isolation and sharing | `share`, `unshare`, `shares`, `ls`, `cat`, `write` |
| Resource management | `limits` (policy) + enforcement inside `run` |
| Process management | `run`, `processes`, `stop` |
| Snapshots | `snapshot`, `snapshots`, `restore` |

## Architecture

Shared helpers: `util` (name validation, path-safety checks, key=value files) and
`paths.hpp` (every path UniSpace uses, in one place).

```
UniSpace/
├── CMakeLists.txt
├── README.md
├── include/unispace/*.hpp
├── src/*.cpp
├── tests/run_tests.sh
├── build/                      (created by you: CMake output)
└── data/                       (created at run time, git-ignored)
    ├── workspaces/<name>/{home,tmp,config}/
    ├── shared/<owner>/         (what <owner> shares)
    ├── metadata/{workspaces,shares,processes,snapshots}/
```

All state lives under `data/`. Nothing is written elsewhere.

## OS concepts demonstrated

| Concept |
| Process creation and termination | `ProcessManager::run` (`fork`, `_exit`, exit codes, signals) |
| Program loading | `execve()` replaces the child's image; clean environment, fixed `PATH` |
| Parent-child relationships | `processes` shows PPID = the `run` manager; `wait4()` reaps the child |
| Signals | `SIGTERM`/`SIGKILL` via `stop`; `SIGALRM` wall-clock timer; `SIGXCPU`/`SIGXFSZ` from kernel limits; handlers use only async-signal-safe calls |
| Process groups | child calls `setpgid`; signals go to the group (`kill(-pgid, ...)`) |
| Resource limits | `setrlimit()` / `getrlimit()` in the child before `execve()`; usage reported from `wait4()`'s `rusage` |
| Filesystem organization and permissions | per-workspace trees, mode `0700`, canonical-path checks |
| File sharing and access control | owner/target grants, `readonly` vs `readwrite`, one central access decision |
| Snapshot and restore | recursive file copy, staging directory, rename-based swap with rollback |

## Which parts are C++ and which are the Linux kernel?

| Implemented by UniSpace in C++ | Provided by the Linux kernel (UniSpace only asks for it) |
| Workspace records, naming rules, metadata/config files | Directories, files, permission bits, `rename()` atomicity |
| The access-control rules (who may read/write what) | Process creation (`fork`), program loading (`execve`), scheduling |
| Path-safety checks (`..`, absolute paths, symlink escapes) | Address-space limit (`RLIMIT_AS`), CPU-time limit (`RLIMIT_CPU`), file-size and open-file limits |
| Wall-clock timeout (a timer + `SIGKILL` from the manager) | Delivering signals, killing processes, reaping zombies, `rusage` accounting |
| Process records and stale-record detection (via `/proc`) | `/proc` filesystem |
| Snapshot copy/restore logic, size caps | Disk storage |
| Reading back limits with `getrlimit()` to verify enforcement | Counting processes per user for `RLIMIT_NPROC` |

## Configured versus enforced limits

* **Configured**: numbers in `config/workspace.conf`, validated against hard caps. This is policy only.
* **Enforced by the kernel**: applied to each child process with `setrlimit()` just before `execve()` and
  read back with `getrlimit()`. If a limit cannot be applied and verified, the program is **not run**.
* **Enforced by UniSpace**: the wall-clock limit (a timer plus `SIGKILL`) and the "at most N tracked runs" check.
* `RLIMIT_NPROC` is counted by the kernel **per Linux user**, not per workspace, so UniSpace sets it to
  *(your current process count) + N*. It is coarse by nature.
* Root bypasses `RLIMIT_NPROC`; this project is meant to be run as a normal user.

Fixed extra safety caps for every child: 10 MB maximum file size, 64 open files, no core dumps.


##  How to run?

mkdir -p build 

g++ -std=c++17 -O2 -Wall -Wextra -Iinclude src/*.cpp -o build/unispace

The binary is `build/unispace`. Run it from anywhere; it locates the project by finding
`CMakeLists.txt` above the executable and refuses to run otherwise.

## Usage examples
Use build/ before each command
```
unispace create ameya
unispace create rahul
unispace list
unispace info ameya

# files and sharing (the first name is the workspace performing the action)
unispace write ameya ameya home notes.txt "my private notes"
unispace write ameya ameya shared report.txt "for rahul"
unispace cat rahul ameya home notes.txt        # denied: private
unispace share ameya rahul readonly
unispace cat rahul ameya shared report.txt     # allowed
unispace write rahul ameya shared x.txt hi     # denied: read-only
unispace share ameya rahul readwrite
unispace write rahul ameya shared x.txt hi     # allowed now

# resources and processes
unispace limits ameya --mem 128 --cpu 3 --procs 4 --wall 5
unispace limits ameya                          # configured vs enforced table
unispace run ameya echo hello
unispace run ameya sh -c 'ulimit -v; ulimit -t'    # shows limits the kernel applied
unispace run ameya sleep 30                    # killed by the 5 s wall-clock limit
# second terminal, while a run is active:
unispace processes ameya
unispace stop <pid>

# snapshots
unispace snapshot ameya backup1
unispace write ameya ameya home notes.txt "changed"
unispace restore ameya backup1
unispace snapshots ameya

unispace delete rahul
```
