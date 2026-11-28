#include "store.h"
#include <fstream>
#include <sstream>
#include <filesystem>
#include <ctime>
#include <cctype>
#include <algorithm>
#include "../third_party/nlohmann/json.hpp"

namespace fs = std::filesystem;

using json = nlohmann::json;

namespace shiguan {

static std::string join3(const std::string& a, const std::string& b, const std::string& c) {
    return a + "/" + b + "/" + c;
}

std::string ltm_dir(const std::string& root, const Meta& m) {
    // 单例（cluster 为空或等于域）直接落在域根，不做多级目录
    if (m.cluster.empty() || m.cluster == m.domain)
        return root + "/ltm/" + m.domain;
    return root + "/ltm/" + m.domain + "/" + m.cluster;
}

bool write_memory(const std::string& root, const Meta& m, const std::string& text) {
    try {
        std::string dir = ltm_dir(root, m);
        fs::create_directories(fs::u8path(dir));
        std::ofstream f(fs::u8path(dir + "/" + m.id + ".md"), std::ios::binary);
        if (!f) return false;
        f << "---\n";
        f << "id: " << m.id << "\n";
        f << "domain: " << m.domain << "\n";
        f << "type: " << m.type << "\n";
        f << "cluster: " << m.cluster << "\n";
        f << "state: " << m.state << "\n";
        f << "importance: " << m.importance << "\n";
        f << "created: " << m.created << "\n";
        f << "last_read: " << m.last_read << "\n";
        f << "reads: " << m.reads << "\n";
        f << "level: " << m.level << "\n";
        f << "---\n\n";
        f << text << "\n";
        return f.good();
    } catch (...) { return false; }
}

// 解析 "key: value" front matter（简化，不引 YAML 库）
static bool parse_meta(std::istream& in, Meta& m, std::string& text) {
    std::string line;
    bool in_fm = false;
    std::getline(in, line);
    if (line != "---") return false;
    while (std::getline(in, line)) {
        if (line == "---") break;
        auto pos = line.find(':');
        if (pos == std::string::npos) continue;
        std::string k = line.substr(0, pos);
        std::string v = line.substr(pos + 1);
        if (!v.empty() && v[0] == ' ') v = v.substr(1);
        if (k == "id") m.id = v;
        else if (k == "domain") m.domain = v;
        else if (k == "type") m.type = v;
        else if (k == "cluster") m.cluster = v;
        else if (k == "state") m.state = v;
        else if (k == "importance") m.importance = (float)atof(v.c_str());
        else if (k == "created") m.created = (int64_t)atoll(v.c_str());
        else if (k == "last_read") m.last_read = (int64_t)atoll(v.c_str());
        else if (k == "reads") m.reads = atoi(v.c_str());
        else if (k == "level") m.level = atoi(v.c_str());
    }
    std::stringstream body;
    while (std::getline(in, line)) body << line << "\n";
    text = body.str();
    return !m.id.empty();
}

bool scan_ltm(const std::string& root, std::vector<StoredEntry>& out) {
    return scan_dir(root + "/ltm", out);
}

bool scan_dir(const std::string& dir, std::vector<StoredEntry>& out) {
    try {
        if (!fs::exists(fs::u8path(dir))) return true; // 空库合法
        for (auto& de : fs::recursive_directory_iterator(fs::u8path(dir))) {
            if (!de.is_regular_file()) continue;
            if (de.path().extension().string() != ".md") continue;
            std::ifstream f(de.path(), std::ios::binary);
            if (!f) continue;
            StoredEntry e;
            if (parse_meta(f, e.meta, e.text)) {
                e.path = de.path().string();
                out.push_back(std::move(e));
            }
        }
        return true;
    } catch (...) { return false; }
}

std::vector<std::string> extract_aliases(const std::string& text) {
    std::vector<std::string> out;
    std::string tok;
    auto flush = [&]() {
        if (tok.size() >= 3) {
            for (auto& c : tok) c = (char)tolower((unsigned char)c);
            out.push_back(tok);
        }
        tok.clear();
    };
    for (char c : text) {
        unsigned char u = (unsigned char)c;
        bool ascii_alnum = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
                           (u >= '0' && u <= '9') || c == '_' || c == '-' || c == '\\' || c == '/';
        if (ascii_alnum) tok += c;
        else flush();
    }
    flush();
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void log_deletion(const std::string& root, const std::string& id,
                  const std::string& hash, const std::string& topic) {
    try {
        fs::create_directories(fs::u8path(root + "/meta"));
        std::ofstream f(fs::u8path(root + "/meta/deletions.log"),
                        std::ios::app | std::ios::binary);
        if (!f) return;
        std::time_t now = std::time(nullptr);
        f << now << " | " << id << " | " << hash << " | " << topic << "\n";
    } catch (...) {}
}

}
