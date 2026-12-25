#include "ui/MapView.h"

#include "base/BitMask128.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/TextParsing.h"
#include "game/GameSoundManager.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "resource/XmlParser.h"
#include "ui/AmbientSoundController.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/HealthBars.h"
#include "ui/MapViewportWindow.h"
#include "ui/ObjectPicking.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TranslucentUnits.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/MapObject.h"
#include "world/SpatialCoverage.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int ProjectionScale = 181;
constexpr unsigned int InverseProjectionScale = 362;
constexpr int ProjectionFractionBits = 8;
constexpr int TerrainSampleSpacing = 32;
constexpr int MaximumTerrainHeight = 255;
constexpr int UnsetProjectedSample = -10000;
constexpr int PickRegionSize = 1023;
constexpr int PickRetryDistance = 10;
constexpr int InitialPickDistanceSquared = 200000000;

int AddWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) + static_cast<unsigned int>(right));
}

int SubtractWrapped(int left, int right)
{
    return static_cast<int>(static_cast<unsigned int>(left) - static_cast<unsigned int>(right));
}

int ProjectMapY(int y)
{
    return static_cast<int>(static_cast<unsigned int>(y) * ProjectionScale) >> ProjectionFractionBits;
}

int SampleProjectedTerrainY(Point32& sample, int x, int y)
{
    sample.x = x;
    sample.y = y;
    const unsigned int height = g_world->SampleHeight(&sample);
    return static_cast<int>(static_cast<unsigned int>(ProjectMapY(sample.y)) - height);
}

int InterpolateTerrainY(int y, int projectedY, int lower, int upper)
{
    const int numerator = static_cast<int>(
        (static_cast<unsigned int>(projectedY) - static_cast<unsigned int>(lower)) * TerrainSampleSpacing);
    const int denominator = static_cast<int>(
        static_cast<unsigned int>(upper) - static_cast<unsigned int>(lower));
    return static_cast<int>(static_cast<unsigned int>(y) + static_cast<unsigned int>(numerator / denominator));
}

Rect32 ProjectWorldBounds(const Rect32& bounds)
{
    return Rect32(bounds.left, ProjectMapY(bounds.top), bounds.right, ProjectMapY(bounds.bottom));
}

bool IsVisibleNodeOrderedBeforeOrEqual(const VisibleSortNode& first, const VisibleSortNode& second)
{
    if (first.sortValue != second.sortValue)
    {
        return first.sortValue < second.sortValue;
    }
    if (first.cachedY != second.cachedY)
    {
        return first.cachedY < second.cachedY;
    }
    return first.cachedX >= second.cachedX;
}

void ExtendQueryAtMapEdges(Rect32& query, const Rect32& projectedQuery, const Rect32& mapBounds)
{
    if (projectedQuery.bottom >= mapBounds.bottom)
    {
        query.bottom = g_world->bounds.bottom;
    }
    else if (projectedQuery.top <= mapBounds.top)
    {
        query.top = g_world->bounds.top;
    }
}

constexpr int RegionMaskWordCount = 4;
constexpr unsigned int SelectionOutlineColor = 0xffff;
constexpr unsigned int SelectionOutlinePattern = 0xffff;

unsigned int GetBinCount(const MapView& view)
{
    return view.zBinCount;
}

Rect16 NarrowRectangle(const Rect32& source)
{
    Rect16 narrowed;
    narrowed.left = static_cast<short>(source.left);
    narrowed.top = static_cast<short>(source.top);
    narrowed.right = static_cast<short>(source.right);
    narrowed.bottom = static_cast<short>(source.bottom);
    return narrowed;
}

bool Intersects(const BitMask128& first, const BitMask128& second)
{
    for (int word = 0; word < RegionMaskWordCount; ++word)
    {
        if (first[word] & second[word])
        {
            return true;
        }
    }
    return false;
}

// Consumes the row range: it starts at the first intersecting row afterwards, or is empty.
bool AdvanceToIntersectingRow(const BitMask128* rowMasks, unsigned int (&rows)[2], const BitMask128& columns)
{
    for (; rows[0] <= rows[1]; ++rows[0])
    {
        if (Intersects(rowMasks[rows[0]], columns))
        {
            return true;
        }
    }
    return false;
}

void DestroyCoverageSnapshot()
{
    if (g_entityCoverageSnapshotSource)
    {
        g_entityCoverageSnapshotSource->SpatialBitGrid::~SpatialBitGrid();
        ::operator delete(g_entityCoverageSnapshotSource);
        g_entityCoverageSnapshotSource = nullptr;
    }
}

bool AreEqual(const Rect32& first, const Rect32& second)
{
    return first.left == second.left && first.top == second.top && first.right == second.right &&
        first.bottom == second.bottom;
}

void ShiftInside(Rect32& rectangle, const Rect32& limits)
{
    if (rectangle.left < limits.left)
    {
        rectangle.right += limits.left - rectangle.left;
        rectangle.left = limits.left;
    }
    if (rectangle.right > limits.right)
    {
        rectangle.left += limits.right - rectangle.right;
        rectangle.right = limits.right;
    }
    if (rectangle.top < limits.top)
    {
        rectangle.bottom += limits.top - rectangle.top;
        rectangle.top = limits.top;
    }
    if (rectangle.bottom > limits.bottom)
    {
        rectangle.top += limits.bottom - rectangle.bottom;
        rectangle.bottom = limits.bottom;
    }
}

