#include "game/MultiplayerSynchronizer.h"

#include "app/Application.h"
#include "base/Logger.h"
#include "base/TaggedRecordQueue.h"
#include "game/AI.h"
#include "game/CommandPump.h"
#include "game/CommandRegistry.h"
#include "game/CommandSubmission.h"
#include "game/GameSoundManager.h"
#include "game/GameTime.h"
#include "game/MultiplayerGame.h"
#include "game/PlayerCommand.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "network/NetAddr.h"
#include "network/NetGate.h"
#include "network/NetworkPacket.h"
#include "network/TcpNetworkSession.h"
#include "resource/File.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SelectionController.h"
#include "world/MapFileCodec.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int kPlayerCount = 8;
constexpr unsigned int kPacketBankCount = 3;
constexpr unsigned int kRetryNotification = 0x1922add6;
constexpr unsigned int kRetryTimer = 2;
constexpr int kRetryEvent = 5;
constexpr unsigned int kInvalidTick = ~0u;
constexpr unsigned int kTickBufferSize = 0x5000;
constexpr unsigned int kMaximumReportedDelay = 0xffff;

Logger* GetTransportLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

const unsigned int kInitialTickTimingMilliseconds = 1000;
const int kDefaultMinTickSize = 100;
const int kDefaultMaxTickSize = 2000;
const unsigned int kSectionIndexSize = 32;
const unsigned int kEntryIndexSize = 128;
const int kTransportLogOpenMode = 14;

void LogTransportProblem(const char* message)
{
    if (!GetTransportLogger()->reportInvalidThread)
        return;

    LogFormatted(GetTransportLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetTransportLogger(), message);
}

void BuildTransportChecksumTable()
{
    const unsigned int feedbackBit = 0x08000000;
    const unsigned int checksumPolynomial = 0x04c11db7;
    for (unsigned int index = 0; index < 256; ++index)
    {
        unsigned int checksum = index << 24;
        for (int bit = 0; bit < 8; ++bit)
        {
            const bool applyFeedback = (checksum & feedbackBit) != 0;
            checksum <<= 1;
            if (applyFeedback)
                checksum ^= checksumPolynomial;
        }
        g_transportChecksumTable[index] = checksum;
    }
}

void OpenTransportDebugGate()
{
    g_transportDebugGate = new CTCPGate(1);
    g_transportDebugGate->SetCallbackFunction(LogDebugCallbackMarker, g_transportDebugMessage);
    g_transportDebugGate->SetEventMask(3);
    if (!g_transportDebugGate)
        return;

    for (unsigned int peer = 0; peer < g_localTcpAddresses.size(); ++peer)
    {
        g_transportDebugGate->Send(&g_transportDebugMessage, sizeof(g_transportDebugMessage),
                                  &g_transportLogSendArgument, &g_localTcpAddresses[peer], 0);
    }
}

SynchronizerTickInfo MakeInitialTickInfo()
{
    SynchronizerTickInfo info = {0, 0, kInitialTickTimingMilliseconds, kInitialTickTimingMilliseconds,
                                kInitialTickTimingMilliseconds, 0, 0, 0, 0, 0};
    return info;
}

void ReadTransportSettings(IniConfiguration& settings)
{
    int setting = g_transportPort;
    settings.ReadInteger("Network", "TransPort", &setting);
    g_transportPort = static_cast<unsigned short>(setting);

    setting = static_cast<int>(g_datagramLogTickLimit);
    settings.ReadInteger("Network", "DebugDumpTick", &setting);
    g_datagramLogTickLimit = static_cast<unsigned int>(setting);
    settings.ReadInteger("Network", "DelayPercent", &g_networkDelayPercent);
    settings.ReadInteger("Network", "LambdaPercent", &g_networkLambdaPercent);
    settings.ReadInteger("Network", "LambdaDelayPercent", &g_networkLambdaDelayPercent);
    settings.ReadInteger("Network", "BoundPercent", &g_networkBoundPercent);
    settings.ReadInteger("Network", "PrintNacks", &g_printNacks);
    settings.ReadInteger("Network", "TickPercent", &g_networkTickPercent);
    settings.ReadInteger("Network", "mSecondsBeforeQuitInitial", &g_initialQuitTimeoutMilliseconds);
    settings.ReadInteger("Network", "mSecondsBeforeQuitSubsequent", &g_subsequentQuitTimeoutMilliseconds);
    settings.ReadInteger("Network", "MinNackTime", &g_minNackTimeMilliseconds);
}

constexpr unsigned int kMillisecondsPerSecond = 1000;
const unsigned int kChecksumBytes = sizeof(unsigned short);

// Fields of a tick packet that precede the player's commands.
struct TickPacketHeader
{
    unsigned int checksum;
    unsigned short suggestedPeriod;
    unsigned char pauseRequested;
    unsigned short excessDelay;
};

unsigned short ComputeTransportChecksum(const unsigned char* data, unsigned int size)
{
    unsigned int checksum = ~0u;
    for (unsigned int index = 0; index < size; ++index)
        checksum = (checksum << 8) ^ g_transportChecksumTable[(checksum >> 24) ^ data[index]];
    checksum = ~checksum;
    return static_cast<unsigned short>((checksum >> 16) ^ checksum);
}

const unsigned int kPeerCount = 8;
const unsigned int kTickPacketBankCount = 3;
const unsigned int kPercent = 100;
const unsigned int kNoPlayer = ~0u;
const unsigned int kTickPacketTrailerSize = 2;

enum SynchronizerEvent
{
    TickPacketReceived = 0,
    NackReceived = 2,
    DatagramRejected = 3
};

