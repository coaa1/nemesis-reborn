#pragma once
#include "stl/list.h"
#include "engine/ThreadManager.h"
#include "world/MapObject.h"

class CVXMapObj;
class ObjectHighlightTask;

#pragma pack(push, 2)
class ObjectHighlightTask : public CVXThreadable
{
public:
    virtual ~ObjectHighlightTask();
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    ObjectHighlightTask(unsigned int interval, unsigned int refreshLimit);

    unsigned short targetObjectId;
    int refreshIteration;
    unsigned int highlightKind;
    unsigned int refreshInterval;
    int refreshLimit;
};

// Provisional owning list of object highlight entries indexed by target identifier.
class ObjectHighlightList
{
public:
    int FindByTargetId(short targetId, unsigned int* outValue, unsigned int* outIndex);
    void RemoveByTargetId(short targetId);
    void SetObjectHighlight(CVXMapObj* target, unsigned int kind, unsigned int interval, unsigned int brightness);
    ~ObjectHighlightList() {}
    void Destroy()
    {
        for (ObjectHighlightTask*& task : entries)
        {
            delete task;
            task = nullptr;
        }
        entries.~list();
    }
    // Destroy() already ends the life of the entries, so only the storage is left to release.
    static void Destroy(ObjectHighlightList* highlights)
    {
        if (highlights)
        {
            highlights->Destroy();
            ::operator delete(highlights);
        }
    }

    stl::list<ObjectHighlightTask*> entries;
};
#pragma pack(pop)

void ApplyObjectHighlightSettings(CVXMapObj* object);
