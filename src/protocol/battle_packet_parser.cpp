#include "packet_parser.h"
#include "battle_packet_internal.h"
#include "battle_roster.h"
#include "battle_activity_hooks.h"
#include "bounded_reader.h"
#include "packet_io.h"

#include <mutex>
#include <utility>

namespace {
using namespace BattlePacket;

constexpr int32_t kMaxBattleSkills = 128;
constexpr int32_t kMaxChangeRoundSids = 128;
constexpr size_t kMaxBattleEntities = 256;
constexpr int32_t kMaxBattleEntries = 1024;
constexpr int32_t kBulkBuffSidLimit = 1000;
constexpr int32_t kDoublePpCostBufId = 76;
constexpr int32_t kCatchItemFlag = 64;
constexpr int kLevelFieldCount = 17;
constexpr size_t kLevelUniqueIdIndex = 0;
constexpr size_t kLevelSpiritIdIndex = 1;
constexpr size_t kLevelIndex = 10;
constexpr size_t kLevelMaxHpIndex = 11;
constexpr int kLearnPowerFieldCount = 7;
constexpr int kExperienceFieldCount = 8;
constexpr int kLevelExperienceFieldCount = 18;

// 战斗包解析的串行化锁。
// 每个战斗分支都是"取快照 → 改 → 写回"（BattleSession::Replace），中间会调用
// BattleActivity::SyncAutoBattle 等外部代码。如果两条线程同时处理两个战斗包，
// 后写回的那条会把另一条刚算出的血量/状态覆盖掉 —— 表现就是"偶尔掉血不生效"。
// 用 recursive_mutex：ProcessBattlePacket 内部会调用 ClearBattleState。
static std::recursive_mutex g_battleParseMutex;

static void ApplyBattleBufToPet(BattleEntity& pet, const BufData& sourceBuf) {
    BufData buf = sourceBuf;
    buf.name = GetBufName(buf.bufId, buf.param1, buf.param2);
    buf.tipString = GetBufTipString(buf.bufId, buf.param1, buf.param2);

    // Standalone type 4/5 are blood/recover events, not persistent Buff rows.
    // Types 3/6 are PP append events and are likewise kept in the round record.
    if (buf.addOrRemove == BufDataType::BUF_TYPE_3 ||
        buf.addOrRemove == BufDataType::BUF_TYPE_4 ||
        buf.addOrRemove == BufDataType::BUF_TYPE_5 ||
        buf.addOrRemove == BufDataType::BUF_TYPE_6) {
        return;
    }

    if (buf.addOrRemove == BufDataType::BUF_TYPE_0) {
        for (auto it = pet.bufArr.begin(); it != pet.bufArr.end(); ) {
            if (it->bufId == buf.bufId) {
                it = pet.bufArr.erase(it);
            } else {
                ++it;
            }
        }
        return;
    }

    bool replaced = false;
    for (auto& existing : pet.bufArr) {
        if (existing.bufId == buf.bufId) {
            // BATTLE_BUFS 这类同步包不带剩余回合数（round 恒为 0）。若直接整条替换，
            // 面板上本来显示“剩余 3 回合”的状态会被打回 0 并被 UI 隐藏回合数。
            // 只有在新的 round > 0 时才更新，否则沿用已有的。
            if (buf.round == 0) buf.round = existing.round;
            existing = buf;
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        pet.bufArr.push_back(buf);
    }

    // HP changes are authoritative only when the protocol carries the resulting HP
    // fields (for example BATTLE_ROUND). Do not derive HP from a Buff id/parameter.
}

static void RemoveBattleBufFromPet(BattleEntity& pet, int32_t bufId) {
    for (auto it = pet.bufArr.begin(); it != pet.bufArr.end(); ) {
        if (it->bufId == bufId) {
            it = pet.bufArr.erase(it);
        } else {
            ++it;
        }
    }
}

static bool BattlePetHasBuf(const BattleEntity& pet, int32_t bufId) {
    for (const auto& buf : pet.bufArr) {
        if (buf.bufId == bufId) return true;
    }
    return false;
}

static BattleEntity* FindBattleEntityBySidInTeam(std::vector<BattleEntity>& team, int32_t sid) {
    if (sid == 0) return nullptr;
    // 先找"正在场上"的那只（state == 1）。换宠会在名册里留下离场记录，若同一
    // sid 出现两次（换宠包没匹配到 uniqueid、被当成新妖怪追加到队尾），
    // 先撞到的那只可能是早已下场的旧槽位 —— 回合血量/PP 就全写到它身上，
    // 面板上在场的那只永远不动（“换宠之后被攻击不掉血、技能不减 PP”）。
    // AS3 battleRoundOpration 只拿本次出战的 playerRole/otherRole 比 sid，
    // 从不在整份名册里遍历，这里先按 state == 1 收敛，语义与之一致。
    for (auto& pet : team) {
        if (pet.sid == sid && pet.state == 1) return &pet;
    }
    for (auto& pet : team) {
        if (pet.sid == sid) return &pet;
    }
    return nullptr;
}


static bool BattleTeamHasSid(const std::vector<BattleEntity>& team, int32_t sid) {
    if (sid == 0) return false;
    for (const auto& pet : team) {
        if (pet.sid == sid) return true;
    }
    return false;
}
static bool BattlePetHasSkill(const BattleEntity& pet, int32_t skillId) {
    if (skillId <= 0) return false;
    for (const auto& skill : pet.skills) {
        if (static_cast<int32_t>(skill.id) == skillId) return true;
    }
    return false;
}

static bool BattleTeamHasSkill(const std::vector<BattleEntity>& team, int32_t skillId) {
    for (const auto& pet : team) {
        if (!pet.placeholder && BattlePetHasSkill(pet, skillId)) return true;
    }
    return false;
}

// 敌我两边的 sid 都可能从 1 开始，单靠 sid 会取到我方同号实体。
// 优先用当前出战索引判断阵营；两个阵营同号时这就是唯一可靠的线索。
static bool ResolveBattleSideByActiveSid(const BattleData& battle, int32_t sid, bool& isMySide) {
    if (sid == 0) return false;
    const bool myActive = battle.myActiveIndex >= 0 &&
        battle.myActiveIndex < static_cast<int32_t>(battle.myPets.size()) &&
        battle.myPets[static_cast<size_t>(battle.myActiveIndex)].sid == sid;
    const bool otherActive = battle.otherActiveIndex >= 0 &&
        battle.otherActiveIndex < static_cast<int32_t>(battle.otherPets.size()) &&
        battle.otherPets[static_cast<size_t>(battle.otherActiveIndex)].sid == sid;
    if (myActive != otherActive) {
        isMySide = myActive;
        return true;
    }
    return false;
}

/**
 * @brief 找到状态真正该挂在哪只妖怪身上
 * @details AS3 的判定非常简单（BaseInfoPanel.as:460-521 addBuf / 523-541 delBuf）：
 *          直接把 `defid` 和“我方当前出战那只的 sid”“敌方当前出战那只的 sid”比较。
 *          sid 在一场战斗内是全局唯一的，所以：
 *            1) 先按 sid 找，命中唯一一只就用它 —— 这是唯一权威路径；
 *            2) sid 一个都命中不了，才怀疑封包给的是配置 ID（uniqueId）；
 *            3) defId == 0 表示“施法者自己”，回落到 atkId。
 *          旧实现额外按“这是不是降低类状态”把阵营翻到对面，那是自创启发式：只要
 *          defId 明明已经指定了目标，翻转就会把状态挂到对面那只身上（面板表现为
 *          “自己的增益跑到敌人身上”）。这里去掉翻转，只在真有多只同时命中时才用
 *          “出战优先 / 施法方优先”挑一只。
 */
static BattleEntity* ResolveBufTargetEntity(BattleData& battle, const BufData& buf) {
    auto collect = [](std::vector<BattleEntity>& team, std::vector<BattleEntity*>& out,
                      int32_t key, bool byUnique) {
        if (key == 0) return;
        for (auto& pet : team) {
            if (byUnique ? pet.uniqueId == key : pet.sid == key) out.push_back(&pet);
        }
    };

    auto pickOne = [](std::vector<BattleEntity*>& hits) -> BattleEntity* {
        if (hits.size() == 1) return hits.front();
        for (BattleEntity* pet : hits) {
            if (pet->state == 1) return pet;
        }
        return hits.empty() ? nullptr : hits.front();
    };

    auto lookup = [&](int32_t key, bool byUnique) -> BattleEntity* {
        std::vector<BattleEntity*> hits;
        collect(battle.myPets, hits, key, byUnique);
        collect(battle.otherPets, hits, key, byUnique);
        return pickOne(hits);
    };

    // 1) sid（权威路径）
    if (BattleEntity* pet = lookup(buf.defId, false)) return pet;
    // 2) 封包偶尔给配置 ID
    if (BattleEntity* pet = lookup(buf.defId, true)) return pet;
    // 3) defId 为 0 = 施法者自己（武甲这类自加状态）
    if (buf.defId == 0 && buf.atkId != 0) {
        if (BattleEntity* pet = lookup(buf.atkId, false)) return pet;
    }
    return nullptr;
}

static void ApplyBattleBufToBattle(BattleData& battle, int32_t sid, const BufData& bufData) {
    BufData buf = bufData;
    buf.defId = sid;
    if (BattleEntity* pet = ResolveBufTargetEntity(battle, buf)) {
        ApplyBattleBufToPet(*pet, buf);
    }
}

static void RemoveBattleBufFromBattle(BattleData& battle, int32_t sid, int32_t bufId) {
    // 对齐 AS3 BaseInfoPanel.delBuf(523-541)：它用**两个独立的 if** 比较
    // `playerinfo.sid == defId` 与 `otherinfo.sid == defId`，命中哪边就删哪边。
    // sid 是全局唯一键，正常只会命中一只；旧实现先"二选一"再删，一旦两边都有
    // 同号实体就会漏删（状态永远挂在面板上不掉）。
    bool removed = false;
    if (sid != 0) {
        if (BattleEntity* mine = FindBattleEntityBySidInTeam(battle.myPets, sid)) {
            RemoveBattleBufFromPet(*mine, bufId);
            removed = true;
        }
        if (BattleEntity* theirs = FindBattleEntityBySidInTeam(battle.otherPets, sid)) {
            RemoveBattleBufFromPet(*theirs, bufId);
            removed = true;
        }
    }
    if (removed) return;

    // sid 对不上：可能给的是配置 ID，或者 defId==0（施法者自己）。
    BufData probe;
    probe.defId = sid;
    probe.bufId = bufId;
    if (BattleEntity* target = ResolveBufTargetEntity(battle, probe)) {
        RemoveBattleBufFromPet(*target, bufId);
    }
}

static void AdjustBattleEntityHp(BattleEntity* pet, int32_t delta) {
    if (!pet) return;
    const int64_t nextHp = static_cast<int64_t>(pet->hp) + delta;
    if (nextHp < 0) pet->hp = 0;
    else if (nextHp > pet->maxHp) pet->hp = pet->maxHp;
    else pet->hp = static_cast<int32_t>(nextHp);
}

// 状态/伤害包的 defId 是目标 sid，atkId 是施法者。敌我 sid 重号时不能
// 直接 FindBattleEntityBySid 取第一个：先按当前出战索引判断施法方，再按
// “伤害打对面 / 治疗给自己”的规则取目标阵营。
static BattleEntity* ResolveBattleEffectTarget(BattleData& battle, int32_t defId,
                                                int32_t atkId, bool selfTarget) {
    if (defId == 0) defId = atkId;
    if (defId == 0) return nullptr;
    BattleEntity* my = FindBattleEntityBySidInTeam(battle.myPets, defId);
    BattleEntity* other = FindBattleEntityBySidInTeam(battle.otherPets, defId);
    if (!my && !other) return nullptr;
    if (my && !other) return my;
    if (other && !my) return other;

    bool atkIsMy = false;
    const bool known = ResolveBattleSideByActiveSid(battle, atkId, atkIsMy);
    // defId == atkId 是反伤/自伤类状态，目标必然和施法者同侧。
    if (defId == atkId) return known ? (atkIsMy ? my : other) : my;
    const bool wantMy = known ? (selfTarget ? atkIsMy : !atkIsMy) : true;
    return wantMy ? my : other;
}

static void ApplyBattleBuffBloodEffect(BattleData& battle, const BufData& buf) {
    switch (buf.bufId) {
        case 2: case 9: case 17: case 24: case 29: case 33: case 34: case 59: case 95: case 104: case 113: {
            BattleEntity* target = ResolveBattleEffectTarget(battle, buf.defId, buf.atkId, false);
            AdjustBattleEntityHp(target, -buf.param1);
            if (buf.bufId == 33 && buf.param2 != 0) {
                const BattleEntity* activeMy = battle.myActiveIndex >= 0 && battle.myActiveIndex < static_cast<int32_t>(battle.myPets.size()) ? &battle.myPets[battle.myActiveIndex] : nullptr;
                const BattleEntity* activeOther = battle.otherActiveIndex >= 0 && battle.otherActiveIndex < static_cast<int32_t>(battle.otherPets.size()) ? &battle.otherPets[battle.otherActiveIndex] : nullptr;
                if (activeMy && activeOther) {
                    BattleEntity* reboundTarget = target == activeMy ? &battle.otherPets[battle.otherActiveIndex] : &battle.myPets[battle.myActiveIndex];
                    AdjustBattleEntityHp(reboundTarget, buf.param2);
                }
            }
            break;
        }
        case 36: case 37: case 45: case 46: case 62: case 103: case 9999:
            AdjustBattleEntityHp(ResolveBattleEffectTarget(battle, buf.defId, buf.atkId, true), buf.param1);
            break;
        default:
            break;
    }
}
static void ApplyBattlePpDelta(BattleData& battle, int32_t sid, int32_t atkId,
                               int32_t delta, bool selfTarget) {
    BattleEntity* pet = ResolveBattleEffectTarget(battle, sid, atkId, selfTarget);
    if (!pet) return;
    // 对齐 AS3 handlePPChange(1627-1659)：整只妖怪的**所有技能**一起加减，
    // 结果夹到 [0, maxtime]。maxPp 未知（<=0）时不能当成上限 0 去夹，
    // 否则一次 type3 事件就会把全部技能 PP 清零。
    for (auto& skill : pet->skills) {
        int64_t nextPp = static_cast<int64_t>(skill.pp) + delta;
        if (nextPp < 0) nextPp = 0;
        if (skill.maxPp > 0 && nextPp > skill.maxPp) nextPp = skill.maxPp;
        skill.pp = static_cast<int32_t>(nextPp);
        skill.time = skill.pp;
    }
}
static void ApplyBattleSkillPpDelta(BattleData& battle, int32_t sid, int32_t atkId,
                                   int32_t skillId, int32_t delta) {
    BattleEntity* pet = ResolveBattleEffectTarget(battle, sid, atkId, false);
    if (!pet) return;
    for (auto& skill : pet->skills) {
        if (static_cast<int32_t>(skill.id) != skillId) continue;
        int64_t nextPp = static_cast<int64_t>(skill.pp) + delta;
        if (nextPp < 0) nextPp = 0;
        if (skill.maxPp > 0 && nextPp > skill.maxPp) nextPp = skill.maxPp;
        skill.pp = static_cast<int32_t>(nextPp);
        skill.time = skill.pp;
        return;
    }
}
/**
 * @brief 扣除出手方所用技能的 PP
 * @details AS3 BattleView.deductSkillPP(1925-1939) 的全部语义只有三步：
 *            `if (skillid == skillId && time > 0) { --time;
 *              if (hasDoubleCost && time > 0) --time; break; }`
 *          要点：
 *            1) **time > 0 才扣**（已经是 0 的技能不会被扣成负数，也不会“扣到别的技能上”）；
 *            2) 76 号状态（PP 消耗翻倍）的第二次扣减要再判一次 time > 0；
 *            3) 命中即 break —— 只扣一个技能，不继续找同 id 的后续项。
 *          旧实现没有 time > 0 前置，会把 0 PP 的技能压成负数;同时用 sid 在双方
 *          队伍里"二选一"，同号时会扣到对面那只身上（表现就是"打了半天 PP 一点没变"）。
 */
static bool DecreaseBattleSkillPp(BattleData& battle, int32_t sid, int32_t skillId, bool mySideHint) {
    if (skillId <= 0 || sid == 0) return false;
    BattleEntity* myPet = FindBattleEntityBySidInTeam(battle.myPets, sid);
    BattleEntity* otherPet = FindBattleEntityBySidInTeam(battle.otherPets, sid);
    BattleEntity* pet = nullptr;
    if (myPet != nullptr && otherPet != nullptr) {
        pet = mySideHint ? myPet : otherPet;
    } else {
        pet = myPet != nullptr ? myPet : otherPet;
    }
    if (pet == nullptr) return false;

    const bool doubleCost = BattlePetHasBuf(*pet, kDoublePpCostBufId);
    for (auto& skill : pet->skills) {
        if (static_cast<int32_t>(skill.id) != skillId) continue;
        if (skill.time <= 0) return false;  // AS3: time > 0 才扣
        --skill.time;
        if (doubleCost && skill.time > 0) --skill.time;
        if (skill.time < 0) skill.time = 0;
        if (skill.maxPp > 0 && skill.time > skill.maxPp) skill.time = skill.maxPp;
        skill.pp = skill.time;  // pp 是 UI 展示镜像，必须跟 time 保持一致
        return true;
    }
    return false;
}
static bool ReadBattleEntityAfterState(BoundedReader& reader, int32_t rawState, BattleEntity& pet) {
    pet.rawState = rawState;
    if (!reader.ReadI32(pet.sid) ||
        !reader.ReadI32(pet.groupType) ||
        !reader.ReadI32(pet.hp) ||
        !reader.ReadI32(pet.maxHp) ||
        !reader.ReadI32(pet.level) ||
        !reader.ReadI32(pet.elem) ||
        !reader.ReadI32(pet.spiritId) ||
        !reader.ReadI32(pet.uniqueId) ||
        !reader.ReadI32(pet.userId) ||
        !reader.ReadI32(pet.skillNum)) {
        return false;
    }

    if (pet.skillNum < 0 || pet.skillNum > kMaxBattleSkills) return false;
    pet.state = (pet.rawState == 2) ? 1 : pet.rawState;
    pet.skills.clear();
    pet.skills.reserve(static_cast<size_t>(pet.skillNum));
    for (int32_t i = 0; i < pet.skillNum; ++i) {
        BattleSkill skill;
        if (!reader.ReadU32(skill.id) ||
            !reader.ReadI32(skill.time) ||
            !reader.ReadI32(skill.maxTime)) {
            return false;
        }
        skill.pp = skill.time;
        skill.maxPp = skill.maxTime;
        skill.name = GetSkillName(static_cast<int>(skill.id));
        pet.skills.push_back(std::move(skill));
    }

    pet.name = GetPetName(pet.spiritId);
    return true;
}

// side: 1=我方, -1=敌方, 0=未知。sid 重号时必须带阵营，否则会把伤害
// 写到对面同号妖怪身上（面板表现为一方永远满血、另一方双倍掉血）。
void SetHpBySid(BattleData& battle, int32_t sid, int32_t hp, int side) {
    BattleEntity* my = FindBattleEntityBySidInTeam(battle.myPets, sid);
    BattleEntity* other = FindBattleEntityBySidInTeam(battle.otherPets, sid);
    BattleEntity* pet = nullptr;
    if (side > 0) pet = my ? my : other;
    else if (side < 0) pet = other ? other : my;
    else pet = my ? my : other;
    if (!pet) return;
    // 服务端给的是"结算后的血量"，理论上已经合法；这里仍夹到 [0, maxHp]，
    // 避免异常包把 hp 写成负数/超过上限后 UI 进度条算出怪比例。
    if (pet->maxHp > 0 && hp > pet->maxHp) hp = pet->maxHp;
    if (hp < 0) hp = 0;
    pet->hp = hp;
}

BattleData AppendStartEntity(BattleData candidate, const BattleEntity& entity) {
    if (entity.state == 1) {
        if (entity.mySpirit) {
            candidate.myActiveIndex = static_cast<int32_t>(candidate.myPets.size());
        } else {
            candidate.otherActiveIndex = static_cast<int32_t>(candidate.otherPets.size());
        }
    }
    if (entity.mySpirit) candidate.myPets.push_back(entity);
    else candidate.otherPets.push_back(entity);
    return candidate;
}

BattleData AppendStartPlaceholders(BattleData candidate, const BattleEntity& entity) {
    if (!entity.hasMNum || entity.mNum <= 1) return candidate;
    std::vector<BattleEntity>& team = entity.mySpirit ? candidate.myPets : candidate.otherPets;
    // mNum 来自封包，属不可信输入。旧实现越界时直接返回空的 BattleData{}，
    // 调用方又用 `myPets.empty() && otherPets.empty()` 判失败 —— 但返回空
    // 值的语义是"整场名册丢弃"，等于一个异常 mNum 就把整场战斗抹掉了。
    // 这里改为**截断**：只补到容量上限为止，已解析的名册保持不变。
    const size_t remaining = team.size() < kMaxBattleEntities ? kMaxBattleEntities - team.size() : 0;
    int64_t placeholderCount = entity.mNum - 1;
    if (placeholderCount > kMaxBattleEntries) placeholderCount = kMaxBattleEntries;
    if (placeholderCount > static_cast<int64_t>(remaining)) {
        placeholderCount = static_cast<int64_t>(remaining);
    }
    for (int64_t i = 0; i < placeholderCount; ++i) {
        BattleEntity placeholder;
        placeholder.placeholder = true;
        placeholder.mySpirit = entity.mySpirit;
        placeholder.groupType = entity.groupType;
        team.push_back(std::move(placeholder));
    }
    return candidate;
}

// BoundedReader copies rebind their own cursor; preserve the by-value roster walk.
bool DecodeStartEntities(BoundedReader reader, int32_t state, BattleData battle,
                         int32_t localUserId, BattleData& parsedBattle) {
    if (state == -1) {
        int32_t escape = 0;
        if (!reader.ReadI32(escape) || reader.Remaining() != 0) return false;
        battle.escape = escape;
        parsedBattle = std::move(battle);
        return true;
    }
    if (battle.myPets.size() + battle.otherPets.size() >= kMaxBattleEntities) return false;

    BattleEntity pet;
    if (!ReadBattleEntityAfterState(reader, state, pet)) return false;
    const bool isMy = localUserId > 0 ? pet.userId == localUserId : pet.groupType == 1;
    pet.mySpirit = isMy;


    BattleData base = std::move(battle);

    const bool normalMNum = !isMy && pet.rawState == 2;
    BattleData candidate;
    if (normalMNum) {
        if (!reader.ReadI32(pet.mNum) || pet.mNum < 0 || pet.mNum > kMaxBattleEntries) return false;
        pet.hasMNum = true;
        candidate = AppendStartPlaceholders(AppendStartEntity(std::move(base), pet), pet);
        if (candidate.myPets.empty() && candidate.otherPets.empty()) return false;
    } else {
        candidate = AppendStartEntity(std::move(base), pet);
    }
    int32_t nextState = 0;
    if (!reader.ReadI32(nextState)) return false;
    return DecodeStartEntities(reader, nextState, std::move(candidate), localUserId, parsedBattle);
}

bool DecodeStart(const GamePacket& packet, int32_t params, int32_t localUserId, BattleData& parsedBattle) {
    BoundedReader reader(packet.body.data(), packet.body.size());
    int32_t firstState = 0;
    if (!reader.ReadI32(firstState)) return false;
    BattleData initial;
    initial.battleType = params;
    initial.active = true;
    return DecodeStartEntities(reader, firstState, std::move(initial),
                               localUserId, parsedBattle);
}

void ProcessStart(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    // AS3 的 onBattleStartParse 只在 mParams >= 0 时解析并派发；负值是观战/重放
    // 控制包，不能当成“开场失败”清掉正在进行的战斗。
    if (params < 0) return;

    const int32_t localUserId = static_cast<int32_t>(g_userId.load());
    BattleData parsedBattle;
    if (!DecodeStart(packet, params, localUserId, parsedBattle)) {
        PacketParser::ClearBattleState(true);
        return;
    }
    // 开场包里带 state==1 的才是出战那只；一只都没标（某些活动战斗）时按
    // "首个非占位"归一，保证下游永远拿到合法索引而不是 -1。
    parsedBattle.myActiveIndex =
        ResolveBattleActiveIndex(parsedBattle.myPets, parsedBattle.myActiveIndex);
    parsedBattle.otherActiveIndex =
        ResolveBattleActiveIndex(parsedBattle.otherPets, parsedBattle.otherActiveIndex);

    BattleSession::Instance().Begin(std::move(parsedBattle));
    PublishSnapshot();

    const BattleData battle = PacketParser::GetCurrentBattleSnapshot();
    BattleActivity::SyncAutoBattle(battle, true);
    PublishStart(battle, params);
}

bool ResolveRoundAttackerSide(const BattleData& next, const BattleRoundData& round) {
    bool atkIsMySide = false;
    bool atkSideKnown = false;
    // 先用 sid 判阵营：sid 是服务端按妖怪配置编码出的战斗编号，
    // 正常一场里不会重号，比技能表可靠。技能表只作为最后兜底——
    // 双方可能都带同一个低级技能，先看技能会把敌方出手误判成我方，
    // 表现就是“敌方攻击扣我方血、我方攻击扣敌方血”。
    if (ResolveBattleSideByActiveSid(next, round.atkId, atkIsMySide)) {
        atkSideKnown = true;
    }
    if (!atkSideKnown) {
        const bool myHasSid = BattleTeamHasSid(next.myPets, round.atkId);
        const bool otherHasSid = BattleTeamHasSid(next.otherPets, round.atkId);
        if (myHasSid != otherHasSid) {
            atkIsMySide = myHasSid;
            atkSideKnown = true;
        }
    }
    if (!atkSideKnown) {
        // 只有 sid 在双方都出现（重号）时，才用技能归属消歧。
        const bool myActiveHasSkill =
            next.myActiveIndex >= 0 &&
            next.myActiveIndex < static_cast<int32_t>(next.myPets.size()) &&
            BattlePetHasSkill(next.myPets[static_cast<size_t>(next.myActiveIndex)], round.skillId);
        const bool otherActiveHasSkill =
            next.otherActiveIndex >= 0 &&
            next.otherActiveIndex < static_cast<int32_t>(next.otherPets.size()) &&
            BattlePetHasSkill(next.otherPets[static_cast<size_t>(next.otherActiveIndex)], round.skillId);
        if (myActiveHasSkill != otherActiveHasSkill) {
            atkIsMySide = myActiveHasSkill;
            atkSideKnown = true;
        }
    }
    if (!atkSideKnown) {
        const bool myTeamHasSkill = BattleTeamHasSkill(next.myPets, round.skillId);
        const bool otherTeamHasSkill = BattleTeamHasSkill(next.otherPets, round.skillId);
        if (myTeamHasSkill != otherTeamHasSkill) {
            atkIsMySide = myTeamHasSkill;
            atkSideKnown = true;
        }
    }
    if (!atkSideKnown) {
        atkIsMySide = next.myActiveIndex >= 0 &&
            next.myActiveIndex < static_cast<int32_t>(next.myPets.size()) &&
            next.myPets[static_cast<size_t>(next.myActiveIndex)].sid == round.atkId;
    }
    return atkIsMySide;
}

bool DecodeRoundAttack(BoundedReader& reader, BattleData& next, BattleRoundData& round, bool& ppApplied) {
    if (!reader.ReadI32(round.haveBattle)) return false;
    if (round.haveBattle == 1) {
        if (!reader.ReadI32(round.atkId) || !reader.ReadI32(round.skillId) ||
            !reader.ReadI32(round.defId) || !reader.ReadI32(round.miss)) return false;
        const bool atkIsMySide = ResolveRoundAttackerSide(next, round);
        if (round.miss == 0) {
            if (!reader.ReadI32(round.brust) || !reader.ReadI32(round.atkHp) ||
                !reader.ReadI32(round.defHp) || !reader.ReadI32(round.reboundHp)) return false;
            SetHpBySid(next, round.atkId, round.atkHp, atkIsMySide ? 1 : -1);
            SetHpBySid(next, round.defId, round.defHp,
                        round.defId == round.atkId ? (atkIsMySide ? 1 : -1) : (atkIsMySide ? -1 : 1));
        }
        ppApplied = DecreaseBattleSkillPp(next, round.atkId, round.skillId, atkIsMySide);
    }
    return true;
}

bool DecodeRoundBufs(BoundedReader& reader, BattleData& next, BattleRoundData& round) {
    int32_t haveBuf = 0;
    if (!reader.ReadI32(haveBuf)) return false;
    while (haveBuf != 0) {
        if (haveBuf < 0) return false;
        BufData buf;
        buf.bufId = haveBuf;
        if (!reader.ReadI32(buf.addOrRemove)) return false;
        switch (buf.addOrRemove) {
            case BufDataType::BUF_TYPE_0:
                if (!reader.ReadI32(buf.defId)) return false;
                buf.name = GetBufName(buf.bufId);
                buf.tipString = GetBufTipString(buf.bufId, 0, 0);
                RemoveBattleBufFromBattle(next, buf.defId, buf.bufId);
                round.bufs.push_back(buf);
                break;
            case BufDataType::BUF_TYPE_1:
                if (!reader.ReadI32(buf.atkId) || !reader.ReadI32(buf.defId) ||
                    !reader.ReadI32(buf.round) || !reader.ReadI32(buf.param1) ||
                    !reader.ReadI32(buf.param2)) return false;
                buf.name = GetBufName(buf.bufId, buf.param1, buf.param2);
                buf.tipString = GetBufTipString(buf.bufId, buf.param1, buf.param2);
                ApplyBattleBufToBattle(next, buf.defId, buf);
                round.bufs.push_back(buf);
                break;
            case BufDataType::BUF_TYPE_2:
                if (!reader.ReadI32(buf.atkId) || !reader.ReadI32(buf.defId) ||
                    !reader.ReadI32(buf.param1) || !reader.ReadI32(buf.param2)) return false;
                buf.name = GetBufName(buf.bufId, buf.param1, buf.param2);
                buf.tipString = GetBufTipString(buf.bufId, buf.param1, buf.param2);
                ApplyBattleBufToBattle(next, buf.defId, buf);
                ApplyBattleBuffBloodEffect(next, buf);
                round.bufs.push_back(buf);
                break;
            case BufDataType::BUF_TYPE_3:
            case BufDataType::BUF_TYPE_6: {
                int32_t value = 0;
                if (!reader.ReadI32(value)) return false;
                BattleRoundAppend append;
                append.type = buf.addOrRemove;
                append.paramKey = static_cast<int32_t>(buf.bufId);
                append.paramValue = value;
                ApplyBattlePpDelta(next, round.defId, round.atkId,
                                   buf.addOrRemove == BufDataType::BUF_TYPE_3 ? -value : value,
                                   buf.addOrRemove == BufDataType::BUF_TYPE_6);
                // AS3 does not carry a target SID for append entries.
                round.appends.push_back(append);
                break;
            }
            case BufDataType::BUF_TYPE_4: {
                BattleRoundAppend append;
                append.type = buf.addOrRemove;
                append.paramKey = static_cast<int32_t>(buf.bufId);
                if (!reader.ReadI32(append.skillId) || !reader.ReadI32(append.paramValue)) return false;
                buf.param1 = append.paramValue;
                buf.name = GetBufName(buf.bufId);
                if (append.paramKey == 1) {
                    ApplyBattleSkillPpDelta(next, round.defId, round.atkId, append.skillId, -append.paramValue);
                }
                round.appends.push_back(append);
                round.bufs.push_back(buf);
                break;
            }
            case BufDataType::BUF_TYPE_5:
                // AS3 has no payload read for type 5; it is retained in bufArr.
                buf.name = GetBufName(buf.bufId);
                round.bufs.push_back(buf);
                break;
            default:
                // AS3 的回合解析 switch 里只有 0/1/2/3/4/6 六种，未知类型
                // **一个字段都不读**然后继续循环（BattleModel.as:313-349）。
                // 旧实现直接 return，等于把整个回合包丢掉：连后面的
                // haveBuf 列表和 bufArr 都不生效，表现就是“这一回合的攻击/
                // 状态全都没更新”。这里对齐 AS3：不收 body、只记录，继续读。
                buf.name = GetBufName(buf.bufId);
                round.bufs.push_back(buf);
                break;
        }
        if (!reader.ReadI32(haveBuf)) return false;
    }
    return true;
}

bool DecodeRoundSwitch(BoundedReader& reader, BattleData& next, BattleRoundData& round) {
    if (!reader.ReadI32(round.sid) || !reader.ReadI32(round.uniqueId) ||
        !reader.ReadI32(round.sta)) return false;

    // ---- BATTLE_ROUND params==1 的权威语义（BattleModel.as:357-385）----
    //   round.sid      = 离场（= 当前出战）那只的 sid
    //   round.uniqueId = 进场那只的 uniqueId
    //   sta == 1 时后面再跟一整只实体（state,sid,groupType,hp,...,skills[]）
    // 旧实现把 uniqueId 当成“旧实体”，又拿 round.sid 去找进场槽位 —— 而 sid
    // 正好指向离场那只，于是 found 落到离场槽位、activeIndex 不变，面板一直显示
    // 离场宠的血量/PP/状态。这里整段按 AS3 重写，名册副作用交给
    // BattleRoster::ApplySwitch（有单测覆盖）。
    const int32_t localUserId = static_cast<int32_t>(g_userId.load());
    if (round.sta == 1) {
        int32_t rawState = 0;
        if (!reader.ReadI32(rawState)) return false;
        if (!ReadBattleEntityAfterState(reader, rawState, round.switchEntity)) return false;
        round.hasSwitchEntity = true;
    }

    // 进场键只认三元组里的 uniqueid（上面读取的第二个字段）。
    // AS3 dealChangeSpirit 拿 this.boobj.uniqueid 去 playerRoleArr 里比对，
    // boobj 就是这份 "sid, uniqueid, sta" 三元组；实体里的 uniqueId 不参与
    // 匹配。反过来优先用实体值时，一旦两者不同就会匹配不到名册里那只，
    // 于是被当成新妖怪追加到队尾 —— 面板上确实换成了新妖怪，但回合结算
    // 仍按 sid 找到那份已经离场的旧副本，PP 与血量就永远不动了。
    int32_t enteringUniqueId = round.uniqueId;
    if (enteringUniqueId == 0 && round.hasSwitchEntity) {
        enteringUniqueId = round.switchEntity.uniqueId;
    }
    const int32_t enteringUserId = round.hasSwitchEntity ? round.switchEntity.userId : 0;
    const int32_t enteringGroupType = round.hasSwitchEntity ? round.switchEntity.groupType : 0;

    const BattleRoster::Side side = BattleRoster::ResolveSwitchSide(
        next, round.sid, enteringUniqueId, enteringUserId, localUserId, enteringGroupType);
    if (side == BattleRoster::Side::Unknown) {
        // 一条线索都对不上（例如还没收到 BATTLE_START 就来了换宠包）：
        // 宁可什么都不改，也不要把这只妖怪写进对面名册。
        return false;
    }

    BattleRoster::ApplySwitch(next, side, round.sid, enteringUniqueId,
                              round.hasSwitchEntity ? &round.switchEntity : nullptr);
    if (round.hasSwitchEntity) {
        round.switchEntity.mySpirit = (side == BattleRoster::Side::My);
    }
    return true;
}

bool DecodeRoundItem(BoundedReader& reader, BattleRoundData& round) {
    if (!reader.ReadI32(round.atkId) || !reader.ReadI32(round.itemId) ||
        !reader.ReadI32(round.defId) || !reader.ReadI32(round.param0) ||
        !reader.ReadI32(round.param1)) return false;
    if ((round.itemId & kCatchItemFlag) != 0 && round.param0 == 1) {
        int32_t* fields[] = {
            &round.catchData.spiritId, &round.catchData.spiritType, &round.catchData.spiritHp,
            &round.catchData.spiritAtk, &round.catchData.spiritDef, &round.catchData.spiritMagAtk,
            &round.catchData.spiritMagDef, &round.catchData.spiritSpeed, &round.catchData.spiritLevel,
            &round.catchData.spiritSid, &round.catchData.spiritPackId, &round.catchData.spiritSex,
            &round.catchData.attackGeniusValue, &round.catchData.defenceGeniusValue,
            &round.catchData.magicGeniusValue, &round.catchData.resistanceGeniusValue,
            &round.catchData.hpGeniusValue, &round.catchData.speedGeniusValue
        };
        for (int32_t* field : fields) if (!reader.ReadI32(*field)) return false;
        round.hasCatchData = true;
    }
    return true;
}

bool DecodeRoundCommand(BoundedReader& reader, BattleData& next,
                        BattleRoundData& round, bool& ppApplied) {
    switch (round.cmdType) {
        case RoundCommand::Attack:
            return DecodeRoundAttack(reader, next, round, ppApplied) &&
                   DecodeRoundBufs(reader, next, round);
        case RoundCommand::Switch:
            return DecodeRoundSwitch(reader, next, round);
        case RoundCommand::Item:
            return DecodeRoundItem(reader, round);
        case RoundCommand::Availability:
            return reader.ReadI32(round.atkId) && reader.ReadI32(round.avail);
        case RoundCommand::Reserved:
            // Reserved command: the old parser accepts it without body fields.
            return true;
        case RoundCommand::Restriction:
            return reader.ReadI32(round.status) && (round.status == 1 || round.status == 2);
        default:
            return false;
    }
}

void ProcessRound(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    if (params < RoundCommand::Attack || params > RoundCommand::Restriction) return;
    BattleData next = PacketParser::GetCurrentBattleSnapshot();
    BattleRoundData round;
    round.cmdType = params;
    BoundedReader reader(packet.body.data(), packet.body.size());
    bool ppApplied = false;
    if (!DecodeRoundCommand(reader, next, round, ppApplied)) return;
    const std::wstring roundPrompt = BuildRoundPrompt(next, round);
    next.lastRound = round;
    BattleActivity::SyncAutoBattle(next, false);
    BattleSession::Instance().Replace(std::move(next));
    PublishSnapshot();
    PublishRound(round, ppApplied, roundPrompt);
}

void ProcessRoundStart(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    BattleData next = PacketParser::GetCurrentBattleSnapshot();
    if (!next.active) return;
    ++next.round;
    const int32_t roundNumber = next.round;
    next.roundChangeSids.clear();
    BattleSession::Instance().Replace(std::move(next));
    PublishSnapshot();
    BattleActivity::NotifyRoundStart();
    SendJson(L"回合开始", L"{\"round\":" + std::to_wstring(roundNumber) +
             L",\"params\":" + std::to_wstring(params) + L"}");
    SendPrompt(L"回合开始", L"第" + std::to_wstring(roundNumber) + L"回合开始");
    return;
}

void ProcessChangeRound(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    if (params < 0 || params > kMaxChangeRoundSids) return;
    BoundedReader reader(data, size);
    std::vector<int32_t> sids;
    sids.reserve(static_cast<size_t>(params));
    for (int32_t i = 0; i < params; ++i) {
        int32_t sid = 0;
        if (!reader.ReadI32(sid)) return;
        sids.push_back(sid);
    }
    int32_t waitTime = 0;
    if (!reader.ReadI32(waitTime)) return;

    BattleData next = PacketParser::GetCurrentBattleSnapshot();
    next.roundChangeSids = std::move(sids);
    ++next.round;
    const int32_t roundNumber = next.round;
    BattleSession::Instance().Replace(std::move(next));
    PublishSnapshot();
    BattleActivity::NotifyRoundStart();
    SendJson(L"回合开始", L"{\"changeCount\":" + std::to_wstring(params) +
             L",\"round\":" + std::to_wstring(roundNumber) +
             L",\"waitTime\":" + std::to_wstring(waitTime) + L"}");
    SendPrompt(L"回合开始", L"进入换宠回合，等待" + std::to_wstring(waitTime) + L"毫秒");
    return;
}

void ProcessBuf(const GamePacket& packet) {
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BoundedReader reader(data, size);
    BufData buf;
    if (!reader.ReadI32(buf.addOrRemove) || !reader.ReadI32(buf.bufId) ||
        !reader.ReadI32(buf.defId) || !reader.ReadI32(buf.param1) ||
        !reader.ReadI32(buf.param2)) {
        return;
    }
    // BUF_TYPE_7 的两个附加字段只存在于部分客户端版本（MainGame_remote 的
    // onBattleBuf 有 `case BUF_TYPE_7: param3/param4`，主线 MainGame 那版
    // 没有这一支，只读 5 个 int）。旧的固定读法在主线包上必然读空 → 整个
    // 状态包被 return 丢掉，表现就是“加了状态但面板不显示/不褪色”。
    // 这里改成按剩余字节判定：够就解析，不够就当作没有这两个字段。
    if (buf.addOrRemove == BufDataType::BUF_TYPE_7 && reader.Remaining() >= sizeof(int32_t) * 2) {
        if (!reader.ReadI32(buf.param3) || !reader.ReadI32(buf.param4)) return;
    }
    buf.name = GetBufName(buf.bufId, buf.param1, buf.param2);
    buf.tipString = GetBufTipString(buf.bufId, buf.param1, buf.param2);

    BattleData next = PacketParser::GetCurrentBattleSnapshot();
    const std::wstring targetName = EntityLabelBySid(next, buf.defId != 0 ? buf.defId : buf.atkId);
    if (buf.addOrRemove == BufDataType::BUF_TYPE_0) {
        RemoveBattleBufFromBattle(next, buf.defId, buf.bufId);
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_1 ||
               buf.addOrRemove == BufDataType::BUF_TYPE_7) {
        ApplyBattleBufToBattle(next, buf.defId, buf);
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_2) {
        ApplyBattleBufToBattle(next, buf.defId, buf);
        ApplyBattleBuffBloodEffect(next, buf);
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_4) {
        AdjustBattleEntityHp(ResolveBattleEffectTarget(next, buf.defId, buf.atkId, false), -buf.param1);
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_5) {
        AdjustBattleEntityHp(ResolveBattleEffectTarget(next, buf.defId, buf.atkId, true), buf.param1);
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_3) {
        ApplyBattlePpDelta(next, buf.defId, buf.atkId, -buf.param1, false);
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_6) {
        ApplyBattlePpDelta(next, buf.defId, buf.atkId, buf.param1, true);
    }
    BattleActivity::SyncAutoBattle(next, false);
    BattleSession::Instance().Replace(std::move(next));
    PublishSnapshot();

    const wchar_t* eventType = buf.addOrRemove == BufDataType::BUF_TYPE_4 ? L"战斗血量事件" :
                                (buf.addOrRemove == BufDataType::BUF_TYPE_5 ? L"战斗恢复事件" : L"战斗状态");
    SendJson(eventType,
             L"{\"addOrRemove\":" + std::to_wstring(buf.addOrRemove) +
             L",\"bufId\":" + std::to_wstring(buf.bufId) +
             L",\"defId\":" + std::to_wstring(buf.defId) +
             L",\"param1\":" + std::to_wstring(buf.param1) +
             L",\"param2\":" + std::to_wstring(buf.param2) +
             L",\"param3\":" + std::to_wstring(buf.param3) +
             L",\"param4\":" + std::to_wstring(buf.param4) + L"}");
    std::wstring prompt;
    if (buf.addOrRemove == BufDataType::BUF_TYPE_0) {
        prompt = targetName + L"移除状态：" + buf.name;
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_4) {
        prompt = targetName + L"发生血量变化：" + buf.name;
    } else if (buf.addOrRemove == BufDataType::BUF_TYPE_5) {
        prompt = targetName + L"恢复状态：" + buf.name;
    } else {
        prompt = targetName + L"状态变化：" + buf.name;
        if (buf.round > 0) prompt += L"（" + std::to_wstring(buf.round) + L"回合）";
    }
    SendPrompt(eventType, prompt);
    return;
}

void ProcessBufRemoval(const GamePacket& packet) {
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BoundedReader reader(data, size);
    int32_t bufId = 0;
    int32_t defId = 0;
    if (!reader.ReadI32(bufId) || !reader.ReadI32(defId)) return;
    BattleData next = PacketParser::GetCurrentBattleSnapshot();
    const std::wstring targetName = EntityLabelBySid(next, defId);
    const std::wstring bufName = GetBufName(bufId);
    RemoveBattleBufFromBattle(next, defId, bufId);
    BattleSession::Instance().Replace(std::move(next));
    PublishSnapshot();
    SendJson(L"战斗状态", L"{\"addOrRemove\":0,\"bufId\":" + std::to_wstring(bufId) +
             L",\"defId\":" + std::to_wstring(defId) + L"}");
    SendPrompt(L"战斗状态", targetName + L"移除状态：" + bufName);
    return;
}

void ProcessBufs(const GamePacket& packet) {
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BoundedReader reader(data, size);
    BattleData next = PacketParser::GetCurrentBattleSnapshot();
    int32_t sid = 0;
    if (!reader.ReadI32(sid)) return;
    int count = 0;
    std::wstring bulkTip;
    while (sid != -1 && sid < kBulkBuffSidLimit) {
        if (++count > kMaxBattleEntries) return;
        BufData buf;
        buf.defId = sid;
        buf.addOrRemove = BufDataType::BUF_TYPE_1;
        if (!reader.ReadI32(buf.bufId) || !reader.ReadI32(buf.param1) ||
            !reader.ReadI32(buf.param2)) return;
        buf.name = GetBufName(buf.bufId, buf.param1, buf.param2);
        buf.tipString = GetBufTipString(buf.bufId, buf.param1, buf.param2);
        if (!bulkTip.empty()) bulkTip += L"，";
        bulkTip += EntityLabelBySid(next, buf.defId) + L"：" + buf.name;
        ApplyBattleBufToBattle(next, buf.defId, buf);
        if (!reader.ReadI32(sid)) return;
    }
    BattleSession::Instance().Replace(std::move(next));
    PublishSnapshot();
    SendJson(L"战斗状态", L"{\"bulkCount\":" + std::to_wstring(count) + L"}");
    SendPrompt(L"战斗状态", bulkTip.empty() ? L"状态同步完成" : L"状态同步：" + bulkTip);
    return;
}

void ProcessEnd(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    // 先把战场标志清掉并推给 UI，再去解析结算明细：
    // 退出战斗时 body 可能一条结算都没有（逃跑、被中断、body 解码失败），
    // 旧代码在明细解析失败时直接 return，战斗面板就永远挂着上一场的数据。
    PacketParser::ClearBattleState(false);

    BoundedReader reader(data, size);
    std::vector<BattleEndResult> results;
    if (params == 1) {
        int32_t count = 0;
        if (reader.ReadI32(count) && count >= 0 && count <= kMaxBattleEntries) {
            results.reserve(static_cast<size_t>(count));
            for (int32_t i = 0; i < count; ++i) {
                BattleEndResult result;
                if (!reader.ReadI32(result.sid) || !reader.ReadI32(result.result)) break;
                results.push_back(result);
            }
        }
    }

    std::wstring event = L"{\"param\":" + std::to_wstring(params) + L",\"results\":[";
    for (size_t i = 0; i < results.size(); ++i) {
        if (i) event += L",";
        event += L"{\"sid\":" + std::to_wstring(results[i].sid) +
                 L",\"res\":" + std::to_wstring(results[i].result) + L"}";
    }
    event += L"]}";
    SendJson(L"战斗结束", event);
    SendPrompt(L"战斗结束", results.empty() ? L"双方战斗结束" :
               L"双方战斗结束，服务端返回" + std::to_wstring(results.size()) + L"条结算记录");

    return;
}

void ProcessFspk(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BoundedReader reader(data, size);
    BattleFspkData fspk;
    fspk.params = params;
    if (!reader.ReadI32(fspk.win)) return;
    fspk.hasReward = fspk.win >= 0;
    if (fspk.hasReward && (!reader.ReadI32(fspk.xianli) || !reader.ReadI32(fspk.zhangong))) return;
    SendJson(L"战斗结算", L"{\"params\":" + std::to_wstring(params) +
             L",\"win\":" + std::to_wstring(fspk.win) +
             L",\"xianli\":" + std::to_wstring(fspk.xianli) +
             L",\"zhangong\":" + std::to_wstring(fspk.zhangong) + L"}");
    std::wstring fspkPrompt = L"战斗结算：胜负标记" + std::to_wstring(fspk.win);
    if (fspk.hasReward) {
        fspkPrompt += L"，仙力" + std::to_wstring(fspk.xianli) +
                      L"，战功" + std::to_wstring(fspk.zhangong);
    }
    SendPrompt(L"战斗结算", fspkPrompt);
    return;
}

void ProcessSiteOption(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BattleSiteData site;
    site.params = params;
    BoundedReader reader(data, size);
    if (params == BufDataType::COMBAT_SITE_ADD) {
        if (!reader.ReadI32(site.sn) || !reader.ReadI32(site.id) || !reader.ReadI32(site.round)) return;
    } else if (params == BufDataType::COMBAT_SITE_MD) {
        if (!reader.ReadI32(site.id) || !reader.ReadI32(site.round)) return;
    } else if (params == BufDataType::COMBAT_SITE_DEL) {
        if (!reader.ReadI32(site.id)) return;
    }
    SendJson(L"战斗场地", L"{\"params\":" + std::to_wstring(params) +
             L",\"sn\":" + std::to_wstring(site.sn) +
             L",\"id\":" + std::to_wstring(site.id) +
             L",\"round\":" + std::to_wstring(site.round) + L"}");
    SendPrompt(L"战斗场地", L"战斗场地状态已更新");
    return;
}

void ProcessSiteEffect(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    if (params != 1) return;
    BoundedReader reader(data, size);
    BattleSiteData site;
    site.params = params;
    BufData buf;
    buf.addOrRemove = BufDataType::BUF_TYPE_2;
    buf.bufId = BufDataType::SITE_RECOVER_ID;
    buf.param2 = 0;
    if (!reader.ReadI32(site.siteId) || !reader.ReadI32(buf.defId) || !reader.ReadI32(buf.param1)) return;
    buf.name = GetBufName(buf.bufId, buf.param1, buf.param2);
    buf.tipString = GetBufTipString(buf.bufId, buf.param1, buf.param2);
    BattleData next = PacketParser::GetCurrentBattleSnapshot();
    const std::wstring targetName = EntityLabelBySid(next, buf.defId != 0 ? buf.defId : buf.atkId);
    ApplyBattleBuffBloodEffect(next, buf);
    BattleActivity::SyncAutoBattle(next, false);
    // Site effects are transient BATTLE_BUF events in AS3; do not persist
    // the recovery marker as a normal Buff row.
    BattleSession::Instance().Replace(std::move(next));

    PublishSnapshot();
    SendJson(L"战斗场地", L"{\"params\":1,\"siteId\":" + std::to_wstring(site.siteId) +
             L",\"defId\":" + std::to_wstring(buf.defId) +
             L",\"param1\":" + std::to_wstring(buf.param1) + L"}");
    SendPrompt(L"战斗场地", targetName + L"受到场地效果：" + buf.name);
    return;
}

void ProcessNetProbe(const GamePacket& packet) {
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BoundedReader reader(data, size);
    int32_t remote = 0, world = 0, gateway = 0;
    if (!reader.ReadI32(remote) || !reader.ReadI32(world) || !reader.ReadI32(gateway)) return;
    SendJson(L"战斗网络", L"{\"remote\":" + std::to_wstring(remote) +
             L",\"world\":" + std::to_wstring(world) +
             L",\"gateway\":" + std::to_wstring(gateway) + L"}");
    return;
}

void ProcessNetReport(const GamePacket& packet) {
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BoundedReader reader(data, size);
    int32_t report = 0;
    if (!reader.ReadI32(report)) return;
    SendJson(L"战斗网络", L"{\"report\":" + std::to_wstring(report) + L"}");
    return;
}

void ProcessAssociation(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    const size_t size = packet.body.size();
    SendJson(L"战斗关联", L"{\"opcode\":" + std::to_wstring(packet.opcode) +
             L",\"params\":" + std::to_wstring(params) +
             L",\"bodyBytes\":" + std::to_wstring(size) + L"}");
    return;
}

bool ConsumeI32Fields(BoundedReader& reader, int count) {
    for (int i = 0; i < count; ++i) {
        int32_t value = 0;
        if (!reader.ReadI32(value)) return false;
    }
    return true;
}

bool DecodeNewSkills(BoundedReader& reader, size_t& skillCount) {
    skillCount = 0;
    int32_t skillId = 0;
    if (!reader.ReadI32(skillId)) return false;
    while (skillId != 0) {
        if (skillCount >= kMaxBattleSkills) return false;
        ++skillCount;
        if (!reader.ReadI32(skillId)) return false;
    }
    // key/count/(skillid,time)*count/mod/attr exists only after a nonempty skill list.
    if (skillCount > 0) {
        int32_t key = 0, count = 0;
        if (!reader.ReadI32(key) || !reader.ReadI32(count) || count < 0 || count > kMaxBattleSkills) return false;
        for (int32_t i = 0; i < count; ++i) {
            int32_t id = 0, time = 0;
            if (!reader.ReadI32(id) || !reader.ReadI32(time)) return false;
        }
        int32_t mod = 0, attr = 0;
        if (!reader.ReadI32(mod) || !reader.ReadI32(attr)) return false;
    }
    return true;
}

void ProcessLevelUp(const GamePacket& packet) {
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    BoundedReader reader(data, size);
    std::vector<int32_t> values;
    values.reserve(kLevelFieldCount);
    for (int i = 0; i < kLevelFieldCount; ++i) {
        int32_t value = 0;
        if (!reader.ReadI32(value)) return;
        values.push_back(value);
    }
    // AS3 onSpiritLevelUp（BattleModel.as:488-495）升级后的技能列表**只读
    // skillid**，逐个读到 0 为止，没有 time 字段；旧实现每个技能多读一个
    // time，从第二个技能起整体错位，后面的 key/count/mod/attr 全读歪。
    size_t skillCount = 0;
    if (!DecodeNewSkills(reader, skillCount)) return;
    // 升级会改变等级/血量上限：同一只妖怪若在名册里，顺手把上限对齐，
    // 否则战斗面板上的“当前生命/上限”会一直停在旧值。
    {
        BattleData next = PacketParser::GetCurrentBattleSnapshot();
        const int32_t uniqueId = values[kLevelUniqueIdIndex];
        const int32_t maxHp = values[kLevelMaxHpIndex];
        bool touched = false;
        auto applyLevel = [&](std::vector<BattleEntity>& team) {
            for (auto& pet : team) {
                if (pet.uniqueId == 0 || pet.uniqueId != uniqueId) continue;
                pet.level = values[kLevelIndex];
                if (maxHp > 0) {
                    // 上限变大时当前血量也加上同样的差值，避免刚升级就掉血。
                    if (pet.maxHp > 0 && maxHp > pet.maxHp) pet.hp += maxHp - pet.maxHp;
                    pet.maxHp = maxHp;
                    if (pet.hp > pet.maxHp) pet.hp = pet.maxHp;
                }
                touched = true;
            }
        };
        if (next.active && uniqueId != 0) {
            applyLevel(next.myPets);
            applyLevel(next.otherPets);
        }
        if (touched) {
            BattleSession::Instance().Replace(std::move(next));
            PublishSnapshot();
        }
    }
    SendJson(L"战斗升级", L"{\"uniqueId\":" + std::to_wstring(values[kLevelUniqueIdIndex]) +
             L",\"spiritId\":" + std::to_wstring(values[kLevelSpiritIdIndex]) +
             L",\"level\":" + std::to_wstring(values[kLevelIndex]) +
             L",\"maxHp\":" + std::to_wstring(values[kLevelMaxHpIndex]) +
             L",\"skillCount\":" + std::to_wstring(skillCount) + L"}");
    return;
}

void ProcessExperience(const GamePacket& packet) {
    const int32_t params = static_cast<int32_t>(packet.params);
    const uint8_t* data = packet.body.data();
    const size_t size = packet.body.size();
    // NEWEXP 是服务端确认战斗收尾的最后一个必经包；有些退出路径（客户端直接
    // 关战斗界面、END 丢包）没有 BATTLE_END_SEND，这里兜底清一次，避免残留。
    if (BattleSession::Instance().IsActive()) {
        PacketParser::ClearBattleState(true);
    }
    BoundedReader reader(data, size);
    uint32_t win = 0;
    if (!reader.ReadU32(win)) return;
    BattleActivity::MarkSettlement(win);
    int goodsCount = 0;
    int learnCount = 0;
    int expCount = 0;

    int32_t goodId = 0;
    if (!reader.ReadI32(goodId)) return;
    while (goodId != 0) {
        if (++goodsCount > kMaxBattleEntries) return;
        int32_t amount = 0;
        if (!reader.ReadI32(amount) || !reader.ReadI32(goodId)) return;
    }

    int32_t spiritId = 0;
    if (!reader.ReadI32(spiritId)) return;
    while (spiritId != 0) {
        if (++learnCount > kMaxBattleEntries) return;
        if (!ConsumeI32Fields(reader, kLearnPowerFieldCount)) return;
        if (!reader.ReadI32(spiritId)) return;
    }

    int32_t expType = 0;
    if (!reader.ReadI32(expType)) return;
    while (expType != 0) {
        if (++expCount > kMaxBattleEntries) return;
        if (expType == 1) {
            if (!ConsumeI32Fields(reader, kExperienceFieldCount)) return;
        } else if (expType == 2) {
            if (!ConsumeI32Fields(reader, kLevelExperienceFieldCount)) return;
            // AS3 receiveNewBattleExp（BattleModel.as:666-673）：升级技能列表
            // 同样只读 skillid、读到 0 为止，不含 time。旧实现每个技能多读一个
            // time，一旦这只妖怪升级带多个新技能，后续 key/count/mod/attr 就
            // 全部错位，把后面的 saveExp 与下一条 expType 一起读歪。
            size_t skillCount = 0;
            if (!DecodeNewSkills(reader, skillCount)) return;
        } else {
            return;
        }
        if (!reader.ReadI32(expType)) return;
    }
    int32_t saveExp = 0;
    if (!reader.ReadI32(saveExp)) return;
    SendJson(L"战斗经验", L"{\"type\":" + std::to_wstring(params) +
             L",\"win\":" + std::to_wstring(win) +
             L",\"goods\":" + std::to_wstring(goodsCount) +
             L",\"learnPowers\":" + std::to_wstring(learnCount) +
             L",\"spiritExp\":" + std::to_wstring(expCount) +
             L",\"saveExp\":" + std::to_wstring(saveExp) + L"}");
}

}  // namespace

void PacketParser::ClearBattleState(bool releaseEntities) {
    // Parsing can end a battle while already holding this recursive lock.
    std::lock_guard<std::recursive_mutex> parseLock(g_battleParseMutex);
    BattleSession::Instance().End(releaseEntities);
    BattlePacket::PublishSnapshot();
}

void PacketParser::ProcessBattlePacket(const GamePacket& packet) {
    // Keep snapshot, mutation, activity hooks and publication serialized as one packet.
    std::lock_guard<std::recursive_mutex> parseLock(g_battleParseMutex);
    switch (packet.opcode) {
        case Opcode::BATTLE_START: ProcessStart(packet); break;
        case Opcode::BATTLE_ROUND: ProcessRound(packet); break;
        case Opcode::BATTLE_ROUND_START: ProcessRoundStart(packet); break;
        case Opcode::BATTLE_CHANGE_SPIRIT_ROUND: ProcessChangeRound(packet); break;
        case Opcode::BATTLE_BUF: ProcessBuf(packet); break;
        case Opcode::BATTLE_BUF_DIS: ProcessBufRemoval(packet); break;
        case Opcode::BATTLE_BUFS: ProcessBufs(packet); break;
        case Opcode::BATTLE_END: ProcessEnd(packet); break;
        case Opcode::BATTLE_FSPK: ProcessFspk(packet); break;
        case Opcode::COMBAT_SITE_OPTION: ProcessSiteOption(packet); break;
        case Opcode::COMBAT_SITE_EFFECT: ProcessSiteEffect(packet); break;
        case Opcode::COMBAT_NET_PROBE_REQ: ProcessNetProbe(packet); break;
        case Opcode::COMBAT_NET_REPORT: ProcessNetReport(packet); break;
        case Opcode::BATTLE_WITH:
        case Opcode::BATTLE_REQ_ON_SKILL: ProcessAssociation(packet); break;
        case Opcode::SPIRIT_LEVEL_UP: ProcessLevelUp(packet); break;
        case Opcode::BATTLE_NEWEXP: ProcessExperience(packet); break;
        default: break;
    }
}
