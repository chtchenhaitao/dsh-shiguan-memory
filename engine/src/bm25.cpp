#include "bm25.h"
#include "normalize.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace shiguan {

void Bm25Index::terms_of(const std::string& s, std::vector<std::string>& out) {
    // 码点级词项化：ASCII 连续串（小写）为词项；仅 CJK 汉字进相邻二字组；
    // 其余字符（标点/符号/空白）只作分隔（修复：标点不再污染 bigram）
    std::string ascii;
    std::vector<std::string> cjk;
    auto flush_ascii = [&]() {
        if (ascii.size() >= 2) out.push_back(ascii);
        ascii.clear();
    };
    auto flush_cjk = [&]() {
        for (size_t k = 0; k + 1 < cjk.size(); k++)
            out.push_back(cjk[k] + cjk[k + 1]);
        cjk.clear();
    };
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        size_t adv = 1;
        if (c >= 0xF0) adv = 4;
        else if (c >= 0xE0) adv = 3;
        else if (c >= 0xC0) adv = 2;
        if (i + adv > s.size()) adv = 1;
        std::string ch = s.substr(i, adv);
        i += adv;
        if (c < 0x80) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9')) {
                flush_cjk();
                ascii += (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
            } else {
                flush_ascii();
                flush_cjk();
            }
        } else if (adv == 3) {
            // 解码码点判定 CJK 扩展区
            unsigned cp = ((c & 0x0F) << 12) | ((s[i - 2] & 0x3F) << 6) | (s[i - 1] & 0x3F);
            bool han = (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF);
            if (han) {
                flush_ascii();
                cjk.push_back(ch);
            } else {
                flush_ascii();
                flush_cjk();
            }
        } else {
            flush_ascii();
            flush_cjk();
        }
    }
    flush_ascii();
    flush_cjk();
}

void Bm25Index::build(const std::vector<std::string>& docs) {
    tf_.assign(docs.size(), {});
    df_.clear();
    doc_len_.assign(docs.size(), 0);
    for (size_t d = 0; d < docs.size(); d++) {
        std::vector<std::string> terms;
        terms_of(normalize_text(docs[d]), terms);
        std::unordered_map<std::string, int> local;
        for (auto& t : terms) local[t]++;
        for (auto& [t, n] : local) df_[t]++;
        tf_[d] = std::move(local);
        doc_len_[d] = (int)terms.size();
    }
    long long total = 0;
    for (int l : doc_len_) total += l;
    avg_len_ = docs.empty() ? 1.0 : (double)total / docs.size();
}

std::vector<std::pair<int, double>> Bm25Index::query(const std::string& text,
                                                     double k1, double b) const {
    std::vector<std::string> qterms;
    terms_of(normalize_text(text), qterms);
    int N = (int)tf_.size();
    std::vector<std::pair<int, double>> out;
    if (qterms.empty() || N == 0) return out;
    std::unordered_map<int, double> acc;
    for (auto& t : qterms) {
        auto it = df_.find(t);
        if (it == df_.end()) continue;
        double idf = std::log((N - it->second + 0.5) / (it->second + 0.5) + 1.0);
        for (int d = 0; d < N; d++) {
            auto fit = tf_[d].find(t);
            if (fit == tf_[d].end()) continue;
            double tf = (double)fit->second;
            double denom = tf + k1 * (1.0 - b + b * doc_len_[d] / avg_len_);
            acc[d] += idf * tf * (k1 + 1.0) / denom;
        }
    }
    for (auto& [d, s] : acc) if (s > 0) out.push_back({d, s});
    std::sort(out.begin(), out.end(),
              [](auto& x, auto& y) { return x.second > y.second; });
    return out;
}

std::vector<int> rrf_fuse(const std::vector<int>& rank_a,
                          const std::vector<int>& rank_b,
                          size_t top_n, int k) {
    std::unordered_map<int, double> acc;
    auto add = [&](const std::vector<int>& rank) {
        for (size_t i = 0; i < rank.size(); i++)
            acc[rank[i]] += 1.0 / (k + (double)(i + 1));
    };
    add(rank_a);
    add(rank_b);
    std::vector<std::pair<double, int>> scored;
    for (auto& [d, s] : acc) scored.push_back({s, d});
    std::sort(scored.begin(), scored.end(),
              [](auto& x, auto& y) { return x.first > y.first; });
    std::vector<int> out;
    for (size_t i = 0; i < top_n && i < scored.size(); i++) out.push_back(scored[i].second);
    return out;
}

}
