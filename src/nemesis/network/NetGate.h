#pragma once
#include "base/IntrusiveList.h"
#include "base/Object.h"
#include "network/NetAddr.h"
#include "network/NetCallback.h"

class CNetAddr;
class CNetCallback;
class CNetGate;
class CSockGate;
class OffsetLinkedList;
struct gateCallbackFunction;
struct gateCallbackObject;

#pragma pack(push, 2)
class CNetGate : public CNetCallback, virtual public CObject
{
public:
    virtual ~CNetGate();
    virtual unsigned int OnNetworkEvent(void* event);
    virtual const char* Bind(const CNetAddr* address) = 0;
    virtual const char* Listen() = 0;
    virtual const char* Accept(CNetGate** connection) = 0;
    virtual const char* Connect(CNetAddr* destination) = 0;
    virtual const char* Send(void* data, int length, unsigned long* bytesSent, CNetAddr* destination, unsigned int bufferHandle) = 0;
    virtual const char* Receive(void* buffer, int length, unsigned long* bytesReceived, CNetAddr* source, unsigned int bufferHandle) = 0;
    virtual const char* GetAvailableBytes(unsigned long* availableBytes) = 0;
    virtual const char* GetPeerAddress(CNetAddr** address) = 0;
    virtual const char* GetLocalAddress(CNetAddr** address) = 0;
    virtual const char* SetEventMask(unsigned int eventMask);
    virtual int SetCallbackFunction(int (__cdecl *callback)(int), unsigned int value);
    virtual int SetCallbackObject(CNetCallback* callback, unsigned int value);
    virtual int DispatchNetworkEvent(int event);
    virtual void Close();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CNetGate(unsigned char transport);

    unsigned char transport;
    unsigned int eventMask;
    unsigned char callbackKind;
    unsigned char callbackReserved;
    union { CNetCallback* gateCallbackObject; int (__cdecl *gateCallbackFunction)(int); } callbackTarget;
    unsigned int callbackValue;
    unsigned int callbackIndex;
};

class CSockGate : public CNetGate, virtual public CObject
{
public:
    virtual ~CSockGate();
    virtual unsigned int OnNetworkEvent(void* event);
    virtual const char* Bind(const CNetAddr* address);
    virtual const char* Listen();
    virtual const char* Accept(CNetGate** connection);
    virtual const char* Connect(CNetAddr* destination);
    virtual const char* Send(void* data, int length, unsigned long* bytesSent, CNetAddr* destination, unsigned int bufferHandle);
    virtual const char* Receive(void* buffer, int length, unsigned long* bytesReceived, CNetAddr* source, unsigned int bufferHandle);
    virtual const char* GetAvailableBytes(unsigned long* availableBytes);
    virtual const char* GetPeerAddress(CNetAddr** address);
    virtual const char* GetLocalAddress(CNetAddr** address);
    virtual const char* SetEventMask(unsigned int eventMask);
    virtual int SetCallbackFunction(int (__cdecl *callback)(int), unsigned int value);
    virtual int SetCallbackObject(CNetCallback* callback, unsigned int value);
    virtual void Close();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CSockGate(unsigned char transport, int addressFamily);
    CSockGate(unsigned char transport, unsigned int socketHandle, unsigned int eventFlags);

    unsigned int socket;
    void* networkEvent;
    int pendingEventState;
    OffsetLinkedList* pendingOperations;
};

class CTCPGate : public CSockGate, virtual public CObject
{
public:
    virtual const char* Accept(CNetGate** connection);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CTCPGate(int argument);
    CTCPGate(unsigned char transport, unsigned int socketHandle, unsigned int eventFlags)
        : CSockGate(transport, socketHandle, eventFlags)
    {
    }
};

#pragma pack(push, 1)
// A callback union member name.
struct gateCallbackObject
{
};
#pragma pack(pop)

#pragma pack(push, 1)
// A callback union member name.
struct gateCallbackFunction
{
};
#pragma pack(pop)

// Storage for an overlapped socket operation and its completion arguments.
struct SocketOperation
{

    unsigned long internal;
    unsigned long internalHigh;
    unsigned long offset;
    unsigned long offsetHigh;
    SocketOperation* completionContext;
    unsigned int operationLink;
    char* operationValue;
    CSockGate* owner;
    CNetAddr* bufferHandle;
    unsigned int context;
    unsigned int nextPendingOperation;
};
#pragma pack(pop)

extern const char* const kSockGateClassToken;
extern int g_socketSourceAddressLength;
extern const char* const kTCPGateClassToken;
extern const char* g_netGateClassName;
extern unsigned char g_socketSourceAddressScratch[16];
extern unsigned long g_socketReceiveFlags;
