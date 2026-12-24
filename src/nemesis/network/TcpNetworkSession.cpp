#include "network/TcpNetworkSession.h"

#include "base/Logger.h"
#include "base/TaggedRecordQueue.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"
#include "network/NetGate.h"
#include "network/NetShell.h"
#include "network/NetworkPacket.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    MaximumRetryAddresses = 16,
    RetryGateEventMask = 2,
    ProbeLength = 4,
    CallbackArgumentTag = 3,
    RetryTimerCategory = 0x1700fee1,
    RetryIntervalMilliseconds = 15000
};

void SendProbesToRemoteAddresses(TcpAddressRetryTask& task)
{
    for (unsigned int index = 0; index < task.addressCount; ++index)
    {
        CTCPAddr& address = task.retryAddresses[index];
        if (!IsLocalTcpAddress(address))
        {
            // Only the four-letter signature at the start of the text goes out.
            task.gate->Send(const_cast<char*>("CPWF- %u.%u.%u.%u -.log"), ProbeLength, &g_probeBytesSent, &address, 0);
        }
    }
}

void ScheduleRetry(ApplicationCallback* callback)
{
    TaggedRecord timer;
    timer.category = RetryTimerCategory;
    timer.timerContext = 0;
    timer.timerEvent = 0;
    timer.timestamp = g_keyboardInput->GetEventStamp();
    timer.orderingKey = timer.timestamp + RetryIntervalMilliseconds;
    timer.leadingTag = CallbackArgumentTag;
    timer.leadingArgument = reinterpret_cast<int>(callback);
    timer.secondTag = CallbackArgumentTag;
    timer.secondArgument = reinterpret_cast<int>(callback);
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&timer);
}

constexpr unsigned int SessionGateEvents = 0x81;
constexpr unsigned int InitialPacketSlots = 10;

enum
{
    PacketLogOpenMode = 0x0e,
    PacketLogSectionIndexSize = 32,
    PacketLogEntryIndexSize = 128
};

Logger* GetPacketSettingsLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

enum
{
    PeerCount = 8,
    PacketCapacity = 420,
    PacketHeaderSize = 6,
    OutgoingSlotGrowth = 10,
    PacketLogByteLimit = 2000,
    TaggedPacketType = 0x34,
    ControlHeaderFlag = 1,
    NackHeaderFlag = 2,
    AnswerHeaderFlag = 4,
    ContinuationHeaderFlag = 8,
    ReceiveFillByte = 0xa5
};

void WriteTaggedHeader(NetworkPacket& packet, unsigned char flags, unsigned int tag)
{
    packet.data[0] = TaggedPacketType;
    packet.data[1] = flags;
    memcpy(packet.data + 2, &tag, sizeof(tag));
    packet.header = packet.data;
    packet.dataSize += PacketHeaderSize;
}

enum
{
    SendCompletedEvent = 0x0d000002,
    TransportErrorEvent = 0x0d000006,
    DatagramReceivedEvent = 0x0d000009,
    ReceivedPacketGrowth = 10
};
}

TcpAddressRetryTask::TcpAddressRetryTask(unsigned int* addresses, unsigned int count, unsigned int port)
    : addressCount(stl::min<unsigned int>(count, MaximumRetryAddresses)), gate(nullptr)
{
    for (unsigned int index = 0; index < addressCount; ++index)
    {
        retryAddresses[index].SetHostAddress(addresses[index]);
        retryAddresses[index].SetPort(port);
    }
}

TcpAddressRetryTask::~TcpAddressRetryTask()
{
    delete gate;
    gate = nullptr;
    PollGlobalSocketShellEvents();
    g_eventDispatcher->ClearMatchingArguments(reinterpret_cast<int>(static_cast<ApplicationCallback*>(this)));
}

