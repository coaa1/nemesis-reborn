#pragma once
#include "base/Geometry.h"
#include "base/Strings.h"
#include "graphics/Bitmap.h"
#include "media/MoviePlayer.h"
#include "resource/IniConfiguration.h"
#include "ui/Window.h"
#include "platform/Win32.h"

class CBitmap;
class CWindow;
class DirectShowMoviePlayer;
class IniConfiguration;
class MediaSequenceWindow;
class Rect16;

int PlayMovie(const char* filename);

#pragma pack(push, 2)
class MediaSequenceWindow : public CWindow
{
public:
    virtual ~MediaSequenceWindow();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual CWindow* FindWindowAtPoint(const void* point, int* cursorId);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    MediaSequenceWindow(const char* configurationFilename, const char* sectionName, CWindow* parentWindow, const void* windowBounds, unsigned int windowFlags);
    int AdvanceSequence();
    bool PlayMovie(const char* filename);

    IniConfiguration* settings;
    char section[1024];
    char basePath[1024];
    int firstEntry;
    int entryCount;
    int currentEntry;
    int cancelRequested;
    CBitmap* image;
    DirectShowMoviePlayer* movie;
};

class MovieWindow : public CWindow
{
public:
    virtual ~MovieWindow();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    bool StartPlayback();
    MovieWindow(const char* movieFilename, CWindow* parentWindow)
        : CWindow(parentWindow, nullptr, 2), moviePlayer(nullptr)
    {
        CopyString(filename, movieFilename);
    }

    char filename[4096];
    DirectShowMoviePlayer* moviePlayer;
};
#pragma pack(pop)

int HandleSplashEvent(void* event);
void ShowSplash(const char* configurationFilename, const char* sectionName);

extern GUID g_clsidAMMultiMediaStream;
extern GUID g_iidAMMultiMediaStream;
extern GUID g_iidBasicVideo;
extern GUID g_iidVideoWindow;
extern GUID g_iidMediaControl;
extern int (__cdecl *ResolveMoviePath)(const char*, unsigned int, char*);
extern int g_splashRetainWindowAndContinue;
extern int g_movieWindowActive;
extern int g_splashActive;
extern MediaSequenceWindow* g_splashWindow;
