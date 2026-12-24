#pragma once
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/DirectionLookupCache.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/PlayerState.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "world/EntityResource.h"
#include "world/Visible.h"

class CHandleObject;
class CVXBuilding;
class CVXCmd;
class CVXItem;
class CVXMapObj;
class CVXPersistStream;
class CVXScriptObj;
class CVXScriptable;
class CVXUnit;
class CVXVisibleEntity;
class CommandDefinition;
class DirectionLookupCache;
class EntityResource;
class PlayerState;
class Point32;
class ScriptClassDefinition;
struct ScriptExecutionState;
class ScriptInterpreter;
class SpatialObjectCell;
class ThreadManager;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXMapObj : public CVXScriptable, virtual public CObject
{
public:
    virtual ~CVXMapObj();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void* CreateVisibleObject();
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
    virtual bool IsVisibleTo(PlayerState* viewer);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    Point32* GetPosition(Point32* output);
    CVXUnit* AsUnit();
    CVXBuilding* AsBuilding();
    void AddFlags(unsigned int mask);
    void ClearSpatialQueryFlags(unsigned int mask);
    unsigned int ReadDefinitionExtensionWord();
    int GetSeparationDistance(CVXMapObj* other);
    CVXMapObj(ScriptClassDefinition* objectDefinition, unsigned int allocateHandle, unsigned int handleMode, ThreadManager* manager);
    int StartAnimation(int animation, Point32 destination, Point32 facing, unsigned int delay, int duration);
    int SetAnimationState(int state, int useTransition);
    void SetVisiblePosition(int x, int y);
    EntityResource* GetDefinitionData();
    void SetDirection(int x, int y);
    void FacePoint(Point32 position);
    void GetAnimationTimes(unsigned int* times);
    void RecalculateAnimationTimes();
    void ProcessAnimationThread(ThreadRecord* thread);
    int IsAnimationFinished();
    int GetAnimationState();
    int GetAnimationIndex();
    void RefreshVisibleObject();
    Point32* GetInterpolatedPosition(Point32* result);
    void ApplyPlacementEntityOccupancy();
    void UpdateVisibleDirection();
    void SetVisibleAnimation(unsigned int animation, const Point32* position);
    CVXMapObj(unsigned int forLoading) : CVXScriptable(forLoading)
    {
    }
    CVXMapObj() : CVXMapObj(0) {}
    explicit CVXMapObj(bool forLoading) : CVXScriptable(forLoading) {}
    ScriptClassDefinition* GetSelectionClass() const
    {
        return static_cast<ScriptClassDefinition*>(static_cast<void*>(definition));
    }
    int GetAnimationDestinationX() const { return animationDestination.x; }
    void SetAnimationDestinationX(int x) { animationDestination.x = x; }
    int GetAnimationDestinationY() const { return animationDestination.y; }
    void SetAnimationDestinationY(int y) { animationDestination.y = y; }
    __declspec(property(get=GetAnimationDestinationX, put=SetAnimationDestinationX)) int AnimX;
    __declspec(property(get=GetAnimationDestinationY, put=SetAnimationDestinationY)) int AnimY;
    void SetSelectionClass(ScriptClassDefinition* value)
    {
        definition = value;
    }
    int& GetAnimationOriginX() { return animationDestination.x; }
    void SetAnimationOriginX(int value) { animationDestination.x = value; }
    __declspec(property(get=GetAnimationOriginX, put=SetAnimationOriginX)) int AnimX;
    int& GetAnimationOriginY() { return animationDestination.y; }
    void SetAnimationOriginY(int value) { animationDestination.y = value; }
    __declspec(property(get=GetAnimationOriginY, put=SetAnimationOriginY)) int AnimY;
    EntityResource* GetEntityResource()
    {
        return static_cast<EntityResource*>(static_cast<void*>(GetDefinitionData()));
    }
    CVXMapObj(int forLoading) : CVXScriptable(forLoading)
    {
    }
    CVXMapObj(void* objectDefinition, unsigned int allocateHandle, unsigned int handleMode, void* manager)
        : CVXMapObj(static_cast<ScriptClassDefinition*>(objectDefinition), allocateHandle, handleMode,
                    static_cast<ThreadManager*>(manager))
    {
    }