void TcpAddressRetryTask::Start()
{
    gate = new CTCPGate(1);
    gate->SetCallbackObject(this, 0);
    gate->SetEventMask(RetryGateEventMask);
    SendProbesToRemoteAddresses(*this);
    ScheduleRetry(this);
}

int TcpAddressRetryTask::HandleEvent(void* event)
{
    static_cast<TaggedRecord*>(event)->category = RetryTimerCategory;
    SendProbesToRemoteAddresses(*this);
    ScheduleRetry(this);
    return 0;
}

TcpNetworkSession::TcpNetworkSession(CNetAddr* address)
    : CNetCallback(), outgoingPackets(), receivedPackets()
{
    localAddress.CNetAddr::Assign(address);
    CTCPAddr bindAddress(*address);
    bindAddress.CTCPAddr::SetAnyAddress();
    gate = new CTCPGate(1);
    gate->SetCallbackObject(this, 0);
    gate->SetEventMask(SessionGateEvents);
    gate->Bind(&bindAddress);
    outgoingPackets.assign(InitialPacketSlots, nullptr);
    receivedPackets.assign(InitialPacketSlots, nullptr);
    InitializePacketLog();
}

TcpNetworkSession::~TcpNetworkSession()
{
    if (gate)
    {
        gate->Close();
        gate = nullptr;
    }
    for (int index = static_cast<int>(outgoingPackets.size()) - 1; index >= 0; --index)
    {
        if (outgoingPackets[index])
        {
            delete outgoingPackets[index];
            outgoingPackets[index] = nullptr;
        }
    }
    for (int index = static_cast<int>(receivedPackets.size()) - 1; index >= 0; --index)
    {
        if (receivedPackets[index])
        {
            delete receivedPackets[index];
            receivedPackets[index] = nullptr;
        }
    }
    if (packetLog)
    {
        delete packetLog;
        packetLog = nullptr;
    }
}

void TcpNetworkSession::InitializePacketLog()
{
    packetLog = nullptr;
    IniFile configuration(PacketLogSectionIndexSize, PacketLogEntryIndexSize, g_memoryPointerPool, 0);
    if (configuration.LoadFromFile("Config.ini"))
    {
        if (GetPacketSettingsLogger()->reportInvalidThread)
        {
            LogFormatted(GetPacketSettingsLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetPacketSettingsLogger(), "Can not read configuration settings");
        }
        return;
    }

    int logPackets;
    configuration.GetConfiguration()->ReadInteger("NetWork", "LogPackets", &logPackets);
    if (!logPackets)
    {
        return;
    }

    const char* prefix = configuration.GetConfiguration()->GetString("NetWork", "LogPacketsFile");
    if (!prefix)
    {
        return;
    }

    stl::string path(prefix);
    const unsigned int address = localAddress.GetIPAddress();
    char suffix[128];
    sprintf(suffix, "- %u.%u.%u.%u -.log",
        address >> 24, (address >> 16) & 255, (address >> 8) & 255, address & 255);
    path.append(suffix);

    const char* openError;
    packetLog = g_openFile(path.c_str(), PacketLogOpenMode, &openError);
    if (packetLog)
    {
        packetLog->Seek(0, SEEK_END);
    }
}

void TcpNetworkSession::LogPacket(const unsigned char* data, unsigned int size)
{
    if (!packetLog || !size || !data)
        return;

    const unsigned int originalSize = size;
    const bool truncated = size > PacketLogByteLimit;
    g_packetLogFormatBuffer[0] = '{';
    char* cursor = g_packetLogFormatBuffer + 1;
    if (truncated)
        size = PacketLogByteLimit;

    for (unsigned int index = 0; index < size; ++index)
    {
        sprintf(cursor, "%02x ", static_cast<unsigned int>(data[index]));
        cursor += 2;
    }
    if (truncated)
    {
        *cursor++ = '.';
        *cursor++ = '.';
        *cursor++ = '.';
    }
    *cursor++ = '}';
    *cursor++ = '\n';
    *cursor = '\0';
    packetLog->Write(g_packetLogFormatBuffer, strlen(g_packetLogFormatBuffer), nullptr);

    sprintf(g_packetLogFormatBuffer, "Original size: %u\n", originalSize);
    if (packetLog)
        packetLog->Write(g_packetLogFormatBuffer, strlen(g_packetLogFormatBuffer), nullptr);
}

