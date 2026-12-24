#pragma once
#include "base/TaggedRecordQueue.h"
#include "game/CommandPump.h"
#include "network/NetAddr.h"
#include "network/NetworkPacket.h"
#include "network/TcpNetworkSession.h"
#include "ui/Window.h"

class CFile;
class CTCPAddr;
class CTCPGate;
class CVXCmdPump;
class CWindow;
class NetworkPacket;
class PacketAssembly;
struct SynchronizerTickInfo;
class TaggedRecordQueue;
class TcpNetworkSession;

#pragma pack(push, 2)
// Timing, checksum and pause state for one simulation tick.
struct SynchronizerTickInfo
{
    operator unsigned int() const { return tick; }

    unsigned int tick;
    unsigned int checksum;
    unsigned int suggestedPeriod;
    unsigned int startedAt;
    unsigned int waitRequestedAt;
    unsigned int pauseRequested;
    unsigned int pauseNoticeRequested;
    unsigned int period;
    unsigned int delay;
    unsigned int latestPeerDataTime;
};

// Provisional transport synchronizer with three eight-player packet banks; minimum observed size.
class MultiplayerSynchronizer
{
public:
    MultiplayerSynchronizer(const unsigned int* addresses, CVXCmdPump* commandPump, TaggedRecordQueue* notificationQueue);
    ~MultiplayerSynchronizer();
    void BuildLocalTickPacket();
    void ReportNack(int playerIndex, const SynchronizerTickInfo* tickInfo);
    int RequestMissingTickPackets(const SynchronizerTickInfo* tickInfo, int useFullMask);
    void ProcessReceivedDatagrams();
    void HandleDatagram(NetworkPacket* packet);
    int AdvanceTick();
    int HandleEvent(int event, unsigned int tick, int sender, int regarding);
    void DropUnresponsivePeers(unsigned int tick);
    void HandleDroppedPlayers();
    unsigned int& GetTick_currentChecksum() { return currentTick.checksum; }
    void SetTick_currentChecksum(unsigned int value) { currentTick.checksum = value; }
    __declspec(property(get=GetTick_currentChecksum, put=SetTick_currentChecksum)) unsigned int currentChecksum;
    unsigned int& GetTick_suggestedTickPeriod() { return currentTick.suggestedPeriod; }
    void SetTick_suggestedTickPeriod(unsigned int value) { currentTick.suggestedPeriod = value; }
    __declspec(property(get=GetTick_suggestedTickPeriod, put=SetTick_suggestedTickPeriod)) unsigned int suggestedTickPeriod;
    unsigned int& GetTick_tickStartedAt() { return currentTick.startedAt; }
    void SetTick_tickStartedAt(unsigned int value) { currentTick.startedAt = value; }
    __declspec(property(get=GetTick_tickStartedAt, put=SetTick_tickStartedAt)) unsigned int tickStartedAt;
    unsigned int& GetTick_waitRequestedAt() { return currentTick.waitRequestedAt; }
    void SetTick_waitRequestedAt(unsigned int value) { currentTick.waitRequestedAt = value; }
    __declspec(property(get=GetTick_waitRequestedAt, put=SetTick_waitRequestedAt)) unsigned int waitRequestedAt;
    unsigned int& GetTick_pauseRequested() { return currentTick.pauseRequested; }
    void SetTick_pauseRequested(unsigned int value) { currentTick.pauseRequested = value; }
    __declspec(property(get=GetTick_pauseRequested, put=SetTick_pauseRequested)) unsigned int pauseRequested;
    unsigned int& GetTick_pauseNoticeRequested() { return currentTick.pauseNoticeRequested; }
    void SetTick_pauseNoticeRequested(unsigned int value) { currentTick.pauseNoticeRequested = value; }
    __declspec(property(get=GetTick_pauseNoticeRequested, put=SetTick_pauseNoticeRequested)) unsigned int pauseNoticeRequested;
    unsigned int& GetTick_tickPeriod() { return currentTick.period; }
    void SetTick_tickPeriod(unsigned int value) { currentTick.period = value; }
    __declspec(property(get=GetTick_tickPeriod, put=SetTick_tickPeriod)) unsigned int tickPeriod;
    unsigned int& GetTick_tickDelay() { return currentTick.delay; }
    void SetTick_tickDelay(unsigned int value) { currentTick.delay = value; }
    __declspec(property(get=GetTick_tickDelay, put=SetTick_tickDelay)) unsigned int tickDelay;
    unsigned int& GetTick_latestPeerDataTime() { return currentTick.latestPeerDataTime; }
    void SetTick_latestPeerDataTime(unsigned int value) { currentTick.latestPeerDataTime = value; }
    __declspec(property(get=GetTick_latestPeerDataTime, put=SetTick_latestPeerDataTime)) unsigned int latestPeerDataTime;
    unsigned int& GetTick_previousTickStartedAt() { return previousTick.startedAt; }
    void SetTick_previousTickStartedAt(unsigned int value) { previousTick.startedAt = value; }
    __declspec(property(get=GetTick_previousTickStartedAt, put=SetTick_previousTickStartedAt)) unsigned int previousTickStartedAt;
    unsigned int& GetTick_previousLatestPeerDataTime() { return previousTick.latestPeerDataTime; }
    void SetTick_previousLatestPeerDataTime(unsigned int value) { previousTick.latestPeerDataTime = value; }
    __declspec(property(get=GetTick_previousLatestPeerDataTime, put=SetTick_previousLatestPeerDataTime)) unsigned int previousLatestPeerDataTime;

