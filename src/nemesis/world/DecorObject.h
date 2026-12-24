#pragma once
#include "stl/string.h"
#include "base/Object.h"
#include "world/MapObject.h"
#include "world/Visible.h"

class CVXMapObj;
class CVXPersistStream;
class CVXVisible;
struct DecorObjectIterator;
class Point32;
class ScriptClassDefinition;
struct VisibleObjectList;
class VisibleSortNode;

#pragma pack(push, 2)
class CVXDecorObj : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXDecorObj();
    virtual void Persist(CVXPersistStream* stream);
    virtual void* CreateVisibleObject();
    virtual int CanSelect(int playerId);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXDecorObj(ScriptClassDefinition* objectDefinition);
    CVXDecorObj() : CVXMapObj(0u) {}
};

// Cursor used to iterate the visible object registry.
struct DecorObjectIterator
{

    VisibleSortNode* node;
};

// Owns visible objects registered through an intrusive list of sort nodes.
struct VisibleObjectList
{
    ~VisibleObjectList();
    VisibleObjectList() : head(nullptr), tail(nullptr)
    {
    }

    VisibleSortNode* head;
    VisibleSortNode* tail;
};

// A visible registry chain entry with its owning bucket.
struct DecorRegistryEntry
{

    DecorRegistryEntry* next;
    DecorRegistryEntry* previous;
    CVXVisible* object;
    int retired;
    VisibleObjectList* bucket;
};
#pragma pack(pop)

VisibleSortNode* __stdcall ReadDecorEntryWord(const DecorObjectIterator* iterator);
void __stdcall FreeDecorEntryStorage(void* storage);
bool __stdcall IsNonzero(const DecorObjectIterator* iterator);
const char* LoadDecorDefinitions(const char* filename);
void RegisterExitCallbackMarker();
void MarkExitCallbackEntered();
Point32* GetDecorPositionOffset(Point32* result, unsigned int decorCode);

extern const char* g_decorObjectClassName;
extern unsigned char g_exitCallbackEntryFlags;
extern stl::string g_decorGroups[256];
extern stl::string g_decorSubgroups[256];
extern unsigned int g_loadedDecorTypes[256];
extern unsigned int g_entityTileResourceIds[256][64];
extern int g_loadedDecorSeason;
extern int g_decorDefinitionsLoaded;