const char* TcpNetworkSession::SendPacket(int index)
{
    if (index < 0 || index >= static_cast<int>(outgoingPackets.size()))
        return g_invalidCompressionArgumentError;

    NetworkPacket* packet = outgoingPackets[index];
    if (!packet || !packet->peerMask)
        return nullptr;

    const char* firstError = nullptr;
    for (int peerIndex = 0; peerIndex < PeerCount; ++peerIndex)
    {
        const unsigned char peerBit = static_cast<unsigned char>(1 << peerIndex);
        if (!(packet->peerMask & peerBit))
            continue;

        const char* sendError = gate->Send(packet->data, packet->dataSize,
            &g_sessionPacketSendArgument, &peerAddresses[peerIndex], index);
        if (!sendError)
            packet->peerMask |= peerBit;
        else if (!firstError)
            firstError = sendError;
    }
    return firstError;
}

void TcpNetworkSession::SetPeerAddresses(const CTCPAddr* addresses, unsigned char enabledMask)
{
    for (int index = 0; index < PeerCount; ++index)
        peerAddresses[index].CNetAddr::Assign(&addresses[index]);
    enabledPeerMask = enabledMask;
}

CNetAddr* TcpNetworkSession::GetPeerAddress(int index)
{
    return &peerAddresses[index];
}

unsigned int TcpNetworkSession::FindPeerIndex(const CNetAddr* address)
{
    for (unsigned int index = 0; index < PeerCount; ++index)
    {
        if (static_cast<unsigned char>(peerAddresses[index].Equals(address)) &&
            (enabledPeerMask & (1 << index)))
            return index;
    }
    return static_cast<unsigned int>(-1);
}

