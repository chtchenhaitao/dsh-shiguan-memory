#pragma once
#include <vector>
#include <string>
#include "memory.h"

namespace shiguan {

struct ScoredMem {
    size_t idx;
    double score;
};

double cosine(const std::vector<float>& a, const std::vector<float>& b);

// Generative Agents 三因子打分：recency + importance + relevance
// score = ar*exp(-age/tau) + ai*importance + arel*cosine
std::vector<ScoredMem> score_all(const std::vector<float>& q,
                                 const std::vector<MemoryEntry>& mems,
                                 double ar, double ai, double arel, double tau_hours);

std::vector<size_t> topk(const std::vector<ScoredMem>& scored, int k);

// MMR 多样性重排：从候选（已按相关性排序的融合结果，长度 >= k）中
// 贪心选 k 条：相关性与新颖性折中（lambda∈[0,1]，越大越重相关性）
std::vector<int> mmr_rerank(const std::vector<float>& q,
                            const std::vector<std::vector<float>>& vecs,
                            const std::vector<int>& cand, int k, double lambda);

}
