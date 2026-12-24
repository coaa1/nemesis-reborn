#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXBuilding;
class CVXMapObj;
class CVXPersistStream;
class Point32;
class ScriptClassDefinition;

#pragma pack(push, 2)
class CVXTeleport : public CVXBuilding, virtual public CObject
{
public:
    virtual ~CVXTeleport();
    virtual void Persist(CVXPersistStream* stream);
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual CVXMapObj* CopyTo(CVXMapObj* target);
    virtual void UpdateVisibleObject();
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXTeleport(ScriptClassDefinition* source);
    void LinkDestination(CVXTeleport* other);
    unsigned short* GetDestinationHandle(unsigned short* output);
    Point32* GetScriptStatePosition(Point32* output);
    bool HasPlayerTraversed(int playerIndex);
    CVXTeleport() : CVXBuilding(false), destinationId(0xffff)
    {
    }

    unsigned short destinationId;
    Point32 exitVector;
    int traversedPlayers;
};
#pragma pack(pop)

void* CreateTeleportForLoading();

extern const char* g_teleportClassName;