void ClearTickPacket(PacketAssembly& packet)
{
    packet.fragments.clear();
    delete[] packet.packetData;
    packet.packetData = nullptr;
    packet.packetSize = 0;
    packet.assemblyMarker = 0;
    packet.assemblyState = 0;
}

const unsigned int kTickBankCount = 3;
const unsigned int kMinTickPacketSize = 7;
const unsigned char kPauseRequestedFlag = 1;
const unsigned short kClearedRecordTag = 0;
const unsigned short kCallbackRecordTag = 2;

// What a peer states about its own tick at the start of its tick packet.
struct PeerTickReport
{
    unsigned int checksum;
    unsigned short suggestedPeriod;
    unsigned char flags;
};

struct TickTiming
{
    unsigned int period;
    unsigned int suggestedPeriod;
    unsigned int delay;
};

bool IsPlayerInMask(unsigned int playerMask, unsigned int playerIndex)
{
    return (playerMask & (1u << playerIndex)) != 0;
}

PacketAssembly* GetTickBank(PacketAssembly* tickPackets, unsigned int tick)
{
    return &tickPackets[(tick % kTickBankCount) * kPlayerCount];
}

// Compares by distance, so that it stays right when the millisecond clock wraps around.
bool IsLater(unsigned int time, unsigned int reference)
{
    return time - reference < reference - time;
}

void ReadReport(CVXPersistStream& stream, PeerTickReport& report)
{
    stream.SerializeInt(&report.checksum, nullptr);
    stream.SerializeUShort(&report.suggestedPeriod, nullptr);
    stream.SerializeUChar(&report.flags, nullptr);
}

void QueueCommands(CVXPersistStream& stream, CFile& input, unsigned int commandsEnd, CVXCmdPump& commandPump,
    unsigned int logTime, unsigned int tick, unsigned int address)
{
    while (input.GetPosition() < commandsEnd)
    {
        CVXCmdBase* command = nullptr;
        if (g_commandCatalog->TransferIndexedObject(&stream, &command))
        {
            LogTransportFormatted("%10d - BAD COMMAND READ FROM STREAM - tick %d - %d.%d.%d.%d\n", logTime, tick,
                address >> 24, (address >> 16) & 0xff, (address >> 8) & 0xff, address & 0xff);
            continue;
        }
        commandPump.QueueNetCommand(command);
    }
}

// Fills the report, queues the commands of the packet and returns when the peer had its data ready.
unsigned int ReadTickPacket(PacketAssembly& packet, PeerTickReport& report, CVXCmdPump& commandPump,
    unsigned int logTime, unsigned int tick, unsigned int address)
{
    CBufFile* input = new CBufFile(packet.packetData, packet.packetSize);
    CVXPersistStreamLoad stream;
    stream.AttachStream(input, true);
    ReadReport(stream, report);
    packet.assemblyMarker = report.flags;

    unsigned short realtimeDelay;
    stream.SerializeUShort(&realtimeDelay, nullptr);
    const unsigned int dataTime = packet.assemblyState - realtimeDelay;
    LogTransportFormatted("%10d - PEER DELAY - tick %d - %d.%d.%d.%d - realtime delay %u \n", logTime, tick,
        address >> 24, (address >> 16) & 0xff, (address >> 8) & 0xff, address & 0xff,
        static_cast<unsigned int>(realtimeDelay));

    QueueCommands(stream, *input, packet.packetSize - kTickPacketTrailerSize, commandPump, logTime, tick, address);
    stream.Close();
    return dataTime;
}

unsigned int ChooseTickPeriod(unsigned int currentPeriod, unsigned int longestSuggestion,
    unsigned int minPeriod, unsigned int maxPeriod)
{
    const unsigned int targetPeriod = g_networkTickPercent * longestSuggestion / kPercent;
    const unsigned int period = ((kPercent - g_networkLambdaPercent) * currentPeriod
        + targetPeriod * g_networkLambdaPercent) / kPercent;
    if (period < minPeriod)
    {
        return minPeriod;
    }
    return stl::min(period, maxPeriod);
}

unsigned int ChooseTickDelay(unsigned int currentDelay, unsigned int ownSuggestion,
    unsigned int shortestSuggestion, unsigned int period)
{
    const unsigned int lead = ownSuggestion - ownSuggestion / 5 - shortestSuggestion;
    const unsigned int targetDelay = lead * g_networkDelayPercent / kPercent;
    const unsigned int delay = (targetDelay * g_networkLambdaDelayPercent
        + (kPercent - g_networkLambdaDelayPercent) * currentDelay) / kPercent;
    return stl::min(delay, period / 2);
}

TickTiming ChooseTickTiming(const SynchronizerTickInfo& finishedTick, const PeerTickReport* reports,
    unsigned int minPeriod, unsigned int maxPeriod)
{
    TickTiming timing = {};
    if (finishedTick.tick < g_initialTickPeriodCount)
    {
        timing.period = g_initialTickPeriods[finishedTick.tick];
        timing.suggestedPeriod = timing.period;
        return timing;
    }

    unsigned int shortestSuggestion = finishedTick.suggestedPeriod;
    unsigned int longestSuggestion = finishedTick.suggestedPeriod;
    for (unsigned int peer = 0; peer < kPlayerCount; ++peer)
    {
        const unsigned int suggestion = reports[peer].suggestedPeriod;
        if (suggestion)
        {
            shortestSuggestion = stl::min(shortestSuggestion, suggestion);
            longestSuggestion = stl::max(longestSuggestion, suggestion);
        }
    }
    timing.suggestedPeriod = finishedTick.latestPeerDataTime - finishedTick.startedAt + 1;
    timing.period = ChooseTickPeriod(finishedTick.period, longestSuggestion, minPeriod, maxPeriod);
    timing.delay = ChooseTickDelay(finishedTick.delay, finishedTick.suggestedPeriod, shortestSuggestion, timing.period);
    return timing;
}

