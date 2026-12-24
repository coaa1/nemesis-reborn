#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/GlobalSpells.h"
#include "graphics/Font.h"
#include "world/Visible.h"

class CFont;
class CVXGlobalSpells;
class Point16;
class Point32;
class Rect16;
class VisibleSortNode;

#pragma pack(push, 2)
class CVXGlobalSpellsVisible : public CVXVisible, virtual public CObject
{
public:
    virtual ~CVXGlobalSpellsVisible();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXGlobalSpellsVisible(CVXGlobalSpells* owner);
    void SetHeight(int height);
    void DrawSpellEntries(void* surface, const Point32* origin);

    CVXGlobalSpells* owner;
    CFont* font;
    VisibleSortNode sortNode;
    int unscaledHeight;
};

class ViewDarkeningOverlay : public CVXVisible
{
public:
    virtual ~ViewDarkeningOverlay();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    ViewDarkeningOverlay(const Rect16* initialBounds);
    void DarkenOffsetLocalRectangle(void* surface, const Point16* offset);
    void RefreshRectangleFromMapOrigin();

    Rect16 localBounds;
    VisibleSortNode sortNode;
};
#pragma pack(pop)

void __fastcall RefreshGlobalSpellsDisplay();

extern const void* const kViewDarkeningOverlayVirtualTable[];
extern const void* const kGlobalSpellsVisibleVirtualTable[];
extern const char* const kGlobalSpellsVisibleClassToken;
extern const char kTimeAndPluralSuffix[2];
extern const char g_globalSpellTimeSeparator[4];
