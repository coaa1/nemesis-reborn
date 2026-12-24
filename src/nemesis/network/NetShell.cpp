#include "network/NetShell.h"

#include "base/IntrusiveList.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "network/GameLocator.h"
#include "network/GameShell.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"
#include "resource/HPFileSystem.h"

namespace
{
enum class SocketCompletionType : unsigned int
{
    First = 0x0d000001,
    Second = 0x0d000002
};

constexpr unsigned int NoDefaultCallback = static_cast<unsigned int>(-1);

enum CallbackKind
{
    CallbackUnused = 0,
    CallbackObject = 1,
    CallbackFunction = 2
};

const unsigned int kInvalidCallbackIndex = ~0u;

void RebuildSocketEvents(CSockShell& shell)
{
    shell.socketEventCount = 0;
    for (unsigned int index = 0; index < shell.callbackCapacity; ++index)
    {
        const NetCallbackEntry& entry = shell.callbackEntries[index];
        if (entry.active != CallbackUnused && index != shell.defaultCallbackIndex)
        {
            shell.socketEvents[shell.socketEventCount] = entry.event;
            shell.socketCallbackIndices[shell.socketEventCount] = index;
            ++shell.socketEventCount;
        }
    }
}

constexpr long MaximumQueuedLookups = 0x7fffffff;
constexpr unsigned int LookupThreadStackSize = 0x1000;
constexpr unsigned int kSocketOperationSize = 44;
constexpr unsigned int kSocketOperationsPerBlock = 256;

enum SocketNotificationType
{
    SocketAccepted = 0x0d000003,
    SocketConnected = 0x0d000004,
    SocketClosed = 0x0d000005,
    SocketFailed = 0x0d000006,
    ReverseLookupCompleted = 0x0d000007,
    ForwardLookupCompleted = 0x0d000008,
    SocketReadable = 0x0d000009,
    SocketWritable = 0x0d00000a
};

CRITICAL_SECTION* LookupCriticalSection(CSockShell& shell)
{
    return reinterpret_cast<CRITICAL_SECTION*>(shell.lookupCriticalSection);
}

unsigned int LookupNameCapacity(const char* capacity)
{
    return reinterpret_cast<unsigned int>(capacity);
}

LookupWorkItem* FirstLookup(OffsetLinkedList& list)
{
    return reinterpret_cast<LookupWorkItem*>(list.headOffset);
}

void AppendCompletedLookup(OffsetLinkedList& list, LookupWorkItem* item)
{
    list.InsertAfter(reinterpret_cast<unsigned int>(item), list.tailOffset);
}

struct SocketCompletionNotification
{
    CSockGate* owner;
    SocketCompletionType type;
    char* operationValue;
    unsigned int operationLink;
    CNetAddr* bufferHandle;
    const char* error;
    unsigned int transferredBytes;
    unsigned int context;
};

struct SocketEventRule
{
    long eventFlag;
    int errorIndex;
    SocketNotificationType notificationType;
};

// Events are reported in this order when several arrive at once.
const SocketEventRule socketEventRules[] =
{
    { FD_CONNECT, FD_CONNECT_BIT, SocketConnected },
    { FD_ACCEPT, FD_ACCEPT_BIT, SocketAccepted },
    { FD_READ, FD_READ_BIT, SocketReadable },
    { FD_WRITE, FD_WRITE_BIT, SocketWritable },
    { FD_CLOSE, FD_CLOSE_BIT, SocketClosed }
};

// A LookupRequest once the worker has answered it: the arguments are the caller's buffers, the third one the error.
struct CompletedLookup
{
    CompletedLookup* next;
    void* argument;
    char* result;
    const char* error;
    int hasThirdArgument;
};

// The shell's lists have no separate storage, so their node offsets are plain addresses.
template <typename Node>
static Node* FirstNode(const OffsetLinkedList& list)
{
    return reinterpret_cast<Node*>(list.headOffset);
}

// Lists and callbacks take the address of an object as an integer.
unsigned int AddressOf(const void* object)
{
    return reinterpret_cast<unsigned int>(object);
}

SocketNotification DescribeSocketEvent(CSockGate* gate, const SocketEventRule& rule, int errorCode)
{
    SocketNotification notification = {};
    notification.socket = gate;
    notification.type = rule.notificationType;

    // A close is always reported as a close, with its reason attached.
    if (rule.eventFlag == FD_CLOSE)
    {
        notification.error = GetSocketErrorMessage(errorCode, 0);
    }
    else if (errorCode)
    {
        notification.type = SocketFailed;
        notification.error = GetSocketErrorMessage(errorCode, 0);
    }
    return notification;
}

SocketNotification DescribeCompletedLookup(const CompletedLookup& lookup)
{
    SocketNotification notification = {};
    notification.type = lookup.hasThirdArgument ? ReverseLookupCompleted : ForwardLookupCompleted;
    notification.lookupArgument = lookup.argument;
    notification.error = lookup.error;
    notification.lookupResult = lookup.result;
    return notification;
}

void MarkSocketsPending(const OffsetLinkedList& sockets)
{
    for (ObservedSocket* observed = FirstNode<ObservedSocket>(sockets); observed; observed = observed->next)
    {
        observed->socket->pendingEventState = TRUE;
    }
}

void RemovePendingSockets(OffsetLinkedList& sockets)
{
    ObservedSocket* previous = nullptr;
    ObservedSocket* observed = FirstNode<ObservedSocket>(sockets);
    while (observed)
    {
        ObservedSocket* next = observed->next;
        if (observed->socket->pendingEventState)
        {
            sockets.RemoveAfter(AddressOf(previous));
        }
        else
        {
            previous = observed;
        }
        observed = next;
    }
}
}

