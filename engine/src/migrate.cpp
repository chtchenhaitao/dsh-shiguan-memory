#include "migrate.h"
#include "store.h"
#include "db.h"
#include "memory.h"
#include "retrieve.h"
#include "lifecycle.h"
#include <ctime>
#include <iostream>
#include <fstream>
#include <cctype>

namespace shiguan {

MigrateStats migrate_jsonl(const std::string& root, const std::string& db_path,
                           const std::string& jsonl_path,
                           Tokenizer& tok, Embedder& emb,
                           double dup_threshold) {
    MigrateStats stats;

    // 1) 工作列表 = 存量真源（重新嵌入，真源权威） + 本次新增，合并目标可在其中
    std::vector<StoredEntry> current;
    scan_ltm(root, current);
    std::vector<std::vector<float>> cur_vecs;
    cur_vecs.reserve(current.size());
    for (auto& e : current) {
        auto v = emb.embed(tok.encode(e.text));
        if (v.empty()) v.assign(512, 0.0f);
        cur_vecs.push_back(v);
    }

    // 2) 逐条导入
    std::vector<MemoryEntry> lines;
    load_memories(jsonl_path, lines);

    for (auto& m : lines) {
        auto v = emb.embed(tok.encode(m.text));
        if (v.empty()) { stats.failed++; continue; }

        // θ_dup 去重：在工作列表中找最相似条目
        int dup_i = -1;
        double best = 0.0;
        for (size_t i = 0; i < cur_vecs.size(); i++) {
            double c = cosine(v, cur_vecs[i]);
            if (c > best) { best = c; dup_i = (int)i; }
        }

        Meta meta;
        meta.id = m.id;
        meta.domain = m.domain;
        meta.type = m.type;
        meta.cluster = m.domain;
        meta.state = "ltm";
        meta.importance = m.importance;
        meta.created = (int64_t)std::time(nullptr);
        meta.last_read = meta.created;
        meta.reads = 0;
        meta.level = 0;

        if (dup_i >= 0 && best > dup_threshold) {
            // supersede 合并：更新真源正文与向量，不新建文件
            StoredEntry& e = current[dup_i];
            e.text = m.text;
            e.meta.last_read = meta.created;
            e.meta.reads++;
            write_memory(root, e.meta, e.text);
            cur_vecs[dup_i] = v;
            stats.merged++;
            std::cout << "[merge] " << m.id << " -> " << e.meta.id
                      << " (sim=" << best << ")\n";
        } else {
            write_memory(root, meta, m.text);
            StoredEntry e;
            e.meta = meta;
            e.text = m.text;
            current.push_back(std::move(e));
            cur_vecs.push_back(v);
            stats.imported++;
        }
    }

    // 3) 全量重建索引（索引永远可从真源重建）
    if (!rebuild_index(db_path, current, cur_vecs)) {
        std::cerr << "[fail] rebuild index\n";
    }
    return stats;
}

// ---- 旧插件 Markdown 记忆导入 ----

static std::string strip_entry_prefix(const std::string& line) {
    // "- [2026-10-25] 内容" / "- 内容" → "内容"
    std::string s = line;
    while (!s.empty() && (s[0] == ' ' || s[0] == '-')) s = s.substr(1);
    while (!s.empty() && s[0] == ' ') s = s.substr(1);
    if (!s.empty() && s[0] == '[') {
        auto pos = s.find("] ");
        if (pos != std::string::npos) s = s.substr(pos + 2);
    }
    return s;
}

MdImportStats import_md(const std::string& root, const std::string& db_path,
                        const std::string& file, const std::string& domain,
                        const std::string& type, float importance, bool dryrun,
                        Tokenizer& tok, Embedder& emb) {
    MdImportStats st;
    st.dryrun = dryrun;
    std::ifstream f(file);
    if (!f) return st;
    std::vector<std::string> entries;
    std::string cur;
    std::string line;
    bool in_cur = false;
    auto flush = [&]() {
        std::string t = cur;
        while (!t.empty() && (t.back() == '\n' || t.back() == ' ')) t.pop_back();
        if (!t.empty()) entries.push_back(t);
        cur.clear();
        in_cur = false;
    };
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string trimmed = line;
        size_t p0 = trimmed.find_first_not_of(' ');
        trimmed = p0 == std::string::npos ? "" : trimmed.substr(p0);
        // 日期/时间开头："[2026-10-25] 内容" / "[2026-10-24 01:18] 内容" / "[10:12] [来源] 内容"
        bool is_date_line = false;
        if (trimmed.size() >= 11 && trimmed[0] == '[' &&
            isdigit((unsigned char)trimmed[1]) && isdigit((unsigned char)trimmed[2]) &&
            isdigit((unsigned char)trimmed[3]) && isdigit((unsigned char)trimmed[4]) &&
            trimmed[5] == '-' && isdigit((unsigned char)trimmed[6]) &&
            isdigit((unsigned char)trimmed[7]) && trimmed[8] == '-' &&
            isdigit((unsigned char)trimmed[9]) && isdigit((unsigned char)trimmed[10])) {
            is_date_line = true; // [YYYY-MM-DD] 或 [YYYY-MM-DD HH:MM]
        } else if (trimmed.size() >= 6 && trimmed[0] == '[' &&
                   isdigit((unsigned char)trimmed[1]) && isdigit((unsigned char)trimmed[2]) &&
                   trimmed[3] == ':' &&
                   isdigit((unsigned char)trimmed[4]) && isdigit((unsigned char)trimmed[5]) &&
                   trimmed[6] == ']') {
            is_date_line = true; // [HH:MM]
        }
        if (is_date_line) {
            if (in_cur) flush();
            size_t pos = trimmed.find("] ");
            cur = pos == std::string::npos ? trimmed : trimmed.substr(pos + 2);
            // 去掉 "[来源]" 标签
            if (!cur.empty() && cur[0] == '[') {
                size_t pos2 = cur.find("] ");
                if (pos2 != std::string::npos) cur = cur.substr(pos2 + 2);
            }
            in_cur = true;
        } else if (trimmed == "§" || trimmed.empty()) {
            if (in_cur) flush(); // 旧插件条目分隔符 / 空行
        } else if (trimmed.size() >= 2 && trimmed[0] == '-' &&
                   (trimmed[1] == ' ' || trimmed[1] == '[')) {
            if (in_cur) flush();
            cur = strip_entry_prefix(trimmed);
            in_cur = true;
        } else if (in_cur) {
            cur += "\n" + trimmed; // 多行条目续行
        }
        // 标题、分隔线等非条目行忽略
    }
    if (in_cur) flush();

    st.entries = (int)entries.size();
    int n = 0;
    for (auto& text : entries) {
        if (dryrun) {
            n++;
            if (n <= 5) std::cout << "[md-dry] " << domain << " | "
                                  << text.substr(0, 60) << (text.size() > 60 ? "…" : "") << "\n";
            continue;
        }
        std::string id = "mig_" + domain + "_" + std::to_string(n++);
        int r = upsert_ltm(root, db_path, id, domain, type, importance, 0, text,
                           tok, emb);
        if (r == 1) st.imported++;
        else if (r == 2) st.merged++;
        else if (r == 0) st.failed++;
        // r==3 相同 id 幂等跳过（不计数）
    }
    if (!dryrun) {
        // merged 数由 upsert 的 supersede 决定，这里保守统计：imported 已含新建，
        // 合并数通过重建前后条目数差近似（原型：以日志为准）
        std::cout << "[importmd] entries=" << st.entries
                  << " imported=" << st.imported << " failed=" << st.failed << "\n";
    }
    return st;
}

}