    Point32 position;
    unsigned int dwFlags;
    SpatialObjectCell* spatialCell;
    CVXMapObj* nextInCell;
    CVXMapObj* previousInCell;
    ScriptClassDefinition* definition;
    CVXVisibleEntity* visibleObject;
    int Anim;
    Point32 direction;
    int TargetAnim;
    int TransAnim;
    unsigned int AnimStart;
    Point32 animationDestination;
    unsigned int AnimDuration;
    int animationTransitionEndTime;
    int animationMarkerTime;
};

// Script execution state referring to its context.
struct ScriptExecutionState
{

    const char* scriptName;
    ScriptInterpreter* context;
};

class CVXScriptObj : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXScriptObj();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    virtual void BeforeScriptExecution(int scriptId);
    virtual int AfterScriptExecution(unsigned int scriptIndex, unsigned int executionResult);
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual CVXMapObj* CopyTo(CVXMapObj* target);
    virtual void SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible);
    virtual void RemoveFromGame();
    virtual void OnAnimationFinished();
    virtual void UpdateVisibleObject();
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual bool IsVisibleTo(PlayerState* viewer);
    virtual void SetUserName(stl::string userName);
    virtual stl::string GetDisplayName();
    virtual unsigned int ReadOptionalInventoryBoundaryWord(const CommandDefinition* command);
    virtual int TryPayItemCost(void* item);
    virtual void RefundItemCost(void* item);
    virtual int TryActivateItem(CVXCmd* command);
    virtual unsigned char DeactivateItem(CVXCmd* command);
    virtual void Destroy();
    virtual void SetHealth(int health);
    virtual void SetPlayer(int playerIndex);
    virtual void OnAttacked(CHandleObject* attacker);
    virtual int ApplyDamage(int amount);
    virtual int AddHealth(int amount);
    virtual void OnDeath();
    virtual int IsDead();
    virtual int CanAttackTarget(CVXScriptObj* target);
    virtual bool GiveCommand(CVXCmd* command, int activate);
    virtual bool AddCommand(CVXCmd* command, unsigned int insertAfterCurrent);
    virtual void ClearCommands(bool includeCurrent);
    virtual void RecalculateStats();
    virtual Point32* GetTargetPosition(Point32* output);
    virtual void AddToGame();
    virtual int GetSelectionCircleColor();
    virtual void SetDebug(int enabled);
    virtual int CanExecuteCommand(int command);
    virtual void DisableCommand(int command);
    virtual void EnableCommand(int command);
    virtual void* ResolveContainingObject();
    virtual bool AddInventoryItem(CVXItem* item);
    virtual bool AddItem(CVXItem* item);
    virtual void RemoveItemAt(unsigned int index, int mode);
    virtual CVXItem* GetItem(unsigned int index);
    virtual unsigned int FindInventoryItem(CVXItem* item);
    virtual unsigned int FindInventoryItemByName(const char* name);
    virtual bool ReplaceInventoryItem(unsigned int index, CVXItem* replacement);
    virtual unsigned int GetItemCount();
    virtual unsigned int GetItemCapacity();
    virtual void DropItem(int index, Point32 position);
    virtual void DropAllItems(bool filterItems, Point32 position);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXScriptObj(unsigned int argument);
    unsigned int GetPlayerMask();
    void RestartFoodSearchDelay();
    void RunFlaggedInventoryItemScripts(unsigned short subjectHandle, CVXMapObj* target);
    CVXScriptObj(void* source);
    void SearchForEnemyUnit(ThreadRecord* thread);
    const char* GetName();
    int GetCommandCount();
    int SetName(const char* name);
    void SetVisible(int show);
    void SetAction(int action);
    void RemoveCommand(unsigned int index);
    CVXCmd* GetCommand(int index);
    int FindCommandIndexById(int id);
    void RunBehaviorScript(int scriptId, int restarting);
    void StartCurrentCommand(int finishedScriptId, unsigned int result);
    void NotifyKillScripts(CVXScriptObj* target);
    int IsInAttackRange(CVXMapObj* other);
    int IsInSight(CVXMapObj* other);
    unsigned int SumBaseAndReferencedAnimationTiming(int unused);
    int CanAttackTargetInRange(CVXScriptObj* target);
    bool IsEnemy(CVXScriptObj* other);
    int GetDistanceToPoint(int x, int y);
    int IsPointInAttackRange(int x, int y);
    int IsPointInSight(int x, int y);
    void RunInventoryAddCallbacks();
    bool IsObjectCommandAllowed(const char* command, CVXScriptObj* target);
    unsigned int CheckPointCommandAllowed(const char* command, Point32* point);
    void PlaySoundIfVisible(const char* soundName);
    void ScheduleAnimationThread(unsigned int time);
    void StopAnimation();
    void SetVisibleMovingAnimation(unsigned int animation, unsigned int startTime, int startX, int startY, int endX, int endY, unsigned int duration);
    ThreadRecord* SuspendScript(unsigned int scriptIndex);
    ThreadRecord* ResumeScript(unsigned int scriptIndex);
    CVXScriptObj() : CVXMapObj(0), name(0xffff) {}
    CVXScriptObj(bool useDefaultMapConstructor) : CVXMapObj(0), name(0xffff) {}
    ScriptExecutionState* GetScriptThreadState(unsigned int scriptIndex)
    {
        return CVXScriptable::GetScriptThreadState(scriptIndex);
    }
    int GetMeleeDefense() const { return defenseByAttackMode[0]; }
    void SetMeleeDefense(int defense) { defenseByAttackMode[0] = defense; }
    int GetRangedDefense() const { return defenseByAttackMode[1]; }
    void SetRangedDefense(int defense) { defenseByAttackMode[1] = defense; }
    __declspec(property(get=GetMeleeDefense, put=SetMeleeDefense)) int defensemelee;
    __declspec(property(get=GetRangedDefense, put=SetRangedDefense)) int defenserange;

    PlayerState* player;
    unsigned int debugGeneration;
    stl::list<unsigned int> disabledCommands;
    unsigned short name;
    stl::deque<CVXCmd*> commands;
    unsigned int cmdenabled;
    unsigned int Died;
    int health;
    int maxhealth;
    int sight;
    int range;
    int minrange;
    int minattack;
    int maxattack;
    int attackRating;
    int defenseByAttackMode[2];
    stl::string method;
    unsigned int progressstarttime;
    unsigned int progressfinishtime;
    int action;
    stl::vector<CVXItem*> inventory;
};

