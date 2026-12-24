#include "network/GameLocator.h"

#include "base/Memory.h"
#include "game/Gate.h"
#include "network/GameShell.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"
#include "network/TcpNetworkSession.h"
#include "ui/SelectionController.h"

#include "stl/algorithm.h"

namespace
{
enum LocatorOperation
{
    LocatorIdle = 0,
    LocatorDiscovering = 1,
    LocatorJoining = 2,
    LocatorConnecting = 3
};

enum LocatorNotification
{
    DiscoveryFinished = 2,
    JoinFailed = 3,
    JoinSucceeded = 4
};

const unsigned int DiscoveryTimeoutCategory = 0x10101;
const unsigned short NoSelectedGame = 0xffff;
const unsigned short InitialGameCapacity = 32;
const unsigned int DefaultDiscoveryTimeout = 5000;
const unsigned int DiscoveryEventMask = 0x23;
const unsigned int JoinEventMask = 0xf0;
const unsigned int RequestPacketKind = 9;

#pragma pack(push, 1)
struct DiscoveryTimeoutEvent
{
    unsigned short kind;
    int (*callback)(void*);
    unsigned short secondTag;
    int secondArgument;
    unsigned int category;
    CNGameLocator* locator;
    unsigned int argument;
    unsigned int startTime;
    unsigned int deadline;
    unsigned int secondaryKey;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct LocatorNetworkNotification
{
    CNetGate* sender;
    unsigned int code;
};
#pragma pack(pop)

void ReleaseDiscoveryRequest(CNGameLocator& locator)
{
    if (!locator.requestPacket)
        return;

    GetMemoryPool()->Free(locator.requestPacket);
    locator.requestPacket = nullptr;
    locator.discoverySendsRemaining = 0;
    delete locator.discoveryAddress;
    locator.discoveryAddress = nullptr;
}

void CopyAdvertisement(DiscoveredLobbyGame& destination, const DiscoveredLobbyGame& source)
{
    stl::copy(source.name, source.name + sizeof(source.name), destination.name);
    destination.identifier = source.identifier;
    stl::copy(source.advertisementFlags, source.advertisementFlags + sizeof(source.advertisementFlags),
        destination.advertisementFlags);
    destination.settingsChecksum = source.settingsChecksum;
    stl::copy(source.settingsData, source.settingsData + sizeof(source.settingsData), destination.settingsData);
    destination.currentPlayers = source.currentPlayers;
    destination.maximumPlayers = source.maximumPlayers;
    stl::copy(source.additionalData, source.additionalData + sizeof(source.additionalData), destination.additionalData);
}

enum LobbyPacketKind
{
    GameAdvertisementPacket = 8,
    JoinAcceptedPacket = 9
};

enum GateEventType
{
    GateReceiveCompleted = 0x0d000001,
    GateSendCompleted = 0x0d000002,
    GateConnected = 0x0d000004,
    GateConnectionFailed = 0x0d000005,
    GateConnectionClosed = 0x0d000006,
    GateReadReady = 0x0d000009,
    GateWriteReady = 0x0d00000a
};

const int kPacketHeaderSize = sizeof(LobbyPacket) - sizeof(LobbyPacket::payload);
const unsigned int kDatagramGate = 1;
const unsigned int kReadEventMask = 1;

void ReceiveAdvertisement(CNGameLocator& locator)
{
    LobbyPacket* packet = static_cast<LobbyPacket*>(GetMemoryPool()->Allocate(sizeof(LobbyPacket)));
    CNetAddr* source = locator.CreateAddress();
    unsigned long receivedBytes = 0;
    locator.discoveryGate->Receive(packet, sizeof(LobbyPacket), &receivedBytes, source, 0);

    // The discovered game keeps the address, so it is only released when the packet is rejected.
    if (receivedBytes == sizeof(LobbyPacket) && packet->kind == GameAdvertisementPacket)
        locator.AddOrUpdateDiscoveredGame(packet->payload, source, true);
    else
        delete source;

    GetMemoryPool()->Free(packet);
}

void SendDiscoveryRequest(CNGameLocator& locator)
{
    if (locator.discoverySendsRemaining > 0)
    {
        unsigned long sentBytes;
        locator.discoveryGate->Send(
            locator.requestPacket, sizeof(LobbyPacket), &sentBytes, locator.discoveryAddress, 0);
        --locator.discoverySendsRemaining;
        return;
    }

    GetMemoryPool()->Free(locator.requestPacket);
    locator.requestPacket = nullptr;
    delete locator.discoveryAddress;
    locator.discoveryAddress = nullptr;
}

void EnterJoinedGame(CNGameLocator& locator)
{
    locator.assignedPeerIndex = locator.requestPacket->peerIndex;

    CNetGate* datagramGate = locator.CreateGate(kDatagramGate);
    CNetAddr* localAddress = locator.CreateAddress();
    localAddress->SetPort(g_gameDiscoveryPort);
    datagramGate->Bind(localAddress);
    delete localAddress;

    // An advertisement starts with the session description that the shell copies.
    const DiscoveredLobbyGame& game = locator.entries[locator.selectedGameIndex];
    CNGameShell* shell = new CNGameShell(locator.gameShellOwner, locator.joinShell, datagramGate, game.address,
        locator.assignedPeerIndex, reinterpret_cast<const ShellSessionData*>(&game));

    // The shell owns the connection now; cancelling must not close it.
    locator.joinShell = nullptr;
    locator.CancelJoinGame();
    locator.notificationCallback(&locator, JoinSucceeded, shell, 0);
}

enum TcpLocatorOperation
{
    TcpLocatorIdle = 0,
    TcpLocatorDiscovering = 1,
    TcpLocatorConnecting = 2,
    TcpLocatorJoining = 3
};

enum
{
    LocatorGameDiscovered = 2,
    LocatorJoinFailed = 3,
    LocatorJoinSucceeded = 4
};

const unsigned short kNoSelectedGame = 0xffff;
const unsigned int kDiscoveryTimeoutCategory = 0x10101;
const unsigned short kEntryCapacityIncrement = 8;

void StopLocatorDiscoveryDuringDestruction(CNGameLocator& locator)
{
    if (locator.operationState != TcpLocatorDiscovering)
        return;

    locator.operationState = TcpLocatorIdle;
    g_keyboardInput->eventSink->ClearMatchingArgumentsInCategory(
        reinterpret_cast<int>(HandleGameDiscoveryTimeout), kDiscoveryTimeoutCategory);
    if (!locator.requestPacket)
        return;

    GetMemoryPool()->Free(locator.requestPacket);
    locator.requestPacket = nullptr;
    locator.discoverySendsRemaining = 0;
    delete locator.discoveryAddress;
    locator.discoveryAddress = nullptr;
}

void CancelLocatorJoinDuringDestruction(CNGameLocator& locator)
{
    if (locator.operationState != TcpLocatorJoining && locator.operationState != TcpLocatorConnecting)
        return;

    locator.operationState = TcpLocatorIdle;
    if (locator.joinShell)
    {
        locator.joinShell->Close();
        locator.joinShell = nullptr;
    }
    GetMemoryPool()->Free(locator.requestPacket);
    locator.requestPacket = nullptr;
    locator.selectedGameIndex = kNoSelectedGame;
}
}

CNGameLocator::~CNGameLocator()
{
    StopLocatorDiscoveryDuringDestruction(*this);
    CancelLocatorJoinDuringDestruction(*this);
    ClearDiscoveredGames();
    if (discoveryGate)
        discoveryGate->Close();
    GetMemoryPool()->Free(entries);
}

const char* CNGameLocator::GetClassName()
{
    return kGameLocatorClassNamePointer;
}

void* CNGameLocator::CastTo(const char* className)
{
    if (className == kGameLocatorClassNamePointer)
        return this;
    return CNetCallback::CastTo(className);
}

CNGameLocator::CNGameLocator(void (*callback)(CNGameLocator*, unsigned int, void*, unsigned int),
    void (__cdecl *shellCallback)(CNGameShell*, int, unsigned int, unsigned int))
    : discoveryAddress(nullptr), discoveredGameCount(0), entryCapacity(InitialGameCapacity),
      operationState(LocatorIdle), notificationCallback(callback), gameShellOwner(shellCallback),
      discoveryGate(nullptr), requestPacket(nullptr), discoverySendsRemaining(0)
{
    entries = static_cast<DiscoveredLobbyGame*>(
        GetMemoryPool()->Allocate(InitialGameCapacity * sizeof(DiscoveredLobbyGame)));
    for (unsigned short index = 0; index < InitialGameCapacity; ++index)
        entries[index].address = nullptr;
}

CTCPGameLocator::~CTCPGameLocator()
{
}

void CNGameLocator::ClearDiscoveredGames()
{
    ReleaseDiscoveryRequest(*this);
    for (unsigned short index = 0; index < discoveredGameCount; ++index)
    {
        delete entries[index].address;
        entries[index].address = nullptr;
    }
    discoveredGameCount = 0;
}

int HandleGameDiscoveryTimeout(void* event)
{
    const DiscoveryTimeoutEvent& timeout = *static_cast<const DiscoveryTimeoutEvent*>(event);
    CNGameLocator* locator = timeout.locator;
    if (timeout.category == DiscoveryTimeoutCategory)
    {
        locator->notificationCallback(locator, DiscoveryFinished,
            reinterpret_cast<void*>(static_cast<unsigned int>(locator->discoveredGameCount)), 0);
    }
    return 0;
}

const char* CNGameLocator::FindGames(const char* address, int timeout)
{
    if (operationState != LocatorIdle)
        return kSocketErrorInvalidOperationCategory;

    CNetAddr* destination = CreateAddress();
    ClearDiscoveredGames();

    if (address && *address)
    {
        sockaddr socketAddress;
        socketAddress.sa_family = destination->addressFamily;
        const char* error = ParseSocketAddress(&socketAddress, const_cast<char*>(address));
        if (error)
            return error;
        destination->SetAddress(&socketAddress);
    }
    else
    {
        destination->SetBroadcastAddress();
    }
    destination->SetPort(g_gameDiscoveryPort);

    requestPacket = static_cast<LobbyPacket*>(GetMemoryPool()->Allocate(sizeof(LobbyPacket)));
    requestPacket->kind = RequestPacketKind;
    discoverySendsRemaining = 3;
    discoveryAddress = destination;

    unsigned int duration;
    if (timeout < 0)
    {
        duration = 0u - static_cast<unsigned int>(timeout);
        reportDiscoveryAtTimeout = 0;
    }
    else
    {
        duration = timeout ? static_cast<unsigned int>(timeout) : DefaultDiscoveryTimeout;
        reportDiscoveryAtTimeout = 1;
    }

    DiscoveryTimeoutEvent timer = {};
    timer.category = DiscoveryTimeoutCategory;
    timer.locator = this;
    timer.startTime = g_keyboardInput->GetEventStamp();
    timer.deadline = timer.startTime + duration;
    timer.kind = 2;
    timer.callback = HandleGameDiscoveryTimeout;
    g_keyboardInput->eventSink->CopyAndEnqueueTaggedRecord(&timer);

    operationState = LocatorDiscovering;
    discoveryGate->SetEventMask(DiscoveryEventMask);
    unsigned long bytesSent;
    discoveryGate->Send(requestPacket, sizeof(LobbyPacket), &bytesSent, discoveryAddress, 0);
    --discoverySendsRemaining;
    return nullptr;
}

void CNGameLocator::StopFindingGames()
{
    if (operationState != LocatorDiscovering)
        return;

    operationState = LocatorIdle;
    g_keyboardInput->eventSink->ClearMatchingArgumentsInCategory(
        reinterpret_cast<int>(&HandleGameDiscoveryTimeout), DiscoveryTimeoutCategory);
    ReleaseDiscoveryRequest(*this);
}

const char* CNGameLocator::JoinGame(unsigned int gameIndex, const char* playerName, const char* password)
{
    if (operationState != LocatorIdle)
        return kSocketErrorInvalidOperationCategory;

    joinShell = CreateGate(2);
    joinShell->SetCallbackObject(this, 0);
    joinShell->SetEventMask(JoinEventMask);
    requestPacket = static_cast<LobbyPacket*>(GetMemoryPool()->Allocate(sizeof(LobbyPacket)));
    requestPacket->kind = RequestPacketKind;
    requestPacket->peerIndex = NoSelectedGame;
    if (password)
    {
        requestPacket->payloadSize = static_cast<unsigned short>(strlen(password) + 1);
        strcpy(requestPacket->payload, password);
    }
    else
    {
        requestPacket->payloadSize = 1;
        requestPacket->payload[0] = 0;
    }

    const unsigned short selectedIndex = static_cast<unsigned short>(gameIndex);
    entries[selectedIndex].address->SetPort(g_gameJoinPort);
    operationState = LocatorConnecting;
    const char* error = joinShell->Connect(entries[selectedIndex].address);
    if (error)
    {
        operationState = LocatorIdle;
        joinShell->Close();
        joinShell = nullptr;
    }
    selectedGameIndex = selectedIndex;
    return error;
}

void CNGameLocator::CancelJoinGame()
{
    if (operationState != LocatorJoining && operationState != LocatorConnecting)
        return;

    operationState = LocatorIdle;
    if (joinShell)
    {
        joinShell->Close();
        joinShell = nullptr;
    }
    GetMemoryPool()->Free(requestPacket);
    requestPacket = nullptr;
    selectedGameIndex = NoSelectedGame;
}

unsigned short CNGameLocator::AddOrUpdateDiscoveredGame(const void* gameInfo, CNetAddr* address, int notify)
{
    const DiscoveredLobbyGame& advertisement = *static_cast<const DiscoveredLobbyGame*>(gameInfo);
    unsigned short index = 0;
    for (; index < discoveredGameCount; ++index)
    {
        if (entries[index].identifier == advertisement.identifier)
            break;
    }

    if (index > entryCapacity)
    {
        entryCapacity = static_cast<unsigned short>(entryCapacity + kEntryCapacityIncrement);
        entries = static_cast<DiscoveredLobbyGame*>(
            GetMemoryPool()->Reallocate(entries, entryCapacity * sizeof(DiscoveredLobbyGame)));
    }

    if (index >= discoveredGameCount)
    {
        discoveredGameCount = static_cast<unsigned short>(index + 1);
        entries[index].address = address;
        assignedPeerIndex = kNoSelectedGame;
        if (notify && !reportDiscoveryAtTimeout)
        {
            notificationCallback(this, LocatorGameDiscovered,
                reinterpret_cast<void*>(static_cast<unsigned int>(discoveredGameCount)), 0);
            StopFindingGames();
        }
    }
    else if (notify && address)
    {
        delete address;
    }

    CopyAdvertisement(entries[index], advertisement);
    return index;
}

unsigned int CNGameLocator::OnNetworkEvent(void* event)
{
    const NetworkEvent& networkEvent = *static_cast<const NetworkEvent*>(event);
    if (networkEvent.sender == discoveryGate)
    {
        if (operationState != LocatorDiscovering)
            return 0;

        if (networkEvent.type == GateReadReady)
            ReceiveAdvertisement(*this);
        else if (networkEvent.type == GateWriteReady)
            SendDiscoveryRequest(*this);
        return 0;
    }

    if (operationState != LocatorConnecting)
        return 0;

    unsigned long transferredBytes;
    switch (networkEvent.type)
    {
    case GateConnected:
        joinShell->Send(requestPacket, requestPacket->payloadSize + kPacketHeaderSize, &transferredBytes, nullptr, 0);
        break;
    case GateSendCompleted:
        joinShell->Receive(requestPacket, kPacketHeaderSize, &transferredBytes, nullptr, 0);
        break;
    case GateReceiveCompleted:
        if (requestPacket->kind == JoinAcceptedPacket)
            EnterJoinedGame(*this);
        break;
    case GateConnectionFailed:
    case GateConnectionClosed:
        notificationCallback(this, JoinFailed, nullptr, 0);
        CancelJoinGame();
        break;
    }
    return 0;
}

const char* CTCPGameLocator::GetClassName()
{
    return kTcpGameLocatorClassNamePointer;
}

void* CTCPGameLocator::CastTo(const char* className)
{
    if (className == kTcpGameLocatorClassNamePointer)
        return this;
    return CNGameLocator::CastTo(className);
}

CTCPGameLocator::CTCPGameLocator(void (*callback)(CNGameLocator*, unsigned int, void*, unsigned int),
    void (__cdecl *shellCallback)(CNGameShell*, int, unsigned int, unsigned int))
    : CNGameLocator(callback, shellCallback)
{
    discoveryGate = new CTCPGate(kDatagramGate);
    discoveryGate->SetCallbackObject(this, 0);
    discoveryGate->SetEventMask(kReadEventMask);
}

CNetGate* CTCPGameLocator::CreateGate(unsigned int argument)
{
    return new CTCPGate(argument);
}

CNetAddr* CTCPGameLocator::CreateAddress()
{
    return new CTCPAddr();
}