const char* GetSocketErrorMessage(int errorCode, int categorizeError)
{
    const char* message;
    switch (errorCode)
    {
    case 0: message = nullptr; break;
    case ERROR_INVALID_HANDLE: message = g_socketErrorInvalidHandle; break;
    case ERROR_NOT_ENOUGH_MEMORY: message = g_socketErrorNotEnoughMemory; break;
    case ERROR_INVALID_PARAMETER: message = g_socketErrorInvalidParameter; break;
    case ERROR_OPERATION_ABORTED: message = g_socketErrorOperationAborted; break;
    case ERROR_IO_INCOMPLETE: message = g_socketErrorIoIncomplete; break;
    case ERROR_IO_PENDING: message = g_socketErrorIoPending; break;
    case WSAEINTR: message = g_socketErrorInterrupted; break;
    case WSAEACCES: message = g_socketErrorAccessDenied; break;
    case WSAEFAULT: message = g_socketErrorBadAddress; break;
    case WSAEINVAL: message = g_socketErrorInvalidArgument; break;
    case WSAEMFILE: message = g_socketErrorTooManyOpenSockets; break;
    case WSAEWOULDBLOCK: message = g_socketErrorWouldBlock; break;
    case WSAEINPROGRESS: message = g_socketErrorInProgress; break;
    case WSAEALREADY: message = g_socketErrorAlreadyInProgress; break;
    case WSAENOTSOCK: message = g_socketErrorNotSocket; break;
    case WSAEDESTADDRREQ: message = g_socketErrorDestinationAddressRequired; break;
    case WSAEMSGSIZE: message = g_socketErrorMessageTooLong; break;
    case WSAEPROTOTYPE: message = g_socketErrorWrongProtocolType; break;
    case WSAENOPROTOOPT: message = g_socketErrorBadProtocolOption; break;
    case WSAEPROTONOSUPPORT: message = g_socketErrorProtocolNotSupported; break;
    case WSAESOCKTNOSUPPORT: message = g_socketErrorSocketTypeNotSupported; break;
    case WSAEOPNOTSUPP: message = g_socketErrorOperationNotSupported; break;
    case WSAEPFNOSUPPORT: message = g_socketErrorProtocolFamilyNotSupported; break;
    case WSAEAFNOSUPPORT: message = g_socketErrorAddressFamilyNotSupported; break;
    case WSAEADDRINUSE: message = g_socketErrorAddressInUse; break;
    case WSAEADDRNOTAVAIL: message = g_socketErrorAddressNotAvailable; break;
    case WSAENETDOWN: message = g_socketErrorNetworkDown; break;
    case WSAENETUNREACH: message = g_socketErrorNetworkUnreachable; break;
    case WSAENETRESET: message = g_socketErrorNetworkReset; break;
    case WSAECONNABORTED: message = g_socketErrorConnectionAborted; break;
    case WSAECONNRESET: message = g_socketErrorConnectionReset; break;
    case WSAENOBUFS: message = g_socketErrorNoBufferSpace; break;
    case WSAEISCONN: message = g_socketErrorAlreadyConnected; break;
    case WSAENOTCONN: message = g_socketErrorNotConnected; break;
    case WSAESHUTDOWN: message = g_socketErrorShutdown; break;
    case WSAETIMEDOUT: message = g_socketErrorTimedOut; break;
    case WSAECONNREFUSED: message = g_socketErrorConnectionRefused; break;
    case WSAEHOSTDOWN: message = g_socketErrorHostDown; break;
    case WSAEHOSTUNREACH: message = g_socketErrorHostUnreachable; break;
    case WSAEPROCLIM: message = g_socketErrorProcessLimit; break;
    case WSASYSNOTREADY: message = g_socketErrorSystemNotReady; break;
    case WSAVERNOTSUPPORTED: message = g_socketErrorVersionOrInitialization; break;
    case WSANOTINITIALISED: message = g_socketErrorVersionOrInitialization; break;
    case WSAEDISCON: message = g_socketErrorGracefulDisconnect; break;
    case WSASYSCALLFAILURE: message = g_socketErrorSystemCallFailure; break;
    case WSATYPE_NOT_FOUND: message = g_socketErrorTypeNotFound; break;
    case WSAHOST_NOT_FOUND: message = g_socketErrorHostNotFound; break;
    case WSATRY_AGAIN: message = g_socketErrorTryAgain; break;
    case WSANO_RECOVERY: message = g_socketErrorNoRecovery; break;
    case WSANO_DATA: message = g_socketErrorNoData; break;
    default: message = g_variantSelectionError; break;
    }
    return categorizeError ? CategorizeSocketError(message) : message;
}

