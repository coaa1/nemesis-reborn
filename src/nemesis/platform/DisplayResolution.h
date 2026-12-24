#pragma once
#include "stl/vector.h"
#include "platform/Win32.h"

struct DisplayResolution;

#pragma pack(push, 2)
// Display width and height stored as two integers.
struct DisplayResolution
{

    int width;
    int height;
};
#pragma pack(pop)

unsigned long FindCurrentDisplayModeIndex();
const char* Set16BitDisplayMode(unsigned int width, unsigned int height, unsigned int frequency);
void SaveCurrentDisplayMode();
const char* SetDisplayResolution(unsigned int width, unsigned int height);

extern stl::vector<DisplayResolution> g_displayResolutions;
extern DEVMODEA g_savedDisplayMode;
extern unsigned int g_displayAreaThresholdFactorLeft;
extern unsigned int g_displayAreaThresholdFactorRight;
extern unsigned int g_displayParameterForSmallerAreas;
