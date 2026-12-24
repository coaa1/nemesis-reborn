#pragma once
#include "stl/list.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "game/Druid.h"
#include "game/ScriptClass.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXDruid;
class CVXMapObj;
class CVXPersistStream;
class CVXSacrifice;
class CVXScriptObj;
struct SacrificeUnitTime;
class ScriptClassDefinition;

#pragma pack(push, 2)
// Packed druid identifier and unsigned time, persisted as UnitTime.
struct SacrificeUnitTime
{

    unsigned short unitId;
    unsigned int expirationTime;
};

class CVXSacrifice : public CVXScriptObj, virtual public CObject
{
public:
    virtual ~CVXSacrifice();
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXSacrifice(void* source);
    int AddDruid(CVXDruid* druid, unsigned int expirationTime);
    void RemoveDruid(CVXDruid* druid);
    void PruneDruids(unsigned int currentTime);
    int ConsumeDruidHealth(int amount, int elapsedMilliseconds);
    CVXSacrifice() : CVXScriptObj(false)
    {
    }
    explicit CVXSacrifice(unsigned int context) : CVXScriptObj(context) {}

    stl::list<SacrificeUnitTime> druids;
    int consumecount;
    int throughput;
    unsigned int empty;
};

class CVXProtectiveSacrifice : public CVXSacrifice, virtual public CObject
{
public:
    virtual ~CVXProtectiveSacrifice();
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void UpdateCoverOfMercy();
    CVXProtectiveSacrifice() : CVXSacrifice(0u) {}
    CVXProtectiveSacrifice(ScriptClassDefinition* definition) : CVXSacrifice(definition), protectedUnitIds() {}

    stl::vector<unsigned short> protectedUnitIds;
};

// Spatial protection visitor containing filtering state and collected unit identifiers.
class CoverOfMercyVisitor
{
public:
    bool ProtectUnit(CVXMapObj* object);

    unsigned int objectMask;
    unsigned int playerMask;
    stl::vector<unsigned short> protectedUnitIds;
};
#pragma pack(pop)

void* CreateSacrifice();
void* CreateProtectiveSacrifice();

extern const char* g_cvxSacrificeClassName;
extern const char* g_cvxProtectiveSacrificeClassName;
