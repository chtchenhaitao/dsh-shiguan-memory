#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>

namespace shiguan {

// BERT WordPiece 分词器：从 tokenizer.json 读 vocab。
// 中文按单字切，英文/数字按贪婪最长匹配 + ## 前缀。
struct Tokenizer {
    bool load(const std::string& path);

    // 归一化 + 分词 + [CLS]/[SEP]，截断到 max_len，返回 token id
    std::vector<int64_t> encode(const std::string& text, int max_len = 512) const;

    int cls_id = 101, sep_id = 102, unk_id = 100, pad_id = 0;
    std::unordered_map<std::string, int> vocab;
    bool ok = false;
};

}
