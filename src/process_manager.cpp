#include "unispace/process_manager.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace unispace {

// Signal handlers used while 'run' waits for its child. g for global.
static volatile pid_t g_child = 0;  // holds the PID of the running child (0 means none).
static volatile sig_atomic_t g_timedOut = 0;
static volatile sig_atomic_t g_interrupted = 0;

static void sendToChild(int sig) {
    pid_t c = g_child;
    if (c > 0 && kill(-c, sig) != 0) kill(c, sig);  // whole process group, else the pid
}
static void onAlarm(int) { g_timedOut = 1; sendToChild(SIGKILL); }   //onAlarm runs when the wall-clock timer (SIGALRM ) fires.
static void onTerm(int) { g_interrupted = 1; sendToChild(SIGTERM); }    //onTerm runs when the manager itself gets SIGINT (Ctrl-C) or SIGTERM.

static const char* sigName(int s) {
    switch (s) {
        case SIGHUP: return "SIGHUP";   case SIGINT: return "SIGINT";   case SIGQUIT: return "SIGQUIT";
        case SIGILL: return "SIGILL";   case SIGABRT: return "SIGABRT"; case SIGBUS: return "SIGBUS";
        case SIGFPE: return "SIGFPE";   case SIGKILL: return "SIGKILL"; case SIGSEGV: return "SIGSEGV";
        case SIGPIPE: return "SIGPIPE"; case SIGALRM: return "SIGALRM"; case SIGTERM: return "SIGTERM";
        case SIGXCPU: return "SIGXCPU"; case SIGXFSZ: return "SIGXFSZ";
        default: return "signal";
    }
}

// /proc helpers
bool ProcessManager::readProcStat(pid_t pid, char& state, pid_t& ppid, unsigned long long& startTicks) {
    //  reading /proc/<pid>/stat
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(in, line)) return false;
    auto rp = line.rfind(')');  // the command name may contain spaces/parentheses
    if (rp == std::string::npos || rp + 2 >= line.size()) return false;
    std::istringstream is(line.substr(rp + 2));
    std::vector<std::string> f;
    std::string tok;
    while (is >> tok) f.push_back(tok);
    if (f.size() < 20) return false;  // field n of proc(5) is f[n-3]
    state = f[0][0];
    ppid = static_cast<pid_t>(std::stol(f[1]));
    startTicks = std::stoull(f[19]);
    return true;
    // returns the following :
    // state: a one-letter status (R running, S sleeping, Z zombie).
    // ppid: the PID of its parent. For a program started by run, this is the run manager.
    // startTicks: when the process started, in kernel clock ticks.
}

static bool readRecord(const fs::path& file, ProcRecord& r) {
    // reads process information from a file
    auto kv = readKeyValues(file);
    long pid;
    if (!kv.count("pid") || !parseLong(kv["pid"], pid) || pid <= 0) return false;
    r.pid = static_cast<pid_t>(pid);
    r.workspace = kv["workspace"];
    r.command = kv["command"];
    r.started = kv["started"];
    try { r.startTicks = std::stoull(kv["start_ticks"]); } catch (...) { return false; }
    return true;
}

std::vector<ProcRecord> ProcessManager::live(const std::string& ws) {
    //Collect all .proc files, sorted.
    std::vector<ProcRecord> out;
    std::error_code ec;
    if (!fs::exists(paths_.procDir(), ec)) return out;
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(paths_.procDir(), ec))
        if (e.path().extension() == ".proc") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    //A corrupt or stale record is deleted.
    for (const auto& f : files) {
        ProcRecord r;
        if (!readRecord(f, r)) { fs::remove(f, ec); continue; }
        char st; pid_t pp; unsigned long long ticks;
        bool alive = readProcStat(r.pid, st, pp, ticks) && ticks == r.startTicks;
        if (!alive) { fs::remove(f, ec); continue; }       // stale record
        if (ws.empty() || r.workspace == ws) out.push_back(r);
    }
    return out;
}

