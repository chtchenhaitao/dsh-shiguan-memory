#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace shiguan {

// 条目元数据（写入 Markdown front matter）
struct Meta {
    std::string id;
    std::string domain = "global";
    std::string type = "fact";
    std::string cluster = "global";
    std::string state = "ltm";
    float importance = 0.5f;
    int64_t created = 0, last_read = 0;
    int reads = 0, level = 0;
};

struct StoredEntry {
    Meta meta;
    std::string text;
    std::string path;
};

// 目录规范（真源=Markdown，索引=可重建）：
//   <root>/ltm/<domain>/<cluster>/<id>.md
//   <root>/stm/<domain>/<session>/*.jsonl
//   <root>/archive/<id>.md   <root>/pending/<id>.md
//   <root>/meta/index.db  meta/deletions.log  meta/backup/
std::string ltm_dir(const std::string& root, const Meta& m);
// 名称合法性校验（防路径注入）：非空、≤128、仅 [A-Za-z0-9_.-]、不含 ".."
bool valid_name(const std::string& s);
// 版本快照：改动前保存旧正文 + 元数据（meta/versions/<id>/<ts>.md + .meta.json，仅保留最近 keep 份）
bool save_version(const std::string& root, const Meta& m,
                  const std::string& text, int keep = 3);
// 兼容旧签名（无元数据时按默认 meta 保存）
bool save_version(const std::string& root, const std::string& id,
                  const std::string& text, int keep = 3);
bool write_memory(const std::string& root, const Meta& m, const std::string& text);
bool scan_ltm(const std::string& root, std::vector<StoredEntry>& out);
// 通用目录扫描（archive/pending 复用同一 front matter 格式）
bool scan_dir(const std::string& dir, std::vector<StoredEntry>& out);
// 别名抽取：ASCII 连续串（>=3 字符，小写），用于字面提及检测
std::vector<std::string> extract_aliases(const std::string& text);
void log_deletion(const std::string& root, const std::string& id,
                  const std::string& hash, const std::string& topic);

}
