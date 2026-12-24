#pragma once
#include "stl/algorithm.h"
#include "stl/vector.h"
#include "base/BitMask128.h"
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "resource/XmlParser.h"
#include "ui/MapViewportWindow.h"
#include "world/DecorObject.h"
#include "world/MapObject.h"
#include "world/Visible.h"

struct BitMask128;
class CBitmap;
class CVXHealthBars;
class CVXMapObj;
class CVXTranslucentUnits;
struct DecorObjectIterator;
class MapView;
class Point32;
class Rect32;
class SpatialBitGrid;
struct VisibleBoundsRefresher;
struct VisibleObjectList;
class VisibleSortNode;
class ZBinConfiguration;

#pragma pack(push, 2)
#pragma pack(push, 1)
// Function object that refreshes the view bounds of one visible object.
struct VisibleBoundsRefresher
{
};
#pragma pack(pop)

// Map-view state owning dirty-region masks, projected bounds, and object collections.
class MapView
{
public:
    MapView();
    void UpdateProjectedMapBounds();
    ~MapView();
    Rect32* GetSpatialQueryBounds(Rect32* result, const Rect32* bounds);
    CVXMapObj* FindObjectNearProjectedPoint(const Point32* position, unsigned int (*filter)(CVXMapObj*));
    void CenterOn(int centerX, int centerY, unsigned int flags);
    void SetViewport(Rect32 rectangle, CBitmap* scrollSurface);
    void DrawRegion(void* target, const Rect32* bounds, void* items);
    unsigned int ExtractDirtyRectangles(Rect32* output, unsigned int capacity);
    void InvalidateRectangle(const Rect32* rectangle);
    void CollectRedrawObjects(void* destination, int all);
    int GetRectangleCellCoverage(const Rect32* rectangle, BitMask128* columnMask, unsigned int* rowRange);
    void InvalidateRectangleOutline(const Rect32* bounds);
    void RedrawMap();
    unsigned int GetRegionMask(int left, int top, int right, int bottom);
    Rect32* UnprojectTerrainBounds(Rect32* result, int left, int top, int right, int bottom);
    void ScreenToProjectedMapPoint(Point32* result, int x, int y);
    Point32 ViewToProjectedMapPoint(int x, int y);
    void DestroyUnmarkedVisibleEntities();
    void RefreshVisibleObjectBounds(const VisibleBoundsRefresher& refresher);
    void SetViewport(Rect32 rectangle, unsigned int scrollSurface)
    {
        SetViewport(rectangle, reinterpret_cast<CBitmap*>(scrollSurface));
    }
    void SetViewport(Rect32 rectangle, int scrollSurface)
    {
        SetViewport(rectangle, reinterpret_cast<CBitmap*>(scrollSurface));
    }
    DecorObjectIterator* BeginObjectIteration()
    {
        unsigned int bin = 0;
        while (bin < zBinCount && !zBinLists[bin]->head)
        {
            ++bin;
        }
        DecorObjectIterator* iterator = new DecorObjectIterator;
        if (iterator)
        {
            iterator->node = bin < zBinCount ? zBinLists[bin]->head : nullptr;
        }
        return iterator;
    }
    void AdvanceObjectIterator(DecorObjectIterator* iterator)
    {
        VisibleSortNode* current = iterator->node;
        iterator->node = current->next;
        if (iterator->node)
        {
            return;
        }
        // The node's list head is the bin list it belongs to: continue with the next bin that holds nodes.
        const VisibleObjectList* list = reinterpret_cast<const VisibleObjectList*>(current->listHead);
        for (unsigned int bin = static_cast<unsigned int>(stl::find(zBinLists.begin(), zBinLists.end(), list) - zBinLists.begin()) + 1;
             bin < zBinCount; ++bin)
        {
            if (zBinLists[bin]->head)
            {
                iterator->node = zBinLists[bin]->head;
                return;
            }
        }
    }

    Rect32 selectionOutline;
    BitMask128 dirtyRegionMasks[75];
    int hasDirtyRegions;
    int viewportPresentationPending;
    Rect32 viewport;
    Rect32 projectedMapBounds;
    stl::vector<int> zBinStartZ;
    stl::vector<int> zBinSorting;
    stl::vector<VisibleObjectList*> zBinLists;
    unsigned int zBinCount;
};

// XML configuration holding paired Z-bin sorting flags and ascending start-Z thresholds.
class ZBinConfiguration : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    void Load();
    void ApplyToMapView(MapView* destination);
    ~ZBinConfiguration();

    stl::vector<int> sorting;
    stl::vector<int> startZ;
};

// Provisional viewport record containing an invalidation sentinel and four copied boundaries.
class ViewportBoundsCache
{
public:

    int invalidationSentinel;
    Rect32 cachedBounds;
};
#pragma pack(pop)

CVXMapObj* SelectObjectWithGreaterY(CVXMapObj* first, CVXMapObj* second);
VisibleSortNode* __stdcall ReorderVisibleSortNode(VisibleSortNode* node);
Point32* __stdcall UnprojectTerrainPoint(Point32* result, int x, int projectedY);
Point32* __stdcall UnprojectTerrainPointFromHint(Point32* result, int x, int projectedY, Point32 hint);

extern unsigned int g_viewRegionCellMasks[32];
extern CVXTranslucentUnits* g_translucentUnits;
extern SpatialBitGrid* g_entityCoverageSnapshotSource;
extern CVXHealthBars* g_healthBars;
extern ZBinConfiguration* g_mapZBinConfiguration;
extern unsigned char g_forceFullViewRedraw;
extern int g_mapInputTop;
extern int g_mapInputBottom;
