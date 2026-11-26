#include "battle_session.h"
#include "battle_packets.h"
#include "packet_parser.h"
#include "web_message_handler.h"

#include <windows.h>
#include <WebView2.h>
#include <shellapi.h>

#include <atomic>
#include <string>
#include "managed_thread.h"
#include <utility>
#include <vector>

#include "battle_six.h"
#include "dungeon_jump.h"
#include "activity_bus.h"
#include "activity_minigames.h"
#include "horse_competition.h"
#include "latest_activities.h"
#include "little_game.h"
#include "shuangtai.h"
#include "wpe_hook.h"
#include "spirit_collect.h"
#include "app_host.h"
#include "utils.h"
#include "ui_bridge.h"
BOOL SavePacketListToFile(const std::wstring& filePath);
BOOL LoadPacketListFromFile(const std::wstring& filePath);

namespace {

bool TryParseIntInRangeLocal(const std::wstring& text, int minValue, int maxValue, int defaultValue, int& value) {
    const size_t start = text.find_first_not_of(L" \t\r\n");
    if (start == std::wstring::npos) {
        value = defaultValue;
        return false;
    }

    const size_t endPos = text.find_last_not_of(L" \t\r\n");
    const std::wstring trimmed = text.substr(start, endPos - start + 1);

    wchar_t* end = nullptr;
    long parsed = std::wcstol(trimmed.c_str(), &end, 10);
    if (end == trimmed.c_str() || *end != L'\0') {
        value = defaultValue;
        return false;
    }

    if (parsed < minValue) {
        value = minValue;
    } else if (parsed > maxValue) {
        value = maxValue;
    } else {
        value = static_cast<int>(parsed);
    }
    return true;
}

size_t SkipJsonWhitespace(const std::wstring& text, size_t pos) {
    while (pos < text.size() && (text[pos] == L' ' || text[pos] == L'\t' ||
           text[pos] == L'\r' || text[pos] == L'\n')) {
        ++pos;
    }
    return pos;
}

bool DecodeJsonString(const std::wstring& text, size_t& pos, std::wstring& out) {
    if (pos >= text.size() || text[pos] != L'"') return false;
    ++pos;
    out.clear();
    while (pos < text.size()) {
        const wchar_t c = text[pos++];
        if (c == L'"') return true;
        if (c != L'\\') {
            out += c;
            continue;
        }
        if (pos >= text.size()) return false;
        switch (text[pos++]) {
        case L'"': out += L'"'; break;
        case L'\\': out += L'\\'; break;
        case L'/': out += L'/'; break;
        case L'b': out += L'\b'; break;
        case L'f': out += L'\f'; break;
        case L'n': out += L'\n'; break;
        case L'r': out += L'\r'; break;
        case L't': out += L'\t'; break;
        case L'u': {
            if (pos + 4 > text.size()) return false;
            unsigned int value = 0;
            for (size_t i = 0; i < 4; ++i) {
                const wchar_t h = text[pos++];
                value <<= 4;
                if (h >= L'0' && h <= L'9') value += static_cast<unsigned int>(h - L'0');
                else if (h >= L'a' && h <= L'f') value += static_cast<unsigned int>(h - L'a' + 10);
                else if (h >= L'A' && h <= L'F') value += static_cast<unsigned int>(h - L'A' + 10);
                else return false;
            }
            out += static_cast<wchar_t>(value);
            break;
        }
        default: return false;
        }
    }
    return false;
}

bool SkipJsonValue(const std::wstring& text, size_t& pos) {
    pos = SkipJsonWhitespace(text, pos);
    if (pos >= text.size()) return false;
    if (text[pos] == L'"') {
        std::wstring ignored;
        return DecodeJsonString(text, pos, ignored);
    }
    if (text[pos] == L'[' || text[pos] == L'{') {
        const wchar_t open = text[pos++];
        const wchar_t close = open == L'[' ? L']' : L'}';
        int depth = 1;
        while (pos < text.size() && depth > 0) {
            if (text[pos] == L'"') {
                std::wstring ignored;
                if (!DecodeJsonString(text, pos, ignored)) return false;
                continue;
            }
            if (text[pos] == open) ++depth;
            else if (text[pos] == close) --depth;
            ++pos;
        }
        return depth == 0;
    }
    const size_t valueStart = pos;
    while (pos < text.size() && text[pos] != L',' && text[pos] != L'}') ++pos;
    return pos > valueStart;
}

bool ExtractTopLevelJsonValue(const std::wstring& msg, const std::wstring& key,
                              std::wstring& value, bool& wasString) {
    const size_t objectStart = SkipJsonWhitespace(msg, 0);
    if (objectStart >= msg.size() || msg[objectStart] != L'{') return false;
    size_t pos = objectStart + 1;
    while (pos < msg.size()) {
        pos = SkipJsonWhitespace(msg, pos);
        if (pos < msg.size() && msg[pos] == L'}') return false;
        std::wstring currentKey;
        if (!DecodeJsonString(msg, pos, currentKey)) return false;
        pos = SkipJsonWhitespace(msg, pos);
        if (pos >= msg.size() || msg[pos] != L':') return false;
        pos = SkipJsonWhitespace(msg, pos + 1);
        if (pos >= msg.size()) return false;
        const bool isString = msg[pos] == L'"';
        std::wstring decoded;
        const size_t valueStart = pos;
        if (isString) {
            if (!DecodeJsonString(msg, pos, decoded)) return false;
        } else if (!SkipJsonValue(msg, pos)) {
            return false;
        }
        const size_t valueEnd = pos;
        pos = SkipJsonWhitespace(msg, pos);
        const bool hasComma = pos < msg.size() && msg[pos] == L',';
        const bool hasEnd = pos < msg.size() && msg[pos] == L'}';
        if (!hasComma && !hasEnd) return false;
        if (currentKey == key) {
            wasString = isString;
            value = isString ? decoded : msg.substr(valueStart, valueEnd - valueStart);
            return true;
        }
        if (hasEnd) return false;
        ++pos;
    }
    return false;
}

std::wstring UnescapeSerializedWebMessage(std::wstring msg) {
    const size_t start = SkipJsonWhitespace(msg, 0);
    if (start >= msg.size() || msg[start] != L'"') return msg;
    size_t pos = start;
    std::wstring result;
    if (DecodeJsonString(msg, pos, result) && SkipJsonWhitespace(msg, pos) == msg.size()) {
        return result;
    }
    return msg;
}

std::wstring GetJsonValue(const std::wstring& msg, const std::wstring& key) {
    std::wstring value;
    bool wasString = false;
    return ExtractTopLevelJsonValue(msg, key, value, wasString) ? value : L"";
}

std::wstring TrimWhitespace(std::wstring value) {
    const size_t start = value.find_first_not_of(L" \t\r\n");
    if (start == std::wstring::npos) {
        return L"";
    }

    const size_t end = value.find_last_not_of(L" \t\r\n");
    value.erase(end + 1);
    value.erase(0, start);
    return value;
}

std::wstring GetTrimmedJsonValue(const std::wstring& msg, const std::wstring& key) {
    return TrimWhitespace(GetJsonValue(msg, key));
}

bool GetJsonBoolValue(const std::wstring& msg, const std::wstring& key) {
    return GetTrimmedJsonValue(msg, key) == L"true";
}

bool TryParseUInt32(const std::wstring& text, uint32_t& value) {
    if (text.empty() || text.find_first_not_of(L"0123456789") != std::wstring::npos) return false;
    uint32_t parsed = 0;
    for (const wchar_t digit : text) {
        const auto next = static_cast<uint32_t>(digit - L'0');
        if (parsed > (UINT32_MAX - next) / 10U) return false;
        parsed = parsed * 10U + next;
    }
    value = parsed;
    return true;
}

uint32_t GetJsonUInt32Value(const std::wstring& msg, const std::wstring& key, uint32_t defaultValue = 0) {
    uint32_t value = 0;
    return TryParseUInt32(GetTrimmedJsonValue(msg, key), value) ? value : defaultValue;
}

void SetHelperText(const std::wstring& text) {
    UIBridge::Instance().UpdateHelperText(text);
}

void SetHelperText(const wchar_t* text) {
    SetHelperText(text ? std::wstring(text) : std::wstring());
}

void UpdateDungeonJumpStatus(const std::wstring& text) {
    UIBridge::Instance().ExecuteJS(
        L"if(window.updateDungeonJumpStatus) { window.updateDungeonJumpStatus('" +
        UIBridge::EscapeJsonString(text) + L"'); }");
}

void ClearPacketListView() {
    static const wchar_t* clearScript = LR"(
        (function(){
            var pListItems = document.getElementById('packet-list-items');
            if (pListItems) {
                pListItems.innerHTML = '';
            }
            if (window.updatePacketCount) {
                var count = pListItems ? pListItems.children.length : 0;
                window.updatePacketCount(count);
            }
        })();
    )";
    AppHost::ExecuteScript(clearScript);
}

