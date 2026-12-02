#include "byte_reader.h"
#include "packet_parser.h"
#include "battle_activity_hooks.h"

#include "battle_packet_internal.h"
#include <MemoryModule.h>
#include "zlib.h"
#include "app_host.h"
#include "packet_io.h"
#include "ui_bridge.h"
#include "utils.h"
#include <wininet.h>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <unordered_map>

// 轻量级ZIP解压辅助函数（纯内存，使用已加载的zlib）
#include "embedded/minizip_helper.h"

// minizip module and functions
// 拼包缓冲上限：对端持续发数据却拼不出完整包时清空重来，避免无限增长。
static constexpr size_t kMaxReceiveBufferBytes = 8u * 1024u * 1024u;

std::vector<uint8_t> PacketParser::g_recvBuffer;
std::mutex g_parserLifecycleMutex;



// 全局数据映射表的互斥锁
static std::mutex g_dataMapsMutex;
std::unordered_map<int, std::wstring> g_petNames;
std::unordered_map<int, std::wstring> g_skillNames;
std::unordered_map<int, int> g_skillPowers;  // 技能ID -> 威力值
std::unordered_map<int, int> g_skillRanges;  // 技能ID -> range，2 表示作用于己方

static std::unordered_map<int, std::wstring> g_toolNames;
static std::unordered_map<int, std::wstring> g_mapNames;
std::unordered_map<int, std::wstring> g_elemNames;             // 系别名称映射
std::unordered_map<int, std::wstring> g_geniusNames;           // 性格名称映射
static std::unordered_map<int, std::wstring> g_aptitudeNames;  // 资质名称映射
std::unordered_map<int, int> g_petElems;                       // 妖怪ID -> 系别ID映射
static std::unordered_map<int, std::wstring> g_bufNames;       // Buff 名称映射 (从 bufInfo.xml)
static std::unordered_map<int, std::wstring> g_bufDescs;       // Buff 描述映射



// BOSS列表结构体和全局变量
struct BossInfo {
    int id;
    std::wstring name;
    int elem;
};
// g_bossList 由 g_dataMapsMutex 保护：写入在 ParseBossXml（分发/数据加载线程），
// 读取在 SendBossListToUI（WebView2 加载完成回调所在线程），两边线程不同。
static std::vector<BossInfo> g_bossList;


// ============================================================================
// XML解析辅助函数
// ============================================================================

static void TrimTrailingWhitespace(std::wstring& text) {
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t' ||
           text.back() == L'\n' || text.back() == L'\r')) {
        text.pop_back();
    }
}

static bool TryParseInt(const std::string& text, int& value) {
    if (text.empty()) {
        return false;
    }

    char* end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') {
        return false;
    }

    value = static_cast<int>(parsed);
    return true;
}

static bool ExtractTagValue(const std::string& xml, const char* tagName, std::string& value, size_t startPos = 0) {
    const std::string openTag = std::string("<") + tagName + ">";
    const std::string closeTag = std::string("</") + tagName + ">";

    size_t openPos = xml.find(openTag, startPos);
    if (openPos == std::string::npos) {
        return false;
    }
    openPos += openTag.size();

    size_t closePos = xml.find(closeTag, openPos);
    if (closePos == std::string::npos) {
        return false;
    }

    value = xml.substr(openPos, closePos - openPos);
    return true;
}


static bool ExtractAttributeValue(const std::string& tagText, const char* attrName, std::string& value) {
    const std::string pattern = std::string(attrName) + "=";
    size_t pos = tagText.find(pattern);
    if (pos == std::string::npos) {
        return false;
    }

    pos += pattern.size();
    while (pos < tagText.size() && (tagText[pos] == ' ' || tagText[pos] == '\t')) {
        ++pos;
    }
    if (pos >= tagText.size()) {
        return false;
    }

    char quote = 0;
    if (tagText[pos] == '\'' || tagText[pos] == '"') {
        quote = tagText[pos++];
    }

    const size_t end = quote ? tagText.find(quote, pos)
                             : tagText.find_first_of(" \t\r\n>", pos);
    if (end == std::string::npos) {
        return false;
    }

    value = tagText.substr(pos, end - pos);
    return true;
}

static bool FindElementBlock(const std::string& xml,
                             const char* tagName,
                             size_t searchStart,
                             size_t& contentStart,
                             size_t& closeStart,
                             size_t& nextPos,
                             std::string* startTagText = nullptr) {
    const std::string openPattern = std::string("<") + tagName;
    const std::string closePattern = std::string("</") + tagName + ">";

    size_t openPos = xml.find(openPattern, searchStart);
    if (openPos == std::string::npos) {
        return false;
    }

    const size_t tagEnd = xml.find('>', openPos);
    if (tagEnd == std::string::npos) {
        return false;
    }

    if (startTagText) {
        *startTagText = xml.substr(openPos, tagEnd - openPos + 1);
    }

    contentStart = tagEnd + 1;
    closeStart = xml.find(closePattern, contentStart);
    if (closeStart == std::string::npos) {
        return false;
    }

    nextPos = closeStart + closePattern.size();
    return true;
}

static bool FindSectionByType(const std::string& xml, const char* typeValue, std::string& section) {
    size_t searchPos = 0;
    std::string startTag;
    size_t contentStart = 0;
    size_t closeStart = 0;
    size_t nextPos = 0;

    while (FindElementBlock(xml, "items", searchPos, contentStart, closeStart, nextPos, &startTag)) {
        std::string actualType;
        if (ExtractAttributeValue(startTag, "type", actualType) && actualType == typeValue) {
            section = xml.substr(contentStart, closeStart - contentStart);
            return true;
        }
        searchPos = nextPos;
    }

    return false;
}

static void ParseNamedItemsSection(const std::string& section, std::unordered_map<int, std::wstring>& target, int startIndex) {
    size_t searchPos = 0;
    int index = startIndex;

    while (true) {
        size_t tagPos = section.find("<item", searchPos);
        if (tagPos == std::string::npos) {
            break;
        }

        const size_t tagEnd = section.find('>', tagPos);
        if (tagEnd == std::string::npos) {
            break;
        }

        std::string tagText = section.substr(tagPos, tagEnd - tagPos + 1);
        std::string name;
        if (ExtractAttributeValue(tagText, "name", name)) {
            target[index++] = Utf8ToWide(name);
        }

        searchPos = tagEnd + 1;
    }
}

