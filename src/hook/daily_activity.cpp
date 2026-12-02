#include <windows.h>

#include <string>

#include "battle_six.h"
#include "hook_shared.h"
#include "little_game.h"
#include "managed_thread.h"
#include "packet_builder.h"
#include "packet_protocol.h"
#include "shuangtai_internal.h"
#include "story_task.h"
#include "ui_bridge.h"
#include "activity_actions.h"
#include "packet_io.h"
#include "hook_lifecycle.h"
#include "wpe_hook_internal.h"

namespace {
std::atomic<bool> g_dailyTasksRunning{false};
constexpr DWORD kDeepDigStartTimeoutMs = 5000;
constexpr DWORD kDeepDigStartPollMs = 100;
constexpr int kDeepDigLevel = 1;
constexpr int kDeepDigBoxCount = 4;

// 只持有已由回包确认的会话。正常结算/停止/异常均最多尝试一次，不能重发副作用。
class DeepDigSessionFinalizer {
public:
    explicit DeepDigSessionFinalizer(int sessionId) : sessionId_(sessionId) {}
    bool Finish() noexcept {
        if (attempted_ || sessionId_ <= 0) return false;
        attempted_ = true;
        try {
            return SendLittleGameEndForCleanup(Opcode::GAME_TYPE_DEEP_DIG,
                kDeepDigLevel, kDeepDigBoxCount, sessionId_) != FALSE;
        } catch (...) {
            OutputDebugStringW(L"DeepDig: confirmed session finalization failed\n");
            return false;
        }
    }
    ~DeepDigSessionFinalizer() { if (!attempted_ && sessionId_ > 0) (void)Finish(); }
    DeepDigSessionFinalizer(const DeepDigSessionFinalizer&) = delete;
    DeepDigSessionFinalizer& operator=(const DeepDigSessionFinalizer&) = delete;
private:
    int sessionId_;
    bool attempted_ = false;
};
}  // namespace

// ============ 日常活动功能实现 ============

// 每日卡牌
// Opcode: 1184815 (AS3 OP_CLIENT_ACTIVITY), Params: 22 就是「每日卡牌」子命令
BOOL SendDailyCardPacket() {
    auto packet = PacketBuilder()
        .SetOpcode(1184815)
        .SetParams(22)
        .Build();
    return SendPacketBytes(packet);
}

// 每日礼包
// Opcode: 1186300 (OP_CLIENT_VIP_DAY_AWARD), Params: 0
BOOL SendDailyGiftPacket() {
    auto packet = PacketBuilder()
        .SetOpcode(1186300)
        .SetParams(0)
        .Build();
    return SendPacketBytes(packet);
}

// 每周礼包
// Opcode: 1186290 (OP_CLIENT_VIP_WEEK_AWARD), Params: 0
BOOL SendWeeklyGiftPacket() {
    auto packet = PacketBuilder()
        .SetOpcode(1186290)
        .SetParams(0)
        .Build();
    return SendPacketBytes(packet);
}

// 家族考勤
// Opcode: 1184770, Params: 0
BOOL SendFamilyCheckinPacket() {
    auto packet = PacketBuilder()
        .SetOpcode(1184770)
        .SetParams(0)
        .Build();
    return SendPacketBytes(packet);
}

// 家族报道
// Opcode: 1185336, Params: 0
BOOL SendFamilyReportPacket() {
    auto packet = PacketBuilder()
        .SetOpcode(1185336)
        .SetParams(0)
        .Build();
    return SendPacketBytes(packet);
}

// 家族保卫战
// 发送3个封包
BOOL SendFamilyDefendPacket() {
    // 封包1: Opcode=1185313, Params=0, Body=[0]
    auto packet1 = PacketBuilder()
        .SetOpcode(1185313)
        .SetParams(0)
        .WriteInt32(0)
        .Build();
    const bool sentFirst = SendPacketBytes(packet1);
    if (!ManagedThread::SleepCancellable(300)) return FALSE;
    
    // 封包2: Opcode=1185313, Params=1, Body=[6]
    auto packet2 = PacketBuilder()
        .SetOpcode(1185313)
        .SetParams(1)
        .WriteInt32(6)
        .Build();
    const bool sentSecond = SendPacketBytes(packet2);
    if (!ManagedThread::SleepCancellable(300)) return FALSE;
    
    // 封包3: Opcode=1184801, Params=3
    auto packet3 = PacketBuilder()
        .SetOpcode(1184801)
        .SetParams(3)
        .Build();
    const bool sentThird = SendPacketBytes(packet3);
    return sentFirst && sentSecond && sentThird;
}

// 商城惊喜
// 循环发送3次: Opcode=旧活动总线, Params=154, Body=[1]
BOOL SendShopSurprisePacket() {
    auto packet = PacketBuilder()
        .SetOpcode(Opcode::ACTIVITY_QINGYANG_SEND)
        .SetParams(154)
        .WriteInt32(1)
        .Build();
    
    bool allSent = true;
    for (int i = 0; i < 3; i++) {
        if (ManagedThread::StopRequested()) return FALSE;
        if (!SendPacketBytes(packet)) allSent = false;
        if (i < 2 && !ManagedThread::SleepCancellable(300)) return FALSE;
    }
    return allSent;
}

// ============ 自动回血功能实现 ============

// 发送贝贝回血封包
// Opcode: 1186818, Params: 1
BOOL SendBeibeiHealPacket() {
    auto packet = PacketBuilder()
        .SetOpcode(1186818)
        .SetParams(1)
        .Build();
    return SendPacketBytes(packet);
}

