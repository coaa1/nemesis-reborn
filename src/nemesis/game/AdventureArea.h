#pragma once
#include "stl/deque.h"
#include "stl/string.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/Area.h"
#include "world/MapObject.h"

class CVXArea;
class CVXMapObj;
class CVXPersistStream;
class ScriptClassDefinition;
class ScriptObjectList;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXAdvArea : public CVXArea, virtual public CObject
{
public:
    virtual ~CVXAdvArea()
    {
    }
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual void CheckMapTransition(ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    unsigned int ContainsObject(CVXMapObj* object, unsigned int player, stl::deque<void*>* candidates);
    ScriptObjectList* FilterObjects(ScriptObjectList* objects, unsigned int player);
    CVXAdvArea(ScriptClassDefinition* definition);
    CVXAdvArea() : CVXArea(static_cast<unsigned short>(0)), NextMap(), TargetArea()
    {
    }

    stl::string NextMap;
    stl::string TargetArea;
    unsigned int bEnabled;
};
#pragma pack(pop)

void* CreateAdvArea();

extern const char* const kAdventureAreaClassName;
