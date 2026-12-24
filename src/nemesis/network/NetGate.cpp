#include "network/NetGate.h"

#include "base/IntrusiveList.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetShell.h"

namespace
{
enum
{
    kNoCallback = 0,
    kObjectCallback = 1,
    kFunctionCallback = 2,
    kStreamTransport = 2,
    kPendingOperationLinkOffset = 40,
    kIpxDatagramProtocol = 1000,
    kIpxStreamProtocol = 1256
};

enum
{
    kSpxStreamProtocol = 1256
};

OffsetLinkedList* CreatePendingOperationList()
{
    return new OffsetLinkedList(nullptr, reinterpret_cast<unsigned char*>(kPendingOperationLinkOffset));
}

enum SocketGateEventFlags
{
    SocketGateAllowPendingConnect = 0x10,
    SocketGateOverlappedReceive = 0x40,
    SocketGateOverlappedSend = 0x80
};

const sockaddr* GetNativeSocketAddress(const CNetAddr* address)
{
    return reinterpret_cast<const sockaddr*>(&address->addressFamily);
}

sockaddr* GetNativeSocketAddressOrNull(CNetAddr* address)
{
    return address ? reinterpret_cast<sockaddr*>(&address->addressFamily) : nullptr;
}

LPWSAOVERLAPPED GetSocketOverlapped(SocketOperation* operation)
{
    return reinterpret_cast<LPWSAOVERLAPPED>(operation);
}

sockaddr* GetSocketReceiveAddress(CNetAddr* source)
{
    return source ? GetNativeSocketAddressOrNull(source) :
        reinterpret_cast<sockaddr*>(g_socketSourceAddressScratch);
}

enum class SocketCompletionType : unsigned int
{
    First = 0x0d000001,
    Second = 0x0d000002
};

struct SocketOperationEvent
{
    CSockGate* sender;
    unsigned int type;
    char* operationValue;
    unsigned int operationLink;
    CNetAddr* bufferHandle;
    const char* errorMessage;
    unsigned int transferredBytes;
    unsigned int context;
};

const unsigned int SocketOperationAborted = 0x0d000006;

SocketOperation* FirstOperation(const OffsetLinkedList* operations)
{
    return reinterpret_cast<SocketOperation*>(operations->headOffset);
}

void NotifyOperationAborted(const SocketOperation* operation, unsigned int callbackIndex)
{
    SocketOperationEvent event;
    event.sender = operation->owner;
    event.type = SocketOperationAborted;
    event.operationValue = operation->operationValue;
    event.operationLink = operation->operationLink;
    event.bufferHandle = operation->bufferHandle;
    event.errorMessage = GetSocketErrorMessage(WSA_OPERATION_ABORTED, 0);
    event.transferredBytes = 0;
    event.context = operation->context;
    g_socketCallbackShell->InvokeCallback(callbackIndex, reinterpret_cast<unsigned int>(&event));
}

void __stdcall CompleteSocketSend(
    DWORD error, DWORD transferredBytes, LPWSAOVERLAPPED operation, DWORD flags)
{
    DispatchSocketCompletionWithSecondEventCode(error, transferredBytes, operation, flags);
}

void __stdcall CompleteSocketReceive(
    DWORD error, DWORD transferredBytes, LPWSAOVERLAPPED operation, DWORD flags)
{
    DispatchSocketCompletionWithFirstEventCode(error, transferredBytes, operation, flags);
}

// Returns nullptr when the address family is not supported.
CNetAddr* CreateAddressFrom(const sockaddr& socketAddress)
{
    CNetAddr* address;
    switch (socketAddress.sa_family)
    {
    case AF_INET:
        address = new CTCPAddr();
        break;
    case AF_IPX:
        address = new CIPXAddr();
        break;
    default:
        return nullptr;
    }

    address->SetAddress(&socketAddress);
    return address;
}
}

const char* CSockGate::GetClassName()
{
    return kSockGateClassToken;
}

void* CSockGate::CastTo(const char* className)
{
    if (className == kSockGateClassToken)
        return this;
    return CNetGate::CastTo(className);
}