static void RunDailyTasks(DWORD flags) {
    
    int completedCount = 0;
    int sentWithoutConfirmation = 0;
    int totalCount = 0;
    
    // 计算总数（支持12个活动）
    for (int i = 0; i < 12; i++) {
        if (flags & (1 << i)) totalCount++;
    }
    
    // 按顺序执行
    if (!ManagedThread::StopRequested() && (flags & 0x01)) {  // 深度挖宝
        const bool countQueried = SendQueryDeepDigCountPacket();

        // 查询失败不是“还有默认次数”；零次数也不能发开局请求。
        const int remaining = countQueried ? g_deepDigState.remainingCount.load() : 0;
        const int execCount = remaining > 0 ? remaining : 0;
        bool deepDigComplete = countQueried && execCount > 0;
        if (!countQueried) {
            UIBridge::Instance().UpdateHelperText(L"深度挖宝次数查询失败，已跳过，未发送开局请求");
        } else if (execCount == 0) {
            ++completedCount;
            UIBridge::Instance().UpdateHelperText(L"深度挖宝今日次数已用完");
        }
        for (int i = 0; i < execCount; i++) {
            if (ManagedThread::StopRequested()) {
                deepDigComplete = false;
                break;
            }
            g_deepDigState.sessionId.store(0);
            g_deepDigState.waitingResponse.store(true);

            // 开局走小游戏总线：params=gameType=12，body=[0,0,0,0,0,0]。
            if (!SendLittleGameStart(Opcode::GAME_TYPE_DEEP_DIG)) {
                g_deepDigState.waitingResponse.store(false);
                deepDigComplete = false;
                break;
            }

            // 等 ProcessDeepDigResponse 把回包里的 sessionId 填进来，最多 5 秒。
            for (DWORD waited = 0; waited < kDeepDigStartTimeoutMs &&
                 g_deepDigState.sessionId.load() <= 0; waited += kDeepDigStartPollMs) {
                if (ManagedThread::StopRequested()) {
                    break;
                }
                ManagedThread::SleepCancellable(kDeepDigStartPollMs);
            }

            // 无论等到没等到，标志的生命周期都只覆盖这一次请求。
            // 超时和停止路径也要复位，否则下一次成功的开局之前，
            // 任何小游戏回的 act==0 都会被当成这一局的 sessionId。
            g_deepDigState.waitingResponse.store(false);

            const int sessionId = g_deepDigState.sessionId.exchange(0);
            DeepDigSessionFinalizer finalizer(sessionId);
            if (sessionId <= 0 || !finalizer.Finish()) {
                deepDigComplete = false;
            }
            // 已确认开局的恢复请求不受停止标志影响；停止只阻止下一局。
            if (ManagedThread::StopRequested()) {
                deepDigComplete = false;
                break;
            }
            ManagedThread::SleepCancellable(800);
        }
        if (deepDigComplete) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x02)) {  // 每日卡牌
        if (SendDailyCardPacket()) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x04)) {  // 每日礼包
        if (SendDailyGiftPacket()) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x08)) {  // 每周礼包
        if (SendWeeklyGiftPacket()) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x10)) {  // 家族考勤
        if (SendFamilyCheckinPacket()) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x20)) {  // 家族报道
        if (SendFamilyReportPacket()) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x40)) {  // 家族保卫
        if (SendFamilyDefendPacket()) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x80)) {  // 商城惊喜
        if (SendShopSurprisePacket()) ++sentWithoutConfirmation;
    }
    if (!ManagedThread::StopRequested() && (flags & 0x100)) {  // 跳舞大赛
        if (SendDanceContestPacket()) ++sentWithoutConfirmation;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x200)) {  // 火风试炼
        if (SendFireWindTrialPacket()) ++completedCount;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x400)) {  // 火焰试炼
        if (SendFireTrialPacket()) ++completedCount;
        ManagedThread::SleepCancellable(300);
    }
    if (!ManagedThread::StopRequested() && (flags & 0x800)) {  // 风暴试炼
        if (SendStormTrialPacket()) ++completedCount;
    }
    
    if (!ManagedThread::StopRequested()) {
        const std::wstring summary = L"日常活动结束：确认完成 " + std::to_wstring(completedCount) +
            L"/" + std::to_wstring(totalCount) + L" 项，已发送但未确认 " +
            std::to_wstring(sentWithoutConfirmation) + L" 项";
        UIBridge::Instance().ExecuteJS(L"if(window.updateDailyTaskStatus) window.updateDailyTaskStatus('" +
            UIBridge::EscapeJsonString(summary) + L"', false);");
        UIBridge::Instance().UpdateHelperText(summary);
    }
    
}

void StartDailyTasksAsync(DWORD flags) {
    if (flags == 0) return;
    
    bool expected = false;
    if (!g_dailyTasksRunning.compare_exchange_strong(expected, true)) {
        UIBridge::Instance().UpdateHelperText(L"日常活动仍在运行或清理，请勿重复启动");
        return;
    }
    // 名称不具备去重语义；占用标记保留到业务与已确认会话清理真正结束。
    const bool started = ManagedThread::Start(L"daily_tasks", [flags]() {
        struct RunGuard {
            ~RunGuard() { g_dailyTasksRunning.store(false); }
        } guard;
        RunDailyTasks(flags);
    });
    if (!started) {
        g_dailyTasksRunning.store(false);
        UIBridge::Instance().UpdateHelperText(L"日常活动线程启动失败，请稍后重试");
        UIBridge::Instance().ExecuteJS(
            L"if(window.updateDailyTaskStatus) window.updateDailyTaskStatus(\"启动失败\", false);");
    }
}

// TASK_TALK_BACK 分发链：八卦灵盘与主线任务共用一个 opcode，两者都要收到回包。
