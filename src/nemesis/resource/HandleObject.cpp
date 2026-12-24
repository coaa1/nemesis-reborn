#include "resource/HandleObject.h"

#include "base/Logger.h"
#include "base/Object.h"
#include "game/DestinationLock.h"
#include "game/ScriptAI.h"
#include "game/Squad.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "world/ExplorationMap.h"

#include "stl/algorithm.h"

namespace
{
const unsigned int kHandleMask = 0xffffu;
const unsigned short kInvalidHandle = 0xffffu;
const int kHandleCount = 65536;
const int kFirstAsyncHandle = 50000;

Logger* EnsureHandleLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

void RebuildHandleFreeList(int begin, int end, int& first, int& last)
{
    int firstAvailable = -1;
    int previous = -1;
    last = -1;
    first = -1;
    for (int handle = begin; handle < end; ++handle)
    {
        if (!g_handlePointers[handle])
        {
            if (firstAvailable == -1)
                firstAvailable = handle;
            else
                g_handleFreeList[previous] = static_cast<unsigned short>(handle);
            last = handle;
            previous = handle;
        }
        g_handleFreeList[handle] = kInvalidHandle;
    }
    first = firstAvailable;
}

constexpr int kDebugInfoBufferSize = 2048;

enum class PersistentClassId : unsigned short
{
    HandleObject = 0xb,
    DestinationLock = 0xc,
    RetryPath = 0xd,
    CooperativePath = 0xe,
    SimplePath = 0xf,
    Unit = 0x10,
    Decoration = 0x11,
    ScriptObject = 0x12,
    Building = 0x13,
    Barrack = 0x14,
    Hero = 0x15,
    Holder = 0x16,
    ItemHolder = 0x17,
    Outpost = 0x18,
    GroupQuery = 0x19,
    NamedObjectQuery = 0x1a,
    Settlement = 0x1b,
    TownHall = 0x1c,
    Wagon = 0x1d,
    Warehouse = 0x1e,
    ItemPointCommand = 0x1f,
    VoidCommand = 0x20,
    PointCommand = 0x21,
    ObjectCommand = 0x22,
    ItemObjectCommand = 0x23,
    ArrowShot = 0x24,
    Feedback = 0x25,
    Formation = 0x26,
    Area = 0x27,
    AdventureArea = 0x28,
    Druid = 0x29,
    MapObject = 0x2a,
    ClassPlayerAreaQuery = 0x2b,
    SetOperationQuery = 0x2c,
    SettlementBuildingsQuery = 0x2d,
    SettlementUnitsQuery = 0x2e,
    PlayerFlagsQuery = 0x2f,
    RectangleFilteredQuery = 0x30,
    AlternateComplexQuery = 0x31,
    ObjectsInSightQuery = 0x32,
    AttachedUnitsQuery = 0x33,
    PartyQuery = 0x34,
    ObjectQuery = 0x35,
    FireSmoke = 0x36,
    FireSmokePoint = 0x37,
    Gate = 0x38,
    Ship = 0x39,
    Tavern = 0x3a,
    Teleport = 0x3b,
    Ghost = 0x3c,
    Army = 0x3d,
    AI = 0x3e,
    Squad = 0x3f,
    GlobalSpells = 0x40,
    Fog = 0x41,
    ExplorationMap = 0x42,
    AIHelper = 0x43,
    TilePathfinder = 0x44,
    SmartPathfinder = 0x45,
    SettingsReader = 0x46,
    CompactConfiguration = 0x47,
    ExtendedConfiguration = 0x48,
    DerivedExtendedConfiguration = 0x49,
    AlternateExtendedConfiguration = 0x4a,
    MultiplayerSettings = 0x4b,
    ConversationFeedback = 0x4c,
    Item = 0x4d,
    Sacrifice = 0x4e,
    SequenceManager = 0x4f,
    Sequence = 0x50,
    PlayerBonus = 0x51,
    FlyingUnit = 0x52,
    ConversationFeedbackManager = 0x53,
    TeamStatus = 0x54,
    Catapult = 0x55,
    CatapultShot = 0x56,
    PlayerScripts = 0x57,
    ProtectiveSacrifice = 0x58,
};
}

void* ResolveHandle(unsigned int handle)
{
    return g_handlePointers[handle & kHandleMask];
}

void ReleaseHandle(unsigned short index)
{
    g_handlePointers[index] = nullptr;
    int& last = index < kFirstAsyncHandle ? g_lastFreeSyncHandle : g_lastFreeAsyncHandle;
    if (g_handleFreeList[index] != kInvalidHandle || last == index)
        return;

    g_handleFreeList[last] = index;
    g_handleFreeList[index] = kInvalidHandle;
    last = index;
}

const char* RegisterHandle(void* object, unsigned short handle)
{
    void*& slot = g_handlePointers[handle];
    if (slot)
        return kOccupiedHandleErrorText;
    slot = object;
    return nullptr;
}

unsigned short* AllocateSyncHandle(unsigned short* result, void* pointer)
{
    const unsigned int last = g_lastFreeSyncHandle;
    for (unsigned int index = g_firstFreeSyncHandle; index != last; index = g_handleFreeList[index])
    {
        if (g_handlePointers[index])
            continue;

        const unsigned int next = g_handleFreeList[index];
        g_handlePointers[index] = pointer;
        g_handleFreeList[index] = kInvalidHandle;
        g_firstFreeSyncHandle = next;
        *result = static_cast<unsigned short>(index);
        return result;
    }
    *result = kInvalidHandle;
    return result;
}

