#pragma once
#include <string>
#include <vector>

namespace shiguan {

struct MemoryEntry {
    std::string id;
    std::string domain;
    std::string type;
    std::string text;
    float importance = 0.5f;   // 0..1
    double age_hours = 0.0;    // 距最后读取的小时数
    std::vector<float> vec;    // 嵌入（加载后填充）
};

// 每行一个 JSON：{"id","domain","type","text","importance","age_hours"}
bool load_memories(const std::string& path, std::vector<MemoryEntry>& out);

}
