#include "network/NetworkPacket.h"

#include "game/MultiplayerSynchronizer.h"

#include "stl/algorithm.h"
#include "stl/vector.h"

namespace
{
enum PacketFlags
{
    ControlHeaderPresent = 1,
    NackHeaderPresent = 2,
    AnswerHeaderPresent = 4,
    ContinuationHeaderPresent = 8,
    PacketMarkerPresent = 16,
    ReservedPacketFlags = 0xe0
};

const unsigned int PacketSignature = 0x34;
const unsigned int PacketHeaderSize = 6;
const unsigned int FragmentPayloadCapacity = 420;

static_assert(sizeof(stl::vector<PacketFragment>) == 12, "Fragment storage must contain three pointers.");

static_assert(sizeof(PacketFragment) == 424, "Fragments must retain their payload capacity.");

static_assert(sizeof(PacketAssembly) == 26, "Assembly state must retain its packed layout.");
}

bool NetworkPacket::Parse()
{
    if (dataSize < PacketHeaderSize)
    {
        return false;
    }

    header = data;
    const unsigned char flags = data[1];
    if (data[0] != PacketSignature || (flags & ReservedPacketFlags) != 0)
    {
        return false;
    }

    unsigned int offset = PacketHeaderSize;
    if (flags & ControlHeaderPresent)
    {
        if (offset + 1 > dataSize)
        {
            return false;
        }
        controlHeader = data + offset++;
    }
    if (flags & NackHeaderPresent)
    {
        if (offset + 1 > dataSize)
        {
            return false;
        }
        nackHeader = data + offset++;
    }
    if (flags & AnswerHeaderPresent)
    {
        if (offset + 1 > dataSize)
        {
            return false;
        }
        answerHeader = data + offset++;
    }
    if (flags & ContinuationHeaderPresent)
    {
        if (offset + 1 > dataSize)
        {
            return false;
        }
        continuationHeader = data + offset++;
        if (offset >= dataSize)
        {
            return false;
        }
    }
    if (flags & PacketMarkerPresent)
    {
        packetMarker = true;
    }

    if (offset < dataSize)
    {
        payload = data + offset;
        payloadSize = dataSize - offset;
    }
    return true;
}

bool PacketAssembly::AcceptFragment(const PacketFragmentInput* input)
{
    if (!input->payloadSize || !input->payload || packetData)
    {
        return false;
    }

    int count = static_cast<int>(fragments.size());
    PacketFragment emptyFragment;
    emptyFragment.size = 0;
    if (input->minimumCount && count < static_cast<int>(*input->minimumCount))
    {
        const unsigned int desiredCount = *input->minimumCount;
        fragments.resize(desiredCount, emptyFragment);
        count = desiredCount;
    }

    const unsigned int index = input->index ? *input->index : 0;
    if (count <= static_cast<int>(index))
    {
        fragments.resize(index + 1, emptyFragment);
    }

    const unsigned int length = stl::min(input->payloadSize, FragmentPayloadCapacity);
    memmove(fragments[index].data, input->payload, length);
    fragments[index].size = length;
    TryAssemble();
    return packetData != 0;
}

unsigned int PacketAssembly::TryAssemble()
{
    if (packetData)
    {
        return reinterpret_cast<unsigned int>(packetData);
    }

    const int count = static_cast<int>(fragments.size());
    packetSize = 0;
    if (count == 0)
    {
        return 0;
    }

    for (int index = 0; index < count; ++index)
    {
        const unsigned int length = fragments[index].size;
        if (!length)
        {
            return index;
        }
        packetSize += length;
    }

    packetData = new unsigned char[packetSize];
    unsigned char* destination = packetData;
    for (int index = 0; index < count; ++index)
    {
        const PacketFragment& fragment = fragments[index];
        memmove(destination, fragment.data, fragment.size);
        destination += fragment.size;
    }

    unsigned int checksum = 0xffffffff;
    const unsigned char* source = packetData;
    unsigned int remaining = packetSize - 2;
    while (remaining--)
    {
        checksum = (checksum << 8) ^ g_transportChecksumTable[(checksum >> 24) ^ *source++];
    }
    checksum = ~checksum;
    unsigned short storedChecksum;
    memcpy(&storedChecksum, packetData + packetSize - 2, sizeof(storedChecksum));
    if (static_cast<unsigned short>((checksum >> 16) ^ checksum) != storedChecksum)
    {
        fragments.clear();
        delete[] packetData;
        packetData = 0;
        packetSize = 0;
        assemblyState = 0;
        assemblyMarker = 0;
        return 0;
    }

    fragments.clear();
    return 0;
}
