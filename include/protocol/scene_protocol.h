#pragma once

#include <windows.h>

#include <cstdint>

// 通用场景协议：等待参数由业务调用方决定，不引入活动状态。
BOOL SendEnterScenePacket(int mapId, uint32_t expectedOpcode = 0, DWORD timeoutMs = 0);
BOOL SendExitScenePacket(uint32_t userId);
