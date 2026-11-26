#pragma once

#include <windows.h>

#include <cstdint>
#include <vector>

#include "packet_types.h"

// ============================================================================
// 最新活动（周活动小游戏）——按「本周周活动界面实际存在的按钮」筛出的批次
//
// 这些活动共用协议族 OP_CLIENT_ACTIVITY_QINGYANG_NEW（send 1185429 / back
// 1316501），body 编码为「操作字符串 + int32 参数」；差异在各活动的
// 进入操作、结束操作（通常 end_game，也可能是 game_over）、参数字段和结算方式上。
//
// 当前在线 SWF 活动来自刷新后的 weeklyactivity 与 weekly_activities_ui.swf：
//   705 躲躲乐无边      （26110901 / Active20140717Apple）
//   782 摘取果实        （26110902 / Activity20140911PickingFruit）
//   885 王者再临        （26111601 / Active20140724KingBack）
//   882 南瓜VS南瓜王    （26102604 / Active20131024PumpkinsPk）
//   808 欢乐跷跷板      （26103002 / Act808）
//   883 风焰神殿大冒险  （26103001 / Activity20131017Adventure）
//   762 冰冻挑战        （26111604 / Activity20140109Ice）
//
// 只接主流程：进入活动查次数 -> 扫荡或完成一局 -> 回填次数；
// 不展开购买、兑换、领奖、捕捉和场景入口等旁路功能。
//
// 统一流程先按 open_ui/game_info 的权威字段判断次数、冷却和扫荡资格；没有资格时，
// 按 SWF 的 start_game 与结束操作完成一局，再按 AS3 字段顺序发送 sweep。过程包只在
// 反编译结果确认实际发送时实现；本轮 705、782、885 的游戏过程都在客户端本地完成。
// 762 的结束操作是 game_over，且 game_over 前必须发送每日任务包；808/883 保留各自
// 的已验证过程状态机。
// ============================================================================

namespace LatestAct {
constexpr int ACT_APPLE = 705;          ///< 躲躲乐无边
constexpr int ACT_FRUIT = 782;          ///< 摘取果实
constexpr int ACT_KING_BACK = 885;      ///< 王者再临
constexpr int ACT_PUMPKINS_PK = 882;    ///< 南瓜VS南瓜王
constexpr int ACT_QIAO = 808;           ///< 欢乐跷跷板
constexpr int ACT_ADVENTURE = 883;      ///< 风焰神殿大冒险
constexpr int ACT_ICE = 762;            ///< 冰冻挑战

}  // namespace LatestAct

/// 该活动是否由本模块负责（供次数查询/UI 通道判断）。
bool IsLatestActivity(uint32_t activityId);

/// 该活动"进入活动"操作串：多数为 "open_ui"，705/762 使用 "game_info"。
/// 非本模块活动返回 "open_ui"。
const char* GetLatestActivityOpenUIOperation(uint32_t activityId);

/// 次数探针占用该活动的响应通道；已被一键流程占用时返回 false。
/// 探针与一键流程共用同一响应处理器并互相清除等待标志，必须互斥。
bool BeginLatestActivityProbe(uint32_t activityId);
void EndLatestActivityProbe(uint32_t activityId);

/// 单个活动的剩余次数；< 0 表示未知/未获取。
int GetLatestActivityPlayCount(uint32_t activityId);
/// 高 32 位为发布代际，低 32 位为该次成功解析的次数；0 表示从未发布。
uint64_t GetLatestActivityCountSnapshot(uint32_t activityId);

/// 按活动描述符的当前顺序返回本周公开入口，供查询/UI 与一键流程共用。
void GetLatestActivityIds(std::vector<uint32_t>& activityIds);

/// 返回活动描述符中的显示名称；未知 ID 返回“最新活动”。
const wchar_t* GetLatestActivityName(uint32_t activityId);

/// 批量一键执行：单线程顺序处理，每个活动循环到次数耗尽（或冷却/失败）为止，
/// 每轮结束自动把剩余次数回填前端，无需手动刷新。
BOOL StartOneKeyLatestActivitiesPacket(const std::vector<uint32_t>& activityIds);

/// 异步请求停止；工作线程收尾前不允许启动新批次。
void RequestStopLatestActivities();
/// 请求停止并等待工作线程完成收尾；不得在 UI 消息线程调用。
void StopLatestActivities();

/// 响应处理器：由 ACTIVITY_QUERY_BACK + activityId 路由进来。
void ProcessLatestActivityResponse(const GamePacket& packet);
