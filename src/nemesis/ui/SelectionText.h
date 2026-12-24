#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "ui/Control.h"
#include "ui/SelectionRequirement.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CBitmap;
class CWindow;
class CommandDefinition;
struct DisplaySettings;
class Rect16;
class ScriptObjectList;

#pragma pack(push, 2)
class SelectionValueBar : public CUIControl
{
public:
    virtual ~SelectionValueBar();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    SelectionValueBar(CWindow* parent);
    int GetTotalValue();

    DisplaySettings displaySettings;
    CBitmap* indicatorImage;
    unsigned char reserved[4];   // allocated by the original, never read or written
    unsigned int totalMaximumValue;
    long useSelectedObjectUnits;
    unsigned int fontResource;
};

class SelectionCaptionControl : public CUITextW
{
public:
    virtual ~SelectionCaptionControl();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    SelectionCaptionControl(CWindow* parent);
    stl::string BuildCaption();

    DisplaySettings displaySettings;
    stl::string captionCategory;
    int selectionCount;
};

class SelectionRatioText : public CUITextW
{
public:
    virtual ~SelectionRatioText();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    SelectionRatioText(CWindow* parent);

    DisplaySettings displaySettings;
    stl::string textStorage;
    int selectionCount;
};
#pragma pack(pop)

bool ReadLocalizedTextForCopiedObjectSelection(CommandDefinition* command, const ScriptObjectList* selection, stl::string* output);
