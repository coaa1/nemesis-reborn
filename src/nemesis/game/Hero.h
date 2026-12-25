#pragma once
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "platform/CRuntime.h"
#include "platform/Diagnostics.h"
#include "resource/NativeFile.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXFormObj;
class CVXMapObj;
class CVXPersistStream;
class CVXUnit;
struct DebugLogOutput;
class EntityResource;
struct FILE;
struct HeroStatTotals;
class InlinePathFile;
class ScriptClassDefinition;
class ScriptObjectList;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXHero : public CVXUnit, virtual public CObject
{
public:
    virtual ~CVXHero();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual void RemoveFromGame();
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual void Destroy();
    virtual void OnDeath();
    virtual void AddToGame();
    virtual int AttachHero(CVXHero* hero);
    virtual void AddExperience(unsigned int amount, int notify);
    virtual bool IsInFormation();
    virtual void LeaveFormation();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXHero(ScriptClassDefinition* source);
    void UpdateArmyExperience();
    void AddArmyExperience(int amount);
    ThreadRecord* ProcessArmyExperienceThread(ThreadRecord* thread);
    ThreadRecord* RescheduleHeroDispatch(ThreadRecord* thread);
    void AddUnitToFormation(CVXUnit* unit);
    void RemoveUnitFromFormation(CVXUnit* unit);
    void CancelArmyBoard();
    unsigned int HasPath();
    CVXHero() : CVXUnit(), army(), lastAttackerId(0xffff) {}
    DebugLogOutput* GetDebugLog() const { return reinterpret_cast<DebugLogOutput*>(log); }

    ScriptObjectList army;
    int maxarmy;
    CVXFormObj* formObject;
    InlinePathFile* log;
    int lastAttackTime;
    unsigned short lastAttackerId;
    int lastarmyexpbonus;
    int armyexpgained;
};

// Four accumulated values for one hero resource stat distribution.
struct HeroStatTotals
{

    int frames;
    int duration;
    int defaultDuration;
    int actionTime;
};

// Hero class count, twenty-eight stat total records, and output destination.
class HeroStatsAccumulator
{
public:
    void AccumulateHeroClassStats(const char* className, ScriptClassDefinition* classDefinition);

    unsigned int heroClassCount;
    HeroStatTotals statTotals[28];
    FILE* output;
};
#pragma pack(pop)

void* CreateHero();
int IsHeroObject(CVXMapObj* object, unsigned int context);
void RescaleHeroStatDistribution(EntityResource* resource, int statIndex, int newTotal, int durationOverride);

extern const char* g_heroClassName;
extern int g_armyExperienceDivider;
extern int g_heroLoggingEnabled;