// Script animation index and facing coordinates.
struct ScriptAnimationCommand
{

    unsigned short objectHandle;
    unsigned int objectOffset;
    unsigned int animation;
    Point32 facing;
};
#pragma pack(pop)

void* CreateMapObjectWithContainersAndSentinels();
void* CreateMapObjectWithAdditionalDispatchLayer();
void* CreateScriptObj();
void* CreateMapObjectWithBaseDispatch();
int IsNullOrDead(CVXScriptObj* object);
void ConvertEntityOffsetsToWorldPoints(Point32* points, int count, int originX, int originY);
int InitializeInvalidPosition();
void LatchOnceFlag();

extern const char g_itemHolderClassName[14];
extern const char kStandPositionMethod[15];
extern const char kFishClassName[5];
extern const char* const kMapObjectClassToken;
extern DirectionLookupCache g_directionLookupCache;
extern int g_showHealthBars;
extern int g_commandQueueAdvanceSuppression;
extern int g_deferredObjectDestruction;
extern unsigned int g_commandInterruptionScriptMode;
extern ScriptClassDefinition* g_unitCategory;
extern ScriptClassDefinition* g_peasantAmbientCategory;
extern ScriptClassDefinition* g_shipLCategory;
extern ScriptClassDefinition* g_shipSCategory;
extern unsigned char g_onceLatchFlags;
extern Point32 g_invalidPosition;
extern const int kInvalidPositionY;
extern stl::string g_commandParameterOverride;
extern stl::string g_rolloverTextOverride;
extern unsigned int g_mapObjectPositionChecksum;
extern int g_scriptObjectLifecycleSuppressed;
