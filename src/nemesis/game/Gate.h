#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/SpatialCoverage.h"

class CVXBuilding;
class CVXGate;
class CVXMapObj;
class CVXPersistStream;
class CVXUnit;
class Point32;
class ScriptClassDefinition;
class SpatialBitSaveCursor;

#pragma pack(push, 2)
class CVXGate : public CVXBuilding, virtual public CObject
{
public:
    virtual ~CVXGate()
    {
    }
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual void UpdateVisibleObject();
    virtual void OnBroken();
    virtual void RefreshAppearance();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXGate(ScriptClassDefinition* definition);
    int IsOpened();
    Point32* GetPassageStart(Point32* result);
    Point32* GetPassageEnd(Point32* result);
    void UpdateGrilleMovement(void* context);
    void SaveAndBlockPassage();
    void RestoreSavedPassageBits();
    int IsPassable();
    int HasEmptyPathToSettlementDestination(CVXUnit* unit);
    CVXGate() : CVXBuilding(false)
    {
    }
    static void SaveAndSetSpatialBitsAlongLine(int startX, int startY, int endX, int endY,
                                              stl::vector<unsigned char>** history)
    {
        SpatialBitSaveCursor cursor;
        cursor.history = *history;
        ::SaveAndSetSpatialBitsAlongLine(startX, startY, endX, endY, &cursor);
    }

    unsigned int state;
    int grilley;
    unsigned int enemiesaround;
    unsigned int friendsaround;
    int vtmovestart;
    int vtmovetime;
    int cmovestart;
    int cmovedist;
    unsigned int bmovestarted;
    unsigned int bPassAplied;
    stl::vector<unsigned char> savedPassability;
    unsigned int bFirstInit;
};

// Spatial search context containing an object mask and gate receiving presence flags.
class GateLookAroundVisitor
{
public:
    int VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    CVXGate* gate;
};
#pragma pack(pop)

void* CreateGate();