void ParseIndicesArray(const std::wstring& msg, std::vector<DWORD>& indices);
void ParseUInt32Array(const std::wstring& msg, const std::wstring& key, std::vector<uint32_t>& values);

void LaunchBackgroundTask(const wchar_t* name, std::function<void()> task) {
    if (!ManagedThread::Start(name, std::move(task))) {
        SetHelperText(L"后台任务启动失败");
    }
}

void HandleSendRawPacketCommand(const std::wstring& msg) {
    const std::wstring hexW = GetJsonValue(msg, L"hex");
    if (hexW.empty()) {
        SetHelperText(L"封包数据格式错误");
        return;
    }

    auto data = StringToHex(WideToUtf8(hexW));
    LaunchBackgroundTask(L"manual_packet", [data = std::move(data)]() {
        const BOOL result = SendPacketBytes(data);
        if (!result) {
            SetHelperText(L"封包发送失败：未连接到游戏服务器");
        }
    });
}

void HandlePacketWindowVisibilityChanged(const std::wstring& msg) {
    const bool visible = GetJsonBoolValue(msg, L"visible");
    RECT packetWindowRect{};
    if (visible) {
        packetWindowRect.left = static_cast<LONG>(GetJsonUInt32Value(msg, L"left"));
        packetWindowRect.top = static_cast<LONG>(GetJsonUInt32Value(msg, L"top"));
        packetWindowRect.right = static_cast<LONG>(GetJsonUInt32Value(msg, L"width"));
        packetWindowRect.bottom = static_cast<LONG>(GetJsonUInt32Value(msg, L"height"));
        AppHost::SetPacketWindowState(true, packetWindowRect);
        SyncPacketsToUI();
    } else {
        AppHost::SetPacketWindowVisible(false);
        UIBridge::Instance().UpdatePacketCount(GetPacketCount());
    }
    AppHost::UpdateBrowserRegion();
}

void HandleDeleteSelectedPacketsCommand(const std::wstring& msg) {
    std::vector<DWORD> indices;
    ParseIndicesArray(msg, indices);
    if (!indices.empty()) {
        DeleteSelectedPackets(indices);
    }
    ClearPacketListView();
    SyncPacketsToUI();
}

template <typename ActionFunc>
void HandleActionCommand(ActionFunc action);

void HandleSetSpeedCommand(const std::wstring& msg) {
    const float speed = static_cast<float>(_wtof(GetTrimmedJsonValue(msg, L"speed").c_str()));
    HandleActionCommand([speed]() {
        AppHost::ApplySpeedhack(speed);
    });
}

template <typename BoolTarget>
void HandleSetBoolFlagCommand(const std::wstring& msg, const wchar_t* key, BoolTarget& target) {
    target = GetJsonBoolValue(msg, key);
}

template <typename ActionFunc>
void HandleBoolResultCommand(ActionFunc action, const wchar_t* successText, const wchar_t* failureText = nullptr) {
    if (action()) {
        if (successText) {
            SetHelperText(successText);
        }
    } else if (failureText) {
        SetHelperText(failureText);
    }
}

template <typename ActionFunc, typename SuccessFunc>
void HandleBoolResultCommand(ActionFunc action, SuccessFunc onSuccess, const wchar_t* failureText) {
    if (action()) {
        onSuccess();
    } else if (failureText) {
        SetHelperText(failureText);
    }
}

template <typename ActionFunc>
void HandleActionWithTextCommand(ActionFunc action, const wchar_t* text) {
    action();
    if (text) {
        SetHelperText(text);
    }
}

template <typename ActionFunc>
void HandleActionCommand(ActionFunc action) {
    action();
}