const char* CategorizeSocketError(const char* error)
{
    if (!error)
    {
        return nullptr;
    }

    if (error == g_socketErrorAddressInUse ||
        error == g_socketErrorAddressNotAvailable ||
        error == g_socketErrorAddressFamilyNotSupported ||
        error == g_socketErrorDestinationAddressRequired ||
        error == g_socketErrorBadAddress ||
        error == g_socketErrorInvalidArgument ||
        error == g_socketErrorBadProtocolOption ||
        error == g_socketErrorNotConnected ||
        error == g_socketErrorNotSocket ||
        error == g_socketErrorOperationNotSupported ||
        error == g_socketErrorProtocolFamilyNotSupported ||
        error == g_socketErrorProtocolNotSupported ||
        error == g_socketErrorWrongProtocolType ||
        error == g_socketErrorMessageTooLong ||
        error == g_socketErrorSocketTypeNotSupported ||
        error == g_socketErrorTypeNotFound ||
        error == g_socketErrorHostNotFound ||
        error == g_socketErrorInvalidHandle ||
        error == g_socketErrorInvalidParameter ||
        error == kSocketErrorCategoryMemberEarlier ||
        error == kSocketErrorCategoryMemberLater ||
        error == g_socketErrorNoData)
    {
        return kSocketErrorInvalidOperationCategory;
    }

    if (error == g_socketErrorNetworkDown ||
        error == g_socketErrorNetworkReset ||
        error == g_socketErrorNetworkUnreachable ||
        error == g_socketErrorHostDown ||
        error == g_socketErrorHostUnreachable ||
        error == g_socketErrorShutdown ||
        error == g_socketErrorNotEnoughMemory ||
        error == g_socketErrorVersionOrInitialization ||
        error == g_socketErrorNoRecovery ||
        error == g_socketErrorSystemCallFailure ||
        error == g_socketErrorSystemNotReady)
    {
        return kSocketErrorThreeMemberCategory;
    }

    if (error == g_socketErrorWouldBlock ||
        error == g_socketErrorIoIncomplete ||
        error == g_socketErrorIoPending ||
        error == g_socketErrorTryAgain)
    {
        return kSocketErrorSuppressedEventCategory;
    }

    if (error == g_socketErrorAccessDenied ||
        error == g_socketErrorAlreadyInProgress ||
        error == g_socketErrorConnectionAborted ||
        error == g_socketErrorConnectionRefused ||
        error == g_socketErrorConnectionReset ||
        error == g_socketErrorInProgress ||
        error == g_socketErrorInterrupted ||
        error == g_socketErrorAlreadyConnected ||
        error == g_socketErrorTooManyOpenSockets ||
        error == g_socketErrorNoBufferSpace ||
        error == g_socketErrorProcessLimit ||
        error == g_socketErrorTimedOut ||
        error == g_socketErrorGracefulDisconnect ||
        error == g_socketErrorOperationAborted)
    {
        return g_packetSendError;
    }

    return error;
}

