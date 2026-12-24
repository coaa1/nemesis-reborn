#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/Command.h"
#include "graphics/Bitmap.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CHandleObject;
class CVXCmd;
class CVXHero;
class CVXMapObj;
class CVXPath;
class CVXPersistStream;
class CVXScriptObj;
class CVXUnit;
class CVXWagon;
class CVXWarehouse;
struct ConversationActorIcon;
class PlayerState;
class Point32;
class SharedBitmap;
struct ThreadRecord;
struct UnitFormationMovement;

#pragma pack(push, 2)
// Optional actor appearance providing a conversation portrait.
struct ConversationActorIcon
{
    ConversationActorIcon() : name(), portrait(nullptr)
    {
    }

    stl::string name;
    SharedBitmap* portrait;
};

class CVXUnit : public CVXScriptObj, virtual public CObject
{
public:
    virtual ~CVXUnit();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual CVXMapObj* CopyTo(CVXMapObj* target);
    virtual void SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible);
    virtual void RemoveFromGame();
    virtual void OnAnimationFinished();
    virtual void PlayAnimationSound();
    virtual void UpdateVisibleObject();
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual void SetUserName(stl::string userName);
    virtual stl::string GetDisplayName();
    virtual void Destroy();
    virtual void SetHealth(int health);
    virtual void SetPlayer(int playerIndex);
    virtual void OnAttacked(CHandleObject* attacker);
    virtual void OnDeath();
    virtual bool GiveCommand(CVXCmd* command, int activate);
    virtual void RecalculateStats();
    virtual Point32* GetTargetPosition(Point32* output);
    virtual void AddToGame();
    virtual int GetSelectionCircleColor();
    virtual int AttachHero(CVXHero* hero);
    virtual unsigned int GetLevel();
    virtual void AddExperience(unsigned int amount, int notify);
    virtual void ProcessAttack();
    virtual void OnAttack();
    virtual bool IsInFormation();
    virtual void LeaveFormation();
    virtual unsigned short* GetSacrificeHandle(unsigned short* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void AddToStoreBin();
    void RemoveFromStoreBin();
    CVXUnit(void* source);
    unsigned int GetUnitFlags(unsigned int mask);
    unsigned int SetUnitFlags(unsigned int mask, int enabled);
    bool IsFeedingEnabled();
    void SetFeedingEnabled(int enabled);
    unsigned int GetDanger();
    int AdjustDanger(int adjustment);
    void FindFoodSupply(ThreadRecord* thread);
    void DetachHero();
    CVXHero* GetHero();
    void AddTrainingExperienceForDamage(const CVXScriptObj* target, int damage);
    unsigned int SetPath(CVXPath* path);
    unsigned int GetPathMovementTiming();
    int ComputeScaledPathMovementTiming();
    void ScheduleDamageMagicReset();
    void ClearDamageMagic(ThreadRecord* thread);
    void AdvanceAlongPath();
    void SetAttackTarget(const short* targetId);
    bool TryAttackTarget(CVXScriptObj* target);
    void ContinueActionAnimation();
    int EnterHolder(unsigned int holderId, int argument);
    int ExitHolder(int x, int y);
    void GetBaseAndAdjustedMovementSpeed(int* baseSpeed, int* adjustedSpeed);
    unsigned int ExtractEditorPropertyFlag();
    void UpdateFoodAvailabilityFlag();
    static void UnregisterFromAI(CVXUnit* unit);
    static void NotifyAIOfAttack(CVXUnit* unit, const CHandleObject* attacker);
    CVXUnit() : CVXScriptObj(0u), username(), damage_magic(0xffff), holderId(0xffff), attachedHeroId(0xffff), squadId(0), shiptoboard(0xffff), foeHandle(0xffff) {}
    CVXUnit(bool forGhostLoading)
        : CVXScriptObj(true), username(), damage_magic(0xffff), holderId(0xffff), attachedHeroId(0xffff),
          squadId(0), shiptoboard(0xffff), foeHandle(0xffff)
    {
    }
    void NotifyAIOfAttack(const void* attacker)
    {
        NotifyAIOfAttack(this, static_cast<const CHandleObject*>(attacker));
    }
    CVXUnit(unsigned int forLoading)
        : CVXScriptObj(true), username(), damage_magic(0xffff), holderId(0xffff), attachedHeroId(0xffff),
          squadId(0), shiptoboard(0xffff), foeHandle(0xffff)
    {
    }
    explicit CVXUnit(int forLoading)
        : CVXScriptObj(), username(), damage_magic(0xffff), holderId(0xffff), attachedHeroId(0xffff),
          squadId(0), shiptoboard(0xffff), foeHandle(0xffff)
    {
    }

    CVXPath* path;
    stl::string username;
    unsigned short damage_magic;
    int lastWalkingTime;
    unsigned short holderId;
    int speed;
    int speedFactor;
    int energy;
    int user;
    int repair_rate;
    int food;
    unsigned short attachedHeroId;
    unsigned short squadId;
    unsigned short squadReferenceUpperBits;
    int experience;
    int level;
    unsigned short shiptoboard;
    ConversationActorIcon* icon;
    int unitFlags;
    int lastAttackTime;
    unsigned short foeHandle;
    int attacks;
    int targetSelectionPenalty;
    int targetSelectionPenaltyUpdateTime;
    unsigned int forceIdleRequested;
    unsigned short carryAnimation;
    UnitFormationMovement* formation;
};

