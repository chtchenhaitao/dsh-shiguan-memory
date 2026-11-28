#pragma once
#include <string>
#include "store.h"
#include "tokenizer.h"
#include "embedder.h"

namespace shiguan {

// 史书式压缩阶梯（关键 token 白名单：数字/ASCII/路径原样保留）
// L0=原文；L1=去修饰骨架；L2=关键句摘取；L3=摘要行
std::string simplify_level(const std::string& text, int level);

// 遗忘调度：rule/user 豁免返回 0；否则未读时长超过阈值（读取次数强化记忆）时压一级
int schedule_level(const Meta& m, int64_t now, double tau_forget_hours = 168.0);

struct ForgetStats { int compressed = 0, archived = 0, exempt = 0, touched = 0; };

// 一轮遗忘执行（janitor）：压缩保真度低于 θ_del → 归档（不真删）
ForgetStats apply_forgetting(const std::string& root, const std::string& db_path,
                             Tokenizer& tok, Embedder& emb,
                             double theta_del = 0.6, double tau_forget_hours = 168.0);

}