unsigned int CollectPauseRequests(const PacketAssembly* packets, unsigned int peerMask)
{
    unsigned int requestingPlayers = 0;
    for (unsigned int peer = 0; peer < kPlayerCount; ++peer)
    {
        if (IsPlayerInMask(peerMask, peer) && (packets[peer].assemblyMarker & kPauseRequestedFlag))
        {
            requestingPlayers |= 1u << peer;
        }
    }
    return requestingPlayers;
}

void CancelRetryTimers(TaggedRecordQueue& queue)
{
    const int retryCallback = reinterpret_cast<int>(&HandleMultiplayerRetryTimer);
    for (unsigned int index = 1; index <= queue.records.count; ++index)
    {
        if (queue.GetIndexedRecord(index)->leadingTag == kCallbackRecordTag
            && queue.GetIndexedRecord(index)->leadingArgument == retryCallback)
        {
            queue.GetIndexedRecord(index)->leadingTag = kClearedRecordTag;
        }
    }
}

constexpr int kSignedPlayerCount = 8;
constexpr unsigned int kTimerCallbackTag = 2;
constexpr unsigned int kRetryTimerCategory = 0x1922add6;
constexpr unsigned int kRetryTimerEvent = 2;
constexpr unsigned int kRetryPercentScale = 100;
constexpr unsigned int kRetryScheduleLength = 7;
constexpr unsigned int kFullMaskRetryThreshold = 3;
constexpr unsigned int kInitialTimeoutLastTick = 5;
constexpr unsigned int kAddressOctetMask = 255;
constexpr int kWaitingForTickPackets = 1;
constexpr int kLocalPlayerSubject = -1;
constexpr unsigned int kDesynchronizationPayloadSize = 7;

enum
{
    DataReceived = 0,
    Desynchronization = 3,
    TickDue = 4,
    RetryDue = 5
};

bool HasAllTickPackets(const MultiplayerSynchronizer& synchronizer, unsigned int peerMask)
{
    for (int playerIndex = 0; playerIndex < kSignedPlayerCount; ++playerIndex)
    {
        const unsigned int packetIndex = synchronizer.currentTick.tick % kPacketBankCount * kSignedPlayerCount
            + playerIndex;
        if ((peerMask & (1u << playerIndex)) && !synchronizer.tickPackets[packetIndex].packetData)
        {
            return false;
        }
    }
    return true;
}

union TimerCallbackArgument
{
    int value;
    int (__cdecl *callback)(const void*);
};

#pragma pack(push, 1)
struct RetryTimerRecord
{
    unsigned short leadingTag;
    int (__cdecl *callback)(const void*);
    unsigned short secondTag;
    int secondArgument;
    int category;
    unsigned int timerEvent;
    unsigned int timerContext;
    unsigned int timestamp;
    unsigned int orderingKey;
    unsigned int secondaryOrderingKey;
};
#pragma pack(pop)

bool IsRetryCallback(int value)
{
    TimerCallbackArgument argument;
    argument.value = value;
    return argument.callback == HandleMultiplayerRetryTimer;
}

void EnqueueRetryTimer(TaggedRecordQueue* queue, unsigned int delay)
{
    RetryTimerRecord timer;
    timer.leadingTag = kTimerCallbackTag;
    timer.timerEvent = kRetryTimerEvent;
    timer.secondaryOrderingKey = g_nextTimerSerial++;
    timer.secondTag = 0;
    timer.category = kRetryTimerCategory;
    timer.timerContext = 0;
    timer.callback = HandleMultiplayerRetryTimer;
    timer.timestamp = g_keyboardInput->GetEventStamp();
    timer.orderingKey = timer.timestamp + delay;
    queue->CopyAndEnqueueTaggedRecord(&timer);
}

void WriteTransportAddress(unsigned long address)
{
    if (!g_transportLogStream)
    {
        return;
    }
    const int length = sprintf(g_transportLogFormatBuffer, "%d.%d.%d.%d",
        address >> 24, (address >> 16) & kAddressOctetMask,
        (address >> 8) & kAddressOctetMask, address & kAddressOctetMask);
    g_transportLogStream->Write(g_transportLogFormatBuffer, length, nullptr);
}

enum MultiplayerEvent
{
    TickDataReceived = 0,
    TickPacketRequested = 2,
    SynchronizationFailed = 3,
    TickAdvanceRequested = 4,
    RetryTimerExpired = 5
};

const int kConnectedPlayerState = 1;

bool HasAllTickPackets(const PacketAssembly* packets, unsigned char peerMask)
{
    for (unsigned int playerIndex = 0; playerIndex < kPlayerCount; ++playerIndex)
    {
        if ((peerMask & (1u << playerIndex)) && !packets[playerIndex].packetData)
        {
            return false;
        }
    }
    return true;
}

const int kHumanPlayerState = 1;
const unsigned int kPlayerDroppedSoundPriority = 300;
const unsigned int kInterfaceSoundCategory = 8;
const unsigned int kFullVolume = 100;
}

int LogDebugCallbackMarker(int callbackValue)
{
    LogFormatted(GetTransportLogger(), "\n>>.debbug.callback.<<\n");
    return 0;
}

