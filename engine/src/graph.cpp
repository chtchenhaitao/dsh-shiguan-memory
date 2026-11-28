#include "graph.h"
#include "retrieve.h"
#include <algorithm>
#include <unordered_map>
#include <cmath>

namespace shiguan {

std::vector<Edge> build_edges(const std::vector<std::string>& ids,
                              const std::vector<std::vector<float>>& vecs,
                              float tau, int topk) {
    std::vector<Edge> out;
    int n = (int)ids.size();
    // 每节点候选（邻居, cos）
    std::vector<std::vector<std::pair<int, float>>> cand(n);
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            double c = cosine(vecs[i], vecs[j]);
            if (c >= tau) {
                cand[i].push_back({j, (float)c});
                cand[j].push_back({i, (float)c});
            }
        }
    }
    for (int i = 0; i < n; i++) {
        std::sort(cand[i].begin(), cand[i].end(),
                  [](auto& x, auto& y) { return x.second > y.second; });
        if ((int)cand[i].size() > topk) cand[i].resize(topk);
    }
    // 无向去重：只收 a < b
    for (int i = 0; i < n; i++) {
        for (auto& [j, c] : cand[i]) {
            if (i < j) out.push_back({ids[i], ids[j], c, 0});
        }
    }
    std::sort(out.begin(), out.end(),
              [](const Edge& x, const Edge& y) {
                  if (x.a != y.a) return x.a < y.a;
                  return x.b < y.b;
              });
    return out;
}

std::vector<std::pair<int, float>> spread(const std::vector<std::string>& ids,
                                          const std::vector<Edge>& edges,
                                          const std::vector<std::pair<int, float>>& seed_act,
                                          float c, int topk) {
    std::unordered_map<std::string, int> pos;
    for (int i = 0; i < (int)ids.size(); i++) pos[ids[i]] = i;
    std::unordered_map<int, bool> is_seed;
    for (auto& [i, a] : seed_act) is_seed[i] = true;

    std::vector<float> act(ids.size(), 0.0f);
    std::vector<bool> touched(ids.size(), false);
    for (auto& [si, a] : seed_act) {
        if (si < 0 || si >= (int)ids.size()) continue;
        const std::string& sid = ids[si];
        for (auto& e : edges) {
            int ni = -1;
            if (e.a == sid) ni = pos.count(e.b) ? pos[e.b] : -1;
            else if (e.b == sid) ni = pos.count(e.a) ? pos[e.a] : -1;
            if (ni < 0 || is_seed.count(ni)) continue;
            // 取最大聚合：最强单一关联胜出，避免高连接度枢纽靠求和霸榜
            float v = c * e.w * a;
            if (v > act[ni]) act[ni] = v;
            touched[ni] = true;
        }
    }
    std::vector<std::pair<int, float>> res;
    for (int i = 0; i < (int)ids.size(); i++)
        if (touched[i] && act[i] > 1e-6f) res.push_back({i, act[i]});
    std::sort(res.begin(), res.end(),
              [](auto& x, auto& y) { return x.second > y.second; });
    if ((int)res.size() > topk) res.resize(topk);
    return res;
}

std::vector<std::pair<int, float>> ppr(const std::vector<std::string>& ids,
                                       const std::vector<Edge>& edges,
                                       const std::vector<std::pair<int, float>>& seed_act,
                                       float alpha, int iters, int topk) {
    int n = (int)ids.size();
    if (n == 0) return {};
    std::unordered_map<std::string, int> pos;
    for (int i = 0; i < n; i++) pos[ids[i]] = i;

    // 出度（按边权归一）
    std::vector<double> degree(n, 0.0);
    for (auto& e : edges) {
        int a = pos.count(e.a) ? pos[e.a] : -1;
        int b = pos.count(e.b) ? pos[e.b] : -1;
        if (a >= 0 && b >= 0) { degree[a] += e.w; degree[b] += e.w; }
    }
    // 个性化向量
    std::vector<double> p(n, 0.0), r(n, 0.0);
    for (auto& [si, a] : seed_act)
        if (si >= 0 && si < n) p[si] += a;
    double psum = 0;
    for (double x : p) psum += x;
    if (psum > 0) for (auto& x : p) x /= psum;
    r = p;
    // 幂迭代：r = (1-α)p + α·W̃ᵀ r
    for (int it = 0; it < iters; it++) {
        std::vector<double> nr(n, (1.0 - alpha) * 0.0);
        for (int i = 0; i < n; i++) nr[i] += (1.0 - alpha) * p[i];
        for (auto& e : edges) {
            int a = pos.count(e.a) ? pos[e.a] : -1;
            int b = pos.count(e.b) ? pos[e.b] : -1;
            if (a < 0 || b < 0) continue;
            double w = e.w;
            if (degree[a] > 1e-9) nr[b] += alpha * (w / degree[a]) * r[a];
            if (degree[b] > 1e-9) nr[a] += alpha * (w / degree[b]) * r[b];
        }
        r = std::move(nr);
    }
    std::unordered_map<int, bool> is_seed;
    for (auto& [si, a] : seed_act) is_seed[si] = true;
    std::vector<std::pair<int, float>> res;
    for (int i = 0; i < n; i++)
        if (!is_seed.count(i) && r[i] > 1e-6f) res.push_back({i, (float)r[i]});
    std::sort(res.begin(), res.end(),
              [](auto& x, auto& y) { return x.second > y.second; });
    if ((int)res.size() > topk) res.resize(topk);
    return res;
}

}
