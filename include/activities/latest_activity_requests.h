#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include "latest_activity_catalog.h"
#include "latest_activity_types.h"

namespace LatestActivity {
// Only the values needed to encode a normal settlement. A null GameInput is
// the existing stale-session cleanup path; it must retain the empty-game shape.
struct GameInput {
    int fruitRandomCode = 0;
    int qiaoRandomCode = 0;
    int qiaoScore = 0;
    bool qiaoAwardReady = false;
    std::array<int, kQiaoTypeSlots> qiaoAwardNum{};
};

int QiaoCheckCode(int randomCode, int seed, uint32_t userId);
std::vector<int32_t> BuildEndGameBody(const LatestActDesc& desc, int seed,
                                      const GameInput* input, uint32_t userId);
std::vector<int32_t> BuildStartGameBody(const LatestActDesc& desc, int ruleFlag);
std::vector<int32_t> SolveAdvMove(int type, const std::array<int, kAdvBoardSlots>& board);
}  // namespace LatestActivity
