#include "game/UnitBonuses.h"

#include "base/Geometry.h"
#include "game/CombatBonusTable.h"
#include "game/Command.h"
#include "game/GlobalSpells.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "world/GridStorage.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"

#include "stl/memory.h"
#include "stl/string.h"

namespace
{
enum CombatObjectFlag : unsigned int
{
    CombatObjectUnit = 0x00400000,
    CombatObjectBuilding = 0x01000000,
    CombatObjectRetaliationExcluded = 0x00200000,
    CombatObjectProtected = 0x10000000
};

enum CombatAbility : unsigned int
{
    DefensiveStand = 0x1,
    Rage = 0x2,
    Spread = 0x4,
    AttackCountBonus = 0x8,
    FullArmor = 0x10,
    DeathBlow = 0x20,
    Charge = 0x40,
    Trample = 0x80,
    Spikes = 0x100,
    VampireBlow = 0x400,
    IgnoreDefense = 0x800,
    Bleeding = 0x2000,
    MinimumDamage = 0x08000000
};

const unsigned int MercyUnitFlag = 0x10000000;
const unsigned int MinimumDamageReturnFactor = 0xae147ae1u;
const unsigned int MercyReturnFactor = 0x51eb851fu;
const int MaximumSkillAdvantage = 20;
const int TerrainSampleOffset = 32;
const unsigned char MaximumDamageTerrain = 12;
const int ProtectedHealthDivisor = 10;
const int MinimumMercyMagnitude = 2;
const int RageEffectThreshold = 5;

int FindCombatEffect(const char* name)
{
    CVXSCRegistry* registry = g_objectClassRegistry;
    const auto effect = registry->classes.find(stl::string(name));
    return effect == registry->classes.end() ? 0 : reinterpret_cast<int>(effect->second);
}

void InitializeCombatSettings()
{
    int setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "DeathBlowPerc", &setting);
    g_deathBlowPercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "SpreadPerc", &setting);
    g_spreadPercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ChargeTime", &setting);
    g_chargeTime = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "ChargeBonusPerc", &setting);
    g_chargeBonusPercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "SpikePerc", &setting);
    g_spikePercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "TramplePerc", &setting);
    g_tramplePercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "VampireBlowPerc", &setting);
    g_vampireBlowPercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "BleedingPerc", &setting);
    g_bleedingPercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "RagePerc", &setting);
    g_ragePercent = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "FullArmor", &setting);
    g_fullArmor = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "MinDamage", &setting);
    g_minDamage = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "CoverOfMercy", &setting);
    g_coverOfMercy = setting;

    stl::string effectLookupScratch[3];
    g_mutualDamageEffect = FindCombatEffect("Rage");
    g_deathBlowEffect = FindCombatEffect("DeathBlow");
    g_chargeAttackEffect = FindCombatEffect("Charge");
    g_attackNegationEffect = FindCombatEffect("DefensiveStand");
    g_combatSettingsInitialized = 1;
}

CVXUnit* GetCombatUnit(CVXMapObj* object)
{
    return object && (object->dwFlags & CombatObjectUnit) ? static_cast<CVXUnit*>(object) : nullptr;
}

void ApplyCombatMercy(int& change, int magnitude)
{
    int adjusted = magnitude * g_coverOfMercy / 100;
    if (adjusted < MinimumMercyMagnitude)
        adjusted = MinimumMercyMagnitude;
    change = change < 0 ? -adjusted : adjusted;
}

const unsigned char kReleaseBonusEntryStorage = 1;
const int kPercentageScale = 100;
const int kMaximumPercentageRoll = kPercentageScale - 1;
const unsigned int kDoubledValueMultiplier = 2;

int SubtractClampedBonus(int total, int amount)
{
    const int difference = static_cast<int>(static_cast<unsigned int>(total) - static_cast<unsigned int>(amount));
    return difference > 0 ? difference : 0;
}

