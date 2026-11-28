#pragma once
#include <string>
#include <vector>
#include "tokenizer.h"
#include "embedder.h"

namespace shiguan {

struct ClusterResult {
    std::string id;
    std::string parent;   // 粗簇名（Kruskal tau_coarse）
    std::string child;    // 细簇名（Kruskal tau_fine）
};

// 单链 HAC（Kruskal 等价）：按 cos 降序回放合并，
// tau_fine 切细簇、tau_coarse 切粗簇 → 两级嵌套目录映射。
// id 与向量一一对应；不改任何记忆内容。
bool cluster_assign(const std::vector<std::string>& ids,
                    const std::vector<std::vector<float>>& vecs,
                    double tau_fine, double tau_coarse,
                    std::vector<ClusterResult>& out);

// 应用聚类到磁盘：按映射物理移动文件（ltm/<域>/<父簇>/<子簇>/<id>.md，
// 单例留域根），更新 front matter cluster，重建索引。返回移动的文件数。
int apply_clusters(const std::string& root, const std::string& db_path,
                   Tokenizer& tok, Embedder& emb,
                   double tau_fine = 0.6, double tau_coarse = 0.35);

}
