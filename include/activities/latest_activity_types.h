#pragma once

#include <array>

// Shared protocol shapes and value snapshots, never live execution state.
namespace LatestActivity {
constexpr int kQiaoDrops = 180;
constexpr int kQiaoTypeSlots = 15;   ///< awardNumArr / scoreArr / ACTIVE_TOOL_TOOL_NUM 长度
constexpr int kAdvBoardSlots = 10;
constexpr int kAdvMatchCandidates = 5;
constexpr int kAdvRowSlots = 5;
constexpr int kAdvTypeOddOneOut = 1;  ///< 找出下列机关不同的图案
constexpr int kAdvTypeMatch = 2;      ///< 在下面一行找出与上面相同的图案
constexpr int kAdvTypeArrange = 3;    ///< 移动下面一行机关的位置使顺序与上排一致

struct AdventureBoard {
    std::array<int, kAdvBoardSlots> tiles{};
    int type = 0;
    int score = 0;
    int hp = 0;
    bool ready = false;
};

}  // namespace LatestActivity
