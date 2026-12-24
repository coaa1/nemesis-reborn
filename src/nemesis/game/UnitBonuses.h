#pragma once
#include "stl/map.h"
#include "base/Object.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXMapObj;
class CVXPersistStream;
class CVXPersistent;
class UnitBonusStatRecord;

#pragma pack(push, 2)
class UnitBonusStatRecord : public CVXPersistent
{
public:
    virtual void Persist(CVXPersistStream* stream);
    virtual void* CastTo(const char* className);
    UnitBonusStatRecord(const UnitBonusStatRecord& source);
    UnitBonusStatRecord* AssignCombatProperties(const UnitBonusStatRecord* source);
    UnitBonusStatRecord() : CVXPersistent() {}

    int minAttack;
    int maxAttack;
    int maxHealth;
    int meleeDefense;
    int rangedDefense;
};

class CVXUnitBonuses : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXUnitBonuses();
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void AddBonus(unsigned short unitId, const UnitBonusStatRecord* bonus);
    void RemoveBonus(unsigned short unitId, const UnitBonusStatRecord* bonus);
    UnitBonusStatRecord* FindBonus(unsigned short unitId);
    void RemoveUnitBonuses(unsigned short unitId);

    stl::map<unsigned short, UnitBonusStatRecord> bonuses;
};

// A unit identifier and its persistent combat-stat bonuses.
struct UnitBonusEntry
{
    UnitBonusEntry* Destroy(unsigned char flags);
    ~UnitBonusEntry();

    unsigned short unitId;
    UnitBonusStatRecord bonus;
};
#pragma pack(pop)

int CalculateCombatDamage(CVXMapObj* attacker, CVXMapObj* defender, int* attackerDelta, int* defenderDelta, int* attackerEffect, int* defenderEffect, unsigned char secondary);
int ApplyRandomizedPercentageBonus(int value, int percentage);
const char* GetUnitBonusesTypeIdentity();
void DispatchBonusRecordToArchive(UnitBonusStatRecord* record, CVXPersistStream* receiver, const char* tag);

extern const char* const kUnitBonusesTypeIdentity;
extern const char* g_unitBonusesClassName;
extern int g_attackNegationEffect;
extern int g_fullArmor;
extern int g_vampireBlowPercent;
extern int g_deathBlowEffect;
extern int g_ragePercent;
extern int g_spikePercent;
extern int g_tramplePercent;
extern int g_mutualDamageEffect;
extern int g_chargeTime;
extern int g_spreadPercent;
extern int g_bleedingPercent;
extern int g_minDamage;
extern int g_chargeAttackEffect;
extern int g_chargeBonusPercent;
extern int g_coverOfMercy;
extern int g_deathBlowPercent;
extern int g_combatSettingsInitialized;
