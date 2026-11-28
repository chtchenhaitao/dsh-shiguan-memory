#include "tokenizer.h"
#include "embedder.h"
#include "memory.h"
#include "retrieve.h"
#include "store.h"
#include "db.h"
#include "migrate.h"
#include "graph.h"
#include "lifecycle.h"
#include "forget.h"
#include "revive.h"
#include "cluster.h"
#include "server.h"
#include "bm25.h"
#define NOMINMAX
#include <windows.h>
#include <iostream>
#include <fstream>
#include <string>
#include <thread>
#include <chrono>
#include <ctime>
#include <algorithm>
#include <unordered_map>
#include "../third_party/nlohmann/json.hpp"

using namespace shiguan;
using json = nlohmann::json;

static const std::string DEF_ROOT = "D:\\deep_seek_Memory";
static const std::string DEF_DB = "D:\\deep_seek_Memory\\meta\\index.db";

static int default_threads() {
    return std::max(1, (int)std::thread::hardware_concurrency() / 2);
}

// ---------------- bench（阶段1：内存基线，权重参数化） ----------------
static int cmd_bench(int argc, char** argv) {
    std::string mem_path = argc > 2 ? argv[2] : "data/memories.jsonl";
    std::string q_path = argc > 3 ? argv[3] : "data/queries.json";
    int threads = argc > 4 ? atoi(argv[4]) : default_threads();
    double ar = argc > 5 ? atof(argv[5]) : 0.05;
    double ai = argc > 6 ? atof(argv[6]) : 0.2;
    double arel = argc > 7 ? atof(argv[7]) : 1.0;
    double tau = argc > 8 ? atof(argv[8]) : 168.0;
    int K = argc > 9 ? atoi(argv[9]) : 5;

    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) { std::cerr << "[fail] tokenizer\n"; return 2; }
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", threads)) {
        std::cerr << "[fail] embedder\n"; return 3;
    }
    std::vector<MemoryEntry> mems;
    if (!load_memories(mem_path, mems)) { std::cerr << "[fail] memories\n"; return 4; }
    for (auto& m : mems) m.vec = emb.embed(tok.encode(m.text));

    std::ifstream f(q_path);
    json qs; f >> qs;

    int hit_q = 0; double mrr = 0.0; int total = 0;
    std::vector<std::string> misses;
    for (auto& qj : qs) {
        std::string q = qj.value("q", "");
        std::vector<std::string> expect;
        if (qj.contains("expect"))
            for (auto& e : qj["expect"]) expect.push_back(e.get<std::string>());
        total++;
        auto qv = emb.embed(tok.encode(q));
        auto scored = score_all(qv, mems, ar, ai, arel, tau);
        auto top = topk(scored, K);
        bool hit = false; double best = 0.0;
        for (size_t r = 0; r < top.size(); r++)
            for (auto& e : expect)
                if (e == mems[top[r]].id) { hit = true; best = std::max(best, 1.0 / (r + 1.0)); }
        if (hit) { hit_q++; mrr += best; }
        else {
            std::string line = "MISS [" + q + "] top" + std::to_string(K) + ":";
            for (auto idx : top) line += " " + mems[idx].id;
            misses.push_back(line);
        }
    }
    std::cout << "queries=" << total << " recall@" << K << "=" << (double)hit_q / total
              << " MRR=" << (mrr / total) << "\n";
    for (auto& s : misses) std::cout << s << "\n";
    return 0;
}

// ---------------- import（迁移流水线 v1） ----------------
static int cmd_import(int argc, char** argv) {
    std::string jsonl = argc > 2 ? argv[2] : "data/memories.jsonl";
    std::string root = argc > 3 ? argv[3] : DEF_ROOT;
    std::string db = argc > 4 ? argv[4] : root + "\\meta\\index.db";
    int threads = argc > 5 ? atoi(argv[5]) : default_threads();
    double dup = argc > 6 ? atof(argv[6]) : 0.9;

    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) { std::cerr << "[fail] tokenizer\n"; return 2; }
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", threads)) {
        std::cerr << "[fail] embedder\n"; return 3;
    }
    auto st = migrate_jsonl(root, db, jsonl, tok, emb, dup);
    std::cout << "imported=" << st.imported << " merged=" << st.merged
              << " failed=" << st.failed << "\n";
    return 0;
}