// Compiler gap: not proven equal to the original (different: 264 of 267 trials agree. First difference: memory at 0x25161e0: original leaves 0x10024600, rebuilt leaves 0x004263c8). The game runs the original machine code for this function.
MultiplayerSynchronizer::MultiplayerSynchronizer(const unsigned int* addresses, CVXCmdPump* commandPump,
                                                 TaggedRecordQueue* notificationQueue)
    : primaryStateWords{}, secondaryStateWords{},
      currentTick(MakeInitialTickInfo()), previousTick(MakeInitialTickInfo()),
      tickPackets{}, minTickSize(kDefaultMinTickSize), maxTickSize(kDefaultMaxTickSize)
{
    IniFile configFile(kSectionIndexSize, kEntryIndexSize, g_memoryPointerPool, 0);
    if (configFile.LoadFromFile("Config.ini"))
    {
        LogTransportProblem("Network transport can not read Configuration settings");
        return;
    }

    IniConfiguration& settings = *configFile.GetConfiguration();
    settings.ReadInteger("NetWork", "MinTickSize", &minTickSize);
    settings.ReadInteger("NetWork", "MaxTickSize", &maxTickSize);
    ReadTransportSettings(settings);
    int debugGateEnabled = 0;
    settings.ReadInteger("Network", "FWDebugEnable", &debugGateEnabled);
    int logEnabled = 0;
    settings.ReadInteger("Network", "Log", &logEnabled);
    BuildTransportChecksumTable();

    eventQueue = notificationQueue;
    tickPayload = commandPump;
    nackRetryCount = 0;
    waitStartedAt = 0;
    waitState = 0;
    for (unsigned int player = 0; player < kPlayerCount; ++player)
    {
        lastNackTicks[player] = kInvalidTick;
        lastWaitNoticeSeconds[player] = 0;
    }

    CTCPAddr ownAddress;
    bool hasOwnAddress = false;
    CTCPAddr peerAddresses[kPlayerCount];
    unsigned char peerMask = 0;
    for (unsigned int player = 0; player < kPlayerCount; ++player)
    {
        if (!addresses[player])
            continue;

        CTCPAddr playerAddress(addresses[player], g_transportPort);
        if (!IsLocalTcpAddress(static_cast<const CNetAddr&>(playerAddress)))
        {
            g_localTcpAddresses.push_back(playerAddress);
            peerAddresses[player].CNetAddr::Assign(&playerAddress);
            peerMask |= 1u << player;
        }
        else if (hasOwnAddress)
        {
            LogTransportProblem("Local address already assigned");
        }
        else
        {
            hasOwnAddress = true;
            ownAddress.CNetAddr::Assign(&playerAddress);
            localPlayerIndex = player;
        }
    }

    localAddress.CNetAddr::Assign(&ownAddress);
    networkSession = new TcpNetworkSession(&ownAddress);
    networkSession->SetPeerAddresses(peerAddresses, peerMask);
    remotePeerMask = peerMask;

    char addressText[128];
    FormatSocketAddress(&localAddress.addressFamily, addressText, sizeof(addressText));
    *strchr(addressText, ':') = 0;
    AppendDebugOutputPathComponent(stl::string(addressText));

    if (debugGateEnabled)
        OpenTransportDebugGate();
    if (logEnabled)
        g_transportLogStream = g_openFile(g_transportLogFilename, kTransportLogOpenMode, nullptr);
    if (networkSession)
        eventsDisabled = 0;
}

MultiplayerSynchronizer::~MultiplayerSynchronizer()
{
    unsigned int now = g_keyboardInput->GetEventStamp();
    int elapsed = static_cast<int>(now - g_multiplayerLogStartTime);
    float rate = static_cast<float>(
        (static_cast<double>(g_nackCount) * kNoiseSelectionAndRateMultiplier) / elapsed);
    LogTransportFormatted("**********************************\n");
    LogTransportFormatted("nacks: %u,  (per second: %f)\n", g_nackCount, static_cast<double>(rate));
    LogTransportFormatted("**********************************\n");

    if (g_transportDebugGate)
    {
        delete g_transportDebugGate;
        g_transportDebugGate = nullptr;
    }
    if (networkSession)
    {
        delete networkSession;
        networkSession = nullptr;
    }
    if (g_transportLogStream)
    {
        delete g_transportLogStream;
        g_transportLogStream = nullptr;
    }
}

void MultiplayerSynchronizer::BuildLocalTickPacket()
{
    PacketAssembly& packet = tickPackets[localPlayerIndex + (currentTick.tick % kPacketBankCount) * kPlayerCount];
    if (packet.packetData)
        return;

    TickPacketHeader header = {};
    header.checksum = currentTick.checksum;
    header.suggestedPeriod = static_cast<unsigned short>(currentTick.suggestedPeriod);
    header.pauseRequested = currentTick.pauseRequested != 0;
    const unsigned int allowance = previousTick.period + previousTick.delay;
    const unsigned int elapsed = previousTick.waitRequestedAt - previousTick.startedAt;
    if (currentTick.tick >= g_initialTickPeriodCount && elapsed > allowance)
        header.excessDelay = static_cast<unsigned short>(stl::min(elapsed - allowance, kMaximumReportedDelay));

    unsigned char buffer[kTickBufferSize];
    CBufFile* stream = new CBufFile(buffer, kTickBufferSize - kChecksumBytes);
    CVXPersistStreamSave serializer;
    serializer.stream = stream;
    serializer.ownsStream = true;
    CVXPersistStream& output = serializer;
    output.SerializeInt(&header.checksum, nullptr);
    output.SerializeUShort(&header.suggestedPeriod, nullptr);
    output.SerializeUChar(&header.pauseRequested, nullptr);
    serializer.SerializeUShort(&header.excessDelay, nullptr);
    tickPayload->SerializeCurrentPlayerCommands(&serializer);
    unsigned int size = stream->GetPosition();
    serializer.Close();

    const unsigned short checksum = ComputeTransportChecksum(buffer, size);
    memcpy(buffer + size, &checksum, sizeof(checksum));
    size += kChecksumBytes;
    unsigned char* data = new unsigned char[size];
    memcpy(data, buffer, size);
    packet.packetData = data;
    packet.packetSize = size;
}

