#pragma once
#include "base/Geometry.h"
#include "graphics/VXImage.h"
#include "ui/Control.h"
#include "ui/SelectionRequirement.h"
#include "ui/Window.h"

class CUIButton;
class CUIControl;
class CUIImgButton;
class CUITextW;
class CVXImage;
class CVXUIBmpScrollCtl;
class CVXUIMenuBack;
class CWindow;
struct DisplayFlagDefinition;
struct DisplaySettings;
class ItemInventoryControl;
class QueuedActionControl;
class Rect16;
class SelectionBoundActionControl;
class SelectionGroupPanel;
class SelectionPortraitControl;
class SelectionRequirement;
class SelectionSplitActionControl;
class SelectionValueBar;
class TemplatePropertyReader;

#pragma pack(push, 2)
class SelectionPortraitControl : public CUIControl
{
public:
    virtual ~SelectionPortraitControl();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    SelectionPortraitControl(CWindow* parent)
        : CUIControl(parent, nullptr, 2, 0, 0, nullptr), backImage(nullptr)
    {
    }

    SelectionRequirement displaySettings;
    CVXImage* backImage;
};
#pragma pack(pop)

unsigned int ReadDisplayFlags(TemplatePropertyReader* reader);
void LoadDisplaySettingsFromProperties(DisplaySettings* settings, TemplatePropertyReader* reader);
const char* LoadSelectionHealthFromProperties(QueuedActionControl** output, CWindow* parent, TemplatePropertyReader* reader);
void SubmitDisplayResourceReferences(SelectionBoundActionControl* control);
const char* LoadBuildingQueueFromProperties(SelectionBoundActionControl** output, CWindow* parent, TemplatePropertyReader* reader);
void SubmitResourceReferencesAndDestroyOwnedObject(SelectionGroupPanel* control);
const char* LoadUIHolderFromProperties(SelectionGroupPanel** output, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadIconFromProperties(CWindow** output, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadDisplayConfiguredControlFromProperties(CWindow** output, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadDisplayConfiguredTextControlFromProperties(CUITextW** output, CWindow* parent, TemplatePropertyReader* reader);
void SubmitOffsetResourceReference(CUIControl* control);
void DestroyAndClearOwnedObject(SelectionPortraitControl* control);
const char* LoadSelectionPortraitFromProperties(SelectionPortraitControl** output, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadSelectionCaptionProperties(CUITextW** output, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadSelectionRatioProperties(CUITextW** output, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadSelectionValueBarFromProperties(CWindow** output, CWindow* parent, TemplatePropertyReader* reader);
void SubmitPairedOffsetResourceReferences(SelectionValueBar* control);
const char* LoadUIPlayerComboBoxFromProperties(CWindow** output, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadUIBmpScrollCtlFromProperties(CVXUIBmpScrollCtl** control, CWindow* parent, TemplatePropertyReader* config);
void SubmitEmbeddedResourceReference(CVXUIBmpScrollCtl* control);
const char* LoadLocalizedUITextWFromProperties(CUITextW** control, CWindow* parent, TemplatePropertyReader* config);
const char* LoadLocalizedUIImgButtonFromProperties(CUIImgButton** control, CWindow* parent, TemplatePropertyReader* config);
const char* LoadLocalizedButtonProperties(CUIButton** control, CWindow* parent, TemplatePropertyReader* config);
const char* LoadBuildingQueueControlFromProperties(ItemInventoryControl** control, CWindow* parent, TemplatePropertyReader* config);
void SubmitAdjacentResourceReferences(ItemInventoryControl* control);
const char* LoadPairedIdDisplayControlProperties(SelectionSplitActionControl** control, CWindow* parent, TemplatePropertyReader* config);
const char* LoadUIMenuBackFromProperties(CVXUIMenuBack** output, CWindow* parent, TemplatePropertyReader* properties);

extern const char* g_iniInvalidIntegerError;
extern const char kSymbolAndTranslationKeySeparator[2];
extern DisplayFlagDefinition g_displayFlagDefinitions[];
