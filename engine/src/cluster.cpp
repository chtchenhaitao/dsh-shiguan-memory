#include "cluster.h"
#include "store.h"
#include "db.h"
#include "retrieve.h"
#include "lifecycle.h"
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <iostream>
#include <numeric>

namespace fs = std::filesystem;

namespace shiguan {

// 完全链接 HAC：簇间相似度 = 成员对最小余弦（最远成员对），
// 只有全簇互相足够相似才合并 → 天然防单链"链条效应"。
// 两级：tau_fine 切细簇、tau_coarse 切粗簇（嵌套视图）。
bool cluster_assign(const std::vector<std::string>& ids,
                    const std::vector<std::vector<float>>& vecs,
                    double tau_fine, double tau_coarse,
                    std::vector<ClusterResult>& out) {
    int n = (int)ids.size();
    out.clear();
    if (n == 0) return true;

    std::vector<std::vector<double>> sim(n, std::vector<double>(n, 0.0));
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            sim[i][j] = sim[j][i] = cosine(vecs[i], vecs[j]);

    auto hac = [&](double tau) -> std::vector<int> {
        std::vector<std::vector<int>> cl;
        for (int i = 0; i < n; i++) cl.push_back({i});
        while ((int)cl.size() > 1) {
            int ba = -1, bb = -1;
            double best = -1.0;
            for (size_t a = 0; a < cl.size(); a++) {
                for (size_t b = a + 1; b < cl.size(); b++) {
                    double s = 1e9;
                    for (int i : cl[a]) for (int j : cl[b]) s = std::min(s, sim[i][j]);
                    if (s > best) { best = s; ba = (int)a; bb = (int)b; }
                }
            }
            if (ba < 0 || best < tau) break;
            cl[ba].insert(cl[ba].end(), cl[bb].begin(), cl[bb].end());
            cl.erase(cl.begin() + bb);
        }
        std::vector<int> label(n, -1);
        for (int c = 0; c < (int)cl.size(); c++)
            for (int i : cl[c]) label[i] = c;
        return label;
    };

    auto names = [&](const std::vector<int>& label, const char* prefix)
        -> std::vector<std::string> {
        // 簇名用簇内字典序最小 id 作后缀：跨扫描顺序稳定（修复数字序号漂移）
        std::map<int, std::vector<std::string>> members;
        for (int i = 0; i < n; i++) members[label[i]].push_back(ids[i]);
        std::map<int, std::string> nm;
        for (auto& [r, ms] : members) {
            if (ms.size() >= 2) {
                std::sort(ms.begin(), ms.end());
                nm[r] = std::string(prefix) + "_" + ms.front();
            }
        }
        std::vector<std::string> res(n);
        for (int i = 0; i < n; i++) {
            auto it = nm.find(label[i]);
            res[i] = it != nm.end() ? it->second : "";
        }
        return res;
    };

    auto fine = names(hac(tau_fine), "c-s");
    auto coarse = names(hac(tau_coarse), "c-p");
    for (int i = 0; i < n; i++) {
        ClusterResult r;
        r.id = ids[i];
        r.child = fine[i];
        r.parent = coarse[i];
        out.push_back(std::move(r));
    }
    return true;
}

int apply_clusters(const std::string& root, const std::string& db_path,
                   Tokenizer& tok, Embedder& emb,
                   double tau_fine, double tau_coarse) {
    std::vector<StoredEntry> entries;
    scan_ltm(root, entries);
    std::map<std::string, std::vector<int>> groups;
    for (int i = 0; i < (int)entries.size(); i++)
        groups[entries[i].meta.domain].push_back(i);

    // 优化：复用索引中的向量，避免全库重新 embed（359 条约省 1.4s，2000 条约省 8s）
    std::vector<IndexRow> idx;
    load_index(db_path, idx);
    std::unordered_map<std::string, const std::vector<float>*> vec_by_id;
    for (auto& r : idx) vec_by_id[r.meta.id] = &r.vec;

    int moved = 0;
    for (auto& [dom, idxs] : groups) {
        std::vector<std::string> ids;
        std::vector<std::vector<float>> vecs;
        for (int i : idxs) {
            ids.push_back(entries[i].meta.id);
            auto it = vec_by_id.find(entries[i].meta.id);
            if (it != vec_by_id.end() && !it->second->empty()) {
                vecs.push_back(*it->second);
            } else {
                vecs.push_back(emb.embed(tok.encode(entries[i].text))); // 索引缺失时回退
            }
        }
        std::vector<ClusterResult> res;
        cluster_assign(ids, vecs, tau_fine, tau_coarse, res);
        std::map<std::string, ClusterResult> by_id;
        for (auto& r : res) by_id[r.id] = r;

        // 稳定性偏置：新分配与当前簇不同、但与当前簇质心仍足够相似的条目保持原簇，
        // 避免小幅数据变化导致大规模文件迁移（簇名/目录抖动）。
        {
            std::unordered_map<std::string, std::vector<float>> sum;
            std::unordered_map<std::string, int> cnt;
            for (int i : idxs) {
                const std::string& cur = entries[i].meta.cluster;
                if (cur.empty()) continue;
                auto it = vec_by_id.find(entries[i].meta.id);
                if (it == vec_by_id.end()) continue;
                auto& acc = sum[cur];
                const auto& v = *it->second;
                if (acc.empty()) acc.assign(v.size(), 0.f);
                for (size_t t = 0; t < v.size() && t < acc.size(); t++) acc[t] += v[t];
                cnt[cur]++;
            }
            for (auto& kv : sum) {
                auto& v = kv.second;
                double n2 = 0;
                for (float x : v) n2 += (double)x * x;
                if (n2 > 1e-9) {
                    double inv = 1.0 / std::sqrt(n2);
                    for (float& x : v) x = (float)(x * inv);
                }
            }
            for (int i : idxs) {
                const std::string& cur = entries[i].meta.cluster;
                if (cur.empty()) continue;
                auto ci = sum.find(cur);
                if (ci == sum.end()) continue;
                auto it = by_id.find(entries[i].meta.id);
                if (it == by_id.end()) continue;
                std::string newc = !it->second.parent.empty() && !it->second.child.empty()
                                   ? (it->second.parent + "/" + it->second.child)
                                   : (!it->second.child.empty() ? it->second.child : dom);
                if (newc == cur) continue;
                auto vi = vec_by_id.find(entries[i].meta.id);
                if (vi == vec_by_id.end()) continue;
                double sim = cosine(*vi->second, ci->second);
                if (sim >= tau_fine - 0.02) { // 保持原簇（迟滞）
                    ClusterResult keep;
                    keep.id = entries[i].meta.id;
                    size_t slash = cur.find('/');
                    if (slash != std::string::npos) {
                        keep.parent = cur.substr(0, slash);
                        keep.child = cur.substr(slash + 1);
                    } else if (cur.rfind("c-s", 0) == 0) {
                        keep.child = cur;
                    } else {
                        // 域根（单例）
                    }
                    by_id[entries[i].meta.id] = keep;
                }
            }
        }

        for (int i : idxs) {
            auto& e = entries[i];
            auto it = by_id.find(e.meta.id);
            if (it == by_id.end()) continue;
            const auto& r = it->second;
            std::string dir;
            std::string cluster_field = dom;
            if (!r.parent.empty() && !r.child.empty()) {
                dir = root + "/ltm/" + dom + "/" + r.parent + "/" + r.child;
                cluster_field = r.parent + "/" + r.child;
            } else if (!r.child.empty()) {
                dir = root + "/ltm/" + dom + "/" + r.child;
                cluster_field = r.child;
            } else {
                dir = root + "/ltm/" + dom;   // 单例：域根
                cluster_field = dom;          // ltm_dir 对 cluster==domain 回落域根
            }
            std::string target = dir + "/" + e.meta.id + ".md";
            std::replace(target.begin(), target.end(), '/', '\\'); // 与扫描路径分隔符一致
            std::string spath = e.path;
            std::replace(spath.begin(), spath.end(), '/', '\\');
            if (spath == target && e.meta.cluster == cluster_field) continue;
            try {
                fs::path src = fs::u8path(e.path);
                fs::path dst = fs::u8path(target);
                fs::create_directories(dst.parent_path());
                if (fs::exists(src)) {
                    fs::rename(src, dst);
                    moved++;
                }
                e.meta.cluster = cluster_field;
                e.path = target;
                write_memory(root, e.meta, e.text);
            } catch (...) {}
        }
    }
    // 清理空目录（rename 后的旧簇目录）
    try {
        for (auto& de : fs::recursive_directory_iterator(fs::u8path(root + "/ltm"))) {
            if (de.is_directory() && fs::is_empty(de.path())) {
                fs::remove(de.path());
            }
        }
    } catch (...) {}
    if (moved > 0) rebuild_from_disk(root, db_path, tok, emb);
    std::cout << "[cluster] moved " << moved << " files\n";
    return moved;
}

}