const char* TcpNetworkSession::SendTaggedData(
    unsigned char recipientMask, unsigned int tag, NetworkPacketRequest* request)
{
    recipientMask &= enabledPeerMask;
    int packetIndex = 0;
    unsigned int processed = 0;
    unsigned int sequence = 0;
    unsigned char* source = nullptr;
    char text[512];

    NetworkPacket* packet = new NetworkPacket;
    packet->peerMask = recipientMask;
    const int slotCount = static_cast<int>(outgoingPackets.size());
    while (packetIndex >= 0 && packetIndex < slotCount && outgoingPackets[packetIndex])
        ++packetIndex;
    if (packetIndex < 0 || packetIndex >= slotCount)
    {
        outgoingPackets.resize(slotCount + OutgoingSlotGrowth, nullptr);
        packetIndex = slotCount;
    }
    outgoingPackets[packetIndex] = packet;

    unsigned char* write;
    if (packetLog)
    {
        sprintf(text, "\nData tagged %u masked: %02x\n", tag,
            static_cast<unsigned int>(recipientMask));
        if (packetLog)
            packetLog->Write(text, strlen(text), nullptr);
    }

    WriteTaggedHeader(*packet, 0, tag);
    request->header = packet->data;
    write = packet->data + PacketHeaderSize;
    unsigned int headerSize = PacketHeaderSize;
    if (request->nackHeader)
        ++headerSize;
    if (request->answerHeader)
        ++headerSize;
    if (headerSize + request->payloadSize >= PacketCapacity)
    {
        request->header[1] |= ControlHeaderFlag;
        const unsigned char controlBytes[PacketHeaderSize] = {
            1, 0, 0, 0, static_cast<unsigned char>(packetIndex),
            static_cast<unsigned char>(static_cast<unsigned int>(packetIndex) >> 8)
        };
        memcpy(write, controlBytes, sizeof(controlBytes));
        packet->controlHeader = write;
        request->controlHeader = write++;
        ++packet->dataSize;
        if (packetLog)
            packetLog->Write("CONTROL HEADER\n", 15, nullptr);
    }
    if (request->nackHeader)
    {
        request->header[1] |= NackHeaderFlag;
        memmove(write, request->nackHeader, 1);
        packet->nackHeader = write;
        request->nackHeader = write++;
        ++packet->dataSize;
        if (packetLog)
            packetLog->Write("NACK HEADER\n", 12, nullptr);
    }
    if (request->answerHeader)
    {
        request->header[1] |= AnswerHeaderFlag;
        memmove(write, request->answerHeader, 1);
        packet->answerHeader = write;
        request->answerHeader = write++;
        ++packet->dataSize;
        if (packetLog)
            packetLog->Write("ANSWER HEADER\n", 14, nullptr);
    }
    if (!request->payloadSize || !request->payload)
        return SendPacket(packetIndex);

    source = request->payload;
    sequence = 0;
    LogPacket(source, request->payloadSize);
    stl::list<int> packetIndices;
    for (;;)
    {
        if (packetLog)
        {
            sprintf(text, "DATA PACKET %u\n", sequence);
            if (packetLog)
                packetLog->Write(text, strlen(text), nullptr);
        }

        unsigned int count = PacketCapacity - packet->dataSize;
        if (request->payloadSize - processed < count)
            count = request->payloadSize - processed;
        memmove(write, source, count);
        packet->payload = write;
        packet->payloadSize = count;
        packet->dataSize += count;
        source += count;
        processed += count;
        packetIndices.push_back(packetIndex);
        if (processed >= request->payloadSize)
            break;
        packet = new NetworkPacket;
        packet->peerMask = recipientMask;
        const int slotCount = static_cast<int>(outgoingPackets.size());
        while (packetIndex >= 0 && packetIndex < slotCount && outgoingPackets[packetIndex])
            ++packetIndex;
        if (packetIndex < 0 || packetIndex >= slotCount)
        {
            outgoingPackets.resize(slotCount + OutgoingSlotGrowth, nullptr);
            packetIndex = slotCount;
        }
        outgoingPackets[packetIndex] = packet;

        WriteTaggedHeader(*packet, ContinuationHeaderFlag, tag);
        ++sequence;
        packet->data[PacketHeaderSize] = static_cast<unsigned char>(sequence);
        packet->continuationHeader = packet->data + PacketHeaderSize;
        write = packet->data + PacketHeaderSize + 1;
        ++packet->dataSize;
    }

    if (request->controlHeader)
        request->controlHeader[0] = static_cast<unsigned char>(packetIndices.size());
    for (int index : packetIndices)
    {
        const char* sendError = SendPacket(index);
        if (sendError)
            return sendError;
    }
    return nullptr;
}

void TcpNetworkSession::CollectReceivedPacketIndices(stl::vector<int>* output)
{
    output->clear();
    const int count = static_cast<int>(receivedPackets.size());
    for (int index = 0; index < count; ++index)
    {
        NetworkPacket* packet = receivedPackets[index];
        if (packet && packet->dataSize)
            output->push_back(index);
    }
}

NetworkPacket* TcpNetworkSession::GetReceivedPacket(int index)
{
    if (index < 0 || index >= static_cast<int>(receivedPackets.size()))
        return nullptr;
    return receivedPackets[index];
}

void TcpNetworkSession::ReleaseReceivedPacket(int index)
{
    if (index < 0 || index >= static_cast<int>(receivedPackets.size()))
        return;
    if (receivedPackets[index])
    {
        delete receivedPackets[index];
        receivedPackets[index] = nullptr;
    }
}

