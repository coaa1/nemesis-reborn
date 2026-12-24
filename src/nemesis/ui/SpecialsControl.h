#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "ui/Button.h"
#include "ui/Control.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CBitmap;
class CUIButton;
class CUIControl;
class CUITextW;
class CVXUnit;
class CWindow;
class Rect16;
class SpecialDisplayEntry;

#pragma pack(push, 2)
// Special display resource, localization key, help topic, and two unidentified integers.
class SpecialDisplayEntry
{
public:
    SpecialDisplayEntry();

    CBitmap* imageResource;
    stl::string textKey;
    stl::string helpTopic;
    int firstConfiguredValue;
    int secondConfiguredValue;
};

class CVXUISpecials : public CUIControl, virtual public CObject
{
public:
    virtual ~CVXUISpecials();
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUISpecials(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id, unsigned long notificationTargetId, void (__cdecl *cleanup)(CUIControl*));
    void Hide();
    void SetUnit(CVXUnit* unit);
    const char* LoadFromFile(const char* filename);

    stl::map<int, SpecialDisplayEntry> specialEntries;
    CUIButton* primaryIconButton;
    CUIButton* secondaryIconButton;
    CUITextW* primaryText;
    CUITextW* secondaryText;
    CUITextW* displayState;
    Rect16 primaryDisplayBounds;
    Rect16 secondaryDisplayBounds;
    SpecialDisplayEntry* primarySpecial;
    SpecialDisplayEntry* secondarySpecial;
};
#pragma pack(pop)

unsigned int __stdcall GetUnitSpecialIds(CVXUnit* unit);
void __stdcall ConfigureSpecialDisplay(CUIButton* icon, CUITextW* text, Rect16* bounds, const SpecialDisplayEntry* entry);
bool ParseSpecialDisplayEntry(const char* text, SpecialDisplayEntry* entry);

extern const char* g_cvxUISpecialsClassName;
extern unsigned int g_specialUnitFlagMasks[13];
extern int g_specialHelpTriggerArmed;
extern unsigned int g_specialHelpStartTime;