void CopyCombatProperties(UnitBonusStatRecord& destination, const UnitBonusStatRecord& source)
{
    destination.minAttack = source.minAttack;
    destination.maxAttack = source.maxAttack;
    destination.maxHealth = source.maxHealth;
    destination.meleeDefense = source.meleeDefense;
    destination.rangedDefense = source.rangedDefense;
}
}

int CalculateCombatDamage(
    CVXMapObj* attacker, CVXMapObj* defender, int* attackerDelta, int* defenderDelta,
    int* attackerEffect, int* defenderEffect, unsigned char secondary)
{
    if (!g_combatSettingsInitialized)
        InitializeCombatSettings();

    CVXUnit* attackerUnit = GetCombatUnit(attacker);
    CVXUnit* defenderUnit = GetCombatUnit(defender);
    const bool protectedCombat = attackerUnit && defenderUnit
        && ((attackerUnit->dwFlags | defenderUnit->dwFlags) & CombatObjectProtected);
    *defenderDelta = 0;
    *attackerDelta = 0;
    const bool defenderBuilding = defender && (defender->dwFlags & CombatObjectBuilding);
    CVXScriptObj* attackingObject = static_cast<CVXScriptObj*>(attacker);
    CVXScriptObj* defendingObject = static_cast<CVXScriptObj*>(defender);

    int attackSkill = 1;
    int defenseAdjustment;
    if (attackerUnit)
    {
        attackSkill = static_cast<int>(attackerUnit->GetLevel());
        attackSkill += attackerUnit->attackRating;
        defenseAdjustment = (attackerUnit->unitFlags & IgnoreDefense)
            ? 0 : defendingObject->defenseByAttackMode[attacker->definition->attackMode];
    }
    else
    {
        defenseAdjustment = defendingObject->defenseByAttackMode[attacker->definition->attackMode];
    }

    int defenseSkill = 1;
    if (defenderUnit)
    {
        defenseSkill = static_cast<int>(defenderUnit->GetLevel());
        defenseSkill += defenseAdjustment;
        if (defenderUnit->unitFlags & AttackCountBonus)
            defenseSkill += defenderUnit->attacks;
    }
    if (attackerUnit && (attackerUnit->unitFlags & AttackCountBonus))
        attackSkill += attackerUnit->attacks;

    const int scale = g_bonusLibrary->GetObjectBonus(attacker, defender);
    const int damageRange = attackingObject->maxattack - attackingObject->minattack;
    const bool forceMinimum = attackerUnit && (attackerUnit->unitFlags & MinimumDamage);
    bool maximumDamageTerrain = false;
    if (defenderUnit)
    {
        const PackedGridCellReference terrain = g_world->terrainView->terrainGrid.GetCellLocation(
            defenderUnit->position.x + TerrainSampleOffset, defenderUnit->position.y + TerrainSampleOffset);
        maximumDamageTerrain = static_cast<unsigned char>(*terrain.word >> (terrain.bitOffset & 31))
            == MaximumDamageTerrain;
    }

    int scaledDamage;
    int returnValue;
    if (forceMinimum)
    {
        scaledDamage = attackingObject->minattack * scale;
        returnValue = static_cast<int>(static_cast<unsigned int>(scaledDamage) * MinimumDamageReturnFactor);
    }
    else
    {
        if (maximumDamageTerrain || g_isGlobalSpellType5Active)
        {
            scaledDamage = attackingObject->maxattack * scale;
        }
        else
        {
            int advantage = attackSkill - defenseSkill + MaximumSkillAdvantage;
            if (advantage < 0)
                advantage = 0;
            else if (advantage > MaximumSkillAdvantage)
                advantage = MaximumSkillAdvantage;
            scaledDamage = (advantage * damageRange / MaximumSkillAdvantage + attackingObject->minattack) * scale;
        }
        returnValue = scaledDamage > 0;
    }
    *defenderDelta = scaledDamage / -100;

    if (!attackerUnit || !defenderUnit)
        return returnValue;

    if (protectedCombat)
    {
        int healthFloor = defenderUnit->maxhealth / ProtectedHealthDivisor;
        if (*defenderDelta + defenderUnit->health < healthFloor)
        {
            const int change = healthFloor - defenderUnit->health;
            *defenderDelta = change > 0 ? 0 : change;
        }
        healthFloor = attackerUnit->maxhealth / ProtectedHealthDivisor;
        const int health = attackerUnit->health;
        if (*attackerDelta + health < healthFloor)
            *attackerDelta = healthFloor - health;
        return health;
    }

    if (attackerUnit->unitFlags & Spread)
    {
        *defenderDelta -= (defenderUnit->maxhealth - defenderUnit->health)
            * (100 - g_spreadPercent) * *defenderDelta / (defenderUnit->maxhealth * 100);
    }
    if (attackerUnit->unitFlags & Rage)
    {
        const int threshold = attackerUnit->maxhealth * g_ragePercent / 100;
        if (attackerUnit->health > threshold)
        {
            int extraDamage = attackerUnit->health - threshold;
            if (extraDamage >= defenderUnit->health)
                extraDamage = defenderUnit->health;
            *attackerDelta -= extraDamage;
            *defenderDelta -= extraDamage;
            if (extraDamage > RageEffectThreshold)
                *attackerEffect = g_mutualDamageEffect;
        }
    }
    if ((attackerUnit->unitFlags & Charge)
        && (attackerUnit->lastAttackTime == 0
            || static_cast<unsigned int>(attackerUnit->lastAttackTime) + static_cast<unsigned int>(g_chargeTime)
                < g_game->gameTime.gameTime))
    {
        *defenderDelta += *defenderDelta * g_chargeBonusPercent / 100;
        *attackerEffect = g_chargeAttackEffect;
    }
    if (defenderUnit->unitFlags & FullArmor)
        *defenderDelta += g_fullArmor;
    if (*defenderDelta > -g_minDamage)
        *defenderDelta = -g_minDamage;

    if (!secondary)
    {
        if ((attackerUnit->unitFlags & DeathBlow)
            && defenderUnit->health <= defendingObject->maxhealth * g_deathBlowPercent / 100 - *defenderDelta)
        {
            *defenderDelta = -defenderUnit->health;
            *attackerEffect = g_deathBlowEffect;
        }
        if ((defenderUnit->unitFlags & Spikes) && attackerUnit->definition->projectileAnimationName == "**Invalid**")
            *attackerDelta += *defenderDelta * g_spikePercent / 100;
        if ((attackerUnit->unitFlags & Bleeding) && !defenderBuilding)
            *defenderDelta = defenderUnit->maxhealth * g_bleedingPercent / -100;

        if ((defenderUnit->unitFlags & DefensiveStand) && attackerUnit->attacks == 0)
        {
            *defenderDelta = 0;
            *attackerDelta = 0;
            *defenderEffect = g_attackNegationEffect;
            return g_attackNegationEffect;
        }
        if (attackerUnit->unitFlags & VampireBlow)
            *attackerDelta += *defenderDelta * g_vampireBlowPercent / -100;

        if ((defenderUnit->unitFlags & Trample) && defenderUnit->CanAttackTarget(attackingObject)
            && !(attacker->dwFlags & CombatObjectRetaliationExcluded))
        {
            const int deltaX = defenderUnit->position.x - attacker->position.x;
            const int deltaY = defenderUnit->position.y - attacker->position.y;
            int distance = static_cast<int>(IntegerSquareRoot(static_cast<unsigned int>(
                deltaX * deltaX + deltaY * deltaY)));
            distance -= defenderUnit->definition->stepLength;
            distance -= attacker->definition->stepLength;
            if (defenderUnit->minrange <= distance && distance <= defenderUnit->range)
            {
                int retaliationAttackerDelta = 0;
                int retaliationDefenderDelta = 0;
                int retaliationAttackerEffect;
                int retaliationDefenderEffect;
                CalculateCombatDamage(defender, attacker, &retaliationAttackerDelta, &retaliationDefenderDelta,
                    &retaliationAttackerEffect, &retaliationDefenderEffect, 1);
                *attackerDelta += g_tramplePercent * retaliationDefenderDelta / 100;
            }
        }
        if (defenderUnit->health < -*defenderDelta)
            *defenderDelta = -defenderUnit->health;
        if (attackerUnit->health < -*attackerDelta)
            *attackerDelta = -attackerUnit->health;
    }

    int magnitude = *defenderDelta;
    if (magnitude < 0)
        magnitude = -magnitude;
    const bool defenderHasMercy = defenderUnit->GetUnitFlags(MercyUnitFlag) != 0;
    if (defenderHasMercy && magnitude > MinimumMercyMagnitude)
        ApplyCombatMercy(*defenderDelta, magnitude);

    magnitude = *attackerDelta;
    if (magnitude < 0)
        magnitude = -magnitude;
    returnValue = attackerUnit->GetUnitFlags(MercyUnitFlag);
    if (returnValue && magnitude > MinimumMercyMagnitude)
    {
        const int product = magnitude * g_coverOfMercy;
        returnValue = static_cast<int>(static_cast<unsigned int>(product) * MercyReturnFactor);
        ApplyCombatMercy(*attackerDelta, magnitude);
    }
    return returnValue;
}