const char* TcpNetworkSession::ReceivePacket(int index)
{
    NetworkPacket* packet = new NetworkPacket;
    memset(packet->data, ReceiveFillByte, sizeof(packet->data));
    const char* receiveError = gate->Receive(packet->data, PacketCapacity,
        &packet->dataSize, &packet->sourceAddress, index);
    if (receiveError)
    {
        delete packet;
        return receiveError;
    }

    unsigned char peerBit = 1;
    int peerIndex = 0;
    for (; peerIndex < PeerCount; ++peerIndex)
    {
        if (static_cast<unsigned char>(peerAddresses[peerIndex].Equals(&packet->sourceAddress)) &&
            (enabledPeerMask & peerBit))
            break;
        peerBit = static_cast<unsigned char>(peerBit << 1);
    }
    if (peerIndex < PeerCount)
    {
        packet->peerMask = static_cast<unsigned char>(1 << peerIndex);
        packet->peerMask &= enabledPeerMask;
        if (packet->peerMask && packet->dataSize && packet->Parse())
        {
            receivedPackets[index] = packet;
            return receiveError;
        }
    }
    delete packet;
    return g_variantSelectionError;
}

unsigned int TcpNetworkSession::OnNetworkEvent(void* event)
{
    g_handlingNetworkEvent = 1;
    const NetworkEvent* networkEvent = static_cast<const NetworkEvent*>(event);
    if (networkEvent->type == SendCompletedEvent)
    {
        for (int peer = 0; peer < PeerCount; ++peer)
        {
            if (!static_cast<unsigned char>(peerAddresses[peer].Equals(networkEvent->peerAddress)))
                continue;

            int index = networkEvent->packetIndex;
            if (index >= 0 && index < static_cast<int>(outgoingPackets.size()))
            {
                NetworkPacket*& packet = outgoingPackets[index];
                if (packet)
                {
                    packet->peerMask &= static_cast<unsigned char>(~(1u << peer));
                    if (!packet->peerMask)
                    {
                        delete packet;
                        packet = nullptr;
                    }
                }
            }
            break;
        }
    }
    else if (networkEvent->type == TransportErrorEvent)
    {
        error = g_variantSelectionError;
    }
    else if (networkEvent->type == DatagramReceivedEvent)
    {
        int count = static_cast<int>(receivedPackets.size());
        int index = 0;
        while (index < count && receivedPackets[index])
            ++index;
        if (index < count)
        {
            ReceivePacket(index);
        }
        else
        {
            receivedPackets.resize(static_cast<unsigned int>(count) + ReceivedPacketGrowth, nullptr);
            ReceivePacket(count);
        }
    }
    g_handlingNetworkEvent = 0;
    return 0;
}

int IsLocalTcpAddress(CTCPAddr address)
{
    const CSockShell* shell = static_cast<CSockShell*>(g_socketCallbackShell);
    const unsigned int hostAddress = (address.networkNumber >> 16)
        | (static_cast<unsigned int>(address.nodeAddress[0]) << 16)
        | (static_cast<unsigned int>(address.nodeAddress[1]) << 24);
    for (unsigned int index = 0; index < shell->localAddressCount; ++index)
    {
        if (shell->localAddresses[index] == hostAddress)
        {
            return 1;
        }
    }
    return 0;
}

const char* LogTransportFormatted(const char* format, ...)
{
    if (!g_transportLogStream)
    {
        return nullptr;
    }
    va_list arguments;
    va_start(arguments, format);
    const unsigned int length = vsprintf(g_transportLogFormatBuffer, format, arguments);
    va_end(arguments);
    return g_transportLogStream->Write(g_transportLogFormatBuffer, length, nullptr);
}

int InitializeLocalTcpAddresses()
{
    new (&g_localTcpAddresses) stl::vector<CTCPAddr>;
    return atexit(DestroyLocalTcpAddresses);
}

void DestroyLocalTcpAddresses()
{
    g_localTcpAddresses.~vector();
}
