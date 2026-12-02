#include <windows.h>
#include <condition_variable>
#include <chrono>
#include <mutex>

#include <string>
#include <vector>

#include "dungeon_jump.h"
#include "hook_shared.h"
#include "managed_thread.h"
#include "packet_builder.h"
#include "packet_parser.h"
#include "packet_protocol.h"
#include "ui_bridge.h"
#include "activity_actions.h"
#include "packet_io.h"
#include "wpe_hook_internal.h"

// ============================================================================
// 副本跳层功能实现 (DungeonJump)
// ============================================================================

// 副本跳层全局状态
DungeonJumpState g_dungeonJumpState;
static std::mutex g_dungeonJumpMutex;
static std::condition_variable g_dungeonJumpFinished;

// 外部变量声明（来自packet_parser.cpp）

BOOL SendDungeonJumpLayerPacket(int layer) {
    if (layer < 1 || layer > 9999) {
        return FALSE;
    }
    
    // 构造跳层封包: Opcode=1186180, Params=0, Body=[layer(4B小端序)]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::JUMP_LAYER_SEND)
        .SetParams(0)
        .WriteInt32(layer)
        .Build();
    
    BOOL result = SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()),
                              DungeonJump::JUMP_LAYER_BACK, 3000);
    
    if (result) {
        wchar_t msg[256];
        swprintf_s(msg, L"副本跳层：发送跳层请求到第%d层", layer);
        UIBridge::Instance().UpdateHelperText(msg);
    }
    
    return result;
}

BOOL SendQueryDungeonInfoPacket() {
    // 构造查询副本信息封包: Opcode=1184317, Params=0, Body=[]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::QUERY_DUNGEON_INFO)
        .SetParams(0)
        .Build();
    
    return SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()),
                      DungeonJump::QUERY_DUNGEON_BACK, 3000);
}

BOOL SendPrepareBattlePacket() {
    // 构造准备战斗封包: Opcode=1184782, Params=0, Body=[]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::PREPARE_BATTLE)
        .SetParams(0)
        .Build();
    
    return SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()),
                      DungeonJump::PREPARE_BATTLE_BACK, 3000);
}

BOOL SendDungeonActivityPacket(int activityId, int opType, int param) {
    // 构造副本活动操作封包: Opcode=旧活动总线, Params=activityId, Body=[opType, param]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::DUNGEON_ACTIVITY_SEND)
        .SetParams(activityId)
        .WriteInt32(opType)
        .WriteInt32(param)
        .Build();
    
    return SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()),
                      DungeonJump::ACTIVITY_BACK, 3000, static_cast<uint32_t>(activityId), true);
}

BOOL SendCompleteJumpPacket() {
    // 构造完成跳层封包: Opcode=1184771, Params=19012, Body=[]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::COMPLETE_JUMP)
        .SetParams(19012)
        .Build();
    
    BOOL result = SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()),
                             DungeonJump::COMPLETE_JUMP_BACK, 3000);
    
    if (result) {
        UIBridge::Instance().UpdateHelperText(L"副本跳层：完成跳层操作");
    }
    
    return result;
}

BOOL SendPutSpiritToStorePacket(int spiritId) {
    // 构造存入妖怪仓库封包: Opcode=1187333, Params=spiritId, Body=[4, 0]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::PUT_SPIRIT_STORE)
        .SetParams(spiritId)
        .WriteInt32(4)
        .WriteInt32(0)
        .Build();
    
    return SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()));
}

BOOL SendGetSpiritFromStorePacket(int spiritId) {
    // 构造取出妖怪仓库封包: Opcode=1187333, Params=spiritId, Body=[0, 4]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::PUT_SPIRIT_STORE)
        .SetParams(spiritId)
        .WriteInt32(0)
        .WriteInt32(4)
        .Build();
    
    return SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()));
}

BOOL SendSetFirstSpiritPacket(int spiritId) {
    // 构造设置首发妖怪封包: Opcode=1187344, Params=0, Body=[spiritId]
    auto packet = PacketBuilder()
        .SetOpcode(DungeonJump::SET_FIRST_SPIRIT)
        .SetParams(0)
        .WriteInt32(spiritId)
        .Build();
    
    return SendPacket(g_LastGameSocket, packet.data(), static_cast<DWORD>(packet.size()));
}

std::vector<MonsterItem> FilterHighLevelMonsters(const std::vector<MonsterItem>& monsters) {
    std::vector<MonsterItem> result;
    for (const auto& monster : monsters) {
        if (monster.level > 50) {
            result.push_back(monster);
        }
    }
    return result;
}

int FindFirstSpiritId(const std::vector<MonsterItem>& monsters) {
    for (const auto& monster : monsters) {
        if (monster.isfirst == 1) {
            return monster.id;
        }
    }
    return 0;
}

