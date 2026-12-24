#pragma once
#include "base/Object.h"
#include "platform/Win32.h"

class CNetAddr;

#pragma pack(push, 2)
class CNetAddr : virtual public CObject
{
public:
    virtual ~CNetAddr();
    virtual void SetPort(unsigned int port) = 0;
    virtual void SetBroadcastAddress() = 0;
    virtual void SetAnyAddress() = 0;
    virtual void SetLoopbackAddress() = 0;
    virtual void SetAddress(const void* address);
    virtual void* GetAddress(void* output);
    virtual int Equals(const CNetAddr* other);
    virtual CNetAddr* Assign(const CNetAddr* source);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CNetAddr(const CNetAddr& source);
    CNetAddr() : addressFamily(0), networkNumber(0), nodeAddress{}, port(0), addressPadding(0)
    {
    }

    unsigned short addressFamily;
    unsigned int networkNumber;
    unsigned char nodeAddress[6];
    unsigned short port;
    unsigned short addressPadding;
};

class CIPXAddr : public CNetAddr, virtual public CObject
{
public:
    virtual ~CIPXAddr();
    virtual void SetPort(unsigned int port);
    virtual void SetBroadcastAddress();
    virtual void SetAnyAddress();
    virtual void SetLoopbackAddress();
    virtual void SetNetworkNumber(const unsigned int* networkNumber);
    virtual void SetNodeAddress(const void* nodeAddress);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CIPXAddr(const CNetAddr& source) : CNetAddr(source)
    {
    }
    CIPXAddr() : CNetAddr()
    {
        addressFamily = AF_IPX;
    }
};

class CTCPAddr : public CNetAddr, virtual public CObject
{
public:
    virtual ~CTCPAddr()
    {
    }
    virtual void SetPort(unsigned int port);
    virtual void SetBroadcastAddress();
    virtual void SetAnyAddress();
    virtual void SetLoopbackAddress();
    virtual int Equals(const CNetAddr* other);
    virtual void SetHostAddress(unsigned long hostAddress);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CTCPAddr(unsigned int address, unsigned short port);
    unsigned long GetIPAddress();
    int GetPort();
    CTCPAddr() : CNetAddr()
    {
        addressFamily = AF_INET;
    }
    CTCPAddr(const CNetAddr& source) : CNetAddr(source)
    {
    }
    CTCPAddr(const CTCPAddr& address) : CNetAddr(address) {}
};
#pragma pack(pop)

const char* ParseSocketAddress(void* address, char* addressString);
const char* FormatSocketAddress(void* address, char* text, unsigned long textLength);
CNetAddr* CreateNetAddrFromSerializedData(short* data);
CNetAddr* CloneNetAddr(const CNetAddr* source);

extern const char* const kTCPAddrClassToken;
extern const char* const kIPXAddrClassToken;
extern const char* const kNetAddrClassToken;
