#include "lifecycle.h"
#include "store.h"
#include "db.h"
#include "retrieve.h"
#include <fstream>
#include <sstream>
#include <filesystem>
#include <ctime>
#include <iostream>
#include <unordered_map>
#include "../third_party/nlohmann/json.hpp"

namespace fs = std::filesystem;

using json = nlohmann::json;

namespace shiguan {

static bool has_digit(const std::string& s) {
    for (char c : s) if (c >= '0' && c <= '9') return true;
    return false;
}

float estimate_importance(const std::string& text) {
    float s = 0.0f;
    const char* verbs[] = {"改","做","修","装","启","停","写","加","删","换","设","配","跑","测","搬","迁","导"};
    for (auto v : verbs) if (text.find(v) != std::string::npos) { s += 0.5f; break; }
    if (has_digit(text)) s += 0.5f;
    if (text.find('\\') != std::string::npos || text.find('/') != std::string::npos) s += 0.5f;
    if (text.find('?') != std::string::npos || text.find("？") != std::string::npos ||
        text.find("吗") != std::string::npos || text.find("怎么") != std::string::npos ||
        text.find("多少") != std::string::npos) s += 0.5f;
    const char* neg[] = {"不能","没有","只有","已经","不再","卸载","回退","删除","免","仅","只"};
    for (auto n : neg) if (text.find(n) != std::string::npos) { s += 0.5f; break; }
    const char* ent[] = {"模型","显存","概率","机器人","服务","引擎","插件","配置","进程","库"};
    for (auto e : ent) if (text.find(e) != std::string::npos) { s += 0.5f; break; }
    // 英文技术词（连续 2+ 字母）
    {
        int run = 0;
        bool has = false;
        for (char c : text) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) { run++; if (run >= 2) { has = true; break; } }
            else run = 0;
        }
        if (has) s += 0.5f;
    }
    const char* greet[] = {"你好","谢谢","再见","在吗","嗯","哦","哈哈","好的"};
    for (auto g : greet) if (text.find(g) != std::string::npos) { s -= 1.0f; break; }
    if (text.size() < 4) s -= 0.5f;
    return s;
}

static std::string stm_path(const std::string& root, const std::string& domain,
                            const std::string& session) {
    return root + "/stm/" + domain + "/" + session + ".jsonl";
}

// 路径安全校验：domain/session 不得为空、不得含路径分隔或上级引用（防目录穿越）
static bool safe_name(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) {
        if (c == '/' || c == '\\' || c == '.' || c == ':' || c < 0x20) return false;
    }
    return true;
}

bool stm_append(const std::string& root, const std::string& domain,
                const std::string& session, const std::string& text, float imp) {
    if (!safe_name(domain) || !safe_name(session)) return false; // 修复：路径穿越防护
    try {
        fs::path p = fs::u8path(stm_path(root, domain, session));
        fs::create_directories(p.parent_path());
        std::ofstream f(p, std::ios::app | std::ios::binary);
        if (!f) return false;
        // 修复：手写 JSON 必须转义（正文含引号/反斜杠/换行时原实现会写坏 JSONL）
        std::string esc;
        esc.reserve(text.size() + 8);
        for (char c : text) {
            switch (c) {
                case '"': esc += "\\\""; break;
                case '\\': esc += "\\\\"; break;
                case '\n': esc += "\\n"; break;
                case '\r': esc += "\\r"; break;
                case '\t': esc += "\\t"; break;
                default: esc += c;
            }
        }
        f << "{\"ts\":" << (int64_t)std::time(nullptr) << ",\"imp\":" << imp
          << ",\"text\":\"" << esc << "\"}\n";
        return f.good();
    } catch (...) { return false; }
}

bool stm_load(const std::string& root, const std::string& domain,
              const std::string& session, std::vector<StmItem>& out) {
    std::ifstream f(stm_path(root, domain, session));
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        try {
            json j = json::parse(line);
            out.push_back({j.value("ts", (int64_t)0), j.value("text", ""),
                           j.value("imp", 0.0f)});
        } catch (...) { /* 跳过坏行 */ }
    }
    return true;
}

// UTF-8 安全且句读优先的截断：不切断多字节字符，尽量停在句末，超长补省略号
static std::string truncate(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t cut = n;
    while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--; // 回退到码点边界
    // 在 [n/2, cut] 范围内找最后一个句读
    static const char* stops[] = {"。", "！", "？", "；", "\n"};
    size_t best = std::string::npos;
    for (const char* sp : stops) {
        size_t p = s.rfind(sp, cut);
        if (p != std::string::npos && p + 2 > n / 2 && (best == std::string::npos || p > best)) best = p + sp ? p : p;
    }
    // 简化：找最后一次出现的任一终止符，优先取靠后的
    size_t lastStop = std::string::npos;
    for (const char* sp : stops) {
        size_t p = s.rfind(sp, cut);
        if (p != std::string::npos && (lastStop == std::string::npos || p > lastStop)) lastStop = p + 1;
    }
    if (lastStop != std::string::npos && lastStop >= n / 3) return s.substr(0, lastStop + 1);
    return s.substr(0, cut) + "…";
}

