#include "ui/MediaWindow.h"

#include "base/Geometry.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "media/MoviePlayer.h"
#include "platform/OSWindow.h"
#include "resource/IniConfiguration.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"

#include <amstream.h>
#include <control.h>

namespace
{
constexpr unsigned int kSequenceWindowFlag = 0x40;
constexpr unsigned int kAdvanceSequence = 0x08040001;
constexpr unsigned int kPollPlayback = 0x08040002;
constexpr unsigned int kPlaybackPollInterval = 100;
constexpr unsigned int kSectionIndexSize = 32;
constexpr unsigned int kEntryIndexSize = 128;

CDesktop* RootDesktop()
{
    return static_cast<CDesktop*>(g_uiRootWindow);
}

IniConfiguration* LoadConfiguration(const char* filename)
{
    IniFile* file = new IniFile(kSectionIndexSize, kEntryIndexSize, g_memoryPointerPool, 0);
    if (!file)
        return nullptr;
    file->LoadFromFile(filename);
    return file->GetConfiguration();
}

constexpr unsigned int kInitialWindowFlags = 2;
constexpr unsigned int kPausePlayback = 0x703;
constexpr unsigned int kResumePlayback = 0x704;

struct MediaWindowEvent
{
    unsigned int arguments[3];
    unsigned int type;
    unsigned int entry;
};

enum MediaSequenceEventCode
{
    kAdvanceSequenceEvent = 0x8040001
};

enum MediaWindowInput
{
    kPointerAdvanceMessage = 0x112,
    kKeyMessage = 0x202,
    kCharacterMessage = 0x203
};

constexpr unsigned int kAdvanceSequenceNotification = 0x08040001;
constexpr unsigned int kMoviePlaybackWindowFlag = 0x40;
constexpr unsigned int kMoviePathResolutionCode = 0x02df88ef;
constexpr int kWaitForImageClick = -1;
constexpr unsigned int NativeWindowHandleProperty = 0x20004;
constexpr unsigned int MovieCloseNotification = 0x08040001;
constexpr unsigned int MoviePollNotification = 0x08040002;
constexpr unsigned int MoviePollInterval = 100;
constexpr long kUnknownVideoExtent = 1;
constexpr long kAutomationFalse = 0;                    // OAFALSE of the DirectShow automation interfaces

// Width and height of a window's bounds, as the sixteen-bit coordinates give them.
int BoundsWidth(const short* bounds)
{
    return static_cast<short>(bounds[2] - bounds[0] + 1);
}

int BoundsHeight(const short* bounds)
{
    return static_cast<short>(bounds[3] - bounds[1] + 1);
}

// Sets the movie's video window up as a borderless child of owner covering width by height, the picture centred
// at its own aspect ratio.
__forceinline HRESULT PlaceVideoWindow(IVideoWindow* videoWindow, HWND owner, int width, int height)
{
    HRESULT result = videoWindow->put_AutoShow(kAutomationFalse);
    if (SUCCEEDED(result))
        result = videoWindow->put_Visible(kAutomationFalse);
    if (SUCCEEDED(result))
        result = videoWindow->put_Owner(reinterpret_cast<OAHWND>(owner));
    if (SUCCEEDED(result))
        result = videoWindow->put_MessageDrain(reinterpret_cast<OAHWND>(owner));
    long style = 0;
    if (SUCCEEDED(result))
    {
        result = videoWindow->get_WindowStyle(&style);
        if (SUCCEEDED(result))
        {
            style &= ~WS_OVERLAPPEDWINDOW;
            result = videoWindow->put_WindowStyle(style);
        }
    }
    result = videoWindow->SetWindowPosition(0, 0, width, height);
    if (FAILED(result))
        return result;

    IBasicVideo* basicVideo = nullptr;
    result = videoWindow->QueryInterface(g_iidBasicVideo, reinterpret_cast<void**>(&basicVideo));
    if (!basicVideo)
        return result;

    long videoWidth = kUnknownVideoExtent;
    long videoHeight = kUnknownVideoExtent;
    if (SUCCEEDED(result))
    {
        result = basicVideo->GetVideoSize(&videoWidth, &videoHeight);
        if (SUCCEEDED(result))
        {
            long left = 0;
            long top = 0;
            long pictureWidth = width;
            long pictureHeight = height;
            if (videoHeight * width > videoWidth * height)
            {
                pictureWidth = videoWidth * height / videoHeight;
                left = (width - pictureWidth) / 2;
            }
            else
            {
                pictureHeight = videoHeight * width / videoWidth;
                top = (height - pictureHeight) / 2;
            }
            result = basicVideo->SetDestinationPosition(left, top, pictureWidth, pictureHeight);
        }
    }
    basicVideo->Release();
    return result;
}

// Opens a movie file through a DirectShow multimedia stream and takes the media control and video window of its
// filter graph; with an owner window COM is started first. The video is placed in the owner window. The player is
// ready only when the graph gave both interfaces and the video window took its place.
__forceinline DirectShowMoviePlayer* OpenMoviePlayer(const char* filename, HWND owner, const short* bounds)
{
    DirectShowMoviePlayer* player = new DirectShowMoviePlayer;
    if (!player)
        return nullptr;

    const int width = BoundsWidth(bounds);
    const int height = BoundsHeight(bounds);
    HRESULT result = S_FALSE;
    if (owner)
    {
        result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (result == S_FALSE)                           // COM was already started on this thread
            result = S_OK;
    }

    IAMMultiMediaStream* stream = nullptr;
    IGraphBuilder* graph = nullptr;
    if (SUCCEEDED(result))
    {
        result = CoCreateInstance(g_clsidAMMultiMediaStream, nullptr, CLSCTX_INPROC_SERVER, g_iidAMMultiMediaStream,
                                  reinterpret_cast<void**>(&stream));
        if (SUCCEEDED(result) && stream)
        {
            result = stream->Initialize(STREAMTYPE_READ, AMMSF_NOGRAPHTHREAD, nullptr);
            if (SUCCEEDED(result))
            {
                wchar_t widePath[MAX_PATH];
                MultiByteToWideChar(CP_ACP, 0, filename, -1, widePath, MAX_PATH);
                result = stream->OpenFile(widePath, AMMSF_RENDERALLSTREAMS);
                if (SUCCEEDED(result))
                    result = stream->GetFilterGraph(&graph);
            }
            if (graph)
            {
                if (SUCCEEDED(result))
                {
                    result = graph->QueryInterface(g_iidMediaControl, &player->mediaControl);
                    if (SUCCEEDED(result))
                        result = graph->QueryInterface(g_iidVideoWindow, &player->videoWindow);
                }
                graph->Release();
            }
            stream->Release();
        }
        if (SUCCEEDED(result) && player->videoWindow)
            result = PlaceVideoWindow(static_cast<IVideoWindow*>(player->videoWindow), owner, width, height);
    }
    player->ready = SUCCEEDED(result) && player->videoWindow && player->mediaControl;
    return player;
}

// Keeps a movie player only if it opened its movie; a player that did not is deleted.
DirectShowMoviePlayer* KeepIfReady(DirectShowMoviePlayer* player)
{
    if (player && !player->ready)
    {
        delete player;
        return nullptr;
    }
    return player;
}
}

void CWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
}

void CWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
}

int CWindow::HandleEvent(void* event)
{
    return 0;
}

MediaSequenceWindow::MediaSequenceWindow(const char* configurationFilename, const char* sectionName,
                                         CWindow* parentWindow, const void* windowBounds, unsigned int windowFlags)
    : CWindow(parentWindow, windowBounds, windowFlags | kSequenceWindowFlag)
{
    g_splashWindow = this;
    g_splashRetainWindowAndContinue = 0;
    cancelRequested = 0;

    settings = LoadConfiguration(configurationFilename);
    CopyString(section, sectionName);

    firstEntry = 0;
    currentEntry = -1;
    entryCount = -1;
    image = nullptr;
    movie = nullptr;

    settings->ReadInteger(section, "first", &firstEntry);

    bool started = false;
    if (!settings->ReadInteger(section, "last", &entryCount))
    {
        char configuredBasePath[sizeof(basePath)] = {kEmptyTextLiteral[0]};
        if (!settings->ReadString(section, "basepath", configuredBasePath, sizeof(configuredBasePath) - 1))
            CopyString(basePath, configuredBasePath);
        if (firstEntry >= 0)
            currentEntry = firstEntry - 1;
        started = AdvanceSequence() != 0;
    }

    if (started)
        PostNotification(this, kPollPlayback, 0, 0, kPlaybackPollInterval);
    else
        PostNotification(this, kAdvanceSequence, currentEntry, 0, 0);

    g_splashActive = 1;
    g_eventDispatcher->RegisterCallback(HandleSplashEvent, 0);
}