// ============================================================================
// 妖怪背包数据全局变量（用于副本跳层等功能）
// ============================================================================
namespace {
// 保护 g_monsterData：收包线程重建、活动线程读快照。
std::mutex g_monsterDataMutex;
}  // namespace

MonsterData g_monsterData;

MonsterData SnapshotMonsterData() {
    std::lock_guard<std::mutex> lock(g_monsterDataMutex);
    return g_monsterData;
}


static constexpr size_t kMaxReferenceArchiveBytes = 100u * 1024u * 1024u;

static bool HttpGet(const wchar_t* url, std::vector<uint8_t>& out) {
    HINTERNET hInternet = InternetOpenW(L"KBWebUILoader", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!hInternet) return false;
    HINTERNET hFile = InternetOpenUrlW(hInternet, url, nullptr, 0,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_AUTO_REDIRECT, 0);
    if (!hFile) { InternetCloseHandle(hInternet); return false; }
    struct CloseInternet {
        HINTERNET urlHandle;
        HINTERNET session;
        ~CloseInternet() { InternetCloseHandle(urlHandle); InternetCloseHandle(session); }
    } closeInternet{hFile, hInternet};
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!HttpQueryInfoW(hFile, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                       &status, &statusSize, nullptr) || status != 200) return false;
    std::vector<uint8_t> completeBody;
    BYTE buffer[4096];
    for (;;) {
        DWORD read = 0;
        if (!InternetReadFile(hFile, buffer, sizeof(buffer), &read)) return false;
        if (read == 0) break;
        if (read > kMaxReferenceArchiveBytes - completeBody.size()) return false;
        completeBody.insert(completeBody.end(), buffer, buffer + read);
    }
    if (completeBody.empty()) return false;
    out.swap(completeBody);
    return true;
}

static bool ExtractZipEntry(const std::vector<uint8_t>& zip, const std::string& filename, std::vector<uint8_t>& out) {
    out.clear();

    // 安全检查：zip数据大小
    if (zip.empty() || zip.size() > (100 * 1024 * 1024)) { // 最大100MB
        return false;
    }

    // 使用轻量级ZIP解析器进行纯内存解压
    // 传入inflate函数以支持raw deflate格式（ZIP使用）
    return ExtractZipEntryFromMemory(zip, filename, out, uncompress,
        reinterpret_cast<InflateInit2Func>(inflateInit2_),
        reinterpret_cast<InflateFunc>(inflate),
        reinterpret_cast<InflateEndFunc>(inflateEnd));
}

static std::string NormalizeXmlUtf8(const std::vector<uint8_t>& data) {
    if (data.size() >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        size_t wc = (data.size() - 2) / 2;
        std::wstring w;
        w.resize(wc);
        memcpy(&w[0], data.data() + 2, wc * 2);
        return WideToUtf8(w);
    }
    if (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        return std::string((const char*)data.data() + 3, data.size() - 3);
    }
    std::string head((const char*)data.data(), data.size() > 256 ? 256 : data.size());
    std::string lower = head;
    for (auto& c : lower) c = (char)tolower((unsigned char)c);
    if (lower.find("encoding=\"gbk\"") != std::string::npos || lower.find("encoding=\"gb2312\"") != std::string::npos) {
        std::string raw((const char*)data.data(), data.size());
        std::wstring w = MultiToWide(raw, 936);
        return WideToUtf8(w);
    }
    return std::string((const char*)data.data(), data.size());
}

static void ParseSpriteXml(const std::string& xml) {
    std::vector<BossInfo> bossList;
    std::vector<std::pair<int, std::wstring>> petNames;
    std::vector<std::pair<int, int>> petElems;

    size_t searchPos = 0;
    size_t contentStart = 0;
    size_t closeStart = 0;
    size_t nextPos = 0;
    std::string startTag;
    while (FindElementBlock(xml, "sprite", searchPos, contentStart, closeStart, nextPos, &startTag)) {
        std::string idText;
        if (!ExtractAttributeValue(startTag, "id", idText)) {
            searchPos = nextPos;
            continue;
        }

        int id = 0;
        if (!TryParseInt(idText, id)) {
            searchPos = nextPos;
            continue;
        }

        std::string content = xml.substr(contentStart, closeStart - contentStart);
        std::wstring name;
        std::string nameText;
        if (ExtractTagValue(content, "name", nameText)) {
            name = Utf8ToWide(nameText);
            TrimTrailingWhitespace(name);
            petNames.emplace_back(id, name);
        }

        int elemId = 0;
        std::string elemText;
        if (ExtractTagValue(content, "elem", elemText)) {
            TryParseInt(elemText, elemId);
            petElems.emplace_back(id, elemId);
        }

        if (id > 10000 && !name.empty()) {
            bossList.push_back({id, name, elemId});
        }

        searchPos = nextPos;
    }

    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    for (const auto& [petId, petName] : petNames) {
        g_petNames[petId] = petName;
    }
    for (const auto& [petId, elemId] : petElems) {
        g_petElems[petId] = elemId;
    }
    g_bossList = std::move(bossList);
}

