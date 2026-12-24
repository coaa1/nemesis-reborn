#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "ui/Menu.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CBitmap;
class CUITextW;
class CWindow;
class CreditsPictureWindow;
class Rect16;

#pragma pack(push, 2)
class CreditsPictureWindow : public CWindow
{
public:
    virtual ~CreditsPictureWindow();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    CreditsPictureWindow(CWindow* parent, const Rect16* bounds) : CWindow(parent, bounds, 3), image(nullptr), transparentPixelX(0xffff), transparentPixelY(0xffff), imageTimerGeneration(0) {}
    CreditsPictureWindow(CWindow* parent, const void* bounds) : CWindow(parent, bounds, 3), image(nullptr), transparentPixelX(0xffff), transparentPixelY(0xffff), imageTimerGeneration(0) {}

    CBitmap* image;
    unsigned short transparentPixelX;
    unsigned short transparentPixelY;
    unsigned int imageTimerGeneration;
};

class CVXUICreditsMenu : public CVXUIMenu, virtual public CObject
{
public:
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual const char* LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUICreditsMenu();
    const char* LoadCredits();
    void UpdateCreditsScroll(int tickIndex);

    int scrollIntervalMs;
    int pixelsPerSecond;
    int pixelsPerTick;
    CUITextW* creditsText;
    int scrollPaused;
    unsigned int textClearTimerGeneration;
    CUITextW* pictureNameInput;
    CreditsPictureWindow* pictureWindow;
};

class CreditsInputForwardingWindow : public CWindow
{
public:
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    CreditsInputForwardingWindow(CWindow* parent, const Rect16* bounds) : CWindow(parent, bounds, 3) {}
    CreditsInputForwardingWindow(CWindow* parent, const void* bounds) : CWindow(parent, bounds, 3) {}
};
#pragma pack(pop)

extern const char* g_cVXUICreditsMenuClassName;
extern const char kCreditsSectionInitialTextByte;