CSockGate::CSockGate(unsigned char transport, int addressFamily)
    : CNetGate(transport)
{
    pendingOperations = CreatePendingOperationList();

    int socketType;
    int protocol;
    if (transport == kStreamTransport)
    {
        socketType = SOCK_STREAM;
        protocol = addressFamily == AF_INET ? IPPROTO_TCP : kSpxStreamProtocol;
    }
    else
    {
        socketType = SOCK_DGRAM;
        protocol = addressFamily == AF_INET ? IPPROTO_UDP : kIpxDatagramProtocol;
    }

    socket = WSASocketA(addressFamily, socketType, protocol, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (socket == INVALID_SOCKET)
        return;

    const int enabled = 1;
    const char* optionValue = reinterpret_cast<const char*>(&enabled);
    setsockopt(socket, SOL_SOCKET, SO_BROADCAST, optionValue, sizeof(enabled));
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, optionValue, sizeof(enabled));
    setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, optionValue, sizeof(enabled));

    networkEvent = WSACreateEvent();
    callbackIndex = g_socketCallbackShell->RegisterCallbackObject(this, networkEvent);
    pendingEventState = 0;
}

CSockGate::CSockGate(unsigned char transport, unsigned int socketHandle, unsigned int eventFlags)
    : CNetGate(transport)
{
    eventMask = eventFlags;
    socket = socketHandle;
    networkEvent = WSACreateEvent();
    callbackIndex = g_socketCallbackShell->RegisterCallbackObject(this, networkEvent);

    const long selectedEvents = eventMask & (FD_READ | FD_WRITE | FD_ACCEPT | FD_CONNECT | FD_CLOSE);
    if (WSAEventSelect(socket, networkEvent, selectedEvents) == SOCKET_ERROR)
        GetSocketErrorMessage(WSAGetLastError(), 0);

    pendingEventState = 0;
    pendingOperations = CreatePendingOperationList();
}

unsigned int CSockGate::OnNetworkEvent(void* event)
{
    return CNetGate::OnNetworkEvent(event);
}

const char* CSockGate::Bind(const CNetAddr* address)
{
    const sockaddr* socketAddress = reinterpret_cast<const sockaddr*>(&address->addressFamily);
    if (bind(socket, socketAddress, sizeof(sockaddr)) == SOCKET_ERROR)
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    return nullptr;
}

const char* CSockGate::Listen()
{
    const int result = listen(socket, SOMAXCONN);
    if (result == SOCKET_ERROR)
        return GetSocketErrorMessage(result, 0);
    return nullptr;
}

const char* CSockGate::Accept(CNetGate** connection)
{
    const SOCKET acceptedSocket = WSAAccept(socket, nullptr, nullptr, nullptr, 0);
    if (acceptedSocket == INVALID_SOCKET)
    {
        *connection = nullptr;
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }

    CSockGate* acceptedConnection = new CSockGate(transport, acceptedSocket, eventMask);
    *connection = acceptedConnection;
    acceptedConnection->callbackKind = callbackKind;
    acceptedConnection->callbackReserved = callbackReserved;
    acceptedConnection->callbackTarget = callbackTarget;
    acceptedConnection->callbackValue = callbackValue;
    return nullptr;
}

const char* CSockGate::Connect(CNetAddr* destination)
{
    const int status = ::connect(socket, GetNativeSocketAddress(destination), sizeof(sockaddr));
    if (eventMask & SocketGateAllowPendingConnect)
    {
        if (status == SOCKET_ERROR)
        {
            const int error = WSAGetLastError();
            if (error != WSAEWOULDBLOCK)
            {
                return GetSocketErrorMessage(error, 0);
            }
        }
        return nullptr;
    }
    return status == SOCKET_ERROR ? GetSocketErrorMessage(WSAGetLastError(), 0) : nullptr;
}

