#include "normalize.h"
#include <cstdint>

namespace shiguan {

static void append_utf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back((char)cp);
    } else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

std::string normalize_text(const std::string& in) {
    const unsigned char* s = reinterpret_cast<const unsigned char*>(in.data());
    size_t n = in.size();
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n;) {
        unsigned char c = s[i];
        uint32_t cp = 0;
        size_t adv = 0;
        if (c < 0x80) { cp = c; adv = 1; }
        else if ((c >> 5) == 0x6) { cp = c & 0x1Fu; adv = 2; }
        else if ((c >> 4) == 0xE) { cp = c & 0x0Fu; adv = 3; }
        else if ((c >> 3) == 0x1E) { cp = c & 0x0Fu; adv = 4; }
        else { i++; continue; } // 非法字节，跳过
        if (i + adv > n) { i++; continue; }
        for (size_t k = 1; k < adv; k++) cp = (cp << 6) | (s[i + k] & 0x3Fu);
        i += adv;

        // 全角转半角：FF01-FF5E → 21-7E；全角空格 3000 → 20
        if (cp == 0x3000) cp = 0x20;
        else if (cp >= 0xFF01 && cp <= 0xFF5E) cp -= 0xFEE0;
        // 小写化
        if (cp >= 0x41 && cp <= 0x5A) cp += 0x20;
        // emoji（含变体选择符 FE0F）与控制符去掉
        if ((cp >= 0x1F000 && cp <= 0x1FAFF) || cp == 0xFE0F) continue;
        if (cp < 0x20 || cp == 0x7F) continue;
        append_utf8(out, cp);
    }
    return out;
}

}
