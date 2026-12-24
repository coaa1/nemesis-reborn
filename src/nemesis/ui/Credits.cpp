#include "ui/Credits.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "editor/BuildingImportDialog.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/NamedQuery.h"
#include "game/PlayerProfile.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/IniConfiguration.h"
#include "ui/Dialog.h"
#include "ui/MainMenu.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

#include "stl/algorithm.h"

namespace
{
enum CreditsNotification
{
    ScrollCredits = 0x08010001,
    MaintainPictureInputFocus = 0x08010002,
    ClearPictureInput = 0x08010003,
    ExpirePicture = 0x08010004,
    MenuCommand = 0x12345604
};

enum CreditsTiming
{
    DefaultScrollIntervalMs = 40,
    FocusIntervalMs = 20,
    InputClearDelayMs = 3000,
    PictureDisplayDurationMs = 30000,
    ScrollStartDelayMs = 100,
    ScrollRestartDelayMs = 10000
};

enum CreditsControlId
{
    ExitCreditsButton = 0x1001,
    CreditsTextControl = 0x1003,
    PictureNameControl = 0x1004
};

enum CreditsInputMessage
{
    PointerInput = 0x111,
    ForwardedPointerInput = 0x8111,
    KeyPressed = 0x8201
};

enum CreditsScrollLimits
{
    MinimumPixelsPerSecond = 1,
    MaximumPixelsPerSecond = 800,
    MinimumScrollIntervalMs = 25,
    MaximumScrollIntervalMs = 500,
    MillisecondsPerSecond = 1000
};

enum CreditsConfigurationIndexSize
{
    CreditsSectionIndexSize = 32,
    CreditsEntryIndexSize = 128
};

const unsigned short NoTransparentPixel = 0xffff;

void ClearCreditsInput(CUITextW& input)
{
    input.SetText(reinterpret_cast<const unsigned char*>(kEmptyTextLiteral), 1);
}

Rect16 GetCreditsBounds(const CWindow& window)
{
    return {window.bounds[0], window.bounds[1], window.bounds[2], window.bounds[3]};
}

constexpr unsigned int creditsScrollNotification = 0x08010001;
constexpr unsigned int creditsFocusNotification = 0x08010002;
constexpr unsigned int creditsClearTextNotification = 0x08010003;
constexpr unsigned int menuCommandNotification = 0x12345604;
constexpr unsigned int exitCreditsCommand = 0x1001;
constexpr unsigned int creditsFocusIntervalMs = 20;

enum
{
    ClearPictureNameInput = 0x8010003
};

enum CreditsDelay
{
    PictureNameInputTimeoutMs = 3000,
    PictureWindowDisplayDurationMs = 30000
};

const unsigned int DialogKeyPress = 0x8201;
const unsigned int NoTransparentColor = 0xffffffff;
const int WholeBitmapExtent = 32000;
const unsigned int MaxPictureNameLength = 512;

bool ReleasePicture(CreditsPictureWindow& window)
{
    const bool hadImage = window.image != nullptr;
    delete window.image;
    window.image = nullptr;
    window.transparentPixelX = NoTransparentPixel;
    window.transparentPixelY = NoTransparentPixel;
    return hadImage;
}

CBitmap* LoadPicture(IniFile& settings, const char* section, unsigned short* transparentPixel)
{
    if (settings.LoadFromFile("menuini/CreditsMenu.ini"))
        return nullptr;

    IniConfiguration* configuration = settings.GetConfiguration();
    const char* error = ReadIniUnsignedShortPair(configuration, section, "Transparent", transparentPixel);
    if (error && error != g_iniKeyNotFoundError)
        return nullptr;

    const char* filename = configuration->GetString(section, "File");
    return filename ? LoadBitmapFromFile(filename, nullptr, 0) : nullptr;
}

void ShowPicture(CreditsPictureWindow& window, const char* section)
{
    const bool hadImage = ReleasePicture(window);

    // The game's operator new returns null when memory runs out.
    IniFile* settings = new IniFile(CreditsSectionIndexSize, CreditsEntryIndexSize, g_memoryPointerPool, 0);
    if (settings)
    {
        window.image = LoadPicture(*settings, section, &window.transparentPixelX);
        if (window.image)
            window.PostNotification(&window, ExpirePicture, ++window.imageTimerGeneration, 0, PictureWindowDisplayDurationMs);
        delete settings;
    }

    if (hadImage || window.image)
        window.Invalidate(nullptr, 1);
}

short CenterWithin(short first, short last, short size)
{
    const short available = static_cast<short>(last - first + 1);
    return static_cast<short>((available - size) / 2 + first);
}

unsigned int PackPoint(unsigned short x, unsigned short y)
{
    return x | (static_cast<unsigned int>(y) << 16);
}
}