// 道具操作（购买/使用）后刷新背包与界面数量。
// 顺序必须与 AS3 一致：先发操作包，成功后再查背包。
// 反了就会把操作前的旧数量写回界面（历史上就是这么错的：早期实现先查包再 Sleep(200) 发操作包，
// 服务端返回的是操作前的数量，界面被旧值覆盖）。
//
// 这里用的是「发完操作包立刻查」的简化做法，可靠程度取决于服务端何时扣减：
//   购买 —— 可靠。服务端先在 onBuyGoodsBack 里落账（MainModel.as:1115），
//            TCP 同连接按序处理，查包必然排在落账之后。
//   使用 —— 有前提。真客户端等用品结果包回来才补发查包（PackControl.as:442-445），
//            因为 OP_CLIENT_USER_OP 的 back 为 0（MsgDoc.as:279-282）无法直接等；
//            本实现在操作包之后立即查，若服务端把扣减推迟到回合结算，
//            这里就可能仍拿到扣减前的数量。届时需改为挂到回合包之后再查，
//            或补一次延迟重查（同一份全量快照，后到的会覆盖先到的）。
// AS3 依据：
//   购买 FlashControl.as:163 发 OP_CLIENT_BUY_GOODS → MainModel.onBuyGoodsBack(MainModel.as:1115)
//        → mParams==-1 分支刷包(MainModel.as:1042-1056)
//   使用 BattleControl.as:396 发 USER_OP(param=2) → onUsePropsBack(MainModel.as:565-633)
//        → USEPROPSBACK_PACK 事件 → PackControl.as:442-445 补发 REQ_PACKAGE_DATA
void HandleSetAutoHealEnabledCommand(const std::wstring& msg) {
    HandleSetBoolFlagCommand(msg, L"enabled", g_autoHeal);
}

void HandleClearBattleUICommand() {
    PacketParser::ClearBattleState(true);
}

void HandleSetBlockBattleEnabledCommand(const std::wstring& msg) {
    HandleSetBoolFlagCommand(msg, L"enabled", g_blockBattle);
}

void HandleSetAutoGoHomeEnabledCommand(const std::wstring& msg) {
    HandleSetBoolFlagCommand(msg, L"enabled", g_autoGoHome);
}

void HandleQueryLingyuCommand() {
    HandleActionCommand(SendQueryLingyuPacket);
}

void HandleQueryMonstersCommand() {
    HandleActionCommand(SendQueryMonsterPacket);
}

void HandleRefreshPackItemsCommand() {
    HandleActionCommand([]() {
        if (!SendReqPackageDataPacket()) SetHelperText(L"背包刷新请求发送失败，保留上次数据");
    });
}

// 刷新「最新活动」剩余次数：QueryActivityCountsAsync 内部已异步执行，直接调用
void HandleRefreshActivityCountsCommand() {
    QueryActivityCountsAsync();
}

void HandleBuyDiceCommand() {
    HandleActionCommand(SendBuyDicePacket);
}

void HandleBuyDice18Command() {
    // 买骰子的结果要看服务器回包（operation==6 的 result），不是发包成功就算买到：
    // result: 0=成功 / -1=铜钱不足 / -3=当日已达上限
    HandleBoolResultCommand(SendBuyDicePacket, L"购买请求已发送", L"购买请求发送失败");
}

void HandleClearPacketListCommand() {
    HandleActionCommand(ClearPacketList);
}

void HandleStartInterceptCommand() {
    HandleActionCommand(StartIntercept);
}

void HandleStopInterceptCommand() {
    HandleActionCommand(StopIntercept);
}

void HandleSetInterceptTypeCommand(const std::wstring& msg) {
    const bool send = GetJsonBoolValue(msg, L"send");
    const bool recv = GetJsonBoolValue(msg, L"recv");
    HandleActionCommand([send, recv]() {
        SetInterceptType(send, recv);
    });
}

void HandleStartDailyTasksCommand(const std::wstring& msg) {
    const DWORD flags = GetJsonUInt32Value(msg, L"flags");
    HandleActionCommand([flags]() {
        StartDailyTasksAsync(flags);
    });
}

// 障碍赛跑（Act810）：走新活动总线 1185429，扫荡路径不吃跑酷玩法。
void HandleStartRunCompetitionCommand(const std::wstring& msg) {
    const int sweepTimes = static_cast<int>(GetJsonUInt32Value(msg, L"times"));
    HandleActionCommand([sweepTimes]() {
        StartRunCompetitionAsync(sweepTimes);
    });
}

// 金平府祈愿（activityId 688）：start → finish 往返。
void HandleStartJinpingfuWishCommand(const std::wstring& msg) {
    const int rounds = static_cast<int>(GetJsonUInt32Value(msg, L"times"));
    const int holdMs = static_cast<int>(GetJsonUInt32Value(msg, L"hold_ms"));
    HandleActionCommand([rounds, holdMs]() {
        StartJinpingfuWishAsync(rounds, holdMs);
    });
}

// 知识小天地（gameType 10003）：小游戏总线开局挂机再结算。
void HandleStartKnowledgeGardenCommand(const std::wstring& msg) {
    const int rounds = static_cast<int>(GetJsonUInt32Value(msg, L"times"));
    const int holdMs = static_cast<int>(GetJsonUInt32Value(msg, L"hold_ms"));
    HandleActionCommand([rounds, holdMs]() {
        StartKnowledgeGardenAsync(rounds, holdMs);
    });
}

// 五子棋大作战（activityId 22003 / 场景 1010 / NPC 18004）。
void HandleStartGomokuCommand(const std::wstring& msg) {
    const int rounds = static_cast<int>(GetJsonUInt32Value(msg, L"times"));
    HandleActionCommand([rounds]() {
        StartGomokuAsync(rounds);
    });
}

void HandleStopTaskZoneCommand() {
    HandleActionWithTextCommand(StopEightTrigramsTask, L"任务区已停止");
}

void HandleStartTaskZoneCommand() {
    HandleActionCommand(StartEightTrigramsTaskAsync);
}

void HandleQueryHuangchengWeijiTaskProgressCommand(const std::wstring& msg) {
    const DWORD taskId = GetJsonUInt32Value(msg, L"task_id", 2001000);
    // 必须异步：这个 handler 跑在 WebView 消息线程上，而进度查询要等
    // USER_TASK_LIST_BACK 回包；在该线程上阻塞会一起卡住回包处理，3 秒必然超时。
    // 结果文案由工作线程自己回显，这里不预设成败。
    if (!QueryTaskZoneUserTaskListProgressAsync(taskId)) {
        SetHelperText(L"主线任务：读取进度失败");
    } else {
        SetHelperText(L"主线任务：正在读取进度...");
    }
}

