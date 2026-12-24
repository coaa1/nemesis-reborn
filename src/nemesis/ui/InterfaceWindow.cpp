#include "ui/InterfaceWindow.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Object.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "ui/BasicGame.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/HelpViewer.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"
#include "world/RandomMapGenerator.h"

#include "stl/list.h"
#include "stl/string.h"

namespace
{
const unsigned int interfaceUpdateNotification = 0x17050001;
const unsigned int firstInterfaceNotification = 0x17050000;
const unsigned int lastInterfaceNotification = 0x170500ff;
const unsigned int windowFlagTwo = 2;
const unsigned int defaultUpdateInterval = 200;
const unsigned int helpIdleDelay = 500;
const unsigned int activityMessage = 1;
const unsigned int controlHelpMessage = 0x8001;
const unsigned int clearHelpMessage = 0x8002;
const unsigned int upperInterfaceHelpMessage = 0x121;
const unsigned int firstForwardedKeyMessage = 0x201;
const unsigned int lastForwardedKeyMessage = 0x205;
const unsigned int registeredWindowFlag = 2;
constexpr unsigned int kVisibleWindowFlag = 2;
constexpr unsigned int kFadeOutWindowFlag = 0x100;
constexpr unsigned int kChildShownNotification = 0x17050001;
constexpr unsigned int kInputIdleDelay = 500;

enum
{
    OpaqueFadeLevel = 256,
    WindowVisibleFlag = 2,
    ColorChannelMask = 31,
    ColorChannelBits = 5,
    FadeFractionBits = 8,
    CoordinateBits = 16
};

unsigned int CalculateFadeLevel(unsigned int startLevel, unsigned int elapsed, bool fadingIn)
{
    const unsigned int distance = fadingIn ? OpaqueFadeLevel - startLevel : startLevel;
    if (static_cast<int>(elapsed) < 0)
        elapsed = 0;
    else if (static_cast<int>(elapsed) > static_cast<int>(distance))
        elapsed = distance;
    return fadingIn ? startLevel + elapsed : startLevel - elapsed;
}

unsigned int PackCoordinatePair(short low, short high)
{
    return static_cast<unsigned short>(low)
        | (static_cast<unsigned int>(static_cast<unsigned short>(high)) << CoordinateBits);
}

void DarkenBitmapArea(CBitmap* bitmap, const Rect16& area, unsigned int level)
{
    LockMemory(bitmap->pixelsHandle);
    int width = static_cast<short>(area.right - area.left + 1);
    const int availableWidth = bitmap->width - area.left;
    if (width >= availableWidth)
        width = availableWidth;
    int height = static_cast<short>(area.bottom - area.top + 1);
    const int availableHeight = bitmap->height - area.top;
    if (availableHeight < height)
        height = availableHeight;
    const int packedLeftTop = static_cast<int>(PackCoordinatePair(area.left, area.top));
    const unsigned int packedTopRight = PackCoordinatePair(area.top, area.right);
    while (height != 0)
    {
        --height;
        unsigned short* pixels = static_cast<unsigned short*>(
            bitmap->GetPixelAddress(packedLeftTop, static_cast<int>(packedTopRight + height)));
        for (int count = static_cast<short>(width); count != 0; --count)
        {
            const unsigned int pixel = *pixels;
            const unsigned int red = (((pixel >> (2 * ColorChannelBits)) & ColorChannelMask) * level)
                >> FadeFractionBits;
            const unsigned int green = (((pixel >> ColorChannelBits) & ColorChannelMask) * level)
                >> FadeFractionBits;
            const unsigned int blue = ((pixel & ColorChannelMask) * level) >> FadeFractionBits;
            *pixels++ = static_cast<unsigned short>(
                (red << (2 * ColorChannelBits)) | (green << ColorChannelBits) | blue);
        }
    }
    UnlockMemory(bitmap->pixelsHandle);
}
}

void __fastcall DestroyInterfaceWindowSubobject(InterfaceDialog* window)
{
    window->InterfaceDialog::~InterfaceDialog();
}

void InitializeInterfaceWindowRegistry()
{
    new (&g_registeredInterfaceWindows) stl::list<CVXInterfaceWnd*>();
    atexit(DestroyInterfaceWindowRegistry);
}

