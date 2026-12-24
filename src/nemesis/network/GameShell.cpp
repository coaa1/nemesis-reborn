#include "network/GameShell.h"

#include "base/HandlePool.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "base/StringUtilities.h"
#include "game/GameSettings.h"
#include "game/ScriptAI.h"
#include "network/GameLocator.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"
#include "network/NetShell.h"
#include "ui/SelectionController.h"

namespace
{
constexpr int PeerPingEventCategory = 0x10101;
constexpr unsigned short AllPeers = 0xffff;
constexpr unsigned char PeerPingBurst = 3;
constexpr unsigned int PeerPingDelay = 200;
constexpr unsigned int PeerPingCommand = 11;
constexpr unsigned int JoinPeerCommand = 7;
constexpr unsigned int RequestPeerStatesCommand = 6;
constexpr unsigned int NoIncomingCommand = 0xffffffff;
constexpr unsigned int DiscoveryEventMask = 0x3b;
constexpr unsigned int HostConnectionEventMask = 8;
constexpr unsigned int ClientConnectionEventMask = 0xe0;
constexpr unsigned int PingPacketBufferSize = 351;
constexpr unsigned int PeerPingDisabledFlag = 2;
constexpr unsigned int PeerRecordSize = 88;

#pragma pack(push, 1)
struct ShellSessionStorage
{
    ShellSessionData description;
    unsigned char extraData[1];
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PeerPingEvent
{
    unsigned short callbackTag;
    int (__cdecl *callback)(void*);
    unsigned short secondTag;
    int secondArgument;
    int category;
    CNGameShell* shell;
    unsigned int reserved;
    unsigned int timestamp;
    unsigned int orderingKey;
    unsigned int secondaryOrderingKey;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct ShellPacketHeader
{
    unsigned int command;
    unsigned short peerIndex;
    unsigned short payloadSize;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct PeerPingPacket
{
    ShellPacketHeader header;
    unsigned int timestamp;
};
#pragma pack(pop)

void AddPeerPings(ShellPeerSlot& peer, unsigned short& pendingPeerCount)
{
    if (!peer.present || !peer.ready || (peer.data->flags & PeerPingDisabledFlag))
        return;

    pendingPeerCount += peer.pendingPings == 0;
    peer.pendingPings += PeerPingBurst;
}

constexpr unsigned int DiscoveryCallbackValue = 1;
constexpr unsigned int ServerCallbackValue = 2;

struct ShellReceivedPacketHeader
{
    unsigned int command;
    unsigned short peerIndex;
    unsigned short payloadSize;
};

enum ShellSendCommand
{
    kShellStartGame = 1,
    kShellData = 2,
    kShellDisconnectPeer = 3,
    kShellPeerAbsent = 4,
    kShellPeerData = 5,
    kShellSessionInfo = 8,
    kShellPeerPresent = 10
};

const unsigned short kAllPeers = 0xffff;
const unsigned short kNullTerminatedPayload = 0xffff;
const unsigned int kShellHeaderSize = 8;
const unsigned int kPeerStateBaseSize = 88;
const unsigned int kSessionInfoBaseSize = 74;
const unsigned short AllShellPeers = 0xffff;

enum ShellControlCommand
{
    RequestPeerStates = 6,
    JoinSession = 7
};

const unsigned int AwaitingHeader = 0xffffffff;
const unsigned int PacketHeaderSize = 8;
const unsigned int SessionBaseSize = 74;
const unsigned int DiscoveryPacketSize = 351;

enum ShellCommand
{
    StartNotification = 1,
    PeerData = 2,
    DisconnectRequest = 3,
    PeerAbsent = 4,
    PeerState = 5,
    RequestSessionInfo = 7,
    SessionInfo = 8,
    Authenticate = 9,
    PeerPending = 10,
    Ping = 11
};

enum ShellNotification
{
    PeerReady = 1, ServerDisconnected = 3, PeerDisconnecting = 4, DataReceived = 5,
    SynchronizationComplete = 7, PeerUpdated = 8, PeerDisconnected = 10,
    SessionUpdated = 11, StartReceived = 12, PeerBecamePending = 13
};

enum ShellEventCode
{
    ReceiveComplete = 0x0d000001, ConnectionPending = 0x0d000003,
    ConnectionClosed = 0x0d000005, NetworkError = 0x0d000006, DiscoveryReady = 0x0d000009
};

const unsigned int PeerEventMask = 0xe0;
}

const char* CNGameShell::GetClassName()
{
    return g_cnGameShellClassName;
}

void* CNGameShell::CastTo(const char* className)
{
    if (className == g_cnGameShellClassName)
        return this;

    return CNetCallback::CastTo(className);
}

CNGameShell::CNGameShell(
    void (__cdecl *callback)(CNGameShell*, int, unsigned int, unsigned int), unsigned int eventStamp,
    const char* sessionText, const char* peerText, CNetGate* endpoint1, CNetGate* endpoint2,
    unsigned char extraPeerLength, unsigned char extraSessionBytes, const void* sessionData,
    unsigned short peerCapacity, const char* name)
{
    discoveryGate = endpoint1;
    serverConnection = endpoint2;
    serverAddress = nullptr;
    acceptingConnections = 1;
    gameStarted = 0;
    disconnectionNotified = 0;
    packetBuffers = new MemoryHandlePool;
    isHost = 1;
    synchronizingPeerStates = 0;
    pendingPingPeerCount = 0;
    destroying = 0;
    if (name)
    {
        strncpy(password, name, sizeof(password) - 1);
        password[sizeof(password) - 1] = '\0';
    }
    else
    {
        password[0] = '\0';
    }

    ShellSessionStorage* sessionStorage = static_cast<ShellSessionStorage*>(
        GetMemoryPool()->Allocate(sizeof(ShellSessionData) + extraSessionBytes));
    sessionDescription = &sessionStorage->description;
    sessionDescription->peerCount = peerCapacity;
    sessionDescription->eventStamp = eventStamp;
    CopyUtf8StringTruncated(sessionDescription->description, sessionText, sizeof(sessionDescription->description));
    sessionDescription->extraLength = extraSessionBytes;
    sessionDescription->extraPeerLength = extraPeerLength;
    memcpy(sessionStorage->extraData, sessionData, extraSessionBytes);
    notificationCallback = callback;
    peerSlots = static_cast<ShellPeerSlot*>(GetMemoryPool()->Allocate(peerCapacity * sizeof(ShellPeerSlot)));
    peerRecordStorage = static_cast<unsigned char*>(
        GetMemoryPool()->Allocate((PeerRecordSize + sessionDescription->extraPeerLength) * peerCapacity));
    InitializePeerSlots();
    sessionDescription->readyCount = 1;
    localPeerIndex = 0;
    CopyUtf8StringTruncated(peerSlots[0].data->description, peerText, sizeof(peerSlots[0].data->description));
    peerSlots[0].data->flags = 1;
    peerSlots[0].data->maximumAverageRoundTripTime = 0;
    peerSlots[0].data->address = 0;
    peerSlots[0].present = 1;
    discoveryGate->SetCallbackObject(this, 1);
    discoveryGate->SetEventMask(DiscoveryEventMask);
    serverConnection->SetCallbackObject(this, 2);
    serverConnection->SetEventMask(HostConnectionEventMask);
    serverConnection->Listen();
}

CNGameShell::CNGameShell(
    void (__cdecl *callback)(CNGameShell*, int, unsigned int, unsigned int),
    CNetGate* endpoint2, CNetGate* endpoint1, const CNetAddr* address,
    unsigned short peerIndex, const ShellSessionData* description)
{
    serverConnection = endpoint2;
    discoveryGate = endpoint1;
    acceptingConnections = 0;
    gameStarted = 0;
    disconnectionNotified = 0;
    serverAddress = CloneNetAddr(address);
    packetBuffers = new MemoryHandlePool;
    isHost = 0;
    synchronizingPeerStates = 1;
    pendingPingPeerCount = 0;
    localPeerIndex = peerIndex;
    destroying = 0;

    const unsigned int descriptionSize = sizeof(ShellSessionData) + description->extraLength;
    sessionDescription = static_cast<ShellSessionData*>(GetMemoryPool()->Allocate(descriptionSize));
    memcpy(sessionDescription, description, descriptionSize);
    peerRecordStorage = static_cast<unsigned char*>(GetMemoryPool()->Allocate(
        (PeerRecordSize + sessionDescription->extraPeerLength) * sessionDescription->peerCount));
    notificationCallback = callback;
    peerSlots = static_cast<ShellPeerSlot*>(
        GetMemoryPool()->Allocate(sessionDescription->peerCount * sizeof(ShellPeerSlot)));
    InitializePeerSlots();

    incomingCommand = NoIncomingCommand;
    incomingSubject = AllPeers;
    incomingPayloadSize = 0;
    CNetAddr* localAddress;
    serverConnection->GetLocalAddress(&localAddress);
    if (localAddress)
    {
        localAddress->GetAddress(&peerSlots[localPeerIndex].data->address);
        delete localAddress;
    }
    else
    {
        peerSlots[localPeerIndex].data->address = 0;
    }
    discoveryGate->SetCallbackObject(this, DiscoveryCallbackValue);
    discoveryGate->SetEventMask(DiscoveryEventMask);
    serverConnection->SetCallbackObject(this, ServerCallbackValue);
    serverConnection->SetEventMask(ClientConnectionEventMask);

    unsigned long bytesTransferred;
    unsigned int bufferHandle = packetBuffers->Allocate(sizeof(ShellReceivedPacketHeader));
    void* buffer = packetBuffers->Lock(bufferHandle);
    serverConnection->Receive(buffer, sizeof(ShellReceivedPacketHeader), &bytesTransferred, nullptr, bufferHandle);

    bufferHandle = packetBuffers->Allocate(sizeof(ShellReceivedPacketHeader));
    ShellReceivedPacketHeader* packet = static_cast<ShellReceivedPacketHeader*>(packetBuffers->Lock(bufferHandle));
    packet->command = JoinPeerCommand;
    packet->peerIndex = localPeerIndex;
    packet->payloadSize = 0;
    serverConnection->Send(packet, sizeof(ShellReceivedPacketHeader), &bytesTransferred, nullptr, bufferHandle);

    bufferHandle = packetBuffers->Allocate(sizeof(ShellReceivedPacketHeader));
    packet = static_cast<ShellReceivedPacketHeader*>(packetBuffers->Lock(bufferHandle));
    packet->command = RequestPeerStatesCommand;
    packet->peerIndex = localPeerIndex;
    packet->payloadSize = 0;
    serverConnection->Send(packet, sizeof(ShellReceivedPacketHeader), &bytesTransferred, nullptr, bufferHandle);
}

CNGameShell::~CNGameShell()
{
    destroying = 1;
    g_keyboardInput->eventSink->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(SendPendingPeerPings), PeerPingEventCategory);
    for (unsigned short index = 0; index < sessionDescription->peerCount; ++index)
    {
        CNetGate* connection = peerSlots[index].connection;
        if (connection)
        {
            peerSlots[index].connection = nullptr;
            connection->Close();
        }
    }
    GetMemoryPool()->Free(peerSlots);
    GetMemoryPool()->Free(peerRecordStorage);
    GetMemoryPool()->Free(sessionDescription);
    if (discoveryGate)
        discoveryGate->Close();
    delete serverAddress;
    if (serverConnection)
        serverConnection->Close();
    delete packetBuffers;
}

void CNGameShell::InitializePeerSlots()
{
    unsigned char* recordData = peerRecordStorage;
    const unsigned int recordSize = PeerRecordSize + sessionDescription->extraPeerLength;
    for (unsigned short index = 0; index < sessionDescription->peerCount; ++index)
    {
        ShellPeerSlot& peer = peerSlots[index];
        peer.data = reinterpret_cast<ShellPeerData*>(recordData);
        memset(peer.data, 0, recordSize);
        peer.present = 0;
        peer.ready = 0;
        peer.pendingPings = 0;
        peer.totalRoundTripTime = 0;
        peer.roundTripSamples = 0;
        peer.connection = nullptr;
        recordData += recordSize;
    }
}

void CNGameShell::QueueEligiblePeerPings(unsigned short peerIndex)
{
    const unsigned short previousPendingCount = pendingPingPeerCount;
    if (peerIndex == AllPeers)
    {
        for (unsigned short index = 0; index < sessionDescription->peerCount; ++index)
            AddPeerPings(peerSlots[index], pendingPingPeerCount);
    }
    else
    {
        AddPeerPings(peerSlots[peerIndex], pendingPingPeerCount);
    }

    if (previousPendingCount || !pendingPingPeerCount)
        return;

    PeerPingEvent event = {};
    event.category = PeerPingEventCategory;
    event.shell = this;
    event.timestamp = g_keyboardInput->GetEventStamp();
    event.orderingKey = event.timestamp + PeerPingDelay;
    event.callbackTag = 2;
    event.callback = SendPendingPeerPings;
    g_keyboardInput->eventSink->CopyAndEnqueueTaggedRecord(&event);
}

const char* CNGameShell::StartGame()
{
    if (!isHost)
    {
        return kSocketErrorInvalidOperationCategory;
    }
    if (sessionDescription->readyCount <= 1)
    {
        return nullptr;
    }

    bool failed = false;
    unsigned long bytesSent;
    unsigned int handle = packetBuffers->Allocate(kShellHeaderSize);
    ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
    packet->command = kShellStartGame;
    packet->subject = localPeerIndex;
    packet->payloadSize = 0;
    packetBuffers->Unlock(handle, 1);

    for (unsigned short peer = 0; peer < sessionDescription->peerCount; ++peer)
    {
        if (peer != localPeerIndex && peerSlots[peer].present && peerSlots[peer].connection)
        {
            packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
        }
    }

    for (unsigned short peer = 0; peer < sessionDescription->peerCount; ++peer)
    {
        if (peer != localPeerIndex && peerSlots[peer].present && peerSlots[peer].connection)
        {
            if (peerSlots[peer].connection->Send(packet, kShellHeaderSize, &bytesSent, nullptr, handle))
            {
                failed = true;
            }
        }
    }

    gameStarted = 1;
    return failed ? g_packetSendError : nullptr;
}

const char* CNGameShell::SendData(const char* data, unsigned short sender, unsigned short length)
{
    if (isHost && sessionDescription->readyCount <= 1)
    {
        return nullptr;
    }
    if (sender == kAllPeers)
    {
        sender = localPeerIndex;
    }
    if (length == kNullTerminatedPayload)
    {
        length = static_cast<unsigned short>(strlen(data) + 1);
    }

    unsigned int packetSize = length + kShellHeaderSize;
    unsigned int handle = packetBuffers->Allocate(packetSize);
    ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
    packet->payloadSize = length;
    packet->command = kShellData;
    packet->subject = sender;
    memcpy(packet->payload, data, length);

    unsigned long bytesSent;
    if (!isHost)
    {
        return serverConnection->Send(packet, packetSize, &bytesSent, nullptr, handle)
            ? g_packetSendError : nullptr;
    }

    packetBuffers->Unlock(handle, 1);
    for (unsigned short peer = 0; peer < sessionDescription->peerCount; ++peer)
    {
        if (peer != localPeerIndex && peer != sender && peerSlots[peer].present && peerSlots[peer].connection)
        {
            packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
        }
    }

    bool failed = false;
    bool sent = false;
    for (unsigned short peer = 0; peer < sessionDescription->peerCount; ++peer)
    {
        if (peer != localPeerIndex && peer != sender && peerSlots[peer].present && peerSlots[peer].connection)
        {
            sent = true;
            if (peerSlots[peer].connection->Send(packet, packetSize, &bytesSent, nullptr, handle))
            {
                failed = true;
            }
        }
    }

    if (!sent)
    {
        packetBuffers->Free(handle);
    }
    return failed ? g_packetSendError : nullptr;
}

const char* CNGameShell::DisconnectPeer(unsigned int peer)
{
    unsigned short peerIndex = static_cast<unsigned short>(peer);
    if (isHost && (!peerSlots[peerIndex].present || peerIndex == localPeerIndex))
    {
        return kSocketErrorInvalidOperationCategory;
    }

    unsigned int handle = packetBuffers->Allocate(kShellHeaderSize);
    ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
    packet->command = kShellDisconnectPeer;
    packet->subject = peerIndex;
    packet->payloadSize = 0;

    unsigned long bytesSent = peer;
    if (isHost && peerSlots[peerIndex].connection)
    {
        peerSlots[peerIndex].connection->Send(packet, kShellHeaderSize, &bytesSent, nullptr, handle);
        CNetGate* connection = peerSlots[peerIndex].connection;
        peerSlots[peerIndex].connection = nullptr;
        sessionDescription->readyCount -= peerSlots[peerIndex].ready != 0;
        peerSlots[peerIndex].present = 0;
        UpdateMaximumAverageRoundTripTime();
        const char* error = SendPeerState(peer, kAllPeers, 0);
        connection->Close();
        return error;
    }

    return serverConnection->Send(packet, kShellHeaderSize, &bytesSent, nullptr, handle);
}

unsigned int CNGameShell::CreatePeerStatePacket(unsigned short peer, int* packetSize)
{
    unsigned int handle;
    if (peerSlots[peer].present && peerSlots[peer].ready)
    {
        unsigned int payloadSize = sessionDescription->extraPeerLength + kPeerStateBaseSize;
        *packetSize = payloadSize + kShellHeaderSize;
        handle = packetBuffers->Allocate(payloadSize + kShellHeaderSize);
        ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
        packet->subject = peer;
        packet->command = kShellPeerData;
        packet->payloadSize = static_cast<unsigned short>(payloadSize);
        memcpy(packet->payload, peerSlots[peer].data, payloadSize);
        packetBuffers->Unlock(handle, 1);
    }
    else
    {
        *packetSize = kShellHeaderSize;
        handle = packetBuffers->Allocate(kShellHeaderSize);
        ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
        packet->command = peerSlots[peer].present ? kShellPeerPresent : kShellPeerAbsent;
        packet->subject = peer;
        packet->payloadSize = 0;
        packetBuffers->Unlock(handle, 1);
    }
    return handle;
}

const char* CNGameShell::SendPacket(
    unsigned int destination, unsigned int packetSize, unsigned int bufferHandle, unsigned short excludedPeer)
{
    unsigned long bytesSent = bufferHandle;
    if (!isHost)
    {
        void* packet = packetBuffers->Lock(bufferHandle);
        return serverConnection->Send(packet, packetSize, &bytesSent, nullptr, bufferHandle)
            ? g_packetSendError : nullptr;
    }

    unsigned short destinationPeer = static_cast<unsigned short>(destination);
    if (destinationPeer != kAllPeers)
    {
        if (destinationPeer != localPeerIndex && peerSlots[destinationPeer].present &&
            peerSlots[destinationPeer].connection)
        {
            void* packet = packetBuffers->Lock(bufferHandle);
            return peerSlots[destinationPeer].connection->Send(
                packet, packetSize, &bytesSent, nullptr, bufferHandle) ? g_packetSendError : nullptr;
        }

        packetBuffers->Free(bufferHandle);
        packetBuffers->Free(bufferHandle);
        return nullptr;
    }

    void* packet = nullptr;
    for (unsigned short peer = 0; peer < sessionDescription->peerCount; ++peer)
    {
        if (peer != localPeerIndex && peer != excludedPeer && peerSlots[peer].present && peerSlots[peer].connection)
        {
            packet = packetBuffers->Lock(bufferHandle);
        }
    }

    bool failed = false;
    bool sent = false;
    for (unsigned short peer = 0; peer < sessionDescription->peerCount; ++peer)
    {
        if (peer != localPeerIndex && peer != excludedPeer && peerSlots[peer].present && peerSlots[peer].connection)
        {
            sent = true;
            if (peerSlots[peer].connection->Send(packet, packetSize, &bytesSent, nullptr, bufferHandle))
            {
                failed = true;
            }
        }
    }

    if (!sent)
    {
        packetBuffers->Free(bufferHandle);
    }
    return failed ? g_packetSendError : nullptr;
}

const char* CNGameShell::SendPeerState(unsigned int peer, unsigned int destination, int includeDestinationPeer)
{
    int packetSize = static_cast<int>(peer);
    if (static_cast<unsigned short>(peer) == AllShellPeers)
    {
        bool failed = false;
        for (unsigned short peerIndex = 0; peerIndex < sessionDescription->peerCount; ++peerIndex)
        {
            if (!includeDestinationPeer && peerIndex == static_cast<unsigned short>(destination))
            {
                continue;
            }

            const unsigned int bufferHandle = CreatePeerStatePacket(peerIndex, &packetSize);
            if (SendPacket(destination, packetSize, bufferHandle, AllShellPeers))
            {
                failed = true;
            }
        }
        return failed ? g_packetSendError : nullptr;
    }

    if (static_cast<unsigned short>(peer) >= sessionDescription->peerCount)
    {
        return nullptr;
    }

    const unsigned int bufferHandle = CreatePeerStatePacket(static_cast<unsigned short>(peer), &packetSize);
    return SendPacket(destination, packetSize, bufferHandle,
                      includeDestinationPeer ? AllShellPeers : static_cast<unsigned short>(peer));
}

void CNGameShell::SendSessionInfo(unsigned int destination)
{
    unsigned short payloadSize = sessionDescription->extraLength + kSessionInfoBaseSize;
    unsigned int packetSize = payloadSize + kShellHeaderSize;
    unsigned int handle = packetBuffers->Allocate(packetSize);
    ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
    packet->command = kShellSessionInfo;
    packet->subject = localPeerIndex;
    packet->payloadSize = payloadSize;
    memcpy(packet->payload, sessionDescription, payloadSize);
    packetBuffers->Unlock(handle, 1);
    SendPacket(destination, packetSize, handle, kAllPeers);
}

unsigned int CNGameShell::ProcessPacket(unsigned int peerId, void* payload)
{
    unsigned long transferred;
    if (isHost)
    {
        unsigned short index = static_cast<unsigned short>(peerId);
        ShellPeerSlot& peer = peerSlots[index];
        switch (peer.command)
        {
        case PeerData:
            if (notificationCallback)
                notificationCallback(this, DataReceived, index, reinterpret_cast<unsigned int>(payload));
            SendData(static_cast<const char*>(payload), static_cast<unsigned short>(peerId), peer.payloadSize);
            break;
        case DisconnectRequest:
            if (notificationCallback)
                notificationCallback(this, PeerDisconnecting, index, peer.subject);
            DisconnectPeer(peer.subject);
            break;
        case PeerState:
            memcpy(peerSlots[peer.subject].data, payload, peer.payloadSize);
            if (!peer.ready)
            {
                peer.ready = 1;
                peer.totalRoundTripTime = 0;
                peer.roundTripSamples = 0;
                ++sessionDescription->readyCount;
                QueueEligiblePeerPings(static_cast<unsigned short>(peerId));
                if (notificationCallback)
                    notificationCallback(this, PeerReady, index, index);
            }
            else if (notificationCallback)
                notificationCallback(this, PeerUpdated, index, peer.subject);
            SendPeerState(peer.subject, AllPeers, 0);
            break;
        case RequestPeerStates:
            SendPeerState(AllPeers, peerId, 0);
            break;
        case RequestSessionInfo:
        {
            unsigned short length = static_cast<unsigned short>(sessionDescription->extraLength + SessionBaseSize);
            unsigned int size = length + PacketHeaderSize;
            unsigned int handle = packetBuffers->Allocate(size);
            ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
            packet->command = SessionInfo;
            packet->subject = localPeerIndex;
            packet->payloadSize = length;
            memcpy(packet->payload, sessionDescription, length);
            packetBuffers->Unlock(handle, 1);
            SendPacket(peerId, size, handle, AllPeers);
            break;
        }
        case SessionInfo:
            memcpy(sessionDescription, payload, peer.payloadSize);
            if (notificationCallback)
                notificationCallback(this, SessionUpdated, index, 0);
            break;
        case Authenticate:
            if (strcmp(static_cast<const char*>(payload), password) == 0)
            {
                peer.present = 1;
                peer.data->description[0] = 0;
                unsigned int handle = packetBuffers->Allocate(PacketHeaderSize);
                ShellPacket* packet = static_cast<ShellPacket*>(packetBuffers->Lock(handle));
                packet->command = Authenticate;
                packet->subject = static_cast<unsigned short>(peerId);
                packet->payloadSize = 0;
                peer.connection->Send(packet, PacketHeaderSize, &transferred,
                                      nullptr, handle);
            }
            else
            {
                CNetGate* connection = peer.connection;
                peer.connection = nullptr;
                peer.present = 0;
                peer.command = AwaitingHeader;
                connection->Close();
            }
            break;
        }
        peer.command = AwaitingHeader;
        if (!peer.connection)
            return 0;
        unsigned int handle = packetBuffers->Allocate(PacketHeaderSize);
        char* buffer = static_cast<char*>(packetBuffers->Lock(handle));
        peer.connection->Receive(buffer, PacketHeaderSize, &transferred, nullptr, handle);
        return 0;
    }

    ShellPeerSlot& peer = peerSlots[incomingSubject];
    bool checkSynchronization = false;
    switch (incomingCommand)
    {
    case StartNotification:
        if (notificationCallback)
            notificationCallback(this, StartReceived, 0, 0);
        break;
    case PeerData:
        if (notificationCallback)
            notificationCallback(this, DataReceived, incomingSubject, reinterpret_cast<unsigned int>(payload));
        break;
    case DisconnectRequest:
        if (notificationCallback)
            notificationCallback(this, PeerDisconnecting, AwaitingHeader, incomingSubject);
        return 0;
    case PeerAbsent:
        if (peer.present)
        {
            peer.connection = nullptr;
            sessionDescription->readyCount -= peer.ready != 0;
            peer.present = 0;
            peer.ready = 0;
            UpdateMaximumAverageRoundTripTime();
            if (notificationCallback)
                notificationCallback(this, PeerDisconnected, AwaitingHeader, incomingSubject);
        }
        checkSynchronization = true;
        break;
    case PeerState:
        if (!peer.present)
        {
            peer.present = 1;
            memcpy(peer.data, payload, incomingPayloadSize);
            if (!peer.ready)
            {
                peer.ready = 1;
                peer.totalRoundTripTime = 0;
                peer.roundTripSamples = 0;
                ++sessionDescription->readyCount;
                QueueEligiblePeerPings(incomingSubject);
                if (notificationCallback)
                    notificationCallback(this, PeerReady, incomingSubject, incomingSubject);
            }
        }
        else
        {
            memcpy(peer.data, payload, incomingPayloadSize);
            if (!peer.ready)
            {
                peer.ready = 1;
                peer.totalRoundTripTime = 0;
                peer.roundTripSamples = 0;
                sessionDescription->readyCount = 0;
                for (unsigned short index = 0; index < sessionDescription->peerCount; ++index)
                {
                    if (peerSlots[index].ready || index == localPeerIndex)
                        ++sessionDescription->readyCount;
                }
                QueueEligiblePeerPings(incomingSubject);
                if (notificationCallback)
                    notificationCallback(this, PeerReady, incomingSubject, incomingSubject);
            }
            else if (notificationCallback)
                notificationCallback(this, PeerUpdated, AwaitingHeader, incomingSubject);
        }
        checkSynchronization = true;
        break;
    case SessionInfo:
        memcpy(sessionDescription, payload, incomingPayloadSize);
        if (notificationCallback)
            notificationCallback(this, SessionUpdated, AwaitingHeader, incomingSubject);
        break;
    case PeerPending:
        if (peer.ready || !peer.present)
        {
            peer.connection = nullptr;
            sessionDescription->readyCount -= peer.ready != 0;
            peer.present = 1;
            peer.ready = 0;
            UpdateMaximumAverageRoundTripTime();
            if (notificationCallback)
                notificationCallback(this, PeerBecamePending, AwaitingHeader, incomingSubject);
        }
        checkSynchronization = true;
        break;
    }
    if (checkSynchronization && synchronizingPeerStates)
    {
        unsigned int count = sessionDescription->peerCount;
        if (incomingSubject == count - (localPeerIndex == count - 1) - 1)
        {
            synchronizingPeerStates = 0;
            if (notificationCallback)
                notificationCallback(this, SynchronizationComplete, 0, 0);
        }
    }
    incomingCommand = AwaitingHeader;
    unsigned int handle = packetBuffers->Allocate(PacketHeaderSize);
    char* buffer = static_cast<char*>(packetBuffers->Lock(handle));
    serverConnection->Receive(buffer, PacketHeaderSize, &transferred, nullptr, handle);
    return 0;
}

void CNGameShell::UpdateMaximumAverageRoundTripTime()
{
    unsigned int& maximum = peerSlots[localPeerIndex].data->maximumAverageRoundTripTime;
    maximum = 0;
    for (unsigned short index = 0; index < sessionDescription->peerCount; ++index)
    {
        const ShellPeerSlot& peer = peerSlots[index];
        if (peer.present && peer.ready && peer.roundTripSamples)
        {
            unsigned int average = peer.totalRoundTripTime / peer.roundTripSamples;
            if (maximum < average)
                maximum = average;
        }
    }
}

int SendPendingPeerPings(void* event)
{
    const PeerPingEvent& pingEvent = *static_cast<const PeerPingEvent*>(event);
    CNGameShell& shell = *pingEvent.shell;
    if (pingEvent.category != PeerPingEventCategory)
        return 0;

    PeerPingPacket* packet = static_cast<PeerPingPacket*>(GetMemoryPool()->Allocate(PingPacketBufferSize));
    packet->header.command = PeerPingCommand;
    packet->header.payloadSize = sizeof(packet->timestamp);
    packet->timestamp = g_keyboardInput->GetEventStamp();

    unsigned long bytesSent;
    for (unsigned int index = 0; static_cast<unsigned short>(index) < shell.sessionDescription->peerCount; ++index)
    {
        const unsigned short peerIndex = static_cast<unsigned short>(index);
        if (!shell.peerSlots[peerIndex].pendingPings)
            continue;

        CNetAddr* destination = CreateNetAddrFromSerializedData(&shell.peerSlots[peerIndex].data->address);
        destination->SetPort(g_gameDiscoveryPort);
        packet->header.peerIndex = peerIndex;
        shell.discoveryGate->Send(packet, packet->header.payloadSize + sizeof(ShellPacketHeader),
                                  &bytesSent, destination, 0);
        --shell.peerSlots[peerIndex].pendingPings;
        if (!shell.peerSlots[peerIndex].pendingPings && --shell.pendingPingPeerCount == 0)
        {
            GetMemoryPool()->Free(packet);
            delete destination;
            break;
        }
        delete destination;
    }
    GetMemoryPool()->Free(packet);
    return 0;
}

unsigned int CNGameShell::OnNetworkEvent(void* eventData)
{
    if (gameStarted)
        return 0;

    ShellNetworkEvent& event = *static_cast<ShellNetworkEvent*>(eventData);
    unsigned int result = 0;
    unsigned long transferred;
    unsigned long pending;
    if (event.gate == discoveryGate)
    {
        if (event.code == DiscoveryReady && event.gate->GetAvailableBytes(&pending) == nullptr && pending)
        {
            CNetAddr* address = nullptr;
            if (static_cast<CObject*>(discoveryGate)->CastTo(kTCPGateClassToken))
                address = new CTCPAddr;
            else if (static_cast<CObject*>(discoveryGate)->CastTo(kIPXGateClassToken))
                address = new CIPXAddr;

            CPtrPool* allocator = GetMemoryPool();
            ShellPacket* packet = static_cast<ShellPacket*>(allocator->Allocate(DiscoveryPacketSize));
            transferred = DiscoveryPacketSize;
            event.gate->Receive(packet, DiscoveryPacketSize, &transferred, address, 0);
            if (acceptingConnections && packet->command == Authenticate)
            {
                packet->command = SessionInfo;
                packet->subject = localPeerIndex;
                unsigned short length =
                    static_cast<unsigned short>(sessionDescription->extraLength + SessionBaseSize);
                packet->payloadSize = length;
                memcpy(packet->payload, sessionDescription, length);
                event.gate->Send(packet, DiscoveryPacketSize, &transferred, address, 0);
            }
            else if (packet->command == Ping)
            {
                if (packet->subject == localPeerIndex)
                {
                    event.gate->Send(packet, transferred, &transferred, address, 0);
                }
                else
                {
                    ShellPeerSlot& peer = peerSlots[packet->subject];
                    unsigned int now = g_keyboardInput->GetEventStamp();
                    unsigned int sentAt;
                    memcpy(&sentAt, packet->payload, sizeof(sentAt));
                    peer.totalRoundTripTime += now - sentAt;
                    ++peer.roundTripSamples;
                    unsigned int average = peer.totalRoundTripTime / peer.roundTripSamples;
                    ShellPeerData* local = peerSlots[localPeerIndex].data;
                    if (local->maximumAverageRoundTripTime < average)
                    {
                        local->maximumAverageRoundTripTime = average;
                        SendPeerState(localPeerIndex, AllPeers, 0);
                    }
                }
            }
            delete address;
            allocator = GetMemoryPool();
            allocator->Free(packet);
        }
    }
    else
    {
        switch (event.code)
        {
        case ReceiveComplete:
        {
            if (event.transferred != event.requested)
                break;
            unsigned int peerIndex;
            unsigned int* command;
            unsigned short* subject;
            unsigned short* payloadSize;
            ShellPeerSlot* matchedPeer = nullptr;
            bool hosting = isHost != 0;
            if (hosting)
            {
                unsigned short capacity = sessionDescription->peerCount;
                for (peerIndex = 0; static_cast<unsigned short>(peerIndex) < capacity; ++peerIndex)
                {
                    if (event.gate == peerSlots[static_cast<unsigned short>(peerIndex)].connection)
                        break;
                }
                if (static_cast<unsigned short>(peerIndex) >= capacity ||
                    static_cast<unsigned short>(peerIndex) == AllPeers)
                    break;
                matchedPeer = &peerSlots[static_cast<unsigned short>(peerIndex)];
                command = &matchedPeer->command;
                subject = &matchedPeer->subject;
                payloadSize = &matchedPeer->payloadSize;
            }
            else
            {
                peerIndex = localPeerIndex;
                command = &incomingCommand;
                subject = &incomingSubject;
                payloadSize = &incomingPayloadSize;
            }

            void* payload = event.data;
            if (*command == AwaitingHeader)
            {
                const ShellPacket* packet = static_cast<const ShellPacket*>(event.data);
                *command = packet->command;
                *subject = packet->subject;
                *payloadSize = packet->payloadSize;
                if (*payloadSize)
                {
                    unsigned int handle = packetBuffers->Allocate(*payloadSize);
                    void* buffer = packetBuffers->Lock(handle);
                    CNetGate* connection = hosting ? matchedPeer->connection : serverConnection;
                    connection->Receive(buffer, *payloadSize, &pending, nullptr, handle);
                    break;
                }
                payload = nullptr;
            }
            result = ProcessPacket(peerIndex, payload);
            break;
        }
        case ConnectionPending:
        {
            unsigned short capacity = sessionDescription->peerCount;
            unsigned short slot = 1;
            while (slot < capacity && peerSlots[slot].present)
                ++slot;
            if (slot >= capacity)
                slot = AllPeers;
            if (!acceptingConnections || slot == AllPeers)
            {
                CNetGate* rejectedConnection;
                if (serverConnection->Accept(&rejectedConnection) == nullptr)
                    rejectedConnection->Close();
            }
            else
            {
                if (serverConnection->Accept(&peerSlots[slot].connection) != nullptr)
                    break;
                if (peerSlots[localPeerIndex].data->address == 0)
                {
                    CNetAddr* address;
                    peerSlots[slot].connection->GetLocalAddress(&address);
                    if (address)
                    {
                        address->GetAddress(&peerSlots[localPeerIndex].data->address);
                        delete address;
                    }
                }
                peerSlots[slot].command = AwaitingHeader;
                peerSlots[slot].subject = AllPeers;
                peerSlots[slot].payloadSize = 0;
                peerSlots[slot].connection->SetCallbackObject(this, 0);
                peerSlots[slot].connection->SetEventMask(PeerEventMask);
                unsigned int handle = packetBuffers->Allocate(PacketHeaderSize);
                void* buffer = packetBuffers->Lock(handle);
                peerSlots[slot].connection->Receive(buffer, PacketHeaderSize, &pending, nullptr, handle);
            }
            break;
        }
        case NetworkError:
            if (CategorizeSocketError(event.error) == g_packetSendError)
                break;
            if (CategorizeSocketError(event.error) == kSocketErrorSuppressedEventCategory)
                break;
            if (!g_logger)
                g_logger = new Logger;
            LogFormatted(g_logger, "Network Error (%s). Possible Disconnection follows.", event.error);
            // Errors also report the connection closure.
        case ConnectionClosed:
            if (!isHost)
            {
                if (!disconnectionNotified && notificationCallback)
                    notificationCallback(this, ServerDisconnected, 0, 0);
                disconnectionNotified = 1;
            }
            else
            {
                unsigned short capacity = sessionDescription->peerCount;
                unsigned int index;
                for (index = 0; static_cast<unsigned short>(index) < capacity; ++index)
                {
                    if (event.gate == peerSlots[static_cast<unsigned short>(index)].connection)
                        break;
                }
                if (static_cast<unsigned short>(index) >= capacity ||
                    static_cast<unsigned short>(index) == AllPeers)
                    break;
                index = static_cast<unsigned short>(index);
                if (peerSlots[index].present)
                {
                    --sessionDescription->readyCount;
                    peerSlots[index].present = 0;
                    peerSlots[index].ready = 0;
                    if (notificationCallback)
                        notificationCallback(this, PeerDisconnected, index, index);
                    SendPeerState(index, AllPeers, 0);
                }
                CNetGate* connection = peerSlots[index].connection;
                peerSlots[index].connection = nullptr;
                connection->Close();
            }
            break;
        }
    }
    if (event.request)
    {
        packetBuffers->Unlock(event.request, 1);
        if (packetBuffers->ForwardUnsignedByteResult(event.request) == 0)
            packetBuffers->Free(event.request);
    }
    return result;
}

CNGameShell* CreateTCPGameShell(
    void (__cdecl *callback)(CNGameShell*, int, unsigned int, unsigned int),
    unsigned int eventStamp, const char* playerName, const char* sessionName,
    unsigned int nameCapacity, unsigned int settingsSize, const GameSettings* settings,
    const char** error, unsigned int maximumPlayers, const char* password)
{
    CTCPAddr bindAddress;
    CNetGate* volatile discoveryGate = new CTCPGate(1);
    bindAddress.SetAnyAddress();
    bindAddress.SetPort(g_gameDiscoveryPort);
    *error = discoveryGate->Bind(&bindAddress);
    if (*error)
    {
        if (discoveryGate)
        {
            delete discoveryGate;
        }
        return nullptr;
    }

    CNetGate* volatile serverConnection = new CTCPGate(2);
    bindAddress.SetAnyAddress();
    bindAddress.SetPort(g_gameJoinPort);
    *error = serverConnection->Bind(&bindAddress);
    if (*error)
    {
        if (serverConnection)
        {
            delete serverConnection;
        }
        if (discoveryGate)
        {
            delete discoveryGate;
        }
        return nullptr;
    }

    return new CNGameShell(callback, eventStamp, playerName, sessionName, discoveryGate, serverConnection,
                           static_cast<unsigned char>(nameCapacity), static_cast<unsigned char>(settingsSize),
                           settings, static_cast<unsigned short>(maximumPlayers), password);
}
