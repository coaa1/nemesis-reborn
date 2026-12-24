#pragma once
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXPersistStream;
class CVXUnit;
class CVXWagon;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXWagon : public CVXUnit, virtual public CObject
{
public:
    virtual ~CVXWagon();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual CVXMapObj* CopyTo(CVXMapObj* target);
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual int CanExecuteCommand(int command);
    virtual void AccumulateLoyaltyChange(ThreadRecord* thread);
    virtual ThreadRecord* ApplyLoyaltyChange(ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXWagon(ScriptClassDefinition* definition);
    CVXMapObj* FindLoadingSource();
    void SetAmount(int amount);
    void RefreshSelection(ThreadRecord* thread);
    CVXWagon() : CVXUnit(true)
    {
    }

    int cargoAmount;
    bool captureActive;
    unsigned int cargoType;
    int loyalty;
    int accumulatedLoyaltyChange;
};

// Spatial visitor containing object mask, wagon, and selected loading source.
class WagonLoadingSourceSearch
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    CVXWagon* wagon;
    CVXMapObj* loadingSource;
};
#pragma pack(pop)

void* CreateWagon();

extern const char kMilitaryClassName[9];
extern const char g_loadAllFoodCommandName[10];
extern const char g_loadFoodCommandName[10];
extern const char g_loadAllGoldCommandName[10];
extern const char g_loadGoldCommandName[10];
extern int g_wagonLoyaltyChangeCap;
extern int g_wagonLoyaltyIncreasePerUnit;
extern int g_defaultWagonLoyalty;
extern int g_wagonLoyaltyCapInterval;
extern int g_wagonLoyaltyInterval;
extern bool g_wagonConfigurationInitialized;
