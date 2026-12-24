#include "graphics/Cursor.h"

#include "base/HandlePool.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"

#include "stl/algorithm.h"

namespace
{
const int kCursorMaskBytes = 256;
const int kMaskBitsPerByte = 8;
const short kIndexedCursorBitsPerPixel = 8;
const unsigned long kCursorResourceLookupError = 0x715;
}

const char* CCursor::GetClassName()
{
    return kCursorClassName;
}

__declspec(noinline) void* CCursor::CastTo(const char* className)
{
    if (className == kCursorClassName)
        return this;

    return CObject::CastTo(className);
}

const char* CWinCursor::GetClassName()
{
    return kWinCursorClassName;
}

void* CWinCursor::CastTo(const char* className)
{
    if (className == kWinCursorClassName)
        return this;

    return CCursor::CastTo(className);
}

CWinCursor::CWinCursor(const char* name, int load)
{
    if (!load)
        return;

    SetLastError(0);
    handle = LoadCursorA(g_applicationInstance, name);
    if (handle || GetLastError() != kCursorResourceLookupError)
        return;

    if (strcmp(name, kCrossCursorName) == 0)
        handle = LoadCursorA(nullptr, IDC_CROSS);
    if (strcmp(name, kWaitCursorName) == 0)
        handle = LoadCursorA(nullptr, IDC_WAIT);
    if (strcmp(name, kArrowCursorName) == 0)
        handle = LoadCursorA(nullptr, IDC_ARROW);
    if (strcmp(name, kSizeAllCursorName) == 0)
        handle = LoadCursorA(nullptr, IDC_SIZEALL);
    if (strcmp(name, kAppStartingCursorName) == 0)
        handle = LoadCursorA(nullptr, IDC_APPSTARTING);
}

HCURSOR GetNativeCursorHandle(CCursor* cursor)
{
    if (!cursor)
        return LoadCursorA(nullptr, IDC_ARROW);

    CWinCursor* nativeCursor = static_cast<CWinCursor*>(cursor->CastTo(kWinCursorClassName));
    if (nativeCursor)
        return static_cast<HCURSOR>(nativeCursor->handle);

    CBitmap* image = cursor->image;
    if (!image || image->bitsPerPixel != kIndexedCursorBitsPerPixel)
        return LoadCursorA(nullptr, IDC_ARROW);

    const short width = static_cast<short>(GetSystemMetrics(SM_CXCURSOR));
    const short height = static_cast<short>(GetSystemMetrics(SM_CYCURSOR));
    unsigned char andMask[kCursorMaskBytes];
    unsigned char xorMask[kCursorMaskBytes];
    stl::fill_n(andMask, kCursorMaskBytes, static_cast<unsigned char>(0xff));
    stl::fill_n(xorMask, kCursorMaskBytes, static_cast<unsigned char>(0));

    LockMemory(image->pixelsHandle);
    for (int x = 0; x < width; ++x)
    {
        for (int y = 0; y < height; ++y)
        {
            if (x >= image->width || y >= image->height)
                continue;

            unsigned char* pixel = static_cast<unsigned char*>(image->GetPixelAddress(x, y));
            if (!pixel || static_cast<unsigned int>(*pixel) == cursor->transparentIndex)
                continue;

            const unsigned char bit = static_cast<unsigned char>(
                1 << (kMaskBitsPerByte - 1 - x % kMaskBitsPerByte));
            const int byteIndex = x / kMaskBitsPerByte
                + ((width + kMaskBitsPerByte - 1) / kMaskBitsPerByte) * y;
            andMask[byteIndex] &= static_cast<unsigned char>(~bit);
            if (*pixel != 0)
                xorMask[byteIndex] |= bit;
        }
    }
    UnlockMemory(image->pixelsHandle);

    return CreateCursor(g_applicationInstance, cursor->hotspotX, cursor->hotspotY,
                        width, height, andMask, xorMask);
}