int consolidate_stm(const std::string& root, const std::string& db_path,
                    const std::string& domain, const std::string& session,
                    Tokenizer& tok, Embedder& emb,
                    double cluster_tau, double dup_threshold) {
    std::vector<StmItem> items;
    stm_load(root, domain, session, items);
    if ((int)items.size() < 5) {
        std::cout << "[stm] only " << items.size() << " items, need 5\n";
        return 0;
    }
    // STM 时间驱动有损压缩：超过 24 小时未合并的条目先截断（越久压得越狠）
    int64_t now_ts = (int64_t)std::time(nullptr);
    for (auto& it : items) {
        int64_t age = now_ts - it.ts;
        if (age > 72 * 3600) it.text = truncate(it.text, 24);
        else if (age > 24 * 3600) it.text = truncate(it.text, 48);
    }
    std::vector<std::vector<float>> vecs;
    for (auto& it : items) vecs.push_back(emb.embed(tok.encode(it.text)));

    // 贪心聚类：与簇内任一代表 cos >= cluster_tau 则并入
    std::vector<std::vector<int>> clusters;
    std::vector<std::vector<float>> reps;
    for (size_t i = 0; i < items.size(); i++) {
        int best = -1; double bs = 0.0;
        for (size_t c = 0; c < reps.size(); c++) {
            double s = cosine(vecs[i], reps[c]);
            if (s > bs) { bs = s; best = (int)c; }
        }
        if (best >= 0 && bs >= cluster_tau) clusters[best].push_back((int)i);
        else {
            clusters.push_back({(int)i});
            reps.push_back(vecs[i]);
        }
    }

    int64_t now = (int64_t)std::time(nullptr);
    int made = 0;
    for (size_t c = 0; c < clusters.size(); c++) {
        auto& cl = clusters[c];
        // 按重要性降序，最高分的全文 + 其余关键句（与代表不重复的）
        std::sort(cl.begin(), cl.end(), [&](int x, int y) { return items[x].imp > items[y].imp; });
        std::string text = items[cl[0]].text;
        float imp_sum = 0;
        for (int i : cl) imp_sum += items[i].imp;
        float imp = imp_sum / cl.size();
        // 合并记忆是派生事实，重要性低于用户/规则类，防"噪音枢纽"挤占检索
        if (imp > 0.6f) imp = 0.6f;
        if (imp < 0.2f) imp = 0.2f;
        std::vector<std::vector<float>> kept{vecs[cl[0]]};
        for (size_t k = 1; k < cl.size(); k++) {
            // 与所有已保留条目比，近重复（>=0.95）跳过
            bool dup = false;
            for (auto& kv : kept)
                if (cosine(vecs[cl[k]], kv) >= 0.95) { dup = true; break; }
            if (!dup) {
                text += "；" + truncate(items[cl[k]].text, 60);
                kept.push_back(vecs[cl[k]]);
            }
        }
        std::string id = "ltm" + std::to_string(now) + "_" + std::to_string(made);
        if (upsert_ltm(root, db_path, id, domain, "fact", imp, 0, text, tok, emb, dup_threshold) >= 1)
            made++;
    }
    // 清空 STM
    {
        std::ofstream f(fs::u8path(stm_path(root, domain, session)),
                        std::ios::trunc | std::ios::binary);
    }
    std::cout << "[stm] merged " << items.size() << " items -> "
              << clusters.size() << " clusters -> " << made << " LTM\n";
    return made;
}