const char* CVXUICreditsMenu::GetClassName()
{
    return g_cVXUICreditsMenuClassName;
}

void* CVXUICreditsMenu::CastTo(const char* className)
{
    if (className == g_cVXUICreditsMenuClassName)
        return this;
    return CVXUIMenu::CastTo(className);
}

CVXUICreditsMenu::CVXUICreditsMenu()
    : scrollIntervalMs(DefaultScrollIntervalMs), pixelsPerSecond(1), creditsText(nullptr), scrollPaused(0),
      textClearTimerGeneration(0), pictureNameInput(nullptr)
{
}

const char* CVXUICreditsMenu::LoadMenu()
{
    return InterfaceDialog::LoadFromFile("menuini/CreditsMenu.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

int CVXUICreditsMenu::Initialize()
{
    if (LoadCredits())
        g_menuFrame->RequestMenuChange(new CVXUIMainMenu());
    else
        UpdateCreditsScroll(0);
    return InterfaceDialog::Initialize();
}

int CVXUICreditsMenu::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    switch (notification.notificationCode)
    {
    case creditsScrollNotification:
        UpdateCreditsScroll(static_cast<int>(notification.firstParameter));
        break;
    case creditsFocusNotification:
        if (pictureNameInput)
        {
            PostNotification(this, creditsFocusNotification, 0, 0, creditsFocusIntervalMs);
            if (desktop->GetFocus() != pictureNameInput)
            {
                desktop->SetFocus(pictureNameInput);
                pictureNameInput->SetText(kEmptyTextLiteral, 1);
            }
        }
        break;
    case creditsClearTextNotification:
        if (pictureNameInput && textClearTimerGeneration == notification.firstParameter)
            pictureNameInput->SetText(kEmptyTextLiteral, 1);
        break;
    case menuCommandNotification:
        if (notification.firstParameter == exitCreditsCommand)
            g_menuFrame->RequestMenuChange(new CVXUIMainMenu());
        break;
    }
    return InterfaceDialog::HandleEvent(event);
}

void CVXUICreditsMenu::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == DialogKeyPress)
    {
        PostNotification(this, ClearPictureNameInput, ++textClearTimerGeneration, 0, PictureNameInputTimeoutMs);
        switch (static_cast<unsigned short>(key))
        {
        case VK_RETURN:
            if (pictureNameInput)
            {
                const unsigned int prefixLength = 4;
                char section[prefixLength + MaxPictureNameLength + 1] = "IMG_";
                pictureNameInput->CopyTextBytes(reinterpret_cast<unsigned char*>(section + prefixLength),
                                                sizeof(section));
                pictureNameInput->SetText(kEmptyTextLiteral, 1);
                ShowPicture(*pictureWindow, section);
            }
            break;
        case VK_ESCAPE:
            g_menuFrame->RequestMenuChange(new CVXUIMainMenu);
            break;
        }
    }
    HandleTabNavigation(message, key, keyData);
}

void CVXUICreditsMenu::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == ForwardedPointerInput)
    {
        const Point16& point = *reinterpret_cast<const Point16*>(argument);
        const CWindow* viewport = creditsText->parent;
        if (point.x >= viewport->bounds[0] && point.x <= viewport->bounds[2] &&
            point.y >= viewport->bounds[1] && point.y <= viewport->bounds[3])
        {
            scrollPaused = !scrollPaused;
            if (pictureNameInput)
                ClearCreditsInput(*pictureNameInput);
        }
    }
    CUIDialog::HandleInputMessage(message, argument);
}