const unsigned int MaxDirtyRectangles = 512;
const int ScrollAlignment = 4;
const unsigned int WorldExtent = 32768;

// Moves the rectangle horizontally onto the nearest multiple of the alignment; halfway goes right.
void AlignHorizontally(Rect32& rectangle)
{
    const int remainder = rectangle.left & (ScrollAlignment - 1);
    if (!remainder)
    {
        return;
    }
    const int shift = remainder < ScrollAlignment / 2 ? -remainder : ScrollAlignment - remainder;
    rectangle.left += shift;
    rectangle.right += shift;
}

bool Overlaps(const Rect32& first, const Rect32& second)
{
    return first.right >= second.left && first.left <= second.right
        && first.bottom >= second.top && first.top <= second.bottom;
}

void MarkDirty(MapView& view, const Rect32& rectangle)
{
    BitMask128 columns = {};
    unsigned int rowRange[2] = {};
    if (!view.GetRectangleCellCoverage(&rectangle, &columns, rowRange))
    {
        return;
    }
    view.hasDirtyRegions = 1;
    for (unsigned int row = rowRange[0]; row <= rowRange[1]; ++row)
    {
        BitMask128 combined;
        view.dirtyRegionMasks[row] = *UnionBitMasks(&combined, &columns, &view.dirtyRegionMasks[row]);
    }
}

// Moves the pixels both viewports share and marks the strips around them that scrolled into view.
void ScrollPixels(MapView& view, const Rect32& previous, CBitmap* surface)
{
    const Rect32& current = view.viewport;
    const Rect32 shared(stl::max(current.left, previous.left), stl::max(current.top, previous.top),
                        stl::min(current.right, previous.right), stl::min(current.bottom, previous.bottom));
    Move16BitSurfaceRectangle(surface, shared.left - previous.left, shared.top - previous.top,
                              shared.left - current.left, shared.top - current.top,
                              shared.right - shared.left + 1, shared.bottom - shared.top + 1);

    // Without a shared part the strips would reach outside the viewport, so each one is clipped to it.
    const int leftStripEnd = stl::min(current.right, shared.left - 1);
    const int topStripEnd = stl::min(current.bottom, shared.top - 1);
    const int rightStripStart = stl::max(current.left, shared.right + 1);
    const int bottomStripStart = stl::max(current.top, shared.bottom + 1);
    MarkDirty(view, Rect32(current.left, current.top, leftStripEnd, current.bottom));
    MarkDirty(view, Rect32(current.left, current.top, current.right, topStripEnd));
    MarkDirty(view, Rect32(rightStripStart, current.top, current.right, current.bottom));
    MarkDirty(view, Rect32(current.left, bottomStripStart, current.right, current.bottom));
}

// Deletes the objects of the lowest layer that ask for it and no longer reach into the viewport.
void DestroyObjectsOutside(MapView& view, const Rect32& bounds)
{
    // Deleting an object unregisters it, so the candidates are collected before the first one goes.
    stl::vector<CVXVisible*> objects;
    DecorObjectIterator* iterator = view.BeginObjectIteration();
    while (iterator->node)
    {
        if (iterator->node->layerIndex == 0)
        {
            objects.push_back(iterator->node->owner);
        }
        view.AdvanceObjectIterator(iterator);
    }
    delete iterator;

    for (CVXVisible*& object : objects)
    {
        const Rect32& reach = object->updateBounds;
        if (object->UpdateView() && !Overlaps(reach, bounds))
        {
            delete object;
        }
    }
}

constexpr int DirtyCellShift = 4;
constexpr int DirtyCellSize = 1 << DirtyCellShift;
constexpr int DirtyRowCount = 75;
constexpr int MaskWordCount = 4;
constexpr int BitsPerMaskWord = 32;
constexpr int DirtyColumnCount = MaskWordCount * BitsPerMaskWord;

BitMask128 MakeColumnMask(int firstColumn, int lastColumn)
{
    BitMask128 mask = {};
    for (int word = 0; word < MaskWordCount; ++word)
    {
        const int baseColumn = word * BitsPerMaskWord;
        const int firstBit = stl::max(0, firstColumn - baseColumn);
        const int lastBit = stl::min(BitsPerMaskWord - 1, lastColumn - baseColumn);
        if (firstBit <= lastBit)
        {
            mask.words[word] = (~0u << firstBit) & (~0u >> (BitsPerMaskWord - 1 - lastBit));
        }
    }
    return mask;
}

unsigned int MakeMaskWord(int firstBit, int lastBit)
{
    const unsigned int span = static_cast<unsigned int>(lastBit) - static_cast<unsigned int>(firstBit);
    if (span == BitsPerMaskWord - 1)
    {
        return ~0u;
    }
    const unsigned int bitCount = (span + 1u) & (BitsPerMaskWord - 1);
    const unsigned int shift = static_cast<unsigned int>(firstBit) & (BitsPerMaskWord - 1);
    return ((1u << bitCount) - 1u) << shift;
}