void DestroyInterfaceWindowRegistry()
{
    if (g_interfaceWindowRegistryDestroyed & 1)
        return;

    g_interfaceWindowRegistryDestroyed |= 1;
    g_registeredInterfaceWindows.~list();
}

void ClearRegisteredWindowFlag()
{
    for (InterfaceDialog* window : g_registeredInterfaceWindows)
        window->ModifyFlags(registeredWindowFlag, 0, true);
}

void SetRegisteredWindowFlag()
{
    for (InterfaceDialog* window : g_registeredInterfaceWindows)
        window->ModifyFlags(0, registeredWindowFlag, true);
}

void DestroyRegisteredInterfaceWindows()
{
    while (!g_registeredInterfaceWindows.empty())
        delete g_registeredInterfaceWindows.front();

    g_registeredInterfaceWindows.clear();
}

int CVXInterfaceWnd::Initialize()
{
    g_eventDispatcher->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(this), interfaceUpdateNotification);
    int status = InterfaceDialog::Initialize();

    if (initiallyVisible)
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
            child->ModifyFlags(windowFlagTwo, 0, true);
        ModifyFlags(windowFlagTwo, 0, true);
        initiallyVisible = 1;
    }
    else
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
            child->ModifyFlags(0, windowFlagTwo, true);
        ModifyFlags(0, windowFlagTwo, true);
        initiallyVisible = 0;
    }

    PostNotification(this, interfaceUpdateNotification, 0, 0, updateInterval);
    return status;
}

const char* CVXInterfaceWnd::GetClassName()
{
    return g_cvxInterfaceWndClassName;
}

void* CVXInterfaceWnd::CastTo(const char* className)
{
    if (className == g_cvxInterfaceWndClassName)
        return this;

    return CUIDialog::CastTo(className);
}

CVXInterfaceWnd::CVXInterfaceWnd(CWindow* parentWindow, const char* optionalFile)
    : InterfaceDialog(parentWindow)
{
    if (optionalFile)
        InterfaceDialog::LoadFromFile(optionalFile, nullptr, nullptr,
            reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));

    fadeLevel = 0;
    fadeStartLevel = 0;
    fadeActive = 0;
    lastFadeFrame = static_cast<CDesktop*>(g_uiRootWindow)->redrawCount;
    lastInputTime = 0;
    updateInterval = defaultUpdateInterval;
    initiallyVisible = 1;
}

void __stdcall RefreshActiveObjectHelp(void* object)
{
    CDesktop* root = static_cast<CDesktop*>(g_uiRootWindow);
    if (!object || root->hoveredWindow != object)
        return;

    CUIControl* control = static_cast<CUIControl*>(object);
    const char* text = control->GetText(reinterpret_cast<int>(root->mousePosition));
    if (!text)
        text = kEmptyTextLiteral;

    if (g_game && g_game->helpText)
        g_game->helpText->SetText(text);
}

void CVXInterfaceWnd::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == activityMessage || message == controlHelpMessage)
    {
        lastInputTime = g_keyboardInput->GetEventStamp();
        if (message == controlHelpMessage)
        {
            CWindow* window = FindMatchingChild(argument);
            if (!window)
                return;

            CObject* object = window;
            if (!object)
                return;

            CUIControl* control = static_cast<CUIControl*>(object->CastTo(g_uiControlClassName));
            if (!control)
                return;

            const char* help = control->GetText(argument);
            if (!help)
                help = kEmptyTextLiteral;
            CVXBasicGame* game = g_game;
            if (game && game->helpText)
                game->helpText->SetText(help);
            return;
        }
    }

    if (message == clearHelpMessage)
    {
        if (g_game && g_game->helpText)
            g_game->helpText->SetText(kEmptyTextLiteral);
        return;
    }

    if (message != upperInterfaceHelpMessage)
        return;

    stl::string helpKey;
    const char* help = g_gameplayConfiguration->GetString("GamePlay", "UpperInterfaceHelp");
    if (help)
    {
        {
            const char* helpEnd = help;
            while (*helpEnd)
                ++helpEnd;
            stl::string configuredHelp(help, helpEnd);
            helpKey.assign(configuredHelp.begin(), configuredHelp.end());
        }
        unsigned int now = g_keyboardInput->GetEventStamp();
        if (now - lastInputTime > helpIdleDelay)
            ShowHelp(helpKey.c_str(), nullptr);
    }
    else
    {
        helpKey.clear();
    }
}