// ---------------- rebuild（真源 → 重建索引） ----------------
static int cmd_rebuild(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    std::string db = argc > 3 ? argv[3] : root + "\\meta\\index.db";
    int threads = argc > 4 ? atoi(argv[4]) : default_threads();

    std::vector<StoredEntry> entries;
    scan_ltm(root, entries);
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) { std::cerr << "[fail] tokenizer\n"; return 2; }
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", threads)) {
        std::cerr << "[fail] embedder\n"; return 3;
    }
    std::vector<std::vector<float>> vecs;
    for (auto& e : entries) vecs.push_back(emb.embed(tok.encode(e.text)));
    if (!rebuild_index(db, entries, vecs)) { std::cerr << "[fail] rebuild\n"; return 4; }
    std::cout << "rebuilt entries=" << entries.size() << "\n";
    return 0;
}

// ---------------- verify（对真源库跑回归，迁移质量检查） ----------------
static int cmd_verify(int argc, char** argv) {
    std::string q_path = argc > 2 ? argv[2] : "data/queries.json";
    std::string root = argc > 3 ? argv[3] : DEF_ROOT;
    std::string db = argc > 4 ? argv[4] : root + "\\meta\\index.db";
    int threads = argc > 5 ? atoi(argv[5]) : default_threads();
    double ar = argc > 6 ? atof(argv[6]) : 0.05;
    double ai = argc > 7 ? atof(argv[7]) : 0.2;
    double arel = argc > 8 ? atof(argv[8]) : 1.0;
    double tau = argc > 9 ? atof(argv[9]) : 168.0;
    int K = argc > 10 ? atoi(argv[10]) : 5;
    bool use_fusion = !(argc > 11 && atoi(argv[11]) == 0); // 0=关闭 RRF 融合
    double mmr_lambda = argc > 12 ? atof(argv[12]) : 0.7;  // MMR 相关性权重
    double ppr_alpha = argc > 13 ? atof(argv[13]) : 0.85;  // PPR 重启概率

    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) { std::cerr << "[fail] tokenizer\n"; return 2; }
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", threads)) {
        std::cerr << "[fail] embedder\n"; return 3;
    }
    std::vector<IndexRow> idx;
    if (!load_index(db, idx)) { std::cerr << "[fail] index load\n"; return 4; }
    std::vector<Edge> edges;
    load_edges(db, edges);

    // BM25 索引：正文来自真源
    std::vector<StoredEntry> ltm_entries;
    scan_ltm(root, ltm_entries);
    std::unordered_map<std::string, std::string> text_by_id;
    for (auto& e : ltm_entries) text_by_id[e.meta.id] = e.text;
    std::vector<std::string> texts;
    for (auto& r : idx) texts.push_back(text_by_id.count(r.meta.id) ? text_by_id[r.meta.id] : "");
    Bm25Index bm;
    bm.build(texts);

    std::vector<MemoryEntry> mems;
    std::vector<std::string> ids;
    int64_t now_ts = (int64_t)std::time(nullptr);
    for (auto& r : idx) {
        MemoryEntry m;
        m.id = r.meta.id;
        m.domain = r.meta.domain;
        m.type = r.meta.type;
        m.importance = r.meta.importance;
        m.text = ""; // 正文不需要（打分只用向量）
        m.vec = r.vec;
        // recency 真接入：last_read 距今小时数
        m.age_hours = std::max(0.0, (double)(now_ts - r.meta.last_read) / 3600.0);
        mems.push_back(std::move(m));
        ids.push_back(r.meta.id);
    }

    std::ifstream f(q_path);
    json qs;
    try { f >> qs; }
    catch (const std::exception& e) {
        std::cerr << "[fail] queries.json parse: " << e.what() << "\n";
        return 5;
    }
    int hit_q = 0; double mrr = 0.0; int total = 0;
    int assoc_total = 0, assoc_hit = 0;
    std::vector<std::string> misses, assoc_misses;
    for (auto& qj : qs) {
        std::string q = qj.value("q", "");
        std::vector<std::string> expect;
        if (qj.contains("expect"))
            for (auto& e : qj["expect"]) expect.push_back(e.get<std::string>());
        // assoc 兼容字符串与数组两种写法（数组取全部为期望集合）
        std::vector<std::string> assoc_wants;
        if (qj.contains("assoc")) {
            const auto& av = qj["assoc"];
            if (av.is_array()) {
                for (auto& e : av) if (e.is_string()) assoc_wants.push_back(e.get<std::string>());
            } else if (av.is_string()) {
                assoc_wants.push_back(av.get<std::string>());
            }
        }
        total++;
        auto qv = emb.embed(tok.encode(q));
        auto scored = score_all(qv, mems, ar, ai, arel, tau);
        std::vector<size_t> top;
        if (use_fusion) {
            std::vector<int> rank_cos;
            for (auto& s : scored) rank_cos.push_back((int)s.idx);
            std::vector<int> rank_bm;
            for (auto& [d, s] : bm.query(q)) rank_bm.push_back(d);
            auto fused = rrf_fuse(rank_cos, rank_bm, (size_t)std::min(2 * K, (int)scored.size()));
            // MMR 多样性重排
            std::vector<std::vector<float>> vecs;
            for (auto& m : mems) vecs.push_back(m.vec);
            auto final_top = mmr_rerank(qv, vecs, fused, K, mmr_lambda);
            top.assign(final_top.begin(), final_top.end());
        } else {
            top = topk(scored, K);
        }
        std::unordered_map<int, double> ga;
        for (auto& s : scored) ga[(int)s.idx] = s.score;
        bool hit = false; double best = 0.0;
        for (size_t r = 0; r < top.size(); r++)
            for (auto& e : expect)
                if (e == mems[top[r]].id) { hit = true; best = std::max(best, 1.0 / (r + 1.0)); }
        if (hit) { hit_q++; mrr += best; }
        else {
            std::string line = "MISS [" + q + "] top" + std::to_string(K) + ":";
            for (auto idx : top) line += " " + mems[idx].id;
            misses.push_back(line);
        }
        // 连读：检索到的 top-K 高分记忆全部作种子（激活=GA 得分占比），传播一跳
        if (!assoc_wants.empty() && !top.empty()) {
            assoc_total++;
            std::vector<std::pair<int, float>> seeds;
            double s0 = ga.count((int)top[0]) ? ga[(int)top[0]] : 1.0;
            for (auto idx : top)
                seeds.push_back({(int)idx, (float)(ga.count((int)idx) ? ga[(int)idx] / s0 : 0.0)});
            auto sp = ppr(ids, edges, seeds, ppr_alpha, 10, 3);
            bool a_hit = false;
            for (auto& [ni, a] : sp)
                for (auto& w : assoc_wants)
                    if (ids[ni] == w) a_hit = true;
            if (a_hit) assoc_hit++;
            else {
                std::string wantline;
                for (auto& w : assoc_wants) wantline += " " + w;
                std::string line = "ASSOC_MISS [" + q + "] seed=" + mems[top[0]].id
                                 + " want=" + wantline + " got:";
                for (auto& [ni, a] : sp) line += " " + ids[ni];
                line += " | top5:";
                for (auto idx : top) line += " " + mems[idx].id;
                assoc_misses.push_back(line);
            }
        }
    }
    std::cout << "[store] entries=" << idx.size() << " edges=" << edges.size()
              << " queries=" << total
              << " recall@" << K << "=" << (double)hit_q / total
              << " MRR=" << (mrr / total)
              << (use_fusion ? " fusion=RRF" : " fusion=OFF") << "\n";
    if (assoc_total > 0)
        std::cout << "[assoc] queries=" << assoc_total
                  << " assoc@3=" << (double)assoc_hit / assoc_total << "\n";
    for (auto& s : misses) std::cout << s << "\n";
    for (auto& s : assoc_misses) std::cout << s << "\n";
    return 0;
}

