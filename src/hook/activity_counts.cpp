#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "activity_states_internal.h"
#include "battle_six.h"
#include "hook_shared.h"
#include "latest_activities.h"
#include "packet_builder.h"
#include "ui_bridge.h"
#include "wpe_hook_internal.h"

// ============================================================================
// 最新活动：剩余次数查询与回填
//
// 各活动 open_ui 响应会把剩余次数解析进各自状态的 playCount。这里逐个下发
// open_ui 探针并回填前端：
//   - 有响应且解析出次数：按 playCount 回填（0 表示次数已用完，前端禁用该行）。
//   - 未连接、超时或无法解析：上报 -1，不把未知误当作次数用完。
//
// 探针使用比常规流程更短的超时：过期活动不会响应，若沿用 3s 超时，当前活动会
// 让刷新静默挂起过久。刷新过程中回显进度，结束时给出汇总，避免一直停留在
// “正在获取活动剩余次数...”。
// 必须在所有活动实现之后定义，故置于文件末尾。
// ============================================================================
namespace {

// 探针超时：比常规流程的 TIMEOUT_RESPONSE(3s) 更短，过期活动需尽快跳过。
constexpr DWORD kActivityCountProbeTimeoutMs = 1500;

// 防止重复点击“刷新次数”导致多个查询线程相互抢占响应等待。
std::atomic<bool> g_activityCountRefreshing{false};

// 直接构造进入活动的探针封包，协议字节与各活动 SendActNNNOpenUIPacket 一致，
// 但使用更短超时。各活动响应处理器只读取 operation/playCount，不依赖
// waitingResponse 预置，故此处无需先置位等待标记。
bool ProbeActivityOpenUI(uint32_t activityId) {
    // 705/762 等活动的进入操作是 "game_info"，不能一律用 "open_ui"。
    std::vector<BYTE> packet = BuildActivityPacket(
        Opcode::ACTIVITY_QINGYANG_NEW_SEND, activityId,
        GetLatestActivityOpenUIOperation(activityId), {});
    if (packet.empty()) {
        return false;
    }

    return SendPacket(
               0,
               packet.data(),
               static_cast<DWORD>(packet.size()),
               Opcode::ACTIVITY_QUERY_BACK,
               kActivityCountProbeTimeoutMs,
               activityId,
               true) != FALSE;
}

}  // anonymous namespace

void QueryActivityCountsAsync() {
    bool expected = false;
    if (!g_activityCountRefreshing.compare_exchange_strong(expected, true)) {
        UIBridge::Instance().UpdateHelperText(L"正在刷新活动次数，请稍候...");
        return;
    }

    // 走受管线程：退出时能收住，不再是一条没人等的线程。
    const bool threadStarted = StartManagedThreadOnce(L"activity_counts", [](LPVOID) -> DWORD {
        struct RefreshGuard {
            ~RefreshGuard() { g_activityCountRefreshing = false; }
        } refreshGuard;
        if (!IsWpeHookInitialized()) {
            return 0;
        }

        std::vector<uint32_t> activityIds;
        GetLatestActivityIds(activityIds);
        const int activityCount = static_cast<int>(activityIds.size());
        if (activityCount == 0) {
            UIBridge::Instance().UpdateHelperText(L"没有当前周活动可查询");
            return 0;
        }

        // 未连接游戏时不应把活动判成“已过期”，只上报未知（-1）并提示。
        if (g_LastGameSocket.load() == 0) {
            for (const uint32_t activityId : activityIds) {
                ReportActivityCount(activityId, -1);
            }
            UIBridge::Instance().UpdateHelperText(L"未连接游戏，无法获取活动次数");
            return 0;
        }

        int availableCount = 0;
        int unavailableCount = 0;

        for (int i = 0; i < activityCount; ++i) {
            if (!IsWpeHookInitialized() || ManagedThread::StopRequested()) {
                break;
            }

            const uint32_t activityId = activityIds[static_cast<std::size_t>(i)];

            wchar_t progress[128];
            swprintf_s(
                progress,
                L"正在获取活动次数 (%d/%d)：%s",
                i + 1,
                activityCount,
                GetLatestActivityName(activityId));
            UIBridge::Instance().UpdateHelperText(progress);

            // 最新活动的一键流程与探针共用同一响应通道（都会清 waitingResponse），
            // 抢不到占用时上报「未知」，不能误判成「不可用/已过期」。
            const bool needProbeLock = IsLatestActivity(activityId);
            if (needProbeLock && !BeginLatestActivityProbe(activityId)) {
                ReportActivityCount(activityId, -1);
                ++unavailableCount;
                continue;
            }

            struct ProbeGuard {
                uint32_t id;
                bool held;
                void Release() {
                    if (held) EndLatestActivityProbe(id);
                    held = false;
                }
                ~ProbeGuard() { Release(); }
            } probeGuard{activityId, needProbeLock};

            const uint64_t previousCount = GetLatestActivityCountSnapshot(activityId);
            if (!ProbeActivityOpenUI(activityId)) {
                if (ManagedThread::StopRequested()) return 0;
                ReportActivityCount(activityId, -1);
                ++unavailableCount;
                probeGuard.Release();
                if (!ManagedThread::SleepCancellable(120)) return 0;
                continue;
            }

            // 响应通知早于实际解析；只接受探针启动后发布的本地快照。
            constexpr DWORD kParseTimeoutMs = 500;
            constexpr DWORD kParseWaitSliceMs = 20;
            const ULONGLONG deadline = GetTickCount64() + kParseTimeoutMs;
            uint64_t snapshot = GetLatestActivityCountSnapshot(activityId);
            while (snapshot == previousCount && GetTickCount64() < deadline) {
                if (!ManagedThread::SleepCancellable(kParseWaitSliceMs)) return 0;
                snapshot = GetLatestActivityCountSnapshot(activityId);
            }
            const int remaining = snapshot == previousCount ? -1 : static_cast<int>(snapshot & 0xffffffffu);
            ReportActivityCount(activityId, remaining);
            if (remaining < 0) ++unavailableCount;
            else ++availableCount;

            probeGuard.Release();
            if (!ManagedThread::SleepCancellable(120)) return 0;
        }

        if (ManagedThread::StopRequested()) return 0;
        wchar_t summary[160];
        swprintf_s(
            summary,
            L"刷新完成：当前活动查询成功 %d 个，未取得次数 %d 个",
            availableCount,
            unavailableCount);
        UIBridge::Instance().UpdateHelperText(summary);

        return 0;
    }, nullptr);

    if (threadStarted) {
        return;
    }

    g_activityCountRefreshing = false;
    UIBridge::Instance().UpdateHelperText(L"刷新活动次数失败：无法创建查询线程");
}
