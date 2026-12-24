#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"

class CWindow;
class ExplorerWindowState;
class Rect16;
class Rect32;

#pragma pack(push, 2)
// Saved explorer bounds, browser path, focused control identifier, and caret position.
class ExplorerWindowState
{
public:
    ~ExplorerWindowState();
    ExplorerWindowState(const ExplorerWindowState& source);
    ExplorerWindowState()
    {
    }

    Rect32 bounds;
    stl::string path;
    int focusedControlId;
    int caretPosition;
};
#pragma pack(pop)

int InitializeSavedExplorerWindowStates();
void DestroySavedExplorerWindowStates();
void CaptureToolWindowState();
void RestoreToolWindowState();

extern CWindow* g_explorerWindow;
extern Rect32 g_savedMapToolsBounds;
extern int g_savedExplorerWindowTop;
extern int g_savedExplorerWindowRight;
extern int g_savedExplorerWindowBottom;
extern int g_savedMapToolsExpanded;
extern unsigned short g_savedMapToolsCollapsedHeight;
extern bool g_savedMapToolsVisible;
extern Rect16 g_savedMiniMapWindowBounds;
extern bool g_savedMiniMapWindowExists;
extern bool g_savedMiniMapEnlarged;
extern stl::vector<ExplorerWindowState> g_savedExplorerWindowStates;
extern ExplorerWindowState* g_savedExplorerWindowStatesEnd;
extern ExplorerWindowState* g_savedExplorerWindowStatesCapacityEnd;
