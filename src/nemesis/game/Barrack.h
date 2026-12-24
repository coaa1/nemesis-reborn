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
class CVXBarrack : public CVXBuilding, virtual public CObject
{
public:
    virtual ~CVXBarrack();
    virtual void Persist(CVXPersistStream* stream);
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXBarrack() : CVXBuilding()
    {
    }
    CVXBarrack(bool forLoading) : CVXBuilding(static_cast<unsigned short>(forLoading))
    {
    }
    CVXBarrack(unsigned short forLoading) : CVXBuilding(static_cast<long>(forLoading))
    {
    }
    CVXBarrack(ScriptClassDefinition* definition) : CVXBuilding(definition)
    {
    }
};
#pragma pack(pop)

void* CreateBarrack();
int IsBarracks(CVXMapObj* object);

extern const char* g_cvxBarrackClassName;
extern const char g_barrackClassName[];
extern const char g_rBarracksClassName[];
extern const char g_cBarracksClassName[];
extern const char g_iBarracksClassName[];
extern ScriptClassDefinition* g_barrackClass;
extern ScriptClassDefinition* g_rBarracksClass;
extern ScriptClassDefinition* g_cBarracksClass;
extern ScriptClassDefinition* g_iBarracksClass;
