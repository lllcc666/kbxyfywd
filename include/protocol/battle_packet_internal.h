#pragma once

#include "packet_types.h"

// Internal boundary: reference-table queries keep their original map lock in
// packet_parser.cpp; battle decoding and presentation do not expose the maps.
namespace BattlePacket {
namespace RoundCommand {
constexpr int32_t Attack = 0;
constexpr int32_t Switch = 1;
constexpr int32_t Item = 2;
constexpr int32_t Availability = 3;
constexpr int32_t Reserved = 4;
constexpr int32_t Restriction = 5;
}  // namespace RoundCommand

bool LookupBufName(int bufId, std::wstring& name);
std::wstring LookupBufDescription(int bufId);
std::wstring LookupToolName(int toolId);
std::wstring LookupSkillLabel(int32_t skillId);

std::wstring GetBufName(int bufId, int param1 = 0, int param2 = 0);
std::wstring GetBufTipString(int bufId, int param1, int param2);
std::wstring EntityLabel(const BattleEntity& pet);
std::wstring EntityLabelBySid(const BattleData& battle, int32_t sid);
int32_t ResolveBattleActiveIndex(const std::vector<BattleEntity>& team, int32_t index);
void SendJson(const wchar_t* type, const std::wstring& json);
void SendPrompt(const wchar_t* type, const std::wstring& prompt);
void PublishSnapshot();
void PublishStart(const BattleData& battle, int32_t params);
std::wstring BuildRoundPrompt(const BattleData& next, const BattleRoundData& round);
void PublishRound(const BattleRoundData& round, bool ppApplied, const std::wstring& roundPrompt);
}  // namespace BattlePacket
