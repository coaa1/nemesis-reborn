#pragma once
#include "base/Object.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXBuilding;
class CVXMapObj;
class CVXPersistStream;
class ScriptClassDefinition;

#pragma pack(push, 2)
class CVXOutpost : public CVXBuilding, virtual public CObject
{
public:
    virtual ~CVXOutpost();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual int CanExecuteCommand(int command);
    virtual void CreateTowers(unsigned int argument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXOutpost(ScriptClassDefinition* definition);
    CVXOutpost() : CVXBuilding() {}
};
#pragma pack(pop)

void* CreateBuildingVariantWithReservedNameBuffer();

extern const char* g_outpostClassName;
