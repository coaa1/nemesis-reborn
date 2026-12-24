#pragma once
#include "stl/string.h"
#include "game/CommandSubmission.h"
#include "resource/PersistStream.h"

class CVXCmdBase;
class CVXCmdImmediate;
class CVXPersistStream;

#pragma pack(push, 2)
class CVXCmdMessage : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXCmdMessage();
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXCmdMessage() : CVXCmdBase(), text()
    {
    }

    stl::string text;
};

class CVXChatMessage : public CVXCmdImmediate
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXChatMessage();
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXChatMessage() : CVXCmdImmediate()
    {
    }

    int mapX;
    int mapY;
    unsigned short playersmask;
};
#pragma pack(pop)

extern const char* g_cvxCmdMessageClassName;
extern const char* g_cvxChatMessageClassName;
