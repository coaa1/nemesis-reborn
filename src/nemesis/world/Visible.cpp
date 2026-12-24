#include "world/Visible.h"

#include "base/BitMask128.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "editor/DecorationTool.h"
#include "engine/ScriptArguments.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "graphics/VXImage.h"
#include "ui/BasicGame.h"
#include "ui/MapOutlineRenderer.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"

namespace
{
constexpr int FixedReturnValue = 3;
constexpr unsigned int GraphicResourceMask = 0xffu;
constexpr unsigned int GraphicOffsetShift = 8;
constexpr unsigned int ProjectionScale = 181u;
constexpr int ProjectionShift = 8;
constexpr unsigned int VisibleStateExclusionFlag = 0x08000000u;
constexpr unsigned char FullDrawingPercentage = 100;

int AddCoordinates(int coordinate, int offset)
{
    return static_cast<int>(static_cast<unsigned int>(coordinate) + static_cast<unsigned int>(offset));
}

int ProjectY(int coordinate, unsigned int height)
{
    const int projected = static_cast<int>(static_cast<unsigned int>(coordinate) * ProjectionScale) >> ProjectionShift;
    return static_cast<int>(static_cast<unsigned int>(projected) - height);
}

constexpr int kAnimationCount = 28;
constexpr unsigned int kScheduledDecorationThread = 0x38;
constexpr unsigned int kAnimationUpdateThread = 0x39;

Rect32 MakeBounds(int left, int top, int right, int bottom)
{
    CRect rectangle(left, top, right, bottom);
    return Rect32(rectangle.left, rectangle.top, rectangle.right, rectangle.bottom);
}

void IncludeBoundsUnlessEmpty(Rect32& bounds, Rect32& addition)
{
    if (addition.IsEmpty())
        return;
    if (bounds.IsEmpty())
    {
        bounds = addition;
        return;
    }
    bounds.left = stl::min(bounds.left, addition.left);
    bounds.top = stl::min(bounds.top, addition.top);
    bounds.right = stl::max(bounds.right, addition.right);
    bounds.bottom = stl::max(bounds.bottom, addition.bottom);
}

unsigned int MarkVisibleBoundsDirty(const Rect32& viewBounds)
{
    MapView* mapView = g_mapView;
    Rect32 bounds = viewBounds;
    BitMask128 mask = {};
    unsigned int rows[2] = {};
    if (!mapView->GetRectangleCellCoverage(&bounds, &mask, rows))
        return 0;

    mapView->hasDirtyRegions = 1;
    for (; rows[0] <= rows[1]; ++rows[0])
    {
        BitMask128& row = mapView->dirtyRegionMasks[rows[0]];
        g_game->CVXBasicGame::VisitDirtyRegionMask();
        for (unsigned int word = 0; word < 4; ++word)
            row[word] |= mask[word];
    }
    return rows[0];
}

const int MaximumActiveDecorAnimations = 12;

Logger* DecorationLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

enum
{
    kProjectedYScale = 181,
    kProjectedYShift = 8,
    kFlightSortValue = 850,
    kFlightLayerIndex = -1,
    kDisabledOverlayColor = -1,
    kInitialTranslucentTime = -162,
    kDimmedLayerPercentage = 40,
    kFullLayerPercentage = 100,
    kIntensityDivisor = 10000
};

const unsigned int AnimationThreadId = 57;

Rect32 TranslateBounds(const Rect32& bounds, int x, int y)
{
    return Rect32(AddCoordinates(bounds.left, x), AddCoordinates(bounds.top, y),
        AddCoordinates(bounds.right, x), AddCoordinates(bounds.bottom, y));
}

void IncludeBounds(Rect32& combined, const Rect32& bounds)
{
    if (combined.IsEmpty())
    {
        combined = bounds;
        return;
    }
    combined.left = stl::min(combined.left, bounds.left);
    combined.top = stl::min(combined.top, bounds.top);
    combined.right = stl::max(combined.right, bounds.right);
    combined.bottom = stl::max(combined.bottom, bounds.bottom);
}

const unsigned short kNoAnimation = 0xffff;
const int kFullIntensityPercent = 100;
const int kDimmedIntensityPercent = 40;
const int kIntensityNormalization = 10000;
const unsigned int kLayerEffectBitMask = 31;
const int kNoImageReplacement = -1;

void IncludeAnimationBounds(Rect32& bounds, const Rect32& local, int x, int y)
{
    Rect32 translated(local.left + x, local.top + y, local.right + x, local.bottom + y);
    if (translated.left > translated.right || translated.top > translated.bottom)
        return;
    if (bounds.IsEmpty())
    {
        bounds = translated;
        return;
    }
    bounds.left = stl::min(bounds.left, translated.left);
    bounds.top = stl::min(bounds.top, translated.top);
    bounds.right = stl::max(bounds.right, translated.right);
    bounds.bottom = stl::max(bounds.bottom, translated.bottom);
}

constexpr int firstDirectImageState = 28;
constexpr int excludedImageKind = 4;
constexpr int noOverlayColor = -1;

int ClampAnimationIndex(int index, int lastIndex)
{
    return index < 0 ? 0 : stl::min(index, lastIndex);
}

void SelectDirectImageCell(CVXImage* image, const CVXVisibleEntity& visible)
{
    const int row = visible.animationState - firstDirectImageState;
    const int frame = visible.animationVariant;
    const int frameCount = image->GetCellWidth();
    image->SetOffsetX(frame >= frameCount ? 0 : frame);
    const int rowCount = image->GetCellHeight();
    image->SetOffsetY(row >= rowCount ? 0 : row);
}

void SelectAnimationImageCell(CVXImage* image, const CVXVisibleEntity& visible)
{
    const int lastFrame = image->GetCellWidth() - 1;
    image->SetOffsetX(ClampAnimationIndex(visible.animationVariant, lastFrame));
    const int lastRow = image->GetCellHeight() - 1;
    image->SetOffsetY(ClampAnimationIndex(visible.animationFrame - 1, lastRow));
}

bool ImageContainsPoint(CVXImage* image, int localX, int localY, const CVXVisible& visible,
                        int pointX, int pointY)
{
    Rect32 storage;
    const Rect32* bounds = image->GetBounds(&storage);
    const Rect32 translatedBounds(visible.x + bounds->left + localX, bounds->top + visible.y + localY,
                                  bounds->right + visible.x + localX, bounds->bottom + visible.y + localY);
    if (pointX < translatedBounds.left || pointX > translatedBounds.right ||
        pointY < translatedBounds.top || pointY > translatedBounds.bottom)
        return false;

    return image->IsPixelTransparent(pointX - visible.x - localX, pointY - visible.y - localY) == 0;
}

bool ClampSelectionCenterToMap(CVXVisible& visible)
{
    const Rect32& bounds = g_mapView->projectedMapBounds;
    bool unchanged = true;
    if (visible.x < bounds.left)
    {
        visible.x = bounds.left;
        unchanged = false;
    }
    if (visible.x > bounds.right)
    {
        visible.x = bounds.right;
        unchanged = false;
    }
    if (visible.y < bounds.top)
    {
        visible.y = bounds.top;
        unchanged = false;
    }
    if (visible.y > bounds.bottom)
    {
        visible.y = bounds.bottom;
        return false;
    }
    return unchanged;
}

void DrawSelectionCircle(const CVXVisibleObj& visible, void* target)
{
    if (!visible.flightEnabled)
    {
        const int color = visible.selectionCircleColor;
        const int radius = visible.owner->definition->selectionCircleRadius;
        Point32 storage;
        const Point32* position = UnprojectTerrainPoint(
            &storage, visible.selectionCircleOffsetX + visible.x, visible.selectionCircleOffsetY + visible.y);
        DrawProjectedWorldCircleOutline(target, position->x, position->y, radius, color);
        return;
    }

    DrawIsometricCircleOutline(target, visible.selectionCircleOffsetX + visible.x,
                               visible.selectionCircleOffsetY + visible.y,
                               visible.owner->definition->selectionCircleRadius, visible.selectionCircleColor);
}

const int kNoOverlayColor = -1;

void ExpandOverlayBounds(Rect32& bounds, const CVXVisibleObj& visible)
{
    if (visible.selectionCircleColor != kNoOverlayColor)
    {
        const unsigned int radius = visible.owner->definition->selectionCircleRadius;
        const Rect32 circle(
            static_cast<int>(static_cast<unsigned int>(visible.selectionCircleOffsetX) - radius),
            static_cast<int>(static_cast<unsigned int>(visible.selectionCircleOffsetY) + 1u - radius * 2u),
            static_cast<int>(static_cast<unsigned int>(visible.selectionCircleOffsetX) + radius),
            static_cast<int>(static_cast<unsigned int>(visible.selectionCircleOffsetY) + radius * 2u + 1u));
        if (circle.left <= circle.right && circle.top <= circle.bottom)
        {
            if (bounds.left > bounds.right || bounds.top > bounds.bottom)
            {
                bounds = circle;
            }
            else
            {
                bounds.left = stl::min(bounds.left, circle.left);
                bounds.top = stl::min(bounds.top, circle.top);
                bounds.right = stl::max(bounds.right, circle.right);
                bounds.bottom = stl::max(bounds.bottom, circle.bottom);
            }
        }
    }

    if (visible.healthBarColor != kNoOverlayColor)
    {
        const int halfWidth = visible.owner->definition->stepLength;
        const int left = static_cast<int>(0u - static_cast<unsigned int>(halfWidth));
        bounds.top = stl::min(bounds.top, static_cast<int>(visible.healthBarYOffset) - 1);
        bounds.left = stl::min(bounds.left, left);
        bounds.right = stl::max(bounds.right, halfWidth);
    }
}
}