void HandleStartHuangchengWeijiTaskCommand(const std::wstring& msg) {
    std::vector<uint32_t> subtaskIds;
    ParseUInt32Array(msg, L"subtask_ids", subtaskIds);
    if (subtaskIds.empty()) {
        std::vector<DWORD> legacyIndices;
        ParseIndicesArray(msg, legacyIndices);
        for (DWORD index : legacyIndices) {
            subtaskIds.push_back(static_cast<uint32_t>(index));
        }
    }

    HandleBoolResultCommand(
        [subtaskIds]() {
            return StartHuangchengWeijiTaskAsync(subtaskIds);
        },
        L"皇城危机：任务区列表已载入",
        L"皇城危机：请先勾选任务或先进入游戏");
}

void HandleStopHuangchengWeijiTaskCommand() {
    HandleActionWithTextCommand(StopHuangchengWeijiTask, L"皇城危机：已停止");
}

void HandleQueryShuangTaiMonstersCommand() {
    HandleActionCommand(QueryShuangTaiMonsters);
}

void HandleStartShuangTaiCommand(const std::wstring& msg) {
    const bool blockBattle = GetJsonBoolValue(msg, L"blockBattle");
    HandleBoolResultCommand(
        [blockBattle]() {
            return StartOneKeyShuangTaiPacket(blockBattle);
        },
        L"双台谷刷级已开始，请查看辅助日志",
        L"双台谷刷级启动失败，请先点击查询按钮获取妖怪数据");
}

void HandleStopShuangTaiCommand() {
    HandleActionWithTextCommand(StopShuangTai, L"双台谷刷级已停止");
}

void HandleCancelBattlesixMatchCommand() {
    HandleBoolResultCommand(
        []() {
            g_battleSixAuto.SetAutoMatching(false);
            g_battleSixAuto.SetMatchCount(0);
            return CancelBattleSixMatch();
        },
        L"万妖盛会：已取消匹配",
        L"万妖盛会：取消匹配失败");
}

void HandleStopHorseCompetitionCommand() {
    HandleActionCommand(RequestStopHorseCompetition);
}

void HandleStartHeavenFuruiCommand(const std::wstring& msg) {
    // 上限就是服务端每天允许的开箱次数，超过它的输入只会被服务端拒绝。
    int maxBoxes = HeavenFurui::DAILY_OPEN_LIMIT;
    const std::wstring maxBoxesStr = GetTrimmedJsonValue(msg, L"maxBoxes");
    if (!maxBoxesStr.empty()) {
        TryParseIntInRangeLocal(maxBoxesStr, 1, HeavenFurui::DAILY_OPEN_LIMIT,
                                HeavenFurui::DAILY_OPEN_LIMIT, maxBoxes);
    }
    HandleBoolResultCommand(
        [maxBoxes]() {
            return StartOneKeyHeavenFuruiPacket(maxBoxes);
        },
        L"福瑞宝箱：开始查找并开箱（每次开箱消耗铜钱）...",
        L"福瑞宝箱启动失败");
}

void HandleStopHeavenFuruiCommand() {
    HandleActionWithTextCommand(StopHeavenFurui, L"福瑞宝箱：已停止");
}

void HandleClearHijackRulesCommand() {
    HandleActionCommand(ClearHijackRules);
}

void HandleSavePacketListCommand() {
    const std::wstring filePath = AppHost::ShowSaveFileDialog(L"", L"packets.txt");
    if (!filePath.empty()) {
        HandleBoolResultCommand(
            [filePath]() {
                return SavePacketListToFile(filePath);
            },
            L"封包列表已保存",
            L"保存封包列表失败");
    }
}

void HandleLoadPacketListCommand() {
    const std::wstring filePath = AppHost::ShowOpenFileDialog(L"");
    if (!filePath.empty()) {
        HandleBoolResultCommand(
            [filePath]() {
                if (LoadPacketListFromFile(filePath)) {
                    SyncPacketsToUI();
                    return true;
                }
                return false;
            },
            L"封包列表已载入（仅发送包）",
            L"载入封包列表失败");
    }
}

void HandleStopSendCommand() {
    HandleActionWithTextCommand(StopAutoSend, L"已停止发送封包");
}

void HandleEnterBossBattleCommand(const std::wstring& msg) {
    const uint32_t spiritId = GetJsonUInt32Value(msg, L"bossId");
    if (spiritId > 10000) {
        HandleBoolResultCommand(
            [spiritId]() {
                return SendBattlePacket(spiritId, 32, 0);
            },
            [spiritId]() {
                SetHelperText(L"已发送BOSS战斗封包，ID: " + std::to_wstring(spiritId) + L", useId: 32");
            },
            L"发送战斗封包失败，未连接到游戏服务器");
    } else {
        SetHelperText(L"无效的对象ID，必须大于10000");
    }
}

void HandleStartOneKeyCollectCommand(const std::wstring& msg) {
    const DWORD flags = GetJsonUInt32Value(msg, L"flags");
    HandleBoolResultCommand(
        [flags]() {
            return StartOneKeyCollectPacket(flags);
        },
        L"一键采集已开始，请查看辅助日志",
        L"一键采集启动失败，可能已经在运行或未进入游戏");
}

void HandleStartOneKeyXuanttaCommand() {
    HandleBoolResultCommand(
        StartOneKeyTowerPacket,
        L"一键玄塔已开始，请查看辅助日志",
        L"一键玄塔启动失败，可能已经在运行或未进入游戏");
}

void HandleStartBattleSixAutoMatchCommand(const std::wstring& msg) {
    const std::wstring matchCountStr = GetTrimmedJsonValue(msg, L"matchCount");
    int matchCount = 1;
    TryParseIntInRangeLocal(matchCountStr, 1, 999, 1, matchCount);
    wchar_t startMsg[128];
    swprintf_s(startMsg, L"万妖盛会：开始匹配（共%d次）...", matchCount);
    SetHelperText(startMsg);
    LaunchBackgroundTask(L"battle_six_start", [matchCount]() {
        if (!StartOneKeyBattleSixPacket(matchCount)) {
            SetHelperText(L"万妖盛会：启动失败");
        }
    });
}