static void ParseSkillXml(const std::string& xml) {
    std::vector<std::pair<int, std::wstring>> skillNames;
    std::vector<std::pair<int, int>> skillPowers;
    std::vector<std::pair<int, int>> skillRanges;


    size_t searchPos = 0;
    size_t contentStart = 0;
    size_t closeStart = 0;
    size_t nextPos = 0;
    while (FindElementBlock(xml, "skill", searchPos, contentStart, closeStart, nextPos)) {
        const std::string content = xml.substr(contentStart, closeStart - contentStart);
        std::string idText;
        if (!ExtractTagValue(content, "idx", idText)) {
            searchPos = nextPos;
            continue;
        }

        int id = 0;
        if (!TryParseInt(idText, id) || id == 0) {
            searchPos = nextPos;
            continue;
        }

        std::string nameText;
        if (ExtractTagValue(content, "name", nameText)) {
            std::wstring name = Utf8ToWide(nameText);
            TrimTrailingWhitespace(name);
            skillNames.emplace_back(id, std::move(name));
        }

        std::string powerText;
        int power = 0;
        if (ExtractTagValue(content, "power", powerText) && TryParseInt(powerText, power)) {
            skillPowers.emplace_back(id, power);
        }

        int range = 0;
        std::string rangeText;
        if (ExtractTagValue(content, "range", rangeText)) {
            TryParseInt(rangeText, range);
        }
        skillRanges.emplace_back(id, range);
        searchPos = nextPos;
    }


    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    for (const auto& [skillId, skillName] : skillNames) {
        g_skillNames[skillId] = skillName;
    }
    for (const auto& [skillId, power] : skillPowers) {
        g_skillPowers[skillId] = power;
    }
    for (const auto& [skillId, range] : skillRanges) {
        g_skillRanges[skillId] = range;
    }
}



static void ParseMapXml(const std::string& xml) {
    size_t searchPos = 0;
    while (true) {
        size_t tagPos = xml.find('<', searchPos);
        if (tagPos == std::string::npos) {
            break;
        }

        const size_t tagEnd = xml.find('>', tagPos);
        if (tagEnd == std::string::npos) {
            break;
        }

        const std::string tag = xml.substr(tagPos, tagEnd - tagPos + 1);
        if (tag.rfind("<country", 0) == 0 || tag.rfind("<scene", 0) == 0 || tag.rfind("<map", 0) == 0) {
            std::string idText;
            std::string nameText;
            if (ExtractAttributeValue(tag, "id", idText) && ExtractAttributeValue(tag, "name", nameText)) {
                int id = 0;
                if (TryParseInt(idText, id)) {
                    std::wstring name = Utf8ToWide(nameText);
                    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
                    g_mapNames[id] = name;
                }
            }
        }

        searchPos = tagEnd + 1;
    }
}

static void ParseToolXml(const std::string& xml) {
    size_t searchPos = 0;
    size_t contentStart = 0;
    size_t closeStart = 0;
    size_t nextPos = 0;
    std::string startTag;
    while (FindElementBlock(xml, "tool", searchPos, contentStart, closeStart, nextPos, &startTag)) {
        std::string idText;
        std::string nameText;
        if (!ExtractAttributeValue(startTag, "id", idText) || !ExtractTagValue(xml.substr(contentStart, closeStart - contentStart), "name", nameText)) {
            searchPos = nextPos;
            continue;
        }

        int id = 0;
        if (!TryParseInt(idText, id)) {
            searchPos = nextPos;
            continue;
        }
        std::wstring name = Utf8ToWide(nameText);
        std::lock_guard<std::mutex> lock(g_dataMapsMutex);
        g_toolNames[id] = name;
        searchPos = nextPos;
    }
}

// 解析 Buff 信息 (bufInfo.xml)
static void ParseBufInfoXml(const std::string& xml) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    g_bufNames.clear();
    g_bufDescs.clear();

    size_t searchPos = 0;
    size_t contentStart = 0;
    size_t closeStart = 0;
    size_t nextPos = 0;
    std::string startTag;
    while (FindElementBlock(xml, "bufInfo", searchPos, contentStart, closeStart, nextPos, &startTag)) {
        std::string idText;
        if (!ExtractAttributeValue(startTag, "id", idText)) {
            searchPos = nextPos;
            continue;
        }

        int id = 0;
        if (!TryParseInt(idText, id)) {
            searchPos = nextPos;
            continue;
        }

        std::string content = xml.substr(contentStart, closeStart - contentStart);
        std::string nameText;
        if (ExtractTagValue(content, "name", nameText)) {
            g_bufNames[id] = Utf8ToWide(nameText);
        }

        std::string descText;
        if (ExtractTagValue(content, "combat_desc", descText)) {
            g_bufDescs[id] = Utf8ToWide(descText);
        }

        searchPos = nextPos;
    }
}

// 解析系别和性格数据 (monsternature.xml)
static void ParseMonsterNatureXml(const std::string& xml) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    g_elemNames.clear();
    g_geniusNames.clear();

    std::string elemSection;
    if (FindSectionByType(xml, "1", elemSection)) {
        ParseNamedItemsSection(elemSection, g_elemNames, 0);
    }

    if (g_elemNames.empty()) {
        static const wchar_t* defaultElems[] = {
            L"金", L"木", L"水", L"火", L"土", L"妖", L"魔", L"毒", L"圣",
            L"翼", L"雷", L"幻", L"怪", L"风", L"灵", L"特殊", L"无", L"冰",
            L"机械", L"火风", L"木灵", L"土幻", L"水妖", L"音", L"金怪"
        };
        for (int i = 0; i < 25; i++) {
            g_elemNames[i] = defaultElems[i];
        }
    }

    std::string geniusSection;
    if (FindSectionByType(xml, "0", geniusSection)) {
        ParseNamedItemsSection(geniusSection, g_geniusNames, 1);
    }
    
    // 如果解析失败，使用默认性格表
    if (g_geniusNames.empty()) {
        static const wchar_t* defaultGenius[] = {
            L"", L"孤僻", L"勇敢", L"固执", L"调皮", L"大胆", L"悠闲", L"淘气", L"无虑",
            L"胆小", L"急躁", L"开朗", L"天真", L"保守", L"稳重", L"冷静", L"马虎",
            L"沉着", L"狂妄", L"慎重", L"温顺", L"认真", L"实干", L"平静", L"坦率", L"浮躁"
        };
        for (int i = 1; i <= 25; i++) {
            g_geniusNames[i] = defaultGenius[i];
        }
    }

    // 资质名称 (根据AS3代码 CommonDefine.as 中的 aptLit)
    static const wchar_t* aptitudeLevelNames[] = {
        L"未知资质", L"泛泛之辈", L"璞玉之质", L"百里挑一", L"千载难逢", L"万众瞩目", L"绝代妖王"
    };
    for (int i = 0; i <= 6; i++) {
        g_aptitudeNames[i] = aptitudeLevelNames[i];
    }
}

