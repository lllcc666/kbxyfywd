#include "latest_activity_catalog.h"
#include "latest_activities.h"
#include "packet_protocol.h"

namespace LatestActivity {
namespace {
constexpr int kResistTargetScore = 3000;
// 列：id, name, openUiOp, endOp, targetScore, passScore, playable
// 705/782/885 的过程在客户端本地完成；808/883/762/889 保留已核对的主线，
// 678 不满足自动扫荡的本地闸门，只提供次数查询。
// 705 的 500 是 AppleData.maxScore；782 的 400 沿用其历史配置口径；885 的成绩上限
// 来自活动配置，入口只提供 finishedNum/flag0，故用成功标志位作为扫荡闸门。
const ActivityCatalog kActivities{{
    {LatestAct::ACT_APPLE, L"躲躲乐无边", "game_info", "end_game", 500, 0, true},
    {LatestAct::ACT_FRUIT, L"摘取果实", "open_ui", "end_game", 400, 0, true},
    {LatestAct::ACT_KING_BACK, L"王者再临", "open_ui", "end_game", 0, 0, true},
    {LatestAct::ACT_QIAO, L"欢乐跷跷板", "open_ui", "end_game", 0, 0, true},
    {LatestAct::ACT_ADVENTURE, L"风焰神殿大冒险", "game_info", "end_game", 0, 0, true},
    {LatestAct::ACT_ICE, L"冰冻挑战", "game_info", "game_over", 0, 0, true},
    {LatestAct::ACT_DRAGON_CONFERENCE, L"引导通行", "open_ui", "end_game", kDragonMaxScore, kDragonMaxScore, true},
    // 678进入包没有历史成绩/成功标志，只接只读次数查询。
    {LatestAct::ACT_RESIST_INVASION, L"抵御入侵行动", "game_info", "end_game", kResistTargetScore, kResistTargetScore, false},
}};

}  // namespace

const ActivityCatalog& Activities() { return kActivities; }

const LatestActDesc* FindDesc(uint32_t activityId) {
    for (const auto& desc : Activities()) {
        if (desc.id == activityId) {
            return &desc;
        }
    }
    return nullptr;
}


uint32_t ActivitySendOpcode() { return Opcode::ACTIVITY_QINGYANG_NEW_SEND; }
}  // namespace LatestActivity

using namespace LatestActivity;
void GetLatestActivityIds(std::vector<uint32_t>& activityIds) {
    activityIds.clear();
    activityIds.reserve(static_cast<std::size_t>(kActivityNum));
    for (const LatestActDesc& desc : Activities()) {
        activityIds.push_back(desc.id);
    }
}

const wchar_t* GetLatestActivityName(uint32_t activityId) {
    const LatestActDesc* desc = FindDesc(activityId);
    return desc ? desc->name : L"最新活动";
}

const char* GetLatestActivityOpenUIOperation(uint32_t activityId) {
    const LatestActDesc* desc = FindDesc(activityId);
    return desc ? desc->openUiOp : "open_ui";
}