int CVXInterfaceWnd::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    unsigned int code = notification->notificationCode;
    if (code == interfaceUpdateNotification)
    {
        if (initiallyVisible)
        {
            for (CWindow* child = lastChild; child; child = child->previousSibling)
                SubmitTimedEvent(child, interfaceUpdateNotification, 0, 0, 0);
        }
        PostNotification(this, interfaceUpdateNotification, 0, 0, updateInterval);
        return 0;
    }

    if (code >= firstInterfaceNotification && code <= lastInterfaceNotification)
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
        {
            SubmitTimedEvent(child, notification->notificationCode,
                notification->firstParameter, notification->secondParameter, 0);
        }
        return 0;
    }

    return InterfaceDialog::HandleEvent(event);
}

void CVXInterfaceWnd::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message < firstForwardedKeyMessage || message > lastForwardedKeyMessage)
        return;

    for (CWindow* child = lastChild; child; child = child->previousSibling)
        child->HandleKeyEvent(message, key, keyData);
}

void CVXInterfaceWnd::Show()
{
    if (initiallyVisible)
    {
        return;
    }

    initiallyVisible = 1;
    showStartTime = g_keyboardInput->GetEventStamp();
    fadeStartLevel = fadeLevel;
    fadeActive = 1;

    if (fadeLevel == 0)
    {
        for (CWindow* child = lastChild; child; child = child->previousSibling)
        {
            child->ModifyFlags(kVisibleWindowFlag, 0, 1);
            SubmitTimedEvent(child, kChildShownNotification, 0, 0, 0);
        }
    }

    Invalidate(bounds, 0);
}

void CVXInterfaceWnd::StartFadeOut()
{
    if (!initiallyVisible || !HasFlags(kFadeOutWindowFlag))
    {
        return;
    }

    initiallyVisible = 0;
    showStartTime = g_keyboardInput->GetEventStamp();
    fadeStartLevel = fadeLevel;
    fadeActive = 1;
    Invalidate(bounds, 0);
}

void CVXInterfaceWnd::DrawChildren(void* renderContext, void* clip)
{
    CWindow::DrawChildren(renderContext, clip);
}

void CVXInterfaceWnd::DrawContents(void* renderer, Rect16* clip)
{
    if (!fadeActive)
    {
        InterfaceDialog::DrawContents(renderer, clip);
        return;
    }

    const bool fadingIn = initiallyVisible != 0;
    const CDesktop* rootDesktop = static_cast<CDesktop*>(g_uiRootWindow);
    unsigned int level = fadeLevel;
    if (lastFadeFrame != static_cast<int>(rootDesktop->redrawCount))
    {
        const unsigned int elapsed = g_keyboardInput->GetEventStamp() - showStartTime;
        level = CalculateFadeLevel(fadeStartLevel, elapsed, fadingIn);
        lastFadeFrame = rootDesktop->redrawCount;
    }

    if (level > 0 && level < OpaqueFadeLevel)
    {
        fadeLevel = level;
        InterfaceDialog::DrawContents(renderer, clip);
        const Rect16 area = *clip;
        DarkenBitmapArea(static_cast<CDC*>(renderer)->GetBackingBitmap(), area, level);
    }
    else if (level == 0 && !fadingIn)
    {
        Draw(renderer, clip);
        fadeLevel = 0;
        InterfaceDialog::DrawContents(renderer, clip);
        for (CWindow* child = lastChild; child; child = child->previousSibling)
            child->ModifyFlags(0, WindowVisibleFlag, 1);
        fadeActive = 0;
    }
    else if (level == OpaqueFadeLevel && fadingIn)
    {
        fadeLevel = OpaqueFadeLevel;
        InterfaceDialog::DrawContents(renderer, clip);
        fadeActive = 0;
    }
    Invalidate(bounds, 0);
}

int CVXInterfaceWnd::IsInputIdle()
{
    return g_keyboardInput->GetEventStamp() - lastInputTime > kInputIdleDelay;
}
