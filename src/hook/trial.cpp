#include <windows.h>

#include <atomic>
#include <cstdint>
#include <limits>
#include <mutex>
#include <vector>

#include "byte_reader.h"
#include "hook_shared.h"
#include "packet_builder.h"

// ============ 试炼活动功能实现（重构版） ============

enum class TrialProgress { Idle, Starting, Settling, Complete, Failed };
static std::mutex g_trialMutex;
static TrialProgress g_trialProgress = TrialProgress::Idle;
static int g_trialExpectedOp = 0;
static unsigned long long g_trialGeneration = 0;

// 试炼类型枚举
enum class TrialType {
    FireWind,  // 火风试炼
    Fire,      // 火焰试炼
    Storm      // 风暴试炼
};

// 试炼配置结构（从AS3代码分析得出）
struct TrialConfig {
    TrialType type;
    int startOp;       // 开始游戏协议ID
    int endOp;         // 结束游戏协议ID
    int award;         // 奖励印记数量
    int checkCodeFactor;  // 校验码系数
    const wchar_t* name; // 试炼名称（用于UI显示）
};

// 三种试炼的配置
static const TrialConfig TRIAL_CONFIGS[] = {
    {TrialType::FireWind, 24, 25, 450, 56, L"火风试炼"},
    {TrialType::Fire,      4,  5, 350, 56, L"火焰试炼"},
    {TrialType::Storm,    14, 15, 450, 72, L"风暴试炼"}
};

static void RunTrialSettlement(TrialType type, int checkCode, unsigned long long generation);

// 通用试炼封包发送函数
// Opcode: 旧活动总线, Params: 142
// Body格式: [protocolId, ...其他参数]
static BOOL SendTrialPacket(
    const std::vector<int32_t>& bodyValues,
    uint32_t expectedOpcode = 0,
    DWORD timeoutMs = 0,
    uint32_t expectedParams = 0,
    bool matchExpectedParams = false) {
    auto packet = PacketBuilder()
        .SetOpcode(Opcode::ACTIVITY_QINGYANG_SEND)
        .SetParams(142)
        .WriteInt32Array(bodyValues)
        .Build();

    return SendPacket(
        0,
        packet.data(),
        static_cast<DWORD>(packet.size()),
        expectedOpcode,
        timeoutMs,
        expectedParams,
        matchExpectedParams);
}

// 根据试炼类型获取配置
inline const TrialConfig& GetTrialConfig(TrialType type) {
    return TRIAL_CONFIGS[static_cast<int>(type)];
}

// ============ 通用试炼函数 ============

// 开始试炼游戏（通用）
static BOOL SendStartTrialPacket(TrialType type) {
    const TrialConfig& config = GetTrialConfig(type);
    {
        std::lock_guard<std::mutex> lock(g_trialMutex);
        if (g_trialProgress != TrialProgress::Idle || ManagedThread::StopRequested()) return FALSE;
        ++g_trialGeneration;
        g_trialExpectedOp = config.startOp;
        g_trialProgress = TrialProgress::Starting;
    }

    const bool sent = SendTrialPacket({config.startOp}, Opcode::TRIAL_BACK, 5000, 142, true);
    if (sent) {
        WaitForCondition([] {
            std::lock_guard<std::mutex> lock(g_trialMutex);
            return g_trialProgress == TrialProgress::Complete || g_trialProgress == TrialProgress::Failed;
        }, 5000, 100);
    }
    std::lock_guard<std::mutex> lock(g_trialMutex);
    const bool completed = sent && g_trialProgress == TrialProgress::Complete && !ManagedThread::StopRequested();
    g_trialProgress = TrialProgress::Idle;
    return completed ? TRUE : FALSE;
}

// 结束试炼游戏（通用）
static BOOL SendEndTrialPacket(TrialType type, int result, int award, int checkCode) {
    const TrialConfig& config = GetTrialConfig(type);
    return SendTrialPacket({config.endOp, result, award, checkCode});
}

// ============ 试炼对外接口函数 ============

// 火风试炼
BOOL SendFireWindTrialPacket() { return SendStartTrialPacket(TrialType::FireWind); }

// 火焰试炼
BOOL SendFireTrialPacket() { return SendStartTrialPacket(TrialType::Fire); }

// 风暴试炼
BOOL SendStormTrialPacket() { return SendStartTrialPacket(TrialType::Storm); }

void ProcessTrialResponse(const GamePacket& packet) {
    size_t offset = 0;
    ByteReader reader(packet.body, offset);
    const int operation = reader.I32();
    const int result = reader.I32();
    if (!reader.ok()) return;

    for (const auto& config : TRIAL_CONFIGS) {
        if (operation != config.startOp && operation != config.endOp) continue;
        // 成功分支需要第三个字段。截断包不能推进到完成状态。
        const int value = result == 0 ? reader.I32() : 0;
        if (!reader.ok()) return;
        std::lock_guard<std::mutex> lock(g_trialMutex);
        if (g_trialExpectedOp != operation) return;
        if (operation == config.endOp && g_trialProgress == TrialProgress::Settling) {
            g_trialProgress = result == 0 ? TrialProgress::Complete : TrialProgress::Failed;
            return;
        }
        if (operation != config.startOp || g_trialProgress != TrialProgress::Starting) return;
        const auto computed = static_cast<int64_t>(value) * config.checkCodeFactor +
                              static_cast<int64_t>(g_userId % 100000);
        if (result != 0 || computed < (std::numeric_limits<int>::min)() ||
            computed > (std::numeric_limits<int>::max)()) {
            g_trialProgress = TrialProgress::Failed;
            return;
        }
        g_trialProgress = TrialProgress::Settling;
        g_trialExpectedOp = config.endOp;
        const auto generation = g_trialGeneration;
        if (!ManagedThread::Start(L"trial", [type = config.type, checkCode = static_cast<int>(computed), generation] {
                RunTrialSettlement(type, checkCode, generation);
            })) g_trialProgress = TrialProgress::Failed;
        return;
    }
}

static void RunTrialSettlement(TrialType type, int checkCode, unsigned long long generation) {
    if (!ManagedThread::SleepCancellable(300)) return;
    const auto stillPending = [generation] {
        return g_trialGeneration == generation && g_trialProgress == TrialProgress::Settling;
    };
    {
        std::lock_guard<std::mutex> lock(g_trialMutex);
        if (!stillPending()) return;
    }
    if (!SendEndTrialPacket(type, -1, GetTrialConfig(type).award, checkCode)) {
        std::lock_guard<std::mutex> lock(g_trialMutex);
        if (stillPending()) g_trialProgress = TrialProgress::Failed;
    }
}