// ---------------- graph（关联图统计） ----------------
static int cmd_graph(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    std::string db = argc > 3 ? argv[3] : root + "\\meta\\index.db";
    std::vector<IndexRow> idx;
    if (!load_index(db, idx)) { std::cerr << "[fail] index load\n"; return 2; }
    std::vector<Edge> edges;
    load_edges(db, edges);
    std::cout << "nodes=" << idx.size() << " edges=" << edges.size() << "\n";
    std::vector<Edge> sorted = edges;
    std::sort(sorted.begin(), sorted.end(),
              [](const Edge& x, const Edge& y) { return x.w > y.w; });
    std::cout << "--- top 12 edges ---\n";
    for (int i = 0; i < 12 && i < (int)sorted.size(); i++)
        std::cout << sorted[i].a << " <-> " << sorted[i].b
                  << " w=" << sorted[i].w
                  << " last_co=" << sorted[i].last_co << "\n";
    return 0;
}

// ---------------- hebb（共读强化演示） ----------------
static int cmd_hebb(int argc, char** argv) {
    if (argc < 5) { std::cerr << "usage: hebb <root> <db> <a> <b> [times]\n"; return 1; }
    std::string db = argc > 2 ? argv[2] : DEF_DB;
    std::string a = argv[3], b = argv[4];
    int times = argc > 5 ? atoi(argv[5]) : 1;
    int64_t now = (int64_t)std::time(nullptr);
    std::vector<Edge> before;
    load_edges(db, before);
    for (auto& e : before)
        if ((e.a == a && e.b == b) || (e.a == b && e.b == a))
            std::cout << "before w=" << e.w << "\n";
    for (int i = 0; i < times; i++) co_read(db, a, b, now);
    std::vector<Edge> after;
    load_edges(db, after);
    for (auto& e : after)
        if ((e.a == a && e.b == b) || (e.a == b && e.b == a))
            std::cout << "after  w=" << e.w << "\n";
    return 0;
}

