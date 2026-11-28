#include "memory.h"
#include <fstream>
#include <string>
#include "../third_party/nlohmann/json.hpp"

namespace shiguan {

using json = nlohmann::json;

bool load_memories(const std::string& path, std::vector<MemoryEntry>& out) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        try {
            json j = json::parse(line);
            MemoryEntry m;
            m.id = j.value("id", "");
            m.domain = j.value("domain", "global");
            m.type = j.value("type", "fact");
            m.text = j.value("text", "");
            m.importance = j.value("importance", 0.5f);
            m.age_hours = j.value("age_hours", 0.0);
            if (!m.id.empty() && !m.text.empty()) out.push_back(std::move(m));
        } catch (...) { /* 跳过坏行 */ }
    }
    return !out.empty();
}

}