const char* CSockShell::GetClassName()
{
    return kSockShellClassToken;
}

void* CSockShell::CastTo(const char* className)
{
    if (className == kSockShellClassToken)
        return this;
    return CNetShell::CastTo(className);
}

CSockShell::CSockShell(unsigned int capacity) : CNetShell(capacity)
{
    socketEventCount = 0;
    socketEvents = static_cast<void**>(GetMemoryPool()->Allocate(callbackCapacity * sizeof(void*)));
    socketCallbackIndices =
        static_cast<unsigned int*>(GetMemoryPool()->Allocate(callbackCapacity * sizeof(unsigned int)));
    pendingLookups = new OffsetLinkedList(FreeLookupQueueItem, nullptr);
    completedLookups = new OffsetLinkedList(FreeLookupQueueItem, nullptr);
    observedSockets = new OffsetLinkedList(DestroySocketListEntry, nullptr);
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(lookupCriticalSection));
    lookupSemaphore = CreateSemaphoreA(nullptr, 0, MaximumQueuedLookups, nullptr);
    lookupReadyEvent = CreateThread(nullptr, LookupThreadStackSize, SocketLookupThreadProc, this, 0, &lookupThreadId);

    localAddressCount = 0;
    localAddresses = nullptr;
    lastHostEntry = nullptr;
    if (gethostname(localHostname, sizeof(localHostname)) != 0)
    {
        localHostname[0] = '\0';
        return;
    }

    hostent* host = gethostbyname(localHostname);
    lastHostEntry = host;
    if (!host)
    {
        return;
    }

    while (host->h_addr_list[localAddressCount])
    {
        ++localAddressCount;
    }
    localAddresses = static_cast<unsigned int*>(GetMemoryPool()->Allocate(localAddressCount * sizeof(unsigned int)));
    for (localAddressCount = 0; host->h_addr_list[localAddressCount]; ++localAddressCount)
    {
        const in_addr* address = reinterpret_cast<const in_addr*>(host->h_addr_list[localAddressCount]);
        localAddresses[localAddressCount] = address->s_addr;
    }
}

CSockShell::~CSockShell()
{
    if (localAddresses)
    {
        GetMemoryPool()->Free(localAddresses);
    }

    EnterCriticalSection(LookupCriticalSection(*this));
    TerminateThread(lookupReadyEvent, 0);
    CloseHandle(lookupReadyEvent);
    LeaveCriticalSection(LookupCriticalSection(*this));
    CloseHandle(lookupSemaphore);
    DeleteCriticalSection(LookupCriticalSection(*this));

    delete observedSockets;
    delete pendingLookups;
    delete completedLookups;

    GetMemoryPool()->Free(socketCallbackIndices);
    GetMemoryPool()->Free(socketEvents);
}

void __stdcall DispatchSocketCompletionWithSecondEventCode(
    unsigned int error, unsigned int transferredBytes, void* operation, unsigned int flags)
{
    auto* completion = static_cast<SocketOperation*>(operation);
    if (completion->owner)
    {
        SocketCompletionNotification notification;
        notification.owner = completion->owner;
        notification.type = SocketCompletionType::Second;
        notification.operationValue = completion->operationValue;
        notification.operationLink = completion->operationLink;
        notification.bufferHandle = completion->bufferHandle;
        notification.error = GetSocketErrorMessage(error, 0);
        notification.context = completion->context;
        notification.transferredBytes = transferredBytes;
        g_socketCallbackShell->InvokeCallback(notification.owner->callbackIndex,
            reinterpret_cast<unsigned int>(&notification));
        OffsetLinkedList* operations = completion->owner->pendingOperations;
        unsigned int previous = operations->GetPreviousNode(reinterpret_cast<unsigned int>(completion));
        completion->owner->pendingOperations->RemoveAfter(previous);
    }
    g_socketOperationPool->Free(completion);
}

