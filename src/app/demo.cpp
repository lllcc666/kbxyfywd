#include <windows.h>
#include <dwmapi.h>
#include <cstdlib>
#include <string>
#include <vector>
#include <WebView2.h>
#include <MinHook.h>
#include <MemoryModule.h>
#include <atlbase.h>
#include <atlwin.h>
#include <exdisp.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <winhttp.h>
#include <wininet.h>
#include <atomic>
#include <memory>
#include <new>

// 包含嵌入的WebView2Loader.dll数据
#include "embedded/webview2loader_data.h"                                 

// 包含嵌入的变速器DLL数据
#include "embedded/speed_x64_data.h"

// 包含嵌入的HTML内容头文件
#include "embedded/ui_html.h"

// 包含WPE Hook头文件
#include "managed_thread.h"
#include "hook_lifecycle.h"
#include "activity_actions.h"
#include "packet_io.h"
#include "packet_hijack.h"
#include "app_host.h"
#include "packet_parser.h"
#include "utils.h"
#include "ui_bridge.h"
#include "web_message_handler.h"
#include "window_messages.h"

// 初始化ATL模块
CComModule _Module;

// WebView2 环境和控制器指针
ICoreWebView2Environment* g_env = nullptr;
ICoreWebView2Controller* g_controller = nullptr;
ICoreWebView2* g_webview = nullptr;

namespace {

// WebView2 callbacks and teardown run on the window thread. A token is only
// registered after the corresponding add call succeeds; zero is a valid token.
struct WebViewEventRegistration {
    EventRegistrationToken token{};
    bool registered = false;
};
WebViewEventRegistration g_messageRegistration;
WebViewEventRegistration g_navigationRegistration;

enum class WebViewStartup { Environment, Controller, Navigation, Ready, Failed, Closing };
WebViewStartup g_webViewStartup = WebViewStartup::Environment;
constexpr UINT kWebViewStartupErrorMessage = WM_APP + 1;
HRESULT g_webViewStartupResult = S_OK;
const wchar_t* g_webViewStartupError = nullptr;
bool g_webViewEnvironmentRequestPending = false;

}  // namespace

// WebBrowser控件相关变量
CAxWindow g_axWindow;
CComPtr<IWebBrowser2> g_pWebBrowser;
HWND g_hwnd_webbrowser = nullptr;

// 主窗口句柄
std::atomic<HWND> g_hWnd{nullptr};

// 加载遮罩窗口句柄
HWND g_hwnd_loading = nullptr;
UINT_PTR g_loading_timer = 0;
int g_loading_angle = 0;

// 初始页面导航完成之前保留遮罩。看门狗挂在主窗口，即使遮罩创建失败也能报告超时。
constexpr UINT_PTR kOverlayWatchdogTimerId = 2;
constexpr UINT kOverlayTimeoutMs = 15000;

// WebView2Loader.dll的内存加载相关
HMEMORYMODULE g_webView2LoaderModule = nullptr;

// 变速器相关
HMEMORYMODULE g_speedhackModule = nullptr;
typedef void (__stdcall *PFN_INITIALIZESPEEDHACK)(float);
PFN_INITIALIZESPEEDHACK g_pfnInitializeSpeedhack = nullptr;

// 版本检查相关常量
// 版本号只有一个真相源：WpeHook::APP_VERSION_NUM / APP_VERSION_W。
constexpr float CURRENT_VERSION = WpeHook::APP_VERSION_NUM;
constexpr wchar_t VERSION_CHECK_URL[] = L"https://gitee.com/deepmoutains/kxby-release-detection/raw/master/data.txt";
constexpr wchar_t UPDATE_DOWNLOAD_URL[] = L"https://wwbov.lanzout.com/b03ancytve";

// MinHook库函数指针类型定义
typedef MH_STATUS(WINAPI* PFN_MH_INITIALIZE)(void);
typedef MH_STATUS(WINAPI* PFN_MH_UNINITIALIZE)(void);
typedef MH_STATUS(WINAPI* PFN_MH_CREATEHOOK)(LPVOID pTarget, LPVOID pDetour, LPVOID* ppOriginal);
typedef MH_STATUS(WINAPI* PFN_MH_ENABLEHOOK)(LPVOID pTarget);
typedef MH_STATUS(WINAPI* PFN_MH_DISABLEHOOK)(LPVOID pTarget);

// MinHook库函数指针声明
extern PFN_MH_INITIALIZE g_pfnMH_Initialize;
extern PFN_MH_UNINITIALIZE g_pfnMH_Uninitialize;
extern PFN_MH_CREATEHOOK g_pfnMH_CreateHook;
extern PFN_MH_ENABLEHOOK g_pfnMH_EnableHook;
extern PFN_MH_DISABLEHOOK g_pfnMH_DisableHook;

// 远程DLL下载地址
// 加载变速器DLL
bool LoadSpeedhackFromMemory() {
    if (g_speedhackModule) return true; // 已经加载过了

    g_speedhackModule = MemoryLoadLibrary((const void*)g_SpeedX64Data, g_SpeedX64Size);
    if (!g_speedhackModule) {
        return false;
    }
    
    g_pfnInitializeSpeedhack = (PFN_INITIALIZESPEEDHACK)MemoryGetProcAddress(g_speedhackModule, "InitializeSpeedhack");
    
    // 获取 DLL 中的 hook 相关导出函数地址
    void* pSpeedhackGetTickCount64 = MemoryGetProcAddress(g_speedhackModule, "speedhackversion_GetTickCount64");
    void* pSpeedhackGetTickCount = MemoryGetProcAddress(g_speedhackModule, "speedhackversion_GetTickCount");
    void* pSpeedhackQueryPerformanceCounter = MemoryGetProcAddress(g_speedhackModule, "speedhackversion_QueryPerformanceCounter");

    // 获取 DLL 中的真实地址存储变量地址
    void** ppRealGetTickCount64 = (void**)MemoryGetProcAddress(g_speedhackModule, "realGetTickCount64");
    void** ppRealGetTickCount = (void**)MemoryGetProcAddress(g_speedhackModule, "realGetTickCount");
    void** ppRealQueryPerformanceCounter = (void**)MemoryGetProcAddress(g_speedhackModule, "realQueryPerformanceCounter");

    // 获取系统原始函数地址
    HMODULE hKernel32 = GetModuleHandleW(L"kernel32.dll");
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    HMODULE hWinmm = GetModuleHandleW(L"winmm.dll");

    void* pOrigGetTickCount64 = (void*)GetProcAddress(hKernel32, "GetTickCount64");
    void* pOrigGetTickCount = (void*)GetProcAddress(hKernel32, "GetTickCount");
    void* pOrigQueryPerformanceCounter = (void*)GetProcAddress(hNtdll, "RtlQueryPerformanceCounter");
    void* pOrigTimeGetTime = (void*)GetProcAddress(hWinmm, "timeGetTime");

    // 设置 DLL 内部的回调地址，防止 DLL 内部未正确初始化
    if (ppRealGetTickCount64) *ppRealGetTickCount64 = pOrigGetTickCount64;
    if (ppRealGetTickCount) *ppRealGetTickCount = pOrigGetTickCount;
    if (ppRealQueryPerformanceCounter) *ppRealQueryPerformanceCounter = pOrigQueryPerformanceCounter;

    // 使用 MinHook 进行 HOOK
    if (g_pfnMH_CreateHook && g_pfnMH_EnableHook) {
        if (pSpeedhackGetTickCount64 && pOrigGetTickCount64) {
            g_pfnMH_CreateHook(pOrigGetTickCount64, pSpeedhackGetTickCount64, (LPVOID*)ppRealGetTickCount64);
            g_pfnMH_EnableHook(pOrigGetTickCount64);
        }
        if (pSpeedhackGetTickCount && pOrigGetTickCount) {
            g_pfnMH_CreateHook(pOrigGetTickCount, pSpeedhackGetTickCount, (LPVOID*)ppRealGetTickCount);
            g_pfnMH_EnableHook(pOrigGetTickCount);
        }
        if (pSpeedhackQueryPerformanceCounter && pOrigQueryPerformanceCounter) {
            g_pfnMH_CreateHook(pOrigQueryPerformanceCounter, pSpeedhackQueryPerformanceCounter, (LPVOID*)ppRealQueryPerformanceCounter);
            g_pfnMH_EnableHook(pOrigQueryPerformanceCounter);
        }
        // timeGetTime 也跳转到 GetTickCount 的实现（参考类_变速.xc）
        if (pSpeedhackGetTickCount && pOrigTimeGetTime) {
            g_pfnMH_CreateHook(pOrigTimeGetTime, pSpeedhackGetTickCount, nullptr);
            g_pfnMH_EnableHook(pOrigTimeGetTime);
        }
    }

    return true;
}

