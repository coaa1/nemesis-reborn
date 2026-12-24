#pragma once
#include "base/IntrusiveList.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"

class CNetCallback;
class CNetShell;
class CSockGate;
class FSPtrPool;
class LockedPtrPool;
struct NetCallbackEntry;
class OffsetLinkedList;

#pragma pack(push, 2)
class CNetShell : virtual public CObject
{
public:
    virtual ~CNetShell();
    virtual unsigned int RegisterCallbackFunction(unsigned int (__cdecl *callback)(unsigned int), void* event);
    virtual unsigned int RegisterCallbackObject(CNetCallback* callback, void* event);
    virtual void UnregisterCallback(unsigned int callbackIndex);
    virtual unsigned int InvokeCallback(unsigned int callbackIndex, unsigned int argument);
    virtual void PollEvents() = 0;
    virtual const char* ResolveAddressToName(const void* address, char* name, unsigned int count) = 0;
    virtual const char* ResolveHostName(void* result, const char* name) = 0;
    virtual int QueueLookupWithThirdArgument(unsigned int firstArgument, unsigned int secondArgument, unsigned int thirdArgument) = 0;
    virtual int QueueLookupWithoutThirdArgument(unsigned int firstArgument, unsigned int secondArgument) = 0;
    virtual void SetDefaultCallbackFunction(unsigned int (__cdecl *callback)(unsigned int), void* event);
    virtual void SetDefaultCallbackObject(CNetCallback* callbackObject, void* event);
    virtual unsigned int InvokeDefaultCallback(unsigned int argument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CNetShell(unsigned int capacity);

    NetCallbackEntry* callbackEntries;
    unsigned int callbackCapacity;
    unsigned int lastAllocatedCallbackIndex;
    unsigned int defaultCallbackIndex;
};

class CSockShell : public CNetShell, virtual public CObject
{
public:
    virtual ~CSockShell();
    virtual unsigned int RegisterCallbackFunction(unsigned int (__cdecl *callback)(unsigned int), void* event);
    virtual unsigned int RegisterCallbackObject(CNetCallback* callback, void* event);
    virtual void UnregisterCallback(unsigned int callbackIndex);
    virtual void PollEvents();
    virtual const char* ResolveAddressToName(const void* address, char* name, unsigned int count);
    virtual const char* ResolveHostName(void* result, const char* name);
    virtual int QueueLookupWithThirdArgument(unsigned int firstArgument, unsigned int secondArgument, unsigned int thirdArgument);
    virtual int QueueLookupWithoutThirdArgument(unsigned int firstArgument, unsigned int secondArgument);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CSockShell(unsigned int capacity);

    void** socketEvents;
    unsigned int* socketCallbackIndices;
    unsigned int socketEventCount;
    char localHostname[256];
    unsigned int* localAddresses;
    unsigned char localAddressCount;
    void* lastHostEntry;
    OffsetLinkedList* pendingLookups;
    OffsetLinkedList* completedLookups;
    unsigned char lookupCriticalSection[24];
    void* lookupReadyEvent;
    void* lookupSemaphore;
    unsigned long lookupThreadId;
    OffsetLinkedList* observedSockets;
};

// Linked entry owning a socket gate.
struct SocketListEntry
{

    SocketListEntry* next;
    CSockGate* socket;
};

// Linked resolver request and its eventual result.
struct LookupWorkItem
{

    LookupWorkItem* next;
    void* firstArgument;
    char* secondArgument;
    const char* result;
    unsigned int hasThirdArgument;
};

// Callback payload for socket events and completed hostname lookups.
struct SocketNotification
{

    CSockGate* socket;
    unsigned int type;
    void* lookupArgument;
    unsigned int retainedValue;
    unsigned int dataLength;
    const char* error;
    char* lookupResult;
    unsigned int context;
};

// Linked request or completion record for the hostname lookup worker.
struct LookupRequest
{

    LookupRequest* next;
    unsigned int firstArgument;
    unsigned int secondArgument;
    unsigned int thirdArgument;
    unsigned int hasThirdArgument;
};

// Linked socket observation record.
struct ObservedSocket
{