// ---------------- decay（久不共读衰减演示） ----------------
static int cmd_decay(int argc, char** argv) {
    std::string db = argc > 2 ? argv[2] : DEF_DB;
    int64_t now = (int64_t)std::time(nullptr);
    int days = argc > 3 ? atoi(argv[3]) : 30;
    int n = apply_decay(db, now, (int64_t)days * 86400, 0.9f);
    std::cout << "decayed_edges=" << n << "\n";
    return 0;
}

// ---------------- query（调试：分量打分 + 传播激活） ----------------
// argv 由 MSVC CRT 按 ANSI 代码页(GBK)转换，中文需转回 UTF-8
static std::string ansi_to_utf8(const std::string& in) {
    int wlen = MultiByteToWideChar(CP_ACP, 0, in.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return in;
    std::wstring w(wlen, L'\0');
    MultiByteToWideChar(CP_ACP, 0, in.c_str(), -1, &w[0], wlen);
    int ulen = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return in;
    std::string u(ulen, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &u[0], ulen, nullptr, nullptr);
    while (!u.empty() && u.back() == '\0') u.pop_back();
    return u;
}

static int cmd_query(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: query <text> [root] [db]\n"; return 1; }
    std::string q = ansi_to_utf8(argv[2]);
    std::string root = argc > 3 ? argv[3] : DEF_ROOT;
    std::string db = argc > 4 ? argv[4] : root + "\\meta\\index.db";
    int threads = argc > 5 ? atoi(argv[5]) : default_threads();
    double ar = argc > 6 ? atof(argv[6]) : 0.05;
    double ai = argc > 7 ? atof(argv[7]) : 0.2;
    double arel = argc > 8 ? atof(argv[8]) : 1.0;
    double tau = argc > 9 ? atof(argv[9]) : 168.0;

    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", threads)) return 3;
    std::vector<IndexRow> idx;
    if (!load_index(db, idx)) return 4;
    std::vector<Edge> edges;
    load_edges(db, edges);
    std::vector<std::string> ids;
    for (auto& r : idx) ids.push_back(r.meta.id);
    // BM25 索引（正文来自真源）
    std::vector<StoredEntry> ltm_entries;
    scan_ltm(root, ltm_entries);
    std::unordered_map<std::string, std::string> text_by_id;
    for (auto& e : ltm_entries) text_by_id[e.meta.id] = e.text;
    std::vector<std::string> texts;
    for (auto& r : idx) texts.push_back(text_by_id.count(r.meta.id) ? text_by_id[r.meta.id] : "");
    Bm25Index bm;
    bm.build(texts);

    auto qv = emb.embed(tok.encode(q));
    struct R { int i; double rec, imp, cos, s; };
    std::vector<R> rs;
    int64_t now_ts = (int64_t)std::time(nullptr);
    for (size_t i = 0; i < idx.size(); i++) {
        double age_h = std::max(0.0, (double)(now_ts - idx[i].meta.last_read) / 3600.0);
        double rec = std::exp(-age_h / tau);
        double imp = idx[i].meta.importance;
        double c = cosine(qv, idx[i].vec);
        rs.push_back({(int)i, rec, imp, c, ar * rec + ai * imp + arel * c});
    }
    std::sort(rs.begin(), rs.end(), [](auto& x, auto& y) { return x.s > y.s; });
    std::cout << "Q: " << q << "\n";
    for (int i = 0; i < 10 && i < (int)rs.size(); i++)
        std::cout << "  #" << i << " " << ids[rs[i].i]
                  << " s=" << rs[i].s << " cos=" << rs[i].cos
                  << " imp=" << rs[i].imp << "\n";
    // RRF 融合对照
    {
        std::vector<int> rank_cos;
        for (auto& r : rs) rank_cos.push_back(r.i);
        std::vector<int> rank_bm;
        for (auto& [d, s] : bm.query(q)) rank_bm.push_back(d);
        auto fused = rrf_fuse(rank_cos, rank_bm, 5);
        std::cout << "fused top5:";
        for (int d : fused) std::cout << " " << ids[d];
        std::cout << "\n";
    }
    std::vector<std::pair<int, float>> seeds;
    for (int i = 0; i < 5 && i < (int)rs.size(); i++)
        seeds.push_back({rs[i].i, (float)(rs[i].s / rs[0].s)});
    auto sp = ppr(ids, edges, seeds, 0.85, 10, 5);
    std::cout << "activation(top5):";
    for (auto& [ni, a] : sp) std::cout << " " << ids[ni] << ":" << a;
    std::cout << "\n";
    return 0;
}

// ---------------- 生命周期子命令 ----------------
static int cmd_stmadd(int argc, char** argv) {
    if (argc < 5) { std::cerr << "usage: stmadd <domain> <session> <text>\n"; return 1; }
    std::string domain = argv[2], session = argv[3];
    std::string text = ansi_to_utf8(argv[4]);
    float imp = estimate_importance(text);
    if (imp < 1.0f) {
        std::cout << "[gate] REJECTED imp=" << imp << " text=" << text << "\n";
        return 0;
    }
    stm_append(DEF_ROOT, domain, session, text, imp);
    std::cout << "[gate] accepted imp=" << imp << "\n";
    return 0;
}

static int cmd_stmmerge(int argc, char** argv) {
    if (argc < 4) { std::cerr << "usage: stmmerge <domain> <session> [root] [db]\n"; return 1; }
    std::string domain = argv[2], session = argv[3];
    std::string root = argc > 4 ? argv[4] : DEF_ROOT;
    std::string db = argc > 5 ? argv[5] : root + "\\meta\\index.db";
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    return consolidate_stm(root, db, domain, session, tok, emb) > 0 ? 0 : 1;
}

static int cmd_ltmwrite(int argc, char** argv) {
    if (argc < 8) {
        std::cerr << "usage: ltmwrite <id> <domain> <type> <importance> <ttl> <text>\n";
        return 1;
    }
    std::string id = argv[2], domain = argv[3], type = argv[4];
    float imp = (float)atof(argv[5]);
    int64_t ttl = atoll(argv[6]);
    std::string text = ansi_to_utf8(argv[7]);
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    upsert_ltm(DEF_ROOT, DEF_DB, id, domain, type, imp, ttl, text, tok, emb);
    return 0;
}

static int cmd_sweep(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    std::string db = argc > 3 ? argv[3] : root + "\\meta\\index.db";
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    sweep_temp(root, db, tok, emb);
    return 0;
}

static int cmd_touch(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: touch <id> [root]\n"; return 1; }
    std::string root = argc > 3 ? argv[3] : DEF_ROOT;
    return touch_memory(root, argv[2]) ? 0 : 1;
}

// ---------------- 遗忘引擎子命令 ----------------
static int cmd_forget(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    std::string db = argc > 3 ? argv[3] : root + "\\meta\\index.db";
    double tau_h = argc > 4 ? atof(argv[4]) : 168.0;
    double theta = argc > 5 ? atof(argv[5]) : 0.6;
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    auto st = apply_forgetting(root, db, tok, emb, theta, tau_h);
    std::cout << "touched=" << st.touched << " exempt=" << st.exempt
              << " compressed=" << st.compressed << " archived=" << st.archived << "\n";
    return 0;
}

static int cmd_simplify(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: simplify <text>\n"; return 1; }
    std::string text = ansi_to_utf8(argv[2]);
    for (int l = 1; l <= 3; l++)
        std::cout << "L" << l << ": " << simplify_level(text, l) << "\n";
    return 0;
}

// ---------------- 复活与清扫子命令 ----------------
static int cmd_revive(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: revive <query_text> [root] [db] [theta] [delta]\n"; return 1; }
    std::string q = ansi_to_utf8(argv[2]);
    std::string root = argc > 3 ? argv[3] : DEF_ROOT;
    std::string db = argc > 4 ? argv[4] : root + "\\meta\\index.db";
    double theta = argc > 5 ? atof(argv[5]) : 0.7;
    double delta = argc > 6 ? atof(argv[6]) : 0.1;
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    auto st = revive_check(root, db, q, tok, emb, theta, delta);
    std::cout << "revived=" << st.revived << " low_hits=" << st.low_hits << "\n";
    return 0;
}

static int cmd_ttlclean(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    int days = argc > 3 ? atoi(argv[3]) : 180;
    int n = ttl_janitor(root, days);
    std::cout << "ttl_deleted=" << n << "\n";
    return 0;
}

static int cmd_pendadd(int argc, char** argv) {
    if (argc < 7) { std::cerr << "usage: pendadd <id> <domain> <type> <importance> <text>\n"; return 1; }
    float imp = (float)atof(argv[5]);
    std::string text = ansi_to_utf8(argv[6]);
    pend_add(DEF_ROOT, argv[2], argv[3], argv[4], imp, text);
    std::cout << "pending added " << argv[2] << "\n";
    return 0;
}

static int cmd_pendconfirm(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: pendconfirm <id>\n"; return 1; }
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    return pend_confirm(DEF_ROOT, DEF_DB, argv[2], tok, emb) ? 0 : 1;
}

static int cmd_pendexpire(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    int days = argc > 3 ? atoi(argv[3]) : 14;
    int n = pend_expire(root, days);
    std::cout << "pend_expired=" << n << "\n";
    return 0;
}

// ---------------- 聚类目录 ----------------
static int cmd_cluster(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    std::string db = argc > 3 ? argv[3] : root + "\\meta\\index.db";
    double tf = argc > 4 ? atof(argv[4]) : 0.6;
    double tc = argc > 5 ? atof(argv[5]) : 0.35;
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    apply_clusters(root, db, tok, emb, tf, tc);
    return 0;
}

// ---------------- 服务模式（stdio JSONL） ----------------
static int cmd_serve(int argc, char** argv) {
    std::string root = argc > 2 ? argv[2] : DEF_ROOT;
    std::string db = argc > 3 ? argv[3] : root + "\\meta\\index.db";
    int threads = argc > 4 ? atoi(argv[4]) : 0;        // 0=自适应
    int idle = argc > 5 ? atoi(argv[5]) : 0;           // 空闲 janitor（秒，0=关）
    return serve(root, db, threads, idle);
}

// ---------------- importmd（旧插件 Markdown 迁移） ----------------
static int cmd_importmd(int argc, char** argv) {
    if (argc < 6) {
        std::cerr << "usage: importmd <file> <domain> <type> <importance> [dryrun]\n";
        return 1;
    }
    std::string file = ansi_to_utf8(argv[2]), domain = argv[3], type = argv[4];
    float imp = (float)atof(argv[5]);
    bool dryrun = argc > 6 && (std::string(argv[6]) == "dryrun" || atoi(argv[6]) == 1);
    Tokenizer tok;
    if (!tok.load("models/tokenizer.json")) return 2;
    Embedder emb;
    if (!emb.load("onnxruntime.dll", "models/model_quantized.onnx", default_threads())) return 3;
    auto st = import_md(DEF_ROOT, DEF_DB, file, domain, type, imp, dryrun, tok, emb);
    std::cout << "entries=" << st.entries << " imported=" << st.imported
              << " merged=" << st.merged << " failed=" << st.failed
              << (dryrun ? " (dryrun)" : "") << "\n";
    return 0;
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8); // 控制台输出 UTF-8
    std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "bench") return cmd_bench(argc, argv);
    if (cmd == "import") return cmd_import(argc, argv);
    if (cmd == "rebuild") return cmd_rebuild(argc, argv);
    if (cmd == "verify") return cmd_verify(argc, argv);
    if (cmd == "graph") return cmd_graph(argc, argv);
    if (cmd == "hebb") return cmd_hebb(argc, argv);
    if (cmd == "decay") return cmd_decay(argc, argv);
    if (cmd == "query") return cmd_query(argc, argv);
    if (cmd == "stmadd") return cmd_stmadd(argc, argv);
    if (cmd == "stmmerge") return cmd_stmmerge(argc, argv);
    if (cmd == "ltmwrite") return cmd_ltmwrite(argc, argv);
    if (cmd == "sweep") return cmd_sweep(argc, argv);
    if (cmd == "touch") return cmd_touch(argc, argv);
    if (cmd == "forget") return cmd_forget(argc, argv);
    if (cmd == "simplify") return cmd_simplify(argc, argv);
    if (cmd == "revive") return cmd_revive(argc, argv);
    if (cmd == "ttlclean") return cmd_ttlclean(argc, argv);
    if (cmd == "pendadd") return cmd_pendadd(argc, argv);
    if (cmd == "pendconfirm") return cmd_pendconfirm(argc, argv);
    if (cmd == "pendexpire") return cmd_pendexpire(argc, argv);
    if (cmd == "cluster") return cmd_cluster(argc, argv);
    if (cmd == "serve") return cmd_serve(argc, argv);
    if (cmd == "importmd") return cmd_importmd(argc, argv);
    std::cout << "usage:\n"
              << "  shiguan bench <mem.jsonl> <queries.json> [threads] [ar ai arel tau] [K]\n"
              << "  shiguan import <mem.jsonl> [root] [db] [threads] [dup]\n"
              << "  shiguan rebuild [root] [db] [threads]\n"
              << "  shiguan verify <queries.json> [root] [db] [threads] [ar ai arel tau] [K]\n"
              << "  shiguan graph [root] [db]\n"
              << "  shiguan hebb <db> <a> <b> [times]\n"
              << "  shiguan decay <db> [days]\n";
    return 1;
}