// 游戏静音状态唯一 owner：音频会话快照和当前静音标记由这里统一维护。
std::atomic<bool> g_isGameMuted{false};

// 音频会话状态：恢复音量时要用的"静音前"快照。
// 当前是否静音由 g_isGameMuted 单独维护——这里再存一份就会出现
// 「两个字段说两套话」的问题（历史上 isMuted 字段从未被读写过）。
struct ProgramAudioSessionState {
    float originalVolume;  // 原始音量 (0.0 - 1.0)
    bool originalMuted;    // 原始静音状态
};

ProgramAudioSessionState g_audioSessionState = { 1.0f, false };

// 封包窗口状态
bool g_is_packet_window_visible = false;
RECT g_packet_window_rect = { 0 };

// 自定义消息：在UI线程执行JS

// 外部函数声明（来自 wpe_hook.cpp）
extern BOOL SavePacketListToFile(const std::wstring& filePath);
extern BOOL LoadPacketListFromFile(const std::wstring& filePath);

// 文件选择器辅助函数声明
std::wstring ShowSaveFileDialog(const std::wstring& initialDir = L"",
                                 const std::wstring& defaultFileName = L"",
                                 const std::wstring& filter = L"");
std::wstring ShowOpenFileDialog(const std::wstring& initialDir = L"",
                                 const std::wstring& filter = L"");

// 获取本程序的音频会话控制接口
bool GetProgramAudioSession(IAudioSessionControl** ppSessionControl) {
    HRESULT hr = S_OK;
    CComPtr<IMMDeviceEnumerator> pEnumerator;
    CComPtr<IMMDevice> pDevice;
    CComPtr<IAudioSessionManager2> pSessionManager2;
    CComPtr<IAudioSessionEnumerator> pSessionEnumerator;
    int sessionCount = 0;
    
    // 创建设备枚举器
    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL,
                         __uuidof(IMMDeviceEnumerator), (void**)&pEnumerator);
    if (FAILED(hr)) {
        return false;
    }
    
    // 获取默认音频输出设备
    hr = pEnumerator->GetDefaultAudioEndpoint(eRender, eConsole, &pDevice);
    if (FAILED(hr)) {
        return false;
    }
    
    // 获取音频会话管理器
    hr = pDevice->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL,
                          NULL, (void**)&pSessionManager2);
    if (FAILED(hr)) {
        return false;
    }
    
    // 获取会话枚举器
    hr = pSessionManager2->GetSessionEnumerator(&pSessionEnumerator);
    if (FAILED(hr)) {
        return false;
    }
    
    // 获取会话数量
    hr = pSessionEnumerator->GetCount(&sessionCount);
    if (FAILED(hr)) {
        return false;
    }
    
    // 获取当前进程ID
    DWORD currentProcessId = GetCurrentProcessId();
    
    // 遍历所有音频会话，查找本程序的会话
    for (int i = 0; i < sessionCount; i++) {
        CComPtr<IAudioSessionControl> pSessionControl;
        CComPtr<IAudioSessionControl2> pSessionControl2;
        DWORD sessionProcessId = 0;
        
        hr = pSessionEnumerator->GetSession(i, &pSessionControl);
        if (FAILED(hr)) {
            continue;
        }
        
        // 尝试获取 IAudioSessionControl2 接口
        hr = pSessionControl->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&pSessionControl2);
        if (FAILED(hr)) {
            continue;
        }
        
        // 获取会话所属的进程ID
        hr = pSessionControl2->GetProcessId(&sessionProcessId);
        if (FAILED(hr)) {
            continue;
        }
        
        // 如果找到本程序的会话
        if (sessionProcessId == currentProcessId) {
            *ppSessionControl = pSessionControl.Detach();
            return true;
        }
    }
    
    // 未找到本程序的音频会话
    return false;
}

namespace {

constexpr DWORD IE_CACHE_ENTRY_TYPES =
    NORMAL_CACHE_ENTRY |
    STICKY_CACHE_ENTRY |
    TRACK_OFFLINE_CACHE_ENTRY |
    TRACK_ONLINE_CACHE_ENTRY;

bool CollectIECacheEntryUrls(std::vector<std::wstring>& cacheUrls) {
    DWORD entryInfoSize = 0;
    HANDLE findHandle = FindFirstUrlCacheEntryW(nullptr, nullptr, &entryInfoSize);
    if (!findHandle) {
        const DWORD lastError = GetLastError();
        if (lastError == ERROR_NO_MORE_ITEMS) {
            return true;
        }

        if (lastError != ERROR_INSUFFICIENT_BUFFER) {
            return false;
        }
    }

    std::vector<BYTE> entryBuffer(entryInfoSize);
    auto* entryInfo = reinterpret_cast<INTERNET_CACHE_ENTRY_INFOW*>(entryBuffer.data());
    findHandle = FindFirstUrlCacheEntryW(nullptr, entryInfo, &entryInfoSize);
    if (!findHandle) {
        return GetLastError() == ERROR_NO_MORE_ITEMS;
    }

    while (true) {
        if (entryInfo->lpszSourceUrlName != nullptr &&
            (entryInfo->CacheEntryType & IE_CACHE_ENTRY_TYPES) != 0) {
            cacheUrls.emplace_back(entryInfo->lpszSourceUrlName);
        }

        entryInfoSize = 0;
        // 传 nullptr 探下一次所需长度：按 API 契约这次调用必然返回 FALSE 并置
        // ERROR_INSUFFICIENT_BUFFER，所以这里不能当"还有下一项"来判断——
        // 真实的下一次读取在循环头 FindNextUrlCacheEntryW 里。
        (void)FindNextUrlCacheEntryW(findHandle, nullptr, &entryInfoSize);

        DWORD lastError = GetLastError();
        if (lastError == ERROR_NO_MORE_ITEMS) {
            break;
        }

        if (lastError != ERROR_INSUFFICIENT_BUFFER) {
            FindCloseUrlCache(findHandle);
            return false;
        }

        entryBuffer.resize(entryInfoSize);
        entryInfo = reinterpret_cast<INTERNET_CACHE_ENTRY_INFOW*>(entryBuffer.data());
        if (!FindNextUrlCacheEntryW(findHandle, entryInfo, &entryInfoSize)) {
            lastError = GetLastError();
            if (lastError == ERROR_NO_MORE_ITEMS) {
                break;
            }

            FindCloseUrlCache(findHandle);
            return false;
        }
    }

    FindCloseUrlCache(findHandle);
    return true;
}

bool ClearIECacheGroups() {
    GROUPID groupId = 0;
    HANDLE findHandle = FindFirstUrlCacheGroup(0, CACHEGROUP_SEARCH_ALL, nullptr, 0, &groupId, nullptr);
    if (!findHandle) {
        return GetLastError() == ERROR_NO_MORE_ITEMS;
    }

    while (true) {
        DeleteUrlCacheGroup(groupId, CACHEGROUP_FLAG_FLUSHURL_ONDELETE, 0);

        if (!FindNextUrlCacheGroup(findHandle, &groupId, nullptr)) {
            const DWORD lastError = GetLastError();
            FindCloseUrlCache(findHandle);
            return lastError == ERROR_NO_MORE_ITEMS;
        }
    }
}

}  // namespace

bool ClearIECache() {
    std::vector<std::wstring> cacheUrls;
    const bool groupsCleared = ClearIECacheGroups();
    const bool entriesCollected = CollectIECacheEntryUrls(cacheUrls);

    if (entriesCollected) {
        for (const auto& cacheUrl : cacheUrls) {
            if (!cacheUrl.empty()) {
                DeleteUrlCacheEntryW(cacheUrl.c_str());
            }
        }
    }

    InternetSetOptionW(nullptr, INTERNET_OPTION_END_BROWSER_SESSION, nullptr, 0);

    const bool success = groupsCleared && entriesCollected;
    std::wstring jsCode = L"if(window.onClearIECacheFinished) { window.onClearIECacheFinished(";
    jsCode += success ? L"true" : L"false";
    jsCode += L"); }";
    UIBridge::Instance().ExecuteJS(jsCode);

    return success;
}