int ApplyRandomizedPercentageBonus(int value, int percentage)
{
    if (percentage > 0)
    {
        const unsigned int bonus =
            static_cast<unsigned int>(percentage / kPercentageScale) * static_cast<unsigned int>(value);
        const int remainder = percentage % kPercentageScale;
        if (remainder > 0 && g_game->randomGenerators[0].NextInt(0, kMaximumPercentageRoll) < remainder)
            value = static_cast<int>(static_cast<unsigned int>(value) * kDoubledValueMultiplier);
        return static_cast<int>(static_cast<unsigned int>(value) + bonus);
    }

    const int roll = g_game->randomGenerators[0].NextInt(0, kMaximumPercentageRoll);
    const int threshold = static_cast<int>(0u - static_cast<unsigned int>(percentage));
    return roll < threshold ? 0 : value;
}

CVXUnitBonuses::~CVXUnitBonuses()
{
}

UnitBonusEntry* UnitBonusEntry::Destroy(unsigned char flags)
{
    stl::allocator<UnitBonusEntry>().destroy(this);
    if (flags & kReleaseBonusEntryStorage)
        ::operator delete(this);
    return this;
}

UnitBonusEntry::~UnitBonusEntry()
{
}

const char* GetUnitBonusesTypeIdentity()
{
    return kUnitBonusesTypeIdentity;
}