// 前置声明
static void LoadHttpData();

bool PacketParser::Initialize() {
    std::lock_guard<std::mutex> lifecycleLock(g_parserLifecycleMutex);
    // zlib 已静态链接进 exe（third_party/zlib），不再内存加载 zlib1.dll。

    // 加载HTTP数据
    LoadHttpData();

    return true;
}

void PacketParser::Cleanup() {
    std::lock_guard<std::mutex> lifecycleLock(g_parserLifecycleMutex);
    g_recvBuffer.clear();
    BattleSession::Instance().Reset();
}

bool PacketParser::UncompressBody(const std::vector<uint8_t>& compressed, std::vector<uint8_t>& decompressed) {
    decompressed.clear();
    
    if (compressed.empty()) return false;
    
    // 安全检查：压缩数据大小限制（最大10MB）
    if (compressed.size() > (10 * 1024 * 1024)) return false;
    
    // 尝试多次解压，逐步增加缓冲区大小
    unsigned long destLen = static_cast<unsigned long>(compressed.size() * 4);
    const unsigned long maxDestLen = static_cast<unsigned long>(compressed.size() * 100); // 最大100倍扩展
    
    // 额外安全检查：防止整数溢出
    if (destLen > (50 * 1024 * 1024)) { // 最大解压后50MB
        return false;
    }
    
    int res = -5; // Z_BUF_ERROR
    
    while (destLen <= maxDestLen) {
        decompressed.resize(destLen);
        res = uncompress(decompressed.data(), &destLen, compressed.data(), (unsigned long)compressed.size());
        
        if (res == 0) { // Z_OK
            decompressed.resize(destLen);
            return true;
        }
        
        if (res != -5) { // 不是缓冲区不足错误，直接退出
            break;
        }
        
        // 缓冲区不足，增加大小重试
        unsigned long newDestLen = destLen * 2;
        
        // 检查是否会溢出或超过最大限制
        if (newDestLen < destLen || newDestLen > maxDestLen) {
            break;
        }
        
        destLen = newDestLen;
    }
    
    decompressed.clear();
    return false;
}

bool PacketParser::ParsePackets(const uint8_t* data, size_t size,
                                std::vector<GamePacket>& outPackets,
                                bool* canRewriteInput) {
    outPackets.clear();
    if (canRewriteInput) {
        *canRewriteInput = false;
    }
    if (!data || size == 0 || size > kMaxReceiveBufferBytes) {
        return false;
    }

    struct RawRecvPacket {
        uint16_t magic = 0;
        uint16_t length = 0;
        uint32_t opcode = 0;
        uint32_t params = 0;
        std::vector<uint8_t> rawBody;
    };

    std::vector<RawRecvPacket> rawPackets;
    bool foundAny = false;
    bool hadPendingReceiveBytes = false;
    bool rewritable = false;

    // 生命周期锁只保护 g_recvBuffer 的拼接/切片，zlib 解压放到锁外：
    // Cleanup 不必再等一次大包解压完成。
    {
        std::lock_guard<std::mutex> lifecycleLock(g_parserLifecycleMutex);

        hadPendingReceiveBytes = !g_recvBuffer.empty();

        if (g_recvBuffer.size() + size > kMaxReceiveBufferBytes) {
            std::vector<uint8_t>().swap(g_recvBuffer);
        }
        const size_t newSize = g_recvBuffer.size() + size;
        if (g_recvBuffer.capacity() < newSize) {
            g_recvBuffer.reserve((std::max)(newSize, g_recvBuffer.capacity() * 2));
        }
        g_recvBuffer.insert(g_recvBuffer.end(), data, data + size);

        if (g_recvBuffer.size() >= PacketProtocol::HEADER_SIZE) {
            size_t readOffset = 0;
            const size_t dataSize = g_recvBuffer.size();

            while (readOffset + PacketProtocol::HEADER_SIZE <= dataSize) {
                const uint16_t magic = static_cast<uint16_t>(g_recvBuffer[readOffset]) |
                                       (static_cast<uint16_t>(g_recvBuffer[readOffset + 1]) << 8);
                if (magic != PacketProtocol::MAGIC_NORMAL && magic != PacketProtocol::MAGIC_COMPRESSED) {
                    // 丢弃本批，旧游标不可再用于已经清空的缓冲区。
                    g_recvBuffer.clear();
                    return false;
                }

                const uint16_t bodyLength = static_cast<uint16_t>(g_recvBuffer[readOffset + 2]) |
                                            (static_cast<uint16_t>(g_recvBuffer[readOffset + 3]) << 8);
                const size_t packetSize = PacketProtocol::HEADER_SIZE + bodyLength;
                if (readOffset + packetSize > dataSize) {
                    break;
                }

                RawRecvPacket raw;
                raw.magic = magic;
                raw.opcode = static_cast<uint32_t>(g_recvBuffer[readOffset + 4]) |
                             (static_cast<uint32_t>(g_recvBuffer[readOffset + 5]) << 8) |
                             (static_cast<uint32_t>(g_recvBuffer[readOffset + 6]) << 16) |
                             (static_cast<uint32_t>(g_recvBuffer[readOffset + 7]) << 24);
                raw.params = static_cast<uint32_t>(g_recvBuffer[readOffset + 8]) |
                             (static_cast<uint32_t>(g_recvBuffer[readOffset + 9]) << 8) |
                             (static_cast<uint32_t>(g_recvBuffer[readOffset + 10]) << 16) |
                             (static_cast<uint32_t>(g_recvBuffer[readOffset + 11]) << 24);
                const size_t bodyStart = readOffset + PacketProtocol::HEADER_SIZE;
                const size_t bodyEnd = bodyStart + bodyLength;
                raw.rawBody.assign(g_recvBuffer.begin() + bodyStart,
                                   g_recvBuffer.begin() + bodyEnd);
                rawPackets.push_back(std::move(raw));
                foundAny = true;
                readOffset += packetSize;
            }

            if (readOffset > 0) {
                g_recvBuffer.erase(g_recvBuffer.begin(), g_recvBuffer.begin() + readOffset);
            }
        }

        rewritable = !hadPendingReceiveBytes && foundAny && g_recvBuffer.empty();
    }

    outPackets.reserve(rawPackets.size());
    for (auto& raw : rawPackets) {
        GamePacket packet;
        packet.magic = raw.magic;
        packet.opcode = raw.opcode;
        packet.params = raw.params;
        packet.rawBody = std::move(raw.rawBody);
        packet.body = packet.rawBody;

        if (packet.magic == PacketProtocol::MAGIC_COMPRESSED) {
            std::vector<uint8_t> decompressed;
            if (UncompressBody(packet.body, decompressed)) {
                packet.body = std::move(decompressed);
            }
        }
        outPackets.push_back(std::move(packet));
    }

    if (canRewriteInput) {
        *canRewriteInput = rewritable;
    }
    return foundAny;
}