    unsigned int primaryStateWords[4];
    unsigned int secondaryStateWords[4];
    int waitState;
    TaggedRecordQueue* eventQueue;
    CVXCmdPump* tickPayload;
    CTCPAddr localAddress;
    unsigned int localPlayerIndex;
    TcpNetworkSession* networkSession;
    SynchronizerTickInfo currentTick;
    SynchronizerTickInfo previousTick;
    PacketAssembly tickPackets[24];
    unsigned int nackRetryCount;
    unsigned int waitStartedAt;
    unsigned int lastWaitNoticeSeconds[8];
    unsigned int lastNackTicks[8];
    int eventsDisabled;
    int minTickSize;
    int maxTickSize;
    bool hasPendingByte;
    unsigned char pendingByte;
    unsigned char remotePeerMask;
};

// Packed window notification with source, arguments, timestamps, and sequence.
struct WindowEvent
{

    unsigned short sourceKind;
    unsigned int sourceId;
    unsigned short type;
    CWindow* source;
    unsigned int notificationCode;
    unsigned int firstParameter;
    unsigned int secondParameter;
    unsigned int firstStamp;
    unsigned int secondStamp;
    unsigned int sequence;
};

// Packed datagram protocol word and simulation tick.
struct TickDatagramHeader
{

    unsigned short protocol;
    unsigned int tick;
};

// Packed tagged timer record carrying the multiplayer retry callback and scheduling data.
struct MultiplayerRetryRecord
{

    unsigned short type;
    int (__cdecl *callback)(const void*);
    unsigned short secondTag;
    int secondArgument;
    unsigned int category;
    unsigned int timerKind;
    unsigned int timerArgument;
    unsigned int createdAt;
    unsigned int deadline;
    unsigned int serial;
};
#pragma pack(pop)

int LogDebugCallbackMarker(int callbackValue);
int HandleMultiplayerRetryTimer(const void* event);

extern unsigned int g_nackRetryDelayPercents[7];
extern const unsigned int kFinalRetryDelayPercent;
extern unsigned int g_initialTickPeriods[];
extern unsigned int g_initialTickPeriodCount;
extern const char* g_transportLogFilename;
extern unsigned short g_transportPort;
extern int g_networkDelayPercent;
extern int g_networkLambdaPercent;
extern int g_networkLambdaDelayPercent;
extern int g_networkBoundPercent;
extern int g_networkTickPercent;
extern int g_initialQuitTimeoutMilliseconds;
extern int g_subsequentQuitTimeoutMilliseconds;
extern int g_minNackTimeMilliseconds;
extern unsigned int g_transportDebugMessage;
extern unsigned int g_transportChecksumTable[256];
extern char g_transportLogFormatBuffer[];
extern CFile* g_transportLogStream;
extern unsigned int g_multiplayerLogStartTime;
extern unsigned int g_nackCount;
extern unsigned int g_datagramLogTickLimit;
extern int g_printNacks;
extern CTCPGate* g_transportDebugGate;
extern unsigned long g_transportLogSendArgument;
extern unsigned int g_nextTimerSerial;
extern unsigned int g_networkNotificationQueuedFlag;
