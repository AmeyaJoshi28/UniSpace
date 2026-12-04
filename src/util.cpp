#include "unispace/util.hpp"

#include <unistd.h>

#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace unispace {

bool isValidLabel(const std::string& name, std::string& why) {
    if (name.empty()) { why = "name is empty"; return false; }
    if (name.size() > 32) { why = "name is longer than 32 characters"; return false; }
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) {
            why = "only lowercase letters, digits, '-' and '_' are allowed";
            return false;
        }
    }
    if (name[0] == '-' || name[0] == '_') {
        why = "name must start with a letter or digit";
        return false;
    }
    return true;
}

bool isValidName(const std::string& name, std::string& why) {
    if (!isValidLabel(name, why)) return false;
    static const char* reserved[] = {"shared", "metadata", "run", "all"};
    for (const char* r : reserved) {
        if (name == r) { why = "'" + name + "' is a reserved name"; return false; }
    }
    return true;
}

std::string nowTimestamp() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");
    return os.str();
}

bool isInside(const fs::path& root, const fs::path& p) {
    std::error_code ec;
    fs::path r = fs::weakly_canonical(root, ec);
    if (ec) return false;
    fs::path q = fs::weakly_canonical(p, ec);
    if (ec) return false;
    fs::path rel = q.lexically_relative(r);
    if (rel.empty() || rel == ".") return false;  // must be strictly inside
    return *rel.begin() != "..";
}

fs::path findProjectRoot() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    fs::path dir = fs::path(buf).parent_path();
    for (int i = 0; i < 4 && !dir.empty(); ++i) {
        if (fs::exists(dir / "CMakeLists.txt")) return dir;
        if (dir == dir.root_path()) break;
        dir = dir.parent_path();
    }
    return {};
}

std::map<std::string, std::string> readKeyValues(const fs::path& file) {
    std::map<std::string, std::string> out;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        out[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return out;
}

bool writeKeyValues(const fs::path& file, const std::vector<std::pair<std::string, std::string>>& kv) {
    std::ofstream out(file, std::ios::trunc);
    if (!out) return false;
    for (const auto& p : kv) out << p.first << '=' << p.second << '\n';
    return static_cast<bool>(out);
}

bool isInsideOrEqual(const fs::path& root, const fs::path& p) {
    std::error_code ec;
    fs::path r = fs::weakly_canonical(root, ec);
    if (ec) return false;
    fs::path q = fs::weakly_canonical(p, ec);
    if (ec) return false;
    fs::path rel = q.lexically_relative(r);
    if (rel.empty()) return false;
    return *rel.begin() != "..";
}

bool parseLong(const std::string& s, long& out) {
    if (s.empty() || s.size() > 12) return false;
    std::size_t i = 0;
    if (s[0] == '-') i = 1;
    if (i == s.size()) return false;
    for (; i < s.size(); ++i) if (s[i] < '0' || s[i] > '9') return false;
    out = std::stol(s);
    return true;
}

}  // namespace unispace