// 使用Windows Session Audio API只静音本程序
bool ToggleProgramVolume() {
    HRESULT hr = S_OK;
    CComPtr<IAudioSessionControl> pSessionControl;
    CComPtr<ISimpleAudioVolume> pSimpleAudioVolume;
    BOOL bMuted = FALSE;
    float currentVolume = 0.0f;
    
    // 获取本程序的音频会话
    if (!GetProgramAudioSession(&pSessionControl)) {
        return false;
    }
    
    // 获取音量控制接口
    hr = pSessionControl->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&pSimpleAudioVolume);
    if (FAILED(hr)) {
        return false;
    }
    
    // 获取当前音量
    hr = pSimpleAudioVolume->GetMasterVolume(&currentVolume);
    if (FAILED(hr)) {
        return false;
    }
    
    // 获取当前静音状态
    hr = pSimpleAudioVolume->GetMute(&bMuted);
    if (FAILED(hr)) {
        return false;
    }
    
    // 切换静音状态
    if (!g_isGameMuted) {
        // 当前未静音，保存原始状态并静音
        g_audioSessionState.originalVolume = currentVolume;
        g_audioSessionState.originalMuted = (bMuted != FALSE);
        
        // 设置音量为0或静音
        hr = pSimpleAudioVolume->SetMasterVolume(0.0f, NULL);
        if (FAILED(hr)) {
            return false;
        }
        
        g_isGameMuted = true;
    } else {
        // 当前已静音，恢复原始状态
        hr = pSimpleAudioVolume->SetMasterVolume(g_audioSessionState.originalVolume, NULL);
        if (FAILED(hr)) {
            return false;
        }
        
        hr = pSimpleAudioVolume->SetMute(g_audioSessionState.originalMuted, NULL);
        if (FAILED(hr)) {
            return false;
        }
        
        g_isGameMuted = false;
    }
    
    // 更新 JavaScript 端的静音按钮状态
    std::wstring jsCode = L"if(window.updateMuteButtonState) { window.updateMuteButtonState(";
    jsCode += g_isGameMuted ? L"true" : L"false";
    jsCode += L"); }";
    
    UIBridge::Instance().ExecuteJS(jsCode);
    
    return true;
}

// 执行JavaScript脚本的全局函数
HRESULT WINAPI ExecuteScriptInWebView2(const WCHAR* script) {
    if (g_webview) {
        return g_webview->ExecuteScript(script, nullptr);
    }
    return E_FAIL;
}

// 版本检查相关函数
struct VersionInfo {
    float latestVersion;
    std::wstring announcement;
    std::wstring updateContent;
};

namespace {

bool TryParseFloatValue(const std::wstring& text, float& value) {
    const std::wstring trimmed = TrimWhitespace(text);
    if (trimmed.empty()) {
        return false;
    }

    wchar_t* end = nullptr;
    float parsed = static_cast<float>(std::wcstod(trimmed.c_str(), &end));
    if (end == trimmed.c_str() || *end != L'\0') {
        return false;
    }

    value = parsed;
    return true;
}

}  // anonymous namespace

// 从文本内容中解析版本信息（Gitee data.txt 格式）
VersionInfo ParseVersionInfo(const std::wstring& content) {
    VersionInfo info = {CURRENT_VERSION, L"", L""};

    std::wstring currentSection;
    size_t lineStart = 0;

    while (lineStart <= content.length()) {
        size_t lineEnd = content.find(L'\n', lineStart);
        std::wstring line;
        if (lineEnd == std::wstring::npos) {
            line = content.substr(lineStart);
            lineStart = content.length() + 1;
        } else {
            line = content.substr(lineStart, lineEnd - lineStart);
            lineStart = lineEnd + 1;
        }

        // 去除行尾的\r（Windows换行符问题）
        if (!line.empty() && line.back() == L'\r') {
            line.pop_back();
        }
        
        if (line.find(L"最新版本") == 0) {
            // 解析版本号
            size_t pos = line.find(L"：");
            if (pos == std::wstring::npos) pos = line.find(L":");
            if (pos != std::wstring::npos) {
                std::wstring versionStr = line.substr(pos + 1);
                // 去除空白
                versionStr = TrimWhitespace(versionStr);
                if (!TryParseFloatValue(versionStr, info.latestVersion)) {
                    info.latestVersion = CURRENT_VERSION;
                }
            }
            currentSection = L"";
        } else if (line.find(L"版本公告") == 0) {
            currentSection = L"announcement";
            // 检查冒号后是否有内容
            size_t pos = line.find(L"：");
            if (pos == std::wstring::npos) pos = line.find(L":");
            if (pos != std::wstring::npos && pos + 1 < line.length()) {
                info.announcement = line.substr(pos + 1);
                info.announcement = TrimWhitespace(info.announcement);
            }
        } else if (line.find(L"更新内容") == 0) {
            currentSection = L"updateContent";
        } else if (currentSection == L"announcement") {
            // 版本公告的下一行内容
            if (!line.empty()) {
                if (info.announcement.empty()) {
                    info.announcement = line;
                }
            }
            currentSection = L"";
        } else if (currentSection == L"updateContent") {
            // 更新内容的多行内容
            if (line == L"---") {
                currentSection = L"";
            } else if (!line.empty()) {
                if (!info.updateContent.empty()) {
                    info.updateContent += L"\n";
                }
                info.updateContent += line;
            }
        }
    }

    return info;
}

namespace {

constexpr DWORD kVersionRequestTimeoutMs = 10000;
constexpr ULONGLONG kVersionDeadlineMs = 15000;
constexpr DWORD kVersionWaitSliceMs = 50;
constexpr DWORD kVersionReadChunkBytes = 4096;
constexpr size_t kMaxVersionBodyBytes = 64 * 1024;

struct WinHttpHandleCloser {
    void operator()(void* handle) const noexcept { WinHttpCloseHandle(handle); }
};
using ScopedWinHttpHandle = std::unique_ptr<void, WinHttpHandleCloser>;

struct VersionRequestState {
    HANDLE completed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<DWORD> status{0};
    std::atomic<DWORD> bytesRead{0};
    char buffer[kVersionReadChunkBytes];

    void AddRef() noexcept { ++refs; }
    void Release() noexcept {
        if (--refs == 0) {
            delete this;
        }
    }

private:
    ~VersionRequestState() { if (completed) CloseHandle(completed); }
    std::atomic<unsigned int> refs{1};
};

struct VersionRequestStateReleaser {
    void operator()(VersionRequestState* state) const noexcept { state->Release(); }
};

void CALLBACK VersionRequestCallback(HINTERNET, DWORD_PTR context, DWORD status,
                                     LPVOID, DWORD infoLength) {
    auto* state = reinterpret_cast<VersionRequestState*>(context);
    if (!state) return;

    switch (status) {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        // WinHTTP may still call back after WinHttpCloseHandle returns; this is its last callback.
        state->Release();
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        state->bytesRead.store(infoLength);
        [[fallthrough]];
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        state->status.store(status);
        SetEvent(state->completed);
        break;
    }
}

bool AwaitVersionRequest(BOOL started, const VersionRequestState& state,
                         DWORD expectedStatus, ULONGLONG deadline) {
    if (!started && GetLastError() != ERROR_IO_PENDING) return false;
    while (!ManagedThread::StopRequested()) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        const ULONGLONG remaining = deadline - now;
        const DWORD waitMs = remaining < kVersionWaitSliceMs ?
            static_cast<DWORD>(remaining) : kVersionWaitSliceMs;
        const DWORD wait = WaitForSingleObject(state.completed, waitMs);
        if (wait != WAIT_TIMEOUT) {
            return wait == WAIT_OBJECT_0 && !ManagedThread::StopRequested() &&
                   state.status.load() == expectedStatus;
        }
    }
    return false;
}

bool ReadVersionContentLength(HINTERNET request, size_t& expectedBytes) {
    // A length over the cap, an overflowing length or an invalid value is not an absent header.
    constexpr size_t kLengthHeaderChars = 32;
    wchar_t header[kLengthHeaderChars]{};
    DWORD headerSize = static_cast<DWORD>(sizeof(header));
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                             header, &headerSize, WINHTTP_NO_HEADER_INDEX)) {
        return GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND;
    }

    size_t parsed = 0;
    const size_t chars = headerSize / sizeof(wchar_t);
    if (chars == 0 || chars >= kLengthHeaderChars) return false;
    for (size_t i = 0; i < chars; ++i) {
        if (header[i] < L'0' || header[i] > L'9') return false;
        parsed = parsed * 10 + static_cast<size_t>(header[i] - L'0');
        if (parsed > kMaxVersionBodyBytes) return false;
    }
    expectedBytes = parsed;
    return true;
}