void __stdcall DispatchSocketCompletionWithFirstEventCode(
    unsigned int error, unsigned int transferredBytes, void* operation, unsigned int flags)
{
    auto* completion = static_cast<SocketOperation*>(operation);
    if (completion->owner)
    {
        SocketCompletionNotification notification;
        notification.owner = completion->owner;
        notification.type = SocketCompletionType::First;
        notification.operationValue = completion->operationValue;
        notification.operationLink = completion->operationLink;
        notification.bufferHandle = completion->bufferHandle;
        notification.error = GetSocketErrorMessage(error, 0);
        notification.transferredBytes = transferredBytes;
        notification.context = completion->context;
        g_socketCallbackShell->InvokeCallback(notification.owner->callbackIndex,
            reinterpret_cast<unsigned int>(&notification));
        OffsetLinkedList* operations = completion->owner->pendingOperations;
        unsigned int previous = operations->GetPreviousNode(reinterpret_cast<unsigned int>(completion));
        completion->owner->pendingOperations->RemoveAfter(previous);
    }
    g_socketOperationPool->Free(completion);
}

void FreeLookupQueueItem(void* item)
{
    GetMemoryPool()->Free(item);
}

void DestroySocketListEntry(void* entry)
{
    auto* socketEntry = static_cast<SocketListEntry*>(entry);
    delete socketEntry->socket;
    GetMemoryPool()->Free(socketEntry);
}

unsigned long __stdcall SocketLookupThreadProc(void* parameter)
{
    CSockShell& shell = *static_cast<CSockShell*>(parameter);
    for (;;)
    {
        WaitForSingleObject(shell.lookupSemaphore, INFINITE);
        EnterCriticalSection(LookupCriticalSection(shell));

        LookupWorkItem item = *FirstLookup(*shell.pendingLookups);
        shell.pendingLookups->RemoveAfter(0);

        LeaveCriticalSection(LookupCriticalSection(shell));
        if (item.hasThirdArgument)
        {
            item.result = shell.ResolveAddressToName(item.firstArgument, item.secondArgument, LookupNameCapacity(item.result));
        }
        else
        {
            item.result = shell.ResolveHostName(item.firstArgument, item.secondArgument);
        }

        LookupWorkItem* completedItem = static_cast<LookupWorkItem*>(GetMemoryPool()->Allocate(sizeof(item)));
        *completedItem = item;
        EnterCriticalSection(LookupCriticalSection(shell));
        AppendCompletedLookup(*shell.completedLookups, completedItem);
        LeaveCriticalSection(LookupCriticalSection(shell));
    }
}

unsigned int CSockShell::RegisterCallbackObject(CNetCallback* callback, void* event)
{
    unsigned int callbackIndex = CNetShell::RegisterCallbackObject(callback, event);
    RebuildSocketEvents(*this);
    return callbackIndex;
}

unsigned int CSockShell::RegisterCallbackFunction(unsigned int (__cdecl *callback)(unsigned int), void* event)
{
    unsigned int callbackIndex = CNetShell::RegisterCallbackFunction(callback, event);
    RebuildSocketEvents(*this);
    return callbackIndex;
}

void CSockShell::UnregisterCallback(unsigned int callbackIndex)
{
    CNetShell::UnregisterCallback(callbackIndex);
    RebuildSocketEvents(*this);
}