void MultiplayerSynchronizer::ReportNack(int playerIndex, const SynchronizerTickInfo* tickInfo)
{
    if (lastNackTicks[playerIndex] != tickInfo->tick)
    {
        lastWaitNoticeSeconds[playerIndex] = 0;
        lastNackTicks[playerIndex] = tickInfo->tick;
    }
    if (playerIndex >= 16)
        return;

    PlayerState* player = &g_game->players[playerIndex];
    if (!player)
        return;

    unsigned int now = g_keyboardInput->GetEventStamp();
    LogTransportFormatted("%10d - NACK SEND   - tick %d - ", now - g_multiplayerLogStartTime, tickInfo->tick);
    CTCPAddr* peer = static_cast<CTCPAddr*>(networkSession->GetPeerAddress(playerIndex));
    unsigned int address = peer->GetIPAddress();
    if (g_transportLogStream)
    {
        int length = sprintf(g_transportLogFormatBuffer, "%d.%d.%d.%d",
            address >> 24, (address >> 16) & 255, (address >> 8) & 255, address & 255);
        g_transportLogStream->Write(g_transportLogFormatBuffer, length, nullptr);
    }
    LogTransportFormatted(kDumpLineBreak);

    unsigned int totalDelay = 0;
    for (unsigned int attempt = 0; attempt < nackRetryCount; ++attempt)
    {
        unsigned int percent = attempt < 7 ? g_nackRetryDelayPercents[attempt] : kFinalRetryDelayPercent;
        unsigned int delay = ((tickInfo->delay + tickInfo->period) * percent) / 100;
        totalDelay += stl::max(delay, static_cast<unsigned int>(g_minNackTimeMilliseconds));
    }

    unsigned int seconds = totalDelay / kMillisecondsPerSecond;
    bool notify = seconds == 3 || seconds == 6 || seconds == 11;
    if (!notify && (totalDelay <= 15000 || seconds % 5 != 0))
        return;
    if (lastWaitNoticeSeconds[playerIndex] == seconds)
        return;
    lastWaitNoticeSeconds[playerIndex] = seconds;

    char text[2048];
    char* message = TranslateFormat(g_gameLocalization, text, "Waiting for player %s1 (%d2)", player->name, seconds);
    PrintConsoleFormatted(g_game->console, message);
}

int MultiplayerSynchronizer::RequestMissingTickPackets(const SynchronizerTickInfo* tickInfo, int useFullMask)
{
    unsigned char enabledMask = networkSession->enabledPeerMask;
    if (!enabledMask)
    {
        return 0;
    }

    ++g_nackCount;
    if (g_printNacks)
    {
        PrintConsoleFormatted(g_game->console, "%u", g_nackCount);
    }

    for (unsigned int peer = 0; peer < kPeerCount; ++peer)
    {
        if (!(enabledMask & (1u << peer)) ||
            tickPackets[peer + (tickInfo->tick % kTickPacketBankCount) * kPeerCount].packetData)
        {
            continue;
        }

        unsigned char nackTarget = static_cast<unsigned char>(peer);
        NetworkPacketRequest request = {};
        request.nackHeader = &nackTarget;
        ReportNack(peer, tickInfo);
        unsigned char recipientMask = useFullMask ? enabledMask : static_cast<unsigned char>(1u << peer);
        networkSession->SendTaggedData(recipientMask, tickInfo->tick, &request);
    }
    return 0;
}

void MultiplayerSynchronizer::ProcessReceivedDatagrams()
{
    stl::vector<int> packetIndices;
    networkSession->CollectReceivedPacketIndices(&packetIndices);
    int count = static_cast<int>(packetIndices.size());
    for (int index = 0; index < count; ++index)
    {
        NetworkPacket* packet = networkSession->GetReceivedPacket(index);
        if (packet)
        {
            HandleDatagram(packet);
        }
    }
    for (int index = 0; index < count; ++index)
    {
        networkSession->ReleaseReceivedPacket(packetIndices[index]);
    }
}

