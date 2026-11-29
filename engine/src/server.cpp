#include "server.h"
#include "tokenizer.h"
#include "embedder.h"
#include "retrieve.h"
#include "store.h"
#include "db.h"
#include "migrate.h"
#include "graph.h"
#include "lifecycle.h"
#include "forget.h"
#include "revive.h"
#include "cluster.h"
#include "resources.h"
#include "bm25.h"
#define NOMINMAX
#include <windows.h>
#include <iostream>
#include <string>
#include <vector>
#include <ctime>
#include <algorithm>
#include <unordered_map>
#include <map>
#include <filesystem>
#include <fstream>
#include <sstream>
#include "../third_party/nlohmann/json.hpp"

namespace shiguan {

using json = nlohmann::json;

// ---- 容错取值：类型不符回退默认值（防 nlohmann 异常击穿服务主循环） ----
static std::string sval(const json& j, const char* key, const char* def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const json& v = j[key];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
    if (v.is_number_integer()) return std::to_string(v.get<int64_t>());
    if (v.is_number_float()) return std::to_string(v.get<double>());
    return def;
}
static int ival(const json& j, const char* key, int def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const json& v = j[key];
    if (v.is_number_integer()) return (int)v.get<int64_t>();
    if (v.is_number_float()) return (int)v.get<double>();
    if (v.is_string()) { try { return std::stoi(v.get<std::string>()); } catch (...) { return def; } }
    return def;
}
static double dval(const json& j, const char* key, double def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const json& v = j[key];
    if (v.is_number()) return v.get<double>();
    if (v.is_string()) { try { return std::stod(v.get<std::string>()); } catch (...) { return def; } }
    return def;
}
static float fval(const json& j, const char* key, float def) { return (float)dval(j, key, (double)def); }
static bool bval(const json& j, const char* key, bool def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const json& v = j[key];
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number()) return v.get<double>() != 0.0;
    if (v.is_string()) { auto s = v.get<std::string>(); return s == "true" || s == "1"; }
    return def;
}
static int64_t llval(const json& j, const char* key, int64_t def) {
    if (!j.is_object() || !j.contains(key)) return def;
    const json& v = j[key];
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_string()) { try { return std::stoll(v.get<std::string>()); } catch (...) { return def; } }
    return def;
}

struct ServeState {
    std::string root, db;
    std::string exe_dir, models_dir;
    Tokenizer tok;
    Embedder emb;
    int threads = 2;
    bool loaded = false;
    // 缓存（变更操作后置脏重载）
    std::vector<IndexRow> idx;
    std::vector<Edge> edges;
    std::vector<std::string> texts;
    Bm25Index bm;
    bool dirty = true;
    int64_t db_mtime = 0;

    bool ensure_loaded() {
        if (!loaded) {
            if (!tok.load(models_dir + "/tokenizer.json")) return false;
            if (!emb.load(exe_dir + "/onnxruntime.dll",
                          models_dir + "/model_quantized.onnx", threads)) return false;            loaded = true;
        }
        // 外部进程（另一个引擎实例 / 工具调用）改了索引 → 自动重载，避免读旧快照
        try {
            std::error_code mec;
            auto mt = (int64_t)std::filesystem::last_write_time(std::filesystem::u8path(db), mec).time_since_epoch().count();
            if (!mec) {
                if (db_mtime != 0 && mt != db_mtime) dirty = true;
                db_mtime = mt;
            }
        } catch (...) { }
        if (dirty) {
            idx.clear();
            edges.clear();
            load_index(db, idx);
            load_edges(db, edges);
            // BM25 索引：正文来自真源
            std::vector<StoredEntry> ltm_entries;
            scan_ltm(root, ltm_entries);
            std::unordered_map<std::string, std::string> text_by_id;
            for (auto& e : ltm_entries) text_by_id[e.meta.id] = e.text;
            texts.clear();
            for (auto& r : idx)
                texts.push_back(text_by_id.count(r.meta.id) ? text_by_id[r.meta.id] : "");
            bm.build(texts);
            dirty = false;
        }
        return true;
    }
    void mark_dirty() { dirty = true; }
};

static std::string exe_dir() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string p = buf;
    auto pos = p.find_last_of("\\/");
    return pos == std::string::npos ? std::string(".") : p.substr(0, pos);
}

// UTF-8 安全摘要：按码点截断（不切断多字节字符）、控制字符替换为空格
static std::string safe_snippet(const std::string& s, size_t maxb) {
    std::string t;
    size_t i = 0;
    while (i < s.size() && t.size() < maxb) {
        unsigned char c = (unsigned char)s[i];
        size_t adv = 1;
        if (c >= 0xF0) adv = 4;
        else if (c >= 0xE0) adv = 3;
        else if (c >= 0xC0) adv = 2;
        if (c < 0x20 || c == 0x7F) { t += ' '; i += 1; continue; }
        if (i + adv > s.size() || t.size() + adv > maxb) break;
        t += s.substr(i, adv);
        i += adv;
    }
    return t;
}