bool FetchVersionBody(std::wstring& response) {
    if (ManagedThread::StopRequested()) return false;
    const ULONGLONG deadline = GetTickCount64() + kVersionDeadlineMs;
    ScopedWinHttpHandle session(WinHttpOpen(L"KBWebUI/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                                            WINHTTP_FLAG_ASYNC));
    if (!session || !WinHttpSetTimeouts(session.get(), kVersionRequestTimeoutMs,
            kVersionRequestTimeoutMs, kVersionRequestTimeoutMs, kVersionRequestTimeoutMs)) return false;

    URL_COMPONENTSW urlComp{};
    urlComp.dwStructSize = sizeof(urlComp);
    urlComp.dwHostNameLength = static_cast<DWORD>(-1);
    urlComp.dwUrlPathLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(VERSION_CHECK_URL, 0, 0, &urlComp) ||
        urlComp.nScheme != INTERNET_SCHEME_HTTPS) return false;

    const std::wstring hostName(urlComp.lpszHostName, urlComp.dwHostNameLength);
    const std::wstring urlPath(urlComp.lpszUrlPath, urlComp.dwUrlPathLength);
    ScopedWinHttpHandle connection(WinHttpConnect(session.get(), hostName.c_str(), urlComp.nPort, 0));
    if (!connection || ManagedThread::StopRequested()) return false;

    std::unique_ptr<VersionRequestState, VersionRequestStateReleaser> state(new VersionRequestState);
    if (!state->completed) return false;
    ScopedWinHttpHandle request(WinHttpOpenRequest(connection.get(), L"GET", urlPath.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) return false;

    if (WinHttpSetStatusCallback(request.get(), VersionRequestCallback,
            WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE | WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE |
            WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
            WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK) return false;

    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(state.get());
    state->AddRef();
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context))) {
        state->Release();
        return false;
    }

    // Keep system certificate and hostname validation. On stop/deadline, closing the
    // asynchronous request cancels outstanding I/O, and the callback owns the buffer until then.
    if (ManagedThread::StopRequested() ||
        !AwaitVersionRequest(WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, context), *state,
            WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, deadline) ||
        !AwaitVersionRequest(WinHttpReceiveResponse(request.get(), nullptr), *state,
            WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, deadline)) return false;

    DWORD httpStatus = 0;
    DWORD statusSize = sizeof(httpStatus);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &httpStatus, &statusSize, WINHTTP_NO_HEADER_INDEX) ||
        httpStatus != HTTP_STATUS_OK) return false;

    constexpr size_t kUnknownVersionLength = kMaxVersionBodyBytes + 1;
    size_t expectedBytes = kUnknownVersionLength;
    if (!ReadVersionContentLength(request.get(), expectedBytes)) return false;

    std::string body;
    for (;;) {
        if (ManagedThread::StopRequested() || GetTickCount64() >= deadline) return false;
        // At the limit, read at most one more byte to distinguish EOF from an oversized body.
        const size_t remainingWithProbe = kMaxVersionBodyBytes - body.size() + 1;
        const DWORD toRead = remainingWithProbe < kVersionReadChunkBytes ?
            static_cast<DWORD>(remainingWithProbe) : kVersionReadChunkBytes;
        if (!AwaitVersionRequest(WinHttpReadData(request.get(), state->buffer, toRead, nullptr),
                *state, WINHTTP_CALLBACK_STATUS_READ_COMPLETE, deadline)) return false;
        const DWORD bytesRead = state->bytesRead.load();
        if (bytesRead == 0) break;
        if (bytesRead > toRead || bytesRead > kMaxVersionBodyBytes - body.size()) return false;
        body.append(state->buffer, bytesRead);
        if (expectedBytes != kUnknownVersionLength && body.size() > expectedBytes) return false;
    }
    if (body.empty() || (expectedBytes != kUnknownVersionLength && body.size() != expectedBytes) ||
        ManagedThread::StopRequested()) return false;

    // Decode only the complete response: a UTF-8 code point can span WinHTTP reads.
    const int bodyBytes = static_cast<int>(body.size());
    const int wideChars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), bodyBytes,
                                               nullptr, 0);
    if (wideChars <= 0) return false;
    response.resize(static_cast<size_t>(wideChars));
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), bodyBytes,
                            response.data(), wideChars) != wideChars) return false;
    if (response.front() == L'\uFEFF') response.erase(0, 1);
    return !response.empty() && response.find(L'\0') == std::wstring::npos;
}

}  // namespace

void CheckForUpdatesAsync() {
    ManagedThread::Start(L"update_check", []() {
        std::wstring response;
        if (!FetchVersionBody(response) || ManagedThread::StopRequested()) return;
        const VersionInfo versionInfo = ParseVersionInfo(response);
        constexpr float VERSION_EPSILON = 0.001f;
        if (versionInfo.latestVersion > CURRENT_VERSION + VERSION_EPSILON) {
            const std::wstring script =
                L"if(window.showUpdateDialog) { window.showUpdateDialog({"
                L"version: " + std::to_wstring(versionInfo.latestVersion) +
                L",announcement: \"" + UIBridge::EscapeJsonString(versionInfo.announcement) +
                L"\",updateContent: \"" + UIBridge::EscapeJsonString(versionInfo.updateContent) +
                L"\",downloadUrl: \"" + std::wstring(UPDATE_DOWNLOAD_URL) +
                L"\"}); }";
            if (!ManagedThread::StopRequested()) UIBridge::Instance().ExecuteJS(script);
        }
    });
}

// 全局或类成员变量，记录渲染窗口句柄
HWND g_hWebViewRenderWnd = NULL;

// 查找 WebView2 渲染窗口的递归函数
BOOL CALLBACK FindRenderWindow(HWND hwnd, LPARAM lParam) {
    TCHAR className[256];
    GetClassName(hwnd, className, 256);
    if (_tcscmp(className, _T("Chrome_RenderWidgetHostHWND")) == 0) {
        *(HWND*)lParam = hwnd;
        return FALSE; // 找到了，停止搜索
    }
    return TRUE;
}

// 使用SetWindowRgn调整IE窗口区域，创建'孔洞'显示WebView2弹窗
// 辅助函数：递归给所有子窗口设置区域
void SetWindowRgnRecursive(HWND hWnd, HRGN hRgn, BOOL bRedraw)
{
    if (!hWnd) return;
    
    // 注意：SetWindowRgn 会接管 hRgn 的所有权，所以我们不能在循环中重复使用同一个句柄
    // 我们需要为每个窗口创建一个拷贝
    
    // 先给当前窗口设置
    HRGN hRgnCopy = NULL;
    if (hRgn) {
        hRgnCopy = CreateRectRgn(0, 0, 0, 0);
        if (hRgnCopy) {
            CombineRgn(hRgnCopy, hRgn, NULL, RGN_COPY);
        }
    }
    SetWindowRgn(hWnd, hRgnCopy, bRedraw);

    // 遍历子窗口
    HWND hChild = GetWindow(hWnd, GW_CHILD);
    while (hChild) {
        SetWindowRgnRecursive(hChild, hRgn, bRedraw);
        hChild = GetWindow(hChild, GW_HWNDNEXT);
    }
}

void UpdateIEEWindowRegion()
{
    if (!g_hwnd_webbrowser) {
        return;
    }
    
    // 使用动态解析的坐标进行打孔
    int hole_x = g_packet_window_rect.left;
    int hole_y = g_packet_window_rect.top - AppHost::kTitleBarHeight;  // 封包窗口在IE控件下方
    int hole_w = g_packet_window_rect.right; // 这里在JS中传的是width
    int hole_h = g_packet_window_rect.bottom; // 这里在JS中传的是height

    if (!g_is_packet_window_visible) {
        // 恢复 IE 浏览框为完整矩形
        SetWindowRgnRecursive(g_hwnd_webbrowser, NULL, TRUE);
    } else {
        // 1. 获取 IE 窗口的客户区大小
        RECT ieClientRect;
        GetClientRect(g_hwnd_webbrowser, &ieClientRect);
        int ieWidth = ieClientRect.right;
        int ieHeight = ieClientRect.bottom;
        
        // 2. 创建一个覆盖整个 IE 窗口客户区的原始区域
        HRGN hFullRgn = CreateRectRgn(0, 0, ieWidth, ieHeight);
        
        // 3. 创建孔洞区域
        HRGN hHoleRgn = CreateRectRgn(hole_x, hole_y, hole_x + hole_w, hole_y + hole_h);
        
        // 4. 从完整区域中"减去"孔洞区域
        CombineRgn(hFullRgn, hFullRgn, hHoleRgn, RGN_DIFF);
        
        // 5. 应用这个带洞的区域到 IE 窗口及其所有子窗口
        SetWindowRgnRecursive(g_hwnd_webbrowser, hFullRgn, TRUE);
        
        // 强制刷新窗口
        RedrawWindow(g_hwnd_webbrowser, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_FRAME);
        
        DeleteObject(hHoleRgn);
        DeleteObject(hFullRgn); // 因为 SetWindowRgnRecursive 使用的是拷贝，所以这里需要释放原件
    }
}

