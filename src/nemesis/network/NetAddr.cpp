#include "network/NetAddr.h"

#include "base/Object.h"
#include "network/NetShell.h"

#include "stl/algorithm.h"

namespace
{
const unsigned int PortBits = 16;
const unsigned int ByteBits = 8;
const unsigned int PortMask = 0xffffU;

void StoreIPv4Address(CNetAddr& address, unsigned long networkAddress)
{
    address.networkNumber = (address.networkNumber & PortMask) | (networkAddress << PortBits);
    address.nodeAddress[0] = static_cast<unsigned char>(networkAddress >> PortBits);
    address.nodeAddress[1] = static_cast<unsigned char>(networkAddress >> (PortBits + ByteBits));
}
}

const char* ParseSocketAddress(void* address, char* addressString)
{
    sockaddr* socketAddress = static_cast<sockaddr*>(address);
    int addressLength = sizeof(sockaddr);
    if (WSAStringToAddressA(addressString, socketAddress->sa_family, nullptr, socketAddress, &addressLength) == SOCKET_ERROR)
    {
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }
    return nullptr;
}

const char* FormatSocketAddress(void* address, char* text, unsigned long textLength)
{
    if (WSAAddressToStringA(static_cast<sockaddr*>(address), sizeof(sockaddr), nullptr, text, &textLength) == SOCKET_ERROR)
    {
        return GetSocketErrorMessage(WSAGetLastError(), 0);
    }
    return nullptr;
}

const char* CTCPAddr::GetClassName()
{
    return kTCPAddrClassToken;
}

void* CTCPAddr::CastTo(const char* className)
{
    if (className == kTCPAddrClassToken)
    {
        return this;
    }
    return CNetAddr::CastTo(className);
}

CTCPAddr::CTCPAddr(unsigned int address, unsigned short port) : CNetAddr()
{
    addressFamily = AF_INET;
    sockaddr_in ipv4{};
    ipv4.sin_family = addressFamily;
    ipv4.sin_addr.s_addr = htonl(address);
    memcpy(&addressFamily, &ipv4, sizeof(ipv4));
    ipv4.sin_port = htons(port);
    memcpy(&addressFamily, &ipv4, sizeof(ipv4));
}

CTCPAddr::~CTCPAddr()
{
}

unsigned long CTCPAddr::GetIPAddress()
{
    sockaddr_in ipv4;
    memcpy(&ipv4, &addressFamily, sizeof(ipv4));
    return ntohl(ipv4.sin_addr.s_addr);
}

int CTCPAddr::GetPort()
{
    return ntohs(static_cast<unsigned short>(networkNumber));
}

void CTCPAddr::SetPort(unsigned int port)
{
    networkNumber = (networkNumber & ~PortMask) | htons(static_cast<unsigned short>(port));
}

void CTCPAddr::SetBroadcastAddress()
{
    StoreIPv4Address(*this, htonl(INADDR_BROADCAST));
}

void CTCPAddr::SetAnyAddress()
{
    StoreIPv4Address(*this, htonl(INADDR_ANY));
}

void CTCPAddr::SetLoopbackAddress()
{
    StoreIPv4Address(*this, htonl(INADDR_LOOPBACK));
}

void CTCPAddr::SetHostAddress(unsigned long hostAddress)
{
    StoreIPv4Address(*this, htonl(hostAddress));
}

int CTCPAddr::Equals(const CNetAddr* other)
{
    return networkNumber == other->networkNumber
        && nodeAddress[0] == other->nodeAddress[0]
        && nodeAddress[1] == other->nodeAddress[1];
}

const char* CIPXAddr::GetClassName()
{
    return kIPXAddrClassToken;
}

void* CIPXAddr::CastTo(const char* className)
{
    if (className == kIPXAddrClassToken)
    {
        return this;
    }
    return CNetAddr::CastTo(className);
}

void CIPXAddr::SetPort(unsigned int value)
{
    port = static_cast<unsigned short>(value);
}

void CIPXAddr::SetBroadcastAddress()
{
    networkNumber = 0;
    stl::fill(nodeAddress, nodeAddress + sizeof(nodeAddress), static_cast<unsigned char>(0xff));
}

void CIPXAddr::SetAnyAddress()
{
    networkNumber = 0;
    stl::fill(nodeAddress, nodeAddress + sizeof(nodeAddress), static_cast<unsigned char>(0));
}

void CIPXAddr::SetNetworkNumber(const unsigned int* value)
{
    networkNumber = *value;
}

void CIPXAddr::SetNodeAddress(const void* value)
{
    memcpy(nodeAddress, value, sizeof(nodeAddress));
}

CNetAddr* CreateNetAddrFromSerializedData(short* data)
{
    CNetAddr* address;
    switch (*data)
    {
    case AF_INET:
        address = new CTCPAddr;
        break;
    case AF_IPX:
        address = new CIPXAddr;
        break;
    default:
        return nullptr;
    }
    address->SetAddress(data);
    return address;
}

CNetAddr* CloneNetAddr(const CNetAddr* source)
{
    switch (source->addressFamily)
    {
    case AF_INET:
        return new CTCPAddr(*source);
    case AF_IPX:
        return new CIPXAddr(*source);
    default:
        return nullptr;
    }
}

const char* CNetAddr::GetClassName()
{
    return kNetAddrClassToken;
}

__declspec(noinline) void* CNetAddr::CastTo(const char* className)
{
    if (className == kNetAddrClassToken)
    {
        return this;
    }
    return CObject::CastTo(className);
}

CNetAddr::CNetAddr(const CNetAddr& source)
    : addressFamily(source.addressFamily), networkNumber(source.networkNumber), nodeAddress{},
      port(source.port), addressPadding(source.addressPadding)
{
    for (unsigned int index = 0; index < sizeof(nodeAddress); ++index)
    {
        nodeAddress[index] = source.nodeAddress[index];
    }
}

CNetAddr::~CNetAddr()
{
}

void CNetAddr::SetAddress(const void* address)
{
    memcpy(&addressFamily, address, sizeof(sockaddr));
}

void* CNetAddr::GetAddress(void* output)
{
    memcpy(output, &addressFamily, sizeof(sockaddr));
    return output;
}

int CNetAddr::Equals(const CNetAddr* other)
{
    return addressFamily == other->addressFamily
        && networkNumber == other->networkNumber
        && stl::equal(nodeAddress, nodeAddress + sizeof(nodeAddress), other->nodeAddress)
        && port == other->port
        && addressPadding == other->addressPadding;
}

CNetAddr* CNetAddr::Assign(const CNetAddr* source)
{
    if (source == this)
    {
        return this;
    }
    addressFamily = source->addressFamily;
    networkNumber = source->networkNumber;
    stl::copy(source->nodeAddress, source->nodeAddress + sizeof(nodeAddress), nodeAddress);
    port = source->port;
    addressPadding = source->addressPadding;
    return this;
}

CTCPAddr::CTCPAddr(const CTCPAddr& address) : CNetAddr(address)
{
}
