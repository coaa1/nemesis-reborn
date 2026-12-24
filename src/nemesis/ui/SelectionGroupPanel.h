#pragma once
#include "stl/hash_map.h"
#include "stl/list.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "graphics/VXImage.h"
#include "ui/QueuedActionControl.h"
#include "ui/SelectionRequirement.h"
#include "ui/Window.h"

class CBitmap;
class CVXImage;
class CVXMapObj;
class CVXUnit;
class CWindow;
struct QueueDisplayItem;
class ScriptClassDefinition;
class ScriptObjectList;
class SelectionGroupEntry;
class SelectionRequirement;

#pragma pack(push, 2)
// Hash-table value retaining representative unit or definition and aggregate list node.
class SelectionGroupEntry
{
public:
    SelectionGroupEntry(const SelectionGroupEntry& source);
    SelectionGroupEntry() {}

    CVXUnit* representativeUnit;
    ScriptClassDefinition* definition;
    unsigned int aggregateValues[3];
    stl::list<QueueDisplayItem>::iterator groupNode;
};

class SelectionGroupPanel : public QueuedActionControl
{
public:
    virtual ~SelectionGroupPanel();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual const char* GetText(int unused);
    virtual void DrawItem(void* renderer, const QueueDisplayItem* item, int x);
    virtual void HandleItemEvent(unsigned int index, unsigned int event);
    SelectionGroupPanel(CWindow* parent);
    stl::hash_map<unsigned int, SelectionGroupEntry>::iterator AddGroup(CVXUnit* unit, unsigned int flags, unsigned int key);
    void ApplyGroupSelection();

    SelectionRequirement displaySettings;
    CVXImage* backImage;
    CBitmap* noSelectionFrameImage;
    CBitmap* selectionFrameImage;
    char selectionChanged[256];
    stl::hash_map<unsigned int, SelectionGroupEntry> groups;
};
#pragma pack(pop)

bool CollectSelectionGroupMembers(ScriptObjectList* members);
CVXMapObj* __fastcall FilterObjectByGroupMembershipBit(CVXMapObj* object);