void MultiplayerSynchronizer::HandleDatagram(NetworkPacket* packet)
{
    if (!packet->header)
    {
        return;
    }

    unsigned int peer = networkSession->FindPeerIndex(&packet->sourceAddress);
    unsigned int now = g_keyboardInput->GetEventStamp();
    if (currentTick < g_datagramLogTickLimit)
    {
        unsigned int address = packet->sourceAddress.GetIPAddress();
        unsigned int port = static_cast<unsigned short>(packet->sourceAddress.GetPort());
        LogFormatted(GetTransportLogger(), "============= datagram ==============\n");
        LogFormatted(GetTransportLogger(), "========= from: %d.%d.%d.%d:%d =========\n",
            address >> 24, (address >> 16) & 255, (address >> 8) & 255, address & 255, port);
        for (int index = 0; index < 4; ++index)
        {
            LogFormatted(GetTransportLogger(), "%c", static_cast<unsigned int>(packet->data[index]));
        }
        LogFormatted(GetTransportLogger(), "...\n=====================================\n");
    }

    const TickDatagramHeader* header = reinterpret_cast<const TickDatagramHeader*>(packet->header);
    unsigned int tick = header->tick;
    if (tick != previousTick && tick != currentTick && tick != currentTick + 1)
    {
        return;
    }
    if (packet->packetMarker)
    {
        HandleEvent(DatagramRejected, kNoPlayer, kNoPlayer, kNoPlayer);
        return;
    }

    if (!packet->answerHeader)
    {
        if (tick == currentTick && packet->payload)
        {
            tickPackets[peer + (tick % kTickPacketBankCount) * kPeerCount].assemblyState = now;
        }
    }
    else if (tick == currentTick)
    {
        PacketAssembly& assembly = tickPackets[peer + (tick % kTickPacketBankCount) * kPeerCount];
        unsigned int estimatedArrival = previousLatestPeerDataTime - previousTickStartedAt + tickStartedAt;
        unsigned int recordedArrival = assembly.assemblyState;
        if (recordedArrival - estimatedArrival <= estimatedArrival - recordedArrival)
        {
            estimatedArrival = recordedArrival;
        }
        assembly.assemblyState = estimatedArrival;
    }

    if (packet->nackHeader)
    {
        HandleEvent(NackReceived, header->tick, peer, *packet->nackHeader);
        return;
    }
    if (packet->answerHeader)
    {
        peer = *packet->answerHeader;
    }

    tickPackets[peer + (header->tick % kTickPacketBankCount) * kPeerCount].AcceptFragment(
        reinterpret_cast<const PacketFragmentInput*>(&packet->header));
    HandleEvent(TickPacketReceived, header->tick, peer, kNoPlayer);
}

int MultiplayerSynchronizer::AdvanceTick()
{
    const unsigned int now = g_keyboardInput->GetEventStamp();
    if (currentTick.tick == 0)
    {
        g_multiplayerLogStartTime = now;
    }
    const unsigned int logTime = now - g_multiplayerLogStartTime;

    GameTime& gameTime = g_game->gameTime;
    if (gameTime.gameTime != gameTime.gameTimeTickEnd - 1 && !gameTime.paused && !gameTime.IsTickLimitExceeded())
    {
        LogTransportFormatted(">>>ADVANCE TICK CALLED IN WRONG TIME.\n The game *will* desinc.<<<\n");
    }

    PeerTickReport reports[kPlayerCount] = {};
    unsigned int latestDataTime = currentTick.startedAt;
    if (previousTick.tick != 0)
    {
        const unsigned int peerMask = networkSession->enabledPeerMask;
        PacketAssembly* packets = GetTickBank(tickPackets, currentTick.tick);
        for (unsigned int peer = 0; peer < kPlayerCount; ++peer)
        {
            PacketAssembly& packet = packets[peer];
            if (!IsPlayerInMask(peerMask, peer) || !packet.packetData)
            {
                continue;
            }
            if (packet.packetSize < kMinTickPacketSize)
            {
                ClearTickPacket(packet);
                continue;
            }

            const unsigned int address = static_cast<CTCPAddr*>(networkSession->GetPeerAddress(peer))->GetIPAddress();
            const unsigned int dataTime =
                ReadTickPacket(packet, reports[peer], *tickPayload, logTime, currentTick.tick, address);
            if (IsLater(dataTime, latestDataTime))
            {
                latestDataTime = dataTime;
            }
        }
    }
    currentTick.latestPeerDataTime = latestDataTime;

    const unsigned int checksum = g_gameHashes.GetCombinedHash();
    const TickTiming timing = ChooseTickTiming(currentTick, reports, minTickSize, maxTickSize);
    const unsigned int pausingPeers =
        CollectPauseRequests(GetTickBank(tickPackets, previousTick.tick), networkSession->enabledPeerMask);

    const SynchronizerTickInfo completedTick = previousTick;
    previousTick = currentTick;
    ++currentTick.tick;
    currentTick.checksum = checksum;
    currentTick.suggestedPeriod = timing.suggestedPeriod;
    currentTick.startedAt = now;
    currentTick.waitRequestedAt = now;
    currentTick.pauseRequested = hasPendingByte != 0;
    currentTick.pauseNoticeRequested = pendingByte != 0;
    currentTick.period = timing.period;
    currentTick.delay = timing.delay;
    currentTick.latestPeerDataTime = now;
    LogTransportFormatted("===========================================\n");
    LogTransportFormatted("%10d - AdvanceTick - tick %d - pts. %d - sug. %d - del. %d \n", logTime, currentTick.tick,
        timing.period, timing.suggestedPeriod, timing.delay);
    hasPendingByte = false;

    if (networkSession->enabledPeerMask)
    {
        BuildLocalTickPacket();
        const PacketAssembly& localPacket = GetTickBank(tickPackets, currentTick.tick)[localPlayerIndex];
        NetworkPacketRequest request = {};
        request.payload = localPacket.packetData;
        request.payloadSize = localPacket.packetSize;
        const char* error =
            networkSession->SendTaggedData(networkSession->enabledPeerMask, currentTick.tick, &request);
        if (error)
        {
            return reinterpret_cast<int>(error);
        }
    }

    if (g_game->IsPaused())
    {
        tickPayload->FlushLocalCommands();
    }
    else
    {
        tickPayload->Tick();
    }
    if (completedTick.pauseRequested || pausingPeers)
    {
        g_game->SetPaused(!g_game->IsPaused());
        if (!completedTick.pauseRequested || completedTick.pauseNoticeRequested)
        {
            PrintPauseNotifications(pausingPeers);
        }
    }
    g_game->gameTime.BeginTick(timing.period, timing.delay);

    if (completedTick.tick > 1)
    {
        const unsigned int peerMask = networkSession->enabledPeerMask;
        for (unsigned int peer = 0; peer < kPlayerCount; ++peer)
        {
            if (IsPlayerInMask(peerMask, peer) && reports[peer].checksum != previousTick.checksum)
            {
                ReportDesync(completedTick.tick, previousTick.checksum, reports[peer].checksum);
                return 0;
            }
        }
    }

    nackRetryCount = 0;
    PacketAssembly* completedPackets = GetTickBank(tickPackets, completedTick.tick);
    for (unsigned int peer = 0; peer < kPlayerCount; ++peer)
    {
        ClearTickPacket(completedPackets[peer]);
    }
    CancelRetryTimers(*eventQueue);
    waitState = 0;
    return 0;
}