constexpr unsigned int ViewRegionColumns = 8;
constexpr unsigned int ViewRegionRows = 4;
constexpr int ScreenMapVerticalOffset = 80;
constexpr int MissingZBinAttribute = -1;

int ParseAttributeInteger(const XmlAttribute& attribute)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(attribute.value).c_str()));
}

const unsigned int kZBinXmlBufferCapacity = 0x800;

// What RefreshVisibleObjectBounds (00480840) does for one object; VC6 expanded it into the loop below.
void RefreshObjectBounds(CVXVisible* object)
{
    if (!object)
        return;
    CObject* base = object;
    if (!base)
        return;
    CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(base->CastTo(g_cvxVisibleObjClassName));
    if (!visible || !visible->owner)
        return;

    visible->InvalidateView();
    visible->owner->UpdateVisibleObject();
    Rect32 temporary;
    const Rect32* animationBounds = visible->GetCurrentAnimationBounds(&temporary);
    visible->SetViewBounds(
        static_cast<unsigned int>(animationBounds->left) + visible->x,
        static_cast<unsigned int>(animationBounds->top) + visible->y,
        static_cast<unsigned int>(animationBounds->right) + visible->x,
        static_cast<unsigned int>(animationBounds->bottom) + visible->y);
    visible->InvalidateView();
}
}

MapView::MapView() : dirtyRegionMasks{}
{
    g_mapView = this;
    for (BitMask128& mask : dirtyRegionMasks)
    {
        mask = BitMask128{};
    }
    hasDirtyRegions = 0;
    viewportPresentationPending = 0;
    viewport = Rect32(0, 0, -1, -1);

    if (!g_mapZBinConfiguration)
    {
        g_mapZBinConfiguration = new ZBinConfiguration;
        g_mapZBinConfiguration->Load();
    }
    g_mapZBinConfiguration->ApplyToMapView(this);
    projectedMapBounds = ProjectWorldBounds(g_world->bounds);
    projectedMapBounds.bottom = SubtractWrapped(projectedMapBounds.bottom, MaximumTerrainHeight);
    projectedMapBounds.Inflate(0, 0, -TerrainSampleSpacing, -TerrainSampleSpacing);
    selectionOutline = Rect32(0, 0, -1, -1);
    g_translucentUnits = new CVXTranslucentUnits;
    if (!g_editorMode)
    {
        g_healthBars = new CVXHealthBars;
    }
}

void MapView::UpdateProjectedMapBounds()
{
    projectedMapBounds = ProjectWorldBounds(g_world->bounds);
    projectedMapBounds.bottom = SubtractWrapped(projectedMapBounds.bottom, MaximumTerrainHeight);
    projectedMapBounds.right = SubtractWrapped(projectedMapBounds.right, TerrainSampleSpacing);
    projectedMapBounds.bottom = SubtractWrapped(projectedMapBounds.bottom, TerrainSampleSpacing);
}

MapView::~MapView()
{
    DestroyCoverageSnapshot();
    delete g_translucentUnits;
    g_translucentUnits = nullptr;
    delete g_healthBars;
    g_healthBars = nullptr;
    delete g_mapZBinConfiguration;
    g_mapZBinConfiguration = nullptr;

    for (auto list = zBinLists.begin(); list != zBinLists.end(); ++list)
    {
        delete *list;
    }
}

Rect32* MapView::GetSpatialQueryBounds(Rect32* result, const Rect32* bounds)
{
    Rect32 query;
    UnprojectTerrainBounds(&query, bounds->left, bounds->top, bounds->right, bounds->bottom);
    ExtendQueryAtMapEdges(query, *bounds, projectedMapBounds);
    *result = query;
    return result;
}

CVXMapObj* MapView::FindObjectNearProjectedPoint(const Point32* position, unsigned int (*filter)(CVXMapObj*))
{
    const Point32 directions[] =
    {
        {1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, -1}, {-1, 1}, {1, -1}
    };
    Rect32 bounds(0, 0, PickRegionSize, PickRegionSize);
    Point32 origin;
    bounds.GetCenter(&origin);
    bounds.Offset(SubtractWrapped(position->x, origin.x), SubtractWrapped(position->y, origin.y));
    bounds.left = stl::max(bounds.left, g_mapView->projectedMapBounds.left);
    bounds.top = stl::max(bounds.top, g_mapView->projectedMapBounds.top);
    bounds.right = stl::min(bounds.right, g_mapView->projectedMapBounds.right);
    bounds.bottom = stl::min(bounds.bottom, g_mapView->projectedMapBounds.bottom);
    Rect32 region;
    UnprojectTerrainBounds(&region, bounds.left, bounds.top, bounds.right, bounds.bottom);
    ExtendQueryAtMapEdges(region, bounds, projectedMapBounds);

    ObjectPickState search;
    ObjectPlayerQueryMasks masks;
    masks.Initialize(g_game->currentPlayer->playerIndex, ~0u);
    search.objectMask = masks.spatialMask;
    search.factionMask = masks.playerMask;
    search.screenX = position->x;
    search.screenY = position->y;
    search.filter = filter;
    search.bestVisualHit = nullptr;
    search.nearestUnit = nullptr;
    search.bestHitPriority = 0;
    search.bestHitY = 0;
    search.bestHitX = 0;
    search.distanceSquared = InitialPickDistanceSquared;
    Point32 transformed;
    UnprojectTerrainPoint(&transformed, search.screenX, search.screenY);
    search.worldX = transformed.x;
    search.worldY = transformed.y;
    {
        RectangleArea area;
        area.bounds = region;
        g_world->FindPickCandidatesInArea(&area, &search);
    }

    if (!search.bestVisualHit && !search.nearestUnit)
    {
        for (const Point32& direction : directions)
        {
            search.screenX = stl::min(stl::max(AddWrapped(position->x, direction.x * PickRetryDistance), 0),
                                      g_mapView->viewport.right);
            search.screenY = stl::min(stl::max(AddWrapped(position->y, direction.y * PickRetryDistance), 0),
                                      g_mapView->viewport.bottom);
            UnprojectTerrainBounds(&region, bounds.left, bounds.top, bounds.right, bounds.bottom);
            ExtendQueryAtMapEdges(region, bounds, projectedMapBounds);
            Rect32 nextRegion = region;
            RectangleArea area(&nextRegion);
            g_world->FindPickCandidatesInArea(&area, &search);
        }
    }
    return SelectObjectWithGreaterY(search.bestVisualHit, search.nearestUnit);
}