VisibleSortNode* VisibleSortNode::Register(CVXVisible* visible, int orderingValue, int layer)
{
    const auto bucket = stl::upper_bound(g_mapView->zBinStartZ.begin(), g_mapView->zBinStartZ.end(), orderingValue);
    const int bucketIndex = static_cast<int>(bucket - g_mapView->zBinStartZ.begin()) - 1;
    // The bin's list header doubles as a sentinel node: head aliases next, tail aliases previous.
    listHead = reinterpret_cast<VisibleSortNode*>(g_mapView->zBinLists[bucketIndex]);
    if (g_mapView->zBinSorting[bucketIndex] == 0)
    {
        orderingValue = -orderingValue;
    }
    sortValue = orderingValue;
    next = listHead->next;
    previous = nullptr;
    listHead->next = this;
    if (next)
    {
        next->previous = this;
    }
    else
    {
        listHead->previous = this;
    }
    owner = visible;
    layerIndex = layer;
    cachedX = visible->x;
    cachedY = visible->y;
    return ReorderVisibleSortNode(this);
}

__declspec(noinline) void VisibleSortNode::Unregister()
{
    VisibleSortNode* successor = next ? next : listHead;
    successor->previous = previous;
    if (previous)
        previous->next = next;
    else
        listHead->next = next;
}

const char* CVXVisible::GetClassName()
{
    return g_cvxVisibleClassName;
}