void ProcessManager::forgetWorkspace(const std::string& ws) {
    // Walks the records and deletes those belonging to a workspace that was just deleted.
    std::error_code ec;
    if (!fs::exists(paths_.procDir(), ec)) return;
    for (const auto& e : fs::directory_iterator(paths_.procDir(), ec)) {
        ProcRecord r;
        if (e.path().extension() == ".proc" && readRecord(e.path(), r) && r.workspace == ws) fs::remove(e.path(), ec);
    }
}

// program lookup 
std::string ProcessManager::resolveProgram(const std::string& ws, const std::string& prog, std::string& err) const {
    // which file does this command mean
    auto executable = [](const fs::path& p) {
        std::error_code ec;
        return fs::is_regular_file(p, ec) && access(p.c_str(), X_OK) == 0;
    };
    if (prog.find('/') != std::string::npos) {
        fs::path p(prog);
        if (p.is_absolute()) {
            if (prog.rfind("/mnt/", 0) == 0) { err = "programs under /mnt (Windows drives) are not allowed"; return ""; }
        } else {
            p = paths_.wsHome(ws) / p;  // relative paths are relative to the workspace home
            if (!isInside(paths_.wsHome(ws), p)) { err = "relative program path leaves the workspace home"; return ""; }
        }
        if (!executable(p)) { err = "'" + prog + "' is not an executable file"; return ""; }
        return p.string();
    }
    for (const char* dir : {"/usr/local/bin", "/usr/bin", "/bin"}) {
        fs::path p = fs::path(dir) / prog;
        if (executable(p)) return p.string();
    }
    err = "'" + prog + "' not found in /usr/local/bin, /usr/bin or /bin";
    return "";
}