// 简化的EnsureWebView2OnTop函数，只保留基本功能
void EnsureWebView2OnTop()
{
    if (g_controller) {
        HWND hWebView = nullptr;
        g_controller->get_ParentWindow(&hWebView);
        if (hWebView) {
            EnumChildWindows(hWebView, FindRenderWindow, (LPARAM)&g_hWebViewRenderWnd);
        }
    }
    
    if (g_hWebViewRenderWnd) {
        SetWindowPos(g_hWebViewRenderWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

// WebView2 API 函数指针类型定义
typedef HRESULT(WINAPI* PFN_CREATECOREWEBVIEW2ENVIRONMENTWITHOPTIONS)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* environmentCreatedHandler
);

// WebView2 API 函数指针
PFN_CREATECOREWEBVIEW2ENVIRONMENTWITHOPTIONS g_pfnCreateCoreWebView2EnvironmentWithOptions = nullptr;

// 从内存加载WebView2Loader.dll
bool LoadWebView2LoaderFromMemory()
{
    // 从嵌入的二进制数据加载WebView2Loader.dll
    g_webView2LoaderModule = MemoryLoadLibrary((const void*)g_WebView2LoaderData, g_WebView2LoaderSize);
    if (!g_webView2LoaderModule)
    {
        return false;
    }
    
    // 获取函数指针
    g_pfnCreateCoreWebView2EnvironmentWithOptions = 
        (PFN_CREATECOREWEBVIEW2ENVIRONMENTWITHOPTIONS)MemoryGetProcAddress(g_webView2LoaderModule, "CreateCoreWebView2EnvironmentWithOptions");
    
    if (!g_pfnCreateCoreWebView2EnvironmentWithOptions)
    {
        MemoryFreeLibrary(g_webView2LoaderModule);
        g_webView2LoaderModule = nullptr;
        return false;
    }
    
    return true;
}

// 无边框模式：本项目只以无边框方式运行，没有切换入口，所以是常量而不是开关。
constexpr bool kIsBorderless = true;

// 遮罩销毁的实现排在遮罩窗口过程之后。
void DestroyLoadingOverlay();

namespace {

void ReleaseWebView() {
    if (g_webview && g_navigationRegistration.registered) {
        g_webview->remove_NavigationCompleted(g_navigationRegistration.token);
    }
    if (g_webview && g_messageRegistration.registered) {
        g_webview->remove_WebMessageReceived(g_messageRegistration.token);
    }
    g_navigationRegistration = {};
    g_messageRegistration = {};

    if (g_controller) g_controller->Close();
    if (g_webview) { g_webview->Release(); g_webview = nullptr; }
    if (g_controller) { g_controller->Release(); g_controller = nullptr; }
    if (g_env) { g_env->Release(); g_env = nullptr; }
}

void StopWebViewStartup(HWND window) {
    if (window) KillTimer(window, kOverlayWatchdogTimerId);
    DestroyLoadingOverlay();
}

HRESULT FailWebViewStartup(HRESULT result, const wchar_t* stage) {
    if (g_webViewStartup == WebViewStartup::Environment ||
        g_webViewStartup == WebViewStartup::Controller ||
        g_webViewStartup == WebViewStartup::Navigation) {
        g_webViewStartup = WebViewStartup::Failed;
        const HWND window = g_hWnd.load();
        StopWebViewStartup(window);
        // A modal dialog or controller shutdown inside a WebView2 callback can reenter it.
        g_webViewStartupResult = result;
        g_webViewStartupError = stage;
        PostMessageW(window, kWebViewStartupErrorMessage, 0, 0);
    }
    return result;
}

HRESULT GetWebViewProfilePath(std::wstring& path) {
    PWSTR localAppData = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE,
                                                nullptr, &localAppData);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(localAppData, CoTaskMemFree);
    if (FAILED(result)) return result;
    if (!folder || !*folder.get()) return E_UNEXPECTED;
    // Reuse an app-specific profile rather than leaking a temporary Chromium tree per run.
    // WebView2 owns its files; do not remove the folder while a browser process may still hold it.
    path = std::wstring(folder.get()) + L"\\KBWebUI.WebView2";
    return S_OK;
}

}  // namespace

// 加载遮罩窗口过程
LRESULT CALLBACK LoadingWindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_TIMER:
        if (wParam == 1)
        {
            // 更新旋转角度（更快）
            g_loading_angle = (g_loading_angle + 10) % 360;
            // 使用 FALSE 避免背景擦除闪烁
            InvalidateRect(hWnd, nullptr, FALSE);
        }
        return 0;
        
    case WM_ERASEBKGND:
        // 返回 TRUE 防止背景擦除，避免闪烁
        return 1;
        
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            
            RECT rc;
            GetClientRect(hWnd, &rc);
            int width = rc.right - rc.left;
            int height = rc.bottom - rc.top;
            
            // 双缓冲：创建内存DC
            HDC hdcMem = CreateCompatibleDC(hdc);
            HBITMAP hBmpMem = CreateCompatibleBitmap(hdc, width, height);
            HBITMAP hOldBmp = (HBITMAP)SelectObject(hdcMem, hBmpMem);
            
            // 绘制背景
            HBRUSH hBrush = CreateSolidBrush(RGB(248, 249, 250));
            FillRect(hdcMem, &rc, hBrush);
            DeleteObject(hBrush);
            
            // 绘制旋转的加载圆环
            int cx = width / 2;
            int cy = height / 2;
            int radius = 25;
            int dotRadius = 4;
            
            // 绘制12个点（更流畅）
            for (int i = 0; i < 12; i++)
            {
                int angle = g_loading_angle + i * 30;
                double rad = angle * 3.14159265 / 180.0;
                int x = cx + (int)(radius * cos(rad));
                int y = cy + (int)(radius * sin(rad));
                
                // 透明度渐变
                int alpha = 255 - i * 20;
                if (alpha < 30) alpha = 30;
                
                // 绘制圆点
                HBRUSH hDotBrush = CreateSolidBrush(RGB(0, 120, 212));
                
                // 使用 AlphaBlend 绘制带透明度的圆点
                HDC hdcDot = CreateCompatibleDC(hdcMem);
                HBITMAP hBmpDot = CreateCompatibleBitmap(hdcMem, dotRadius * 2, dotRadius * 2);
                HBITMAP hOldBmpDot = (HBITMAP)SelectObject(hdcDot, hBmpDot);
                
                RECT dotRc = {0, 0, dotRadius * 2, dotRadius * 2};
                FillRect(hdcDot, &dotRc, hDotBrush);
                
                BLENDFUNCTION bf = { AC_SRC_OVER, 0, (BYTE)alpha, 0 };
                AlphaBlend(hdcMem, x - dotRadius, y - dotRadius, dotRadius * 2, dotRadius * 2,
                          hdcDot, 0, 0, dotRadius * 2, dotRadius * 2, bf);
                
                SelectObject(hdcDot, hOldBmpDot);
                DeleteObject(hBmpDot);
                DeleteDC(hdcDot);
                DeleteObject(hDotBrush);
            }
            
            // 绘制加载文字
            SetBkMode(hdcMem, TRANSPARENT);
            SetTextColor(hdcMem, RGB(73, 73, 73));
            HFONT hFont = CreateFontW(16, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            HFONT hOldFont = (HFONT)SelectObject(hdcMem, hFont);
            
            const wchar_t* text = L"正在加载界面...";
            SIZE textSize;
            GetTextExtentPoint32W(hdcMem, text, (int)wcslen(text), &textSize);
            TextOutW(hdcMem, cx - textSize.cx / 2, cy + 45, text, (int)wcslen(text));
            
            SelectObject(hdcMem, hOldFont);
            DeleteObject(hFont);
            
            // 将内存DC的内容复制到屏幕
            BitBlt(hdc, 0, 0, width, height, hdcMem, 0, 0, SRCCOPY);
            
            // 清理
            SelectObject(hdcMem, hOldBmp);
            DeleteObject(hBmpMem);
            DeleteDC(hdcMem);
            
            EndPaint(hWnd, &ps);
        }
        return 0;
        
    case WM_DESTROY:
        if (g_loading_timer)
        {
            KillTimer(hWnd, g_loading_timer);
            g_loading_timer = 0;
        }
        // 不要调用 PostQuitMessage，否则会关闭整个应用
        return 0;
    }
    
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// 创建加载遮罩窗口
void CreateLoadingOverlay()
{
    if (!g_hWnd) return;
    
    // 获取主窗口位置和大小
    RECT rcMain;
    GetWindowRect(g_hWnd, &rcMain);
    int width = rcMain.right - rcMain.left;
    int height = rcMain.bottom - rcMain.top;
    
    // 注册遮罩窗口类
    const wchar_t LOADING_CLASS[] = L"LoadingOverlayClass";
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = LoadingWindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszClassName = LOADING_CLASS;

    // 重复注册（同进程二次创建）返回 ERROR_CLASS_ALREADY_EXISTS，属正常，
    // 只有其它错误码才真的无法创建遮罩。
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        return;
    }
    
    // 创建遮罩窗口（覆盖在主窗口上）
    g_hwnd_loading = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
        LOADING_CLASS,
        L"",
        WS_POPUP,
        rcMain.left, rcMain.top, width, height,
        nullptr,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr
    );
    
    if (g_hwnd_loading)
    {
        // 设置透明度
        SetLayeredWindowAttributes(g_hwnd_loading, 0, 255, LWA_ALPHA);
        
        // 设置定时器更新动画
        g_loading_timer = SetTimer(g_hwnd_loading, 1, 16, nullptr);

        // 显示遮罩窗口
        ShowWindow(g_hwnd_loading, SW_SHOW);
        UpdateWindow(g_hwnd_loading);
    }
}