void PacketParser::SendToUI(const std::wstring& type, const std::wstring& data) {
    if (!AppHost::GetMainWindow()) return;

    // Build JS call: window.addBattleData('type', 'data')
    // 使用 EscapeJsonString 转义字符串，防止特殊字符导致 JavaScript 语法错误
    std::wstring jsCode = L"if(window.addBattleData) { window.addBattleData('" + 
                          UIBridge::EscapeJsonString(type) + L"', '" + 
                          UIBridge::EscapeJsonString(data) + L"'); }";

    UIBridge::Instance().ExecuteJS(jsCode);
}

void PacketParser::SendBossListToUI() {
    // 快照：g_bossList 由数据加载线程重建，这里在 WebView2 回调线程上读，
    // 无锁直接迭代与重分配并发就是读已释放的堆块。
    std::vector<BossInfo> bossSnapshot;
    {
        std::lock_guard<std::mutex> lock(g_dataMapsMutex);
        bossSnapshot = g_bossList;
    }

    if (bossSnapshot.empty()) return;
    
    if (!AppHost::GetMainWindow()) return;
    
    std::wstring json = L"[";
    for (size_t i = 0; i < bossSnapshot.size(); i++) {
        if (i > 0) json += L",";
        json += L"{\"id\":" + std::to_wstring(bossSnapshot[i].id) +
                L",\"name\":\"" + UIBridge::EscapeJsonString(bossSnapshot[i].name) + L"\"}";
    }
    json += L"]";
    
    std::wstring script = L"if(window.initBossList) { window.initBossList(" + json + L"); }";
    UIBridge::Instance().ExecuteJS(script);
}

static bool g_httpDataLoaded = false;

static void LoadHttpData() {
    if (g_httpDataLoaded) return;

    // 加载失败保留现有表；仅完整归档才进入解析。
    std::vector<uint8_t> zipbuf;
    if (!HttpGet(L"https://enter.wanwan4399.com/bin-debug/data/data", zipbuf)) {
        OutputDebugStringW(L"Reference tables unavailable; keeping current data.\n");
        return;
    }

    if (zipbuf.size() < 4 || zipbuf[0] != 'P' || zipbuf[1] != 'K') {
        OutputDebugStringW(L"Invalid reference archive; keeping current data.\n");
        return;
    }

    std::vector<uint8_t> entry;

    // 解析sprite.xml
    entry.clear();
    if (ExtractZipEntry(zipbuf, "sprite.xml", entry)) {
        ParseSpriteXml(NormalizeXmlUtf8(entry));
    }

    // 解析skill.xml
    entry.clear();
    if (ExtractZipEntry(zipbuf, "skill.xml", entry)) {
        ParseSkillXml(NormalizeXmlUtf8(entry));
    }

    // 解析tool.xml
    entry.clear();
    if (ExtractZipEntry(zipbuf, "tool.xml", entry)) {
        ParseToolXml(NormalizeXmlUtf8(entry));
    }

    // 解析monsternature.xml
    entry.clear();
    bool natureOk = ExtractZipEntry(zipbuf, "monsternature.xml", entry);
    if (natureOk) {
        ParseMonsterNatureXml(NormalizeXmlUtf8(entry));
    } else {
        ParseMonsterNatureXml("");
    }
    
    // 解析bufInfo.xml (Buff 信息) - 如果之前本地加载失败，再尝试从 ZIP 加载
    {
        bool needLoad = false;
        {
            std::lock_guard<std::mutex> lock(g_dataMapsMutex);
            needLoad = g_bufNames.empty();
        }
        if (needLoad) {
            entry.clear();
            if (ExtractZipEntry(zipbuf, "bufInfo.xml", entry)) {
                ParseBufInfoXml(NormalizeXmlUtf8(entry));
            }
        }
    }

    // 解析map.xml (地图信息)
    entry.clear();
    if (ExtractZipEntry(zipbuf, "map.xml", entry)) {
        ParseMapXml(NormalizeXmlUtf8(entry));
    }
    
    g_httpDataLoaded = true;
    // BOSS列表会在WebView2页面加载完成后由demo.cpp调用SendBossListToUI发送
}

std::wstring GetMapName(int mapId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    auto it = g_mapNames.find(mapId);
    if (it != g_mapNames.end()) {
        return it->second;
    }
    return L"";
}
int GetSkillPower(int skillId, int fallbackPower) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_skillPowers.find(skillId);
    return it != g_skillPowers.end() ? it->second : fallbackPower;
}

int GetSkillRange(int skillId, int fallbackRange) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_skillRanges.find(skillId);
    return it != g_skillRanges.end() ? it->second : fallbackRange;
}

std::wstring GetPetName(int petId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_petNames.find(petId);
    return it != g_petNames.end() ? it->second : std::wstring();
}

std::wstring GetSkillName(int skillId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_skillNames.find(skillId);
    return it != g_skillNames.end() ? it->second : std::wstring();
}

std::wstring GetElemName(int elemId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_elemNames.find(elemId);
    return it != g_elemNames.end() ? it->second : std::wstring();
}