// run 
int ProcessManager::run(const std::string& ws, const std::vector<std::string>& cmd) {

    // 1.Checking
    Limits lim;
    std::string err;
    if (!rm_.load(ws, lim, err)) { std::cerr << "error: " << err << "\n"; return 1; }
    if (cmd.empty()) { std::cerr << "error: no command given\nusage: unispace run <workspace> <command> [args...]\n"; return 1; }
    if (cmd.size() > 32) { std::cerr << "error: too many arguments (max 32)\n"; return 1; }

    // Policy check before launching anything.
    auto running = live(ws);
    if (static_cast<long>(running.size()) >= lim.procs) {
        std::cerr << "error: workspace '" << ws << "' already has " << running.size()
                  << " tracked process(es); policy allows " << lim.procs << "\n";
        return 1;
    }
    std::string prog = resolveProgram(ws, cmd[0], err);
    if (prog.empty()) { std::cerr << "error: " << err << "\n"; return 1; }

    // 2.Preparation
    std::error_code ec;
    fs::create_directories(paths_.procDir(), ec);

    // Build argv BEFORE fork() (no allocation needed in the child).
    std::vector<char*> argv;
    for (const auto& a : cmd) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    std::string home = paths_.wsHome(ws).string(), tmpd = paths_.wsTmp(ws).string();
    std::vector<std::string> envStr = {"HOME=" + home, "TMPDIR=" + tmpd, "USER=" + ws,
                                       "UNISPACE_WORKSPACE=" + ws,
                                       "PATH=/usr/local/bin:/usr/bin:/bin"};
    if (const char* t = getenv("TERM")) envStr.push_back(std::string("TERM=") + t);  // TERM (terminal type)
    std::vector<char*> envp;
    for (auto& e : envStr) envp.push_back(const_cast<char*>(e.c_str()));
    envp.push_back(nullptr);
    //This is why programs inside a workspace think the workspace home is their home. 

    long baseProcs = ResourceManager::countUserProcesses();
    std::cout.flush();
    std::cerr.flush();

    // The manager must survive a closed output pipe (e.g. "| head"), otherwise it would die before cleaning up its record. The child gets the default back.
    struct sigaction ign{}, oldPipe;
    ign.sa_handler = SIG_IGN;   //ignore signal
    sigemptyset(&ign.sa_mask);
    sigaction(SIGPIPE, &ign, &oldPipe);
    //tell the manager to ignore SIGPIPE , and remember the old behaviour in oldPipe


    auto t0 = std::chrono::steady_clock::now();
    pid_t pid = fork();  // <-- process creation
    if (pid < 0) {
        sigaction(SIGPIPE, &oldPipe, nullptr);
        std::cerr << "error: fork failed: " << strerror(errno) << "\n";
        return 1;
    }

    if (pid == 0) {
        // child
        setpgid(0, 0);                          
        // put me in a new process group whose ID is my own PID. Now the child and any helpers it starts form a group that can be signalled together without touching the manager.
        
        
        signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL); signal(SIGALRM, SIG_DFL); signal(SIGPIPE, SIG_DFL);
        
        int nul = open("/dev/null", O_RDONLY);  
        if (nul >= 0) { dup2(nul, 0); if (nul > 2) close(nul); }

        if (chdir(home.c_str()) != 0) { dprintf(2, "unispace: cannot enter home: %s\n", strerror(errno)); _exit(126); }
        std::string e2;
        if (!ResourceManager::applyToCurrentProcess(lim, baseProcs, e2)) {
            // Safety rule: if limits cannot be enforced, do not run the program.
            dprintf(2, "unispace: refusing to run, limits not enforceable: %s\n", e2.c_str());
            _exit(126);
        }
        execve(prog.c_str(), argv.data(), envp.data());  // <-- replace the process image
        dprintf(2, "unispace: exec failed: %s\n", strerror(errno));
        _exit(127);
    }

    // parent 
    setpgid(pid, pid);  // also set here to avoid a race with the child
    g_child = pid;
    g_timedOut = 0; g_interrupted = 0;

    ProcRecord rec;
    rec.workspace = ws; rec.pid = pid; rec.started = nowTimestamp();
    for (const auto& a : cmd) rec.command += (rec.command.empty() ? "" : " ") + a;
    std::replace(rec.command.begin(), rec.command.end(), '\n', ' ');
    char st; pid_t pp;
    readProcStat(pid, st, pp, rec.startTicks);
    writeKeyValues(recordFile(pid), {{"workspace", rec.workspace}, {"pid", std::to_string(pid)},
                                     {"command", rec.command}, {"started", rec.started},
                                     {"start_ticks", std::to_string(rec.startTicks)}});

    struct sigaction sa{};
    sa.sa_flags = 0;  // no SA_RESTART
    sigemptyset(&sa.sa_mask);
    struct sigaction oldAlrm, oldInt, oldTerm;
    sa.sa_handler = onAlarm; sigaction(SIGALRM, &sa, &oldAlrm);
    sa.sa_handler = onTerm;  sigaction(SIGINT, &sa, &oldInt); sigaction(SIGTERM, &sa, &oldTerm);
    alarm(static_cast<unsigned>(lim.wallSec));  
    // after wallSec seconds onAlarm fires and kills the child

    {   // one write() per line, so child output cannot land in the middle of it
        std::ostringstream line;
        line << "[unispace] manager pid " << getpid() << " started child pid " << pid << " in '" << ws
             << "': " << rec.command << "\n";
        std::string t = line.str();
        if (write(2, t.data(), t.size()) < 0) { /* stderr closed: ignore */ }
    }

    int status = 0;
    struct rusage ru{};
    pid_t r;
    do { r = wait4(pid, &status, 0, &ru); } while (r < 0 && errno == EINTR);   // wait for the child
    
    //cleaning up
    alarm(0);
    g_child = 0;
    sigaction(SIGALRM, &oldAlrm, nullptr); sigaction(SIGINT, &oldInt, nullptr); sigaction(SIGTERM, &oldTerm, nullptr);
    sigaction(SIGPIPE, &oldPipe, nullptr);
    std::error_code ec2;
    fs::remove(recordFile(pid), ec2);
    double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (r < 0) { std::cerr << "error: wait4 failed: " << strerror(errno) << "\n"; return 1; }

    //cpu time in 2 parts: user time + system time
    double cpuUser = ru.ru_utime.tv_sec + ru.ru_utime.tv_usec / 1e6;
    double cpuSys = ru.ru_stime.tv_sec + ru.ru_stime.tv_usec / 1e6;
    int code = 0;
    std::ostringstream msg;
    if (WIFEXITED(status)) {
        code = WEXITSTATUS(status);
        msg << "exited with code " << code;
        if (code == 126) msg << " (UniSpace refused to run it, see message above)";
    } else if (WIFSIGNALED(status)) {
        int sg = WTERMSIG(status);
        code = 128 + sg;
        msg << "killed by " << sigName(sg) << " (" << sg << ")";
        if (g_timedOut) msg << " - wall-clock limit of " << lim.wallSec << " s reached (UniSpace timer)";
        else if (g_interrupted) msg << " - stopped on request";
        else if (sg == SIGXCPU) msg << " - CPU-time limit reached (kernel RLIMIT_CPU)";
        else if (sg == SIGKILL && cpuUser + cpuSys >= lim.cpuSec) msg << " - CPU-time hard limit reached (kernel)";
        else if (sg == SIGXFSZ) msg << " - file-size limit reached (kernel RLIMIT_FSIZE)";
    }
    {
        std::ostringstream line;
        line << "[unispace] child pid " << pid << " " << msg.str() << "\n"
             << "[unispace] wall " << wall << " s, cpu user " << cpuUser << " s + sys " << cpuSys
             << " s, peak memory " << ru.ru_maxrss << " KB\n";
        std::string t = line.str();
        if (write(2, t.data(), t.size()) < 0) { /* stderr closed: ignore */ }
    }
    return code;
}

