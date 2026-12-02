#pragma once
#include <windows.h>
#include <cstdint>

namespace WpeHook {
// 只维护这个版本字面量，标题、显示字符串及旧更新协议的数值表示均由它派生。
#define KB_APP_VERSION 1.18
#define KB_STRINGIFY_IMPL(value) #value
#define KB_STRINGIFY(value) KB_STRINGIFY_IMPL(value)
#define KB_WIDEN_IMPL(value) L##value
#define KB_WIDEN(value) KB_WIDEN_IMPL(value)
constexpr wchar_t APP_VERSION_W[] = KB_WIDEN(KB_STRINGIFY(KB_APP_VERSION));
constexpr float APP_VERSION_NUM = static_cast<float>(KB_APP_VERSION);
constexpr wchar_t APP_WINDOW_TITLE_W[] = L"卡布西游浮影微端 V" KB_WIDEN(KB_STRINGIFY(KB_APP_VERSION));
#undef KB_WIDEN
#undef KB_WIDEN_IMPL
#undef KB_STRINGIFY
#undef KB_STRINGIFY_IMPL
#undef KB_APP_VERSION
constexpr int DANCE_MAX_DAILY_COUNT = 3;
constexpr DWORD TIMEOUT_RESPONSE = 3000;
constexpr DWORD TIMEOUT_SEND = 5000;
constexpr DWORD TIMEOUT_RETRY_INTERVAL = 500;
}

BOOL InitializeHooks();
VOID UninitializeHooks();
VOID StartIntercept();
VOID StopIntercept();
VOID SetInterceptType(BOOL bSend, BOOL bRecv);
