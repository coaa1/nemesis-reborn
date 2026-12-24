#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Settlement.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CBitmap;
class CDC;
class CVXSettlement;
class CWindow;
class EntityResource;
class Point16;
class Point32;
class Rect16;
class Rect32;
struct ZoomMapColorSelection;
class ZoomMapView;

#pragma pack(push, 2)
// Candidate player colors selected by successive bytes of a mask.
struct ZoomMapColorSelection
{

    unsigned int mask;
    unsigned int indices[4];
    int count;
};

class CVXZoomMapOutlineIcon : public CUIControl, virtual public CObject
{
public:
    virtual ~CVXZoomMapOutlineIcon();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HitTest(const void* point);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void UpdateColor(const ZoomMapColorSelection* selection);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXZoomMapOutlineIcon(CVXSettlement* settlement);
    void UpdateBounds();
    void SetSelected(int selected);
    void SetHovered(int hovered);

    Point16 center;
    Rect16 imageBounds;
    CBitmap* baseImage;
    CBitmap* overlayImage;
    unsigned int colorIndex;
    unsigned int color;
    int selected;
    int hovered;
    CVXSettlement* object;
    CVXZoomMapOutlineIcon* linkedIcon;
};

// Interface through which map windows and outline icons drive the zoom map.
class ZoomMapInterface
{
public:
    virtual const char* SetMapImage(Rect16 bounds, CBitmap* source) = 0;
    virtual Rect16* GetBounds(Rect16* output) = 0;
    virtual Rect16 GetSourceBounds() = 0;
    virtual void SetSourceBounds(Rect16 bounds) = 0;
    virtual void Show() = 0;
    virtual int Hide() = 0;
    virtual void Toggle() = 0;
    virtual int SetHotkeyDisabled(int disabled) = 0;
    virtual void HandleHotkey(unsigned int message, unsigned int key, unsigned int keyData) = 0;
    virtual void HandleMapInput(unsigned int message, Point32* position, unsigned int target) = 0;
    virtual void CaptureMapViewCenter() = 0;
    virtual void Invalidate() = 0;
    virtual const char* RefreshMapIcons() = 0;
    virtual bool IsVisible() = 0;
    virtual CBitmap* GetTerrainSourceBitmap(int detach) = 0;
    virtual void OnOutlinePointerEnter() = 0;
    virtual void OnOutlinePointerLeave() = 0;
    virtual int IsCommandHintSuppressed() = 0;
    virtual Point32 UnscalePoint(const Point32& point) = 0;
    void GetTargetBounds(Rect16* output)
    {
        GetBounds(output);
    }
    int OnMarkerNavigation()
    {
        return Hide();
    }
    void SetInputEnabled(int enabled)
    {
        SetHotkeyDisabled(enabled);
    }
    void SetDesktop()
    {
        Toggle();
    }
    void HandleMarkerInput(unsigned int message, Point32* position, unsigned short objectId)
    {
        HandleMapInput(message, position, objectId);
    }
    void ActivateFromNote()
    {
        Show();
    }
    void GetSourceBounds(Rect16* output)
    {
        *output = GetSourceBounds();
    }
};

// Zoom map: a dialog that draws the whole map and is driven through ZoomMapInterface.
class ZoomMapView : virtual public InterfaceDialog, virtual public ZoomMapInterface
{
public:
    ZoomMapView(CWindow* parent, int hotkey);
    ~ZoomMapView();
    virtual Rect16 GetSourceBounds();
    virtual void SetSourceBounds(Rect16 bounds);
    virtual const char* SetMapImage(Rect16 bounds, CBitmap* source);
    virtual Rect16* GetBounds(Rect16* output);
    virtual void Invalidate();
    virtual bool IsVisible();
    virtual CBitmap* GetTerrainSourceBitmap(int detach);
    virtual void OnOutlinePointerEnter();
    virtual void OnOutlinePointerLeave();
    virtual int IsCommandHintSuppressed();
    virtual const char* RefreshMapIcons();
    void DrawObjectConnections(CDC* renderer);
    const char* RebuildMapObjectBitmap();
    virtual int HandleEvent(void* event);
    virtual void HandleMapInput(unsigned int message, Point32* position, unsigned int target);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int SetHotkeyDisabled(int disabled);
    virtual void HandleHotkey(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void CaptureMapViewCenter();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void DrawContents(void* renderer, Rect16* clip);
    virtual void Show();
    virtual int Hide();
    virtual void Toggle();
    Point32* ScalePointToZoomMap(Point32* output, const Point32* input);
    Rect32* ScaleRectangleToZoomMap(Rect32* output, const Rect32* input);
    virtual Point32 UnscalePoint(const Point32& point);
    Rect32* TransformRectangleCorners(Rect32* output, const Rect32* input);
    Rect32* ProjectWorldRectangleToZoomMap(Rect32* output, const Rect32* input);
    void ApplyTerrainIntervalMask(int left, int top, int right, int bottom);

    Point32 screenOrigin;
    int imageRight;
    int imageBottom;
    CBitmap* mapBitmap;
    CBitmap* terrainSourceBitmap;
    CBitmap* pointIcon;
    CBitmap* arrowIcon;
    int pointTransparentColor;
    int arrowTransparentColor;
    int connectionsEnabled;
    int minimapEmptyColor;
    int projectionWidth;
    int projectionHeight;
    int sourceWidth;
    int sourceHeight;
    int worldOriginY;
    int worldOriginX;
    int visible;
    int hotkeyDisabled;
    int hotkeyPressed;
    short primaryHotkey;
    short secondaryHotkey;
    unsigned int hotkeyPressTime;
    int toggleThreshold;
    Rect16 sourceImageBounds;
    int unusedFlag;
    Point32 viewCenter;
    Point32 hoverPosition;
    int selectionState;
    int pointerInside;
};
#pragma pack(pop)

Point32* __stdcall ProjectWorldPosition(Point32* result, int x, int y);
bool __stdcall FindTerrainLayerBoundaryDown(Point32* point, int targetY);
void DestroyZoomMapTerrainBoundaryBuffers();
CBitmap* LoadScaledZoomMapOutlineBitmap(EntityResource* resource, const char* name);
CBitmap* LoadZoomMapColorOutlineBitmap(EntityResource* resource);
CBitmap* LoadZoomMapBlackOutlineBitmap(EntityResource* resource);

extern const void* const kZoomMapTrailingBaseVtable[];
extern const int kZoomMapInterfaceBaseOffsets[];
extern const int kZoomMapViewBaseOffsets[4];
extern const char* g_zoomMapOutlineIconClassName;
extern stl::vector<int> g_zoomMapTerrainBoundaries[1600];
extern unsigned char g_zoomMapBoundaryInitializationFlags;
extern int* g_zoomMapTerrainBoundaryCursors[1600];
extern ZoomMapView* g_zoomMapView;
extern unsigned char g_reserveZoomMapBoundaryCapacity;
