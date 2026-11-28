#include "tokenizer.h"
#include "normalize.h"
#include <fstream>
#include <sstream>
#include <algorithm>
#include "../third_party/nlohmann/json.hpp"

namespace shiguan {

using json = nlohmann::json;

static bool is_cjk(uint32_t cp) {
    return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF);
}
static bool is_alnum(uint32_t cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9');
}
static std::string cp_utf8(uint32_t cp) {
    std::string s;
    if (cp < 0x80) s.push_back((char)cp);
    else if (cp < 0x800) { s.push_back((char)(0xC0 | (cp >> 6))); s.push_back((char)(0x80 | (cp & 0x3F))); }
    else { s.push_back((char)(0xE0 | (cp >> 12))); s.push_back((char)(0x80 | ((cp >> 6) & 0x3F))); s.push_back((char)(0x80 | (cp & 0x3F))); }
    return s;
}
// 迭代 UTF-8 码点
template <typename F>
static void for_each_cp(const std::string& s, F f) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data());
    size_t n = s.size();
    for (size_t i = 0; i < n;) {
        unsigned char c = p[i];
        uint32_t cp = 0; size_t adv = 0;
        if (c < 0x80) { cp = c; adv = 1; }
        else if ((c >> 5) == 0x6) { cp = c & 0x1Fu; adv = 2; }
        else if ((c >> 4) == 0xE) { cp = c & 0x0Fu; adv = 3; }
        else if ((c >> 3) == 0x1E) { cp = c & 0x0Fu; adv = 4; }
        else { i++; continue; }
        if (i + adv > n) { i++; continue; }
        for (size_t k = 1; k < adv; k++) cp = (cp << 6) | (p[i + k] & 0x3Fu);
        i += adv;
        f(cp);
    }
}

bool Tokenizer::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    json j;
    try { f >> j; } catch (...) { return false; }
    vocab.clear();
    if (j.contains("model") && j["model"].contains("vocab")) {
        for (auto& [k, v] : j["model"]["vocab"].items()) vocab[k] = v.get<int>();
    }
    // 特殊 token id：vocab 优先，added_tokens 兜底，再回退 BERT 惯例
    auto get_id = [&](const char* key, int fallback) -> int {
        if (vocab.count(key)) return vocab[key];
        if (j.contains("added_tokens") && j["added_tokens"].is_array()) {
            for (auto& at : j["added_tokens"]) {
                if (at.value("content", "") == key) return at.value("id", fallback);
            }
        }
        return fallback;
    };
    cls_id = get_id("[CLS]", 101);
    sep_id = get_id("[SEP]", 102);
    unk_id = get_id("[UNK]", 100);
    pad_id = get_id("[PAD]", 0);
    ok = !vocab.empty();
    return ok;
}

std::vector<int64_t> Tokenizer::encode(const std::string& text, int max_len) const {
    std::string t = normalize_text(text);
    std::vector<int64_t> ids;
    ids.reserve(64);
    ids.push_back(cls_id);

    std::string word;
    bool in_word = false;
    auto flush_word = [&]() {
        if (!in_word) return;
        in_word = false;
        // 贪婪最长匹配 WordPiece
        size_t start = 0, n = word.size();
        while (start < n) {
            size_t end = n;
            std::string key;
            while (start < end) {
                std::string cur = word.substr(start, end - start);
                key = (start == 0) ? cur : ("##" + cur);
                if (vocab.count(key)) break;
                end--;
            }
            if (start == end) { ids.push_back(unk_id); break; }
            ids.push_back(vocab.at(key));
            start = end;
        }
        word.clear();
    };

    for_each_cp(t, [&](uint32_t cp) {
        if (is_cjk(cp)) {
            flush_word();
            std::string ch = cp_utf8(cp);
            ids.push_back(vocab.count(ch) ? vocab.at(ch) : unk_id);
        } else if (is_alnum(cp)) {
            in_word = true;
            word += cp_utf8(cp);
        } else {
            flush_word();
        }
    });
    flush_word();

    ids.push_back(sep_id);
    if ((int)ids.size() > max_len) ids.resize(max_len);
    return ids;
}

}