int MultiplayerSynchronizer::HandleEvent(int event, unsigned int tick, int sender, int regarding)
{
    if (eventsDisabled)
    {
        return 0;
    }

    switch (event)
    {
    case DataReceived:
    {
        CTCPAddr* peerAddress = static_cast<CTCPAddr*>(networkSession->GetPeerAddress(sender));
        const unsigned long address = peerAddress->GetIPAddress();
        const unsigned int now = g_keyboardInput->GetEventStamp();
        LogTransportFormatted("%10d - DATA RECVD. - tick %d - %d.%d.%d.%d \n",
            now - g_multiplayerLogStartTime, tick, address >> 24, (address >> 16) & kAddressOctetMask,
            (address >> 8) & kAddressOctetMask, address & kAddressOctetMask);
        if (networkSession && !HasAllTickPackets(*this, networkSession->enabledPeerMask))
        {
            return 0;
        }
        if (waitState == kWaitingForTickPackets)
        {
            return AdvanceTick();
        }
        return 0;
    }
    case NackReceived:
    {
        if (tick != currentTick.tick && tick != previousTick)
        {
            return 0;
        }
        if (regarding == kLocalPlayerSubject)
        {
            regarding = localPlayerIndex;
        }
        if (regarding < 0 || regarding >= kSignedPlayerCount || sender < 0 || sender >= kSignedPlayerCount)
        {
            return 0;
        }

        const unsigned long senderAddress =
            static_cast<CTCPAddr*>(networkSession->GetPeerAddress(sender))->GetIPAddress();
        const unsigned long subjectAddress =
            static_cast<CTCPAddr*>(networkSession->GetPeerAddress(regarding))->GetIPAddress();
        unsigned int now = g_keyboardInput->GetEventStamp();
        LogTransportFormatted(
            "%10d - NACK RECVD. - tick %d - FROM %d.%d.%d.%d (%d) - REGARDING - %d.%d.%d.%d (%d)\n",
            now - g_multiplayerLogStartTime, tick,
            senderAddress >> 24, (senderAddress >> 16) & kAddressOctetMask,
            (senderAddress >> 8) & kAddressOctetMask, senderAddress & kAddressOctetMask, sender,
            subjectAddress >> 24, (subjectAddress >> 16) & kAddressOctetMask,
            (subjectAddress >> 8) & kAddressOctetMask, subjectAddress & kAddressOctetMask, regarding);

        PacketAssembly& packet = tickPackets[tick % kPacketBankCount * kSignedPlayerCount + regarding];
        if (!packet.packetData)
        {
            return 0;
        }
        now = g_keyboardInput->GetEventStamp();
        LogTransportFormatted("%10d - DATA SENDRP - tick %d - ", now - g_multiplayerLogStartTime, tick);
        WriteTransportAddress(senderAddress);
        LogTransportFormatted(" - REGARDING - ");
        WriteTransportAddress(subjectAddress);
        LogTransportFormatted(kDumpLineBreak);

        unsigned char subject = static_cast<unsigned char>(regarding);
        NetworkPacketRequest request;
        request.payload = packet.packetData;
        request.payloadSize = packet.packetSize;
        request.answerHeader = &subject;
        request.header = nullptr;
        request.controlHeader = nullptr;
        request.continuationHeader = nullptr;
        request.nackHeader = nullptr;
        request.packetMarker = false;
        return reinterpret_cast<int>(networkSession->SendTaggedData(
            static_cast<unsigned char>(1u << sender), tick, &request));
    }
    case TickDue:
    {
        if (waitState)
        {
            return 0;
        }
        if (currentTick.tick == 0)
        {
            return AdvanceTick();
        }
        currentTick.waitRequestedAt = g_keyboardInput->GetEventStamp();
        if (HasAllTickPackets(*this, networkSession->enabledPeerMask))
        {
            return AdvanceTick();
        }
        const int requestResult = RequestMissingTickPackets(&currentTick, 0);
        const unsigned int period = currentTick.period;
        const unsigned int tickDelay = currentTick.delay;
        nackRetryCount = 0;
        waitStartedAt = currentTick.waitRequestedAt;
        const unsigned int retryDelay = (period + tickDelay) * g_nackRetryDelayPercents[0] / kRetryPercentScale;
        EnqueueRetryTimer(eventQueue, retryDelay);
        waitState = kWaitingForTickPackets;
        return requestResult;
    }
    case RetryDue:
    {
        if (g_transportDebugGate)
        {
            for (int addressIndex = 0; addressIndex < static_cast<int>(g_localTcpAddresses.size()); ++addressIndex)
            {
                g_transportDebugGate->Send(const_cast<char*>("hvhilogs/transport.log"), 4,
                    &g_transportLogSendArgument, &g_localTcpAddresses[addressIndex], 0);
            }
        }
        const unsigned int now = g_keyboardInput->GetEventStamp();
        const unsigned int timeout = currentTick.tick <= kInitialTimeoutLastTick
            ? g_initialQuitTimeoutMilliseconds : g_subsequentQuitTimeoutMilliseconds;
        if (now - waitStartedAt >= timeout)
        {
            Logger* logger = GetTransportLogger();
            if (logger->reportInvalidThread)
            {
                logger = GetTransportLogger();
                LogFormatted(logger, "\r\n ");
                logger = GetTransportLogger();
                LogFormattedWithContinuationPrefix(logger, "------ Attempt to split the network ------");
            }
            DropUnresponsivePeers(currentTick.tick);
            return 0;
        }

        const unsigned int retryCount = nackRetryCount;
        const unsigned int retryPercent = retryCount < kRetryScheduleLength
            ? g_nackRetryDelayPercents[retryCount] : kFinalRetryDelayPercent;
        unsigned int retryDelay = (currentTick.delay + currentTick.period)
            * retryPercent / kRetryPercentScale;
        const int requestResult = RequestMissingTickPackets(
            &currentTick, retryCount >= kFullMaskRetryThreshold);
        if (retryDelay < static_cast<unsigned int>(g_minNackTimeMilliseconds))
        {
            retryDelay = g_minNackTimeMilliseconds;
        }
        for (unsigned int recordIndex = 1; recordIndex <= eventQueue->records.count; ++recordIndex)
        {
            if (eventQueue->GetIndexedRecord(recordIndex)->leadingTag == kTimerCallbackTag
                && IsRetryCallback(eventQueue->GetIndexedRecord(recordIndex)->leadingArgument))
            {
                eventQueue->GetIndexedRecord(recordIndex)->leadingTag = 0;
            }
        }
        EnqueueRetryTimer(eventQueue, retryDelay);
        ++nackRetryCount;
        return requestResult;
    }
    case Desynchronization:
    {
        const unsigned char peerMask = networkSession->enabledPeerMask;
        if (peerMask)
        {
            unsigned char payload[kDesynchronizationPayloadSize] = {};
            NetworkPacketRequest request;
            request.answerHeader = nullptr;
            request.payload = payload;
            request.header = nullptr;
            request.controlHeader = nullptr;
            request.continuationHeader = nullptr;
            request.nackHeader = nullptr;
            request.payloadSize = sizeof(payload);
            request.packetMarker = true;
            networkSession->SendTaggedData(peerMask, currentTick.tick, &request);
        }
        g_desyncDetected = 1;
        return 0;
    }
    default:
        return 0;
    }
}

