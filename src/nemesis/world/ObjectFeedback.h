#pragma once
#include "stl/list.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "game/Settlement.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXPersistStream;
class CVXSettlement;
class Point32;
class ScriptClassDefinition;
class ThreadManager;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXObjectFeedback : public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXObjectFeedback();
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void UpdateFeedback(ThreadRecord* thread);
    virtual int CanPlaceObject(CVXMapObj* object);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXObjectFeedback();
    void AddFeedbackObject(CVXMapObj* object);
    CVXMapObj* CreateFeedbackObject(Point32* position, ScriptClassDefinition* definition, int playerIndex);
    bool CanPlaceAllObjects();
    void RemoveObject(CVXMapObj* object, int destroy);
    void StartFeedbackUpdates();
    void InvokeScriptMethodOnListedObjects(int argument);
    void UpdateObjectPlacement(CVXMapObj* object, Point32* position);

    const char* placementMessage;
    stl::list<CVXMapObj*> feedbackObjects;
    unsigned int feedbackPhase;
    unsigned int feedbackPhaseIncreasing;
    unsigned int feedbackSetting;
    int placementPlayer;
    CVXSettlement* feedbackStatus;
};

class CVXConvFeedback : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXConvFeedback();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual int CanSelect(int playerId);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void FollowUnit(CVXMapObj* unit);
    void UpdateFollowingUnit(ThreadRecord* thread);
    void DestroyFeedback(ThreadRecord* thread);
    CVXConvFeedback() : CVXMapObj(false), following_unit(0xffffu)
    {
    }
    CVXConvFeedback(ScriptClassDefinition* definition, ThreadManager* manager)
        : CVXMapObj(static_cast<void*>(definition), 1u, 0u, static_cast<void*>(manager)), following_unit(0xffffu)
    {
    }

    unsigned short following_unit;
};

class CVXFeedback : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXFeedback();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual void SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible);
    virtual void OnAnimationFinished();
    virtual void UpdateVisibleObject();
    virtual int CanSelect(int playerId);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXFeedback(ScriptClassDefinition* objectDefinition);
    CVXFeedback(Point32* newPosition);
    void FollowObject(CVXMapObj* target);
    void SetOffset(int x, int y);
    void UpdateFollowing(ThreadRecord* thread);
    int StartDefaultAnimation(ThreadRecord* thread);
    CVXFeedback() : CVXMapObj(false), following_unit(0xffffu)
    {
    }

    unsigned short following_unit;
    Point32 Offset;
    int time_end;
    unsigned char isCurse;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
};
#pragma pack(pop)

void* CreateCVXFeedback();
void* CreateConvFeedback();
int ContainsFeedbackObject(CVXMapObj* object);

extern char g_settlementShipyardClassName[13];
extern const char g_unitBaseClassName[5];
extern const char* g_convFeedbackClassName;
extern int g_convFeedbackUpdateInterval;
extern const char g_feedbackClassName[9];
extern const char* g_cvxObjectFeedbackClassName;
extern const char g_settlementTooFarMessage[54];
extern const char g_settlementTooNearMessage[44];
extern const char g_buildingPointBlockedMessage[34];
extern const char g_buildingBlockedMessage[26];
extern const char g_objectBlockedMessage[24];
extern const char g_unitOnDeepWaterMessage[37];
extern const char g_buildingOnWaterMessage[36];
extern const char g_deepWaterRequiredMessage[36];
extern const char g_outsideMapMessage[21];
extern const char g_missingEntityMessage[21];
extern const char g_placeObjectMessage[20];
extern stl::list<CVXMapObj*>* g_feedbackObjectList;