void* CVXVisible::CastTo(const char* className)
{
    if (className == g_cvxVisibleClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

CVXVisible::CVXVisible()
    : viewBounds(0, 0, -1, -1), hidden(0), secondaryHiddenState(0), x(0), y(0),
      drawingArguments{}, drawingClearedByte(0), drawingPercentage(FullDrawingPercentage), drawingArgumentFlags(0)
{
}

CVXVisible::~CVXVisible()
{
}

void CVXVisible::SetViewBounds(int left, int top, int right, int bottom)
{
    viewBounds = Rect32(left, top, right, bottom);
    viewRegionMask = g_mapView->GetRegionMask(left, top, right, bottom);
}

__declspec(noinline) unsigned int CVXVisibleEntity::InvalidateView()
{
    if (secondaryHiddenState != 0 || hidden != 0)
        return static_cast<unsigned int>(secondaryHiddenState);
    return MarkVisibleBoundsDirty(viewBounds);
}

bool CVXVisible::UpdateView()
{
    viewRegionMask = g_mapView->GetRegionMask(viewBounds.left, viewBounds.top, viewBounds.right, viewBounds.bottom);
    return true;
}

void CVXVisible::SetHiddenState(int state)
{
    bool wasHidden = hidden != 0 || secondaryHiddenState != 0;
    bool willBeHidden = state != 0 || secondaryHiddenState != 0;
    if (wasHidden != willBeHidden)
        MarkVisibleBoundsDirty(viewBounds);
    hidden = state;
}

void CVXVisible::SetSecondaryHiddenState(int state)
{
    bool wasHidden = hidden != 0 || secondaryHiddenState != 0;
    bool willBeHidden = state != 0 || hidden != 0;
    if (wasHidden != willBeHidden)
        MarkVisibleBoundsDirty(viewBounds);
    secondaryHiddenState = state;
}

void* CVXVisibleDecorObj::CastTo(const char* className)
{
    if (className == g_cvxVisibleDecorObjClassName)
        return this;
    void* volatile cast = CVXVisibleEntity::CastTo(className);
    return cast;
}

CVXVisibleDecorObj::CVXVisibleDecorObj(const Point32* origin, unsigned int encoded)
    : CVXVisibleEntity(reinterpret_cast<EntityResource*>(g_decorEntityResourceIds[encoded & 0xff]),
        g_game->threadManagers[2])
{
    const Point32& offset = g_decorPositionOffsets[encoded >> 8];
    x = origin->x + offset.x;
    y = origin->y + offset.y;
    Point32 position = {x, y};
    const unsigned int height = g_world->SampleHeight(&position);
    x = position.x;
    y = (static_cast<int>(static_cast<unsigned int>(position.y) * 181u) >> 8) - height;
    countedAnimationActive = false;
    decorObject = 0;
    idleVariant = 0;
    scheduledAnimationIndex = 0;
    const unsigned int tile = (offset.y * 8u + offset.x) & 63;
    animationRestartDelay = g_entityTileResourceIds[encoded & 0xff][tile];
    if (resource)
    {
        for (int layer = 0; layer < resource->layerCount; ++layer)
            layerSortNodes[layer].Register(this, resource->layers[layer].hitPriority, layer);
    }
}

int ReturnFixedInteger()
{
    return FixedReturnValue;
}

CVXVisibleDecorObj::CVXVisibleDecorObj(CVXDecorObj* decorObject, int idleVariant,
    int scheduledAnimationIndex, unsigned int animationRestartDelay)
    : CVXVisibleEntity(reinterpret_cast<EntityResource*>(decorObject->GetDefinitionData()), g_game->threadManagers[2])
{
    Point32 position = decorObject->position;
    const unsigned int height = g_world->SampleHeight(&position);
    x = position.x;
    y = (static_cast<int>(static_cast<unsigned int>(position.y) * 181u) >> 8) - height;
    this->animationRestartDelay = animationRestartDelay;
    countedAnimationActive = false;
    this->decorObject = decorObject;
    this->idleVariant = idleVariant;
    this->scheduledAnimationIndex = scheduledAnimationIndex;
    decorObject->visibleObject = this;
    if (resource)
    {
        for (int layer = 0; layer < resource->layerCount; ++layer)
            layerSortNodes[layer].Register(this, resource->layers[layer].hitPriority, layer);
    }
}

void CVXVisibleDecorObj::RestartAnimationScheduling()
{
    InitializeThreads();
    if (decorObject)
        decorObject->UpdateVisibleObject();
    SetAnimation(0, idleVariant, GetPosition());
    if (resource->animationCount > 0)
        ScheduleThread(kScheduledDecorationThread, 0);
    else
        animationState = kAnimationCount;
}

CVXVisibleDecorObj::~CVXVisibleDecorObj()
{
    if (decorObject)
        decorObject->visibleObject = nullptr;
    if (countedAnimationActive)
        --g_activeDecorAnimationCount;
    if (resource)
    {
        for (int layer = 0; layer < resource->layerCount; ++layer)
            layerSortNodes[layer].Unregister();
    }
}

void CVXVisibleDecorObj::Draw(void* target, int flags)
{
    CVXVisibleEntity::Draw(target, flags);
}

void GetProjectedGraphicBounds(unsigned int graphicId, int x, int y, Rect32* result)
{
    if (!g_decorEntityResourceIds[graphicId & GraphicResourceMask])
    {
        *result = Rect32(0, 0, -1, -1);
        return;
    }

    const Point32& offset = g_decorPositionOffsets[graphicId >> GraphicOffsetShift];
    Point32 position = {AddCoordinates(x, offset.x), AddCoordinates(y, offset.y)};
    World* world = g_world;
    if (position.x < world->bounds.left)
    {
        position.x = world->bounds.left;
    }
    if (position.x > world->bounds.right)
    {
        position.x = world->bounds.right;
    }
    if (position.y < world->bounds.top)
    {
        position.y = world->bounds.top;
    }
    if (position.y > world->bounds.bottom)
    {
        position.y = world->bounds.bottom;
    }

    const unsigned int height = world->SampleHeight(&position);
    const int screenY = ProjectY(position.y, height);
    const Rect32 bounds = g_decorEntityResourceIds[graphicId & GraphicResourceMask]->graphicBounds;
    result->left = AddCoordinates(bounds.left, position.x);
    result->top = AddCoordinates(bounds.top, screenY);
    result->right = AddCoordinates(bounds.right, position.x);
    result->bottom = AddCoordinates(bounds.bottom, screenY);
}

void CVXVisibleDecorObj::CycleScheduledAnimation(ThreadRecord* thread)
{
    if (!g_skipDecorAnimationRestarts)
    {
        if (!animationActive)
            return;
        if (countedAnimationActive)
        {
            --g_activeDecorAnimationCount;
            countedAnimationActive = false;
            if (animationRestartDelay)
            {
                RescheduleThread(thread, animationRestartDelay);
                return;
            }
        }
        if (g_activeDecorAnimationCount < MaximumActiveDecorAnimations)
        {
            SetMovingAnimation(scheduledAnimationIndex, threadManager->currentTime,
                idleVariant, x, y, x, y, 0);
            countedAnimationActive = true;
            ++g_activeDecorAnimationCount;
        }
    }
    RescheduleThread(thread, resource->animations[scheduledAnimationIndex]->totalDuration);
}

const char* CVXVisibleDecorObj::GetStaticClassName()
{
    return g_cvxVisibleDecorObjClassName;
}

const char* CVXVisibleEntity::GetClassName()
{
    return g_cvxVisibleEntityClassName;
}

__declspec(noinline) void* CVXVisibleEntity::CastTo(const char* className)
{
    if (className == g_cvxVisibleEntityClassName)
        return this;
    void* cast = CVXVisible::CastTo(className);
    if (!cast)
        cast = CVXThreadable::CastTo(className);
    return cast;
}

void InitializeDefaultLayerDrawingEffects()
{
    g_defaultLayerEffectsLeadingWord = 0;
    g_defaultLayerEffectsSixthWord = 0;
    g_defaultLayerEffectsSecondWord = 0;
    g_defaultLayerEffectsThirdWord = 0;
    g_defaultLayerEffectsFourthWord = 0;
    g_defaultLayerEffectsFifthWord = 0;
    g_defaultLayerEffectsClearedByte = 0;
    g_defaultLayerEffectsPercentageByte = FullDrawingPercentage;
    g_defaultLayerEffectsTrailingWord = 0;
}

CVXVisibleEntity::CVXVisibleEntity(EntityResource* entityResource, ThreadManager* animationThreadManager)
    : CVXVisible(), CVXThreadable(animationThreadManager, 0, 1)
{
    resource = entityResource;
    animationActive = 1;
    animationState = 0;
    animationFrame = 0;
    animationVariant = 0;
    FillMemory(layerOffsets, 0, sizeof(layerOffsets));
    layerIntensityScale = 100;
    layerEffectsMask = ~0u;
    g_defaultLayerEffectsLeadingWord = 0;
    g_defaultLayerEffectsSixthWord = 0;
    g_defaultLayerEffectsSecondWord = 0;
    g_defaultLayerEffectsThirdWord = 0;
    g_defaultLayerEffectsFourthWord = 0;
    g_defaultLayerEffectsFifthWord = 0;
    g_defaultLayerEffectsTrailingWord = 0;
    maxAnimationUpdateInterval = 150;
}

void CVXVisibleEntity::DispatchThread(void* message)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(message);
    if (thread->id == AnimationThreadId)
    {
        UpdateAnimation(message);
        return;
    }
    if (DecorationLogger()->reportInvalidThread)
    {
        LogFormatted(DecorationLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(DecorationLogger(), "Invalid thread ID: %d", thread->id);
    }
}

void CVXVisibleEntity::SetLayerEffectsBit(unsigned int bitIndex, unsigned int bits)
{
    const unsigned int shift = bitIndex & 31u;
    layerEffectsMask = (layerEffectsMask & ~(1u << shift)) | (bits << shift);
}

__declspec(noinline) CVXVisibleEntity::~CVXVisibleEntity()
{
}

void CVXVisibleEntity::SetAnimation(int animationIndex, int variant, const Point32* position)
{
    DeleteThread(kAnimationUpdateThread);
    if (!resource || animationIndex >= resource->stateCount || variant >= resource->variationCount)
        return;

    animationVariant = variant;
    int newState = animationIndex + kAnimationCount;
    animationFrame = 0;
    bool changed = animationState != newState || (position && (position->x != x || position->y != y));
    if (changed)
        InvalidateView();
    if (position)
    {
        x = position->x;
        y = position->y;
    }

    updateBounds = Rect32(resource->imageBounds.left + x, resource->imageBounds.top + y,
        resource->imageBounds.right + x, resource->imageBounds.bottom + y);
    Rect32 animationBounds;
    Rect32* bounds = GetAnimationBounds(&animationBounds, animationIndex);
    SetViewBounds(bounds->left + x, bounds->top + y, bounds->right + x, bounds->bottom + y);
    animationState = newState;
    if (changed)
        InvalidateView();
    UpdateLayerSortPositions();
}

void CVXVisibleEntity::SetMovingAnimation(int animationIndex, int startTime, int variant,
    int startX, int startY, int endX, int endY, unsigned int duration)
{
    AnimationConfig* animation = resource->animations[animationIndex];
    if (duration == 0)
        duration = animation->totalDuration;
    const unsigned int position = (threadManager->currentTime - static_cast<unsigned int>(startTime)) *
        static_cast<unsigned int>(animation->totalDuration) / duration;
    unsigned int elapsed = 0;
    animationFrame = 0;
    for (;;)
    {
        const unsigned int frameDuration = animation->frameDurations[animationFrame];
        const unsigned int next = elapsed + frameDuration;
        if ((next > position && frameDuration != 0) || animationFrame > animation->maxFrameIndex)
            break;
        animationFrame = AddCoordinates(animationFrame, 1);
        elapsed = next;
    }
    if (animationFrame >= animation->maxFrameIndex)
    {
        const Point32 endPosition = {endX, endY};
        SetAnimation(animation->lastFrame, variant, &endPosition);
        return;
    }
    DeleteThread(AnimationThreadId);
    animationStartX = startX;
    animationState = animationIndex;
    animationDeltaX = static_cast<int>(static_cast<unsigned int>(endX) - static_cast<unsigned int>(startX));
    animationVariant = variant;
    animationStartY = startY;
    animationDeltaY = static_cast<int>(static_cast<unsigned int>(endY) - static_cast<unsigned int>(startY));
    animationStartTime = startTime;
    animationDuration = static_cast<int>(duration);
    elapsedFrameDuration = elapsed;
    const unsigned int deadline = (animation->frameDurations[animationFrame] + elapsed) *
        duration / static_cast<unsigned int>(animation->totalDuration) + static_cast<unsigned int>(startTime);
    ScheduleThreadAt(AnimationThreadId, deadline);
    InvalidateView();
    const unsigned int delta = threadManager->currentTime - static_cast<unsigned int>(animationStartTime);
    x = AddCoordinates(animationStartX,
        static_cast<int>(static_cast<unsigned int>(animationDeltaX) * delta) / animationDuration);
    y = AddCoordinates(animationStartY,
        static_cast<int>(static_cast<unsigned int>(animationDeltaY) * delta) / animationDuration);
    Rect32 temporary;
    const Rect32* bounds = GetCurrentAnimationBounds(&temporary);
    SetViewBounds(AddCoordinates(bounds->left, x), AddCoordinates(bounds->top, y),
        AddCoordinates(bounds->right, x), AddCoordinates(bounds->bottom, y));
    Rect32 base = TranslateBounds(resource->imageBounds, x, y);
    Rect32 combined = TranslateBounds(base, animationDeltaX, animationDeltaY);
    if (base.left <= base.right && base.top <= base.bottom)
        IncludeBounds(combined, base);
    updateBounds = combined;
    InvalidateView();
    UpdateLayerSortPositions();
}

void CVXVisibleEntity::SetPosition(int newX, int newY)
{
    InvalidateView();
    int deltaX = newX - x;
    int deltaY = newY - y;
    y += deltaY;
    x += deltaX;
    animationStartX += deltaX;
    animationStartY += deltaY;

    Rect32 animationBounds;
    Rect32* bounds = GetCurrentAnimationBounds(&animationBounds);
    SetViewBounds(bounds->left + x, bounds->top + y, bounds->right + x, bounds->bottom + y);

    int left = resource->imageBounds.left + x;
    int top = resource->imageBounds.top + y;
    int right = resource->imageBounds.right + x;
    int bottom = resource->imageBounds.bottom + y;
    Rect32 combined = MakeBounds(left + animationDeltaX, top + animationDeltaY,
        right + animationDeltaX, bottom + animationDeltaY);
    Rect32 currentBounds(left, top, right, bottom);
    IncludeBoundsUnlessEmpty(combined, currentBounds);
    updateBounds = combined;
    InvalidateView();
    UpdateLayerSortPositions();
}

void CVXVisibleEntity::SetAnimationFrame(int frame)
{
    animationActive = 0;
    animationFrame = frame;
    InvalidateView();
    Rect32 temporary;
    const Rect32* bounds = GetCurrentAnimationBounds(&temporary);
    SetViewBounds(AddCoordinates(bounds->left, x), AddCoordinates(bounds->top, y),
        AddCoordinates(bounds->right, x), AddCoordinates(bounds->bottom, y));
    UpdateLayerSortPositions();
    InvalidateView();
}

void CVXVisibleEntity::SetLayerOffset(int layerIndex, int offsetX, int offsetY)
{
    InvalidateView();
    layerOffsets[layerIndex].x = offsetX;
    layerOffsets[layerIndex].y = offsetY;
    Rect32 temporary;
    const Rect32* bounds = GetCurrentAnimationBounds(&temporary);
    SetViewBounds(AddCoordinates(bounds->left, x), AddCoordinates(bounds->top, y),
        AddCoordinates(bounds->right, x), AddCoordinates(bounds->bottom, y));
    Rect32 base = TranslateBounds(resource->imageBounds, x, y);
    Rect32 combined = TranslateBounds(base, animationDeltaX, animationDeltaY);
    if (base.left <= base.right && base.top <= base.bottom)
        IncludeBounds(combined, base);
    updateBounds = combined;
    InvalidateView();
}

void CVXVisibleEntity::UpdateAnimation(void* update)
{
    if (!animationActive)
        return;
    ThreadRecord* thread = static_cast<ThreadRecord*>(update);
    AnimationConfig* animation = resource->animations[animationState];
    InvalidateView();
    const bool advancing = thread->dwParams[0] == 0;
    if (advancing)
    {
        elapsedFrameDuration += animation->frameDurations[animationFrame];
        do
        {
            animationFrame = AddCoordinates(animationFrame, 1);
            if (animationFrame >= animation->maxFrameIndex)
                return;
        } while (animation->frameDurations[animationFrame] == 0);
        if (animationFrame >= animation->maxFrameIndex)
            return;
    }
    const unsigned int elapsed = static_cast<unsigned int>(thread->scheduledTime) -
        static_cast<unsigned int>(animationStartTime);
    const int offsetX = static_cast<int>(static_cast<unsigned int>(animationDeltaX) * elapsed) / animationDuration;
    const int offsetY = static_cast<int>(static_cast<unsigned int>(animationDeltaY) * elapsed) / animationDuration;
    x = AddCoordinates(animationStartX, offsetX);
    y = AddCoordinates(animationStartY, offsetY);
    Rect32 temporary;
    const Rect32* bounds = GetCurrentAnimationBounds(&temporary);
    SetViewBounds(AddCoordinates(bounds->left, x), AddCoordinates(bounds->top, y),
        AddCoordinates(bounds->right, x), AddCoordinates(bounds->bottom, y));
    InvalidateView();
    UpdateLayerSortPositions();
    if (!advancing)
    {
        const unsigned int delay = stl::min(thread->dwParams[0], maxAnimationUpdateInterval);
        thread->dwParams[0] -= delay;
        RescheduleThread(thread, delay);
        return;
    }
    const unsigned int delay =
        (static_cast<unsigned int>(animation->frameDurations[animationFrame]) + elapsedFrameDuration) *
        static_cast<unsigned int>(animationDuration) / static_cast<unsigned int>(animation->totalDuration) -
        threadManager->currentTime + static_cast<unsigned int>(animationStartTime);
    if ((animationDeltaX != 0 || animationDeltaY != 0) && delay > maxAnimationUpdateInterval)
    {
        thread->dwParams[0] = delay - maxAnimationUpdateInterval;
        RescheduleThread(thread, maxAnimationUpdateInterval);
    }
    else
    {
        thread->dwParams[0] = 0;
        RescheduleThread(thread, delay);
    }
}

void CVXVisibleEntity::Draw(void* target, int drawingContext)
{
    VisibleSortNode* node = reinterpret_cast<VisibleSortNode*>(drawingContext);
    if (secondaryHiddenState || hidden)
        return;

    if (animationState >= kAnimationCount)
    {
        DrawAnimationFrame(target, node, animationState - kAnimationCount);
        return;
    }

    AnimationConfig* animation = resource->animations[animationState];
    if (animationFrame == 0)
    {
        DrawAnimationFrame(target, node, animation->firstFrame);
        return;
    }
    if (animationFrame == static_cast<int>(static_cast<unsigned int>(animation->maxFrameIndex) - 1))
    {
        DrawAnimationFrame(target, node, animation->lastFrame);
        return;
    }
    int imageIndex = animation->layerImageReplacements[node->layerIndex];
    if (imageIndex == -1)
    {
        DrawAnimationFrame(target, node, animation->firstFrame);
        return;
    }

    CVXImage* image = resource->images[imageIndex];
    int variant = animationVariant;
    int variantCount = image->GetCellWidth();
    image->SetOffsetX(variant < variantCount ? variant : 0);
    int frame = static_cast<int>(static_cast<unsigned int>(animationFrame) - 1);
    int frameCount = image->GetCellHeight();
    image->SetOffsetY(frame < frameCount ? frame : 0);

    const EntityLayer& layer = resource->layers[node->layerIndex];
    drawingClearedByte = layer.percent;
    int percentage = layer.xray && g_entityLayerDimmingEnabled ? kDimmedLayerPercentage : kFullLayerPercentage;
    int intensity = static_cast<int>(static_cast<unsigned int>(layerIntensityScale) * layer.percent * percentage);
    drawingPercentage = static_cast<unsigned char>(intensity / kIntensityDivisor);

    int layerIndex = node->layerIndex;
    TaggedArgumentList* arguments = layerEffectsMask & (1u << (static_cast<unsigned int>(layerIndex) & 31))
        ? &drawingArguments : &g_defaultLayerEffectsLeadingWord;
    int drawX = static_cast<int>(static_cast<unsigned int>(x) + animation->layerOffsets[layerIndex].x
                                + layerOffsets[layerIndex].x);
    int drawY = static_cast<int>(static_cast<unsigned int>(y) + animation->layerOffsets[layerIndex].y
                                + layerOffsets[layerIndex].y);
    image->DrawWithOptions(target, drawX, drawY, arguments);
}

void CVXVisibleEntity::DrawAnimationFrame(void* target, VisibleSortNode* node, int stateIndex)
{
    EntityState* state = &resource->states[stateIndex];
    CVXImage* image;
    int frame;
    bool useStatePosition;
    if (state->animationIndex != kNoAnimation)
    {
        AnimationConfig* animation = resource->animations[state->animationIndex];
        image = resource->images[animation->layerImageReplacements[node->layerIndex]];
        int variant = animationVariant;
        int count = image->GetCellWidth();
        image->SetOffsetX(variant < count ? variant : 0);
        state = &resource->states[stateIndex];
        frame = state->animationFrame;
        useStatePosition = true;
    }
    else
    {
        if (state->imageIndex != kNoImageReplacement)
        {
            image = resource->images[state->imageIndex];
            frame = state->imageRow;
            useStatePosition = true;
        }
        else
        {
            image = resource->images[resource->layers[node->layerIndex].imageIndex];
            frame = stateIndex;
            useStatePosition = false;
        }
        int variant = animationVariant;
        int count = image->GetCellWidth();
        image->SetOffsetX(variant < count ? variant : 0);
    }
    int count = image->GetCellHeight();
    image->SetOffsetY(frame < count ? frame : 0);
    EntityLayer* layer = &resource->layers[node->layerIndex];
    drawingClearedByte = layer->percent;
    int percent = layer->xray && g_entityLayerDimmingEnabled
                ? kDimmedIntensityPercent : kFullIntensityPercent;
    int intensity = static_cast<int>(
        static_cast<unsigned int>(layerIntensityScale) * layer->percent * percent);
    drawingPercentage = static_cast<unsigned char>(intensity / kIntensityNormalization);
    void* options = &drawingArguments;
    unsigned int effectBit = static_cast<unsigned int>(node->layerIndex) & kLayerEffectBitMask;
    if ((layerEffectsMask & (1u << effectBit)) == 0)
        options = &g_defaultLayerEffectsLeadingWord;
    int drawX;
    int drawY;
    if (useStatePosition)
    {
        state = &resource->states[stateIndex];
        drawX = x + state->offsetX;
        drawY = y + state->offsetY;
    }
    else
    {
        layer = &resource->layers[node->layerIndex];
        drawX = x + layer->offsetX + layerOffsets[node->layerIndex].x;
        drawY = y + layer->offsetY + layerOffsets[node->layerIndex].y;
    }
    image->DrawWithOptions(target, drawX, drawY, options);
}

int CVXVisibleEntity::HitTest(int pointX, int pointY, int* priority, int skipExcludedImages)
{
    const bool directImage = animationState >= firstDirectImageState;
    AnimationConfig* animation = directImage ? nullptr : resource->animations[animationState];
    bool hit = false;
    for (int layerIndex = 0; layerIndex < resource->layerCount; ++layerIndex)
    {
        int imageIndex;
        int offsetX;
        int offsetY;
        if (directImage)
        {
            const EntityLayer& layer = resource->layers[layerIndex];
            imageIndex = layer.imageIndex;
            offsetX = layer.offsetX + layerOffsets[layerIndex].x;
            offsetY = layerOffsets[layerIndex].y + layer.offsetY;
        }
        else
        {
            imageIndex = animation->layerImageReplacements[layerIndex];
            if (imageIndex < 0)
                continue;

            offsetX = animation->layerOffsets[layerIndex].x + layerOffsets[layerIndex].x;
            offsetY = layerOffsets[layerIndex].y + animation->layerOffsets[layerIndex].y;
        }

        CVXImage* image = resource->images[imageIndex];
        if (skipExcludedImages && image->imageKind == excludedImageKind)
            continue;

        if (directImage)
            SelectDirectImageCell(image, *this);
        else
            SelectAnimationImageCell(image, *this);

        if (!ImageContainsPoint(image, offsetX, offsetY, *this, pointX, pointY))
            continue;

        hit = true;
        const int layerPriority = resource->layers[layerIndex].hitPriority;
        if (*priority < layerPriority)
            *priority = layerPriority;
    }
    return hit;
}

Rect32* CVXVisibleEntity::GetCurrentAnimationBounds(Rect32* output)
{
    Rect32 bounds(0, 0, -1, -1);
    if (animationState >= kAnimationCount)
    {
        GetAnimationBounds(output, animationState - kAnimationCount);
        return output;
    }
    AnimationConfig* animation = resource->animations[animationState];
    if (animationFrame == 0)
    {
        GetAnimationBounds(output, animation->firstFrame);
        return output;
    }
    if (animationFrame == animation->maxFrameIndex - 1)
    {
        GetAnimationBounds(output, animation->lastFrame);
        return output;
    }
    for (int layerIndex = 0; layerIndex < resource->layerCount; ++layerIndex)
    {
        bool useDefault = animation->layerImageReplacements[layerIndex] == kNoImageReplacement;
        CVXImage* image = resource->images[useDefault ? resource->layers[layerIndex].imageIndex
                                                    : animation->layerImageReplacements[layerIndex]];
        int variant = animationVariant;
        int count = image->GetCellWidth();
        image->SetOffsetX(variant < count ? variant : 0);
        int frame = useDefault ? animation->firstFrame : animationFrame - 1;
        count = image->GetCellHeight();
        image->SetOffsetY(frame < count ? frame : 0);
        Rect32 storage;
        Rect32* local = image->GetBounds(&storage);
        int offsetX = useDefault ? resource->layers[layerIndex].offsetX : animation->layerOffsets[layerIndex].x;
        int offsetY = useDefault ? resource->layers[layerIndex].offsetY : animation->layerOffsets[layerIndex].y;
        IncludeAnimationBounds(bounds, *local, offsetX + layerOffsets[layerIndex].x,
                               offsetY + layerOffsets[layerIndex].y);
    }
    *output = bounds;
    return output;
}

Rect32* CVXVisibleEntity::GetAnimationBounds(Rect32* output, int animationIndex)
{
    Rect32 bounds(0, 0, -1, -1);
    for (int layerIndex = 0; layerIndex < resource->layerCount; ++layerIndex)
    {
        CVXImage* image = resource->images[resource->layers[layerIndex].imageIndex];
        int variant = animationVariant;
        int count = image->GetCellWidth();
        image->SetOffsetX(variant < count ? variant : 0);
        count = image->GetCellHeight();
        image->SetOffsetY(animationIndex < count ? animationIndex : 0);
        Rect32 storage;
        Rect32* local = image->GetBounds(&storage);
        IncludeAnimationBounds(bounds, *local, resource->layers[layerIndex].offsetX + layerOffsets[layerIndex].x,
                               resource->layers[layerIndex].offsetY + layerOffsets[layerIndex].y);
    }
    *output = bounds;
    return output;
}

void CVXVisibleEntity::UpdateLayerSortPositions()
{
    for (int layerIndex = 0; layerIndex < resource->layerCount; ++layerIndex)
    {
        layerSortNodes[layerIndex].cachedX = resource->layers[layerIndex].sortOffsetX + x;
        layerSortNodes[layerIndex].cachedY = resource->layers[layerIndex].sortOffsetY + y;
        ReorderVisibleSortNode(&layerSortNodes[layerIndex]);
    }
}

const char* CVXVisibleObj::GetClassName()
{
    return g_cvxVisibleObjClassName;
}

void* CVXVisibleObj::CastTo(const char* className)
{
    if (className == g_cvxVisibleObjClassName)
        return this;
    return CVXVisibleEntity::CastTo(className);
}

CVXVisibleObj::CVXVisibleObj(CVXMapObj* mapObject)
    : CVXVisibleEntity(mapObject->GetEntityResource(), g_game->threadManagers[1]), owner(mapObject)
{
    Point32 position = mapObject->position;
    int height = g_world->SampleHeight(&position);
    x = position.x;
    y = (static_cast<int>(static_cast<unsigned int>(position.y) * kProjectedYScale) >> kProjectedYShift) - height;
    if (resource)
    {
        for (int layerIndex = 0; layerIndex < resource->layerCount; ++layerIndex)
            layerSortNodes[layerIndex].Register(this, resource->layers[layerIndex].hitPriority, layerIndex);
        flightSortNode.Register(this, kFlightSortValue, kFlightLayerIndex);
    }
    selectionCircleColor = kDisabledOverlayColor;
    healthBarColor = kDisabledOverlayColor;
    owner->visibleObject = this;
    flightEnabled = 0;
    lastTranslucentTime = kInitialTranslucentTime;
    selectionCircleOffsetX = 0;
    selectionCircleOffsetY = 0;
}

void CVXVisibleObj::InitializeThreadsAndNotifyOwner()
{
    InitializeThreads();
    owner->UpdateVisibleObject();
}

CVXVisibleObj::~CVXVisibleObj()
{
    if (owner)
        owner->visibleObject = nullptr;
    if (resource)
    {
        for (int layerIndex = 0; layerIndex < resource->layerCount; ++layerIndex)
            layerSortNodes[layerIndex].Unregister();
        flightSortNode.Unregister();
    }
}

void GetMapObjectMovementBounds(CVXMapObj* object, Rect32* result)
{
    EntityResource* definition = object->GetDefinitionData();
    if (!definition)
    {
        *result = Rect32(0, 0, -1, -1);
        return;
    }

    if (object->Anim >= kAnimationCount)
    {
        Point32 position = object->position;
        unsigned int height = g_world->SampleHeight(&position);
        int projectedY = static_cast<short>(ProjectY(position.y, height));
        int projectedX = static_cast<short>(position.x);
        *result = MakeBounds(definition->imageBounds.left + projectedX,
            definition->imageBounds.top + projectedY, definition->imageBounds.right + projectedX,
            definition->imageBounds.bottom + projectedY);
        return;
    }

    Point32 position(object->AnimX, object->AnimY);
    unsigned int height = g_world->SampleHeight(&position);
    Rect32 bounds = definition->imageBounds;
    int projectedY = static_cast<short>(ProjectY(position.y, height));
    int projectedX = static_cast<short>(position.x);
    *result = MakeBounds(bounds.left + projectedX, bounds.top + projectedY,
        bounds.right + projectedX, bounds.bottom + projectedY);

    position = object->position;
    height = g_world->SampleHeight(&position);
    position.y = ProjectY(position.y, height);
    Rect32 currentBounds = MakeBounds(bounds.left + position.x, bounds.top + position.y,
        bounds.right + position.x, bounds.bottom + position.y);
    IncludeBoundsUnlessEmpty(*result, currentBounds);
}

void CVXVisibleObj::SetSelectionCircleColor(unsigned int color)
{
    selectionCircleColor = color;
}

void CVXVisibleObj::Draw(void* target, int flags)
{
    if (secondaryHiddenState || hidden)
        return;
    if (reinterpret_cast<VisibleSortNode*>(flags) != &flightSortNode)
    {
        CVXVisibleEntity::Draw(target, flags);
        return;
    }
    if (selectionCircleColor == noOverlayColor)
        return;

    if (!ClampSelectionCenterToMap(*this))
        return;

    DrawSelectionCircle(*this, target);
}

Rect32* CVXVisibleObj::GetCurrentAnimationBounds(Rect32* result)
{
    Rect32 bounds;
    CVXVisibleEntity::GetCurrentAnimationBounds(&bounds);
    ExpandOverlayBounds(bounds, *this);
    *result = bounds;
    return result;
}

Rect32* CVXVisibleObj::GetAnimationBounds(Rect32* result, int animationIndex)
{
    Rect32 bounds;
    CVXVisibleEntity::GetAnimationBounds(&bounds, animationIndex);
    ExpandOverlayBounds(bounds, *this);
    *result = bounds;
    return result;
}

void CVXVisibleObj::UpdateLayerSortPositions()
{
    flightSortNode.cachedX = x;
    flightSortNode.cachedY = y;
    ReorderVisibleSortNode(&flightSortNode);
    CVXVisibleEntity::UpdateLayerSortPositions();
}

void __stdcall ApplyZeroStateToUnflaggedVisibleObject(CVXVisible* object)
{
    CObject* base = object;
    if (!base)
    {
        return;
    }

    CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(base->CastTo(g_cvxVisibleObjClassName));
    if (visible && !(visible->owner->dwFlags & VisibleStateExclusionFlag))
    {
        object->SetSecondaryHiddenState(0);
    }
}

void CVXVisible::SetUpdateBounds(int left, int top, int right, int bottom)
{
    updateBounds = Rect32(left, top, right, bottom);
}
