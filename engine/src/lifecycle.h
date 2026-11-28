#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "tokenizer.h"
#include "embedder.h"

namespace shiguan {

struct StmItem {
    int64_t ts = 0;
    std::string text;
    float imp = 0.0f;
};

// 重要性门控（规则估算）：>=1.0 才入 STM
float estimate_importance(const std::string& text);

// STM：stm/<domain>/<session>.jsonl 追加/读取
bool stm_append(const std::string& root, const std::string& domain,
                const std::string& session, const std::string& text, float imp);
bool stm_load(const std::string& root, const std::string& domain,
              const std::string& session, std::vector<StmItem>& out);

// 5→1 合并：满 5 条触发；cos 贪心聚类，同簇模板式合成为一条 LTM，
// 异簇各自独立转 LTM；完成后清空 STM 文件。返回合并出的 LTM 条数。
int consolidate_stm(const std::string& root, const std::string& db_path,
                    const std::string& domain, const std::string& session,
                    Tokenizer& tok, Embedder& emb,
                    double cluster_tau = 0.55, double dup_threshold = 0.9);

// LTM 写入（supersede 版本链）：与已有条目 cos > dup_threshold →
// 更新正文（新文胜旧文），旧文进入文件历史区，不新建文件。
// 返回：0=失败 1=新建 2=supersede 合并 3=相同 id 跳过（幂等）
int upsert_ltm(const std::string& root, const std::string& db_path,
               const std::string& id, const std::string& domain,
               const std::string& type, float importance, int64_t ttl_sec,
               const std::string& text,
               Tokenizer& tok, Embedder& emb, double dup_threshold = 0.9);

// temp 过期归档：type=temp 且 now-last_read > ttl → archive/<id>.md
int sweep_temp(const std::string& root, const std::string& db_path,
               Tokenizer& tok, Embedder& emb);

// 读取计数：reads+1, last_read=now
bool touch_memory(const std::string& root, const std::string& id);

// 真源→索引全量重建（任一 LTM 变更后调用，索引永远可重建）
bool rebuild_from_disk(const std::string& root, const std::string& db_path,
                       Tokenizer& tok, Embedder& emb);

}