// Spatial visitor retaining requesting unit, supply candidates, food requirement, and player mask.
class FoodSupplySearch
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    CVXUnit* requester;
    CVXScriptObj* center;
    CVXUnit* donor;
    CVXWarehouse* warehouse;
    CVXWagon* wagon;
    int needed;
    bool hasEnoughFood;
    unsigned int playerMask;
};

// Unit feeding scheduler owning bucket lists and registration state.
class UnitFeeder
{
public:
    UnitFeeder();
    void AddUnit(CVXUnit* unit);
    void RemoveUnit(CVXUnit* unit);
    void BalanceAdjacentBuckets(unsigned int index);
    unsigned int Advance();
    void Persist(CVXPersistStream* stream);

    stl::vector<stl::list<CVXUnit*>> feedingBuckets;
    int currentQuant;
    int foodUpdateBucket;
    int healthUpdateBucket;
    int registeredUnitCount;
    int nextTick;
};
#pragma pack(pop)

void InitializeExperienceThresholds();
int ComputeArrowImpactExperienceAward(CVXMapObj* object);
int UpdateLevelFromExperience(int previousExperience, int level, int experience);
int GetLevelFromExperience(int experience);
unsigned int GetLevelExperienceThreshold(int level);
int HaveMatchingUnitAttachmentKeys(const CVXUnit* first, const CVXUnit* second);
int __stdcall ConsumeUnitFood(CVXUnit* unit);
int __stdcall UpdateUnitHealth(CVXUnit* unit);
void __stdcall ScheduleUnitFoodSearch(CVXUnit* unit);
int IsLivingUnit(CVXMapObj* object, unsigned int context);
void RegisterUnitWithAI(CVXUnit* unit);
void RegisterPositionedUnitWithAI(CVXUnit* unit, PlayerState* previousPlayer, PlayerState* currentPlayer);
unsigned int UpdateAIUnitPosition(CVXUnit* unit, int oldX, int oldY, int newX, int newY);
int UpdateAIUnitSquadForDestination(CVXUnit* unit, unsigned int x, unsigned int y);
void RefreshAIUnitSquad(CVXUnit* unit, CVXHero* hero);
void RemoveAIUnitStrengthContribution(CVXUnit* unit);
void AddAIUnitStrengthContribution(CVXUnit* unit);
int HasTrainingCommand(CVXScriptObj* object);

extern const char* g_cvxShipClassName;
extern int g_maxTrain1Level;
extern int g_levelExperienceDivider;
extern int g_healthPerLevel;
extern int g_heroHealthPerLevel;
extern const char* g_cvxWagonClassName;
extern const unsigned int kWindowInputModeMask;
extern int g_experienceThresholds[1001];
extern const int kPositiveLevelExperienceThresholds[999];
extern int g_levelExperienceTableEndBoundary;
extern int g_suppliedHealthRecoveryMultiplier;
extern int g_foodConsumptionInterval;
extern unsigned int g_foodConsumptionPeriodTicks;
extern int g_foodSearchIntervalVariation;
extern unsigned int g_unitFeederTickInterval;
extern int g_unitHealthUpdateInterval;
extern int g_starvationHealthFloorPercent;
extern int g_unitHealthUpdateAmount;
extern unsigned int g_unitHealthUpdatePeriodTicks;
extern unsigned int g_unitFeederBucketCount;
extern int g_foodSearchInterval;
extern unsigned int g_aiUnitTrackingEnabled;