unsigned short* AllocateAsyncHandle(unsigned short* result, void* pointer)
{
    const unsigned int last = g_lastFreeAsyncHandle;
    for (unsigned int index = g_firstFreeAsyncHandle; index != last; index = g_handleFreeList[index])
    {
        if (g_handlePointers[index])
            continue;

        const unsigned int next = g_handleFreeList[index];
        g_handlePointers[index] = pointer;
        g_handleFreeList[index] = kInvalidHandle;
        g_firstFreeAsyncHandle = next;
        *result = static_cast<unsigned short>(index);
        return result;
    }
    *result = kInvalidHandle;
    return result;
}

unsigned int RebindHandle(unsigned int handle, void* pointer)
{
    const unsigned int index = handle & kHandleMask;
    g_handlePointers[index] = pointer;
    return index;
}

void ResetHandleRegistry()
{
    Logger* logger = g_logger;
    for (int handle = 0; handle < kHandleCount; ++handle)
    {
        if (!g_handlePointers[handle])
            continue;

        if (!logger)
            logger = EnsureHandleLogger();
        if (logger->reportInvalidThread)
        {
            LogFormatted(logger, "\r\n ");
            logger = EnsureHandleLogger();
            LogFormattedWithContinuationPrefix(
                logger, "Handle leak: handle %d, pointer 0x%08x", handle, g_handlePointers[handle]);
            logger = g_logger;
        }
        g_handlePointers[handle] = nullptr;
    }

    RebuildHandleFreeList(0, kFirstAsyncHandle, g_firstFreeSyncHandle, g_lastFreeSyncHandle);
    RebuildHandleFreeList(kFirstAsyncHandle, kInvalidHandle, g_firstFreeAsyncHandle, g_lastFreeAsyncHandle);
}

void** SwapHandlePointers(unsigned short firstHandle, unsigned short secondHandle)
{
    stl::swap(g_handlePointers[firstHandle], g_handlePointers[secondHandle]);
    return &g_handlePointers[secondHandle];
}

void PersistHandleFreeLists(CVXPersistStream* stream)
{
    stream->SerializeInt(&g_firstFreeSyncHandle, "FirstFreeSync");
    stream->SerializeInt(&g_lastFreeSyncHandle, "LastFreeSync");
    stream->SerializeInt(&g_firstFreeAsyncHandle, "FirstFreeAsync");
    stream->SerializeInt(&g_lastFreeAsyncHandle, "LastFreeAsync");
    stream->SerializeBytes(g_handleFreeList, sizeof(g_handleFreeList), "FreeList");
}

const char* CHandleObject::GetClassName()
{
    return g_classNameCHandleObject;
}

void* CHandleObject::CastTo(const char* className)
{
    if (className == g_classNameCHandleObject)
        return this;
    if (className == g_classNameCVXPersistent)
        return static_cast<CVXPersistent*>(this);
    return CObject::CastTo(className);
}

void CHandleObject::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "HandleObject");
    if (!stream->loading)
    {
        stream->SerializeUShort(&Handle, "Handle");
        return;
    }

    if (Handle != kInvalidHandle)
        ReleaseHandle(Handle);
    stream->SerializeUShort(&Handle, "Handle");
    if (Handle != kInvalidHandle)
        RegisterHandle(this, Handle);
}

int CHandleObject::WriteDebugInfo(void* output)
{
    char buffer[kDebugInfoBufferSize];
    const int length = sprintf(buffer, "handle=%d\n", static_cast<int>(Handle));
    return reinterpret_cast<int>(static_cast<CFile*>(output)->Write(buffer, length, nullptr));
}

void* CreateHandleObject()
{
    return new CHandleObject(0);
}

CHandleObject::~CHandleObject()
{
    if (Handle != 0xffff)
        ReleaseHandle(Handle);
}

void* CreateHandleObjectWithLayeredVirtualBases()
{
    return new CVXDestLock(0);
}

void CHandleObject::SwapHandles(CHandleObject* other)
{
    const unsigned short invalidHandle = 0xffff;
    unsigned short ownHandle = Handle;
    unsigned short otherHandle = other->Handle;
    if (ownHandle == invalidHandle)
    {
        ReleaseHandle(otherHandle);
        RegisterHandle(this, otherHandle);
    }
    else if (otherHandle == invalidHandle)
    {
        ReleaseHandle(ownHandle);
        RegisterHandle(other, ownHandle);
    }
    else
    {
        SwapHandlePointers(ownHandle, otherHandle);
    }
    unsigned short savedHandle = Handle;
    Handle = other->Handle;
    other->Handle = savedHandle;
}

unsigned short* CHandleObject::GetHandle(unsigned short* output)
{
    *output = Handle;
    return output;
}

void CHandleObject::AllocateHandle(int synchronous)
{
    unsigned short allocatedHandle;
    if (synchronous)
    {
        Handle = *AllocateSyncHandle(&allocatedHandle, this);
    }
    else
    {
        Handle = *AllocateAsyncHandle(&allocatedHandle, this);
    }
}
