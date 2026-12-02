#include "latest_activity_requests.h"

#include <algorithm>

namespace LatestActivity {
namespace {
// 在 body 末尾补 n 个 0，满足奖励数组的固定字段长度。
void AppendZeros(std::vector<int32_t>& body, int count) {
    body.insert(body.end(), static_cast<std::size_t>(count), 0);
}
int MaskedCheckCode(int seed, uint32_t userId) {
    if (seed <= 0) {
        return 0;
    }
    return seed & static_cast<int>(userId % static_cast<uint32_t>(seed));
}

}  // namespace

// 808 的 checkCode 不走 & 掩码，而是连乘：
//   randomCode * (uid % 1000) * (checkCode + 1)
// （KBQiaoControl.sendGaming:58 与 sendEndGame:67 是同一个式子）。
// AS3 的 int 乘法按 32 位回绕，这里用 uint32_t 算完再转回 int，语义一致。
// randomCode 为 0（没开局成功）时结果必为 0，服务端会判校验失败，
// 所以调用方要先确认 randomCode 非 0。
int QiaoCheckCode(int randomCode, int seed, uint32_t userId) {
    if (randomCode <= 0 || userId == 0) {
        return 0;
    }
    const uint32_t value = static_cast<uint32_t>(randomCode) * (userId % 1000u) *
                           static_cast<uint32_t>(seed + 1);
    return static_cast<int>(value);
}

// ---------------------------------------------------------------------------
// end_game 参数构造（各活动 body 不同，依据各自发送处）
//
// seed 与 userId 由运行层显式传入：关闭「上一局残留会话」时必须
// 强制用 0（见 CloseStaleSession 的说明）。
// state 同理：关残留会话时传 nullptr，按空局处理；正常结算时传当前状态。
// ---------------------------------------------------------------------------
std::vector<int32_t> BuildEndGameBody(const LatestActDesc& desc, int seed,
                                      const GameInput* state, uint32_t userId) {
    const int score = desc.targetScore;

    switch (desc.id) {
        case LatestAct::ACT_DRAGON_CONFERENCE:
            // GameView:285-293，正常400积分；残留局score/isPass均为0。
            return {MaskedCheckCode(seed, userId), state ? kDragonMaxScore : 0, state ? 1 : 0};
        case LatestAct::ACT_APPLE:
            // Apple GameControl: [end_game, score, checkCode]；checkCode 不做掩码。
            return {state != nullptr && score > 0 ? score : 0, seed};

        case LatestAct::ACT_FRUIT:
            // GameView: [end_game, 0, score, randomCode * (uid % 1000) * (checkCode + 1)]。
            return {0, state != nullptr && score > 0 ? score : 0,
                    QiaoCheckCode(state ? state->fruitRandomCode : 0, seed, userId)};

        case LatestAct::ACT_KING_BACK:
            // GameControl: [end_game, checkCode & (uid % checkCode), score, isPass]。
            // 过程全在客户端本地，提交完整通关标志。
            // GameUI.as:118/121 初始时间和生命均为100；不操作直到超时，
            // GameControl.as:53-59 按 2 * restLife 补分，再以 isPass=1 结算。
            return {MaskedCheckCode(seed, userId), state != nullptr ? kKingBackTimeoutScore : 0,
                    state != nullptr ? 1 : 0};

        case LatestAct::ACT_QIAO: {
            // [end_game, 0, checkCode, score, 15 项奖励计数]
            // KBQiaoControl.sendEndGame:62-76：list = [END_GAME, 0, checkCode, score]，
            // 再把 awardNumArr 的 15 项逐个接上；checkCode 是乘法变换（见 QiaoCheckCode）。
            // score 传的是 scoreArr[14]（KBBatttleView.as:491），也就是本次接到的计分怪
            // 数量，不是 desc.targetScore——808 的 max_score = 55 只是展示值。
            // state 为空（关残留会话）时按「0 分 + 15 项 0」这个合法空局发，shape 仍要完整：
            // 服务端按定长字段解包，缺字段的包会被当成坏包丢弃，关不掉残留会话。
            std::vector<int32_t> body{0, QiaoCheckCode(state ? state->qiaoRandomCode : 0, seed, userId)};
            body.push_back(state ? state->qiaoScore : 0);
            if (state != nullptr && state->qiaoAwardReady) {
                body.insert(body.end(), state->qiaoAwardNum.begin(), state->qiaoAwardNum.end());
            } else {
                AppendZeros(body, kQiaoTypeSlots);
            }
            return body;
        }

        case LatestAct::ACT_ICE:
            // [game_over]：KBIceSendAction.as 无业务参数。
            return {};

        case LatestAct::ACT_ADVENTURE:
            // [end_game, endFlag]：正常超时或主动退出时使用 0；
            // 成绩由 play_game 累计，客户端结算请求不包含目标分。
            return {0};

        default:
            return {score};
    }
}

// ---------------------------------------------------------------------------
// start_game 参数构造
// ---------------------------------------------------------------------------
std::vector<int32_t> BuildStartGameBody(const LatestActDesc& desc, int ruleFlag) {
    switch (desc.id) {
        case LatestAct::ACT_DRAGON_CONFERENCE:
            return {ruleFlag}; // MainView:226-229 / RuleView:70-73
        case LatestAct::ACT_APPLE:
            // EntryControl: [start_game, promptFlag]。
            return {ruleFlag};
        case LatestAct::ACT_FRUIT:
            // MainView: [start_game, ruleFlag]。
            return {ruleFlag};
        case LatestAct::ACT_KING_BACK:
            // EntryControl: [start_game, promptFlag]。
            return {ruleFlag};
        case LatestAct::ACT_QIAO:
            // [start_game, popRule]，KBQiaoControl.sendStartGame:47-51：
            //   popRule = KBDataCenter.instance.isPop = open_ui 的第 8 个 int。
            return {ruleFlag};
        case LatestAct::ACT_ICE:
            // [start_game]：KBIceSendAction.as 不附加参数。
            return {};
        case LatestAct::ACT_ADVENTURE:
            // game_info.isPop=0只决定先显示说明，不是本次开始请求的最终参数。
            // KBBatttleView.init将info.mc置于第1帧，startBtnHandler默认设置
            // ruleIntroduce=1后才toStart；isPop=1则直接沿用1开局。
            // 对齐该默认路径及手动正常对局抓包start_game [1]。
            return {1};
        default:
            return {};
    }
}

// 每次只按最新服务端棋盘提交一个动作；排列题可以需要多次交换。
std::vector<int32_t> SolveAdvMove(int type, const std::array<int, kAdvBoardSlots>& b) {
    switch (type) {
        case kAdvTypeOddOneOut: {
            int uniqueIndex = -1;
            for (int i = 0; i < kAdvBoardSlots; ++i) {
                int same = 0;
                for (int value : b) if (value == b[static_cast<std::size_t>(i)]) ++same;
                if (same == 1) {
                    if (uniqueIndex >= 0) return {};
                    uniqueIndex = i;
                } else if (same != kAdvBoardSlots - 1) {
                    return {};
                }
            }
            return uniqueIndex >= 0 ? std::vector<int32_t>{uniqueIndex + 1, 0}
                                    : std::vector<int32_t>{};
        }
        case kAdvTypeMatch: {
            int match = -1;
            for (int i = 1; i <= kAdvMatchCandidates; ++i) {
                if (b[static_cast<std::size_t>(i)] == b[0]) {
                    if (match >= 0) return {};
                    match = i;
                }
            }
            return match >= 0 ? std::vector<int32_t>{match + 1, 0}
                              : std::vector<int32_t>{};
        }
        case kAdvTypeArrange: {
            std::array<int, kAdvRowSlots> target{}, current{};
            std::copy_n(b.begin(), kAdvRowSlots, target.begin());
            std::copy_n(b.begin() + kAdvRowSlots, kAdvRowSlots, current.begin());
            auto sortedTarget = target;
            auto sortedCurrent = current;
            std::sort(sortedTarget.begin(), sortedTarget.end());
            std::sort(sortedCurrent.begin(), sortedCurrent.end());
            if (sortedTarget != sortedCurrent) return {};
            // AS3 每次提交两个下排槽号，不要求一次交换就整排归位。
            // 只修正首个错位，下一步重新使用回包；不预发剩余交换。
            for (int i = 0; i < kAdvRowSlots; ++i) {
                if (target[static_cast<std::size_t>(i)] == current[static_cast<std::size_t>(i)]) continue;
                for (int j = i + 1; j < kAdvRowSlots; ++j) {
                    if (current[static_cast<std::size_t>(j)] == target[static_cast<std::size_t>(i)] &&
                        current[static_cast<std::size_t>(j)] != target[static_cast<std::size_t>(j)]) {
                        return {kAdvRowSlots + i + 1, kAdvRowSlots + j + 1};
                    }
                }
                return {};
            }
            return {};
        }
        default:
            return {};
    }
}

}  // namespace LatestActivity