std::wstring GetGeniusName(int geniusId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_geniusNames.find(geniusId);
    return it != g_geniusNames.end() ? it->second : std::wstring();
}

int GetPetElem(int petId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_petElems.find(petId);
    return it != g_petElems.end() ? it->second : 0;
}

namespace BattlePacket {
bool LookupBufName(int bufId, std::wstring& name) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_bufNames.find(bufId);
    if (it == g_bufNames.end()) return false;
    name = it->second;
    return true;
}

std::wstring LookupBufDescription(int bufId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_bufDescs.find(bufId);
    return it != g_bufDescs.end() ? it->second : std::wstring();
}

std::wstring LookupToolName(int toolId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_toolNames.find(toolId);
    return it != g_toolNames.end() ? it->second : std::wstring();
}

std::wstring LookupSkillLabel(int32_t skillId) {
    std::lock_guard<std::mutex> lock(g_dataMapsMutex);
    const auto it = g_skillNames.find(skillId);
    return it != g_skillNames.end() ? it->second : (std::wstring(L"技能") + std::to_wstring(skillId));
}
}  // namespace BattlePacket


void PacketParser::ProcessLingyuPacket(const GamePacket& packet) {
    if (packet.opcode != Opcode::LINGYU_LIST) return;

    size_t offset = 0;
    ByteReader reader(packet.body, offset);
    const uint8_t* data = packet.body.data();
    size_t size = packet.body.size();

    if (offset + 4 > size) return;
    int32_t backFlag = reader.I32();

    std::vector<LingyuItem> allItems;
    auto mapping = std::unordered_map<int, std::wstring>{
        {25, L"体力"}, {21, L"攻击"}, {22, L"防御"}, {23, L"法术"}, {24, L"抗性"}, {26, L"速度"}, {11, L"威力"}, {12, L"PP"}
    };

    auto readList = [&](size_t& off) {
        ByteReader offReader(data, size, off);
        if (off + 4 > size) return;
        int32_t count = offReader.I32();
        for (int i = 0; i < count; i++) {
            if (off + 12 > size) break;
            LingyuItem item;
            item.symmId = offReader.I32();
            {
                std::lock_guard<std::mutex> lock(g_dataMapsMutex);
                auto it = g_toolNames.find(item.symmId);
                std::wstring name = (it != g_toolNames.end()) ? it->second : L"未知灵玉";
                // Shorten name: e.g., "1级属性灵玉" -> "1级灵玉"
                size_t attrPos = name.find(L"属性");
                if (attrPos != std::wstring::npos) {
                    name.erase(attrPos, 2);
                }
                item.symmName = name;
            }
            item.symmIndex = offReader.I32();
            item.symmFlag = offReader.I32();

            if (off + 2 > size) break;
            uint16_t nameLen = offReader.U16();
            if (off + nameLen > size) break;
            std::string nameUtf8((const char*)(data + off), nameLen);
            item.petName = Utf8ToWide(nameUtf8);
            off += nameLen;

            if (off + 4 > size) break;
            item.symmType = offReader.I32();

            if (off + 4 > size) break;
            int32_t nativeLen = offReader.I32();
            for (int j = 0; j < nativeLen; j++) {
                if (off + 8 > size) break;
                LingyuAttribute attr;
                attr.nativeEnum = offReader.I32();
                attr.nativeValue = offReader.I32();
                auto it = mapping.find(attr.nativeEnum);
                attr.nativeName = (it != mapping.end()) ? it->second : L"未知";
                item.nativeList.push_back(attr);
            }
            allItems.push_back(item);
        }
    };

    if (backFlag == 1) {
        readList(offset);
        readList(offset);
    } else if (backFlag == 2 || backFlag == 3) {
        readList(offset);
    }

    // Convert to JSON and send to UI
    std::wstring jsData = L"{\"backFlag\":" + std::to_wstring(backFlag) + L",\"items\":[";
    for (size_t i = 0; i < allItems.size(); i++) {
        const auto& item = allItems[i];
        jsData += L"{\"symmId\":" + std::to_wstring(item.symmId) +
                  L",\"symmName\":\"" + UIBridge::EscapeJsonString(item.symmName) + L"\"" +
                  L",\"symmIndex\":" + std::to_wstring(item.symmIndex) +
                  L",\"symmFlag\":" + std::to_wstring(item.symmFlag) +
                  L",\"petName\":\"" + UIBridge::EscapeJsonString(item.petName) + L"\"" +
                  L",\"symmType\":" + std::to_wstring(item.symmType) +
                  L",\"nativeList\":[";
        for (size_t j = 0; j < item.nativeList.size(); j++) {
            const auto& attr = item.nativeList[j];
            jsData += L"{\"nativeEnum\":" + std::to_wstring(attr.nativeEnum) +
                      L",\"nativeValue\":" + std::to_wstring(attr.nativeValue) +
                      L",\"nativeName\":\"" + UIBridge::EscapeJsonString(attr.nativeName) + L"\"}";
            if (j < item.nativeList.size() - 1) jsData += L",";
        }
        jsData += L"]}";
        if (i < allItems.size() - 1) jsData += L",";
    }
    jsData += L"]}";

    std::wstring jsCode = L"if(window.updateLingyuUI) { window.updateLingyuUI(" + jsData + L"); }";
    UIBridge::Instance().ExecuteJS(jsCode);
}