__declspec(noinline) CVXMapObj* SelectObjectWithGreaterY(CVXMapObj* first, CVXMapObj* second)
{
    if (!first)
    {
        return second;
    }
    if (second && first->position.y <= second->position.y)
    {
        return second;
    }
    return first;
}

void MapView::CenterOn(int centerX, int centerY, unsigned int flags)
{
    Rect32 rectangle = viewport;
    const int offsetX = SubtractWrapped(centerX, AddWrapped(viewport.left, viewport.right) / 2);
    const int offsetY = SubtractWrapped(centerY, AddWrapped(viewport.top, viewport.bottom) / 2);
    rectangle.left = AddWrapped(rectangle.left, offsetX);
    rectangle.right = AddWrapped(rectangle.right, offsetX);
    rectangle.top = AddWrapped(rectangle.top, offsetY);
    rectangle.bottom = AddWrapped(rectangle.bottom, offsetY);

    if (rectangle.left < projectedMapBounds.left)
    {
        rectangle.right = AddWrapped(rectangle.right,
                                         SubtractWrapped(projectedMapBounds.left, rectangle.left));
        rectangle.left = projectedMapBounds.left;
    }
    if (rectangle.right > projectedMapBounds.right)
    {
        rectangle.left = AddWrapped(rectangle.left,
                                         SubtractWrapped(projectedMapBounds.right, rectangle.right));
        rectangle.right = projectedMapBounds.right;
    }
    if (rectangle.top < projectedMapBounds.top)
    {
        rectangle.bottom = AddWrapped(rectangle.bottom,
                                         SubtractWrapped(projectedMapBounds.top, rectangle.top));
        rectangle.top = projectedMapBounds.top;
    }
    if (rectangle.bottom > projectedMapBounds.bottom)
    {
        rectangle.top = AddWrapped(rectangle.top,
                                         SubtractWrapped(projectedMapBounds.bottom, rectangle.bottom));
        rectangle.bottom = projectedMapBounds.bottom;
    }

    SetViewport(rectangle, flags);
    g_zoomMap->CaptureMapViewCenter();
}

void MapView::SetViewport(Rect32 rectangle, CBitmap* scrollSurface)
{
    const Rect32 previousViewport = viewport;
    if (!AreEqual(rectangle, viewport))
    {
        AlignHorizontally(rectangle);
    }
    ShiftInside(rectangle, projectedMapBounds);

    // A full buffer may have dropped rectangles: redraw everything that was visible instead.
    Rect32 dirtyRectangles[MaxDirtyRectangles];
    unsigned int dirtyCount = ExtractDirtyRectangles(dirtyRectangles, MaxDirtyRectangles);
    if (dirtyCount == MaxDirtyRectangles)
    {
        dirtyRectangles[0] = previousViewport;
        dirtyCount = 1;
    }

    viewport = rectangle;
    viewportPresentationPending = 1;
    hasDirtyRegions = 0;
    memset(dirtyRegionMasks, 0, sizeof(dirtyRegionMasks));
    while (dirtyCount)
    {
        MarkDirty(*this, dirtyRectangles[--dirtyCount]);
    }

    g_world->terrainView->SetBounds(viewport);
    if (scrollSurface)
    {
        ScrollPixels(*this, previousViewport, scrollSurface);
    }
    else
    {
        MarkDirty(*this, rectangle);
    }
    DestroyObjectsOutside(*this, rectangle);

    Rect32 queryBounds;
    const unsigned int allObjects = ~0u;
    {
        RectangleArea area(GetSpatialQueryBounds(&queryBounds, &rectangle));
        g_world->ReapplyPositionsInArea(&area, &allObjects);
    }
    DecorExclusionRegion previousRegion;
    g_world->CreateDecorOutsideExcludedBounds(GetSpatialQueryBounds(&queryBounds, &rectangle),
                                              previousRegion.InvalidateAndCopyBounds(&previousViewport));

    if (!g_entityCoverageSnapshotSource)
    {
        g_entityCoverageSnapshotSource = new SpatialBitGrid(WorldExtent, WorldExtent);
    }
    g_entityCoverageSnapshotSource->RebuildEntityCoverage();
    g_game->fog->UpdateObjectVisibility();
    g_soundManager->UpdateChannelVolumesAndPanning();
    g_ambientSoundController->UpdateViewport(rectangle.left, rectangle.top);
}