// 副本跳层异步线程
static void DungeonJumpThreadProc(int targetLayer) {
    const auto cancelled = [] {
        return !g_dungeonJumpState.isRunning.load() || ManagedThread::StopRequested();
    };
    
    // 跳层开始
    UIBridge::Instance().UpdateHelperText(L"跳层开始");
    
    // 查询妖怪背包
    if (cancelled() || !SendQueryMonsterPacket()) return;
    for (int i = 0; i < 30 && !g_dungeonJumpState.monsterDataReceived.load(); ++i) {
        if (cancelled() || !ManagedThread::SleepCancellable(100)) return;
    }
    if (cancelled() || !g_dungeonJumpState.monsterDataReceived.load()) return;

    const MonsterData monsterData = SnapshotMonsterData();
    if (monsterData.monsters.empty()) return;

    const auto highLevelMonsters = FilterHighLevelMonsters(monsterData.monsters);
    const int originalFirstSpiritId = FindFirstSpiritId(monsterData.monsters);
    std::vector<int> storedMonsterIds;
    storedMonsterIds.reserve(highLevelMonsters.size());
    for (const auto& monster : highLevelMonsters) {
        if (cancelled()) goto CLEANUP;
        if (SendPutSpiritToStorePacket(monster.id)) {
            storedMonsterIds.push_back(monster.id);
            ManagedThread::SleepCancellable(200);
        }
    }
    if (cancelled()) goto CLEANUP;
    
    // ========== 执行完整跳层流程（使用ResponseWaiter等待响应） ==========
    
    // 1. 发送跳层封包，等待返回 1317252
    if (!SendDungeonJumpLayerPacket(targetLayer)) {
        goto CLEANUP;
    }
    
    if (cancelled()) goto CLEANUP;
    
    // 2. 进入地图，等待返回 1315395 (使用项目中已有的 Opcode::ENTER_SCENE_BACK)
    if (!SendEnterScenePacket(DungeonJump::DUNGEON_MAP_ID, Opcode::ENTER_SCENE_BACK, 5000)) {
        goto CLEANUP;
    }
    
    if (cancelled()) goto CLEANUP;
    
    // 3. 查询副本信息，等待返回 1315086
    if (!SendQueryDungeonInfoPacket()) {
        goto CLEANUP;
    }
    
    if (cancelled()) goto CLEANUP;
    
    // 4. 准备战斗，等待返回 1315854
    if (!SendPrepareBattlePacket()) {
        goto CLEANUP;
    }
    
    if (cancelled()) goto CLEANUP;
    
    // 5. 活动操作900，等待返回 ACTIVITY_QINGYANG_BACK
    if (!SendDungeonActivityPacket(DungeonJump::ACTIVITY_ID_900, 1, DungeonJump::DUNGEON_MAP_ID)) {
        goto CLEANUP;
    }
    
    if (cancelled()) goto CLEANUP;
    
    // 6. 活动操作902，等待返回 ACTIVITY_QINGYANG_BACK
    if (!SendDungeonActivityPacket(DungeonJump::ACTIVITY_ID_902, 1, DungeonJump::DUNGEON_MAP_ID)) {
        goto CLEANUP;
    }
    
    if (cancelled()) goto CLEANUP;
    
    // 7. 活动操作325，等待返回 ACTIVITY_QINGYANG_BACK
    if (!SendDungeonActivityPacket(DungeonJump::ACTIVITY_ID_325, 4, DungeonJump::DUNGEON_MAP_ID)) {
        goto CLEANUP;
    }
    
    if (cancelled()) goto CLEANUP;
    
    // 8. 完成跳层，等待返回 1315843
    if (!SendCompleteJumpPacket()) {
        goto CLEANUP;
    }
    
    // 跳层完成
    if (!cancelled()) UIBridge::Instance().UpdateHelperText(L"跳层完成");
    
    // 清理和恢复流程（无提示）
CLEANUP:
    // 恢复只针对本次确实记录为已存入的妖怪，不受停止标志影响。
    for (const int id : storedMonsterIds) {
        if (SendGetSpiritFromStorePacket(id)) ManagedThread::SleepCancellable(200);
    }
    if (!storedMonsterIds.empty() && originalFirstSpiritId > 0) {
        SendSetFirstSpiritPacket(originalFirstSpiritId);
        ManagedThread::SleepCancellable(200);
    }
}

BOOL StartOneKeyDungeonJumpPacket(int targetLayer) {
    std::lock_guard<std::mutex> lock(g_dungeonJumpMutex);
    if (!g_dungeonJumpState.threadFinished) return FALSE;
    g_dungeonJumpState.monsterDataReceived = false;
    g_dungeonJumpState.isRunning = true;
    g_dungeonJumpState.threadFinished = false;

    if (!ManagedThread::Start(L"dungeon_jump", [targetLayer]() {
            struct FinishGuard {
                ~FinishGuard() {
                    std::lock_guard<std::mutex> finishLock(g_dungeonJumpMutex);
                    g_dungeonJumpState.isRunning = false;
                    g_dungeonJumpState.threadFinished = true;
                    g_dungeonJumpFinished.notify_all();
                }
            } finishGuard;
            DungeonJumpThreadProc(targetLayer);
        })) {
        g_dungeonJumpState.isRunning = false;
        g_dungeonJumpState.threadFinished = true;
        return FALSE;
    }
    return TRUE;
}

bool StopDungeonJump() {
    std::unique_lock<std::mutex> lock(g_dungeonJumpMutex);
    g_dungeonJumpState.isRunning = false;
    // 超时也不能提前释放占位：只有 worker 完成恢复后才允许再次启动。
    return g_dungeonJumpFinished.wait_for(lock, std::chrono::seconds(5), [] {
        return g_dungeonJumpState.threadFinished;
    });
}
