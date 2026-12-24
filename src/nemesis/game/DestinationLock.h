#pragma once
#include "stl/algorithm.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXPersistStream;
class Point32;
class ScriptClassDefinition;

#pragma pack(push, 2)
class CVXDestLock : public CVXMapObj, virtual public CObject
{
public:
    virtual ~CVXDestLock();
    virtual void Persist(CVXPersistStream* stream);
    virtual int WriteDebugInfo(void* output);
    virtual void DispatchThread(void* context);
    virtual int CanSelect(int playerId);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    int GetEffectiveRadius();
    CVXDestLock(ScriptClassDefinition* definition, Point32* position, CVXMapObj* owner);
    explicit CVXDestLock(int forLoading) : CVXMapObj(static_cast<unsigned int>(forLoading))
    {
    }
    CVXDestLock(stl::pair<ScriptClassDefinition*, Point32*> parameters, CVXMapObj* owner)
        : CVXDestLock(parameters.first, parameters.second, owner)
    {
    }

    CVXMapObj* owner;
    int radius;
};
#pragma pack(pop)

void SpawnDestinationLocks(CVXMapObj* owner);

extern const double kEffectRingRadius;
extern const double kEffectRingAngleStep;
extern const char* g_cvxDestLockClassName;