CWindow* MediaSequenceWindow::FindWindowAtPoint(const void* point, int* cursorId)
{
    return this;
}

MediaSequenceWindow::~MediaSequenceWindow()
{
    g_eventDispatcher->UnregisterCallback(HandleSplashEvent);

    if (settings)
    {
        delete settings->GetFile();
        settings = nullptr;
    }
    delete image;
    image = nullptr;
    delete movie;
    movie = nullptr;

    if (RootDesktop()->GetFocus() == this)
        RootDesktop()->SetFocus(nullptr);
    if (RootDesktop()->GetMouseCapture() == this)
        RootDesktop()->SetMouseCapture(nullptr);

    g_splashActive = 0;
    g_splashWindow = nullptr;
}

void MediaSequenceWindow::Draw(void* renderer, Rect16* bounds)
{
    CDC* context = static_cast<CDC*>(renderer);
    if (!image)
    {
        context->FillRect(bounds, 0);
        return;
    }
    context->DrawBitmapRegion(image, bounds->left, bounds->top,
        static_cast<unsigned short>(bounds->right - bounds->left) + 1,
        static_cast<unsigned short>(bounds->bottom - bounds->top) + 1, 0, 0, -1, 0);
}

int MediaSequenceWindow::HandleEvent(void* event)
{
    const WindowEvent* notification = static_cast<const WindowEvent*>(event);

    if (notification->notificationCode == kPollPlayback)
    {
        PostNotification(this, kPollPlayback, 0, 0, kPlaybackPollInterval);
        if (g_keyboardInput->applicationActive)
        {
            if (RootDesktop()->GetFocus() != this)
                RootDesktop()->SetFocus(this);
            if (RootDesktop()->GetMouseCapture() != this)
                RootDesktop()->SetMouseCapture(this);

            if (!image && movie && movie->HasReachedStopTime())
            {
                delete movie;
                movie = nullptr;
                PostNotification(this, kAdvanceSequence, currentEntry, 0, 0);
            }
        }
    }

    // A request queued for an entry that has already been left is stale.
    if (notification->notificationCode == kAdvanceSequence && notification->firstParameter == currentEntry)
    {
        if (!AdvanceSequence() || cancelRequested)
        {
            RootDesktop()->InvalidateRect(bounds, nullptr, 1);
            if (!g_splashRetainWindowAndContinue)
                delete this;
            RootDesktop()->RedrawInvalidRegions(0);
            if (g_splashRetainWindowAndContinue)
                g_keyboardInput->RequestQuit();
        }
    }
    return 0;
}

void MediaSequenceWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == kPointerAdvanceMessage)
        PostNotification(this, kAdvanceSequenceEvent, currentEntry, 0, 0);
}

void MediaSequenceWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    const WORD keyCode = LOWORD(key);
    const bool isEscape = message == kKeyMessage && keyCode == VK_ESCAPE;
    const bool isEnter = message == kKeyMessage && keyCode == VK_RETURN;
    const bool isSpace = message == kCharacterMessage && LOWORD(keyData) == ' ';

    if (isEnter || isEscape || isSpace)
        PostNotification(this, kAdvanceSequenceEvent, currentEntry, 0, 0);
    if (isEscape)
        cancelRequested = TRUE;
}

