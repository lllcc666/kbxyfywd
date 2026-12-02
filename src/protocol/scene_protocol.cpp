#include "scene_protocol.h"

#include "packet_builder.h"
#include "packet_io.h"

// ENTER_SCENE 的 Params 为场景 ID；保留调用方指定的回包等待语义。
BOOL SendEnterScenePacket(int mapId, uint32_t expectedOpcode, DWORD timeoutMs) {
    auto packet = PacketBuilder()
        .SetOpcode(Opcode::ENTER_SCENE_SEND)
        .SetParams(static_cast<uint32_t>(mapId))
        .Build();

    return SendPacket(0, packet.data(), static_cast<DWORD>(packet.size()), expectedOpcode, timeoutMs);
}

// EXIT_WORLD 的 Params 为玩家 ID；这里只发送，不代替业务判断是否已离开。
BOOL SendExitScenePacket(uint32_t userId) {
    auto packet = PacketBuilder()
        .SetOpcode(Opcode::EXIT_WORLD_SEND)
        .SetParams(userId)
        .Build();
    return SendPacketBytes(packet);
}
