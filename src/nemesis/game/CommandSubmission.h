#pragma once
#include "stl/string.h"
#include "base/Object.h"
#include "game/PlayerState.h"
#include "resource/PersistStream.h"

class CVXCmdBase;
class CVXPersistStream;
class PlayerState;

#pragma pack(push, 2)
class CVXCmdBase : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXCmdBase()
    {
    }
    virtual void Submit(void* submittingPlayer);
    virtual void Execute() = 0;
    virtual void Serialize(CVXPersistStream* stream);
    CVXCmdBase() : player(nullptr), commandTypeId(-1)
    {
    }

    PlayerState* player;
    int commandTypeId;
};

class CVXCmdImmediate : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdImmediate() : CVXCmdBase(), text()
    {
    }

    stl::string text;
};
#pragma pack(pop)

extern const char* g_cmdBaseClassName;