int serve(const std::string& root, const std::string& db_path,
          int threads, int idle_janitor_sec) {
    ServeState S;
    S.root = root;
    S.db = db_path;
    S.exe_dir = exe_dir();
    S.models_dir = S.exe_dir + "/../models";
    S.threads = threads > 0 ? threads : adaptive_threads();

    int64_t last_activity = (int64_t)std::time(nullptr);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        json req;
        try { req = json::parse(line); }
        catch (...) { std::cout << json{{"error", "bad json"}}.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl; continue; }

        // 空闲窗口 janitor：长时间无请求时搭车跑一轮维护（遗忘+边衰减）
        int64_t now = (int64_t)std::time(nullptr);
        if (idle_janitor_sec > 0 && now - last_activity > idle_janitor_sec) {
            // 修复：模型可能尚未加载（首个请求即空闲窗口）——先确保加载再维护
            if (S.ensure_loaded()) {
                apply_forgetting(root, db_path, S.tok, S.emb, 0.6, 168.0);
                apply_decay(db_path, now, 30LL * 86400, 0.9f);
                S.mark_dirty();
            }
        }
        last_activity = now;

        std::string op = sval(req, "op", "");
        json resp;
        resp["op"] = op;
        std::string seq = sval(req, "seq", "");
        if (!seq.empty()) resp["seq"] = seq; // 请求匹配（daemon 客户端）

        if (op == "ping") {
            if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                resp["ok"] = true;
                resp["threads"] = S.threads;
                resp["cpu_load"] = cpu_load();
                resp["gpu"] = gpu_name();
                resp["provider"] = S.emb.provider;
                resp["dml_err"] = S.emb.dml_err;
            }
        } else if (op == "gpu") {
            resp["gpu"] = gpu_name();
            resp["cpu_load"] = cpu_load();
            resp["threads"] = S.threads;
        } else if (op == "quota") {
            auto q = quota_check(root);
            resp["used"] = q.used;
            resp["max"] = q.max;
            resp["over"] = q.over;
        } else if (op == "setthreads") {
            int n = ival(req, "n", -1);
            if (n >= 1 && n != S.threads) {
                S.threads = n;
                S.loaded = false; // 重建 session
                S.ensure_loaded();
            }
            resp["threads"] = S.threads;
        } else if (op == "query") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                std::string q = sval(req, "text", "");
                std::string domain = sval(req, "domain", "");
                int k = ival(req, "k", 5);
                if (k < 1) k = 1;
                if (k > 200) k = 200; // 参数钳制：防负值/超大值
                double ar = dval(req, "ar", 0.05), ai = dval(req, "ai", 0.2);
                double arel = dval(req, "arel", 1.0), tau = dval(req, "tau", 168.0);
                // 查询向量缓存（同一文本重复检索跳过 ONNX 推理）
                static thread_local std::vector<std::pair<std::string, std::vector<float>>> qcache;
                std::vector<float> qv;
                bool hit = false;
                for (auto& kv : qcache)
                    if (kv.first == q) { qv = kv.second; hit = true; break; }
                if (!hit) {
                    qv = S.emb.embed(S.tok.encode(q));
                    if (qcache.size() >= 32) qcache.clear();
                    qcache.push_back({q, qv});
                }
                // 域过滤
                std::vector<int> sub;
                for (size_t i = 0; i < S.idx.size(); i++)
                    if (domain.empty() || S.idx[i].meta.domain == domain) sub.push_back((int)i);
                int64_t now_ts = (int64_t)std::time(nullptr);
                std::vector<std::pair<int, double>> scored;
                for (int i : sub) {
                    // recency 真接入：由 last_read 距今小时数计算（修复恒为 1 的失效）
                    double age_h = (double)(now_ts - S.idx[i].meta.last_read) / 3600.0;
                    double rec = std::exp(-age_h / tau);
                    double s = ar * rec + ai * (double)S.idx[i].meta.importance
                             + arel * cosine(qv, S.idx[i].vec);
                    scored.push_back({i, s});
                }
                // 候选只需前 2k：partial_sort O(n log k) 代替全排序 O(n log n)
                size_t cand_n = (size_t)std::min(2 * k, (int)scored.size());
                if (cand_n < scored.size()) {
                    std::partial_sort(scored.begin(), scored.begin() + cand_n, scored.end(),
                                      [](auto& x, auto& y) { return x.second > y.second; });
                    scored.resize(cand_n);
                } else {
                    std::sort(scored.begin(), scored.end(),
                              [](auto& x, auto& y) { return x.second > y.second; });
                }
                // RRF 融合：语义余弦 + BM25 表面匹配（候选 = 2k，供 MMR 重排）
                std::vector<int> fused_top;
                {
                    std::vector<int> rank_cos;
                    for (auto& s : scored) rank_cos.push_back(s.first);
                    std::vector<int> rank_bm;
                    for (auto& [d, s] : S.bm.query(q))
                        if (domain.empty() || S.idx[d].meta.domain == domain) rank_bm.push_back(d);
                    fused_top = rrf_fuse(rank_cos, rank_bm,
                                         (size_t)std::min(2 * k, (int)scored.size()));
                }
                // MMR 多样性重排：融合候选 → k 条互不近似重复
                std::vector<std::vector<float>> vecs;
                for (auto& r : S.idx) vecs.push_back(r.vec);
                std::vector<int> final_top = mmr_rerank(qv, vecs, fused_top, k, 0.85);
                std::unordered_map<int, double> ga;
                for (auto& s : scored) ga[s.first] = s.second;
                json matches = json::array();
                int n_out = (int)final_top.size();
                for (int d : final_top) {
                    const auto& r = S.idx[d];
                    json m;
                    m["id"] = r.meta.id;
                    m["domain"] = r.meta.domain;
                    m["type"] = r.meta.type;
                    m["importance"] = r.meta.importance;
                    m["score"] = ga.count(d) ? ga[d] : 0.0;
                    m["cos"] = cosine(qv, r.vec);
                    // 正文摘要（修复：此前 query 不返回 text，导致注入/展示只有 id）
                    if ((size_t)d < S.texts.size() && !S.texts[d].empty()) {
                        std::string t = S.texts[d];
                        size_t p0 = t.find_first_not_of(" \t\r\n");
                        if (p0 != std::string::npos) t = t.substr(p0);
                        m["text"] = safe_snippet(t, 240);
                    }
                    matches.push_back(m);
                }
                resp["matches"] = matches;
                // 连读：PPR（HippoRAG 式个性化 PageRank）替代一跳传播
                if (n_out > 0) {
                    std::vector<std::string> ids;
                    for (auto& r : S.idx) ids.push_back(r.meta.id);
                    std::vector<std::pair<int, float>> seeds;
                    double s0 = ga.count(final_top[0]) ? ga[final_top[0]] : 1.0;
                    for (int d : final_top)
                        seeds.push_back({d, (float)((ga.count(d) ? ga[d] : 0.0) / s0)});
                    auto sp = ppr(ids, S.edges, seeds, 0.85, 10, 3);
                    json assoc = json::array();
                    for (auto& [ni, a] : sp) {
                        json m;
                        m["id"] = ids[ni];
                        m["act"] = a;
                        assoc.push_back(m);
                    }
                    resp["assoc"] = assoc;
                }
            }
        } else if (op == "write") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                std::string wtext = sval(req, "text", "");
                size_t p0 = wtext.find_first_not_of(" \t\r\n");
                float wimp = (float)dval(req, "importance", 0.5);
                if (p0 == std::string::npos) resp["error"] = "empty text";   // 拒绝空正文
                else if (wtext.size() > 20000) resp["error"] = "text too long"; // 保护：单条上限 20KB
                else {
                    if (wimp < 0) wimp = 0;                                   // 钳制重要性到 [0,1]
                    if (wimp > 1) wimp = 1;
                    int r = upsert_ltm(root, db_path,
                                       sval(req, "id", ""), sval(req, "domain", "global"),
                                       sval(req, "type", "fact"), wimp,
                                       llval(req, "ttl", 0LL), wtext,
                                       S.tok, S.emb);
                    S.mark_dirty();
                    resp["result"] = r; // 1=新建 2=合并 3=同id跳过
                    resp["ok"] = true;
                }
            }
        } else if (op == "stm") {
            std::string text = sval(req, "text", "");
            float imp = estimate_importance(text);
            // force：自动记忆链路用——用户消息即使低分也入队（寒暄仍拒绝）
            bool force = bval(req, "force", false);
            bool accepted = imp >= 1.0f || (force && imp > -1.0f);
            if (!accepted) resp["accepted"] = false;
            else {
                bool ok = stm_append(root, sval(req, "domain", "global"),
                                      sval(req, "session", "default"), text, imp);
                resp["accepted"] = ok;
            }
            resp["imp"] = imp;
        } else if (op == "consolidate") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                int n = consolidate_stm(root, db_path, sval(req, "domain", "global"),
                                        sval(req, "session", "default"), S.tok, S.emb);
                S.mark_dirty();
                resp["made"] = n;
            }
        } else if (op == "forget") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                auto st = apply_forgetting(root, db_path, S.tok, S.emb,
                                           dval(req, "theta", 0.6), dval(req, "tau_h", 168.0));
                S.mark_dirty();
                resp["compressed"] = st.compressed;
                resp["archived"] = st.archived;
                resp["exempt"] = st.exempt;
            }
        } else if (op == "revive") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                auto st = revive_check(root, db_path, sval(req, "text", ""), S.tok, S.emb);
                S.mark_dirty();
                resp["revived"] = st.revived;
                resp["low_hits"] = st.low_hits;
            }
        } else if (op == "sweep") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                int n = sweep_temp(root, db_path, S.tok, S.emb);
                S.mark_dirty();
                resp["archived"] = n;
            }
        } else if (op == "ttlclean") {
            resp["deleted"] = ttl_janitor(root, ival(req, "days", 180));
        } else if (op == "pendexpire") {
            resp["expired"] = pend_expire(root, ival(req, "days", 14));
        } else if (op == "pendadd") {
            std::string ptext = sval(req, "text", "");
            size_t p0 = ptext.find_first_not_of(" \t\r\n");
            float pimp = (float)dval(req, "importance", 0.5);
            if (p0 == std::string::npos) resp["error"] = "empty text";
            else {
                if (pimp < 0) pimp = 0;
                if (pimp > 1) pimp = 1;
                bool ok = pend_add(root, sval(req, "id", ""), sval(req, "domain", "global"),
                                   sval(req, "type", "fact"), pimp, ptext);
                resp["ok"] = ok;
            }
        } else if (op == "pendconfirm") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                bool ok = pend_confirm(root, db_path, sval(req, "id", ""), S.tok, S.emb);
                S.mark_dirty();
                resp["ok"] = ok;
            }
        } else if (op == "importmd") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                auto st = import_md(root, db_path, sval(req, "file", ""),
                                    sval(req, "domain", "global"),
                                    sval(req, "type", "fact"),
                                    fval(req, "importance", 0.6f),
                                    bval(req, "dryrun", false), S.tok, S.emb);
                S.mark_dirty();
                resp["entries"] = st.entries;
                resp["imported"] = st.imported;
                resp["merged"] = st.merged;
                resp["failed"] = st.failed;
                resp["dryrun"] = st.dryrun;
            }
        } else if (op == "cluster") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                int n = apply_clusters(root, db_path, S.tok, S.emb);
                S.mark_dirty();
                resp["moved"] = n;
            }
        } else if (op == "touch") {
            bool ok = touch_memory(root, sval(req, "id", ""));
            resp["ok"] = ok;
            S.mark_dirty();
        } else if (op == "graphstats") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                resp["nodes"] = (int)S.idx.size();
                resp["edges"] = (int)S.edges.size();
            }
        } else if (op == "distill") {
            // L3 蒸馏（参考 dsh-prime-memory / light-memory）：规则/用户类 + 高读取事实
            // → 聚合为一条「公约·画像」条目（id=convention, imp 0.95），检索天然高分注入。
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                std::vector<const IndexRow*> picks;
                for (auto& r : S.idx) {
                    const auto& m = r.meta;
                    if (m.id == "convention") continue;
                    if (m.type == "rule" || m.type == "user" || m.reads >= 2) picks.push_back(&r);
                }
                std::sort(picks.begin(), picks.end(), [](const IndexRow* a, const IndexRow* b) {
                    double sa = a->meta.importance + a->meta.reads * 0.05;
                    double sb = b->meta.importance + b->meta.reads * 0.05;
                    return sa > sb;
                });
                std::string body;
                int cnt = 0;
                for (auto* p : picks) {
                    size_t pi = (size_t)(p - &S.idx[0]);
                    std::string text = (pi < S.texts.size() && !S.texts[pi].empty())
                                       ? S.texts[pi] : p->meta.id;
                    std::string line = "- [" + p->meta.domain + "] " + text.substr(0, 70);
                    if (body.size() + line.size() > 1500) break;
                    body += line + "\n";
                    cnt++;
                }
                std::string txt = "【公约·画像】核心约定与长期事实（自动蒸馏，共 "
                                + std::to_string(cnt) + " 条）：\n" + body;
                // 现有 convention 条目
                const IndexRow* convRow = nullptr;
                for (auto& r : S.idx) if (r.meta.id == "convention") convRow = &r;
                std::string oldText;
                if (convRow) {
                    size_t ci = (size_t)(convRow - &S.idx[0]);
                    if (ci < S.texts.size()) oldText = S.texts[ci];
                }
                if (oldText != txt) {
                    int64_t now2 = (int64_t)std::time(nullptr);
                    if (convRow) {
                        Meta m = convRow->meta;
                        m.last_read = now2;
                        m.reads++;
                        write_memory(root, m, txt);
                        event_log(db_path, "convention", "superseded", "distilled update cnt=" + std::to_string(cnt));
                    } else {
                        Meta m;
                        m.id = "convention";
                        m.domain = "global";
                        m.type = "rule";
                        m.cluster = "";
                        m.state = "ltm";
                        m.importance = 0.95f;
                        m.created = now2;
                        m.last_read = now2;
                        write_memory(root, m, txt);
                        event_log(db_path, "convention", "created", "distilled create cnt=" + std::to_string(cnt));
                    }
                    // 增量索引（O(1)）
                    {
                        Meta cm;
                        std::vector<StoredEntry> all;
                        scan_ltm(root, all);
                        for (auto& e : all) if (e.meta.id == "convention") cm = e.meta;
                        IndexRow nr;
                        nr.meta = cm;
                        nr.path = ltm_dir(root, cm) + "/convention.md";
                        nr.vec = S.emb.embed(S.tok.encode(txt));
                        index_put(db_path, nr);
                    }
                    S.mark_dirty();
                    resp["updated"] = true;
                } else {
                    resp["updated"] = false;
                }
                resp["count"] = cnt;
            }
        } else if (op == "backfill") {
            // 事件回填：为尚无轨迹的记忆补一条 created（用记忆真实创建时间）
            std::vector<StoredEntry> entries;
            scan_ltm(root, entries);
            int n = 0;
            for (auto& e : entries) {
                if (!has_events(db_path, e.meta.id)) {
                    event_log_at(db_path, e.meta.id, "created",
                                 e.meta.domain + "/" + e.meta.type + " (backfill)",
                                 e.meta.created);
                    n++;
                }
            }
            resp["backfilled"] = n;
        } else if (op == "purge_backfill") {
            Database d;
            d.open(db_path);
            d.exec("DELETE FROM events WHERE detail LIKE '%(backfill)%';");
            resp["deleted"] = d.changes();
            d.close();
        } else if (op == "get") {
            // 读取单条记忆全文与元数据（面板编辑/审计用）
            std::string id = sval(req, "id", "");
            if (id.empty()) resp["error"] = "id required";
            else if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                int found = -1;
                for (size_t i = 0; i < S.idx.size(); i++)
                    if (S.idx[i].meta.id == id) { found = (int)i; break; }
                if (found < 0) resp["error"] = "not found";
                else {
                    const auto& r = S.idx[found];
                    resp["id"] = r.meta.id;
                    resp["domain"] = r.meta.domain;
                    resp["type"] = r.meta.type;
                    resp["cluster"] = r.meta.cluster;
                    resp["importance"] = r.meta.importance;
                    resp["reads"] = r.meta.reads;
                    resp["level"] = r.meta.level;
                    resp["state"] = r.meta.state;
                    resp["created"] = r.meta.created;
                    resp["last_read"] = r.meta.last_read;
                    resp["text"] = (size_t)found < S.texts.size() ? S.texts[found] : "";
                }
            }
        } else if (op == "versions") {
            // 最近变更版本（正文快照，供面板展示与一键恢复）
            std::string id = sval(req, "id", "");
            int limit = ival(req, "limit", 3);
            if (limit < 1) limit = 1;
            if (limit > 10) limit = 10;
            if (!valid_name(id)) resp["error"] = "invalid id";
            else {
                json arr = json::array();
                try {
                    std::string dir = root + "/meta/versions/" + id;
                    if (std::filesystem::exists(std::filesystem::u8path(dir))) {
                        std::vector<std::pair<std::string, std::string>> all;
                        for (auto& de : std::filesystem::directory_iterator(std::filesystem::u8path(dir))) {
                            if (!de.is_regular_file()) continue;
                            std::string fn = de.path().filename().string();
                            // 只取正文快照（.md），跳过 .meta.json 旁车
                            if (fn.size() < 4 || fn.compare(fn.size() - 3, 3, ".md") != 0) continue;
                            all.push_back({fn, de.path().string()});
                        }
                        std::sort(all.begin(), all.end());
                        std::reverse(all.begin(), all.end()); // 新→旧
                        for (auto& [name, path] : all) {
                            if ((int)arr.size() >= limit) break;
                            std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
                            std::stringstream ss;
                            ss << f.rdbuf();
                            std::string body = ss.str();
                            json v;
                            size_t dot = name.find('.');
                            v["ts"] = (dot == std::string::npos) ? name : name.substr(0, dot);
                            v["len"] = (int)body.size();
                            std::string prev = body;
                            size_t p0 = prev.find_first_not_of(" \t\r\n");
                            if (p0 != std::string::npos) prev = prev.substr(p0);
                            v["preview"] = safe_snippet(prev, 80);
                            v["text"] = body;
                            arr.push_back(v);
                        }
                    }
                } catch (...) { }
                resp["versions"] = arr;
            }
        } else if (op == "restore") {
            // 恢复到指定版本（ts 来自 versions 列表）
            std::string id = sval(req, "id", "");
            std::string ts = sval(req, "ts", "");
            if (!valid_name(id) || ts.empty()) resp["error"] = "id/ts required";
            else if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                std::string path = root + "/meta/versions/" + id + "/" + ts + ".md";
                std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
                if (!f) resp["error"] = "version not found";
                else {
                    std::stringstream ss;
                    ss << f.rdbuf();
                    std::string oldText = ss.str();
                    int found = -1;
                    for (size_t i = 0; i < S.idx.size(); i++)
                        if (S.idx[i].meta.id == id) { found = (int)i; break; }
                    if (found >= 0) {
                        // 恢复前先给当前版本留档（可再恢复）
                        size_t ci = (size_t)found;
                        if (ci < S.texts.size()) save_version(root, S.idx[found].meta, S.texts[ci]);
                        Meta m = S.idx[found].meta;
                        m.last_read = (int64_t)std::time(nullptr);
                        if (!write_memory(root, m, oldText)) resp["error"] = "write failed";
                        else {
                            event_log(db_path, id, "restored",
                                      "restored version " + ts + " len=" + std::to_string(oldText.size()));
                            IndexRow nr;
                            nr.meta = m;
                            nr.path = ltm_dir(root, m) + "/" + m.id + ".md";
                            nr.vec = S.emb.embed(S.tok.encode(oldText));
                            index_put(db_path, nr);
                            S.mark_dirty();
                            resp["restored"] = id;
                        }
                    } else {
                        // 条目已被删除：用快照元数据「复活」为原 id（撤销删除）
                        Meta m;
                        m.id = id;
                        m.domain = "global";
                        m.type = "fact";
                        m.cluster = "global";
                        m.state = "ltm";
                        m.importance = 0.5f;
                        m.created = (int64_t)std::time(nullptr);
                        m.last_read = m.created;
                        m.reads = 0;
                        m.level = 0;
                        // 读取旁车元数据（若有）
                        std::string mp = root + "/meta/versions/" + id + "/" + ts + ".meta.json";
                        std::ifstream mf(std::filesystem::u8path(mp), std::ios::binary);
                        if (mf) {
                            try {
                                json mj = json::parse(std::string((std::istreambuf_iterator<char>(mf)),
                                                                  std::istreambuf_iterator<char>()));
                                m.domain = sval(mj, "domain", "global");
                                m.type = sval(mj, "type", "fact");
                                m.cluster = sval(mj, "cluster", "global");
                                m.importance = (float)dval(mj, "importance", 0.5);
                            } catch (...) { }
                        }
                        if (!write_memory(root, m, oldText)) resp["error"] = "write failed";
                        else {
                            event_log(db_path, id, "restored",
                                      "undeleted from version " + ts);
                            IndexRow nr;
                            nr.meta = m;
                            nr.path = ltm_dir(root, m) + "/" + m.id + ".md";
                            nr.vec = S.emb.embed(S.tok.encode(oldText));
                            index_put(db_path, nr);
                            S.mark_dirty();
                            resp["restored"] = id;
                            resp["undeleted"] = true;
                        }
                    }
                }
            }
        } else if (op == "correct") {
            // 手动修正记忆正文（可审计：事件 corrected）
            std::string id = sval(req, "id", "");
            std::string text = sval(req, "text", "");
            if (id.empty() || text.empty()) resp["error"] = "id/text required";
            else if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                int found = -1;
                for (size_t i = 0; i < S.idx.size(); i++)
                    if (S.idx[i].meta.id == id) { found = (int)i; break; }
                if (found < 0) resp["error"] = "not found";
                else {
                    Meta m = S.idx[found].meta;
                    m.last_read = (int64_t)std::time(nullptr);
                    // 改动前留一份旧版本（最近 3 份可恢复）
                    if ((size_t)found < S.texts.size()) save_version(root, m, S.texts[found]);
                    write_memory(root, m, text);
                    event_log(db_path, id, "corrected", "manual edit len=" + std::to_string(text.size()));
                    {
                        IndexRow nr;
                        nr.meta = m;
                        nr.path = ltm_dir(root, m) + "/" + m.id + ".md";
                        nr.vec = S.emb.embed(S.tok.encode(text));
                        index_put(db_path, nr);
                    }
                    S.mark_dirty();
                    resp["corrected"] = id;
                }
            }
        } else if (op == "delete") {
            // 手动删除记忆（可审计：事件 deleted；文件与索引同步移除）
            std::string id = sval(req, "id", "");
            if (id.empty()) resp["error"] = "id required";
            else if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                int found = -1;
                for (size_t i = 0; i < S.idx.size(); i++)
                    if (S.idx[i].meta.id == id) { found = (int)i; break; }
                if (found < 0) resp["error"] = "not found";
                else {
                    std::error_code ec;
                    // 删除前留一份正文+元数据（支持删除后复活为原 id）
                    if ((size_t)found < S.texts.size())
                        save_version(root, S.idx[found].meta, S.texts[found]);
                    std::filesystem::remove(S.idx[found].path, ec);
                    event_log(db_path, id, "deleted", "manual delete: " + S.idx[found].path);
                    index_remove(db_path, id);
                    S.mark_dirty();
                    resp["deleted"] = id;
                }
            }
        } else if (op == "pin") {
            // 手动调整重要性（干预概率检索的权重；可审计：事件 pinned）
            std::string id = sval(req, "id", "");
            float importance = (float)dval(req, "importance", 0.9);
            if (importance < 0) importance = 0;
            if (importance > 1) importance = 1;
            if (id.empty()) resp["error"] = "id required";
            else if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                int found = -1;
                for (size_t i = 0; i < S.idx.size(); i++)
                    if (S.idx[i].meta.id == id) { found = (int)i; break; }
                if (found < 0) resp["error"] = "not found";
                else {
                    StoredEntry se;
                    std::vector<StoredEntry> all;
                    scan_ltm(root, all);
                    for (auto& e : all) if (e.meta.id == id) se = e;
                    Meta m = se.meta;
                    m.importance = importance;
                    m.last_read = (int64_t)std::time(nullptr);
                    write_memory(root, m, se.text);
                    event_log(db_path, id, "pinned",
                              "importance=" + std::to_string(importance));
                    {
                        IndexRow nr;
                        nr.meta = m;
                        nr.path = S.idx[found].path;
                        nr.vec = S.idx[found].vec;
                        index_put(db_path, nr);
                    }
                    S.mark_dirty();
                    resp["pinned"] = id;
                    resp["importance"] = importance;
                }
            }
        } else if (op == "index") {
            // 渐进式披露：返回「记忆目录」——总计/域/类型统计 + 类别列表（代表标题），
            // 只给骨架不给正文，模型按需用 query/mem_read 展开细节。
            if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                resp["total"] = S.idx.size();
                std::map<std::string, int> domains, types;
                for (auto& r : S.idx) { domains[r.meta.domain]++; types[r.meta.type]++; }
                json jd = json::object();
                for (auto& kv : domains) jd[kv.first] = kv.second;
                json jt = json::object();
                for (auto& kv : types) jt[kv.first] = kv.second;
                resp["domains"] = jd;
                resp["types"] = jt;
                // 类别（簇）骨架：≥2 成员才列，名称取簇内 importance 最高条目的正文摘要
                std::map<std::string, std::vector<size_t>> cl;
                for (size_t i = 0; i < S.idx.size(); i++) {
                    std::string c = S.idx[i].meta.cluster;
                    if (c.empty()) c = "未分类";
                    cl[c].push_back(i);
                }
                std::vector<json> cats;
                for (auto& kv : cl) {
                    if (kv.second.size() < 2) continue;
                    size_t rep = kv.second[0];
                    float best = -1;
                    for (auto i : kv.second)
                        if (S.idx[i].meta.importance > best) { best = S.idx[i].meta.importance; rep = i; }
                    json c;
                    c["key"] = kv.first;
                    c["n"] = (int)kv.second.size();
                    std::string repText = rep < S.texts.size() ? S.texts[rep] : "";
                    size_t p0 = repText.find_first_not_of(" \t\r\n");
                    if (p0 != std::string::npos) repText = repText.substr(p0);
                    c["title"] = safe_snippet(repText, 40);
                    c["domain"] = S.idx[rep].meta.domain;
                    cats.push_back(c);
                }
                std::sort(cats.begin(), cats.end(), [](const json& a, const json& b) {
                    return a["n"].get<int>() > b["n"].get<int>();
                });
                json out = json::array();
                for (size_t i = 0; i < cats.size() && i < 20; i++) out.push_back(cats[i]);
                resp["categories"] = out;
                resp["singletons"] = (int)cl.size() - (int)cats.size();
            }
        } else if (op == "dedupe") {
            // 记忆库优化：近重复条目合并（union-find 分组，保留高价值条目，其余删除并留痕）
            // dryrun=true 只报告候选，不修改任何文件。
            float thr = (float)dval(req, "threshold", 0.92);
            bool dryrun = bval(req, "dryrun", false);
            if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                int n = (int)S.idx.size();
                std::vector<int> parent(n);
                for (int i = 0; i < n; i++) parent[i] = i;
                std::function<int(int)> find = [&](int x) {
                    while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
                    return x;
                };
                auto unite = [&](int a, int b) {
                    a = find(a); b = find(b);
                    if (a != b) parent[a] = b;
                };
                // 同域内两两比较（跨域不合并，避免误伤）
                for (int i = 0; i < n; i++) {
                    for (int j = i + 1; j < n; j++) {
                        if (S.idx[i].meta.domain != S.idx[j].meta.domain) continue;
                        if ((int)find(i) == (int)find(j)) continue;
                        if (cosine(S.idx[i].vec, S.idx[j].vec) >= thr) unite(i, j);
                    }
                }
                std::map<int, std::vector<int>> groups;
                for (int i = 0; i < n; i++) groups[find(i)].push_back(i);
                json cands = json::array();
                int merged = 0, removed = 0;
                for (auto& kv : groups) {
                    if (kv.second.size() < 2) continue;
                    // 保留：importance + reads 加权最高者
                    int keep = kv.second[0];
                    auto score = [&](int i) {
                        return (double)S.idx[i].meta.importance + 0.01 * S.idx[i].meta.reads;
                    };
                    for (int i : kv.second) if (score(i) > score(keep)) keep = i;
                    for (int i : kv.second) {
                        if (i == keep) continue;
                        json c;
                        c["drop"] = S.idx[i].meta.id;
                        c["keep"] = S.idx[keep].meta.id;
                        c["sim"] = cosine(S.idx[i].vec, S.idx[keep].vec);
                        cands.push_back(c);
                        if (!dryrun) {
                            std::error_code ec2;
                            std::filesystem::remove(S.idx[i].path, ec2);
                            event_log(db_path, S.idx[i].meta.id, "merged",
                                      "dedupe into " + S.idx[keep].meta.id
                                      + " sim=" + std::to_string(c["sim"].get<double>()));
                            index_remove(db_path, S.idx[i].meta.id);
                            removed++;
                        }
                        merged++;
                    }
                }
                if (!dryrun && removed > 0) {
                    rebuild_from_disk(root, db_path, S.tok, S.emb);
                    S.mark_dirty();
                }
                resp["pairs"] = merged;
                resp["removed"] = removed;
                resp["dryrun"] = dryrun;
                resp["candidates"] = cands;
            }
        } else if (op == "export") {
            // 生态互操作：全量导出（JSON Lines，含元数据与事件轨迹），可备份/迁移/同步
            std::string format = sval(req, "format", "jsonl");
            std::string out = sval(req, "out", "");
            if (out.empty()) {
                std::error_code ec;
                std::filesystem::create_directories(root + "/exports", ec);
                out = root + "/exports/shiguan-export-" + std::to_string((int64_t)std::time(nullptr)) +
                      (format == "md" ? ".md" : ".jsonl");
            }
            std::vector<StoredEntry> entries;
            scan_ltm(root, entries);
            std::ofstream of(out, std::ios::binary);
            if (!of) resp["error"] = "open failed: " + out;
            else {
                int n = 0;
                if (format == "md") {
                    of << "# 史官记忆导出\n\n> 共 " << entries.size() << " 条；格式：Markdown（可读/可迁移）\n\n";
                    for (auto& e : entries) {
                        of << "## [" << e.meta.id << "] " << e.meta.domain << "/" << e.meta.type
                           << " (importance=" << e.meta.importance << ", reads=" << e.meta.reads
                           << ", level=" << e.meta.level << ")\n\n" << e.text << "\n\n---\n\n";
                        n++;
                    }
                } else {
                    for (auto& e : entries) {
                        json j;
                        j["id"] = e.meta.id;
                        j["domain"] = e.meta.domain;
                        j["type"] = e.meta.type;
                        j["cluster"] = e.meta.cluster;
                        j["state"] = e.meta.state;
                        j["importance"] = e.meta.importance;
                        j["created"] = e.meta.created;
                        j["last_read"] = e.meta.last_read;
                        j["reads"] = e.meta.reads;
                        j["level"] = e.meta.level;
                        j["text"] = e.text;
                        // 容错：非法 UTF-8 字节替换而非抛异常（历史导入可能含异常字节）
                        of << j.dump(-1, ' ', false, json::error_handler_t::replace) << "\n";
                        n++;
                    }
                }
                of.close();
                resp["exported"] = n;
                resp["format"] = format;
                resp["path"] = out;
            }
        } else if (op == "importjson") {
            // 从导出 JSONL 导入（按 id 幂等；已存在则跳过，内容不同走 supersede 合并）
            std::string in = sval(req, "file", "");
            if (in.empty()) resp["error"] = "file required";
            else if (!S.ensure_loaded()) resp["error"] = "load failed";
            else {
                std::ifstream inf(in, std::ios::binary);
                if (!inf) resp["error"] = "open failed: " + in;
                else {
                    int imported = 0, skipped = 0, merged = 0, failed = 0, total = 0;
                    std::string line;
                    while (std::getline(inf, line)) {
                        if (line.empty()) continue;
                        total++;
                        try {
                            json j = json::parse(line);
                            std::string id = j.value("id", "");
                            std::string text = j.value("text", "");
                            std::string domain = j.value("domain", "global");
                            std::string type = j.value("type", "fact");
                            float imp = (float)j.value("importance", 0.5);
                            int reads = j.value("reads", 0);
                            if (id.empty() || text.empty()) { failed++; continue; }
                            // 已存在则跳过
                            bool exists = false;
                            for (auto& r : S.idx) if (r.meta.id == id) { exists = true; break; }
                            if (exists) { skipped++; continue; }
                            int r = upsert_ltm(root, db_path, id, domain, type, imp, reads, text,
                                               S.tok, S.emb);
                            if (r == 1) imported++;
                            else if (r == 2) merged++;
                            else failed++;
                        } catch (...) { failed++; }
                    }
                    if (imported + merged > 0) {
                        rebuild_from_disk(root, db_path, S.tok, S.emb);
                        S.mark_dirty();
                    }
                    resp["imported"] = imported;
                    resp["skipped"] = skipped;
                    resp["merged"] = merged;
                    resp["failed"] = failed;
                    resp["total"] = total;
                }
            }
        } else if (op == "list") {
            if (!S.ensure_loaded()) { resp["error"] = "load failed"; }
            else {
                json arr = json::array();
                for (size_t i = 0; i < S.idx.size(); i++) {
                    const auto& r = S.idx[i];
                    json m;
                    m["id"] = r.meta.id;
                    m["domain"] = r.meta.domain;
                    m["type"] = r.meta.type;
                    m["cluster"] = r.meta.cluster;
                    m["importance"] = r.meta.importance;
                    m["reads"] = r.meta.reads;
                    m["level"] = r.meta.level;
                    m["state"] = r.meta.state;
                    m["created"] = r.meta.created;
                    m["last_read"] = r.meta.last_read;
                    if (i < S.texts.size() && !S.texts[i].empty())
                        m["text"] = safe_snippet(S.texts[i], 80);
                    arr.push_back(m);
                }
                resp["entries"] = arr;
            }
        } else if (op == "history") {
            // 记忆变更轨迹：mem_id 为空=全量
            std::vector<MemEvent> evs;
            load_events(db_path, sval(req, "id", ""), ival(req, "limit", 200), evs);
            json arr = json::array();
            for (auto& e : evs) {
                json m;
                m["ts"] = e.ts;
                m["id"] = e.id;
                m["type"] = e.type;
                m["detail"] = e.detail;
                arr.push_back(m);
            }
            resp["events"] = arr;
        } else if (op == "shutdown") {
            resp["ok"] = true;
            std::cout << resp.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
            break;
        } else {
            resp["error"] = "unknown op";
        }
        std::cout << resp.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
    }
    return 0;
}

}