void HandleSetBattleSixAutoBattleEnabledCommand(const std::wstring& msg) {
    const std::wstring enabledStr = GetTrimmedJsonValue(msg, L"enabled");
    const bool enabled = (enabledStr == L"true");
    g_battleSixAuto.SetAutoBattle(enabled);
    SetHelperText(enabled ? L"万妖盛会：自动战斗已启用" : L"万妖盛会：自动战斗已禁用");
}

void HandleStartDungeonJumpCommand(const std::wstring& msg) {
    const std::wstring layerStr = GetTrimmedJsonValue(msg, L"targetLayer");
    int targetLayer = 1;
    TryParseIntInRangeLocal(layerStr, 1, 9999, 1, targetLayer);
    UpdateDungeonJumpStatus(std::wstring(L"副本跳层：准备跳转到第") + std::to_wstring(targetLayer) + L"层...");
    LaunchBackgroundTask(L"dungeon_jump_start", [targetLayer]() {
        if (!StartOneKeyDungeonJumpPacket(targetLayer)) {
            UpdateDungeonJumpStatus(L"副本跳层：启动失败");
        }
    });
}

void HandleStopDungeonJumpCommand() {
    UpdateDungeonJumpStatus(StopDungeonJump() ? L"副本跳层：已停止" : L"副本跳层：仍在收尾，请稍后再确认");
}

void HandleHorseCompetitionProgressCommand(const std::wstring& progress) {
    SetHelperText(std::wstring(L"坐骑大赛：") + progress);

    // 面板上的「状态: 就绪」此前是死的：C++ 只往左下角 helper 写文字，
    // #horse-competition-status 从来没人更新。把同一句进度也推到面板上，
    // 顺手标记 running/waiting 用于配色（见 ui.html 的 updateHorseCompetitionStatus）。
    std::wstring escaped;
    escaped.reserve(progress.size() + 8);
    for (const wchar_t ch : progress) {
        if (ch == L'\'' || ch == L'\\') {
            escaped.push_back(L'\\');
        }
        if (ch == L'\n' || ch == L'\r') {
            escaped.push_back(L' ');
            continue;
        }
        escaped.push_back(ch);
    }
    const bool running = progress.find(L"失败") == std::wstring::npos &&
                         progress.find(L"未") == std::wstring::npos &&
                         progress.find(L"停止") == std::wstring::npos &&
                         progress.find(L"完成") == std::wstring::npos;
    PostScriptToUI(L"if(window.updateHorseCompetitionStatus) { window.updateHorseCompetitionStatus('" +
                   escaped + L"', '" + (running ? L"running" : L"idle") + L"'); }");
}

void HandleOneKeyHorseCompetitionWorker() {
    // 启动是否成功只有这里知道（已在运行、状态异常都会返回 FALSE）。
    // 之前不看返回值，界面会先报「已开始」，实际上什么都没跑。
    if (!StartOneKeyHorseCompetitionPacket()) {
        SetHelperText(L"坐骑大赛启动失败（可能已在运行中）");
    }
}

void HandleStartOneKeyHorseCompetitionCommand() {
    SetHelperText(L"正在启动坐骑大赛（临时坐骑）...");
    SetHorseProgressCallback(HandleHorseCompetitionProgressCommand);
    LaunchBackgroundTask(L"horse_competition_start", HandleOneKeyHorseCompetitionWorker);
}

void HandleBuyItemCommand(const std::wstring& msg) {
    const uint32_t itemId = GetJsonUInt32Value(msg, L"itemId");
    constexpr uint32_t kMaxBuyCount = 99;
    uint32_t count = 0;
    if (itemId == 0 || !TryParseUInt32(GetTrimmedJsonValue(msg, L"count"), count) || count == 0 || count > kMaxBuyCount) {
        SetHelperText(L"请选择道具并输入 1–99 的整数数量");
        return;
    }
    if (!SendBuyGoodsPacket(itemId, count)) {
        SetHelperText(L"购买请求发送失败");
        return;
    }
    SetHelperText(SendReqPackageDataPacket() ? L"购买请求已发送，结果尚未确认" : L"购买请求已发送，但背包刷新请求失败");
}

void HandleUseItemCommand(const std::wstring& msg) {
    const uint32_t itemId = GetJsonUInt32Value(msg, L"itemId");
    if (itemId == 0 || !BattleSession::Instance().IsActive()) {
        SetHelperText(L"请在战斗中选择要使用的道具");
        return;
    }
    if (!SendUseItemInBattlePacket(itemId)) {
        SetHelperText(L"使用道具请求发送失败");
        return;
    }
    SetHelperText(SendReqPackageDataPacket() ? L"使用道具请求已发送，结果尚未确认" : L"使用道具请求已发送，但背包刷新请求失败");
}

void HandleStartSendAllPacketsProgressCommand(DWORD currentLoop, DWORD packetIndex, const std::string& label) {
    std::wstring message = L"正在发送第" + std::to_wstring(currentLoop) + L"次，第" + std::to_wstring(packetIndex) + L"个封包";
    if (!label.empty()) {
        message += L"，标签：" + Utf8ToWide(label);
    }
    SetHelperText(message);
}

void HandleStartSendAllPacketsWorker(DWORD sendCount, DWORD sendDelay) {
    SendAllPackets(sendDelay, sendCount, HandleStartSendAllPacketsProgressCommand);
    SetHelperText(L"封包发送完成");
}

void HandleStartSendAllPacketsCommand(const std::wstring& msg) {
    DWORD sendCount = 1;
    DWORD sendDelay = 300;
    const std::wstring sendCountStr = GetJsonValue(msg, L"sendCount");
    if (!sendCountStr.empty()) {
        const long parsedCount = _wtol(sendCountStr.c_str());
        // 上限兜底：界面填错（或填 -1 被转成 DWORD 上限）时别真的发几十亿个包。
        sendCount = parsedCount < 1 ? 1 : (parsedCount > 10000 ? 10000 : static_cast<DWORD>(parsedCount));
    }
    const std::wstring sendDelayStr = GetJsonValue(msg, L"sendDelay");
    if (!sendDelayStr.empty()) {
        const long parsedDelay = _wtol(sendDelayStr.c_str());
        // 间隔同样要夹住：负数转成 DWORD 会变成几十亿毫秒，等于整条流程卡死。
        sendDelay = parsedDelay < 0 ? 0 : (parsedDelay > 60000 ? 60000 : static_cast<DWORD>(parsedDelay));
    }
    LaunchBackgroundTask(L"packet_batch", [sendCount, sendDelay]() {
        HandleStartSendAllPacketsWorker(sendCount, sendDelay);
    });
}