void CSockShell::PollEvents()
{
    MarkSocketsPending(*observedSockets);

    for (;;)
    {
        unsigned int eventIndex = WSAWaitForMultipleEvents(socketEventCount, socketEvents, FALSE, 0, TRUE);
        if (eventIndex >= socketEventCount)
        {
            break;
        }

        CSockGate* gate = static_cast<CSockGate*>(callbackEntries[socketCallbackIndices[eventIndex]].target.object);
        WSANETWORKEVENTS occurred;
        if (WSAEnumNetworkEvents(gate->socket, gate->networkEvent, &occurred) == SOCKET_ERROR)
        {
            break;
        }
        gate->pendingEventState = FALSE;

        for (const SocketEventRule& rule : socketEventRules)
        {
            if (gate->eventMask & occurred.lNetworkEvents & rule.eventFlag)
            {
                SocketNotification notification =
                    DescribeSocketEvent(gate, rule, occurred.iErrorCode[rule.errorIndex]);
                InvokeCallback(socketCallbackIndices[eventIndex], AddressOf(&notification));
            }
        }
    }

    RemovePendingSockets(*observedSockets);

    void* lockStorage = lookupCriticalSection;
    CRITICAL_SECTION* lookupLock = static_cast<CRITICAL_SECTION*>(lockStorage);
    EnterCriticalSection(lookupLock);
    while (CompletedLookup* lookup = FirstNode<CompletedLookup>(*completedLookups))
    {
        SocketNotification notification = DescribeCompletedLookup(*lookup);
        InvokeDefaultCallback(AddressOf(&notification));
        completedLookups->RemoveAfter(0);
    }
    LeaveCriticalSection(lookupLock);
}

const char* CSockShell::ResolveAddressToName(const void* address, char* name, unsigned int count)
{
    const sockaddr_in* socketAddress = static_cast<const sockaddr_in*>(address);
    // The address family was a signed short in the Winsock headers of the time.
    const short family = static_cast<short>(socketAddress->sin_family);
    hostent* host = gethostbyaddr(reinterpret_cast<const char*>(&socketAddress->sin_addr), sizeof(socketAddress->sin_addr), family);
    lastHostEntry = host;
    if (!host)
    {
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }
    strncpy(name, host->h_name, count);
    return nullptr;
}

const char* CSockShell::ResolveHostName(void* result, const char* name)
{
    hostent* host = gethostbyname(name);
    lastHostEntry = host;
    if (!host)
    {
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }
    sockaddr_in* socketAddress = static_cast<sockaddr_in*>(result);
    socketAddress->sin_family = host->h_addrtype;
    socketAddress->sin_addr = *reinterpret_cast<const in_addr*>(host->h_addr_list[0]);
    return nullptr;
}

int CSockShell::QueueLookupWithThirdArgument(
    unsigned int firstArgument, unsigned int secondArgument, unsigned int thirdArgument)
{
    LookupRequest* request = static_cast<LookupRequest*>(GetMemoryPool()->Allocate(sizeof(*request)));
    request->firstArgument = firstArgument;
    request->secondArgument = secondArgument;
    request->thirdArgument = thirdArgument;
    request->hasThirdArgument = 1;
    CRITICAL_SECTION* section = reinterpret_cast<CRITICAL_SECTION*>(lookupCriticalSection);
    EnterCriticalSection(section);
    pendingLookups->InsertAfter(reinterpret_cast<unsigned int>(request), pendingLookups->tailOffset);
    LeaveCriticalSection(section);
    ReleaseSemaphore(lookupSemaphore, 1, nullptr);
    return 0;
}

int CSockShell::QueueLookupWithoutThirdArgument(unsigned int firstArgument, unsigned int secondArgument)
{
    LookupRequest* request = static_cast<LookupRequest*>(GetMemoryPool()->Allocate(sizeof(*request)));
    request->firstArgument = firstArgument;
    request->secondArgument = secondArgument;
    request->hasThirdArgument = 0;
    CRITICAL_SECTION* section = reinterpret_cast<CRITICAL_SECTION*>(lookupCriticalSection);
    EnterCriticalSection(section);
    pendingLookups->InsertAfter(reinterpret_cast<unsigned int>(request), pendingLookups->tailOffset);
    LeaveCriticalSection(section);
    ReleaseSemaphore(lookupSemaphore, 1, nullptr);
    return 0;
}

const char* InitializeSockets(unsigned int capacity)
{
    const int error = WSAStartup(MAKEWORD(2, 0), reinterpret_cast<LPWSADATA>(&g_winsockData));
    if (error != 0)
    {
        return GetSocketErrorMessage(error, 0);
    }

    g_socketOperationPool = new FSPtrPool;
    g_socketOperationPool->SetBlockGeometry(kSocketOperationSize, kSocketOperationsPerBlock);
    new CSockShell(capacity);
    return nullptr;
}

