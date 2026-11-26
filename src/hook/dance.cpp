#include <windows.h>

#include <atomic>
#include <cstdint>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#include "byte_reader.h"
#include "hook_shared.h"
#include "packet_builder.h"
#include "ui_bridge.h"
#include "wpe_hook_internal.h"

enum DanceFailReason {
    DANCE_FAIL_NONE = 0,
    DANCE_FAIL_ENTER_MAP,
    DANCE_FAIL_START_SEND,
    DANCE_FAIL_START_TIMEOUT,
    DANCE_FAIL_POSITION_TAKEN,
};

const wchar_t* DanceFailReasonText(int reason) {
    switch (reason) {
        case DANCE_FAIL_ENTER_MAP: return L"进入地图失败";
        case DANCE_FAIL_START_SEND: return L"开始封包发送失败";
        case DANCE_FAIL_START_TIMEOUT: return L"开局超时";
        case DANCE_FAIL_POSITION_TAKEN: return L"位置被占用/网络不稳";

        default: return L"未知";
    }
}

struct DanceGameState {
    int serverDifficulty = 5;
    int serverScore = 0;
    int gameState = 0;
    bool enteredMap = false;
    bool abnormalRound = false;
    int lastFailReason = DANCE_FAIL_NONE;
};

static DanceGameState g_danceState;
static std::mutex g_danceMutex;
static std::atomic<bool> g_danceRunning{false};

static DanceGameState SnapshotDanceState() {
    std::lock_guard<std::mutex> lock(g_danceMutex);
    return g_danceState;
}

static void SetDanceFailure(int reason) {
    std::lock_guard<std::mutex> lock(g_danceMutex);
    if (g_danceState.lastFailReason == DANCE_FAIL_NONE) {
        g_danceState.lastFailReason = reason;
    }
}

// ============ 跳舞大赛功能实现 ============

// 进入地图（用于跳舞大赛）
// 封包格式: 44 53 00 00 39 12 12 00 [mapId:4字节] (12字节)
// Opcode: 1184313 (0x121239) 小端序 = 39 12 12 00
// Params: mapId 小端序写入
// 响应 Opcode: 1315395 = OP_CLIENT_REQ_ENTER_SCENE.back
BOOL SendEnterScenePacket(int mapId, uint32_t expectedOpcode, DWORD timeoutMs) {
    auto packet = PacketBuilder()
        .SetOpcode(Opcode::ENTER_SCENE_SEND)
        .SetParams(static_cast<uint32_t>(mapId))
        .Build();

    return SendPacket(0, packet.data(), static_cast<DWORD>(packet.size()), expectedOpcode, timeoutMs);
}

// ============ 跳舞大赛封包发送函数 ============

// 跳舞大赛 - 发送跳舞活动操作封包
// Opcode: 1187375 (0x121E2F)
// 小端序字节: 2F 1E 12 00
// params=3: 开始游戏, Body=[difficulty]
// params=4: 游戏过程, Body=[serverTime, processid, count, ...states]
// params=5: 结束游戏, Body=null
// params=6: 提交分数, Body=[7, serverScore]
BOOL SendDanceActivityPacketEx(int params, const std::vector<int32_t>& bodyValues) {
    auto packet = PacketBuilder()
        .SetOpcode(Opcode::DANCE_ACTIVITY_SEND)
        .SetParams(static_cast<uint32_t>(params))
        .WriteInt32Array(bodyValues)
        .Build();

    // 如果是开始游戏（params=3），不等待响应（让调用者处理等待）
    uint32_t expectedOpcode = 0;
    DWORD timeoutMs = 0;

    return SendPacket(0, packet.data(), static_cast<DWORD>(packet.size()), expectedOpcode, timeoutMs);
}

