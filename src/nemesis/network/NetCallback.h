#pragma once
#include "base/Object.h"
#include "platform/CRuntime.h"

class CNetCallback;
struct NetCallbackTarget;

#pragma pack(push, 2)
class CNetCallback : virtual public CObject
{
public:
    virtual ~CNetCallback()
    {
    }
    virtual unsigned int OnNetworkEvent(void* event) = 0;
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CNetCallback()
    {
    }
};

// The object or function selected by the callback entry's state.
struct NetCallbackTarget
{
    void SetFunction(unsigned int (__cdecl *callback)(unsigned int))
    {
        memcpy(&object, &callback, sizeof(callback));
    }
    unsigned int (__cdecl *GetFunction() const)(unsigned int)
    {
        unsigned int (__cdecl *callback)(unsigned int);
        memcpy(&callback, &object, sizeof(callback));
        return callback;
    }

    CNetCallback* object;
};

// Callback registration with an active flag.
struct NetCallbackEntry
{

    unsigned char active;
    NetCallbackTarget target;
    void* event;
};
#pragma pack(pop)

extern const char* g_netCallbackClassName;
