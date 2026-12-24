#pragma once
#include "resource/Browseable.h"
#include "ui/List.h"
#include "ui/PropertyDialog.h"
#include "world/MapObject.h"

class CBrowseable;
class CBrowser;
class CUIAdvBrowseable;
class CUISList;
class CUITreeBrowseable;
class CVXMapObj;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class ItemSearchEntry : public CUIAdvBrowseable
{
public:
    virtual ~ItemSearchEntry();
    virtual void CreatePropertyDialog();
    ItemSearchEntry(const char* title) : CUIAdvBrowseable(title, "EditorIni/AdvItemsLocator.ini", nullptr, 1)
    {
        ReplaceStoredText("ItemsLocator");
    }
};

class ItemsLocatorDialog : public UpdatingPropertyDialog
{
public:
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    ItemsLocatorDialog(int context, int owner, int duration) : UpdatingPropertyDialog(context, owner, duration)
    {
    }
    ItemsLocatorDialog(unsigned short* context, CBrowseable* owner) : UpdatingPropertyDialog(reinterpret_cast<int>(context), reinterpret_cast<int>(owner), 500)
    {
    }
    ItemsLocatorDialog(unsigned int context, CBrowseable* owner) : UpdatingPropertyDialog(context, reinterpret_cast<int>(owner), 500)
    {
    }
};

// Spatial visitor containing an object mask and destination item list.
class ItemLocatorVisitor
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    CUISList* list;
};
#pragma pack(pop)

void AddItemsLocator(CBrowser* owner, CUITreeBrowseable* parent);

extern const char kItemsLocatorTitle[6];