void MapView::DrawRegion(void* target, const Rect32* bounds, void* items)
{
    CDC* surface = static_cast<CDC*>(target);
    const auto& nodes = *static_cast<stl::vector<VisibleSortNode*>*>(items);
    Rect16 savedClip;
    surface->GetClipRect(&savedClip);
    Rect16 clip = NarrowRectangle(*bounds);
    surface->SetClipRect(&clip);
    g_world->terrainView->Draw(surface);

    const unsigned int regionMask = GetRegionMask(bounds->left, bounds->top, bounds->right, bounds->bottom);
    for (auto position = nodes.begin(); position != nodes.end(); ++position)
    {
        VisibleSortNode* node = *position;
        CVXVisible* object = node->owner;
        if (object->viewRegionMask & regionMask)
        {
            object->Draw(surface, reinterpret_cast<int>(node));
        }
    }
    if (selectionOutline.left <= selectionOutline.right && selectionOutline.top <= selectionOutline.bottom)
    {
        clip = NarrowRectangle(selectionOutline);
        surface->DrawRect(&clip, SelectionOutlineColor, SelectionOutlinePattern);
    }
    surface->SetClipRect(&savedClip);
}

unsigned int MapView::ExtractDirtyRectangles(Rect32* output, unsigned int capacity)
{
    if (!hasDirtyRegions)
    {
        return 0;
    }
    if (g_forceFullViewRedraw)
    {
        *output = viewport;
        hasDirtyRegions = 0;
        return 1;
    }
    unsigned int count = 0;
    int row = 0;
    while (count < capacity)
    {
        int word = 0;
        for (; row < DirtyRowCount; ++row)
        {
            for (word = 0; word < MaskWordCount; ++word)
            {
                if (dirtyRegionMasks[row][word])
                {
                    break;
                }
            }
            if (word != MaskWordCount)
            {
                break;
            }
        }
        if (row == DirtyRowCount)
        {
            hasDirtyRegions = 0;
            return count;
        }

        unsigned int bit = 1;
        int firstColumn = word * BitsPerMaskWord;
        while (!(dirtyRegionMasks[row][word] & bit))
        {
            bit <<= 1;
            ++firstColumn;
        }
        int lastColumn = firstColumn;
        for (;;)
        {
            bit <<= 1;
            if (!bit)
            {
                ++word;
                bit = 1;
            }
            if (word == MaskWordCount || !(dirtyRegionMasks[row][word] & bit))
            {
                break;
            }
            ++lastColumn;
        }

        const BitMask128 expanded = MakeColumnMask(stl::max(0, firstColumn - 1),
                                                   stl::min(DirtyColumnCount - 1, lastColumn + 1));
        const BitMask128 run = MakeColumnMask(firstColumn, lastColumn);
        for (word = 0; word < MaskWordCount; ++word)
        {
            dirtyRegionMasks[row][word] &= ~expanded.words[word];
        }
        int endRow = row + 1;
        for (; endRow < DirtyRowCount; ++endRow)
        {
            bool matches = true;
            for (word = 0; word < MaskWordCount; ++word)
            {
                if ((dirtyRegionMasks[endRow][word] & expanded.words[word]) != run.words[word])
                {
                    matches = false;
                    break;
                }
            }
            if (!matches)
            {
                break;
            }
            for (word = 0; word < MaskWordCount; ++word)
            {
                dirtyRegionMasks[endRow][word] &= ~expanded.words[word];
            }
        }

        output->left = stl::max(firstColumn * DirtyCellSize + viewport.left, viewport.left);
        output->right = stl::min(lastColumn * DirtyCellSize + viewport.left + DirtyCellSize - 1, viewport.right);
        output->top = stl::max(row * DirtyCellSize + viewport.top, viewport.top);
        output->bottom = stl::min(endRow * DirtyCellSize + viewport.top - 1, viewport.bottom);
        if (output->left <= output->right && output->top <= output->bottom)
        {
            ++output;
            ++count;
        }
    }
    return count;
}

void MapView::InvalidateRectangle(const Rect32* rectangle)
{
    BitMask128 columns = {};
    unsigned int rows[2] = {};
    if (!GetRectangleCellCoverage(rectangle, &columns, rows))
    {
        return;
    }
    hasDirtyRegions = 1;
    for (unsigned int row = rows[0]; row <= rows[1]; ++row)
    {
        for (int word = 0; word < MaskWordCount; ++word)
        {
            dirtyRegionMasks[row][word] |= columns.words[word];
        }
    }
}