int MediaSequenceWindow::AdvanceSequence()
{
    if (movie && !movie->IsRunning(0) && !movie->HasReachedStopTime())
        return true;
    delete movie;
    movie = nullptr;
    delete image;
    image = nullptr;

    CDesktop* root = static_cast<CDesktop*>(g_uiRootWindow);
    root->InvalidateRect(bounds, nullptr, 1);
    root->RedrawInvalidRegions(0);
    currentEntry = static_cast<int>(static_cast<unsigned int>(currentEntry) + 1u);
    if (currentEntry > entryCount)
        return false;

    char key[32];
    FormatLong(currentEntry, key);
    const char* entry = settings->GetString(section, key);
    if (!entry)
        return AdvanceSequence();

    bool isImage = true;
    int delay = 5000;
    if (_strnicmp(entry, "image", 5))
    {
        if (_strnicmp(entry, "movie", 5))
            return AdvanceSequence();
        isImage = false;
    }
    entry += 5;
    if (*entry != ',')
        return AdvanceSequence();
    ++entry;
    if (isImage)
    {
        if (!_strnicmp(entry, "click", 5))
        {
            entry += 5;
            delay = kWaitForImageClick;
        }
        else
        {
            delay = static_cast<int>(static_cast<unsigned int>(
                ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(entry))) * 1000u);
            while (*entry && *entry != ',')
                ++entry;
        }
        if (*entry != ',')
            return AdvanceSequence();
        ++entry;
    }

    char path[1024];
    CopyString(path, basePath);
    AppendString(path, entry);
    Rect16 mediaBounds = {bounds[0], bounds[1], bounds[2], bounds[3]};
    if (isImage)
    {
        if (HasFlags(kMoviePlaybackWindowFlag))
            ModifyFlags(0, kMoviePlaybackWindowFlag, 1);
        image = LoadBitmapFromFile(path, nullptr, 0);
        if (image)
            image->GetBounds(&mediaBounds);
    }
    else
    {
        char moviePath[256] = {};
        ResolveMoviePath(path, kMoviePathResolutionCode, moviePath);
        if (!HasFlags(kMoviePlaybackWindowFlag))
            ModifyFlags(kMoviePlaybackWindowFlag, 0, 0);
        PlayMovie(moviePath);
        mediaBounds = {desktop->bounds[0], desktop->bounds[1], desktop->bounds[2], desktop->bounds[3]};
    }
    if (!image && !movie)
        return AdvanceSequence();

    const short parentCenterX = static_cast<short>((static_cast<int>(desktop->bounds[0]) + desktop->bounds[2]) / 2);
    const short parentCenterY = static_cast<short>((static_cast<int>(desktop->bounds[1]) + desktop->bounds[3]) / 2);
    const short mediaCenterX = static_cast<short>((static_cast<int>(mediaBounds.left) + mediaBounds.right) / 2);
    const short mediaCenterY = static_cast<short>((static_cast<int>(mediaBounds.top) + mediaBounds.bottom) / 2);
    const short deltaX = static_cast<short>(parentCenterX - mediaCenterX);
    const short deltaY = static_cast<short>(parentCenterY - mediaCenterY);
    mediaBounds.left = static_cast<short>(mediaBounds.left + deltaX);
    mediaBounds.right = static_cast<short>(mediaBounds.right + deltaX);
    mediaBounds.top = static_cast<short>(mediaBounds.top + deltaY);
    mediaBounds.bottom = static_cast<short>(mediaBounds.bottom + deltaY);
    SetBounds(&mediaBounds, 1, 1);
    Invalidate(nullptr, 1);
    if (!movie && image && delay != kWaitForImageClick)
        PostNotification(this, kAdvanceSequenceNotification, currentEntry, 0, delay);
    return true;
}