void PacketParser::ProcessMonsterPacket(const GamePacket& packet) {
    if (packet.opcode != Opcode::MONSTER_LIST) return;

    size_t offset = 0;
    ByteReader reader(packet.body, offset);
    size_t size = packet.body.size();

    if (offset + 8 > size) return;
    
    int32_t sn = reader.I32();
    int32_t mcount = reader.I32();

    std::vector<MonsterItem> monsters;

    for (int j = 0; j < mcount && offset + 4 <= size; j++) {
        MonsterItem monster;
        
        monster.id = reader.I32();
        if (monster.id == 0) break;
        
        if (offset + 8 > size) break;
        monster.type_id = reader.I32();
        monster.iid = reader.I32();
        
        // 从名称表获取妖怪名称
        {
            std::lock_guard<std::mutex> lock(g_dataMapsMutex);
            auto it = g_petNames.find(monster.iid);
            monster.name = (it != g_petNames.end()) ? it->second : L"未知妖怪";
        }
        
        // 从映射表获取系别（AS3中系别来自monsterIntro.elem，即sprite.xml）
        {
            std::lock_guard<std::mutex> lock(g_dataMapsMutex);
            auto elemIt = g_petElems.find(monster.iid);
            if (elemIt != g_petElems.end()) {
                monster.type = elemIt->second;
                auto nameIt = g_elemNames.find(monster.type);
                monster.typeName = (nameIt != g_elemNames.end()) ? nameIt->second : L"未知";
            } else {
                monster.type = 0;
                monster.typeName = L"未知";
            }
        }
        
        if (offset + 72 > size) break;
        monster.isfirst = reader.I32();
        monster.level = reader.I32();
        monster.exp = reader.I32();
        reader.I32();  // type字段（封包中的type，忽略，使用sprite.xml中的elem）
        monster.forbitItem = reader.I32();
        monster.attack = reader.I32();
        monster.defence = reader.I32();
        monster.magic = reader.I32();
        monster.resistance = reader.I32();
        monster.strength = reader.I32();
        monster.hp = reader.I32();
        monster.speed = reader.I32();
        monster.mold = reader.I32();
        monster.state = reader.I32();
        monster.needExp = reader.I32();
        monster.timetxt = reader.I32();
        monster.sex = reader.I32();
        
        // 学习力
        if (offset + 24 > size) break;
        reader.I32(); // attackLearnValue
        reader.I32(); // defenceLearnValue
        reader.I32(); // magicLearnValue
        reader.I32(); // resistanceLearnValue
        reader.I32(); // hpLearnValue
        reader.I32(); // speedLearnVale
        
        // 资质原始值（0-31范围）
        if (offset + 24 > size) break;
        int32_t attackGeniusValue = reader.I32();
        int32_t defenceGeniusValue = reader.I32();
        int32_t magicGeniusValue = reader.I32();
        int32_t resistanceGeniusValue = reader.I32();
        int32_t hpGeniusValue = reader.I32();
        int32_t speedGeniusValue = reader.I32();
        
        // 资质等级计算函数（根据SpiritGenius.cheakGenius）
        auto checkGenius = [](int32_t value) -> int {
            if (value >= 0 && value <= 5) return 2;
            if (value >= 6 && value <= 11) return 3;
            if (value >= 12 && value <= 17) return 4;
            if (value >= 18 && value <= 26) return 5;
            if (value >= 27 && value <= 31) return 6;
            return 1;  // 默认/异常值
        };
        
        // 计算各项资质等级
        int attackGenius = checkGenius(attackGeniusValue);
        int defenceGenius = checkGenius(defenceGeniusValue);
        int magicGenius = checkGenius(magicGeniusValue);
        int resistanceGenius = checkGenius(resistanceGeniusValue);
        int hpGenius = checkGenius(hpGeniusValue);
        int speedGenius = checkGenius(speedGeniusValue);
        
        // 总资质计算（根据SpiritGenius.countGeniusType）
        int totalScore = attackGenius + defenceGenius + magicGenius + resistanceGenius + hpGenius + speedGenius - 6;
        monster.geniusType = 0;
        if (totalScore >= 5 && totalScore <= 9) monster.geniusType = 1;
        else if (totalScore >= 10 && totalScore <= 14) monster.geniusType = 2;
        else if (totalScore >= 15 && totalScore <= 19) monster.geniusType = 3;
        else if (totalScore >= 20 && totalScore <= 24) monster.geniusType = 4;
        else if (totalScore >= 25 && totalScore <= 29) monster.geniusType = 5;
        else if (totalScore == 30) monster.geniusType = 6;
        
        // 获取资质名称
        {
            std::lock_guard<std::mutex> lock(g_dataMapsMutex);
            auto it = g_aptitudeNames.find(monster.geniusType);
            if (it != g_aptitudeNames.end()) {
                monster.aptitudeName = it->second;
            } else {
                monster.aptitudeName = L"未知资质";
            }
        }
        
        // 从mold获取性格名称（mold是性格索引，从g_geniusNames映射）
        {
            std::lock_guard<std::mutex> lock(g_dataMapsMutex);
            auto it = g_geniusNames.find(monster.mold);
            if (it != g_geniusNames.end()) {
                monster.geniusName = it->second;
            } else {
                monster.geniusName = L"未知";
            }
        }
        
        // 添加资质列表用于UI显示（包含原始值和等级）
        auto addGenius = [&](int32_t val, int32_t level, const std::wstring& name) {
            MonsterGenius g;
            g.name = name;
            g.value = val;
            g.level = level;
            monster.geniusList.push_back(g);
        };
        addGenius(attackGeniusValue, attackGenius, L"攻击");
        addGenius(defenceGeniusValue, defenceGenius, L"防御");
        addGenius(magicGeniusValue, magicGenius, L"法术");
        addGenius(resistanceGeniusValue, resistanceGenius, L"抗性");
        addGenius(hpGeniusValue, hpGenius, L"体力");
        addGenius(speedGeniusValue, speedGenius, L"速度");
        
        // aptitude 与 geniusType 保持一致（总资质等级）
        monster.aptitude = monster.geniusType;
        
        // 绝学
        if (offset + 12 > size) break;
        reader.I32(); // peerlessId
        reader.I32(); // peerlessStatus
        reader.I32(); // tempPeerlessNum
        
        // 技能数量
        if (offset + 4 > size) break;
        int32_t skillcount = reader.I32();
        
        // 读取技能列表
        for (int i = 0; i < skillcount && offset + 12 <= size; i++) {
            MonsterSkill skill;
            skill.id = reader.I32();
            int32_t skillPp = reader.I32();
            skill.maxPp = reader.I32();
            skill.pp = skillPp;
            {
                std::lock_guard<std::mutex> lock(g_dataMapsMutex);
                auto it = g_skillNames.find(skill.id);
                skill.name = (it != g_skillNames.end()) ? it->second : L"";
            }
            monster.skills.push_back(skill);
        }
        
        // 读取额外技能列表（以0结尾）
        int32_t tempskillid = 1;
        while (tempskillid != 0 && offset + 4 <= size) {
            tempskillid = reader.I32();
            // 跳过，不处理额外技能
        }
        
        // 不可用技能数量
        if (offset + 4 > size) break;
        (void)reader.I32();
        // 跳过不可用技能
        
        // 灵玉数量
        if (offset + 4 > size) break;
        int32_t symmLength = reader.I32();
        
        // 读取灵玉列表
        for (int z = 0; z < symmLength && offset + 12 <= size; z++) {
            MonsterSymm symm;
            symm.place = reader.I32();
            symm.id = reader.I32();
            symm.index = reader.I32();
            symm.name = L"";  // 灵玉名称需要另外查询
            monster.symmList.push_back(symm);
        }
        
        // 读取额外技能列表（以-1或0结尾）
        if (offset + 4 <= size) {
            tempskillid = reader.I32();
            while (tempskillid != -1 && tempskillid != 0 && offset + 4 <= size) {
                tempskillid = reader.I32();
            }
        }
        
        // 读取另一组额外技能列表（以-1或0结尾）
        if (offset + 4 <= size) {
            tempskillid = reader.I32();
            while (tempskillid != -1 && tempskillid != 0 && offset + 4 <= size) {
                tempskillid = reader.I32();
            }
        }
        
        monsters.push_back(monster);
    }

    if (mcount < 0 || monsters.size() != static_cast<size_t>(mcount) || !reader.ok()) {
        UIBridge::Instance().UpdateHelperText(L"妖怪背包刷新失败，保留上次数据");
        return;
    }

    // 保存妖怪数据到全局变量（用于副本跳层等功能）
    {
        // 三步一起换，读端拿到的要么是旧表要么是新表，不会是半张。
        std::lock_guard<std::mutex> lock(g_monsterDataMutex);
        g_monsterData.sn = sn;
        g_monsterData.count = mcount;
        g_monsterData.monsters = monsters;
    }

    // 通知副本跳层模块妖怪数据已收到（写线程=收包线程，读线程=跳层线程）
    BattleActivity::NotifyMonsterDataReceived();

    // 构建JSON并发送到UI
    std::wstring jsData = L"{\"sn\":" + std::to_wstring(sn) + L",\"count\":" + std::to_wstring(mcount) + L",\"monsters\":[";

    for (size_t i = 0; i < monsters.size(); i++) {
        const auto& m = monsters[i];
        jsData += L"{\"id\":" + std::to_wstring(m.id) +
                  L",\"iid\":" + std::to_wstring(m.iid) +
                  L",\"name\":\"" + UIBridge::EscapeJsonString(m.name) + L"\"" +
                  L",\"isfirst\":" + std::to_wstring(m.isfirst) +
                  L",\"level\":" + std::to_wstring(m.level) +
                  L",\"exp\":" + std::to_wstring(m.exp) +
                  L",\"needExp\":" + std::to_wstring(m.needExp) +
                  L",\"type\":" + std::to_wstring(m.type) +
                  L",\"typeName\":\"" + UIBridge::EscapeJsonString(m.typeName) + L"\"" +
                  L",\"attack\":" + std::to_wstring(m.attack) +
                  L",\"defence\":" + std::to_wstring(m.defence) +
                  L",\"magic\":" + std::to_wstring(m.magic) +
                  L",\"resistance\":" + std::to_wstring(m.resistance) +
                  L",\"hp\":" + std::to_wstring(m.hp) +
                  L",\"speed\":" + std::to_wstring(m.speed) +
                  L",\"mold\":" + std::to_wstring(m.mold) +
                  L",\"sex\":" + std::to_wstring(m.sex) +
                  L",\"geniusType\":" + std::to_wstring(m.geniusType) +
                  L",\"geniusName\":\"" + UIBridge::EscapeJsonString(m.geniusName) + L"\"" +
                  L",\"aptitude\":" + std::to_wstring(m.aptitude) +
                  L",\"aptitudeName\":\"" + UIBridge::EscapeJsonString(m.aptitudeName) + L"\"" +
                  L",\"geniusList\":[";
        
        for (size_t g = 0; g < m.geniusList.size(); g++) {
            jsData += L"{\"name\":\"" + UIBridge::EscapeJsonString(m.geniusList[g].name) + L"\",\"value\":" + std::to_wstring(m.geniusList[g].value) + L",\"level\":" + std::to_wstring(m.geniusList[g].level) + L"}";
            if (g < m.geniusList.size() - 1) jsData += L",";
        }
        
        jsData += L"],\"skills\":[";
        for (size_t s = 0; s < m.skills.size(); s++) {
            jsData += L"{\"id\":" + std::to_wstring(m.skills[s].id) +
                      L",\"name\":\"" + UIBridge::EscapeJsonString(m.skills[s].name) + L"\"" +
                      L",\"pp\":" + std::to_wstring(m.skills[s].pp) +
                      L",\"maxPp\":" + std::to_wstring(m.skills[s].maxPp) + L"}";
            if (s < m.skills.size() - 1) jsData += L",";
        }
        
        jsData += L"],\"symmList\":[";
        for (size_t z = 0; z < m.symmList.size(); z++) {
            jsData += L"{\"place\":" + std::to_wstring(m.symmList[z].place) +
                      L",\"id\":" + std::to_wstring(m.symmList[z].id) +
                      L",\"index\":" + std::to_wstring(m.symmList[z].index) + L"}";
            if (z < m.symmList.size() - 1) jsData += L",";
        }
        
        jsData += L"]}";
        if (i < monsters.size() - 1) jsData += L",";
    }
    
    jsData += L"]}";
    
    std::wstring jsCode = L"if(window.updateMonsterUI) { window.updateMonsterUI(" + jsData + L"); }";
    UIBridge::Instance().ExecuteJS(jsCode);
}

// ============================================================================
// zlib 函数导出实现
// ============================================================================

ZlibUncompressFunc GetZlibUncompress() {
    return &uncompress;
}