void* UnitBonusStatRecord::CastTo(const char* typeName)
{
    if (typeName == kUnitBonusesTypeIdentity)
        return this;
    return CVXPersistent::CastTo(typeName);
}

const char* CVXUnitBonuses::GetClassName()
{
    return g_unitBonusesClassName;
}

void* CVXUnitBonuses::CastTo(const char* className)
{
    if (className == g_unitBonusesClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

void UnitBonusStatRecord::Persist(CVXPersistStream* stream)
{
    stream->SerializeLong(&minAttack, "minattack");
    stream->SerializeLong(&maxAttack, "maxattack");
    stream->SerializeLong(&maxHealth, "maxhealth");
    stream->SerializeLong(&meleeDefense, "defense_slash");
    stream->SerializeLong(&rangedDefense, "defense_pierce");
}

void CVXUnitBonuses::AddBonus(unsigned short unitId, const UnitBonusStatRecord* bonus)
{
    const auto entry = bonuses.find(unitId);
    if (entry == bonuses.end())
    {
        bonuses.insert(stl::make_pair(unitId, *bonus));
        return;
    }

    UnitBonusStatRecord& accumulated = entry->second;
    accumulated.minAttack += bonus->minAttack;
    accumulated.maxAttack += bonus->maxAttack;
    accumulated.maxHealth += bonus->maxHealth;
    accumulated.meleeDefense += bonus->meleeDefense;
    accumulated.rangedDefense += bonus->rangedDefense;
}

void CVXUnitBonuses::RemoveBonus(unsigned short unitId, const UnitBonusStatRecord* bonus)
{
    const auto entry = bonuses.find(unitId);
    if (entry == bonuses.end())
        return;

    UnitBonusStatRecord& total = entry->second;
    total.minAttack = SubtractClampedBonus(total.minAttack, bonus->minAttack);
    total.maxAttack = SubtractClampedBonus(total.maxAttack, bonus->maxAttack);
    total.maxHealth = SubtractClampedBonus(total.maxHealth, bonus->maxHealth);
    total.meleeDefense = SubtractClampedBonus(total.meleeDefense, bonus->meleeDefense);
    total.rangedDefense = SubtractClampedBonus(total.rangedDefense, bonus->rangedDefense);

    if (total.minAttack == 0 && total.maxAttack == 0 && total.maxHealth == 0
        && total.meleeDefense == 0 && total.rangedDefense == 0)
    {
        bonuses.erase(entry);
    }
}

UnitBonusStatRecord* CVXUnitBonuses::FindBonus(unsigned short unitId)
{
    const auto entry = bonuses.find(unitId);
    return entry == bonuses.end() ? nullptr : &entry->second;
}

void CVXUnitBonuses::RemoveUnitBonuses(unsigned short unitId)
{
    bonuses.erase(unitId);
}

void CVXUnitBonuses::Persist(CVXPersistStream* stream)
{
    PersistTagScope root(stream, "bonusmap");
    XmlTagScope properties(stream, "properties");
    int count;

    if (!stream->loading)
    {
        count = static_cast<int>(bonuses.size());
        stream->SerializeInt(&count, "count");
        for (const auto& entry : bonuses)
        {
            unsigned short unitId = entry.first;
            UnitBonusStatRecord value;
            CopyCombatProperties(value, entry.second);
            {
                XmlTagScope keyScope(stream, "key");
                DoNothing();
                stream->SerializeUShort(&unitId, "unitbonus");
            }
            {
                XmlTagScope valueScope(stream, "value");
                DoNothing();
                stream->SerializeObjectReference(&value, "unitbonus");
            }
        }
        return;
    }

    stream->SerializeInt(&count, "count");
    bonuses.clear();
    for (unsigned int index = 0; index != static_cast<unsigned int>(count); ++index)
    {
        unsigned short unitId;
        UnitBonusStatRecord value;
        {
            XmlTagScope keyScope(stream, "key");
            DoNothing();
            stream->SerializeUShort(&unitId, "unitbonus");
        }
        {
            XmlTagScope valueScope(stream, "value");
            DispatchBonusRecordToArchive(&value, stream, "unitbonus");
        }
        bonuses[unitId].AssignCombatProperties(&value);
    }
}

UnitBonusStatRecord::UnitBonusStatRecord(const UnitBonusStatRecord& source)
    : CVXPersistent(source),
      minAttack(source.minAttack),
      maxAttack(source.maxAttack),
      maxHealth(source.maxHealth),
      meleeDefense(source.meleeDefense),
      rangedDefense(source.rangedDefense)
{
}

UnitBonusStatRecord* UnitBonusStatRecord::AssignCombatProperties(const UnitBonusStatRecord* source)
{
    minAttack = source->minAttack;
    maxAttack = source->maxAttack;
    maxHealth = source->maxHealth;
    meleeDefense = source->meleeDefense;
    rangedDefense = source->rangedDefense;
    return this;
}

void DispatchBonusRecordToArchive(UnitBonusStatRecord* record, CVXPersistStream* receiver, const char* tag)
{
    DoNothing();
    receiver->SerializeObjectReference(record, tag);
}