// 跳舞大赛 - 发送阶段封包（进入/退出活动）
// Opcode: 1187368 (0x121E28)
// 小端序字节: 28 1E 12 00
// params=1: 进入活动, Body=[2]
// params=2: 退出活动, Body=[0xFFFFFFFF, userId]
BOOL SendDanceStagePacketEx(int params, const std::vector<int32_t>& bodyValues) {
    auto packet = PacketBuilder()
        .SetOpcode(Opcode::DANCE_STAGE_SEND)
        .SetParams(static_cast<uint32_t>(params))
        .WriteInt32Array(bodyValues)
        .Build();
    
    return SendPacketBytes(packet);
}

// 跳舞大赛 - 进入活动（发送进入封包）
// 封包: 44 53 04 00 28 1E 12 00 01 00 00 00 02 00 00 00
// Opcode: 1184808, Params=1, Body=[2]
BOOL SendDanceEnterPacket() {
    return SendDanceStagePacketEx(1, {2});
}

// 跳舞大赛 - 开始游戏
BOOL SendDanceStartPacket() {
    int difficulty;
    {
        std::lock_guard<std::mutex> lock(g_danceMutex);
        g_danceState.gameState = 0;
        difficulty = g_danceState.serverDifficulty;
    }
    return SendDanceActivityPacketEx(3, {difficulty});
}

// 跳舞大赛 - 游戏过程封包（参考易语言代码）
// 封包格式: 44 53 20 00 2F 1E 12 00 04 00 00 00 [时间戳][跳舞计数] 05 00 00 00 02 00 00 00 02 00 00 00 00 00 00 00 00 00 00 00 02 00 00 00 02 00 00 00
// Body: [serverTime, danceCounter, 5, 2, 2, 0, 0, 2, 2]
// state=2 表示 Great (150分)
BOOL SendDanceProcessPacketEx(int serverTime, int danceCounter) {
    std::vector<int32_t> body;
    body.push_back(serverTime);        // serverTime (使用当前时间戳)
    body.push_back(danceCounter);      // 跳舞计数
    body.push_back(5);                 // count = 5
    body.push_back(2);                 // state1 = Great
    body.push_back(2);                 // state2 = Great
    body.push_back(0);                 // state3
    body.push_back(0);                 // state4
    body.push_back(2);                 // state5 = Great
    body.push_back(2);                 // state6 = Great

    return SendDanceActivityPacketEx(4, body);
}

// 跳舞大赛 - 结束游戏
// 封包: 44 53 00 00 2F 1E 12 00 05 00 00 00
// Opcode: 1185839, Params=5
BOOL SendDanceEndPacketEx() {
    return SendDanceActivityPacketEx(5, {});
}

// 跳舞大赛 - 退出活动
// 封包: 44 53 08 00 28 1E 12 00 02 00 00 00 FF FF FF FF [userId]
// Opcode: 1184808, Params=2, Body=[0xFFFFFFFF, userId]
BOOL SendDanceExitPacketEx() {
    return SendDanceStagePacketEx(2, {static_cast<int32_t>(0xFFFFFFFF), static_cast<int32_t>(g_userId)});
}

// 跳舞大赛 - 提交分数
// 封包: 44 53 08 00 2F 1E 12 00 06 00 00 00 07 00 00 00 [serverScore]
// Opcode: 1185839, Params=6, Body=[7, serverScore]
BOOL SendDanceSubmitScorePacket(int serverScore) {
    return SendDanceActivityPacketEx(6, {7, serverScore});
}

