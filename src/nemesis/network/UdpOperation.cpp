#include "network/UdpOperation.h"

#include "game/ScriptEnvironment.h"
#include "network/GameSpyService.h"

namespace
{
enum UdpOperationStatus
{
    kUdpOperationSuccess = 0,
    kUdpOperationAlreadyActive = 4
};

constexpr int kServerArrayInitialCapacity = 64;
constexpr int kServerTableBucketCount = 500;
constexpr int kServerTableChainCapacity = 4;
constexpr unsigned long kPollIntervalMilliseconds = 10;

enum
{
    kUdpSocketCreationFailed = 1,
    kUdpOperationArrayCapacity = 64,
    kUdpOperationTableCapacity = 500,
    kUdpOperationTableParameter = 4,
    kUdpOperationPollMilliseconds = 10,
    kUdpOperationCallbackEvent = 1
};
}

UdpOperationContext* CreateUdpOperationContext(const char* gameName, const char* engineName, const char* secretKey, int socketCount,
    void (__cdecl *callback)(UdpOperationContext*, int, GameSpyServerBrowser*), unsigned int unused,
    GameSpyServerBrowser* callbackContext)
{
    UdpOperationContext* context = static_cast<UdpOperationContext*>(malloc(sizeof(UdpOperationContext)));
    context->operationState = 0;
    context->operationArray = ArrayNew(sizeof(void*), kServerArrayInitialCapacity, GServerFree);
    context->operationTable = TableNew2(sizeof(char*), kServerTableBucketCount, kServerTableChainCapacity,
        StringHash, StringCompare, KeyValFree);
    context->socketCount = socketCount;
    const unsigned int socketBytes = socketCount * sizeof(UdpOperationSocket);
    context->sockets = static_cast<UdpOperationSocket*>(malloc(socketBytes));
    memset(context->sockets, 0, socketBytes);
    strcpy(context->name, gameName);
    strcpy(context->secretKey, secretKey);
    strcpy(context->engineName, engineName);
    context->callbackContext = callbackContext;
    context->callback = callback;
    context->operationText = kEmptyTextLiteral;
    context->operationBookkeeping = 0;
    SocketStartUp();
    return context;
}

void DestroyUdpOperationContext(UdpOperationContext* context)
{
    ArrayFree(context->operationArray);
    TableFree(context->operationTable);
    free(context->sockets);
    free(context);
    WSACleanup();
}

int OpenUdpOperationSockets(UdpOperationContext* context)
{
    for (int opened = 0; opened < context->socketCount; ++opened)
    {
        UdpOperationSocket& entry = context->sockets[opened];
        entry.socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (entry.socket == INVALID_SOCKET)
        {
            if (opened == 0)
            {
                return kUdpSocketCreationFailed;
            }
            context->socketCount = opened;
            return kUdpOperationSuccess;
        }
        entry.firstOpenResetValue = 0;
        entry.secondOpenResetValue = 0;
    }
    return kUdpOperationSuccess;
}

void StoreArgumentAndInvokeRegisteredCallback(UdpOperationContext* context, unsigned int argument)
{
    constexpr int kStateChangedEvent = 1;
    GameSpyServerBrowser* const service = context->callbackContext;
    context->operationState = argument;
    context->callback(context, kStateChangedEvent, service);
}

void WaitForUdpOperation(UdpOperationContext* context)
{
    while (context->operationState != 0)
    {
        ServerListThink(context);
        msleep(kPollIntervalMilliseconds);
    }
}

int StartUdpOperation(UdpOperationContext* context, int asynchronous, int firstStartupArgument,
    int secondStartupArgument, int thirdStartupArgument)
{
    if (context->operationState != 0)
        return kUdpOperationAlreadyActive;

    int status = OpenUdpOperationSockets(context);
    if (status != kUdpOperationSuccess)
        return status;
    status = CreateBroadcastUdpSocket(context);
    if (status != kUdpOperationSuccess)
        return status;
    status = StartLanServerQuery(context, firstStartupArgument, secondStartupArgument, thirdStartupArgument);
    if (status != kUdpOperationSuccess)
        return status;

    context->startupBookkeeping[0] = 0;
    context->startupBookkeeping[1] = 0;
    if (!asynchronous)
        WaitForUdpOperation(context);
    return kUdpOperationSuccess;
}

int CreateBroadcastUdpSocket(UdpOperationContext* context)
{
    const BOOL enabled = TRUE;
    context->broadcastSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (context->broadcastSocket == INVALID_SOCKET)
    {
        return kUdpSocketCreationFailed;
    }
    return setsockopt(context->broadcastSocket, SOL_SOCKET, SO_BROADCAST,
        reinterpret_cast<const char*>(&enabled), sizeof(enabled)) != 0;
}