void MapView::CollectRedrawObjects(void* destination, int all)
{
    auto& output = *static_cast<stl::vector<VisibleSortNode*>*>(destination);
    BitMask128 columns = {};
    unsigned int rows[2] = {};
    output.clear();
    for (unsigned int bin = 0; bin < GetBinCount(*this); ++bin)
    {
        for (VisibleSortNode* node = zBinLists[bin]->head; node; node = node->next)
        {
            if (!all)
            {
                const Rect32 bounds = node->owner->viewBounds;
                if (!GetRectangleCellCoverage(&bounds, &columns, rows) ||
                    !AdvanceToIntersectingRow(dirtyRegionMasks, rows, columns))
                {
                    continue;
                }
            }
            output.push_back(node);
        }
    }
}

int MapView::GetRectangleCellCoverage(const Rect32* rectangle, BitMask128* columnMask, unsigned int* rowRange)
{
    const int left = rectangle->left;
    const int top = rectangle->top;
    const int right = rectangle->right;
    int bottom = rectangle->bottom;
    if (left > viewport.right || right < viewport.left || top > viewport.bottom ||
        bottom < viewport.top || left > right || top > bottom)
    {
        return 0;
    }
    int firstColumn = 0;
    if (left > viewport.left)
    {
        firstColumn = static_cast<int>(static_cast<unsigned int>(left) -
                                       static_cast<unsigned int>(viewport.left)) >> DirtyCellShift;
    }
    int lastColumn = DirtyColumnCount - 1;
    if (right <= viewport.right)
    {
        lastColumn = static_cast<int>(static_cast<unsigned int>(right) -
                                      static_cast<unsigned int>(viewport.left)) >> DirtyCellShift;
    }
    bool finished = false;
    for (int word = 0; word < MaskWordCount; ++word)
    {
        unsigned int mask = 0;
        if (!finished)
        {
            if (firstColumn < BitsPerMaskWord)
            {
                if (lastColumn < BitsPerMaskWord)
                {
                    mask = MakeMaskWord(firstColumn, lastColumn);
                    finished = true;
                }
                else
                {
                    mask = MakeMaskWord(firstColumn, BitsPerMaskWord - 1);
                    firstColumn = 0;
                }
            }
            else
            {
                firstColumn = static_cast<int>(static_cast<unsigned int>(firstColumn) - BitsPerMaskWord);
            }
        }
        columnMask->words[word] = mask;
        lastColumn = static_cast<int>(static_cast<unsigned int>(lastColumn) - BitsPerMaskWord);
    }
    rowRange[0] = top < viewport.top ? 0 :
        static_cast<int>(static_cast<unsigned int>(top) - static_cast<unsigned int>(viewport.top)) >> DirtyCellShift;
    bottom = stl::min(bottom, viewport.bottom);
    rowRange[1] = static_cast<int>(static_cast<unsigned int>(bottom) -
                                  static_cast<unsigned int>(viewport.top)) >> DirtyCellShift;
    return 1;
}

// Returns the neighbour whose back link now points at the node, or null when the node stays where it is.
VisibleSortNode* __stdcall ReorderVisibleSortNode(VisibleSortNode* node)
{
    const int sortValue = node->sortValue;
    if (sortValue < 0)
    {
        return nullptr;
    }

    VisibleSortNode* oldNext = node->next;
    VisibleSortNode* position = node;
    VisibleSortNode* scan = oldNext;
    for (; scan; scan = scan->next)
    {
        if (IsVisibleNodeOrderedBeforeOrEqual(*node, *scan))
        {
            break;
        }
        position = scan;
    }

    if (scan == oldNext)
    {
        for (position = node->previous; position; position = position->previous)
        {
            if (IsVisibleNodeOrderedBeforeOrEqual(*position, *node))
            {
                break;
            }
        }
    }

    VisibleSortNode* oldPrevious = node->previous;
    if (position == oldPrevious)
    {
        return nullptr;
    }

    (oldPrevious ? oldPrevious : node->listHead)->next = oldNext;
    VisibleSortNode* successor = node->next ? node->next : node->listHead;
    successor->previous = node->previous;
    node->previous = position;

    VisibleSortNode* predecessor = position ? position : node->listHead;
    node->next = predecessor->next;
    predecessor->next = node;
    successor = node->next ? node->next : node->listHead;
    successor->previous = node;
    return successor;
}

void MapView::InvalidateRectangleOutline(const Rect32* bounds)
{
    if (bounds->left > bounds->right || bounds->top > bounds->bottom)
    {
        return;
    }
    const Rect32 topEdge(bounds->left, bounds->top, bounds->right, bounds->top);
    MarkDirty(*this, topEdge);
    const int height = bounds->bottom - bounds->top;
    const Rect32 bottomEdge(topEdge.left, topEdge.top + height, topEdge.right, topEdge.bottom + height);
    MarkDirty(*this, bottomEdge);
    const Rect32 leftEdge(bounds->left, bounds->top + 1, bounds->left, bounds->bottom - 1);
    MarkDirty(*this, leftEdge);
    const int width = bounds->right - bounds->left;
    const Rect32 rightEdge(leftEdge.left + width, leftEdge.top, leftEdge.right + width, leftEdge.bottom);
    MarkDirty(*this, rightEdge);
}

