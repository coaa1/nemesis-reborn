#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "game/CommandSubmission.h"
#include "resource/PersistStream.h"

class CVXCmdBase;
class CVXPersistStream;
class Point32;

#pragma pack(push, 2)
class CVXCmdCancelCmd : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXCmdCancelCmd() : target(-1)
    {
    }

    int cmdid;
    unsigned short target;
};

class CVXCmdGiveItem : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXCmdGiveItem() : hGiver(-1), hItem(-1), hTaker(-1)
    {
    }

    unsigned short hGiver;
    unsigned short hItem;
    unsigned short hTaker;
    Point32 destination;
};

class CVXCmdSetFog : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);

    unsigned int fogEnabled;
};

class CVXCmdSetSpeed : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);

    int speed;
};

class CVXCmdSummonObject : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXCmdSummonObject();
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* stream);
    CVXCmdSummonObject() : CVXCmdBase(), className() {}

    int playerIndex;
    Point32 position;
    stl::string className;
};

class CVXCmdToggleFog : public CVXCmdBase
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
};
#pragma pack(pop)

void RegisterEmptyTerminationCallback();
void ReturnWithoutCleanup();

extern const char* g_cvxCmdCancelCmdClassName;
extern const char* const kSetSpeedCommandClassName;
extern const char* g_cvxCmdGiveItemClassName;
extern const char* g_cvxCmdToggleFogClassName;
extern const char* g_cvxCmdSetFogClassName;
extern const char* g_cvxCmdSummonObjectClassName;
