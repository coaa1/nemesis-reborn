#pragma once
#include "game/CommandRegistry.h"
#include "game/Query.h"
#include "game/UserCommand.h"
#include "resource/PersistStream.h"

class CVXCmdUI;
class CVXGroupQuery;
class CVXPersistStream;
class CommandDefinition;

#pragma pack(push, 2)
class CVXCmdUI : public CVXCmdUser
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* archive);
    CVXGroupQuery* GetActionNameSource() const
    {
        return static_cast<CVXGroupQuery*>(static_cast<void*>(commandDefinition));
    }
    __declspec(property(get=GetActionNameSource)) CVXGroupQuery* nameSource;

    CommandDefinition* commandDefinition;
};

class CVXCmdUIMultiple : public CVXCmdUI
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* archive);
    CVXCmdUIMultiple(const CVXCmdUI& source, int multipleCount) : CVXCmdUI(source), count(static_cast<char>(multipleCount))
    {
    }
    CVXCmdUIMultiple()
    {
    }

    unsigned char count;
};
#pragma pack(pop)

extern const char* g_cvxCmdUIMultipleClassName;
