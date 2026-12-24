#pragma once
#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/PlayerState.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
class CVXScriptObj;
class CVXShip;
class CommandDefinition;
class PlayerState;
class Point32;
class ScriptObjectList;

#pragma pack(push, 2)
class CVXCmdUser : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CVXCmdUser();
    virtual unsigned int Submit(void* player);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* archive);
    CVXCmdUser() : player(nullptr), commandTypeId(-1), modifier1(0), modifier0(0), handle(0xffff), x{0, 0}
    {
    }

    PlayerState* player;
    int commandTypeId;
    unsigned char modifier1;
    unsigned char modifier0;
    unsigned short handle;
    Point32 x;
};

class CVXCmdDefault : public CVXCmdUser
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* archive);
};

class CVXCmdUseItem : public CVXCmdUser
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual void Execute();
    virtual void Serialize(CVXPersistStream* archive);
    bool CanUseWithoutTarget();
    CVXCmdUseItem() : handle(-1)
    {
    }

    unsigned short handle;
};
#pragma pack(pop)

void SubdivideScriptObjectList(ScriptObjectList* input, stl::list<ScriptObjectList>* output);
void AdjustCommandDestination(CVXScriptObj* object, Point32* position, int radius);
void IssueUnboardCommand(ScriptObjectList* selection, Point32 position, int queued);
bool CheckCommandTransportEligibility(CVXShip* expectedTransport, int mode, unsigned int objectId, unsigned int x, unsigned int y, bool* available);
void ExecuteObjectListCommand(ScriptObjectList* selection, CommandDefinition* command, Point32* position, unsigned short* targetId, unsigned int* queueFlags, unsigned char* scriptFlag, unsigned int depth);
void ExecuteObjectCommand(unsigned short objectId, CommandDefinition* command, Point32* position, unsigned short* targetId, unsigned int* queueFlags, unsigned char* scriptFlag, unsigned int depth);
void ExecuteObjectListDefaultCommand(ScriptObjectList* selection, Point32* position, unsigned short* targetId, unsigned int* queueFlags, unsigned char* scriptFlag, unsigned int depth);
void __fastcall DestroyObjectListCommandWorkspace(stl::pair<stl::string, ScriptObjectList>* workspace);

extern const char* g_cmdUserClassName;
extern const char* const kCmdDefaultRuntimeName;
extern unsigned int g_commandObjectCenterX;
extern unsigned int g_commandObjectCenterY;