// 销毁加载遮罩窗口
// 幂等：看门狗、WebView2 各失败分支、正常完成路径都可能调用它。
void DestroyLoadingOverlay()
{
    if (!g_hwnd_loading)
    {
        return;
    }

    // 定时器属于窗口，DestroyWindow 时会自动清掉，这里显式 Kill 只为
    // 避免销毁过程中的 WM_TIMER 重入。
    KillTimer(g_hwnd_loading, 1);
    g_loading_timer = 0;

    DestroyWindow(g_hwnd_loading);
    g_hwnd_loading = nullptr;
}

// Win32 窗口过程函数
LRESULT CALLBACK WindowProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
    case WM_NCCALCSIZE:
        // 隐藏窗口边框但保留阴影
        // 返回 0 告诉系统不要绘制非客户区
        if (kIsBorderless && wParam) {
            return 0;
        }
        break;
    case WM_CLOSE:
        // 清理资源
        DestroyWindow(hWnd);
        break;
    case WM_TIMER:
        if (wParam == kOverlayWatchdogTimerId) {
            FailWebViewStartup(HRESULT_FROM_WIN32(ERROR_TIMEOUT),
                L"WebView2 界面初始化超时（请检查 Runtime 和用户数据目录）。");
            return 0;
        }
        break;
    case kWebViewStartupErrorMessage:
        if (g_webViewStartup == WebViewStartup::Failed && g_webViewStartupError) {
            wchar_t message[256]{};
            swprintf_s(message, L"%ls\nHRESULT: 0x%08lX", g_webViewStartupError,
                       static_cast<unsigned long>(g_webViewStartupResult));
            g_webViewStartupError = nullptr;
            ReleaseWebView();
            MessageBoxW(hWnd, message, L"界面加载失败", MB_OK | MB_ICONWARNING);
        }
        return 0;
    case WM_DESTROY: {
        g_webViewStartup = WebViewStartup::Closing;
        StopWebViewStartup(hWnd);
        // 顺序很重要：活动线程还在用 SendPacket / 原始发包函数，必须先让它们退出，
        // 再拆拦截与 hook，最后才清理封包列表与解析器。
        ManagedThread::RequestStopAll();
        // 超时要覆盖线程体内单次最长等待（SendPacket 默认 5000ms + 重试），
        // 否则到点只是 detach，线程会在已卸载的代码上继续跑。
        const size_t stillRunning = ManagedThread::JoinAll(8000);
        if (stillRunning > 0) {
            // 还有活动线程没停：此时拆钩子会让它在已卸载的代码上继续发包，
            // 宁可跳过清理直接退出进程。
            OutputDebugStringW(L"WM_DESTROY: 活动线程未能在超时内退出，跳过钩子清理\n");
            PostQuitMessage(0);
            break;
        }

        // 顺序很重要（CleanupWpeHook 的注释里写了硬约束）：
        // CleanupWpeHook 内部要 StopHorseCompetitionGame()，而赛马主循环可能正阻塞在
        // 等退房回包上；此时收包链必须还活着，否则它只能干等到 SendPacket 超时。
        // 而 UninitializeHooks 会 DisableHook + CancelWait + 停收包分发线程，是「断电」动作，
        // 必须排在最后。StopIntercept 只是关业务开关，不影响收包链，放中间。
        CleanupWpeHook();
        StopIntercept();
        UninitializeHooks();
        
        // 恢复 IE 浏览框区域
        if (g_hwnd_webbrowser) {
            SetWindowRgnRecursive(g_hwnd_webbrowser, NULL, TRUE);
        }
        
        ReleaseWebView();

        PostQuitMessage(0);
        break;
    }
    case WM_SIZE:
        if (g_controller != nullptr)
        {
            RECT bounds;
            GetClientRect(hWnd, &bounds);
            
            // WebView2覆盖整个主窗口，确保HTML元素可以显示在WebBrowser上方
            g_controller->put_Bounds(bounds);
        }
        break;
    case AppMessage::kExecuteJs:
        if (lParam) {
            wchar_t* script = (wchar_t*)lParam;
            ExecuteScriptInWebView2(script);
            delete[] script;
        }
        break;
    case AppMessage::kFlushPacketEntries:
        // 封包批量刷新：socket 线程只入队，这里一次性拼成一整段脚本下发。
        UIBridge::Instance().FlushPacketEntries();
        break;
    case AppMessage::kDecomposeComplete:
        // 在UI线程中安全地调用分解完成的JavaScript回调
        ExecuteScriptInWebView2(L"if(window.onDecomposeComplete) window.onDecomposeComplete();");
        break;
    case AppMessage::kDecomposeHexPacket:
        // 清理十六进制封包数据内存
        {
            HexPacketData* hexData = (HexPacketData*)wParam;
            if (hexData) {
                delete[] hexData->data;
                delete hexData;
            }
        }
        break;
    case AppMessage::kDailyTaskComplete:
        // 日常活动完成通知
        {
            int completedCount = (int)wParam;
            int totalCount = (int)lParam;
            std::wstring script = L"if(window.onDailyTaskComplete) window.onDailyTaskComplete(" + 
                                  std::to_wstring(completedCount) + L", " + std::to_wstring(totalCount) + L");";
            ExecuteScriptInWebView2(script.c_str());
        }
        break;
    case WM_NCHITTEST:
        {
            // 获取鼠标位置（屏幕坐标）
            POINT pt;
            pt.x = GET_X_LPARAM(lParam);
            pt.y = GET_Y_LPARAM(lParam);
            
            // 转换为客户区坐标
            POINT clientPt = pt;
            ScreenToClient(hWnd, &clientPt);
            
            // 标题栏区域：顶部 32 像素
            const int TITLE_BAR_HEIGHT = AppHost::kTitleBarHeight;
            
            // 检查是否在标题栏区域（排除控制按钮区域）
            if (clientPt.y < TITLE_BAR_HEIGHT && clientPt.y >= 0)
            {
                // 检查是否在控制按钮区域（右侧）
                RECT clientRect;
                GetClientRect(hWnd, &clientRect);
                int buttonAreaStart = clientRect.right - 120;  // 控制按钮区域（最小化、关闭）
                
                if (clientPt.x < buttonAreaStart)
                {
                    return HTCAPTION;  // 返回标题栏，允许拖拽
                }
                else
                {
                    // 控制按钮区域，返回客户区让 WebView2 处理
                    return HTCLIENT;
                }
            }
            
            // 其他区域使用默认处理
            return DefWindowProcW(hWnd, uMsg, wParam, lParam);
        }
        break;
    default:
        return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    }
    return 0;
}

