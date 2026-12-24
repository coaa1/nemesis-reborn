#pragma once
#include "stl/list.h"
#include "engine/ScriptObjectList.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXPersistStream;
class CVXScriptObj;
class ScriptObjectList;
struct WaitRule;

#pragma pack(push, 2)
// Defines the shared interface for object wait management.
class ObjectWaitService
{
public:
    virtual bool HasMatchingObjectPair(const unsigned short* subjectId, ScriptObjectList* candidates) = 0;
    virtual bool TryIssuePairedAction(const unsigned short* subjectId, ScriptObjectList* candidates) = 0;
    virtual void AddObjectPairRule(const unsigned short* first, const unsigned short* second) = 0;
    virtual bool EraseFirstMatchingShortPair(const short* first, const short* second) = 0;
    virtual int GetWaitStatus(const unsigned short* querySource, const unsigned short* queryTarget, unsigned short* objectSource, unsigned short* objectTarget) = 0;
    virtual bool HasNoReadyWaitForObjects(const unsigned short* objectSource, const unsigned short* objectTarget) = 0;
    virtual bool AllowWaitForObjects(const unsigned short* objectSource, const unsigned short* objectTarget) = 0;
    virtual void CollectWaitSources(ScriptObjectList* output) = 0;
    virtual void CollectWaitTargets(ScriptObjectList* output) = 0;
    virtual void CollectWaitTargetsForObject(CVXScriptObj* source, ScriptObjectList* output) = 0;
    virtual void Persist(CVXPersistStream* stream) = 0;
};

// A query selector pair, its selected object pair, and readiness state.
struct WaitRule
{

    int cango;
    unsigned short querySource;
    unsigned short queryTarget;
    unsigned short objectSource;
    unsigned short objectTarget;
};

// Polymorphic wait-list manager relating query pairs, object pairs, and readiness.
class WaitManager : public ObjectWaitService
{
public:
    virtual bool HasMatchingObjectPair(const unsigned short* subjectId, ScriptObjectList* candidates);
    virtual bool TryIssuePairedAction(const unsigned short* subjectId, ScriptObjectList* candidates);
    virtual void AddObjectPairRule(const unsigned short* first, const unsigned short* second);
    virtual bool EraseFirstMatchingShortPair(const short* first, const short* second);
    virtual int GetWaitStatus(const unsigned short* querySource, const unsigned short* queryTarget, unsigned short* objectSource, unsigned short* objectTarget);
    virtual bool HasNoReadyWaitForObjects(const unsigned short* objectSource, const unsigned short* objectTarget);
    virtual bool AllowWaitForObjects(const unsigned short* objectSource, const unsigned short* objectTarget);
    virtual void CollectWaitSources(ScriptObjectList* output);
    virtual void CollectWaitTargets(ScriptObjectList* output);
    virtual void CollectWaitTargetsForObject(CVXScriptObj* source, ScriptObjectList* output);
    virtual void Persist(CVXPersistStream* stream);
    bool FindMatchingObjectPair(stl::list<WaitRule>::iterator* position, CVXScriptObj* subject, ScriptObjectList* candidates, unsigned short* result);
    WaitManager() : waitRules() {}

    stl::list<WaitRule> waitRules;
};
#pragma pack(pop)

void* AllocatePairedObjectListsWithThreadState();
void InitializeWaitManager();
void DestroyWaitManager();

extern const void* const kPairedActionListVirtualTable[];
extern const char* const kPairedActionCommandName;
