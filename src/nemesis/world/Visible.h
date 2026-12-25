#pragma once
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/ScriptArguments.h"
#include "engine/ThreadManager.h"
#include "game/ScriptAI.h"
#include "world/EntityResource.h"

class CVXDecorObj;
class CVXMapObj;
class CVXVisible;
class EntityResource;
class Logger;
class Point32;
class Rect32;
class TaggedArgumentList;
class ThreadManager;
struct ThreadRecord;
class VisibleSortNode;

#pragma pack(push, 2)
class CVXVisible : virtual public CObject
{
public:
    virtual ~CVXVisible();
    virtual void Draw(void* target, int drawingContext) = 0;
    virtual void SetHiddenState(int state);
    virtual void SetSecondaryHiddenState(int state);
    virtual bool UpdateView();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXVisible();
    void SetViewBounds(int left, int top, int right, int bottom);
    void SetUpdateBounds(int left, int top, int right, int bottom);
    Rect32* CopyViewBounds(Rect32* output)
    {
        *output = viewBounds;
        return output;
    }
    Point32* GetPosition()
    {
        return reinterpret_cast<Point32*>(&x);
    }

    Rect32 viewBounds;
    Rect32 updateBounds;
    unsigned int viewRegionMask;
    int hidden;
    int secondaryHiddenState;
    int x;
    int y;
    TaggedArgumentList drawingArguments;
    unsigned char drawingClearedByte;
    unsigned char drawingPercentage;
    unsigned int drawingArgumentFlags;
    unsigned char reserved[4];   // allocated by the original, never read or written
};

// Intrusive visible-object registration with bucket, cached coordinates, and ordering value.
class VisibleSortNode
{
public:
    VisibleSortNode* Register(CVXVisible* visible, int orderingValue, int layer);
    void Unregister();
    VisibleSortNode() {}

    VisibleSortNode* next;
    VisibleSortNode* previous;
    CVXVisible* owner;
    int layerIndex;
    VisibleSortNode* listHead;
    int cachedX;
    int cachedY;
    int sortValue;
};

class CVXVisibleEntity : public CVXVisible, public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXVisibleEntity();
    virtual void Draw(void* target, int drawingContext);
    virtual void UpdateAnimation(void* update);
    virtual void DrawAnimationFrame(void* target, VisibleSortNode* node, int frameIndex);
    virtual Rect32* GetCurrentAnimationBounds(Rect32* result);
    virtual Rect32* GetAnimationBounds(Rect32* result, int animationIndex);
    virtual void UpdateLayerSortPositions();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    unsigned int InvalidateView();
    CVXVisibleEntity(EntityResource* entityResource, ThreadManager* animationThreadManager);
    virtual void DispatchThread(void* context);
    void SetLayerEffectsBit(unsigned int bitIndex, unsigned int bits);
    void SetAnimation(int animationIndex, int variant, const Point32* position);
    void SetMovingAnimation(int animationIndex, int startTime, int variant, int startX, int startY, int endX, int endY, unsigned int duration);
    void SetPosition(int x, int y);
    void SetAnimationFrame(int frame);
    void SetLayerOffset(int layerIndex, int x, int y);
    int HitTest(int x, int y, int* priority, int skipShadowImages);

    EntityResource* resource;
    int animationActive;
    int layerIntensityScale;
    unsigned int maxAnimationUpdateInterval;
    int animationStartTime;
    int animationDuration;
    int animationState;
    int animationFrame;
    int animationVariant;
    unsigned int elapsedFrameDuration;
    int animationDeltaX;
    int animationDeltaY;
    int animationStartX;
    int animationStartY;
    Point32 layerOffsets[32];
    VisibleSortNode layerSortNodes[32];
    unsigned int layerEffectsMask;
};