// Compiler gap: not proven equal to the original (different: 223 of 237 trials agree. First difference: call #2 to WSASendTo: stack argument 9 is 0x4248c0 in the original, rebuilt data e98b477e9e in the rebuilt). The game runs the original machine code for this function.
const char* CSockGate::Send(
    void* data, int length, unsigned long* bytesSent, CNetAddr* destination, unsigned int bufferHandle)
{
    const sockaddr* address = GetNativeSocketAddressOrNull(destination);
    const int addressLength = destination ? sizeof(sockaddr) : 0;
    if (!(eventMask & SocketGateOverlappedSend))
    {
        const int sent = sendto(socket, static_cast<const char*>(data), length, MSG_DONTROUTE,
            address, addressLength);
        if (sent == SOCKET_ERROR)
        {
            *bytesSent = 0;
            return GetSocketErrorMessage(WSAGetLastError(), 0);
        }
        *bytesSent = sent;
        return nullptr;
    }

    SocketOperation* operation = static_cast<SocketOperation*>(g_socketOperationPool->Allocate(-1));
    operation->operationValue = static_cast<char*>(data);
    operation->operationLink = length;
    operation->owner = this;
    operation->bufferHandle = destination;
    operation->context = bufferHandle;
    operation->completionContext = operation;
    const unsigned int operationHandle = reinterpret_cast<unsigned int>(operation);
    pendingOperations->InsertAfter(operationHandle, pendingOperations->tailOffset);

    const int status = WSASendTo(socket, reinterpret_cast<LPWSABUF>(&operation->operationLink), 1, bytesSent, MSG_DONTROUTE,
        address, addressLength, GetSocketOverlapped(operation), CompleteSocketSend);
    if (status == SOCKET_ERROR)
    {
        const int error = WSAGetLastError();
        if (error != WSA_IO_PENDING)
        {
            const unsigned int previous = pendingOperations->GetPreviousNode(operationHandle);
            pendingOperations->RemoveAfter(previous);
            g_socketOperationPool->Free(operation);
            return GetSocketErrorMessage(error, 0);
        }
    }
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 253 of 269 trials agree. First difference: call #2 to WSARecvFrom: stack argument 9 is 0x424960 in the original, rebuilt data e92b487e9e in the rebui). The game runs the original machine code for this function.
const char* CSockGate::Receive(
    void* buffer, int length, unsigned long* bytesReceived, CNetAddr* source, unsigned int bufferHandle)
{
    sockaddr* sourceAddress = GetSocketReceiveAddress(source);
    if (!(eventMask & SocketGateOverlappedReceive))
    {
        const int received = recvfrom(socket, static_cast<char*>(buffer), length, 0,
            sourceAddress, &g_socketSourceAddressLength);
        if (received == SOCKET_ERROR)
        {
            *bytesReceived = 0;
            return GetSocketErrorMessage(WSAGetLastError(), 0);
        }
        *bytesReceived = received;
        return received ? nullptr : g_socketErrorNotConnected;
    }

    SocketOperation* operation = static_cast<SocketOperation*>(g_socketOperationPool->Allocate(-1));
    operation->operationValue = static_cast<char*>(buffer);
    operation->operationLink = length;
    operation->owner = this;
    operation->bufferHandle = source;
    operation->context = bufferHandle;
    operation->completionContext = operation;
    const unsigned int operationHandle = reinterpret_cast<unsigned int>(operation);
    pendingOperations->InsertAfter(operationHandle, pendingOperations->tailOffset);

    const int status = WSARecvFrom(socket, reinterpret_cast<LPWSABUF>(&operation->operationLink), 1, bytesReceived, &g_socketReceiveFlags,
        sourceAddress, &g_socketSourceAddressLength, GetSocketOverlapped(operation),
        CompleteSocketReceive);
    if (status == SOCKET_ERROR)
    {
        const int error = WSAGetLastError();
        if (error != WSA_IO_PENDING)
        {
            const unsigned int previous = pendingOperations->GetPreviousNode(operationHandle);
            pendingOperations->RemoveAfter(previous);
            g_socketOperationPool->Free(operation);
            return GetSocketErrorMessage(error, 0);
        }
    }
    return nullptr;
}

const char* CSockGate::GetAvailableBytes(unsigned long* availableBytes)
{
    if (ioctlsocket(socket, FIONREAD, availableBytes) == SOCKET_ERROR)
    {
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }
    return nullptr;
}

const char* CSockGate::GetPeerAddress(CNetAddr** address)
{
    sockaddr peerAddress;
    int addressLength = sizeof(peerAddress);
    if (getpeername(socket, &peerAddress, &addressLength) == SOCKET_ERROR)
    {
        *address = nullptr;
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }

    *address = CreateAddressFrom(peerAddress);
    return nullptr;
}

const char* CSockGate::GetLocalAddress(CNetAddr** address)
{
    sockaddr localAddress;
    int addressLength = sizeof(localAddress);
    if (getsockname(socket, &localAddress, &addressLength) == SOCKET_ERROR)
    {
        *address = nullptr;
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }

    *address = CreateAddressFrom(localAddress);
    return nullptr;
}

const char* CSockGate::SetEventMask(unsigned int requestedEvents)
{
    const unsigned int supportedEvents = FD_READ | FD_WRITE | FD_ACCEPT | FD_CONNECT | FD_CLOSE;

    eventMask = requestedEvents;
    if (WSAEventSelect(socket, networkEvent, requestedEvents & supportedEvents) == SOCKET_ERROR)
    {
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }
    return nullptr;
}

int CSockGate::SetCallbackObject(CNetCallback* callback, unsigned int value)
{
    return CNetGate::SetCallbackObject(callback, value);
}

int CSockGate::SetCallbackFunction(int (__cdecl *callback)(int), unsigned int value)
{
    return CNetGate::SetCallbackFunction(callback, value);
}

void CSockGate::Close()
{
    while (pendingOperations->headOffset != 0)
    {
        SocketOperation* operation = FirstOperation(pendingOperations);
        pendingOperations->RemoveAfter(0);
        NotifyOperationAborted(operation, callbackIndex);
        operation->owner = nullptr;
    }

    CSockShell* shell = static_cast<CSockShell*>(g_socketCallbackShell);
    SocketListEntry* entry = static_cast<SocketListEntry*>(GetMemoryPool()->Allocate(sizeof(SocketListEntry)));
    entry->socket = this;
    pendingEventState = 0;

    OffsetLinkedList* observedSockets = shell->observedSockets;
    observedSockets->InsertAfter(reinterpret_cast<unsigned int>(entry), observedSockets->tailOffset);
    g_socketCallbackShell->UnregisterCallback(callbackIndex);

    closesocket(socket);
    WSACloseEvent(networkEvent);
}

const char* CTCPGate::GetClassName()
{
    return kTCPGateClassToken;
}

void* CTCPGate::CastTo(const char* className)
{
    if (className == kTCPGateClassToken || className == kSockGateClassToken)
    {
        return this;
    }
    return CNetGate::CastTo(className);
}

CTCPGate::CTCPGate(int transport) : CSockGate(static_cast<unsigned char>(transport), AF_INET)
{
}

const char* CTCPGate::Accept(CNetGate** connection)
{
    SOCKET acceptedSocket = WSAAccept(socket, nullptr, nullptr, nullptr, 0);
    if (acceptedSocket == INVALID_SOCKET)
    {
        *connection = nullptr;
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }

    CTCPGate* accepted = new CTCPGate(transport, acceptedSocket, eventMask);
    *connection = accepted;

    accepted->callbackKind = callbackKind;
    accepted->callbackReserved = callbackReserved;
    accepted->callbackTarget = callbackTarget;
    accepted->callbackValue = callbackValue;
    return nullptr;
}

const char* CNetGate::GetClassName()
{
    return g_netGateClassName;
}

__declspec(noinline) void* CNetGate::CastTo(const char* className)
{
    if (className == g_netGateClassName)
        return this;
    if (className == g_netCallbackClassName)
        return static_cast<CNetCallback*>(this);
    return CObject::CastTo(className);
}

CNetGate::CNetGate(unsigned char transport)
    : transport(transport), eventMask(0), callbackKind(kNoCallback), callbackIndex(~0u)
{
}

CNetGate::~CNetGate()
{
}

const char* CNetGate::SetEventMask(unsigned int mask)
{
    eventMask = mask;
    return nullptr;
}

int CNetGate::SetCallbackObject(CNetCallback* callback, unsigned int value)
{
    callbackTarget.gateCallbackObject = callback;
    callbackKind = kObjectCallback;
    callbackValue = value;
    return 0;
}

int CNetGate::SetCallbackFunction(int (__cdecl *callback)(int), unsigned int value)
{
    callbackTarget.gateCallbackFunction = callback;
    callbackKind = kFunctionCallback;
    callbackValue = value;
    return 0;
}

__declspec(noinline) unsigned int CNetGate::OnNetworkEvent(void* event)
{
    DispatchNetworkEvent(reinterpret_cast<int>(event));
    return 0;
}

int CNetGate::DispatchNetworkEvent(int event)
{
    switch (callbackKind)
    {
    case kObjectCallback:
        return callbackTarget.gateCallbackObject->OnNetworkEvent(reinterpret_cast<void*>(event));
    case kFunctionCallback:
        return callbackTarget.gateCallbackFunction(event);
    default:
        return -1;
    }
}

void CNetGate::Close()
{
    delete this;
}

void OffsetLinkedList::Clear()
{
    if (headOffset && onRemove)
    {
        do
        {
            unsigned int nodeOffset = headOffset;
            headOffset = NextLink(nodeOffset);
            onRemove(nodeOffset, removeContext);
        } while (headOffset);
    }
    tailOffset = 0;
    headOffset = 0;
    count = 0;
}
