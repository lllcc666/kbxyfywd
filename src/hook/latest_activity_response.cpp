#include "latest_activity_response.h"
#include "byte_reader.h"
#include "hook_shared.h" // ReadPacketString preserves the existing string wire format.

namespace LatestActivity {
namespace {
constexpr size_t kDragonOpenInts = 16;
constexpr size_t kDragonStartInts = 3;
constexpr size_t kDragonEndInts = 8;
constexpr size_t kDragonSweepInts = 9;
constexpr size_t kDragonSweepInfoInts = 5;
constexpr size_t kResistInfoInts = 5;
constexpr size_t kIceGameInfoBytes = 7 * sizeof(int32_t);
constexpr size_t kIceEndBytes = 6 * sizeof(int32_t);
constexpr size_t kIceSweepInfoRewardBytes = 3 * sizeof(int32_t);
constexpr size_t kIceSweepResultBytes = 5 * sizeof(int32_t);
constexpr size_t kAppleSettlementInts = 7; // two opaque + medal/exp/coin/score/best
constexpr size_t kFruitEndSettlementInts = 6;   // two opaque + three rewards + score
constexpr size_t kFruitSweepSettlementInts = 7; // three opaque + three rewards + score
constexpr size_t kKingBackSweepSettlementInts = 9; // rest/cooldown/sweep/finished/score/rewards/isFirst
constexpr size_t kKingBackEndSettlementInts = 8;   // end omits sweepNum
constexpr size_t kQiaoSweepFixedInts = 7;       // playCount/cooldown/rewards/rewardNum

// ---------------------------------------------------------------------------
// open_ui / game_info 字段解析（各活动偏移不同，依据各自 Model.as）
// ---------------------------------------------------------------------------
void ParseOpenUI(const LatestActDesc& desc, ResponseFields& fields,
                 const std::vector<uint8_t>& body, size_t offset) {
    ByteReader reader(body, offset);
    auto read = [&]() -> int { return reader.I32(); };

    switch (desc.id) {
        case LatestAct::ACT_DRAGON_CONFERENCE: {
            fields.dragonResponseReady = false;
            // ActiveModel:56-76，无result前导，共16int；截断包不发布字段。
            if (reader.Remaining() < kDragonOpenInts * sizeof(int32_t)) return;
            const int count = read();
            const int cooldown = read();
            reader.I32(); reader.I32(); reader.I32(); // buyCnt/bubbleNum/passCount
            const int rule = read();
            reader.I32(); // isMoveControl
            const int best = read();
            const int last = read();
            for (int i = 0; i < 3; ++i) reader.I32(); // passList[3]
            reader.I32(); // passFlag
            reader.I32(); reader.I32(); reader.I32(); // catchData.id/limit_list[2]
            if (!reader.ok() || count < 0 || best < 0 || last < 0) return;
            fields.playCount = count;
            fields.restTime = cooldown;
            fields.bestScore = best;
            fields.dragonLastScore = last;
            fields.ruleFlag = rule;
            fields.dragonResponseReady = true;
            break;
        }
        case LatestAct::ACT_RESIST_INVASION: {
            // ActiveModel:56-74，result+playCount/restTime/ruleFlag/isMoveControl。
            if (reader.Remaining() < sizeof(int32_t)) return;
            if (read() != 0 || reader.Remaining() < (kResistInfoInts - 1) * sizeof(int32_t)) return;
            const int count = read();
            const int cooldown = read();
            const int rule = read();
            reader.I32(); // isMoveControl
            if (!reader.ok() || count < 0) return;
            fields.playCount = count;
            fields.restTime = cooldown;
            fields.ruleFlag = rule;
            break;
        }
        case LatestAct::ACT_APPLE: {
            // AppleModel:60-87 还读取 catch_list[1] 和 award_list；必须先验证
            // 完整 DTO 再发布次数，否则截断的尾表也会被误当成可信进入回包。
            if (reader.Remaining() < sizeof(int32_t)) return;
            if (read() != 0) {
                fields.playCount = -1;
                return;
            }
            constexpr size_t kAppleEntryFixedInts = 10; // result 后的六项、catch 三项及 award_len
            if (reader.Remaining() < kAppleEntryFixedInts * sizeof(int32_t)) return;
            const int playCount = read();
            const int restTime = read();
            reader.I32();                  // isPop（AS3 不把它用于 start_game）
            const int passCount = read();  // pass_cnt: 已成功完成的次数
            reader.I32();                  // isFirstTime
            reader.I32();                  // totalBadgeNum
            reader.I32();                  // catch_list[0].id
            reader.I32();                  // catch_list[0].limit
            reader.I32();                  // catch_list[0].maxLimit
            const int awardCount = read();
            if (awardCount < 0 ||
                static_cast<size_t>(awardCount) > reader.Remaining() / (2 * sizeof(int32_t))) return;
            for (int i = 0; i < awardCount; ++i) {
                reader.I32();              // award_list[i].index
                reader.I32();              // award_list[i].status
            }
            if (!reader.ok()) return;
            fields.playCount = playCount;
            fields.restTime = restTime;
            fields.bestScore = passCount;
            fields.ruleFlag = 1;            // AppleModel:90 ActiveCommonData.promptFlag = 1
            break;
        }

        case LatestAct::ACT_FRUIT:
            // ActiveModel: playCount, restTime, bubbleNum, canSweep, ruleFlag,
            // buyPlayCount, isMoveControl, evoList[3], catchId, catchList[2]。
            if (reader.Remaining() < 13 * sizeof(int32_t)) return;
            fields.playCount = read();
            fields.restTime = read();
            reader.I32();                  // bubbleNum
            fields.bestScore = read();      // canSweep
            fields.ruleFlag = read();       // start_game ruleFlag
            reader.I32();                  // buyPlayCount
            reader.I32();                  // isMoveControl
            reader.I32(); reader.I32(); reader.I32(); // evoList
            reader.I32();                  // catchId
            reader.I32(); reader.I32();     // catchList
            break;

        case LatestAct::ACT_KING_BACK: {
            // KingBackModel: restPlayCount, restCdTime, lesCnt, totalBadgeNum,
            // finishedNum, promptFlag, flag0, bestRecored, flagVip, awards[3],
            // awardFlag, catchId, catchList[2]。
            if (reader.Remaining() < 16 * sizeof(int32_t)) return;
            fields.playCount = read();
            fields.restTime = read();
            reader.I32();                  // lesCnt
            reader.I32();                  // totalBadgeNum
            const int finishedNum = read();
            fields.ruleFlag = read();       // promptFlag
            const int flag0 = read();
            const int bestRecord = read();
            reader.I32();                  // flagVip
            reader.I32(); reader.I32(); reader.I32(); // awards
            reader.I32();                  // awardFlag
            reader.I32();                  // catchId
            reader.I32(); reader.I32();     // catchList
            // 885 没有客户端固定满分常量；finishedNum/flag0/bestRecord 共同
            // 表示已经完成过至少一局，使用它们作为本地扫荡闸门。
            fields.bestScore = bestRecord > 0 ? bestRecord : (finishedNum > 0 || flag0 > 0 ? 1 : 0);
            break;
        }

        case LatestAct::ACT_QIAO:
            // playCount, restCdTime, medalNum, historyBestScore, catchNum,
            // isBuy, maxNum, isPop（KBQiaoModel.decodeOpenUI:101-121）
            if (reader.Remaining() < 8 * sizeof(int32_t)) return;
            fields.playCount = read();     // playCount
            fields.restTime = read();      // restCdTime
            reader.I32();                  // medalNum
            fields.bestScore = read();     // historyBestScore -> 扫荡门槛
            reader.I32();                  // catchNum
            reader.I32();                  // isBuy
            reader.I32();                  // maxNum
            fields.ruleFlag = read();      // isPop -> start_game 的参数
            break;

        case LatestAct::ACT_ICE: {
            // KBIceModel.as: result, restPlayCount, restCdTime, totalBadgeNum,
            // catchId, catchList[0], catchList[1]. catchId 只保留为协议字段，
            // AS3 没有消费者，不能用它作为历史成绩或扫荡门槛。
            if (reader.Remaining() < kIceGameInfoBytes) return;
            const int result = read();
            if (result != 0) {
                fields.playCount = -1;
                fields.restTime = 0;
                return;
            }
            fields.playCount = read();
            fields.restTime = read();
            reader.I32(); // totalBadgeNum
            reader.I32(); // catchId
            reader.I32(); // catchList[0]
            reader.I32(); // catchList[1]
            break;
        }

        case LatestAct::ACT_ADVENTURE:
            // result, playCount, coolTimeLeft, bestScore, isPop
            // （KBAdventureModel.decodeOpenUI:244-256，共 5 个 int，后面没有别的字段）
            // AS3 自己不判 result，照抄：次数为 0 时由流程层按「今日次数已用完」收尾。
            {
                read();                   // result（AS3 未使用）
                const int count = read(); // playCount -> restCount
                const int cooldown = read();
                const int bestScore = read();
                const int ruleFlag = read();
                if (!reader.ok() || count < 0) return;
                fields.playCount = count;
                fields.restTime = cooldown;
                fields.bestScore = bestScore;
                fields.ruleFlag = ruleFlag;
            }
            break;

        default:
            return;
    }
    fields.publishCount = reader.ok() && fields.playCount && *fields.playCount >= 0;
}

// start_game 的响应字段按每个活动的 AS3 Model 单独消费，不能套用统一 DTO：
// 762 冰冻挑战是 result + 一个被 AS3 读取后丢弃的 opaque int，没有 checkCode；
// 883 棋盘活动的 start_game DTO 也没有 checkCode；其余活动才按各自反编译结果读取校验字段。
// 808 的 randomCode 与 checkCode 必须分别保留；漏读或错位会让 end_game/gameing 校验失败。
bool IsValidAdvBoard(int type, int length) {
    if (type == kAdvTypeOddOneOut || type == kAdvTypeArrange) return length == kAdvBoardSlots;
    if (type == kAdvTypeMatch) return length >= kAdvMatchCandidates + 1 && length <= kAdvBoardSlots;
    return false;
}

void ParseStartGame(const LatestActDesc& desc, ResponseFields& fields,
                    const std::vector<uint8_t>& body, size_t offset) {
    const size_t size = body.size();
    ByteReader reader(body, offset);
    if (desc.id == LatestAct::ACT_ICE || desc.id == LatestAct::ACT_DRAGON_CONFERENCE) {
        fields.startPayloadReady = false;
    }
    if (desc.id == LatestAct::ACT_DRAGON_CONFERENCE) fields.dragonResponseReady = false;
    if (offset + 4 > size) return;
    if (desc.id == LatestAct::ACT_DRAGON_CONFERENCE) {
        fields.dragonResponseReady = false;
        const int result = reader.I32();
        if (result != 0) {
            if (!reader.ok()) return;
            fields.lastStartResult = result; // AS3:10在游戏中，11冷却，12次数不足
            fields.dragonResponseReady = true;
            return;
        }
        if (reader.Remaining() < (kDragonStartInts - 1) * sizeof(int32_t)) return;
        reader.I32(); // opaque
        const int seed = reader.I32();
        if (!reader.ok()) return;
        fields.checkCode = seed;
        fields.lastStartResult = result;
        fields.startPayloadReady = true;
        fields.dragonResponseReady = true;
        return;
    }
    const int result = reader.I32();
    fields.lastStartResult = result;
    if (result != 0) return;                      // result != 0 视为开局失败
    // 注意：reader.I32() 内部已经推进 offset，不能再无条件补一次；
    // 各活动只在自己的 AS3 字段布局中跳过 opaque 字段。

    // Apple(705): result + opaque int + checkCode（AppleModel:96-103）。
    if (desc.id == LatestAct::ACT_APPLE) {
        if (reader.Remaining() < 2 * sizeof(int32_t)) return;
        reader.I32(); // AS3 丢弃的 opaque 字段
        fields.checkCode = reader.I32();
        fields.startPayloadReady = reader.ok();
        return;
    }

    // 摘取果实(782): result + opaque int + randomCode + checkCode。
    if (desc.id == LatestAct::ACT_FRUIT) {
        if (reader.Remaining() < 3 * sizeof(int32_t)) return;
        reader.I32(); // AS3 丢弃的 opaque 字段
        fields.fruitRandomCode = reader.I32();
        fields.checkCode = reader.I32();
        fields.startPayloadReady = reader.ok();
        return;
    }

    // 王者再临(885): result + restPlayCount + checkCode，没有通用 opaque 字段。
    if (desc.id == LatestAct::ACT_KING_BACK) {
        if (reader.Remaining() < 2 * sizeof(int32_t)) return;
        fields.playCount = reader.I32();
        fields.checkCode = reader.I32();
        fields.startPayloadReady = reader.ok();
        return;
    }

    // 冰冻挑战的 start_game 只有 result + 一个 AS3 丢弃的 int，没有 checkCode。
    if (desc.id == LatestAct::ACT_ICE) {
        if (reader.Remaining() < sizeof(int32_t)) {
            fields.startPayloadReady = false;
            return;
        }
        reader.I32(); // AS3 读取后丢弃的 opaque 字段
        fields.startPayloadReady = reader.ok();
        return;
    }

    // 808 的 start_game 回包不是「result + 一个丢弃字段 + checkCode」那种形状：
    // KBQiaoModel.decodeStartGame:123-149 是 result, playCount, randomCode,
    // checkcode，然后跟 180 项掉落表。走出去下面的通用分支会把 randomCode 当成
    // checkCode——结算校验式是 randomCode * (uid % 1000) * (checkCode + 1)
    // （KBQiaoControl.sendGaming:53-60），拿错就是每一局都被判校验失败。
    // 掉落表必须整张读进来（结算要按类型报计数器），所以开局成功以读满 180 项为准。
    if (desc.id == LatestAct::ACT_QIAO) {
        if (offset + 12 > size) return;
        fields.playCount = reader.I32();           // playCount
        fields.qiaoRandomCode = reader.I32();      // randomCode
        fields.checkCode = reader.I32();           // checkcode
        fields.qiaoDropReady = false;
        fields.qiaoDrops.emplace().fill(0);
        int drops = 0;
        for (; drops < kQiaoDrops && reader.Remaining() >= sizeof(int32_t); ++drops) {
            (*fields.qiaoDrops)[static_cast<std::size_t>(drops)] = reader.I32();
        }
        fields.qiaoDropReady = (drops == kQiaoDrops);
        return;
    }

    // 883 的开局棋盘由服务端直接下发，没有 checkCode。
    if (desc.id == LatestAct::ACT_ADVENTURE) {
        AdventureBoard board;
        const int count = reader.I32();
        board.score = reader.I32();
        board.hp = reader.I32();
        board.type = reader.I32();
        const int boardLen = reader.I32();
        if (!reader.ok() || count < 0 || board.hp < 0 ||
            !IsValidAdvBoard(board.type, boardLen) ||
            static_cast<size_t>(boardLen) > reader.Remaining() / sizeof(int32_t)) return;
        for (int i = 0; i < boardLen; ++i) {
            board.tiles[static_cast<std::size_t>(i)] = reader.I32();
        }
        if (!reader.ok()) return;
        board.ready = true;
        fields.advBoard = board;
        fields.playCount = count;
        return;
    }
}

// 883 的每次走棋都要读取完整 DTO，再原子发布下一张棋盘。
void ParsePlayGame(ResponseFields& fields, const std::vector<uint8_t>& body, size_t offset) {
    ByteReader reader(body, offset);
    AdventureBoard board;
    const int result = reader.I32();
    board.score = reader.I32();
    board.hp = reader.I32();
    board.type = reader.I32();
    const int boardLen = reader.I32();
    // decodeGameMove 对所有结果都读取并发布棋盘，答错同样返回新题面。
    if (!reader.ok() || board.hp < 0 || boardLen < 0 ||
        static_cast<size_t>(boardLen) > reader.Remaining() / sizeof(int32_t)) return;
    for (int i = 0; i < boardLen; ++i) {
        const int tile = reader.I32();
        if (i < kAdvBoardSlots) board.tiles[static_cast<std::size_t>(i)] = tile;
    }
    const int toolLen = reader.I32();
    if (!reader.ok() || toolLen < 0 ||
        static_cast<size_t>(toolLen) > reader.Remaining() / sizeof(int32_t)) return;
    for (int i = 0; i < toolLen; ++i) reader.I32();
    reader.I32();  // xz；奖励由服务端累计，不需回传
    // 手动正常对局的成功回包在xz后结束；AS3的iAwardLen没有消费者。
    // 仅在存在尾数据时尝试读取；缺省不能使完整题面被当成截断包丢弃。
    if (result == 1 && reader.Remaining() != 0) reader.I32();  // 可选iAwardLen
    if (!reader.ok()) return;
    // 生命耗尽时不再求解，空棋盘也必须发布，让执行方走结束流程。
    // 活着时仍保留题面形状校验，不能用补零数据发送一个猜出的答案。
    board.ready = board.hp == 0 || IsValidAdvBoard(board.type, boardLen);
    if (!board.ready) {
        fields.diagnostic = L"走子回包题面不支持（result=" +
               std::to_wstring(result) + L"，type=" + std::to_wstring(board.type) +
               L"，len=" + std::to_wstring(boardLen) + L"）";
    }
    fields.advBoard = board;
}

// sweep_info 响应：判断是否放行扫荡（各活动首个语义字段不同）。
void ParseSweepInfo(const LatestActDesc& desc, ResponseFields& fields,
                    const std::vector<uint8_t>& body, size_t offset) {
    const size_t size = body.size();
    ByteReader reader(body, offset);
    if (desc.id == LatestAct::ACT_DRAGON_CONFERENCE) {
        fields.sweepReady = false;
        fields.dragonResponseReady = false;
    }
    if (offset + 4 > size) return;

    const int first = reader.I32();
    if (desc.id == LatestAct::ACT_DRAGON_CONFERENCE) {
        fields.dragonResponseReady = false;
        // ActiveModel:149-167，不按result分类，完整读取maxScore及三项奖励。
        if (reader.Remaining() < (kDragonSweepInfoInts - 1) * sizeof(int32_t)) return;
        const int best = reader.I32();
        reader.I32(); reader.I32(); reader.I32(); // 三项奖励；库存上限时可以全为0
        if (!reader.ok()) return;
        (void)first; // 不是start_game的错误枚举
        fields.dragonPreviewScore = best;
        fields.sweepReady = best >= kDragonMaxScore;
        fields.dragonResponseReady = true;
        return;
    }
    switch (desc.id) {
        case LatestAct::ACT_APPLE:
            // AppleModel.sweep_info: medal；medal>0 时再读 end_type 与两项奖励。
            fields.sweepReady = false;
            if (first > 0 && reader.Remaining() >= 3 * sizeof(int32_t)) {
                reader.I32(); // end_type
                reader.I32(); // exp/reward
                reader.I32(); // coin/reward
                fields.sweepReady = reader.ok();
            }
            break;
        case LatestAct::ACT_FRUIT:
            // ActiveModel.sweep_info: result=0 后读三项奖励。
            if (first != 0 || reader.Remaining() < 3 * sizeof(int32_t)) {
                fields.sweepReady = false;
                break;
            }
            reader.I32(); reader.I32(); reader.I32();
            fields.sweepReady = reader.ok();
            break;
        case LatestAct::ACT_KING_BACK:
            // KingBackModel.sweep_info: result 0/4 后读 score/medal/exp/coin。
            if ((first != 0 && first != 4) || reader.Remaining() < 4 * sizeof(int32_t)) {
                fields.sweepReady = false;
                break;
            }
            reader.I32(); reader.I32(); reader.I32(); reader.I32();
            fields.sweepReady = reader.ok();
            break;
        case LatestAct::ACT_ICE:
            // KBIceModel.as: result 后仅在成功时读取 medal/exp/coin。
            if (first != 0) {
                fields.sweepReady = false;
                break;
            }
            if (reader.Remaining() < kIceSweepInfoRewardBytes) {
                fields.sweepReady = false;
                break;
            }
            reader.I32(); // medal
            reader.I32(); // exp
            reader.I32(); // coin
            fields.sweepReady = reader.ok();
            break;
        case LatestAct::ACT_QIAO: {
            // KBQiaoModel.decodeSweepInfo:369-430：只有 result=0 才消费
            // medal/exp/coin/rewardNum 与奖励对；1/2/3 分别是无历史成绩、次数不足、冷却。
            fields.sweepReady = false;
            if (first != 0 || reader.Remaining() < 4 * sizeof(int32_t)) {
                break;
            }
            reader.I32(); // medal
            reader.I32(); // exp
            reader.I32(); // coin
            const int rewardNum = reader.I32();
            if (rewardNum < 0 ||
                static_cast<size_t>(rewardNum) > reader.Remaining() / (2 * sizeof(int32_t))) {
                break;
            }
            for (int i = 0; i < rewardNum; ++i) {
                reader.I32(); // awardIdx
                reader.I32(); // awardCount
            }
            fields.sweepReady = reader.ok();
            break;
        }
        case LatestAct::ACT_ADVENTURE: {
            // 883 KBAdventureModel.decodeSweepInfo:449-476 有**两个**前导 int：
            // code 与 result，只有 code == 0 且 result ∈ {0,4} 才继续读
            // medal/exp/coin、才允许开扫荡窗；否则弹
            // 「需要成功进行一局游戏才可以扫荡哦！」。
            // 这是本模块唯一一个首字段不是结果码的派发：first 是 code，
            // 结果码必须再读一个 int 才拿得到。
            fields.sweepReady = false;
            if (offset + 4 > size) {
                break;
            }
            const int result = reader.I32();
            fields.sweepReady = (first == 0 && (result == 0 || result == 4));
            break;
        }
        default:
            fields.sweepReady = false;
            break;
    }
}

// 889 end/sweep共享结构；sweep在result+两项opaque之后额外多一项opaque。
// 解析失败不发布成绩/结果；result=3仍有固定三项，不能只见首字段就放行。
void ParseDragonSettlement(ResponseFields& fields, const std::vector<uint8_t>& body,
                           size_t offset, bool sweep) {
    fields.dragonResponseReady = false;
    if (sweep) {
        fields.sweepReady = false;
        fields.sweepPayloadReady = false;
        fields.sweepRewardEvidence = false;
    } else {
        fields.endSettled = false;
        fields.endPayloadReady = false;
        fields.endRewardEvidence = false;
    }
    ByteReader reader(body, offset);
    if (reader.Remaining() < 3 * sizeof(int32_t)) return;
    const int result = reader.I32();
    reader.I32(); reader.I32();
    if (result == 3) {
        if (sweep) fields.lastSweepResult = result;
        else fields.lastEndResult = result;
        fields.dragonResponseReady = true;
        return;
    }
    const size_t total = sweep ? kDragonSweepInts : kDragonEndInts;
    if (reader.Remaining() < (total - 3) * sizeof(int32_t)) return;
    if (sweep) reader.I32(); // sweep专用opaque
    reader.I32(); // shared opaque
    const int score = reader.I32();
    const int medal = reader.I32();
    const int exp = reader.I32();
    const int coin = reader.I32();
    if (!reader.ok()) return;
    const bool rewards = medal != 0 || exp != 0 || coin != 0;
    if (sweep) {
        fields.dragonSweepScore = score;
        fields.lastSweepResult = result;
        fields.sweepPayloadReady = true;
        fields.sweepRewardEvidence = rewards;
    } else {
        fields.dragonEndScore = score;
        fields.lastEndResult = result;
        fields.endPayloadReady = true;
        fields.endRewardEvidence = rewards;
        fields.endSettled = result == 0; // 专用主线仍须用次数和历史/本局成绩二次确认
    }
    fields.dragonResponseReady = true;
}

// sweep 响应：确认服务端确实完成扫荡（否则退回游戏流程）。
void ParseSweepResult(const LatestActDesc& desc, ResponseFields& fields,
                      const std::vector<uint8_t>& body, size_t offset) {
    const size_t size = body.size();
    ByteReader reader(body, offset);
    fields.sweepPayloadReady = false;
    fields.sweepRewardEvidence = false;
    if (desc.id == LatestAct::ACT_DRAGON_CONFERENCE) {
        fields.sweepReady = false;
        ParseDragonSettlement(fields, body, offset, true);
        return;
    }
    if (offset + 4 > size) {
        fields.sweepReady = false;
        return;
    }

    const int result = reader.I32();
    fields.lastSweepResult = result;
    switch (desc.id) {
        case LatestAct::ACT_APPLE:
            // AppleModel: result + two opaque + medal/exp/coin/score/bestRecord.
            if (result == 3 || reader.Remaining() < kAppleSettlementInts * sizeof(int32_t)) {
                fields.sweepReady = false;
                break;
            }
            for (size_t i = 0; i < kAppleSettlementInts; ++i) reader.I32();
            fields.sweepReady = reader.ok();
            break;
        case LatestAct::ACT_FRUIT:
            // ActiveModel.sweep: result + three opaque + three reward amounts + score.
            if (result == 3 || reader.Remaining() < kFruitSweepSettlementInts * sizeof(int32_t)) {
                fields.sweepReady = false;
                break;
            }
            for (size_t i = 0; i < kFruitSweepSettlementInts; ++i) reader.I32();
            fields.sweepReady = reader.ok();
            break;
        case LatestAct::ACT_KING_BACK:
            // KingBackModel.sweep: result 0/4 + nine settlement fields。
            if ((result != 0 && result != 4) ||
                reader.Remaining() < kKingBackSweepSettlementInts * sizeof(int32_t)) {
                fields.sweepReady = false;
                break;
            }
            for (size_t i = 0; i < kKingBackSweepSettlementInts; ++i) reader.I32();
            fields.sweepReady = reader.ok();
            break;
        case LatestAct::ACT_ICE:
            // KBIceModel.as: sweep = result, medal, exp, coin, sweepCnt.
            if (reader.Remaining() < kIceSweepResultBytes - sizeof(int32_t)) {
                fields.sweepReady = false;
                break;
            }
            reader.I32(); // medal
            reader.I32(); // exp
            reader.I32(); // coin
            reader.I32(); // sweepCnt（服务端实际扫荡数，不是请求数）
            fields.sweepReady = (result == 0 && reader.ok());
            break;
        case LatestAct::ACT_QIAO: {
            // KBQiaoModel.decodeSweep:433-486 无论 result 都读取固定字段和奖励对，
            // 也没有调用 errorCodeSweep。-1 可能是服务端非标准回包，也可能仍是本地
            // unknown sentinel；这里只建立 DTO/奖励证据，不把 result 单独当成功码。
            if (reader.Remaining() < kQiaoSweepFixedInts * sizeof(int32_t)) {
                fields.sweepReady = false;
                break;
            }
            reader.I32(); // playCount
            reader.I32(); // restCdTime
            const int medal = reader.I32();
            const int totalNum = reader.I32();
            const int exp = reader.I32();
            const int coin = reader.I32();
            const int rewardNum = reader.I32();
            if (rewardNum < 0 ||
                static_cast<size_t>(rewardNum) > reader.Remaining() / (2 * sizeof(int32_t))) {
                fields.sweepReady = false;
                break;
            }
            bool rewardEvidence = medal != 0 || totalNum != 0 || exp != 0 || coin != 0;
            for (int i = 0; i < rewardNum; ++i) {
                reader.I32(); // awardIdx
                const int awardCount = reader.I32();
                rewardEvidence = rewardEvidence || awardCount != 0;
            }
            fields.sweepPayloadReady = reader.ok();
            fields.sweepRewardEvidence = rewardEvidence && reader.ok();
            // Only the post-sweep count requery decides whether this operation applied.
            fields.sweepReady = false;
            break;
        }
        case LatestAct::ACT_ADVENTURE:
            // 883 的 GET_SWEEP 回包与 end_game 走同一个解码函数
            // （KBAdventureModel.decodeEndGame:334-369，由 onSocketHandler:186-242
            // 同时挂在 END_GAME 与 GET_SWEEP 上），result ∈ {0,4} 才算成功。
            // 不能落到下面 fallback 的「!= 3」：883 的 1/2/3 都不是成功码。
            fields.sweepReady = (result == 0 || result == 4);
            break;
        default:
            fields.sweepReady = false;
            break;
    }
}

// 冰冻挑战过程回包：challenge_refresh 成功时还带 totalAward，hit 只有 result。
void ParseIceProcess(ResponseFields& fields, const std::vector<uint8_t>& body, size_t offset,
                     PendingOp op) {
    ByteReader reader(body, offset);
    if (reader.Remaining() < sizeof(int32_t)) {
        fields.lastIceProcessResult = -1;
        return;
    }
    const int result = reader.I32();
    if (op == PendingOp::IceRefresh && result == 0) {
        if (reader.Remaining() < sizeof(int32_t)) {
            fields.lastIceProcessResult = -1;
            return;
        }
        reader.I32(); // totalAward
    }
    fields.lastIceProcessResult = reader.ok() ? result : -1;
}

// end_game 响应：确认这一局真的被服务端结算了，而不是「包发出去了」就算完。
// 各活动按自己的 AS3 结果码和字段布局判断。
void ParseEndGame(const LatestActDesc& desc, ResponseFields& fields,
                  const std::vector<uint8_t>& body, size_t offset) {
    const size_t size = body.size();
    ByteReader reader(body, offset);
    fields.endPayloadReady = false;
    fields.endRewardEvidence = false;
    if (desc.id == LatestAct::ACT_DRAGON_CONFERENCE) {
        fields.endSettled = false;
        ParseDragonSettlement(fields, body, offset, false);
        return;
    }
    if (offset + 4 > size) {
        fields.lastEndResult = -1;
        fields.endSettled = false;
        return;
    }
    const int result = reader.I32();
    fields.lastEndResult = result;
    switch (desc.id) {
        case LatestAct::ACT_APPLE:
            // AppleModel: result + two opaque + medal/exp/coin/score/bestRecord.
            if (result == 3 || reader.Remaining() < kAppleSettlementInts * sizeof(int32_t)) {
                fields.endSettled = false;
                break;
            }
            for (size_t i = 0; i < kAppleSettlementInts; ++i) reader.I32();
            fields.endSettled = reader.ok();
            break;
        case LatestAct::ACT_FRUIT:
            // ActiveModel.end_game: result + two opaque + three reward amounts + score.
            if (result == 3 || reader.Remaining() < kFruitEndSettlementInts * sizeof(int32_t)) {
                fields.endSettled = false;
                break;
            }
            for (size_t i = 0; i < kFruitEndSettlementInts; ++i) reader.I32();
            fields.endSettled = reader.ok();
            break;
        case LatestAct::ACT_KING_BACK:
            // 885 end_game: result + restPlayCount/restCdTime/finishedNum/score/
            // medal/exp/coin/isFirst (sweepNum is a local constant in the AS3 model).
            if ((result != 0 && result != 4) ||
                reader.Remaining() < kKingBackEndSettlementInts * sizeof(int32_t)) {
                fields.endSettled = false;
                break;
            }
            for (size_t i = 0; i < kKingBackEndSettlementInts; ++i) reader.I32();
            fields.endSettled = reader.ok();
            break;
        case LatestAct::ACT_ICE: {
            // KBIceModel.END_GAME: result + two opaque ints + medal/exp/coin.
            // AS3 consumes and displays this DTO without classifying result; result=4 is
            // therefore uncertain until the reward fields and game_info requery agree.
            if (reader.Remaining() < kIceEndBytes - sizeof(int32_t)) {
                fields.endSettled = false;
                break;
            }
            reader.I32(); // opaque
            reader.I32(); // opaque
            const int medal = reader.I32();
            const int exp = reader.I32();
            const int coin = reader.I32();
            fields.endPayloadReady = reader.ok();
            fields.endRewardEvidence = fields.endPayloadReady.value() &&
                                      (medal != 0 || exp != 0 || coin != 0);
            // result==0 remains the only AS3-independent success code. A nonzero result
            // is handled by the caller only when state evidence proves the operation landed.
            fields.endSettled = (result == 0 && fields.endPayloadReady.value());
            break;
        }
        case LatestAct::ACT_ADVENTURE: {
            // 4 关联受伤离场，不是可以据此扫荡的满分标志。
            fields.endSettled = false;
            fields.advEndScore = -1;
            if (result != 0 && result != 4) break;
            reader.I32();  // playCount；流程通过 game_info 回查
            reader.I32();  // coolTimeLeft
            reader.I32();  // medal
            reader.I32();  // exp
            reader.I32();  // coin
            const int score = reader.I32();
            reader.I32();  // bestScore
            std::string bonusJson;
            if (reader.ok() && ReadPacketString(body.data(), size, offset, bonusJson)) {
                fields.advEndScore = score;
                fields.endSettled = true;
            }
            break;
        }
        case LatestAct::ACT_QIAO: {
            // KBQiaoModel.decodeEndGame:173-226 与 sweep 使用同一类 DTO：
            // result + playCount/restCdTime + 4 个汇总字段 + reward 对。
            // AS3 不按 result 分支，但不能把只读到首 int 的截断回包算作成功。
            if (reader.Remaining() < kQiaoSweepFixedInts * sizeof(int32_t)) {
                fields.endSettled = false;
                break;
            }
            reader.I32(); // playCount
            reader.I32(); // restCdTime
            const int medal = reader.I32();
            const int totalNum = reader.I32();
            const int exp = reader.I32();
            const int coin = reader.I32();
            const int rewardNum = reader.I32();
            if (rewardNum < 0 ||
                static_cast<size_t>(rewardNum) > reader.Remaining() / (2 * sizeof(int32_t))) {
                fields.endSettled = false;
                break;
            }
            bool rewardEvidence = medal != 0 || totalNum != 0 || exp != 0 || coin != 0;
            for (int i = 0; i < rewardNum; ++i) {
                reader.I32(); // awardIdx
                const int awardCount = reader.I32();
                rewardEvidence = rewardEvidence || awardCount != 0;
            }
            fields.endPayloadReady = reader.ok();
            fields.endRewardEvidence = rewardEvidence && reader.ok();
            fields.endSettled = fields.endPayloadReady.value();
            break;
        }
        default:
            fields.endSettled = false;
            break;
    }
}

}  // namespace

ResponseFields DecodeResponse(const LatestActDesc& desc, PendingOp op,
                              const std::vector<uint8_t>& body, std::size_t offset) {
    ResponseFields fields;
    switch (op) {
        case PendingOp::OpenUi: ParseOpenUI(desc, fields, body, offset); break;
        case PendingOp::StartGame: ParseStartGame(desc, fields, body, offset); break;
        case PendingOp::PlayGame: ParsePlayGame(fields, body, offset); break;
        case PendingOp::SweepInfo: ParseSweepInfo(desc, fields, body, offset); break;
        case PendingOp::Sweep: ParseSweepResult(desc, fields, body, offset); break;
        case PendingOp::EndGame: ParseEndGame(desc, fields, body, offset); break;
        case PendingOp::IceRefresh:
        case PendingOp::IceHit: ParseIceProcess(fields, body, offset, op); break;
        case PendingOp::None: break;
    }
    return fields;
}
}  // namespace LatestActivity
