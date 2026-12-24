#pragma once
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "ui/Button.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/List.h"
#include "ui/ScrollControl.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CBitmap;
class CFont;
class CUIBkgnd;
class CUIButton;
class CUIDialog;
class CUIFrame;
class CUISList;
class CUIScroll;
class CUITextW;
class CWindow;

#pragma pack(push, 2)
class CUIComboBox : public CUIControl, virtual public CObject
{
public:
    virtual ~CUIComboBox();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void SetFlags(unsigned int flags, int redraw);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUIComboBox(CWindow* parentWindow);
    unsigned int GetSelectedIndex();
    void SetDroppedDown(int droppedDown);
    void SetSelectedIndex(unsigned int index);

    CWindow* savedModalWindow;
    CWindow* savedFocusWindow;
    CUITextW* textControl;
    CUISList* listControl;
    CUIButton* dropDownButton;
    CUIButton* auxiliaryControlId;
    CUIButton* movingControl;
    int layoutInitialized;
    CUIBkgnd* layoutOptions;
    CUIBkgnd* listFrame;
    CUIScroll* stretchControl;
    CFont* font;
    unsigned int fontOptions;
    CBitmap* buttonImage;
    CBitmap* imageOptions[4];
    CUIDialog* popupDialog;
    CUIFrame* secondaryStretchControl;
    int expandedHeight;
    unsigned int selectedIndex;
    int droppedDown;
    unsigned short colorTable[256];
};

class CVXUIPlayerComboBox : public CUIComboBox, virtual public CObject
{
public:
    virtual int HandleEvent(void* event);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void SetSelectedIndex(unsigned int index, int notify);
    CVXUIPlayerComboBox(CWindow* parentWindow, unsigned int numberPlayers);
    void RefreshPlayerList(int selection);

    unsigned int numberPlayers;
    char playerNames[2100];
};
#pragma pack(pop)

extern const char* g_comboBoxPopupClassName;
extern const char* g_uiPlayerComboBoxClassName;