// list the processes command
bool ProcessManager::list(const std::string& ws) {
    if (!paths_.wsExists(ws)) { std::cerr << "error: workspace '" << ws << "' not found\n"; return false; }
    auto v = live(ws);
    if (v.empty()) { std::cout << "No tracked running processes for '" << ws << "'.\n"; return true; }
    std::cout << "PID      PPID     STATE  STARTED              COMMAND\n";
    for (const auto& r : v) {
        char st = '?'; pid_t pp = 0; unsigned long long t;
        readProcStat(r.pid, st, pp, t);
        std::string a = std::to_string(r.pid), b = std::to_string(pp);
        std::cout << a << std::string(a.size() < 9 ? 9 - a.size() : 1, ' ')
                  << b << std::string(b.size() < 9 ? 9 - b.size() : 1, ' ')
                  << st << "      " << r.started << "  " << r.command << "\n";
    }
    std::cout << "(PPID is the 'unispace run' manager: the parent-child relationship from fork())\n";
    return true;
}

//the stop <pid> command
bool ProcessManager::stop(pid_t pid, bool force) {
    ProcRecord r;
    if (!fs::exists(recordFile(pid)) || !readRecord(recordFile(pid), r)) {
        std::cerr << "error: pid " << pid << " is not tracked by UniSpace\n"
                     "(only programs started with 'unispace run' can be stopped)\n";
        return false;
    }
    char st; pid_t pp; unsigned long long ticks;
    if (!readProcStat(pid, st, pp, ticks) || ticks != r.startTicks) {
        std::error_code ec;
        fs::remove(recordFile(pid), ec);
        std::cerr << "pid " << pid << " has already finished (stale record removed)\n";
        return false;
    }
    int sig = force ? SIGKILL : SIGTERM;
    // Signal the whole group only if the child really leads its own group.
    int rc = (getpgid(pid) == pid) ? kill(-pid, sig) : kill(pid, sig);
    if (rc != 0) { std::cerr << "error: kill failed: " << strerror(errno) << "\n"; return false; }
    std::cout << "Sent " << (force ? "SIGKILL" : "SIGTERM") << " to pid " << pid << " ('" << r.command
              << "' in '" << r.workspace << "'). The 'unispace run' that started it reports the result.\n";
    return true;
}

} 
