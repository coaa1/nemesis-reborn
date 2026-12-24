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
class CVXTavern : public CVXBuilding, virtual public CObject
{
public:
    virtual ~CVXTavern();
    virtual void Persist(CVXPersistStream* stream);
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual int CanExecuteCommand(int command);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXTavern(ScriptClassDefinition* definition) : CVXBuilding(definition) {}
    CVXTavern() : CVXBuilding()
    {
    }
};
#pragma pack(pop)

void* CreateTavern();

extern const char* const kTavernRuntimeClassName;