// 处理跳舞大赛活动响应
void ProcessDanceActivityResponse(const GamePacket& packet) {
    size_t offset = 0;
    ByteReader reader(packet.body, offset);
    const int32_t gameState = reader.I32();
    if (!reader.ok()) return;

    if (gameState == 0 || gameState == 2 || gameState == 6) {
        switch (packet.params) {
            case 3: {  // 开始游戏响应
                const int32_t difficulty = reader.I32();
                (void)reader.I32();  // serverTime
                (void)reader.I32();  // processId
                (void)reader.I32();  // clothNum
                if (!reader.ok()) return;
                std::lock_guard<std::mutex> lock(g_danceMutex);
                g_danceState.serverDifficulty = difficulty;
                g_danceState.gameState = 2;
                break;
            }
            case 4: {  // 保留现有过程响应的长度和分数读取位置
                if (packet.body.size() - offset < 20) return;
                for (int i = 0; i < 4; ++i) (void)reader.I32();
                const int32_t score = reader.I32();
                if (!reader.ok()) return;
                std::lock_guard<std::mutex> lock(g_danceMutex);
                g_danceState.serverScore = score;
                break;
            }
            case 5: {  // 结束游戏响应：先完整读取，再一次性提交分数和状态。
                (void)reader.I32();  // serverTime
                (void)reader.I32();  // processId
                (void)reader.I32();  // serverCombo
                const int32_t score = reader.I32();
                (void)reader.I32();  // serverExp
                const int32_t rewardCount = reader.I32();  // todayRewardExpCnt，不是经验值
                (void)reader.I32();  // todayRewardExp
                (void)reader.I32();  // drawRewardCnt
                if (!reader.ok()) return;
                {
                    std::lock_guard<std::mutex> lock(g_danceMutex);
                    g_danceState.serverScore = score;
                    g_danceState.gameState = 0;
                }
                UIBridge::Instance().ExecuteJS(
                    L"if(window.updateDanceCount) window.updateDanceCount(" +
                    std::to_wstring(rewardCount) + L");");
                break;
            }
        }
        return;
    }

    std::lock_guard<std::mutex> lock(g_danceMutex);
    g_danceState.abnormalRound = true;
    if (gameState == 5 || gameState == 3) {
        g_danceState.lastFailReason = DANCE_FAIL_POSITION_TAKEN;
    } else if (g_danceState.lastFailReason == DANCE_FAIL_NONE) {
        g_danceState.lastFailReason = DANCE_FAIL_START_TIMEOUT;
    }
    g_danceState.gameState = 0;
}

// 处理跳舞大赛阶段响应 (opcode 1318440)
void ProcessDanceStageResponse(const GamePacket& packet) {
    // 读取 params (mParams)
    uint32_t params = packet.params;
    
    // params == 777 时直接返回
    if (params == 777) return;
    
    // 根据params处理不同阶段
    // params == 0: 初始列表
    // params == 1: 选择物品
    // params == 2: 确认
}

static BOOL RunDanceRound();

static BOOL SendDanceContestOnce() {
    {
        std::lock_guard<std::mutex> lock(g_danceMutex);
        g_danceState.gameState = 0;
        g_danceState.serverScore = 0;
        g_danceState.enteredMap = false;
        g_danceState.abnormalRound = false;
        g_danceState.lastFailReason = DANCE_FAIL_NONE;
    }

    for (int i = 0; i < 10 && !SnapshotDanceState().enteredMap; ++i) {
        if (ManagedThread::StopRequested()) return FALSE;
        if (SendEnterScenePacket(1028) && !SnapshotDanceState().enteredMap &&
            !ManagedThread::SleepCancellable(800)) return FALSE;
    }
    if (!SnapshotDanceState().enteredMap) {
        SetDanceFailure(DANCE_FAIL_ENTER_MAP);
        return FALSE;
    }

    if (!ManagedThread::SleepCancellable(300)) return FALSE;
    SendDanceEnterPacket();
    if (!ManagedThread::SleepCancellable(300)) return FALSE;
    if (!SendDanceStartPacket()) {
        SetDanceFailure(DANCE_FAIL_START_SEND);
        return FALSE;
    }

    for (int i = 0; i < 150 && !ManagedThread::StopRequested(); ++i) {
        const auto snapshot = SnapshotDanceState();
        if (snapshot.abnormalRound || snapshot.gameState == 2) break;
        if (!ManagedThread::SleepCancellable(100)) return FALSE;
    }
    if (ManagedThread::StopRequested()) return FALSE;
    const auto snapshot = SnapshotDanceState();
    // 已在受管的日常活动线程上；禁止超时后留下仍共享本轮状态的子线程。
    if (snapshot.gameState == 2 && !snapshot.abnormalRound) return RunDanceRound();
    SetDanceFailure(DANCE_FAIL_START_TIMEOUT);
    return FALSE;
}

