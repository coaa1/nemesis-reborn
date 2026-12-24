#pragma once
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/TextParsing.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/Image.h"
#include "ui/Control.h"
#include "ui/Window.h"
#include "platform/Win32.h"

class CBitmap;
class CFont;
class CImage;
class CMemoryDC;
class CUISList;
class CWindow;
struct IniColor;
struct ListEntry;
class Point16;
class Rect16;

#pragma pack(push, 2)
class CUISList : public SelectableListControl, virtual public CObject
{
public:
    virtual ~CUISList();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void DrawItem(unsigned int index, void* context, const Rect16* bounds);
    virtual void SetItemSelected(unsigned int index, int select, int notify, int invalidateItem);
    virtual int IsItemSelected(int index);
    virtual void GetItemSize(unsigned int index, Point16* size);
    virtual const char* InsertItem(const char* text, CBitmap* image, unsigned int itemData, unsigned int valueE, unsigned int index, int notify);
    virtual int RemoveItems(unsigned int first, unsigned int amount, int resize);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    const char* GetItemBounds(unsigned int index, Rect16* bounds);
    CUISList(CWindow* parent, const Rect16* bounds, int flags, int id, int target, int scrollId, int width, int height);
    unsigned int FindFirstSelectedItem();
    unsigned int SelectOnlyItem(unsigned int selectedIndex, unsigned int notify, unsigned int invalidateItem);

    ListEntry* items;
    unsigned int itemCapacity;
    unsigned int itemGrowth;
    short imageSpacing;
    short textSpacing;
    CFont* font;
    CFont* alternateFont;
    IniColor fontColors[8];
    unsigned int textColors[8];
    IniColor itemBackgroundColors[8];
    unsigned int textBackgroundColors[8];
    void (*drawRowCallback)(CUISList*, int, void*, void*);
    void (*measureItemCallback)(CUISList*, int, Point16*);
    void (*destroyItemCallback)(CUISList*, ListEntry*);
};

// Packed list item containing text, image, flags, and two unidentified values.
struct SListItem
{

    const char* text;
    CImage* image;
    unsigned short flags;
    SYSTEMTIME* modificationTime;
    char* noteKey;
};
#pragma pack(pop)

void DrawCenteredNarrowListItem(CUISList* list, int index, void* surface, void* bounds);
void MeasureNarrowListItem(CUISList* list, int index, Point16* extent);
void DrawCenteredWideListItem(CUISList* list, int index, void* surface, void* bounds);
void DrawLeftAlignedWideListItem(CUISList* list, int index, void* surface, void* bounds);
void MeasureWideListItem(CUISList* list, int index, Point16* extent);
void DrawListItem(CUISList* list, int index, void* surface, void* bounds);
void MeasureListItem(CUISList* control, int index, Point16* extent);
void DrawWrappedListItem(CUISList* control, int index, CMemoryDC* surface, const Rect16* bounds);
void MeasureWrappedListItem(CUISList* control, int index, Point16* extent);
void SelectListItem(CUISList* control, unsigned int selectedItem, int ensureVisible);
int SelectListItemByText(CUISList* list, const char* text, unsigned int selectionFlags, unsigned int notify);
int SelectListItemByDataString(CUISList* list, const char* key, unsigned int selectionFlags, unsigned int notify);