namespace {

template<class Interface>
class WebViewHandler : public Interface {
public:
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = --refs_;
        if (!refs) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(Interface)) return E_NOINTERFACE;
        *result = static_cast<Interface*>(this);
        AddRef();
        return S_OK;
    }

protected:
    virtual ~WebViewHandler() = default;

private:
    std::atomic<ULONG> refs_{1};
};

class NavigationCompletedHandler final
    : public WebViewHandler<ICoreWebView2NavigationCompletedEventHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender,
                                     ICoreWebView2NavigationCompletedEventArgs* args) override {
        if (g_webViewStartup != WebViewStartup::Navigation || sender != g_webview) return S_OK;
        BOOL succeeded = FALSE;
        const HRESULT result = args ? args->get_IsSuccess(&succeeded) : E_POINTER;
        if (FAILED(result) || !succeeded) {
            return FailWebViewStartup(FAILED(result) ? result : E_FAIL, L"初始页面导航失败。");
        }

        g_webViewStartup = WebViewStartup::Ready;
        StopWebViewStartup(g_hWnd.load());
        UIBridge::Instance().ExecuteJS(
            L"if(window.updateAppMetadata) window.updateAppMetadata({title:\"" +
            UIBridge::EscapeJsonString(WpeHook::APP_WINDOW_TITLE_W) +
            L"\",version:\"" + UIBridge::EscapeJsonString(WpeHook::APP_VERSION_W) + L"\"});");
        PacketParser::SendBossListToUI();
        PushStoryTaskDefinitionToUi();
        CheckForUpdatesAsync();
        return S_OK;
    }
};

class CreateControllerCompletedHandler final
    : public WebViewHandler<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override {
        if (g_webViewStartup != WebViewStartup::Controller) {
            if (controller) controller->Close();
            return S_OK;
        }
        if (FAILED(result) || !controller) {
            return FailWebViewStartup(FAILED(result) ? result : E_NOINTERFACE,
                                      L"创建 WebView2 控制器失败。");
        }

        controller->AddRef();
        g_controller = controller;
        CComPtr<ICoreWebView2> webview;
        result = controller->get_CoreWebView2(&webview);
        if (FAILED(result) || !webview) {
            return FailWebViewStartup(FAILED(result) ? result : E_NOINTERFACE,
                                      L"获取 WebView2 接口失败。");
        }
        g_webview = webview.Detach();

        RECT bounds{};
        if (!GetClientRect(g_hWnd.load(), &bounds)) {
            return FailWebViewStartup(E_FAIL, L"读取主窗口范围失败。");
        }
        result = controller->put_Bounds(bounds);
        if (FAILED(result)) return FailWebViewStartup(result, L"设置 WebView2 显示范围失败。");
        EnsureWebView2OnTop();

        // The factory and new each return a caller-owned reference, even if add fails.
        CComPtr<ICoreWebView2WebMessageReceivedEventHandler> messageHandler;
        messageHandler.Attach(CreateWebMessageHandler());
        if (!messageHandler) return FailWebViewStartup(E_OUTOFMEMORY, L"创建 WebView2 消息处理器失败。");
        result = g_webview->add_WebMessageReceived(messageHandler, &g_messageRegistration.token);
        if (FAILED(result)) return FailWebViewStartup(result, L"注册 WebView2 消息事件失败。");
        g_messageRegistration.registered = true;

        CComPtr<ICoreWebView2NavigationCompletedEventHandler> navigationHandler;
        navigationHandler.Attach(new (std::nothrow) NavigationCompletedHandler);
        if (!navigationHandler) return FailWebViewStartup(E_OUTOFMEMORY, L"创建 WebView2 导航处理器失败。");
        result = g_webview->add_NavigationCompleted(navigationHandler, &g_navigationRegistration.token);
        if (FAILED(result)) return FailWebViewStartup(result, L"注册 WebView2 导航事件失败。");
        g_navigationRegistration.registered = true;

        const std::wstring html = Utf8ToWide(g_html_content);
        if (html.empty()) return FailWebViewStartup(E_FAIL, L"读取内嵌页面失败。");
        g_webViewStartup = WebViewStartup::Navigation;
        result = g_webview->NavigateToString(html.c_str());
        if (FAILED(result)) return FailWebViewStartup(result, L"启动初始页面导航失败。");
        return S_OK;
    }
};

class CreateEnvironmentCompletedHandler final
    : public WebViewHandler<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> {
public:
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        g_webViewEnvironmentRequestPending = false;
        if (g_webViewStartup != WebViewStartup::Environment) return S_OK;
        if (FAILED(result) || !env) {
            return FailWebViewStartup(FAILED(result) ? result : E_NOINTERFACE,
                                      L"创建 WebView2 环境失败（请检查 Runtime 和用户数据目录）。");
        }
        env->AddRef();
        g_env = env;

        CComPtr<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler> handler;
        handler.Attach(new (std::nothrow) CreateControllerCompletedHandler);
        if (!handler) return FailWebViewStartup(E_OUTOFMEMORY, L"创建 WebView2 控制器回调失败。");
        g_webViewStartup = WebViewStartup::Controller;
        result = env->CreateCoreWebView2Controller(g_hWnd.load(), handler);
        if (FAILED(result)) return FailWebViewStartup(result, L"请求创建 WebView2 控制器失败。");
        return S_OK;
    }
};

