#pragma once
#include "stl/vector.h"
#include "network/NetAddr.h"

class CTCPAddr;
struct PacketFragment;
struct PacketFragmentInput;

#pragma pack(push, 2)
// Packet fragment containing up to 420 payload bytes and its size.
struct PacketFragment
{

    unsigned char data[420];
    unsigned int size;
};

// Fragment payload with optional minimum fragment count and fragment index.
struct PacketFragmentInput
{

    unsigned char* header;
    const unsigned char* minimumCount;
    const unsigned char* index;
    const unsigned char* nackTarget;
    const unsigned char* answerSender;
    const void* payload;
    unsigned int payloadSize;
};

// Packed fragment vector, assembled packet size and pointer, and trailing state.
class PacketAssembly
{
public:
    bool AcceptFragment(const PacketFragmentInput* input);
    unsigned int TryAssemble();
    PacketAssembly() : packetSize(0), packetData(nullptr), assemblyMarker(0), assemblyState(0) {}

    stl::vector<PacketFragment> fragments;
    unsigned int packetSize;
    unsigned char* packetData;
    unsigned char assemblyMarker;
    unsigned int assemblyState;
};

// Datagram buffer with parsed header pointers, payload length, peer mask, and embedded TCP address.
class NetworkPacket
{
public:
    bool Parse();
    NetworkPacket() : header(nullptr), controlHeader(nullptr), continuationHeader(nullptr), nackHeader(nullptr), answerHeader(nullptr), payload(nullptr), payloadSize(0), packetMarker(false), peerMask(0), dataSize(0)
    {
    }

    unsigned char data[420];
    unsigned char* header;
    unsigned char* controlHeader;
    unsigned char* continuationHeader;
    unsigned char* nackHeader;
    unsigned char* answerHeader;
    unsigned char* payload;
    unsigned int payloadSize;
    bool packetMarker;
    unsigned char reserved;   // allocated by the original, never read or written
    unsigned char peerMask;
    unsigned long dataSize;
    CTCPAddr sourceAddress;
};

#pragma pack(push, 1)
// Packed outgoing-data descriptor containing header pointers, payload, length, and flag; minimum observed size.
struct NetworkPacketRequest
{

    unsigned char* header;
    unsigned char* controlHeader;
    unsigned char* continuationHeader;
    unsigned char* nackHeader;
    unsigned char* answerHeader;
    unsigned char* payload;
    unsigned int payloadSize;
    bool packetMarker;
};
#pragma pack(pop)
#pragma pack(pop)