    ObservedSocket* next;
    CSockGate* socket;
};
#pragma pack(pop)

const char* GetSocketErrorMessage(int errorCode, int categorizeError);
const char* CategorizeSocketError(const char* error);
void __stdcall DispatchSocketCompletionWithSecondEventCode(unsigned int error, unsigned int transferredBytes, void* operation, unsigned int flags);
void __stdcall DispatchSocketCompletionWithFirstEventCode(unsigned int error, unsigned int transferredBytes, void* operation, unsigned int flags);
void FreeLookupQueueItem(unsigned int item, unsigned int context);
void DestroySocketListEntry(unsigned int entry, unsigned int context);
unsigned long __stdcall SocketLookupThreadProc(void* parameter);
const char* InitializeSockets(unsigned int context);
void ShutdownSockets();
void PollGlobalSocketShellEvents();
unsigned int ReadSocketShellSettingsByte();

extern const char* g_socketErrorAccessDenied;
extern const char* g_socketErrorAddressInUse;
extern const char* g_socketErrorAddressNotAvailable;
extern const char* g_socketErrorAddressFamilyNotSupported;
extern const char* g_socketErrorAlreadyInProgress;
extern const char* g_socketErrorConnectionAborted;
extern const char* g_socketErrorConnectionRefused;
extern const char* g_socketErrorConnectionReset;
extern const char* g_socketErrorDestinationAddressRequired;
extern const char* g_socketErrorBadAddress;
extern const char* g_socketErrorHostDown;
extern const char* g_socketErrorHostUnreachable;
extern const char* g_socketErrorInProgress;
extern const char* g_socketErrorInterrupted;
extern const char* g_socketErrorInvalidArgument;
extern const char* g_socketErrorAlreadyConnected;
extern const char* g_socketErrorTooManyOpenSockets;
extern const char* g_socketErrorMessageTooLong;
extern const char* g_socketErrorNetworkDown;
extern const char* g_socketErrorNetworkReset;
extern const char* g_socketErrorNetworkUnreachable;
extern const char* g_socketErrorNoBufferSpace;
extern const char* g_socketErrorBadProtocolOption;
extern const char* g_socketErrorNotConnected;
extern const char* g_socketErrorNotSocket;
extern const char* g_socketErrorOperationNotSupported;
extern const char* g_socketErrorProtocolFamilyNotSupported;
extern const char* g_socketErrorProcessLimit;
extern const char* g_socketErrorProtocolNotSupported;
extern const char* g_socketErrorWrongProtocolType;
extern const char* g_socketErrorShutdown;
extern const char* g_socketErrorSocketTypeNotSupported;
extern const char* g_socketErrorTimedOut;
extern const char* g_socketErrorTypeNotFound;
extern const char* g_socketErrorWouldBlock;
extern const char* g_socketErrorHostNotFound;
extern const char* g_socketErrorInvalidHandle;
extern const char* g_socketErrorInvalidParameter;
extern const char* const kSocketErrorCategoryMemberEarlier;
extern const char* const kSocketErrorCategoryMemberLater;
extern const char* g_socketErrorIoIncomplete;
extern const char* g_socketErrorIoPending;
extern const char* g_socketErrorNotEnoughMemory;
extern const char* g_socketErrorVersionOrInitialization;
extern const char* g_socketErrorNoData;
extern const char* g_socketErrorNoRecovery;
extern const char* g_socketErrorSystemCallFailure;
extern const char* g_socketErrorSystemNotReady;
extern const char* g_socketErrorTryAgain;
extern const char* g_socketErrorGracefulDisconnect;
extern const char* g_socketErrorOperationAborted;
extern const char* const kSocketErrorThreeMemberCategory;
extern const char* const kSockShellClassToken;
extern const char* g_netShellClassName;
extern LockedPtrPool g_lazyPointerPool;
extern int g_winsockData;
extern FSPtrPool* g_socketOperationPool;
extern CNetShell* g_socketCallbackShell;
