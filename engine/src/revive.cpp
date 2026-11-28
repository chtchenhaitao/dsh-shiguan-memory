#include "revive.h"
#include "store.h"
#include "db.h"
#include "retrieve.h"
#include "lifecycle.h"
#include <filesystem>
#include <fstream>
#include <ctime>
#include <iostream>
#include <vector>
#include <algorithm>

namespace fs = std::filesystem;

namespace shiguan {

static bool write_pending_file(const std::string& root, const Meta& m,
                               const std::string& text) {
    try {
        fs::path p = fs::u8path(root + "/pending/" + m.id + ".md");
        fs::create_directories(p.parent_path());
        std::ofstream f(p, std::ios::binary);
        if (!f) return false;
        f << "---\nid: " << m.id << "\ndomain: " << m.domain << "\ntype: " << m.type
          << "\ncluster: " << m.cluster << "\nstate: pending\nimportance: " << m.importance
          << "\ncreated: " << m.created << "\nlast_read: " << m.last_read
          << "\nreads: " << m.reads << "\nlevel: " << m.level << "\n---\n\n"
          << text << "\n";
        return f.good();
    } catch (...) { return false; }
}

ReviveStats revive_check(const std::string& root, const std::string& db_path,
                         const std::string& query,
                         Tokenizer& tok, Embedder& emb,
                         double theta_revive, double delta) {
    ReviveStats st;
    std::vector<StoredEntry> graves;
    scan_dir(root + "/archive", graves);
    if (graves.empty()) return st;

    auto qv = emb.embed(tok.encode(query));
    auto q_aliases = extract_aliases(query);

    int64_t now = (int64_t)std::time(nullptr);
    for (auto& g : graves) {
        bool revive = false;
        double sim = cosine(qv, emb.embed(tok.encode(g.text)));
        // 语义通道
        if (sim >= theta_revive) revive = true;
        // 字面通道：直接从墓碑正文抽别名比对（不依赖重建索引，归档条目不在索引内）
        if (!revive) {
            auto g_aliases = extract_aliases(g.text);
            for (auto& qa : q_aliases) {
                for (auto& ga : g_aliases) {
                    if (qa == ga) { revive = true; break; }
                }
                if (revive) break;
            }
        }
        // 防抖：中等命中累计
        if (!revive && sim >= theta_revive - delta) {
            std::string key = "revive_hit:" + g.meta.id;
            int hits = atoi(stat_get(db_path, key).c_str()) + 1;
            stat_set(db_path, key, std::to_string(hits));
            st.low_hits++;
            if (hits >= 2) revive = true;
        }
        if (!revive) continue;

        // 节省律复活：level 回补一级、reads 强度加成、last_read 刷新
        Meta m = g.meta;
        m.state = "ltm";
        if (m.level > 0) m.level--;
        m.reads += 5;
        m.last_read = now;
        fs::path src = fs::u8path(root + "/archive/" + m.id + ".md");
        fs::path dst = fs::u8path(ltm_dir(root, m) + "/" + m.id + ".md");
        fs::create_directories(dst.parent_path());
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing);
        // 以回补后的元数据重写（正文用墓碑正文）
        write_memory(root, m, g.text);
        fs::remove(src);
        stat_set(db_path, "revive_hit:" + m.id, "0");
        log_deletion(root, m.id, "-", "revived");
        std::cout << "[revive] " << m.id << " L" << m.level
                  << " reads=" << m.reads << " sim=" << sim << "\n";
        event_log(db_path, m.id, "revived",
                  "L" + std::to_string(m.level) + " reads=" + std::to_string(m.reads)
                  + " sim=" + std::to_string(sim));
        st.revived++;
    }
    if (st.revived > 0) rebuild_from_disk(root, db_path, tok, emb);
    return st;
}

int ttl_janitor(const std::string& root, int ttl_days) {
    std::vector<StoredEntry> graves;
    scan_dir(root + "/archive", graves);
    int64_t now = (int64_t)std::time(nullptr);
    int n = 0;
    for (auto& g : graves) {
        double days = (now - g.meta.last_read) / 86400.0;
        if (days <= ttl_days) continue;
        try {
            fs::remove(fs::u8path(root + "/archive/" + g.meta.id + ".md"));
            log_deletion(root, g.meta.id, "-", "ttl deleted permanently");
            event_log(root + "/meta/index.db", g.meta.id, "deleted",
                      "ttl " + std::to_string((int)days) + " days");
            std::cout << "[ttl] deleted " << g.meta.id << " (" << (int)days << "d)\n";
            n++;
        } catch (...) {}
    }
    return n;
}

bool pend_add(const std::string& root, const std::string& id, const std::string& domain,
              const std::string& type, float importance, const std::string& text) {
    Meta m;
    m.id = id;
    m.domain = domain;
    m.type = type;
    m.cluster = domain;
    m.state = "pending";
    m.importance = importance;
    m.created = (int64_t)std::time(nullptr);
    m.last_read = m.created;
    return write_pending_file(root, m, text);
}

bool pend_confirm(const std::string& root, const std::string& db_path, const std::string& id,
                  Tokenizer& tok, Embedder& emb) {
    std::vector<StoredEntry> pend;
    scan_dir(root + "/pending", pend);
    for (auto& p : pend) {
        if (p.meta.id != id) continue;
        upsert_ltm(root, db_path, p.meta.id, p.meta.domain, p.meta.type,
                   p.meta.importance, 0, p.text, tok, emb);
        event_log(db_path, p.meta.id, "pend_confirmed", p.meta.domain + "/" + p.meta.type);
        try { fs::remove(fs::u8path(root + "/pending/" + id + ".md")); } catch (...) {}
        std::cout << "[pend] confirmed " << id << "\n";
        return true;
    }
    return false;
}

int pend_expire(const std::string& root, int max_days) {
    std::vector<StoredEntry> pend;
    scan_dir(root + "/pending", pend);
    int64_t now = (int64_t)std::time(nullptr);
    int n = 0;
    for (auto& p : pend) {
        double days = (now - p.meta.created) / 86400.0;
        if (days <= max_days) continue;
        try {
            fs::path src = fs::u8path(root + "/pending/" + p.meta.id + ".md");
            fs::path dst = fs::u8path(root + "/archive/" + p.meta.id + ".md");
            fs::create_directories(dst.parent_path());
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing);
            fs::remove(src);
            log_deletion(root, p.meta.id, "-", "pending expired");
            event_log(root + "/meta/index.db", p.meta.id, "pend_expired",
                      std::to_string((int)days) + " days");
            std::cout << "[pend] expired " << p.meta.id << "\n";
            n++;
        } catch (...) {}
    }
    return n;
}

}