void MapView::RedrawMap()
{
    Rect32 bounds = projectedMapBounds;
    g_world->terrainView->RedrawArea(projectedMapBounds);
    BitMask128 columns = {};
    unsigned int rows[2] = {};
    if (!GetRectangleCellCoverage(&bounds, &columns, rows))
    {
        return;
    }
    hasDirtyRegions = 1;
    for (; rows[0] <= rows[1]; ++rows[0])
    {
        g_game->CVXBasicGame::VisitDirtyRegionMask();
        for (unsigned int word = 0; word < 4; ++word)
        {
            dirtyRegionMasks[rows[0]][word] |= columns[word];
        }
    }
}

unsigned int MapView::GetRegionMask(int left, int top, int right, int bottom)
{
    left = stl::max(left, viewport.left);
    top = stl::max(top, viewport.top);
    right = stl::min(right, viewport.right);
    bottom = stl::min(bottom, viewport.bottom);
    if (static_cast<short>(left) > static_cast<short>(right) ||
        static_cast<short>(top) > static_cast<short>(bottom))
    {
        return 0;
    }

    left = static_cast<int>(static_cast<unsigned int>(left) - static_cast<unsigned int>(viewport.left));
    right = static_cast<int>(static_cast<unsigned int>(right) - static_cast<unsigned int>(viewport.left));
    top = static_cast<int>(static_cast<unsigned int>(top) - static_cast<unsigned int>(viewport.top));
    bottom = static_cast<int>(static_cast<unsigned int>(bottom) - static_cast<unsigned int>(viewport.top));
    left = stl::max(left, projectedMapBounds.left);
    top = stl::max(top, projectedMapBounds.top);
    right = stl::min(right, projectedMapBounds.right);
    bottom = stl::min(bottom, projectedMapBounds.bottom);

    const unsigned int cellWidth = static_cast<unsigned int>(
        static_cast<int>(static_cast<unsigned int>(viewport.right) -
                         static_cast<unsigned int>(viewport.left)) / static_cast<int>(ViewRegionColumns)) + 1;
    const unsigned int cellHeight = static_cast<unsigned int>(
        static_cast<int>(static_cast<unsigned int>(viewport.bottom) -
                         static_cast<unsigned int>(viewport.top)) / static_cast<int>(ViewRegionRows)) + 1;
    if (!cellWidth || !cellHeight)
    {
        return ~0u;
    }

    unsigned int mask = 0;
    const unsigned int lastRow = static_cast<unsigned int>(bottom) / cellHeight;
    const unsigned int firstColumn = static_cast<unsigned int>(left) / cellWidth;
    const unsigned int lastColumn = static_cast<unsigned int>(right) / cellWidth;
    for (unsigned int row = static_cast<unsigned int>(top) / cellHeight; row <= lastRow; ++row)
    {
        for (unsigned int column = firstColumn; column <= lastColumn; ++column)
        {
            mask |= g_viewRegionCellMasks[row * ViewRegionColumns + column];
        }
    }
    return mask;
}

Point32* __stdcall UnprojectTerrainPoint(Point32* result, int x, int projectedY)
{
    int y = (static_cast<int>(static_cast<unsigned int>(projectedY) * InverseProjectionScale) >>
             ProjectionFractionBits) & ~(TerrainSampleSpacing - 1);
    Point32 sample;
    int upper = SampleProjectedTerrainY(sample, x, y);
    int lower = UnsetProjectedSample;
    while (upper <= projectedY)
    {
        y = AddWrapped(y, TerrainSampleSpacing);
        lower = upper;
        upper = SampleProjectedTerrainY(sample, x, y);
    }

    y = SubtractWrapped(y, TerrainSampleSpacing);
    if (lower == UnsetProjectedSample)
    {
        lower = SampleProjectedTerrainY(sample, x, y);
    }

    result->x = x;
    result->y = InterpolateTerrainY(y, projectedY, lower, upper);
    return result;
}

Point32* __stdcall UnprojectTerrainPointFromHint(Point32* result, int x, int projectedY, Point32 hint)
{
    unsigned int gridY = static_cast<unsigned int>(hint.y) & ~(TerrainSampleSpacing - 1u);
    int upper = SampleProjectedTerrainY(hint, x, static_cast<int>(gridY));
    int lower;
    if (upper <= projectedY)
    {
        do
        {
            gridY += TerrainSampleSpacing;
            lower = upper;
            upper = SampleProjectedTerrainY(hint, x, static_cast<int>(gridY));
        } while (upper <= projectedY);
        gridY -= TerrainSampleSpacing;
    }
    else
    {
        do
        {
            gridY -= TerrainSampleSpacing;
            lower = upper;
            upper = SampleProjectedTerrainY(hint, x, static_cast<int>(gridY));
        } while (upper > projectedY);
        stl::swap(lower, upper);
    }

    if (lower == UnsetProjectedSample)
    {
        gridY -= TerrainSampleSpacing;
        lower = SampleProjectedTerrainY(hint, x, static_cast<int>(gridY));
    }

    result->x = x;
    result->y = InterpolateTerrainY(static_cast<int>(gridY), projectedY, lower, upper);
    return result;
}

