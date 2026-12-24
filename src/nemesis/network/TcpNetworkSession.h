#pragma once
#include "stl/vector.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"
#include "network/NetworkPacket.h"
#include "resource/File.h"
#include "ui/UserInput.h"

class CFile;
class CNetAddr;
class CNetGate;
class CTCPAddr;
class CTCPGate;
class NetworkPacket;
struct NetworkPacketRequest;

#pragma pack(push, 2)
class TcpAddressRetryTask : public CNetCallback, virtual public ApplicationCallback
{
public:
    virtual ~TcpAddressRetryTask();
    virtual unsigned int OnNetworkEvent(void* event);
    TcpAddressRetryTask(unsigned int* addresses, unsigned int count, unsigned int port);
    void Start();
    virtual int HandleEvent(void* event);

    unsigned int addressCount;
    CTCPAddr retryAddresses[16];
    CTCPGate* gate;
};

class TcpNetworkSession : public CNetCallback
{
public:
    virtual ~TcpNetworkSession();
    virtual unsigned int OnNetworkEvent(void* event);
    TcpNetworkSession(CNetAddr* address);
    void InitializePacketLog();
    void LogPacket(const unsigned char* data, unsigned int size);
    const char* SendPacket(int index);
    void SetPeerAddresses(const CTCPAddr* addresses, unsigned char enabledMask);
    CNetAddr* GetPeerAddress(int index);
    unsigned int FindPeerIndex(const CNetAddr* address);
    const char* SendTaggedData(unsigned char recipientMask, unsigned int tag, NetworkPacketRequest* request);
    void CollectReceivedPacketIndices(stl::vector<int>* output);
    NetworkPacket* GetReceivedPacket(int index);
    void ReleaseReceivedPacket(int index);
    const char* ReceivePacket(int index);

    CTCPAddr peerAddresses[8];
    unsigned char enabledPeerMask;
    CTCPAddr localAddress;
    CTCPGate* gate;
    const char* error;
    stl::vector<NetworkPacket*> outgoingPackets;
    stl::vector<NetworkPacket*> receivedPackets;
    CFile* packetLog;
};

// Network notification carrying its type, peer address, and packet index.
struct NetworkEvent
{

    CNetGate* sender;
    unsigned int type;
    void* data;
    unsigned long requested;
    const CNetAddr* peerAddress;
    const char* error;
    unsigned long transferred;
    int packetIndex;
};
#pragma pack(pop)

int IsLocalTcpAddress(CTCPAddr address);
const char* LogTransportFormatted(const char* format, ...);
int InitializeLocalTcpAddresses();
void DestroyLocalTcpAddresses();

extern unsigned long g_probeBytesSent;
extern char g_packetLogFormatBuffer[];
extern unsigned long g_sessionPacketSendArgument;
extern int g_handlingNetworkEvent;
extern stl::vector<CTCPAddr> g_localTcpAddresses;
extern CTCPAddr* g_localTcpAddressesEnd;
extern CTCPAddr* g_localTcpAddressesAllocationEnd;
