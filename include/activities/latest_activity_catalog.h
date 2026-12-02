#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include "latest_activity_ids.h"

// Immutable activity definitions only; no runtime state is exposed here.
namespace LatestActivity {
struct LatestActDesc {
    uint32_t id;
    const wchar_t* name;
    const char* openUiOp;   ///< 进入活动操作串：open_ui 或 game_info
    const char* endOp;      ///< 结束操作串：通常 "end_game"，762 使用 "game_over"
    int targetScore;        ///< 走游戏流程时提交的目标分（= 各自满分）
    /// 扫荡门槛用的「上限最高分」，与历史统一标准 ShouldAutoSweep(bestScore, passScore)
    /// 的第二个参数同义：历史成绩达到它才允许直接扫荡。0 表示该活动没有上限最高分
    /// 常量，门槛退化为进入包里的「今天成功打完过一局」标志位（如 808）。
    int passScore;
    /// 是否满足自动执行的准入条件；false 时仅保留只读次数查询。
    bool playable;
};


constexpr int kDragonMaxScore = 400; // 官方规则：单局最多400积分。
constexpr int kKingBackTimeoutScore = 200; // GameUI 初始生命100，超时加2*restLife。
constexpr std::size_t kActivityNum = 8;
using ActivityCatalog = std::array<LatestActDesc, kActivityNum>;
const ActivityCatalog& Activities();
const LatestActDesc* FindDesc(uint32_t activityId);
uint32_t ActivitySendOpcode();
}  // namespace LatestActivity
