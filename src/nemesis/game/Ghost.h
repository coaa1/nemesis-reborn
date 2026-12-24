#pragma once
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/ScriptClass.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXGhost;
class CVXMapObj;
class CVXPersistStream;
class CVXUnit;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXGhost : public CVXUnit, virtual public CObject
{
public:
    virtual ~CVXGhost();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void Initialize();
    virtual CVXMapObj* Clone(CVXMapObj** result);
    virtual CVXMapObj* CopyTo(CVXMapObj* target);
    virtual void ApplyDeathMagic(ThreadRecord* thread);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXGhost(ScriptClassDefinition* source);
    CVXGhost() : CVXUnit(true) {}
    CVXGhost(ScriptClassDefinition* source, bool deferConfiguration) : CVXUnit(source)
    {
    }
    template<class Configure>
    CVXGhost(ScriptClassDefinition* source, Configure configure) : CVXUnit(source)
    {
        configure();
    }
};

// Spatial search mask, ghost caster, and count of damaged targets.
class GhostDeathMagicVisitor
{
public:
    bool VisitUnit(CVXUnit* target);

    unsigned int searchMask;
    CVXGhost* caster;
    int affectedCount;
};
#pragma pack(pop)

void* CreateGhost();

extern const char* g_cvxGhostClassName;
extern int g_ghostMinHealthPercent;
extern int g_ghostDamage;