bool MediaSequenceWindow::PlayMovie(const char* filename)
{
    delete movie;
    movie = nullptr;

    HWND ownerWindow = nullptr;
    desktop->owner->GetProperty(NativeWindowHandleProperty, &ownerWindow);
    movie = OpenMoviePlayer(filename, ownerWindow, desktop->bounds);
    movie = KeepIfReady(movie);
    return movie ? movie->Run(false) : false;
}

int HandleSplashEvent(void* event)
{
    const auto* notification = static_cast<const MediaWindowEvent*>(event);
    MediaSequenceWindow* window = g_splashWindow;
    if (!window)
        return 1;
    if (notification->type == kPausePlayback && window->movie)
    {
        window->movie->Pause(false);
        window = g_splashWindow;
    }
    if (notification->type == kResumePlayback && window->movie && window->movie->IsPaused(0))
    {
        if (!window->movie->HasReachedStopTime())
            window->movie->Run(false);
    }
    return 1;
}

void ShowSplash(const char* configurationFilename, const char* sectionName)
{
    g_keyboardInput->HideSystemCursor();
    new MediaSequenceWindow(configurationFilename, sectionName, g_uiRootWindow, nullptr, kInitialWindowFlags);
    static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
    while (g_keyboardInput->ProcessEvents())
    {
        if (!g_splashActive)
            break;
    }
    g_keyboardInput->ShowSystemCursor();
}

bool MovieWindow::StartPlayback()
{
    delete moviePlayer;
    moviePlayer = nullptr;

    HWND ownerWindow = nullptr;
    desktop->owner->GetProperty(NativeWindowHandleProperty, &ownerWindow);
    moviePlayer = OpenMoviePlayer(filename, ownerWindow, desktop->bounds);
    moviePlayer = KeepIfReady(moviePlayer);
    return moviePlayer ? moviePlayer->Run(false) : false;
}

void MovieWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == WM_SYSCOMMAND)
    {
        PostNotification(this, MovieCloseNotification, 0, 0, 0);
        return;
    }
    CWindow::HandleInputMessage(message, argument);
}

void MovieWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == WM_LBUTTONUP || message == WM_LBUTTONDBLCLK)
    {
        PostNotification(this, MovieCloseNotification, 0, 0, 0);
        return;
    }
    CWindow::HandleKeyEvent(message, key, keyData);
}

int PlayMovie(const char* filename)
{
    int playbackStarted = 1;
    g_keyboardInput->HideSystemCursor();
    auto* window = new MovieWindow(filename, g_uiRootWindow);
    g_movieWindowActive = 1;
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(window);
    static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
    window->StartPlayback();
    if (!window->moviePlayer || !window->moviePlayer->IsRunning(0))
    {
        delete window;
        playbackStarted = 0;
    }
    else
    {
        window->PostNotification(window, kPollPlayback, 0, 0, kPlaybackPollInterval);
        while (g_keyboardInput->ProcessEvents() && g_movieWindowActive)
        {
        }
    }
    static_cast<CDesktop*>(g_uiRootWindow)->InvalidateRect(g_uiRootWindow->bounds, nullptr, 1);
    static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
    g_keyboardInput->ShowSystemCursor();
    return playbackStarted;
}

int MovieWindow::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == MoviePollNotification)
    {
        PostNotification(this, MoviePollNotification, 0, 0, MoviePollInterval);
        if (static_cast<CDesktop*>(g_uiRootWindow)->GetFocus() != this)
        {
            static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
        }
        if (static_cast<CDesktop*>(g_uiRootWindow)->GetMouseCapture() != this)
        {
            static_cast<CDesktop*>(g_uiRootWindow)->SetMouseCapture(this);
        }
        if (moviePlayer && moviePlayer->HasReachedStopTime())
        {
            PostNotification(this, MovieCloseNotification, 0, 0, 0);
        }
    }
    if (notification->notificationCode == MovieCloseNotification)
    {
        static_cast<CDesktop*>(g_uiRootWindow)->InvalidateRect(bounds, nullptr, 1);
        delete this;
        static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
        return 0;
    }
    return CWindow::HandleEvent(event);
}
