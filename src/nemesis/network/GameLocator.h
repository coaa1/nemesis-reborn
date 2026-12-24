#pragma once
#include "base/Object.h"
#include "game/GameSettings.h"
#include "game/Gate.h"
#include "network/GameShell.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"

class CNGameLocator;
class CNGameShell;
class CNetAddr;
class CNetGate;
struct DiscoveredLobbyGame;
class GameSettings;
struct LobbyPacket;

#pragma pack(push, 2)
#pragma pack(push, 1)
// A discovered lobby advertisement containing game settings and additional discovery data.
struct DiscoveredLobbyGame
{
    GameSettings& GetLobbySettings()
    {
        return *reinterpret_cast<GameSettings*>(&settingsChecksum);
    }

    char name[68];
    int identifier;
    unsigned char advertisementFlags[2];
    unsigned int settingsChecksum;
    unsigned char settingsData[70];
    unsigned char currentPlayers;
    unsigned char maximumPlayers;
    unsigned char additionalData[179];
    CNetAddr* address;
};
#pragma pack(pop)

#pragma pack(push, 1)
// A lobby discovery or join packet with an eight-byte header and session payload.
struct LobbyPacket
{

    unsigned int kind;
    unsigned short peerIndex;
    unsigned short payloadSize;
    char payload[343];
};
#pragma pack(pop)

class CNGameLocator : public CNetCallback, virtual public CObject
{
public:
    virtual ~CNGameLocator();
    virtual unsigned int OnNetworkEvent(void* event);
    virtual const char* FindGames(const char* address, int timeout);
    virtual void StopFindingGames();
    virtual const char* JoinGame(unsigned int gameIndex, const char* playerName, const char* password);
    virtual void CancelJoinGame();
    virtual CNetGate* CreateGate(unsigned int argument) = 0;
    virtual CNetAddr* CreateAddress() = 0;
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CNGameLocator(void (*callback)(CNGameLocator*, unsigned int, void*, unsigned int), void (__cdecl *shellCallback)(CNGameShell*, int, unsigned int, unsigned int));
    void ClearDiscoveredGames();
    unsigned short AddOrUpdateDiscoveredGame(const void* gameInfo, CNetAddr* address, int notify);

    DiscoveredLobbyGame* entries;
    CNetAddr* discoveryAddress;
    unsigned short discoveredGameCount;
    unsigned short entryCapacity;
    int operationState;
    void (*notificationCallback)(CNGameLocator*, unsigned int, void*, unsigned int);
    void (__cdecl *gameShellOwner)(CNGameShell*, int, unsigned int, unsigned int);
    CNetGate* discoveryGate;
    CNetGate* joinShell;
    LobbyPacket* requestPacket;
    unsigned char discoverySendsRemaining;
    unsigned short selectedGameIndex;
    unsigned short assignedPeerIndex;
    unsigned int reportDiscoveryAtTimeout;
};

class CTCPGameLocator : public CNGameLocator, virtual public CObject
{
public:
    virtual ~CTCPGameLocator();
    virtual CNetGate* CreateGate(unsigned int argument);
    virtual CNetAddr* CreateAddress();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CTCPGameLocator(void (*callback)(CNGameLocator*, unsigned int, void*, unsigned int), void (__cdecl *shellCallback)(CNGameShell*, int, unsigned int, unsigned int));
};
#pragma pack(pop)

int HandleGameDiscoveryTimeout(void* event);

extern const char* const kSocketErrorInvalidOperationCategory;
extern unsigned short g_gameDiscoveryPort;
extern unsigned short g_gameJoinPort;
extern const char* const kGameLocatorClassNamePointer;
extern const char* const kTcpGameLocatorClassNamePointer;
