#pragma once
#include "base/Geometry.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CRLCache;
class CUIBkgnd;
class CUIButton;
class CUIComboBox;
class CUIControl;
class CUIDarkFrame;
class CUIFrame;
class CUIImgButton;
class CUISList;
class CUIScroll;
class CUITextW;
class CWindow;
struct ControlDefinitionHandler;
class InterfaceDialog;
class Rect16;
class RepeatingScrollControl;
struct StyleEntry;
class TemplatePropertyReader;

#pragma pack(push, 2)
class ComboBoxPopupDialog : public InterfaceDialog
{
public:
    virtual ~ComboBoxPopupDialog();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    ComboBoxPopupDialog(CWindow* parent, CUIComboBox* owner)
        : InterfaceDialog(parent), comboBox(owner), openedOnPress(false), suppressRelease(false)
    {
    }

    CUIComboBox* comboBox;
    bool openedOnPress;
    bool suppressRelease;
};
#pragma pack(pop)

int ParseStyleFlags(const char* text, unsigned int* styles, const StyleEntry* entries);
int LoadPropertyResource(TemplatePropertyReader* reader, const char* name, unsigned int resourceType, unsigned int* result);
int LoadPropertyImageWithCoordinates(TemplatePropertyReader* reader, const char* name, void* image, short* coordinates);
const char* LoadWindowAndChildObjects(CWindow* window, TemplatePropertyReader* reader, void (*callback)(CWindow*, TemplatePropertyReader*, const char*), const ControlDefinitionHandler* handlers);
const char* LoadWindowProperties(CWindow** window, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadControlProperties(CWindow** control, CWindow* parent, TemplatePropertyReader* reader);
const char* LoadDialogProperties(CWindow** dialog, CWindow* parent, TemplatePropertyReader* reader);
void VisitOptionalResourceSlot(CUIButton* button);
const char* LoadButtonProperties(CUIButton** button, CWindow* parent, TemplatePropertyReader* reader);
void VisitAdjacentResourceSlots(RepeatingScrollControl* control);
const char* LoadScrollProperties(RepeatingScrollControl** control, CWindow* parent, TemplatePropertyReader* reader);
void VisitMixedCategoryResourceSlots(CUIComboBox* control);
const char* LoadUIComboBoxFromProperties(CWindow** output, CWindow* parent, TemplatePropertyReader* properties);
const char* LoadUIImgButtonFromProperties(CUIImgButton** output, CWindow* parent, TemplatePropertyReader* properties);
void VisitOptionalExtendedResourceSlot(CUIControl* control);
const char* LoadUIFrameFromProperties(CUIFrame** output, CWindow* parent, TemplatePropertyReader* properties);
void LoadUIBkgndFromProperties(CUIBkgnd** output, CWindow* parent, TemplatePropertyReader* properties);
const char* LoadUIDarkFrameFromProperties(CUIDarkFrame** output, CWindow* parent, TemplatePropertyReader* properties);
void VisitOptionalUnalignedResourceSlot(CUIScroll* scroll);
const char* LoadUIScrollFromProperties(CUIScroll** output, CWindow* parent, TemplatePropertyReader* properties);
void VisitOptionalPairedResourceSlots(CUISList* list);
const char* LoadUISListFromProperties(CUISList** output, CWindow* parent, TemplatePropertyReader* properties);
const char* LoadUITextWFromProperties(CUITextW** output, CWindow* parent, TemplatePropertyReader* properties);

extern const char kControlSectionOpening[3];
extern CRLCache* g_resourceManager;
extern int g_logExpandedProperties;
