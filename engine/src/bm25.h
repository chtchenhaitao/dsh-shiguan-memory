#pragma once
#include <string>
#include <vector>
#include <unordered_map>

namespace shiguan {

// 轻量 BM25（中文按字二元组 + ASCII 词项，无需词典）。
// 用于弥散查询的表面匹配兜底，与语义余弦做 RRF 融合。
struct Bm25Index {
    void build(const std::vector<std::string>& docs);
    // 返回 (doc_idx, score) 降序，仅含 score>0 的文档
    std::vector<std::pair<int, double>> query(const std::string& text,
                                              double k1 = 1.5, double b = 0.75) const;
    int doc_count() const { return (int)doc_len_.size(); }

private:
    static void terms_of(const std::string& s, std::vector<std::string>& out);
    std::vector<std::unordered_map<std::string, int>> tf_; // 每文档词频
    std::unordered_map<std::string, int> df_;              // 文档频率
    std::vector<int> doc_len_;
    double avg_len_ = 0;
};

// RRF 融合：两个排名列表（各自为 doc_idx 有序序列），k=60
std::vector<int> rrf_fuse(const std::vector<int>& rank_a,
                          const std::vector<int>& rank_b,
                          size_t top_n, int k = 60);

}
