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
class CVXTownHall : public CVXBuilding, virtual public CObject
{
public:
    virtual ~CVXTownHall();
    virtual void Persist(CVXPersistStream* stream);
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual int CanExecuteCommand(int command);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXTownHall() : CVXBuilding()
    {
    }
    explicit CVXTownHall(bool forLoading) : CVXBuilding(0)
    {
    }
    int GetInnId() const
    {
        return innId;
    }
    void SetInnId(int value)
    {
        innId = value;
    }
    __declspec(property(get=GetInnId, put=SetInnId)) int data;
    CVXTownHall(ScriptClassDefinition* definition) : CVXBuilding(definition), innId(-1), busy(0)
    {
    }

    int innId;
    unsigned int busy;
};
#pragma pack(pop)

void* CreateTownHall();
