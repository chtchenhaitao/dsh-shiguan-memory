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

// 名称合法性校验（防路径注入）：非空、≤128、仅 [A-Za-z0-9_.-]、不含 ".."
bool valid_name(const std::string& s) {
    if (s.empty() || s.size() > 128) return false;
    if (s.find("..") != std::string::npos) return false;
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

bool save_version(const std::string& root, const Meta& m,
                  const std::string& text, int keep) {
    try {
        if (!valid_name(m.id) || text.empty()) return false;
        std::string dir = root + "/meta/versions/" + m.id;
        fs::create_directories(fs::u8path(dir));
        int64_t ts = (int64_t)std::time(nullptr);
        std::string base = std::to_string(ts);
        for (int n = 1; fs::exists(fs::u8path(dir + "/" + base + ".md")) && n < 100; n++)
            base = std::to_string(ts) + "_" + std::to_string(n);
        std::ofstream f(fs::u8path(dir + "/" + base + ".md"), std::ios::binary);
        if (!f) return false;
        f << text;
        f.close();
        // 元数据旁车：删除后也能按原样复活（domain/type/importance/cluster）
        std::ofstream mf(fs::u8path(dir + "/" + base + ".meta.json"), std::ios::binary);
        if (mf) {
            mf << "{"
               << "\"id\":\"" << m.id << "\","
               << "\"domain\":\"" << m.domain << "\","
               << "\"type\":\"" << m.type << "\","
               << "\"cluster\":\"" << m.cluster << "\","
               << "\"importance\":" << m.importance << ","
               << "\"created\":" << m.created << ","
               << "\"reads\":" << m.reads << ","
               << "\"level\":" << m.level
               << "}";
            mf.close();
        }
        // 只保留最近 keep 份（.md + .meta.json 成对清理）
        std::vector<std::string> bodies;
        for (auto& de : fs::directory_iterator(fs::u8path(dir))) {
            if (!de.is_regular_file()) continue;
            std::string fn = de.path().filename().string();
            if (fn.size() > 3 && fn.substr(fn.size() - 3) == ".md") bodies.push_back(fn.substr(0, fn.size() - 3));
        }
        std::sort(bodies.begin(), bodies.end());
        if ((int)bodies.size() > keep) {
            int drop = (int)bodies.size() - keep;
            for (int i = 0; i < drop; i++) {
                std::error_code ec;
                fs::remove(fs::u8path(dir + "/" + bodies[i] + ".md"), ec);
                fs::remove(fs::u8path(dir + "/" + bodies[i] + ".meta.json"), ec);
            }
        }
        return true;
    } catch (...) { return false; }
}

bool save_version(const std::string& root, const std::string& id,
                  const std::string& text, int keep) {
    Meta m;
    m.id = id;
    m.domain = "global";
    m.type = "fact";
    return save_version(root, m, text, keep);
}

bool write_memory(const std::string& root, const Meta& m, const std::string& text) {
    try {
        // 防御：id/domain/cluster 任一含路径分隔或上级引用直接拒绝（写入前统一校验）
        if (!valid_name(m.id) || !valid_name(m.domain)) return false;
        if (!m.cluster.empty() && m.cluster != m.domain) {
            for (char c : m.cluster) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '/'))
                    return false;
            }
            if (m.cluster.find("..") != std::string::npos) return false;
        }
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
    // 清洗历史遗留的 supersede 注释（旧实现把 <!-- old: ... --> 追加进正文）
    for (;;) {
        size_t s = text.find("<!-- old:");
        if (s == std::string::npos) break;
        size_t e = text.find("-->", s);
        if (e == std::string::npos) { text.erase(s); break; }
        text.erase(s, e + 3 - s);
    }
    // 行级再清：整行 HTML 注释 / 孤立 "-->"
    {
        std::string out;
        out.reserve(text.size());
        size_t i = 0;
        while (i < text.size()) {
            size_t j = text.find('\n', i);
            std::string ln = text.substr(i, (j == std::string::npos ? text.size() : j) - i);
            size_t p = ln.find_first_not_of(" \t\r");
            std::string t = (p == std::string::npos) ? "" : ln.substr(p);
            bool drop = (t == "-->" || t.rfind("<!--", 0) == 0);
            if (!drop) {
                out += ln;
                if (j != std::string::npos) out += '\n';
            }
            if (j == std::string::npos) break;
            i = j + 1;
        }
        text.swap(out);
    }
    // 归一化：去首尾空白 + 压缩多余空格/空行（提升面板可读性）
    {
        std::string norm;
        norm.reserve(text.size());
        for (size_t i = 0; i < text.size(); i++) {
            char c = text[i];
            if (c == ' ' || c == '\t') {
                if (!norm.empty() && norm.back() != ' ' && norm.back() != '\n') norm += ' ';
            } else if (c == '\n') {
                size_t nls = 0;
                while (!norm.empty() && norm.back() == '\n') { norm.pop_back(); nls++; }
                if (!norm.empty()) norm += (nls >= 1 ? "\n\n" : "\n");
            } else {
                norm += c;
            }
        }
        size_t b = norm.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) norm.clear();
        else {
            size_t e = norm.find_last_not_of(" \t\r\n");
            norm = norm.substr(b, e - b + 1);
        }
        text.swap(norm);
    }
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
