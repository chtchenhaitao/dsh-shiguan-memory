#pragma once
#include <string>
#include "tokenizer.h"
#include "embedder.h"

namespace shiguan {

struct MigrateStats { int imported = 0, merged = 0, failed = 0; };

// 迁移流水线 v1：JSONL → 真源 Markdown + 可重建索引 + 向量。
// 分类：domain/type 直接来自 JSONL；cluster 暂取 domain（HAC 在阶段 7）。
// 去重：与已有条目余弦相似度 > dup_threshold → supersede 合并（更新正文），不新建。
MigrateStats migrate_jsonl(const std::string& root, const std::string& db_path,
                           const std::string& jsonl_path,
                           Tokenizer& tok, Embedder& emb,
                           double dup_threshold = 0.9);

// 旧插件 Markdown 记忆导入（mem_migrate）：按 "- [日期] ..." 或 "- ..." 切分条目，
// 去日期前缀，逐条 upsert（θ_dup 去重）。dryrun=仅解析报告不写库。
struct MdImportStats { int entries = 0, imported = 0, merged = 0, failed = 0; bool dryrun = false; };
MdImportStats import_md(const std::string& root, const std::string& db_path,
                        const std::string& file, const std::string& domain,
                        const std::string& type, float importance, bool dryrun,
                        Tokenizer& tok, Embedder& emb);

}
