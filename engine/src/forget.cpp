#include "forget.h"
#include "retrieve.h"
#include "db.h"
#include "lifecycle.h"
#include <fstream>
#include <sstream>
#include <filesystem>
#include <ctime>
#include <vector>
#include <algorithm>
#include <iostream>

namespace fs = std::filesystem;

namespace shiguan {

// ---- 关键 token 白名单：数字串、含 ASCII 的串、路径 ----
static bool is_white_token(const std::string& t) {
    if (t.empty()) return false;
    bool ascii = false;
    for (char c : t) if ((unsigned char)c < 0x80) { ascii = true; break; }
    if (ascii) return true; // 数字/英文/路径/参数名
    return false;
}

// 按 UTF-8 码点遍历
template <typename F>
static void for_each_cp(const std::string& s, F f) {
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i];
        size_t adv = 1;
        if (c >= 0xF0) adv = 4;
        else if (c >= 0xE0) adv = 3;
        else if (c >= 0xC0) adv = 2;
        if (i + adv > s.size()) adv = 1;
        f(s.substr(i, adv));
        i += adv;
    }
}

static void split_sent(const std::string& text, std::vector<std::string>& out) {
    std::string cur;
    for_each_cp(text, [&](const std::string& ch) {
        if (ch == "。" || ch == "；" || ch == ";") {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else cur += ch;
    });
    if (!cur.empty()) out.push_back(cur);
}

static double sent_score(const std::string& s) {
    // 关键 token 密度 + 长度
    double sc = 0;
    std::string tok;
    for (char c : s) {
        if ((unsigned char)c < 0x80) { tok += c; continue; }
        if (!tok.empty()) { if (is_white_token(tok)) sc += 1.5; tok.clear(); }
    }
    if (!tok.empty() && is_white_token(tok)) sc += 1.5;
    return sc + s.size() / 40.0;
}

std::string simplify_level(const std::string& text, int level) {
    if (level <= 0 || text.empty()) return text;

    // L1：去修饰虚词（史书式骨架），白名单 token 不受影响
    const char* stop[] = {
        "非常","特别","比较","十分","相当","其实","反正","就是","大概","可能","应该","好像",
        "然后","而且","但是","因为","所以","以及","并且","另外","不过","那么","这样","那种",
        "的","了","呢","吧","啊","呀","嘛","哦","嗯","吗","很","太","都","就","还","又","也","和","与","或","及",
        "一个","一些","这个","那个","这些","那些","一下","来说","的话"
    };
    std::string t = text;
    for (auto w : stop) {
        size_t p = 0;
        while ((p = t.find(w, p)) != std::string::npos) t.erase(p, strlen(w));
    }
    // 收尾清理（只处理逗号类标点；句号/分号保留供 L2/L3 分句；ASCII 原样=白名单）
    std::string t2;
    for_each_cp(t, [&](const std::string& ch) {
        if (ch == " " || ch == "\t") { if (!t2.empty() && t2.back() != ' ') t2 += ' '; return; }
        if (ch == "," || ch == "，") { if (!t2.empty() && t2.back() != ' ') t2 += ' '; return; }
        t2 += ch;
    });
    t = t2;

    if (level <= 1) return t;

    // L2：按关键 token 密度摘取句子
    std::vector<std::string> sents;
    split_sent(t, sents);
    if (sents.size() <= 1) return t;
    std::vector<std::pair<double, int>> ranked;
    for (int i = 0; i < (int)sents.size(); i++)
        ranked.push_back({sent_score(sents[i]), i});
    std::sort(ranked.begin(), ranked.end(),
              [](auto& x, auto& y) { return x.first > y.first; });
    int keep = level >= 3 ? 1 : std::min(2, (int)sents.size());
    std::vector<int> kept;
    for (int i = 0; i < keep; i++) kept.push_back(ranked[i].second);
    std::sort(kept.begin(), kept.end());

    if (level <= 2) {
        std::string out;
        for (int i : kept) {
            if (!out.empty()) out += "；";
            out += sents[i];
        }
        return out;
    }

    // L3：摘要行 = 首句截断（首句=主题位置，加权）+ 其余句的白名单 token
    std::string out = sents[0].substr(0, std::min<size_t>(24, sents[0].size()));
    for (int i = 1; i < (int)sents.size(); i++) {
        std::string tok;
        for (char c : sents[i]) {
            if ((unsigned char)c < 0x80) { tok += c; continue; }
            if (!tok.empty()) { if (is_white_token(tok)) out += " " + tok; tok.clear(); }
        }
        if (!tok.empty() && is_white_token(tok)) out += " " + tok;
    }
    return out;
}

int schedule_level(const Meta& m, int64_t now, double tau_forget_hours) {
    if (m.type == "rule" || m.type == "user") return 0; // 豁免
    double threshold = tau_forget_hours * 3600.0 * (1.0 + 0.5 * m.reads);
    if ((double)(now - m.last_read) > threshold) return 1;
    return 0;
}

ForgetStats apply_forgetting(const std::string& root, const std::string& db_path,
                             Tokenizer& tok, Embedder& emb,
                             double theta_del, double tau_forget_hours) {
    ForgetStats st;
    std::vector<StoredEntry> entries;
    scan_ltm(root, entries);
    int64_t now = (int64_t)std::time(nullptr);
    for (auto& e : entries) {
        st.touched++;
        int act = schedule_level(e.meta, now, tau_forget_hours);
        if (act == 0) {
            if (e.meta.type == "rule" || e.meta.type == "user") st.exempt++;
            continue;
        }
        // 已压缩至最深层仍长期未读 → 模糊无用，归档
        if (e.meta.level >= 3) {
            try {
                fs::path src = fs::u8path(ltm_dir(root, e.meta) + "/" + e.meta.id + ".md");
                fs::path dst = fs::u8path(root + "/archive/" + e.meta.id + ".md");
                fs::create_directories(dst.parent_path());
                Meta am = e.meta;
                am.state = "archive";
                std::ofstream out(dst, std::ios::binary);
                if (out) {
                    out << "---\nid: " << am.id << "\ndomain: " << am.domain
                        << "\ntype: " << am.type << "\ncluster: " << am.cluster
                        << "\nstate: " << am.state << "\nimportance: " << am.importance
                        << "\ncreated: " << am.created << "\nlast_read: " << am.last_read
                        << "\nreads: " << am.reads << "\nlevel: " << am.level << "\n---\n\n"
                        << e.text << "\n";
                }
                fs::remove(src);
                log_deletion(root, e.meta.id, "-", "compressed to L3, still unread");
                std::cout << "[archive] " << e.meta.id << " (L3 unread)\n";
                event_log(db_path, e.meta.id, "archived", "compressed to L3 still unread");
                st.archived++;
            } catch (...) {}
            continue;
        }

        int next_level = e.meta.level + 1;
        std::string compressed = simplify_level(e.text, next_level);
        auto ov = emb.embed(tok.encode(e.text));
        auto cv = emb.embed(tok.encode(compressed));
        double sim = cosine(ov, cv);

        if (sim < theta_del || compressed.size() < 12) {
            // 模糊不清 → 归档（不真删，留审计）
            try {
                fs::path src = fs::u8path(ltm_dir(root, e.meta) + "/" + e.meta.id + ".md");
                fs::path dst = fs::u8path(root + "/archive/" + e.meta.id + ".md");
                fs::create_directories(dst.parent_path());
                Meta am = e.meta;
                am.state = "archive";
                std::ofstream out(dst, std::ios::binary);
                if (out) {
                    out << "---\nid: " << am.id << "\ndomain: " << am.domain
                        << "\ntype: " << am.type << "\ncluster: " << am.cluster
                        << "\nstate: " << am.state << "\nimportance: " << am.importance
                        << "\ncreated: " << am.created << "\nlast_read: " << am.last_read
                        << "\nreads: " << am.reads << "\nlevel: " << am.level << "\n---\n\n"
                        << e.text << "\n";
                }
                fs::remove(src);
                log_deletion(root, e.meta.id, "-", "lossy too vague");
                std::cout << "[archive] " << e.meta.id << " sim=" << sim << "\n";
                event_log(db_path, e.meta.id, "archived",
                          "lossy vague sim=" + std::to_string(sim));
                st.archived++;
            } catch (...) {}
        } else {
            e.meta.level = next_level;
            write_memory(root, e.meta, compressed);
            // 压缩日志：id level old_len new_len ratio sim
            std::ofstream log(fs::u8path(root + "/meta/compress.log"),
                              std::ios::app | std::ios::binary);
            if (log)
                log << now << " | " << e.meta.id << " | L" << e.meta.level
                    << " | " << e.text.size() << " -> " << compressed.size()
                    << " | ratio=" << (double)compressed.size() / std::max<size_t>(1, e.text.size())
                    << " | sim=" << sim << "\n";
            std::cout << "[compress] " << e.meta.id << " -> L" << e.meta.level
                      << " " << e.text.size() << "->" << compressed.size()
                      << " sim=" << sim << "\n";
            event_log(db_path, e.meta.id, "compressed",
                      "L" + std::to_string(e.meta.level) + " "
                      + std::to_string(e.text.size()) + "->" + std::to_string(compressed.size())
                      + " sim=" + std::to_string(sim));
            st.compressed++;
        }
    }
    if (st.compressed + st.archived > 0) rebuild_from_disk(root, db_path, tok, emb);
    return st;
}

}
