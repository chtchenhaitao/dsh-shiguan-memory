#include "retrieve.h"
#include <algorithm>
#include <cmath>

namespace shiguan {

double cosine(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || b.empty() || a.size() != b.size()) return 0.0;
    // 竞赛技巧：4 路累加 + float 运算（MSVC 自动向量化为 SSE/AVX），避免 double 转换开销
    size_t n = a.size();
    const float* x = a.data();
    const float* y = b.data();
    float s0 = 0.f, s1 = 0.f, s2 = 0.f, s3 = 0.f;
    size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        s0 += x[i] * y[i];
        s1 += x[i + 1] * y[i + 1];
        s2 += x[i + 2] * y[i + 2];
        s3 += x[i + 3] * y[i + 3];
    }
    float tail = 0.f;
    for (; i < n; i++) tail += x[i] * y[i];
    return (double)((s0 + s1) + (s2 + s3) + tail); // 两端均已 L2 归一
}

std::vector<ScoredMem> score_all(const std::vector<float>& q,
                                 const std::vector<MemoryEntry>& mems,
                                 double ar, double ai, double arel, double tau_hours) {
    std::vector<ScoredMem> out;
    out.reserve(mems.size());
    for (size_t i = 0; i < mems.size(); i++) {
        const auto& m = mems[i];
        double rec = std::exp(-m.age_hours / tau_hours);
        double rel = cosine(q, m.vec);
        double s = ar * rec + ai * (double)m.importance + arel * rel;
        out.push_back({i, s});
    }
    std::sort(out.begin(), out.end(),
              [](const ScoredMem& a, const ScoredMem& b) { return a.score > b.score; });
    return out;
}

std::vector<size_t> topk(const std::vector<ScoredMem>& scored, int k) {
    std::vector<size_t> out;
    for (int i = 0; i < k && i < (int)scored.size(); i++) out.push_back(scored[i].idx);
    return out;
}

std::vector<int> mmr_rerank(const std::vector<float>& q,
                            const std::vector<std::vector<float>>& vecs,
                            const std::vector<int>& cand, int k, double lambda) {
    std::vector<int> selected;
    if (cand.empty()) return selected;
    std::vector<int> remaining = cand;
    while ((int)selected.size() < k && !remaining.empty()) {
        int best = -1;
        double best_score = -1e9;
        for (int r : remaining) {
            double mx = 0.0;
            for (int s : selected) mx = std::max(mx, cosine(vecs[r], vecs[s]));
            double sc = lambda * cosine(q, vecs[r]) - (1.0 - lambda) * mx;
            if (sc > best_score) { best_score = sc; best = r; }
        }
        if (best < 0) break;
        selected.push_back(best);
        remaining.erase(std::remove(remaining.begin(), remaining.end(), best), remaining.end());
    }
    return selected;
}

}
