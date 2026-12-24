#include "platform/DisplayResolution.h"

#include "resource/HPFileSystem.h"

namespace
{
constexpr unsigned int kDisplayColorDepth = 16;
constexpr unsigned int kDefaultRefreshFrequencyLimit = 999;
constexpr unsigned int kFallbackDisplayArea = 640 * 480;
constexpr unsigned int kFallbackRefreshFrequency = 75;
}

unsigned long FindCurrentDisplayModeIndex()
{
    HDC desktopDC = GetDC(nullptr);
    const unsigned long width = GetDeviceCaps(desktopDC, HORZRES);
    const unsigned long height = GetDeviceCaps(desktopDC, VERTRES);
    const unsigned long planes = GetDeviceCaps(desktopDC, PLANES);
    const unsigned long bitsPerPixel = planes * static_cast<unsigned long>(GetDeviceCaps(desktopDC, BITSPIXEL));
    const unsigned long frequency = GetDeviceCaps(desktopDC, VREFRESH);
    ReleaseDC(nullptr, desktopDC);

    DEVMODEA mode;
    for (unsigned long modeIndex = 0; ; ++modeIndex)
    {
        mode.dmSize = sizeof(mode);
        mode.dmDriverExtra = 0;
        if (!EnumDisplaySettingsA(nullptr, modeIndex, &mode))
        {
            return 0;
        }
        if (bitsPerPixel == mode.dmBitsPerPel && width == mode.dmPelsWidth &&
            height == mode.dmPelsHeight && frequency == mode.dmDisplayFrequency)
        {
            return modeIndex;
        }
    }
}

const char* Set16BitDisplayMode(unsigned int width, unsigned int height, unsigned int frequency)
{
    DEVMODEA requestedMode;
    DEVMODEA enumeratedMode;
    unsigned int selectedMode = 0;
    HDC desktopDC = GetDC(nullptr);
    requestedMode.dmPelsWidth = width;
    requestedMode.dmPelsHeight = height;
    requestedMode.dmBitsPerPel = kDisplayColorDepth;
    requestedMode.dmDisplayFrequency = frequency != 0 ? frequency : kDefaultRefreshFrequencyLimit;
    ReleaseDC(nullptr, desktopDC);

    for (unsigned int modeIndex = 0; ; ++modeIndex)
    {
        enumeratedMode.dmSize = sizeof(enumeratedMode);
        enumeratedMode.dmDriverExtra = 0;
        if (!EnumDisplaySettingsA(nullptr, modeIndex, &enumeratedMode))
        {
            break;
        }
        if (requestedMode.dmBitsPerPel == enumeratedMode.dmBitsPerPel &&
            requestedMode.dmPelsWidth == enumeratedMode.dmPelsWidth &&
            requestedMode.dmPelsHeight == enumeratedMode.dmPelsHeight &&
            enumeratedMode.dmDisplayFrequency <= requestedMode.dmDisplayFrequency)
        {
            selectedMode = modeIndex;
        }
    }

    if (selectedMode == 0)
    {
        return g_rleMappingError;
    }

    EnumDisplaySettingsA(nullptr, selectedMode, &requestedMode);
    if (frequency == 0)
    {
        requestedMode.dmDisplayFrequency = 0;
    }
    return ChangeDisplaySettingsA(&requestedMode, 0) != DISP_CHANGE_SUCCESSFUL ? g_rleMappingError : nullptr;
}

void SaveCurrentDisplayMode()
{
    EnumDisplaySettingsA(nullptr, FindCurrentDisplayModeIndex(), &g_savedDisplayMode);
}

const char* SetDisplayResolution(unsigned int width, unsigned int height)
{
    const unsigned int area = width * height;
    if (area <= g_displayAreaThresholdFactorRight * g_displayAreaThresholdFactorLeft)
    {
        return Set16BitDisplayMode(width, height, g_displayParameterForSmallerAreas);
    }
    if (area == kFallbackDisplayArea)
    {
        return Set16BitDisplayMode(width, height, kFallbackRefreshFrequency);
    }
    return Set16BitDisplayMode(width, height, 0);
}