const char* CVXUICreditsMenu::LoadCredits()
{
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(CreditsTextControl, g_cUITextWClassName));
    CUITextW* input = static_cast<CUITextW*>(FindChildOfClass(PictureNameControl, g_cUITextWClassName));
    creditsText = text;
    pictureNameInput = input;
    if (!text)
        return g_variantSelectionError;
    if (input)
    {
        PostNotification(this, MaintainPictureInputFocus, 0, 0, FocusIntervalMs);
        if (desktop->GetFocus() != pictureNameInput)
            desktop->SetFocus(pictureNameInput);
    }

    pictureWindow = new CreditsPictureWindow(this, text->bounds);
    CreditsInputForwardingWindow* viewport = new CreditsInputForwardingWindow(this, text->bounds);
    RemoveChild(creditsText, 1);
    viewport->InsertChildAtFront(creditsText, 1);

    const char* error = g_variantSelectionError;
    int unicode = 0;
    char* contents = nullptr;
    IniFile* configuration = new IniFile(CreditsSectionIndexSize, CreditsEntryIndexSize, g_memoryPointerPool, 0);
    if (configuration)
    {
        IniConfiguration* values = reinterpret_cast<IniConfiguration*>(configuration);
        if (!configuration->LoadFromFile("menuini/CreditsMenu.ini"))
        {
            const char* filename = values->GetString("CreditsDescription", "Text");
            values->ReadInteger("CreditsDescription", "UniCode", &unicode);
            values->ReadInteger("CreditsDescription", "PixPerSec", &pixelsPerSecond);
            pixelsPerSecond = stl::max(static_cast<int>(MinimumPixelsPerSecond),
                                    stl::min(static_cast<int>(MaximumPixelsPerSecond), pixelsPerSecond));
            scrollIntervalMs = stl::max(static_cast<int>(MinimumScrollIntervalMs),
                                       stl::min(static_cast<int>(MaximumScrollIntervalMs),
                                                MillisecondsPerSecond / pixelsPerSecond));
            pixelsPerTick = stl::max(1, pixelsPerSecond * scrollIntervalMs / MillisecondsPerSecond);
            if (filename)
                contents = LoadFileToBuffer(filename, 0, nullptr);
        }
        delete configuration;
    }
    if (contents)
    {
        if (unicode)
            error = creditsText->ReplaceAllTextAndResetView(contents, 1);
        else
            error = creditsText->SetText(reinterpret_cast<unsigned char*>(contents), 1);
        GetMemoryPool()->Free(contents);
    }
    if (!error)
    {
        const unsigned int lineHeight = creditsText->lineHeight;
        const unsigned short width = creditsText->bounds[2] - creditsText->bounds[0];
        const unsigned int height = creditsText->GetRowCount() * lineHeight;
        Rect16 textBounds;
        textBounds.left = creditsText->bounds[0];
        textBounds.top = static_cast<short>(creditsText->parent->bounds[3] - 1);
        textBounds.right = static_cast<short>(textBounds.left + width);
        textBounds.bottom = static_cast<short>(static_cast<unsigned short>(textBounds.top) + height - 1);
        creditsText->SetBounds(&textBounds, 1, 0);
    }
    return error;
}

void CreditsInputForwardingWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (parent && (message == PointerInput || message == ForwardedPointerInput))
        parent->HandleInputMessage(ForwardedPointerInput, argument);
}

int CreditsPictureWindow::HandleEvent(void* event)
{
    const WindowEvent* notification = static_cast<const WindowEvent*>(event);
    if (notification->notificationCode == ExpirePicture && notification->firstParameter == imageTimerGeneration)
    {
        if (ReleasePicture(*this))
            Invalidate(nullptr, 1);
    }
    return 0;
}

void CreditsPictureWindow::Draw(void* renderer, Rect16* clip)
{
    if (!image)
        return;

    unsigned int transparentColor = NoTransparentColor;
    if (transparentPixelX != NoTransparentPixel && transparentPixelY != NoTransparentPixel)
        transparentColor = image->GetPixel(transparentPixelX, transparentPixelY);

    const short x = CenterWithin(bounds[0], bounds[2], image->width);
    const short y = CenterWithin(bounds[1], bounds[3], image->height);
    // The blit reads only the low half of the horizontal position; callers pass the whole point there.
    static_cast<CDC*>(renderer)->DrawBitmapRegion(image, PackPoint(x, y), y, WholeBitmapExtent, WholeBitmapExtent,
                                                  0, 0, transparentColor, 0);
}

void CVXUICreditsMenu::UpdateCreditsScroll(int tickIndex)
{
    if (!scrollPaused)
    {
        Rect16 textBounds = GetCreditsBounds(*creditsText);
        const short top = static_cast<short>(static_cast<unsigned short>(creditsText->parent->bounds[3]) -
            static_cast<unsigned int>(static_cast<unsigned short>(pixelsPerTick)) *
            static_cast<unsigned short>(tickIndex) - 1);
        textBounds.bottom = static_cast<short>(static_cast<unsigned short>(textBounds.bottom) +
            static_cast<unsigned short>(top) - static_cast<unsigned short>(textBounds.top));
        textBounds.top = top;
        creditsText->SetBounds(&textBounds, 1, 0);
    }

    unsigned int nextTick;
    int delay;
    if (creditsText->bounds[3] <= 0)
    {
        nextTick = 1;
        delay = ScrollRestartDelayMs;
    }
    else
    {
        nextTick = static_cast<unsigned int>(tickIndex) + !scrollPaused;
        delay = tickIndex == 0 ? ScrollStartDelayMs : scrollIntervalMs;
    }
    PostNotification(this, ScrollCredits, nextTick, 0, delay);
}
