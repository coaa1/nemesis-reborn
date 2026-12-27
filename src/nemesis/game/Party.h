#pragma once
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/ArmySquad.h"
#include "game/ScriptGame.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/Area.h"
#include "world/MapObject.h"

class ArmySquad;
class CVXArea;
class CVXMapObj;
class CVXPersistStream;
class CVXPersistent;
class CVXUnit;
struct ClassNameLess;
class Point32;
struct QueryMembership;
struct SavedPartySelections;
class ScriptClassDefinition;
class ScriptObjectList;
struct StoredPartyUnit;

#pragma pack(push, 2)
class CVXArmy : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXArmy();
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXArmy(unsigned int playerIndex);
    void RegisterUnit(CVXUnit* unit);
    void UnregisterUnit(CVXUnit* unit);
    int GetProperty(const char* key);
    ArmySquad* AcquireSquad();
    int GetMilitaryEvaluation();
    CVXArmy() : CVXPersistent(), squads(), classCounts()
    {
    }

    stl::vector<ArmySquad*> squads;
    stl::map<const char*, unsigned int, ClassNameLess> classCounts;
    unsigned int MilEval;
    unsigned int CivEval;
    int militaryUnitCount;
    unsigned int CivUnits;
};

// A party unit and its position before a map change.
struct StoredPartyUnit
{

    Point32 position;
    CVXUnit* unit;
};

// Ten saved selection shortcuts.
struct SavedPartySelections
{
    stl::list<CVXUnit*>& Get(unsigned int index)
    {
        switch (index)
        {
        case 0: return shortcuts[0];
        case 1: return shortcuts[1];
        case 2: return shortcuts[2];
        case 3: return shortcuts[3];
        case 4: return shortcuts[4];
        case 5: return shortcuts[5];
        case 6: return shortcuts[6];
        case 7: return shortcuts[7];
        case 8: return shortcuts[8];
        default: return shortcuts[9];
        }
    }
    SavedPartySelections()
    {
    }

    stl::list<CVXUnit*> shortcuts[10];
};

// A saved query name and whether it belongs to the group registry.
struct QueryMembership
{

    stl::string name;
    unsigned int isGroup;
};

class CVXPartyList : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void StoreQueryMemberships(CVXUnit* unit);
    void StorePartyBeforeMapChange();
    void PlacePartyAroundObject(CVXMapObj* object);
    void PlacePartyOnMap(CVXArea* area, int minimumDistance);
    CVXPartyList()
        : queryMemberships(stl::less<CVXUnit*>()), heroAttachments(stl::less<CVXUnit*>())
    {
    }

    stl::list<StoredPartyUnit> storedUnits;
    stl::map<CVXUnit*, stl::list<QueryMembership>> queryMemberships;
    SavedPartySelections savedSelections;
    stl::map<CVXUnit*, CVXUnit*> heroAttachments;
};

// A party unit and its stored position.
struct PartyUnitPosition
{

    CVXUnit* unit;
    Point32 position;
};

// The units of one saved selection shortcut.
struct PartyShortcut
{

    stl::list<CVXUnit*> units;
};
#pragma pack(pop)

void* CreateArmy();
ArmySquad* AssignUnitToSquad(CVXUnit* unit, unsigned short destinationGaika);
void CreateSingleUnitSquads(ScriptObjectList* input, stl::deque<unsigned int>** output, unsigned short squadState);
void PersistStringIntegerProperties(CVXPersistStream* archive, stl::map<const char*, unsigned int, ClassNameLess>* properties, const char* name, const char* valueTag);
void InitializePartyEmptySquadIterator();

extern const char kAreaClassName[5];
extern const char* const kPartyListRuntimeClassName;
extern const char* g_cvxArmyClassName;
extern ScriptClassDefinition* g_peacefulClassDefinition;
extern ScriptClassDefinition* g_animalClassDefinition;
