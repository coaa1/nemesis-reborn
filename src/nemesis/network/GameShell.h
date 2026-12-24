#pragma once
#include "base/HandlePool.h"
#include "base/Object.h"
#include "game/GameSettings.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"
#include "platform/CRuntime.h"

class CNGameShell;
class CNetAddr;
class CNetGate;
class GameSettings;
class MemoryHandlePool;
struct ShellPeerData;
struct ShellPeerSlot;
struct ShellSessionData;

#pragma pack(push, 2)
// Peer description with maximum average round-trip time and local address storage.
struct ShellPeerData
{

    char description[64];
    unsigned int flags;
    unsigned int maximumAverageRoundTripTime;
    short address;
};

#pragma pack(push, 1)
// Peer presence, readiness, incoming packet state, and ping statistics.
struct ShellPeerSlot
{

    ShellPeerData* data;
    unsigned int present;
    unsigned int ready;
    unsigned char pendingPings;
    unsigned int command;
    unsigned int totalRoundTripTime;
    unsigned int roundTripSamples;
    unsigned short subject;
    unsigned short payloadSize;
    CNetGate* connection;
};
#pragma pack(pop)

// Session description and peer counts followed by optional session bytes.
struct ShellSessionData
{
    GameSettings& GetLobbySettings()
    {
        return *reinterpret_cast<GameSettings*>(this + 1);
    }

    char description[64];
    unsigned short peerCount;
    unsigned short readyCount;
    unsigned int eventStamp;
    unsigned char extraPeerLength;
    unsigned char extraLength;
};

class CNGameShell : public CNetCallback, virtual public CObject
{
public:
    virtual ~CNGameShell();
    virtual unsigned int OnNetworkEvent(void* event);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CNGameShell(void (__cdecl *callback)(CNGameShell*, int, unsigned int, unsigned int), unsigned int eventStamp, const char* sessionText, const char* peerText, CNetGate* endpoint1, CNetGate* endpoint2, unsigned char extraPeerBytes, unsigned char extraSessionBytes, const void* sessionData, unsigned short peerCapacity, const char* name);
    CNGameShell(void (__cdecl *callback)(CNGameShell*, int, unsigned int, unsigned int), CNetGate* endpoint2, CNetGate* endpoint1, const CNetAddr* address, unsigned short peerIndex, const ShellSessionData* description);
    void InitializePeerSlots();
    void QueueEligiblePeerPings(unsigned short peerIndex);
    const char* StartGame();
    const char* SendData(const char* data, unsigned short sender, unsigned short length);
    const char* DisconnectPeer(unsigned int peer);
    unsigned int CreatePeerStatePacket(unsigned short peer, int* packetSize);
    const char* SendPacket(unsigned int destination, unsigned int packetSize, unsigned int bufferHandle, unsigned short excludedPeer);
    const char* SendPeerState(unsigned int peer, unsigned int destination, int includeDestinationPeer);
    void SendSessionInfo(unsigned int destination);
    unsigned int ProcessPacket(unsigned int peer, void* payload);
    void UpdateMaximumAverageRoundTripTime();

    ShellPeerSlot* peerSlots;
    unsigned char* peerRecordStorage;
    ShellSessionData* sessionDescription;
    void (__cdecl *notificationCallback)(CNGameShell*, int, unsigned int, unsigned int);
    char password[16];
    int isHost;
    unsigned int acceptingConnections;
    unsigned int disconnectionNotified;
    unsigned int synchronizingPeerStates;
    int gameStarted;
    unsigned short localPeerIndex;
    CNetGate* discoveryGate;
    CNetGate* serverConnection;
    CNetAddr* serverAddress;
    MemoryHandlePool* packetBuffers;
    unsigned int incomingCommand;
    unsigned short incomingSubject;
    unsigned short incomingPayloadSize;
    unsigned short pendingPingPeerCount;
    int destroying;
};

#pragma pack(push, 1)
// Command header and discovery packet payload.
struct ShellPacket
{

    unsigned int command;
    unsigned short subject;
    unsigned short payloadSize;
    char payload[343];
};
#pragma pack(pop)

// Network completion event carrying transfer status and buffer handle.
struct ShellNetworkEvent
{

    CNetGate* gate;
    unsigned int code;
    void* data;
    unsigned long requested;
    CNetAddr* address;
    const char* error;
    unsigned long transferred;
    unsigned int request;
};
#pragma pack(pop)

int SendPendingPeerPings(void* event);
CNGameShell* CreateTCPGameShell(void (__cdecl *callback)(CNGameShell*, int, unsigned int, unsigned int), unsigned int eventStamp, const char* playerName, const char* sessionName, unsigned int nameCapacity, unsigned int settingsSize, const GameSettings* settings, const char** error, unsigned int maximumPlayers, const char* password);

extern const char* const kSocketErrorSuppressedEventCategory;
extern const char* g_packetSendError;
extern const char* g_cnGameShellClassName;
extern const char* const kIPXGateClassToken;