void ShutdownSockets()
{
    WSACleanup();
    delete g_socketCallbackShell;
    delete g_socketOperationPool;
}

void PollGlobalSocketShellEvents()
{
    g_socketCallbackShell->PollEvents();
}

const char* CNetShell::GetClassName()
{
    return g_netShellClassName;
}

void* CNetShell::CastTo(const char* className)
{
    if (className == g_netShellClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

CNetShell::CNetShell(unsigned int capacity)
    : callbackCapacity(capacity), lastAllocatedCallbackIndex(0)
{
    callbackEntries = static_cast<NetCallbackEntry*>(
        GetMemoryPool()->Allocate(callbackCapacity * sizeof(NetCallbackEntry)));
    for (unsigned int index = 0; index < callbackCapacity; ++index)
    {
        callbackEntries[index].active = false;
    }
    g_socketCallbackShell = this;
    defaultCallbackIndex = NoDefaultCallback;
}

CNetShell::~CNetShell()
{
    g_socketCallbackShell = nullptr;
    GetMemoryPool()->Free(callbackEntries);
}

unsigned int CNetShell::RegisterCallbackObject(CNetCallback* callback, void* event)
{
    const unsigned int previousIndex = lastAllocatedCallbackIndex;
    unsigned int index = previousIndex;
    do
    {
        ++index;
        if (index >= callbackCapacity)
            index = 0;
    } while (index != previousIndex && callbackEntries[index].active != CallbackUnused);

    NetCallbackEntry& entry = callbackEntries[index];
    if (entry.active != CallbackUnused)
        return kInvalidCallbackIndex;

    entry.active = CallbackObject;
    entry.target.object = callback;
    entry.event = event;
    lastAllocatedCallbackIndex = index;
    return index;
}

unsigned int CNetShell::RegisterCallbackFunction(unsigned int (__cdecl *callback)(unsigned int), void* event)
{
    unsigned int index = lastAllocatedCallbackIndex;
    do
    {
        ++index;
        if (index >= callbackCapacity)
            index = 0;
    } while (index != lastAllocatedCallbackIndex && callbackEntries[index].active != CallbackUnused);

    NetCallbackEntry& entry = callbackEntries[index];
    if (entry.active != CallbackUnused)
        return kInvalidCallbackIndex;

    entry.active = CallbackFunction;
    entry.target.SetFunction(callback);
    entry.event = event;
    lastAllocatedCallbackIndex = index;
    return index;
}

void CNetShell::UnregisterCallback(unsigned int callbackIndex)
{
    if (callbackIndex < callbackCapacity && callbackEntries[callbackIndex].active != CallbackUnused)
        callbackEntries[callbackIndex].active = CallbackUnused;
}

unsigned int CNetShell::InvokeCallback(unsigned int callbackIndex, unsigned int argument)
{
    if (callbackIndex >= callbackCapacity)
        return kInvalidCallbackIndex;

    const NetCallbackEntry& entry = callbackEntries[callbackIndex];
    if (entry.active == CallbackObject)
        return entry.target.object->OnNetworkEvent(reinterpret_cast<void*>(argument));
    if (entry.active == CallbackFunction)
        return entry.target.GetFunction()(argument);
    return kInvalidCallbackIndex;
}

void CNetShell::SetDefaultCallbackObject(CNetCallback* callbackObject, void* event)
{
    if (defaultCallbackIndex < callbackCapacity)
        UnregisterCallback(defaultCallbackIndex);
    defaultCallbackIndex = RegisterCallbackObject(callbackObject, event);
}

void CNetShell::SetDefaultCallbackFunction(unsigned int (__cdecl *callback)(unsigned int), void* event)
{
    if (defaultCallbackIndex < callbackCapacity)
        UnregisterCallback(defaultCallbackIndex);
    defaultCallbackIndex = RegisterCallbackFunction(callback, event);
}

unsigned int CNetShell::InvokeDefaultCallback(unsigned int argument)
{
    return InvokeCallback(defaultCallbackIndex, argument);
}

unsigned int ReadSocketShellSettingsByte()
{
    return static_cast<CSockShell*>(g_socketCallbackShell)->localAddressCount;
}
