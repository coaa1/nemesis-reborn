#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "ui/Window.h"
#include "world/Pathfinder.h"
#include "world/SmartPathfinder.h"

class CBitmap;
class CVXPathfinder;
class CVXSmartPathfinder;
class Point32;
class Rect16;

#pragma pack(push, 2)
class PathfinderDebugWindow : public CWindow
{
public:
    virtual ~PathfinderDebugWindow();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    PathfinderDebugWindow();
    int EvaluatePathCost(CVXPathfinder* pathfinder, unsigned int drawColor);
    void BenchmarkPathfinders();

    Point32 start;
    Point32 target;
    CVXSmartPathfinder* pathfinder;
};
#pragma pack(pop)

void __stdcall DrawPathfinderDebugPath(stl::vector<Point32>* points, unsigned int color);

extern CBitmap* g_pathfinderDebugBitmap;
