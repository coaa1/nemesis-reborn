#pragma once
#include "base/Object.h"
#include "resource/Persistent.h"

class CVXPersistStream;
class CVXPersistent;

#pragma pack(push, 2)
class CHandleObject : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CHandleObject();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void SwapHandles(CHandleObject* other);
    unsigned short* GetHandle(unsigned short* output);
    void AllocateHandle(int synchronous);
    CHandleObject(int unused) : CVXPersistent(), Handle(0xffffu) {}
    CHandleObject() : CVXPersistent(), Handle(0xffff)
    {
        AllocateHandle(1);
    }

    unsigned short Handle;
};
#pragma pack(pop)

void* ResolveHandle(unsigned short handle);
void ReleaseHandle(unsigned short index);
const char* RegisterHandle(void* object, unsigned short handle);
unsigned short* AllocateSyncHandle(unsigned short* result, void* pointer);
unsigned short* AllocateAsyncHandle(unsigned short* result, void* pointer);
unsigned int RebindHandle(unsigned int handle, void* pointer);
void ResetHandleRegistry();
void** SwapHandlePointers(unsigned short firstHandle, unsigned short secondHandle);
void PersistHandleFreeLists(CVXPersistStream* stream);
void* CreateHandleObject();
void* CreateHandleObjectWithLayeredVirtualBases();

extern const char* const kOccupiedHandleErrorText;
extern const char* g_classNameCHandleObject;
extern int g_firstFreeAsyncHandle;
extern int g_firstFreeSyncHandle;
extern void* g_handlePointers[65536];
extern int g_lastFreeAsyncHandle;
extern unsigned short g_handleFreeList[65536];
extern int g_lastFreeSyncHandle;
