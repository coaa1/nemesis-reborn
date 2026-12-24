#pragma once
#include "app/GameSpyIntegration.h"
#include "network/GameSpyServerInfo.h"
#include "network/NetAddr.h"
#include "network/UdpOperation.h"
#include "platform/CRuntime.h"
#include "platform/WindowEventDispatcher.h"
#include "ui/SelectionController.h"

class CTCPAddr;
struct GameSpyPollEvent;
class GameSpyServerInfo;
struct UdpOperationContext;

#pragma pack(push, 2)
// A scheduled callback carrying its service and next dispatch time.
struct GameSpyPollEvent
{

    unsigned short type;
    int (__cdecl *callback)(void*);
    unsigned char arguments[10];
    void* service;
    unsigned int dispatchData[2];
    unsigned int nextDispatchTime;
    unsigned int secondaryOrderingKey;
};

class GameSpyServerBrowser
{
public:
    virtual void StartServerListUpdate();
    virtual bool IsInitialized();
    virtual int GetServerCount();
    virtual bool GetCompatibleServer(int index, GameSpyServerInfo* server, CTCPAddr** connection);
    virtual ~GameSpyServerBrowser();
    GameSpyServerBrowser() : directory(CreateUdpOperationContext("celtickings", "celtickings", "MIq0wW", 10, OnGameSpyServiceEvent, 1, this)), initialized(false)
    {
        GameSpyPollEvent event = {};
        event.callback = PollGameSpyService;
        constexpr unsigned short scheduledCallback = 2;
        event.type = scheduledCallback;
        event.nextDispatchTime = g_keyboardInput->GetEventStamp();
        event.service = this;
        g_keyboardInput->eventSink->CopyAndEnqueueTaggedRecord(&event);
    }
    GameSpyServerBrowser(int socketCount, unsigned int creationArgument) : directory(CreateUdpOperationContext("celtickings", "celtickings", "MIq0wW", socketCount, OnGameSpyServiceEvent, creationArgument, this)), initialized(false)
    {
        GameSpyPollEvent event = {};
        event.callback = PollGameSpyService;
        constexpr unsigned short scheduledCallback = 2;
        event.type = scheduledCallback;
        event.nextDispatchTime = g_keyboardInput->GetEventStamp();
        event.service = this;
        g_keyboardInput->eventSink->CopyAndEnqueueTaggedRecord(&event);
    }

    UdpOperationContext* directory;
    bool initialized;
};

// Provides the polymorphic lifetime interface for a server query responder.
class ServerQueryService
{
public:
    virtual ~ServerQueryService();
    virtual void CopyReferencedWordToStoredSlot(const unsigned int* source) = 0;
    virtual void CopyByteToBoundedOptionSlot(int index, const unsigned char* source) = 0;
};

// Polymorphic GameSpy query responder owning query context and server information.
class GameSpyQueryResponder : public ServerQueryService
{
public:
    virtual ~GameSpyQueryResponder();
    virtual void CopyReferencedWordToStoredSlot(const unsigned int* source);
    virtual void CopyByteToBoundedOptionSlot(int index, const unsigned char* source);
    GameSpyQueryResponder() : serverInfo(), options{}
    {
        serverInfo.population = 2;
        serverInfo.gameType = 1;
        serverInfo.season = 1;
        serverInfo.fog = true;
        serverInfo.explored = true;
        serverInfo.supply = true;
        serverInfo.control = true;
        serverInfo.randomMap = true;
        serverInfo.size = 2;
        serverInfo.caves = true;
        serverInfo.tents = true;
        serverInfo.stone = true;
        serverInfo.ruins = true;
        serverInfo.outposts = true;
        serverInfo.villages = true;
        serverInfo.strongholds = true;
        serverInfo.wildlife = true;
        constexpr int queryPort = 8000;
        qr_init(&queryContext, nullptr, queryPort, "celtickings", "ck_key",
            BuildGameSpyBasicResponse, BuildGameSpyInfoResponse, BuildGameSpyRulesResponse,
            BuildEmptyGameSpyPlayerResponse, this);

        GameSpyPollEvent event = {};
        event.callback = PollGameSpyQueryService;
        constexpr unsigned short scheduledCallback = 2;
        event.type = scheduledCallback;
        event.nextDispatchTime = g_keyboardInput->GetEventStamp();
        event.service = this;
        g_keyboardInput->eventSink->CopyAndEnqueueTaggedRecord(&event);
    }

    void* queryContext;
    GameSpyServerInfo serverInfo;
    unsigned char options[8];
};

// Provisional shared polymorphic GameSpy service holding a browser handle and callback state.
struct GameSpyService
{

    void** virtualTable;
    unsigned int browserHandle;
    bool initialized;
};

// Network address and query port at the start of a GameSpy directory server entry.
struct GameSpyDirectoryServer
{

    unsigned int address;
    unsigned short port;
    short ping;
};
#pragma pack(pop)

void ReleaseGameSpyService();
