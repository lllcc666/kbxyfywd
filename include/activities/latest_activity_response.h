#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "latest_activity_catalog.h"
#include "latest_activity_types.h"

namespace LatestActivity {
/// 正在等待的回包类型。响应处理器用它区分「本次等待的回包」与「上一轮迟到的回包」：
/// 只有两者一致才放行等待方。否则一个迟到的 sweep_info 回包会在等 sweep/end_game
/// 时提前清掉 waitingResponse，让调用方读到旧的 sweepReady/checkCode 而误判成功。
enum class PendingOp : uint32_t {
    None = 0,
    OpenUi,
    StartGame,
    SweepInfo,
    Sweep,
    EndGame,
    IceRefresh,
    IceHit,
    /// 883 的局内走子。其余活动的过程包由各自状态机处理，808 使用 gameing。
    /// 不回包或回包无意义，所以从来不在等待表里；883 的每一步都要读回包里的新棋盘，
    /// 必须像动作包一样排队等待，否则下一步会拿旧棋盘算走法。
    PlayGame,
};


// A decoded response is a field patch, not a second runtime state. An absent
// field must leave the existing value untouched, including on truncated DTOs.
// The runtime owns atomics, board locks, count generations and waiter release.
struct ResponseFields {
    std::optional<bool> dragonResponseReady;
    std::optional<int> playCount;
    std::optional<int> restTime;
    std::optional<int> bestScore;
    std::optional<int> dragonLastScore;
    std::optional<int> ruleFlag;
    std::optional<bool> startPayloadReady;
    std::optional<int> lastStartResult;
    std::optional<int> checkCode;
    std::optional<int> fruitRandomCode;
    std::optional<int> qiaoRandomCode;
    std::optional<bool> qiaoDropReady;
    std::optional<bool> sweepReady;
    std::optional<int> dragonPreviewScore;
    std::optional<bool> sweepPayloadReady;
    std::optional<bool> sweepRewardEvidence;
    std::optional<bool> endSettled;
    std::optional<bool> endPayloadReady;
    std::optional<bool> endRewardEvidence;
    std::optional<int> lastSweepResult;
    std::optional<int> lastEndResult;
    std::optional<int> dragonSweepScore;
    std::optional<int> dragonEndScore;
    std::optional<int> lastIceProcessResult;
    std::optional<int> advEndScore;
    std::optional<std::array<int, kQiaoDrops>> qiaoDrops;
    std::optional<AdventureBoard> advBoard;
    std::wstring diagnostic;
    bool publishCount = false;
};

ResponseFields DecodeResponse(const LatestActDesc& desc, PendingOp op,
                              const std::vector<uint8_t>& body, std::size_t offset);
}  // namespace LatestActivity