int HandleMultiplayerRetryTimer(const void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode == kRetryNotification && notification.firstParameter == kRetryTimer
        && g_multiplayerSynchronizer)
    {
        g_multiplayerSynchronizer->HandleEvent(kRetryEvent, kInvalidTick, -1, -1);
    }
    return 0;
}

void MultiplayerSynchronizer::DropUnresponsivePeers(unsigned int tick)
{
    if (!networkSession)
    {
        return;
    }
    const unsigned int enabledPeers = networkSession->enabledPeerMask;
    unsigned int notificationMask = 0;
    for (unsigned int playerIndex = 0; playerIndex < kPlayerCount; ++playerIndex)
    {
        const unsigned int playerBit = 1u << playerIndex;
        if (!(enabledPeers & playerBit))
        {
            continue;
        }
        PacketAssembly& packet = tickPackets[(tick % kPacketBankCount) * kPlayerCount + playerIndex];
        if (packet.packetData)
        {
            continue;
        }
        packet.fragments.clear();
        operator delete(packet.packetData);
        packet.packetData = nullptr;
        packet.packetSize = 0;
        packet.assemblyMarker = 0;
        packet.assemblyState = 0;
        if (networkSession)
        {
            networkSession->enabledPeerMask &= static_cast<unsigned char>(~playerBit);
        }
        const PlayerState& player = g_game->players[playerIndex];
        if (player.status == kConnectedPlayerState && !player.ai)
        {
            notificationMask |= playerBit;
        }
    }
    if (notificationMask)
    {
        CVXNetworkSplit* notification = new CVXNetworkSplit;
        notification->Submit(&g_game->players[0]);
        notification->forget_mask = notificationMask;
        g_game->commandPump.QueueNetCommandFront(notification);
    }
    HandleEvent(TickDataReceived, tick, -1, -1);
    g_networkNotificationQueuedFlag = 1;
}

void MultiplayerSynchronizer::HandleDroppedPlayers()
{
    if (!networkSession)
        return;

    const unsigned char connectedPeerMask = networkSession->enabledPeerMask;
    bool anyPlayerDropped = false;
    for (unsigned int playerIndex = 0; playerIndex < kPlayerCount; ++playerIndex)
    {
        if (playerIndex == localPlayerIndex)
            continue;

        PlayerState& player = g_game->players[playerIndex];
        const unsigned int playerBit = 1u << playerIndex;
        const bool dropped = (remotePeerMask & playerBit) && !(connectedPeerMask & playerBit);
        if (!dropped || player.status != kHumanPlayerState || player.ai)
            continue;

        char message[2048];
        PrintConsoleFormatted(g_game->console,
                              TranslateFormat(g_gameLocalization, message, "Player %s1 dropped\n", player.name));
        player.name += g_gameLocalization->TranslateNoteText("(AI)", kEmptyTextLiteral);
        ReplacePlayerAI(playerIndex, nullptr, 0);
        anyPlayerDropped = true;
    }

    if (anyPlayerDropped)
    {
        g_soundManager->PlaySound("Sounds/UI/PlayerDropped.wav", kPlayerDroppedSoundPriority, kInterfaceSoundCategory,
                                  -1, -1, 0, kFullVolume);
    }
}