// 最新活动（周活动小游戏）：按 activity_ids 数组启动。
// 扫荡与否由 C++ 侧按历史最好成绩自动判定，前端无需传参。
// 整批串行执行（一个跑完次数再跑下一个）。
void HandleStartLatestActivityCommand(const std::wstring& msg) {
    std::vector<uint32_t> activityIds;
    ParseUInt32Array(msg, L"activity_ids", activityIds);
    if (activityIds.empty()) {
        // 以前空数组会退化成 activityId=0 丢给 StartOneKeyLatestActivitiesPacket，
        // 那里再 FindDesc(0) 失败返回 FALSE——一条什么都看不出来的静默失败。
        SetHelperText(L"最新活动：没有可执行的活动");
        return;
    }
    StartOneKeyLatestActivitiesPacket(activityIds);
}

void HandleStopLatestActivitiesCommand() {
    // 完成通知由活动工作线程发送；不要阻塞 WebView2 消息线程。
    RequestStopLatestActivities();
}

void HandleDecomposeLingyuIndicesCommand(const std::wstring& msg, const wchar_t* indicesKey) {
    const std::wstring jsonArray = GetJsonValue(msg, indicesKey);
    if (!jsonArray.empty()) {
        SendDecomposeLingyuPacket(jsonArray);
    }
}

void HandleDecomposeLingyuBatchCommand(const std::wstring& msg);
void HandleDecomposeLingyuArrayCommand(const std::wstring& msg);
template <typename SendFunc>
void HandleSpiritCollectSendResultCommand(SendFunc sendFunc, const wchar_t* successText, const wchar_t* failureText);

void HandleDecomposeLingyuCommand(const std::wstring& msg) {
    if (msg.find(L"decompose_lingyu_batch") != std::wstring::npos) {
        HandleDecomposeLingyuBatchCommand(msg);
    } else {
        HandleDecomposeLingyuArrayCommand(msg);
    }
}

void HandleSpiritCollectOpenUiCommand() {
    HandleSpiritCollectSendResultCommand(
        SendSpiritOpenUIPacket,
        L"精魄系统：正在获取数据...",
        L"精魄系统：发送请求失败");
}

void HandleSpiritCollectGetSpiritsCommand() {
    HandleSpiritCollectSendResultCommand(
        SendSpiritPresuresPacket,
        L"精魄系统：正在获取精魄列表...",
        L"精魄系统：获取精魄列表失败");
}

void HandleSpiritCollectVerifyPlayerCommand(const std::wstring& msg) {
    const std::wstring friendIdStr = GetTrimmedJsonValue(msg, L"friendId");
    if (!friendIdStr.empty()) {
        uint32_t friendId = static_cast<uint32_t>(_wtol(friendIdStr.c_str()));
        HandleSpiritCollectSendResultCommand(
            [friendId]() {
                return SendSpiritPlayerInfoPacket(friendId);
            },
            L"精魄系统：正在验证玩家信息...",
            L"精魄系统：验证玩家信息失败");
    }
}

void HandleSpiritCollectSendSpiritCommand(const std::wstring& msg) {
    const std::wstring friendIdStr = GetTrimmedJsonValue(msg, L"friendId");
    const std::wstring eggIdStr = GetTrimmedJsonValue(msg, L"eggId");
    if (!friendIdStr.empty() && !eggIdStr.empty()) {
        uint32_t friendId = static_cast<uint32_t>(_wtol(friendIdStr.c_str()));
        uint32_t eggId = static_cast<uint32_t>(_wtol(eggIdStr.c_str()));
        HandleSpiritCollectSendResultCommand(
            [friendId, eggId]() {
                return SendSpiritGiftPacket(friendId, eggId);
            },
            L"精魄系统：正在发送精魄...",
            L"精魄系统：发送精魄失败");
    }
}

void HandleSpiritCollectHistoryCommand(const std::wstring& msg) {
    const std::wstring typeStr = GetTrimmedJsonValue(msg, L"recordType");
    if (!typeStr.empty()) {
        int type = _wtoi(typeStr.c_str());
        HandleSpiritCollectSendResultCommand(
            [type]() {
                return SendSpiritHistoryPacket(type);
            },
            L"精魄系统：正在获取历史记录...",
            L"精魄系统：获取历史记录失败");
    }
}

void HandleDecomposeLingyuBatchCommand(const std::wstring& msg) {
    HandleDecomposeLingyuIndicesCommand(msg, L"indices");
}

void HandleDecomposeLingyuArrayCommand(const std::wstring& msg) {
    HandleDecomposeLingyuIndicesCommand(msg, L"indices_array");
}

template <typename SendFunc>
void HandleSpiritCollectSendResultCommand(SendFunc sendFunc, const wchar_t* successText, const wchar_t* failureText) {
    if (sendFunc()) {
        SetHelperText(successText);
    } else {
        SetHelperText(failureText);
    }
}

void HandleSpiritCollectCommand(const std::wstring& msg) {
    const std::wstring action = GetJsonValue(msg, L"action");
    if (action == L"open_ui") {
        HandleSpiritCollectOpenUiCommand();
    } else if (action == L"getSpirits") {
        HandleSpiritCollectGetSpiritsCommand();
    } else if (action == L"verifyPlayer") {
        HandleSpiritCollectVerifyPlayerCommand(msg);
    } else if (action == L"sendSpirit") {
        HandleSpiritCollectSendSpiritCommand(msg);
    } else if (action == L"history") {
        HandleSpiritCollectHistoryCommand(msg);
    }
}

void CopyLoginKeyToClipboard() {
    const std::wstring loginKey = GetLoginKey();
    if (loginKey.empty()) {
        SetHelperText(L"没有可复制的登录 Key");
        return;
    }

    const size_t len = (loginKey.length() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, len);
    void* destination = memory ? GlobalLock(memory) : nullptr;
    if (!destination) {
        if (memory) GlobalFree(memory);
        SetHelperText(L"复制登录 Key 失败：无法分配剪贴板内容");
        return;
    }
    memcpy(destination, loginKey.c_str(), len);
    GlobalUnlock(memory);

    const HWND owner = AppHost::GetMainWindow();
    bool copied = false;
    if (owner && OpenClipboard(owner)) {
        copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
        CloseClipboard();
    }
    if (!copied) GlobalFree(memory);
    SetHelperText(copied ? L"登录 Key 已复制" : L"复制登录 Key 失败：剪贴板不可用");
}

