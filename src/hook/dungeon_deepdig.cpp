#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>

#include "battle_six.h"
#include "byte_reader.h"
#include "managed_thread.h"
#include "packet_builder.h"
#include "wpe_hook_internal.h"

// 深度挖宝 owner：会话、剩余次数和自动循环状态统一由该状态对象维护。

DeepDigState g_deepDigState;

namespace {
constexpr uint32_t kDeepDigActivityId = 668;
constexpr DWORD kDeepDigQueryTimeoutMs = 3000;
constexpr DWORD kDeepDigQueryPollMs = 20;
std::atomic<bool> g_deepDigQueryParsed{false};
}

// 查询深度挖宝剩余次数
// AS3 MsgDoc.OP_CLIENT_ACTIVITY_QINGYANG_NEW 配对 send=1185429/back=1316501；
// ActivityModel.onGetNewActivityBack 按 params=668 分派 open_ui DTO。
BOOL SendQueryDeepDigCountPacket() {
    g_deepDigQueryParsed.store(false);
    g_deepDigState.waitingQuery.store(true);

    auto packet = PacketBuilder()
        .SetOpcode(Opcode::ACTIVITY_ACTION_SEND)
        .SetParams(kDeepDigActivityId)
        .WriteString("open_ui")
        .Build();

    const BOOL received = SendPacket(
        0,
        packet.data(),
        static_cast<DWORD>(packet.size()),
        Opcode::ACTIVITY_QUERY_BACK,
        kDeepDigQueryTimeoutMs,
        kDeepDigActivityId,
        true);
    if (!received) {
        g_deepDigState.waitingQuery.store(false);
        return FALSE;
    }

    // recv 先通知协议 waiter，业务 DTO 仍在分发队列里；不能返回旧次数。
    const ULONGLONG deadline = GetTickCount64() + kDeepDigQueryTimeoutMs;
    while (g_deepDigState.waitingQuery.load()) {
        if (GetTickCount64() >= deadline ||
            !ManagedThread::SleepCancellable(kDeepDigQueryPollMs)) {
            g_deepDigState.waitingQuery.store(false);
            return FALSE;
        }
    }
    return g_deepDigQueryParsed.load() ? TRUE : FALSE;
}

// 处理深度挖宝查询响应
void ProcessDeepDigQueryResponse(const GamePacket& packet) {
    if (!g_deepDigState.waitingQuery.load()) return;
    size_t offset = 0;
    ByteReader reader(packet.body, offset);
    std::string operation;
    int32_t remainingCount = 0;
    const bool parsed = [&] {
        // AS3 ActivityModel.onAct668Update:1041-1053：UTF + digNum +
        // badgeNum + mapNum + mapNum 对 (map, scene)，必须全读完才发布次数。
        if (!reader.ReadString(operation) || operation != "open_ui") return false;
        remainingCount = reader.I32();
        (void)reader.I32();  // badgeNum
        const int32_t mapCount = reader.I32();
        constexpr size_t kMapEntryBytes = 2 * sizeof(int32_t);
        if (!reader.ok() || remainingCount < 0 || mapCount < 0 ||
            static_cast<size_t>(mapCount) > reader.Remaining() / kMapEntryBytes) {
            return false;
        }
        for (int32_t i = 0; i < mapCount; ++i) {
            (void)reader.I32();  // map
            (void)reader.I32();  // scene
        }
        return reader.ok();
    }();

    if (parsed) {
        g_deepDigState.remainingCount.store(remainingCount);
    } else {
        OutputDebugStringW(L"DeepDig: invalid open_ui response; keeping previous count\n");
    }
    g_deepDigQueryParsed.store(parsed);
    // 坏包同样结束本次等待，但绝不把读取器越界返回的 0 当服务端次数。
    g_deepDigState.waitingQuery.store(false);
}

// 处理深度挖宝响应
void ProcessDeepDigResponse(const GamePacket& packet) {
    if (!g_deepDigState.waitingResponse.load()) return;
    // 1315861 是所有小游戏共用的回包 opcode（深挖 12、知识小天地 10003，
    // 以及用户手动开的任何一局），必须按 gameType 过滤。否则别的小游戏
    // 回的 act==0 会被当成本局的 sessionId 塞进结算包。
    if (packet.params != static_cast<uint32_t>(Opcode::GAME_TYPE_DEEP_DIG)) return;
    if (packet.body.size() < 8) return;

    size_t offset = 0;
    ByteReader reader(packet.body, offset);

    int32_t act = reader.I32();
    int32_t result = reader.I32();

    // act == 0 才是正常开局，result 就是 sessionId（littlegameView.as:137-150）。
    // act == -1 服务端关连接、act == 4 是结算结果，都说明这局没法继续，
    // 一律清标志让调用方别再等，避免异常时白等满 5 秒。
    // 结算包由 DailyTaskThreadProc 统一发一次，这里绝不补发。
    if (act == 0) {
        g_deepDigState.sessionId.store(result);
    }
    g_deepDigState.waitingResponse.store(false);
}