class CVXVisibleDecorObj : public CVXVisibleEntity, virtual public CObject
{
public:
    virtual ~CVXVisibleDecorObj();
    virtual void Draw(void* target, int drawingContext);
    virtual void RestartAnimationScheduling();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXVisibleDecorObj(const Point32* origin, unsigned int encoded);
    CVXVisibleDecorObj(CVXDecorObj* decorObject, int idleVariant, int scheduledAnimationIndex, unsigned int animationRestartDelay);
    void CycleScheduledAnimation(ThreadRecord* thread);
    static const char* GetStaticClassName();
    void DispatchThread(void* context)
    {
        enum : unsigned int
        {
            ScheduledDecorationThread = 0x38,
            AnimationUpdateThread = 0x39
        };
        ThreadRecord* thread = static_cast<ThreadRecord*>(context);
        if (thread->id == ScheduledDecorationThread)
        {
            CycleScheduledAnimation(thread);
            return;
        }
        if (thread->id == AnimationUpdateThread)
        {
            UpdateAnimation(thread);
            return;
        }
        if (!g_logger)
            g_logger = new Logger;
        if (g_logger->reportInvalidThread)
        {
            LogFormatted(g_logger, "\r\n ");
            if (!g_logger)
                g_logger = new Logger;
            LogFormattedWithContinuationPrefix(g_logger, "Invalid thread ID: %d", thread->id);
        }
    }

    int idleVariant;
    int scheduledAnimationIndex;
    unsigned int animationRestartDelay;
    CVXDecorObj* decorObject;
    bool countedAnimationActive;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
};

class CVXVisibleObj : public CVXVisibleEntity, virtual public CObject
{
public:
    virtual ~CVXVisibleObj();
    virtual void Draw(void* target, int drawingContext);
    virtual Rect32* GetCurrentAnimationBounds(Rect32* result);
    virtual Rect32* GetAnimationBounds(Rect32* result, int animationIndex);
    virtual void UpdateLayerSortPositions();
    virtual void InitializeThreadsAndNotifyOwner();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXVisibleObj(CVXMapObj* owner);
    void SetSelectionCircleColor(unsigned int color);

    VisibleSortNode flightSortNode;
    int selectionCircleColor;
    int healthBarColor;
    short healthBarFilledWidth;
    short healthBarYOffset;
    unsigned int lastTranslucentTime;
    unsigned int flightEnabled;
    int selectionCircleOffsetX;
    int selectionCircleOffsetY;
    CVXMapObj* owner;
};

// A runtime rectangle with signed integer boundaries.
struct CRect
{
    CRect(int left, int top, int right, int bottom) : left(left), top(top), right(right), bottom(bottom)
    {
    }

    int left;
    int top;
    int right;
    int bottom;
};
#pragma pack(pop)

int ReturnFixedInteger();
void GetProjectedGraphicBounds(unsigned int graphicId, int x, int y, Rect32* result);
void InitializeDefaultLayerDrawingEffects();
void GetMapObjectMovementBounds(CVXMapObj* object, Rect32* result);
void __stdcall ApplyZeroStateToUnflaggedVisibleObject(CVXVisible* object);

extern const char* g_cvxVisibleClassName;
extern const char* g_cvxVisibleEntityClassName;
extern const char* g_cvxVisibleObjClassName;
extern int g_activeDecorAnimationCount;
extern TaggedArgumentList g_defaultLayerEffectsLeadingWord;
extern unsigned int g_defaultLayerEffectsSecondWord;
extern unsigned int g_defaultLayerEffectsThirdWord;
extern unsigned int g_defaultLayerEffectsFourthWord;
extern unsigned int g_defaultLayerEffectsFifthWord;
extern unsigned int g_defaultLayerEffectsSixthWord;
extern unsigned char g_defaultLayerEffectsClearedByte;
extern unsigned char g_defaultLayerEffectsPercentageByte;
extern unsigned int g_defaultLayerEffectsTrailingWord;
extern unsigned char g_entityLayerDimmingEnabled;
extern int g_skipDecorAnimationRestarts;