Rect32* MapView::UnprojectTerrainBounds(Rect32* result, int left, int top, int right, int bottom)
{
    Point32 corner;
    const int upperLeftY = UnprojectTerrainPoint(&corner, left, top)->y;
    const int upperRightY = UnprojectTerrainPoint(&corner, right, top)->y;
    const int lowerLeftY = UnprojectTerrainPoint(&corner, left, bottom)->y;
    const int lowerRightY = UnprojectTerrainPoint(&corner, right, bottom)->y;
    *result = Rect32(left, stl::min(upperLeftY, upperRightY), right, stl::max(lowerLeftY, lowerRightY));
    return result;
}

void MapView::ScreenToProjectedMapPoint(Point32* result, int x, int y)
{
    x = stl::max(x, g_mapInputLeft);
    x = stl::min(x, g_mapInputRight);
    y = stl::max(y, g_mapInputTop);
    y = stl::min(y, g_mapInputBottom);
    const int originX = static_cast<short>(viewport.left);
    const int originY = static_cast<short>(viewport.top);
    const int projectedX = static_cast<int>(static_cast<unsigned int>(x) + static_cast<unsigned int>(originX));
    const int projectedY = static_cast<int>(
        static_cast<unsigned int>(y) + static_cast<unsigned int>(originY) - ScreenMapVerticalOffset);
    result->x = projectedX;
    result->y = projectedY;
}

Point32 MapView::ViewToProjectedMapPoint(int x, int y)
{
    // Projected map coordinates of the view origin are 16 bits wide.
    return Point32(x + static_cast<short>(viewport.left), y + static_cast<short>(viewport.top));
}

void MapView::DestroyUnmarkedVisibleEntities()
{
    // Destroying an entity unregisters it, so the candidates are gathered before any of them goes.
    stl::vector<CVXVisible*> unmarked;
    DecorObjectIterator* iterator = BeginObjectIteration();
    while (iterator->node)
    {
        if (!iterator->node->layerIndex)
        {
            unmarked.push_back(iterator->node->owner);
        }
        AdvanceObjectIterator(iterator);
    }
    delete iterator;

    for (stl::vector<CVXVisible*>::iterator entry = unmarked.begin(); entry != unmarked.end(); ++entry)
    {
        CVXVisible* visible = *entry;
        CObject* object = visible;
        if (object && object->CastTo(g_cvxVisibleEntityClassName) && visible)
        {
            delete visible;
        }
    }
}

const char* ZBinConfiguration::ParseTag(unsigned int unused, void* node)
{
    const XmlElement* element = static_cast<const XmlElement*>(node);
    if (_stricmp(element->name, "zbin") != 0)
        return nullptr;

    int threshold = MissingZBinAttribute;
    int sortingFlag = MissingZBinAttribute;
    unsigned int index = 0;
    while (index < element->attributeCount)
    {
        bool recognized = false;
        if (_stricmp(element->attributes[index].name, "startz") == 0)
        {
            threshold = ParseAttributeInteger(element->attributes[index]);
            recognized = true;
            if (++index >= element->attributeCount)
                break;
        }
        if (_stricmp(element->attributes[index].name, "sort") == 0)
        {
            sortingFlag = ParseAttributeInteger(element->attributes[index]);
            recognized = true;
            if (++index >= element->attributeCount)
                break;
        }
        if (!recognized)
            ++index;
    }

    if (threshold == MissingZBinAttribute || sortingFlag == MissingZBinAttribute)
        return nullptr;

    sortingFlag = sortingFlag != 0;
    const int insertionIndex = stl::lower_bound(startZ.begin(), startZ.end(), threshold) - startZ.begin();
    sorting.insert(sorting.begin() + insertionIndex, sortingFlag);
    startZ.insert(startZ.begin() + insertionIndex, threshold);
    return nullptr;
}

void ZBinConfiguration::Load()
{
    XmlParseContext reader(this, g_memoryPointerPool, 0);
    if (reader.ParseFile("data/zbins.xml", kZBinXmlBufferCapacity))
    {
        sorting.resize(1);
        startZ.resize(1);
        sorting[0] = 1;
        startZ[0] = 0;
    }
}

void ZBinConfiguration::ApplyToMapView(MapView* destination)
{
    destination->zBinCount = startZ.size();
    destination->zBinStartZ.resize(destination->zBinCount);
    destination->zBinSorting.resize(destination->zBinCount);
    destination->zBinLists.resize(destination->zBinCount);

    stl::copy(startZ.begin(), startZ.end(), destination->zBinStartZ.begin());
    stl::copy(sorting.begin(), sorting.end(), destination->zBinSorting.begin());
    for (VisibleObjectList*& list : destination->zBinLists)
    {
        list = new VisibleObjectList;
    }
}

ZBinConfiguration::~ZBinConfiguration()
{
}

void MapView::RefreshVisibleObjectBounds(const VisibleBoundsRefresher& refresher)
{
    for (unsigned int bin = 0; bin < zBinCount; ++bin)
    {
        for (VisibleSortNode* node = zBinLists[bin]->head; node; node = node->next)
        {
            if (node->layerIndex)
            {
                RefreshObjectBounds(node->owner);
            }
        }
    }
}