void StartWebView(HWND window) {
    if (!SetTimer(window, kOverlayWatchdogTimerId, kOverlayTimeoutMs, nullptr)) {
        FailWebViewStartup(E_FAIL, L"无法启动 WebView2 初始化看门狗。");
        return;
    }
    if (!LoadWebView2LoaderFromMemory()) {
        FailWebViewStartup(E_FAIL, L"无法加载 WebView2Loader.dll。");
        return;
    }
    std::wstring profilePath;
    const HRESULT result = GetWebViewProfilePath(profilePath);
    if (FAILED(result)) {
        FailWebViewStartup(result, L"无法获取 WebView2 用户数据目录。");
        return;
    }
    CComPtr<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> handler;
    handler.Attach(new (std::nothrow) CreateEnvironmentCompletedHandler);
    if (!handler) {
        FailWebViewStartup(E_OUTOFMEMORY, L"创建 WebView2 环境回调失败。");
        return;
    }
    g_webViewEnvironmentRequestPending = true;
    const HRESULT request = g_pfnCreateCoreWebView2EnvironmentWithOptions(
        nullptr, profilePath.c_str(), nullptr, handler);
    if (FAILED(request)) {
        g_webViewEnvironmentRequestPending = false;
        FailWebViewStartup(request, L"请求创建 WebView2 环境失败。");
    }
}

}  // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
{
    (void)hPrevInstance;
    (void)lpCmdLine;

    // 注册窗口类 (使用 Unicode 版本)
    const wchar_t* CLASS_NAME = AppHost::kMainWindowClass;

    // 从资源文件加载图标
    HICON hAppIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));

    WNDCLASSEXW wc = {
        sizeof(WNDCLASSEXW),
        CS_HREDRAW | CS_VREDRAW,
        WindowProc,
        0,
        0,
        hInstance,
        hAppIcon,  // 大图标
        LoadCursor(nullptr, IDC_ARROW),
        nullptr,
        nullptr,
        CLASS_NAME,
        hAppIcon   // 小图标
    };

    RegisterClassExW(&wc);

    // 创建主窗口 (使用 Unicode 版本) - 无边框样式带阴影
    // 使用 WS_THICKFRAME 配合 DwmExtendFrameIntoClientArea 实现系统阴影
    g_hWnd = CreateWindowExW(
        0,  // 普通窗口样式
        CLASS_NAME,
        WpeHook::APP_WINDOW_TITLE_W,
        WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_MINIMIZEBOX | WS_MAXIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 976, 813,  // 窗口宽度976，高度813
        nullptr,
        nullptr,
        hInstance,
        nullptr
    );

    if (g_hWnd == nullptr)
    {
        MessageBoxW(nullptr, L"Failed to create window", L"Error", MB_OK);
        return 1;
    }

    // 启用窗口阴影 - DwmExtendFrameIntoClientArea 方法
    // 这是 Win10+ 兼容的标准方法
    MARGINS margins = { 1, 1, 1, 1 };
    DwmExtendFrameIntoClientArea(g_hWnd, &margins);
    
    // 强制重绘窗口框架
    SetWindowPos(g_hWnd, nullptr, 0, 0, 0, 0,
        SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | 
        SWP_FRAMECHANGED | SWP_NOSIZE | SWP_NOMOVE);

    // 初始化WPE Hook模块
    const bool wpeReady = InitializeWpeHook() != FALSE;
    
    // 初始化 UIBridge
    UIBridge::Instance().Initialize(g_hWnd);
    
    // 初始化 COM
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr))
    {
        MessageBoxW(nullptr, L"Failed to initialize COM", L"Error", MB_OK);
        return 1;
    }
    
    // 初始化ATL模块
    _Module.Init(nullptr, GetModuleHandleW(nullptr));

    // 窗口居中显示（先设置位置，不显示窗口）
    RECT rc;
    GetWindowRect(g_hWnd, &rc);
    int wndWidth = rc.right - rc.left;
    int wndHeight = rc.bottom - rc.top;
    int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    int screenHeight = GetSystemMetrics(SM_CYSCREEN);
    SetWindowPos(g_hWnd, nullptr, 
        (screenWidth - wndWidth) / 2, 
        (screenHeight - wndHeight) / 2, 
        0, 0, SWP_NOSIZE | SWP_NOZORDER);
    
    // 显示窗口
    ShowWindow(g_hWnd, nCmdShow);
    UpdateWindow(g_hWnd);
    
    // 创建加载遮罩窗口
    CreateLoadingOverlay();
    
    // 立即初始化Hook（不等待页面加载）
    // 这样即使还没打开WPE标签页，也能调用send
    if (!wpeReady || !InitializeHooks()) {
        // 游戏仍可手动使用，但失败的封包基础设施不能伪装成已就绪。
        MessageBoxW(g_hWnd.load(),
            L"封包拦截初始化失败，辅助功能暂不可用。游戏仍可手动使用，请重启后重试。",
            L"辅助功能初始化失败", MB_OK | MB_ICONWARNING);
    }

    // 获取窗口客户区大小
    RECT parentRect;
    GetClientRect(g_hWnd, &parentRect);
    
    // 标题栏高度
    const int TITLE_BAR_HEIGHT = AppHost::kTitleBarHeight;
    
    // 计算WebBrowser控件的位置：固定高度 562px，顶部为标题栏留出空间
    RECT browserRect;
    browserRect.left = parentRect.left;
    browserRect.right = parentRect.right;
    browserRect.top = parentRect.top + TITLE_BAR_HEIGHT;  // 为标题栏留出空间
    browserRect.bottom = browserRect.top + 562;  // 固定高度 562px
    
    // 确保窗口尺寸正确
    
    // The request is asynchronous; the controller callback runs on this window thread.
    StartWebView(g_hWnd.load());

    // 使用ATL的CAxWindow创建WebBrowser控件容器
    g_axWindow.Create(g_hWnd, browserRect, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_EX_CLIENTEDGE);
    
    g_hwnd_webbrowser = g_axWindow.m_hWnd;
    
    // 创建WebBrowser控件实例
    if (g_hwnd_webbrowser)
    {
        HRESULT controlHr = g_axWindow.CreateControl(L"Shell.Explorer.2");
        if (SUCCEEDED(controlHr))
        {
            // 获取IWebBrowser2接口
            controlHr = g_axWindow.QueryControl(&g_pWebBrowser);
            if (SUCCEEDED(controlHr) && g_pWebBrowser)
            {
                // 设置WebBrowser控件为静默状态，不显示脚本错误和安全警告
                g_pWebBrowser->put_Silent(VARIANT_TRUE);
                
                // 导航到指定URL
                VARIANT vEmpty;
                VariantInit(&vEmpty);
                BSTR bstrURL = SysAllocString(AppHost::kLoginUrl);
                g_pWebBrowser->Navigate(bstrURL, &vEmpty, &vEmpty, &vEmpty, &vEmpty);
                SysFreeString(bstrURL);
            }
        }
        
        // 将WebBrowser控件的可见性设为真，恢复正常显示
        ShowWindow(g_hwnd_webbrowser, SW_SHOW);
        
        // 将WebBrowser控件置于顶层，确保它显示在WebView2上方
        SetWindowPos(g_hwnd_webbrowser, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }

    // 消息循环
    // GetMessageW 返回 0 = WM_QUIT，返回 -1 = 出错（此时 msg 内容未定义）。
    // 早先写成 while (GetMessageW(...)) 会把 -1 当假值直接跳出，随后 return msg.wParam
    // 读的是未初始化栈内存，进程退出码随机。
    MSG msg = {};
    BOOL getMessageResult = 0;
    while ((getMessageResult = GetMessageW(&msg, nullptr, 0, 0)) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (getMessageResult == -1) {
        // Route loop failure through WM_DESTROY so the update worker also receives stop.
        if (const HWND window = g_hWnd.load(); IsWindow(window)) DestroyWindow(window);
        msg.wParam = 1;
    }

    // 释放资源 (已经在 WM_DESTROY 中处理过了，这里是最后的兜底)
    if (g_hwnd_webbrowser != nullptr)
    {
        g_axWindow.DestroyWindow();
        g_hwnd_webbrowser = nullptr;
    }
    
    // GetMessageW failure may bypass WM_DESTROY. Stop pending startup before releasing COM.
    g_webViewStartup = WebViewStartup::Closing;
    StopWebViewStartup(g_hWnd.load());
    ReleaseWebView();

    // 反初始化ATL模块
    _Module.Term();
    
    CoUninitialize();

    // A pending environment callback may still involve loader code; let process exit unmap it.
    if (g_webView2LoaderModule && !g_webViewEnvironmentRequestPending) {
        MemoryFreeLibrary(g_webView2LoaderModule);
        g_webView2LoaderModule = nullptr;
        g_pfnCreateCoreWebView2EnvironmentWithOptions = nullptr;
    }

    return (int)msg.wParam;
}

// ============================================================================
// 文件选择器辅助函数
// ============================================================================

/**
 * @brief 打开保存文件对话框
 * @param initialDir 初始目录
 * @param defaultFileName 默认文件名
 * @param filter 文件过滤器
 * @return 用户选择的文件路径，如果取消则返回空字符串
 */
std::wstring ShowSaveFileDialog(const std::wstring& initialDir,
                                 const std::wstring& defaultFileName,
                                 const std::wstring& filter)
{
    OPENFILENAMEW ofn = {0};
    wchar_t szFile[MAX_PATH] = {0};
    
    if (!defaultFileName.empty()) {
        wcscpy_s(szFile, MAX_PATH, defaultFileName.c_str());
    }
    
    // 构建默认过滤器
    static const wchar_t defaultFilter[] = L"文本文件 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
    
    ofn.lStructSize = sizeof(OPENFILENAMEW);
    ofn.hwndOwner = g_hWnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = filter.empty() ? defaultFilter : filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFileTitle = NULL;
    ofn.nMaxFileTitle = 0;
    ofn.lpstrInitialDir = initialDir.empty() ? NULL : initialDir.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_EXPLORER;
    ofn.lpstrDefExt = L"txt";
    
    if (GetSaveFileNameW(&ofn)) {
        return std::wstring(szFile);
    }
    
    return L"";
}

/**
 * @brief 打开打开文件对话框
 * @param initialDir 初始目录
 * @param filter 文件过滤器
 * @return 用户选择的文件路径，如果取消则返回空字符串
 */
std::wstring ShowOpenFileDialog(const std::wstring& initialDir,
                                 const std::wstring& filter)
{
    OPENFILENAMEW ofn = {0};
    wchar_t szFile[MAX_PATH] = {0};
    
    // 构建默认过滤器
    static const wchar_t defaultFilter[] = L"文本文件 (*.txt)\0*.txt\0所有文件 (*.*)\0*.*\0";
    
    ofn.lStructSize = sizeof(OPENFILENAMEW);
    ofn.hwndOwner = g_hWnd;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = filter.empty() ? defaultFilter : filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFileTitle = NULL;
    ofn.nMaxFileTitle = 0;
    ofn.lpstrInitialDir = initialDir.empty() ? NULL : initialDir.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;
    
    if (GetOpenFileNameW(&ofn)) {
        return std::wstring(szFile);
    }
    
    return L"";
}