void HandleWindowDragCommand() {
    HandleActionCommand(AppHost::BeginWindowDrag);
}

void HandleWindowMinimizeCommand() {
    HandleActionCommand(AppHost::MinimizeMainWindow);
}

void HandleWindowCloseCommand() {
    HandleActionCommand(AppHost::CloseMainWindow);
}

void HandleSetBrowserWindowVisibleCommand(bool visible) {
    HandleActionCommand([visible]() {
        AppHost::ShowBrowserWindow(visible);
    });
}

void HandleHideBrowserWindowCommand() {
    HandleSetBrowserWindowVisibleCommand(false);
}

void HandleShowBrowserWindowCommand() {
    HandleSetBrowserWindowVisibleCommand(true);
}

void HandleOpenUrlCommand(const std::wstring& msg) {
    std::wstring url = GetJsonValue(msg, L"url");
    if (!url.empty()) {
        HandleActionCommand([url]() {
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
    }
}

void HandleRefreshGameCommand() {
    HandleActionCommand([]() {
        AppHost::NavigateBrowser(AppHost::kLoginUrl);
    });
}

void HandleRefreshNoLoginCommand() {
    HandleActionCommand(AppHost::RefreshBrowser);
}

void HandleMuteGameCommand() {
    HandleActionCommand(AppHost::ToggleProgramVolume);
}

void HandleClearIeCacheCommand() {
    HandleActionCommand(AppHost::ClearIECache);
}

void HandleCopyLoginKeyCommand() {
    HandleActionCommand(CopyLoginKeyToClipboard);
}

void HandleKeyLoginCommand(const std::wstring& msg) {
    const std::wstring key = GetJsonValue(msg, L"key");
    if (!key.empty()) {
        HandleActionCommand([key]() {
            AppHost::NavigateBrowser(BuildLoginUrl(key));
        });
    }
}

void HandleAddHijackRuleCommand(const std::wstring& msg) {
    const bool isSend = GetJsonBoolValue(msg, L"isSend");
    const bool isBlock = GetJsonBoolValue(msg, L"isBlock");
    // 以前这里写的是 forRecv = !isSend：两个勾都勾上时 isSend 为真，
    // 接收方向直接被判死，"劫持接收"永远建不出规则。现在按界面真实状态来。
    const bool hasRecvKey = !GetJsonValue(msg, L"isRecv").empty();
    const bool isRecv = hasRecvKey ? GetJsonBoolValue(msg, L"isRecv") : !isSend;
    AddHijackRule(isBlock ? HIJACK_BLOCK : HIJACK_REPLACE,
                  isSend,
                  isRecv,
                  WideToUtf8(GetJsonValue(msg, L"pattern")),
                  WideToUtf8(GetJsonValue(msg, L"replace")));
}

void ParseUInt32Array(const std::wstring& msg, const std::wstring& key, std::vector<uint32_t>& values) {
    std::wstring array;
    bool isString = false;
    if (!ExtractTopLevelJsonValue(msg, key, array, isString) || isString || array.size() < 2 ||
        array.front() != L'[' || array.back() != L']') return;
    if (TrimWhitespace(array.substr(1, array.size() - 2)).empty()) return;
    std::vector<uint32_t> parsed;
    for (size_t pos = 1; pos < array.size();) {
        const size_t delimiter = array.find_first_of(L",]", pos);
        if (delimiter == std::wstring::npos) return;
        uint32_t value = 0;
        if (!TryParseUInt32(TrimWhitespace(array.substr(pos, delimiter - pos)), value)) return;
        parsed.push_back(value);
        if (delimiter + 1 == array.size()) {
            values.insert(values.end(), parsed.begin(), parsed.end());
            return;
        }
        pos = delimiter + 1;
    }
}

void ParseIndicesArray(const std::wstring& msg, std::vector<DWORD>& indices) {
    std::vector<uint32_t> values;
    ParseUInt32Array(msg, L"indices", values);
    for (uint32_t value : values) {
        indices.push_back(static_cast<DWORD>(value));
    }
}

class WebMessageHandler : public ICoreWebView2WebMessageReceivedEventHandler {
public:
    WebMessageHandler() : m_refCount(1) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return InterlockedIncrement(&m_refCount);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG count = InterlockedDecrement(&m_refCount);
        if (count == 0) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebMessageReceivedEventHandler) {
            *ppvObject = this;
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        (void)sender;
        if (!args) {
            return E_POINTER;
        }

        PWSTR message = nullptr;
        const HRESULT hr = args->get_WebMessageAsJson(&message);
        if (FAILED(hr) || !message) {
            return hr;
        }

        std::wstring msg = UnescapeSerializedWebMessage(std::wstring(message));
        CoTaskMemFree(message);
        const std::wstring trimmed = TrimWhitespace(msg);
        std::wstring command;
        bool commandIsString = false;
        if (!trimmed.empty() && trimmed.front() == L'{') {
            if (!ExtractTopLevelJsonValue(trimmed, L"type", command, commandIsString) || !commandIsString) {
                return E_INVALIDARG;
            }
        } else {
            command = trimmed;
        }

        if (command == L"window-drag") {
            HandleWindowDragCommand();
        } else if (command == L"window-minimize") {
            HandleWindowMinimizeCommand();
        } else if (command == L"window-close") {
            HandleWindowCloseCommand();
        } else if (command == L"update-dialog-show") {
            HandleHideBrowserWindowCommand();
        } else if (command == L"update-dialog-hide") {
            HandleShowBrowserWindowCommand();
        } else if (command == L"open-url") {
            HandleOpenUrlCommand(msg);
        } else if (command == L"refresh-game") {
            HandleRefreshGameCommand();
        } else if (command == L"refresh-no-login") {
            HandleRefreshNoLoginCommand();
        } else if (command == L"mute-game") {
            HandleMuteGameCommand();
        } else if (command == L"clear-ie-cache") {
            HandleClearIeCacheCommand();
        } else if (command == L"copy-login-key") {
            HandleCopyLoginKeyCommand();
        } else if (command == L"key-login-dialog-show") {
            HandleHideBrowserWindowCommand();
        } else if (command == L"key-login-dialog-hide") {
            HandleShowBrowserWindowCommand();
        } else if (command == L"spirit-confirm-dialog-show") {
            HandleHideBrowserWindowCommand();
        } else if (command == L"spirit-confirm-dialog-hide") {
            HandleShowBrowserWindowCommand();
        } else if (command == L"key-login") {
            HandleKeyLoginCommand(msg);
        } else if (command == L"packet_window_visible") {
            HandlePacketWindowVisibilityChanged(msg);
        } else if (command == L"delete_selected_packets") {
            HandleDeleteSelectedPacketsCommand(msg);
        } else if (command == L"clear_packets") {
            HandleClearPacketListCommand();
        } else if (command == L"start_intercept") {
            HandleStartInterceptCommand();
        } else if (command == L"stop_intercept") {
            HandleStopInterceptCommand();
        } else if (command == L"set_intercept_type") {
            HandleSetInterceptTypeCommand(msg);
        } else if (command == L"send_packet") {
            HandleSendRawPacketCommand(msg);
        } else if (command == L"set_speed") {
            HandleSetSpeedCommand(msg);
        } else if (command == L"toggle_auto_heal") {
            HandleSetAutoHealEnabledCommand(msg);
        } else if (command == L"clear_battle_ui") {
            HandleClearBattleUICommand();
        } else if (command == L"set_block_battle") {
            HandleSetBlockBattleEnabledCommand(msg);
        } else if (command == L"set_auto_go_home") {
            HandleSetAutoGoHomeEnabledCommand(msg);
        } else if (command == L"query_lingyu") {
            HandleQueryLingyuCommand();
        } else if (command == L"query_monsters") {
            HandleQueryMonstersCommand();
        } else if (command == L"refresh_pack_items") {
            HandleRefreshPackItemsCommand();
        } else if (command == L"buy_item") {
            HandleBuyItemCommand(msg);
        } else if (command == L"use_item") {
            HandleUseItemCommand(msg);
        } else if (command == L"daily_tasks") {
            HandleStartDailyTasksCommand(msg);
        } else if (command == L"daily_run_competition") {
            HandleStartRunCompetitionCommand(msg);
        } else if (command == L"daily_jinpingfu_wish") {
            HandleStartJinpingfuWishCommand(msg);
        } else if (command == L"daily_knowledge_garden") {
            HandleStartKnowledgeGardenCommand(msg);
        } else if (command == L"daily_gomoku") {
            HandleStartGomokuCommand(msg);
        } else if (command == L"query_huangcheng_weiji_task_progress") {
            HandleQueryHuangchengWeijiTaskProgressCommand(msg);
        } else if (command == L"start_huangcheng_weiji_task") {
            HandleStartHuangchengWeijiTaskCommand(msg);
        } else if (command == L"stop_huangcheng_weiji_task") {
            HandleStopHuangchengWeijiTaskCommand();
        } else if (command == L"stop_task_zone") {
            HandleStopTaskZoneCommand();
        } else if (command == L"task_zone") {
            HandleStartTaskZoneCommand();
        } else if (command == L"one_key_collect") {
            HandleStartOneKeyCollectCommand(msg);
        } else if (command == L"buy_dice_18") {
            HandleBuyDice18Command();
        } else if (command == L"buy_dice") {
            HandleBuyDiceCommand();
        } else if (command == L"one_key_xuantta") {
            HandleStartOneKeyXuanttaCommand();
        } else if (command == L"query_shuangtai") {
            HandleQueryShuangTaiMonstersCommand();
        } else if (command == L"start_shuangtai") {
            HandleStartShuangTaiCommand(msg);
        } else if (command == L"stop_shuangtai") {
            HandleStopShuangTaiCommand();
        } else if (command == L"battlesix_auto_match") {
            HandleStartBattleSixAutoMatchCommand(msg);
        } else if (command == L"battlesix_cancel_match") {
            HandleCancelBattlesixMatchCommand();
        } else if (command == L"battlesix_set_auto_battle") {
            HandleSetBattleSixAutoBattleEnabledCommand(msg);
        } else if (command == L"dungeon_jump_start") {
            HandleStartDungeonJumpCommand(msg);
        } else if (command == L"dungeon_jump_stop") {
            HandleStopDungeonJumpCommand();
        } else if (command == L"one_key_latest_batch") {
            // 唯一的启动通道：activity_ids 数组，C++ 侧单线程顺序执行到次数耗尽。
            // 以前还有 7 个 one_key_latest<id> 单活动分支，前端从未发送过，
            // 已删除——它们和这里走的是同一个函数，只是预置了一个活动 ID。
            HandleStartLatestActivityCommand(msg);
        } else if (command == L"stop_latest_activities") {
            HandleStopLatestActivitiesCommand();
        } else if (command == L"refresh_activity_counts") {
            HandleRefreshActivityCountsCommand();
        } else if (command == L"one_key_horse_competition") {
            HandleStartOneKeyHorseCompetitionCommand();
        } else if (command == L"stop_horse_competition") {
            HandleStopHorseCompetitionCommand();
        } else if (command == L"start_heaven_furui") {
            HandleStartHeavenFuruiCommand(msg);
        } else if (command == L"stop_heaven_furui") {
            HandleStopHeavenFuruiCommand();
        } else if (command == L"decompose_lingyu") {
            HandleDecomposeLingyuCommand(msg);
        } else if (command == L"add_hijack_rule") {
            HandleAddHijackRuleCommand(msg);
        } else if (command == L"clear_hijack_rules") {
            HandleClearHijackRulesCommand();
        } else if (command == L"save_packet_list") {
            HandleSavePacketListCommand();
        } else if (command == L"load_packet_list") {
            HandleLoadPacketListCommand();
        } else if (command == L"send_all_packets") {
            HandleStartSendAllPacketsCommand(msg);
        } else if (command == L"stop_send") {
            HandleStopSendCommand();
        } else if (command == L"enter_boss_battle") {
            HandleEnterBossBattleCommand(msg);
        } else if (command == L"spiritCollect") {
            HandleSpiritCollectCommand(msg);
        }

        return S_OK;
    }

private:
    ULONG m_refCount;
};

}  // namespace

ICoreWebView2WebMessageReceivedEventHandler* CreateWebMessageHandler() {
    return new WebMessageHandler();
}