int upsert_ltm(const std::string& root, const std::string& db_path,
               const std::string& id, const std::string& domain,
               const std::string& type, float importance, int64_t ttl_sec,
               const std::string& text,
               Tokenizer& tok, Embedder& emb, double dup_threshold) {
    auto v = emb.embed(tok.encode(text));
    if (v.empty()) return 0;

    std::vector<StoredEntry> existing;
    scan_ltm(root, existing);
    // 优化：dup 检测用索引缓存向量（不再逐条现场 embed，写路径 O(n·embed)→O(n)）
    std::vector<IndexRow> idx;
    load_index(db_path, idx);
    std::unordered_map<std::string, std::vector<float>> cache;
    for (auto& r : idx) cache[r.meta.id] = r.vec;
    int dup_i = -1;
    double best = 0.0;
    for (size_t i = 0; i < existing.size(); i++) {
        if (existing[i].meta.id == id) {
            event_log(db_path, id, "skipped", "same id idempotent");
            return 3; // 相同 id：幂等跳过（修复自我 supersede）
        }
        auto it = cache.find(existing[i].meta.id);
        if (it == cache.end()) continue; // 索引缺失视为无冲突（下次 rebuild 补齐）
        double c = cosine(v, it->second);
        if (c > best) { best = c; dup_i = (int)i; }
    }
    int64_t now = (int64_t)std::time(nullptr);
    if (dup_i >= 0 && best > dup_threshold) {
        StoredEntry& e = existing[dup_i];
        std::string old = e.text;
        // 改动前留旧版本（最近 3 份可从面板恢复）
        save_version(root, e.meta.id, old);
        e.text = text;                 // 新文胜旧文（supersede）
        e.meta.last_read = now;
        e.meta.reads++;
        if (!write_memory(root, e.meta, e.text)) return 0; // 校验失败（非法 id/域）
        // 旧文进入独立历史区（不再污染正文：此前 append 到 .md 正文导致可读性变差）
        try {
            std::string hdir = root + "/history";
            std::error_code hec;
            std::filesystem::create_directories(fs::u8path(hdir), hec);
            std::ofstream hf(fs::u8path(hdir + "/" + e.meta.id + ".md"),
                             std::ios::app | std::ios::binary);
            if (hf) hf << "---\n[superseded at " << now << "]\n" << old << "\n";
        } catch (...) {}
        std::cout << "[supersede] " << id << " -> " << e.meta.id
                  << " (sim=" << best << ")\n";
        event_log(db_path, id, "superseded", "merged into " + e.meta.id
                  + " sim=" + std::to_string(best) + " newlen=" + std::to_string(text.size()));
        // 增量索引（O(1)），不再全量重建
        IndexRow nr;
        nr.meta = e.meta;
        nr.path = ltm_dir(root, e.meta) + "/" + e.meta.id + ".md";
        nr.vec = emb.embed(tok.encode(e.text));
        index_put(db_path, nr);
        return 2;
    }
    Meta m;
    m.id = id;
    m.domain = domain;
    m.type = type;
    m.cluster = domain;
    m.state = "ltm";
    m.importance = importance;
    m.created = now;
    m.last_read = now;
    m.reads = 0;
    m.level = 0;
    if (!write_memory(root, m, text)) return 0; // 校验失败（非法 id/域，防路径注入）
    event_log(db_path, m.id, "created",
              m.domain + "/" + m.type + " imp=" + std::to_string(m.importance)
              + " len=" + std::to_string(text.size()));
    // 增量索引（O(1)），不再全量重建
    IndexRow nr;
    nr.meta = m;
    nr.path = ltm_dir(root, m) + "/" + m.id + ".md";
    nr.vec = v;
    index_put(db_path, nr);
    return 1;
}

int sweep_temp(const std::string& root, const std::string& db_path,
               Tokenizer& tok, Embedder& emb) {
    std::vector<StoredEntry> entries;
    scan_ltm(root, entries);
    int64_t now = (int64_t)std::time(nullptr);
    int n = 0;
    // 原型固定 TTL=60 秒（生产由 Config 管理）
    for (auto& e : entries) {
        if (e.meta.type != "temp") continue;
        if (now - e.meta.last_read <= 60) continue;
        try {
            fs::path src = fs::u8path(ltm_dir(root, e.meta) + "/" + e.meta.id + ".md");
            fs::path dst = fs::u8path(root + "/archive/" + e.meta.id + ".md");
            fs::create_directories(dst.parent_path());
            Meta am = e.meta;
            am.state = "archive";
            std::ofstream out(dst, std::ios::binary);
            if (out) {
                out << "---\nid: " << am.id << "\ndomain: " << am.domain
                    << "\ntype: " << am.type << "\ncluster: " << am.cluster
                    << "\nstate: " << am.state << "\nimportance: " << am.importance
                    << "\ncreated: " << am.created << "\nlast_read: " << am.last_read
                    << "\nreads: " << am.reads << "\nlevel: " << am.level << "\n---\n\n"
                    << e.text << "\n";
            }
            fs::remove(src);
            log_deletion(root, e.meta.id, "-", "temp expired");
            event_log(db_path, e.meta.id, "temp_archived", "temp ttl expired");
            n++;
        } catch (...) {}
    }
    if (n > 0) rebuild_from_disk(root, db_path, tok, emb);
    std::cout << "[sweep] archived " << n << " temp memories\n";
    return n;
}

bool touch_memory(const std::string& root, const std::string& id) {
    std::vector<StoredEntry> entries;
    scan_ltm(root, entries);
    for (auto& e : entries) {
        if (e.meta.id != id) continue;
        e.meta.reads++;
        e.meta.last_read = (int64_t)std::time(nullptr);
        write_memory(root, e.meta, e.text);
        event_log(root + "/meta/index.db", id, "read",
                  "reads=" + std::to_string(e.meta.reads));
        std::cout << "[touch] " << id << " reads=" << e.meta.reads
                  << " last_read=" << e.meta.last_read << "\n";
        return true;
    }
    return false;
}

bool rebuild_from_disk(const std::string& root, const std::string& db_path,
                       Tokenizer& tok, Embedder& emb) {
    std::vector<StoredEntry> entries;
    scan_ltm(root, entries);
    std::vector<std::vector<float>> vecs;
    for (auto& e : entries) {
        auto v = emb.embed(tok.encode(e.text));
        if (v.empty()) v.assign(512, 0.0f);
        vecs.push_back(v);
    }
    return rebuild_index(db_path, entries, vecs);
}

}
