#pragma once
#include <vector>
#include <string>
#include <cstdint>

namespace shiguan {

struct Edge {
    std::string a, b;   // 规范化 a < b，无向边
    float w;            // 边权：cos 初值，Hebbian 演化
    int64_t last_co;    // 最近共读时间戳（秒）
};

// 从向量建稀疏图：cos >= tau 且每节点保留 topk 条边
std::vector<Edge> build_edges(const std::vector<std::string>& ids,
                              const std::vector<std::vector<float>>& vecs,
                              float tau, int topk);

// 传播激活一跳：seeds=(节点下标, 激活值)；邻居激活 += c*w*seed_act；
// 返回 (下标, 激活) 降序，排除种子节点
std::vector<std::pair<int, float>> spread(const std::vector<std::string>& ids,
                                          const std::vector<Edge>& edges,
                                          const std::vector<std::pair<int, float>>& seed_act,
                                          float c, int topk);

// Personalized PageRank（HippoRAG 式图检索）：幂迭代收敛的传播激活，
// alpha=重启概率（越小扩散越远），排除种子后取 topk。
// 替代一跳 spread：无跳数截断，边权按出度归一。
std::vector<std::pair<int, float>> ppr(const std::vector<std::string>& ids,
                                       const std::vector<Edge>& edges,
                                       const std::vector<std::pair<int, float>>& seed_act,
                                       float alpha = 0.85, int iters = 10, int topk = 3);

}
