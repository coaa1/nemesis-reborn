#include "media/MoviePlayer.h"

namespace
{
// The build has no COM or DirectShow headers; these mirror the leading methods of IDispatch, IVideoWindow,
// IMediaControl and IMediaPosition in their published order.
struct AutomationInterface
{
    virtual HRESULT __stdcall QueryInterface(const GUID& interfaceId, void** object) = 0;
    virtual ULONG __stdcall AddRef() = 0;
    virtual ULONG __stdcall Release() = 0;
    virtual HRESULT __stdcall GetTypeInfoCount(UINT* count) = 0;
    virtual HRESULT __stdcall GetTypeInfo(UINT index, LCID locale, void** typeInfo) = 0;
    virtual HRESULT __stdcall GetIDsOfNames(const GUID& reserved, wchar_t** names, UINT count, LCID locale,
                                            long* dispatchIds) = 0;
    virtual HRESULT __stdcall Invoke(long dispatchId, const GUID& reserved, LCID locale, WORD flags, void* parameters,
                                     void* result, void* exceptionInfo, UINT* argumentError) = 0;
};

struct MovieVideoWindow : public AutomationInterface
{
    virtual HRESULT __stdcall put_Caption(wchar_t* caption) = 0;
    virtual HRESULT __stdcall get_Caption(wchar_t** caption) = 0;
    virtual HRESULT __stdcall put_WindowStyle(long style) = 0;
    virtual HRESULT __stdcall get_WindowStyle(long* style) = 0;
    virtual HRESULT __stdcall put_WindowStyleEx(long extendedStyle) = 0;
    virtual HRESULT __stdcall get_WindowStyleEx(long* extendedStyle) = 0;
    virtual HRESULT __stdcall put_AutoShow(long autoShow) = 0;
    virtual HRESULT __stdcall get_AutoShow(long* autoShow) = 0;
    virtual HRESULT __stdcall put_WindowState(long windowState) = 0;
    virtual HRESULT __stdcall get_WindowState(long* windowState) = 0;
    virtual HRESULT __stdcall put_BackgroundPalette(long backgroundPalette) = 0;
    virtual HRESULT __stdcall get_BackgroundPalette(long* backgroundPalette) = 0;
    virtual HRESULT __stdcall put_Visible(long visible) = 0;
};

struct MovieMediaControl : public AutomationInterface
{
    virtual HRESULT __stdcall Run() = 0;
    virtual HRESULT __stdcall Pause() = 0;
    virtual HRESULT __stdcall Stop() = 0;
    virtual HRESULT __stdcall GetState(long timeout, long* state) = 0;
};

struct MovieMediaPosition : public AutomationInterface
{
    virtual HRESULT __stdcall get_Duration(double* duration) = 0;
    virtual HRESULT __stdcall put_CurrentPosition(double position) = 0;
    virtual HRESULT __stdcall get_CurrentPosition(double* position) = 0;
    virtual HRESULT __stdcall get_StopTime(double* stopTime) = 0;
};

enum MovieState
{
    MOVIE_STOPPED = 0,
    MOVIE_PAUSED = 1,
    MOVIE_RUNNING = 2
};

const long WINDOW_VISIBLE = -1;
const long WINDOW_HIDDEN = 0;
const HRESULT STATE_CHANGE_PENDING = 0x00040237;

// VFW_S_STATE_INTERMEDIATE

HRESULT WaitForStateChange(MovieMediaControl* control)
{
    HRESULT result;
    do
    {
        long state = MOVIE_STOPPED;
        result = control->GetState(INFINITE, &state);
    } while (result == STATE_CHANGE_PENDING);
    return result;
}

// A player without a media control counts as stopped.
bool IsInState(void* mediaControl, unsigned int timeout, MovieState expectedState)
{
    MovieMediaControl* control = static_cast<MovieMediaControl*>(mediaControl);
    long state = MOVIE_STOPPED;
    if (control && FAILED(control->GetState(timeout, &state)))
        return false;
    return state == expectedState;
}
}

bool DirectShowMoviePlayer::Run(bool waitForState)
{
    MovieMediaControl* control = static_cast<MovieMediaControl*>(mediaControl);
    if (!control)
        return false;

    HRESULT result = control->Run();
    if (result == S_FALSE && waitForState)
        result = WaitForStateChange(control);
    if (FAILED(result))
        return false;

    if (videoWindow)
        result = static_cast<MovieVideoWindow*>(videoWindow)->put_Visible(WINDOW_VISIBLE);
    return result == S_OK;
}

bool DirectShowMoviePlayer::Pause(bool waitForState)
{
    MovieMediaControl* control = static_cast<MovieMediaControl*>(mediaControl);
    if (!control)
        return false;

    HRESULT result = control->Pause();
    if (result == S_FALSE && waitForState)
        result = WaitForStateChange(control);
    return result == S_OK;
}

bool DirectShowMoviePlayer::Stop(bool waitForState)
{
    MovieMediaControl* control = static_cast<MovieMediaControl*>(mediaControl);
    if (!control)
        return false;

    if (videoWindow)
        static_cast<MovieVideoWindow*>(videoWindow)->put_Visible(WINDOW_HIDDEN);

    HRESULT result = control->Stop();
    if (result == S_FALSE && waitForState)
        result = WaitForStateChange(control);
    return result == S_OK;
}

bool DirectShowMoviePlayer::IsRunning(unsigned int timeout)
{
    return IsInState(mediaControl, timeout, MOVIE_RUNNING);
}

bool DirectShowMoviePlayer::IsPaused(unsigned int timeout)
{
    return IsInState(mediaControl, timeout, MOVIE_PAUSED);
}

bool DirectShowMoviePlayer::IsStopped(unsigned int timeout)
{
    return IsInState(mediaControl, timeout, MOVIE_STOPPED);
}

bool DirectShowMoviePlayer::HasReachedStopTime()
{
    if (!videoWindow)
        return false;

    bool reachedStopTime = false;
    MovieMediaPosition* mediaPosition = nullptr;
    HRESULT result = static_cast<MovieVideoWindow*>(videoWindow)
                         ->QueryInterface(g_iidMediaPosition, reinterpret_cast<void**>(&mediaPosition));
    if (SUCCEEDED(result) && mediaPosition)
    {
        double currentPosition = 0.0;
        double stopTime = 0.0;
        mediaPosition->get_CurrentPosition(&currentPosition);
        mediaPosition->get_StopTime(&stopTime);
        reachedStopTime = currentPosition >= stopTime;
    }

    if (mediaPosition)
        mediaPosition->Release();
    return reachedStopTime;
}
