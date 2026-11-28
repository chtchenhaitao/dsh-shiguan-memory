#pragma once
#include <string>

namespace shiguan {
// 文本归一化：全角→半角、大写→小写、去 emoji/控制符。
// 输入输出均为 UTF-8。中文原样保留。
std::string normalize_text(const std::string& in);
}