// 跳舞大赛主流程（自动执行3次，允许瞬时失败重试）
BOOL SendDanceContestPacket() {
    if (g_danceRunning.exchange(true)) return FALSE;
    struct RunningGuard {
        ~RunningGuard() { g_danceRunning = false; }
    } runningGuard;
    const int maxRounds = WpeHook::DANCE_MAX_DAILY_COUNT;
    // 每次理论上最多重试 3 次，避免活动不可用时无限循环。
    const int maxAttempts = maxRounds + 3;

    int completedCount = 0;

    // 辅助函数：通过 UIBridge 更新UI计数
    auto updateDanceCountUI = [](int count) {
        std::wstring jsCode = L"if(window.updateDanceCount) window.updateDanceCount(" 
            + std::to_wstring(count) + L");";
        UIBridge::Instance().ExecuteJS(jsCode);
    };

    // 辅助函数：回显本轮失败原因，便于用户判断是位置被占还是网络问题。
    auto reportFailure = [](int reason, int attempt) {
        std::wstring msg = L"跳舞大赛：第 " + std::to_wstring(attempt) +
            L" 次尝试失败（" + DanceFailReasonText(reason) + L"），正在重试...";
        UIBridge::Instance().UpdateHelperText(msg);
    };

    // 初始化UI显示为0
    updateDanceCountUI(0);

    int attempts = 0;
    while (completedCount < maxRounds && attempts < maxAttempts &&
           !ManagedThread::StopRequested()) {
        attempts++;

        if (SendDanceContestOnce()) {
            completedCount++;

            // 每次完成后更新UI计数
            updateDanceCountUI(completedCount);

            // 等待一小段时间确保UI更新
            ManagedThread::SleepCancellable(300);
            continue;
        }

        if (ManagedThread::StopRequested()) break;
        reportFailure(SnapshotDanceState().lastFailReason, attempts);
        SendDanceExitPacketEx();
        ManagedThread::SleepCancellable(1200);
    }

    // 最终确保UI显示正确
    updateDanceCountUI(completedCount);

    if (completedCount < maxRounds) {
        std::wstring msg = L"跳舞大赛：完成 " + std::to_wstring(completedCount) +
            L"/" + std::to_wstring(maxRounds) + L" 次，部分尝试未成功";
        UIBridge::Instance().UpdateHelperText(msg);
    }

    return completedCount > 0;
}
static BOOL RunDanceRound() {
    for (int counter = 5; counter <= 100; counter += 5) {
        if (!ManagedThread::SleepCancellable(220)) return FALSE;
        const int serverTime = static_cast<int>(time(nullptr));
        SendDanceProcessPacketEx(serverTime, counter);
    }

    if (!ManagedThread::SleepCancellable(220)) return FALSE;
    SendDanceEndPacketEx();
    if (!ManagedThread::SleepCancellable(220)) return FALSE;
    SendDanceEndPacketEx();
    if (!ManagedThread::SleepCancellable(220)) return FALSE;
    SendDanceExitPacketEx();
    if (!ManagedThread::SleepCancellable(220)) return FALSE;
    SendDanceExitPacketEx();
    if (!ManagedThread::SleepCancellable(220)) return FALSE;
    SendDanceSubmitScorePacket(SnapshotDanceState().serverScore);
    if (!ManagedThread::SleepCancellable(500)) return FALSE;

    UIBridge::Instance().ExecuteJS(L"if(window.onDanceComplete) window.onDanceComplete();");
    return TRUE;
}

// 日常活动任务数据结构

// 一键完成日常活动的线程函数

// 进图标记：hook 核心的 ENTER_SCENE_BACK 回包里置位。
void SetDanceMapEntered(bool entered) {
    std::lock_guard<std::mutex> lock(g_danceMutex);
    g_danceState.enteredMap = entered;
}
