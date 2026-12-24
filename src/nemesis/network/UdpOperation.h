#pragma once

class GameSpyServerBrowser;
struct UdpOperationContext;
struct UdpOperationSocket;

#pragma pack(push, 2)
// UDP socket entry with additional operation bookkeeping.
struct UdpOperationSocket
{

    unsigned int socket;
    int firstOpenResetValue;
    int secondOpenResetValue;
    short addressFamily;
    unsigned short port;
    unsigned int address;
    unsigned char reserved[8];   // sockaddr_in.sin_zero; cleared with the socket array by 006f5590 and passed to sendto with the address, never used otherwise
};

// Operation context owning UDP socket entries, containers, strings, and callback settings.
struct UdpOperationContext
{

    int operationState;
    void* operationArray;
    UdpOperationSocket* sockets;
    char name[32];
    char thirdCreationText[32];
    char secondCreationText[32];
    int socketCount;
    int startupBookkeeping[2];
    void (__cdecl *callback)(UdpOperationContext*, int, GameSpyServerBrowser*);
    GameSpyServerBrowser* callbackContext;
    const char* operationText;
    unsigned char reserved[4];   // allocated by the original, never read or written
    unsigned int broadcastSocket;
    unsigned int lanQueryStartTime;
    int queryType;
    void* operationTable;
    unsigned int operationBookkeeping;
    unsigned int cryptKeyTable[256];
    unsigned int cryptFirstStack[16];
    unsigned int cryptSecondStack[16];
    unsigned int cryptThirdStack[16];
    int cryptDepth;
    unsigned int cryptFirstState;
    unsigned int cryptSecondState;
    unsigned int cryptStep;
    unsigned int cryptSeed;
    unsigned char cryptKeystream[64];
    unsigned char* cryptKeystreamPosition;
    int infoParseState;
};
#pragma pack(pop)

UdpOperationContext* CreateUdpOperationContext(const char* name, const char* text2, const char* text3, int socketCount, void (__cdecl *callback)(UdpOperationContext*, int, GameSpyServerBrowser*), unsigned int unused, GameSpyServerBrowser* callbackContext);
void DestroyUdpOperationContext(UdpOperationContext* context);
int OpenUdpOperationSockets(UdpOperationContext* context);
void StoreArgumentAndInvokeRegisteredCallback(UdpOperationContext* context, unsigned int argument);
void WaitForUdpOperation(UdpOperationContext* context);
int StartUdpOperation(UdpOperationContext* context, int asynchronous, int firstStartupArgument, int secondStartupArgument, int thirdStartupArgument);
int CreateBroadcastUdpSocket(UdpOperationContext* context);
