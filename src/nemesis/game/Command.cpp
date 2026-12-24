#include "game/Command.h"

#include "engine/ScriptLibrary.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "game/CommandRegistry.h"
#include "game/ScriptAI.h"
#include "game/ScriptObjects.h"
#include "game/ScriptSquads.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
enum CommandSignatureType
{
    ObjectOnlySignature = 0,
    ObjectPointSignature = 1,
    ObjectTargetSignature = 2,
    ObjectItemTargetSignature = 3,
    ObjectItemPointSignature = 4,
    ObjectListPointSignature = 5
};

void WriteCommandDebugFields(const CVXCmd& command, CFile* output)
{
    char buffer[1024];
    int length = sprintf(buffer, "script=%s ", command.script.c_str());
    output->Write(buffer, length, nullptr);

    length = sprintf(buffer, "id=%d ", command.id);
    output->Write(buffer, length, nullptr);

    const char* commandName = command.command ? command.command->name.c_str() : "None";
    length = sprintf(buffer, "cmd=%s", commandName);
    output->Write(buffer, length, nullptr);
}

const unsigned int kCommandSchedulingStep = 8;
const unsigned int kCommandCallInterval = 400;
constexpr unsigned int CommandStartSpacing = 8;
constexpr unsigned int CommandScriptInterval = 400;
constexpr int PersistLoading = 1;

unsigned int GetCommandScriptDelay(bool hasCommand)
{
    if (!hasCommand)
        return 0;

    CVXBasicGame* game = g_game;
    unsigned int nextStart = game->lastcmdstarttime + CommandStartSpacing;
    if (nextStart <= game->commandTime)
        nextStart = game->commandTime;
    game->lastcmdstarttime = nextStart;
    game = g_game;
    return game->lastcmdstarttime - game->commandTime;
}

const unsigned int kCommandStartSpacing = 8;
const int kPersistLoading = 1;

unsigned int GetCommandStartDelay(const CommandDefinition* command)
{
    if (!command)
        return 0;

    unsigned int nextStart = g_game->lastcmdstarttime + kCommandStartSpacing;
    if (nextStart <= g_game->commandTime)
        nextStart = g_game->commandTime;
    g_game->lastcmdstarttime = nextStart;
    return g_game->lastcmdstarttime - g_game->commandTime;
}

const unsigned int kCommandSpacing = 8;
const int kLoading = 1;

#pragma pack(push, 1)
struct CommandHandleArgument
    {
        unsigned short handle;
        unsigned int reserved;
    };
#pragma pack(pop)
}

void* CreateCVXCmdItemPt()
{
    return new CVXCmdItemPt;
}

CVXCmdItemPt::~CVXCmdItemPt()
{
}

void* CreateCVXCmdVoid()
{
    return new CVXCmdVoid;
}

CVXCmdVoid::~CVXCmdVoid()
{
}

void* CreateCVXCmdPoint()
{
    return new CVXCmdPoint;
}

CVXCmdPoint::~CVXCmdPoint()
{
}

void* CreateCVXCmdObject()
{
    return new CVXCmdObject;
}

CVXCmdObject::~CVXCmdObject()
{
}

void* CreateCVXCmdItemObject()
{
    return new CVXCmdItemObject;
}

CVXCmdItemObject::~CVXCmdItemObject()
{
}

void* CVXCmd::CastTo(const char* className)
{
    if (className == g_cmdClassName)
        return this;

    return CVXPersistent::CastTo(className);
}

CVXCmd::CVXCmd(const char* methodName, const char* scriptName, CVXPersistent* owner)
{
    method = methodName;
    script = scriptName;
    obj = owner;
    command = nullptr;
    id = g_game->AllocateCommandId();
}

void CVXCmd::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "cmd");
    stream->SerializeString(&method, "method");
    obj = stream->SerializeObject(obj, "obj", 0);
    stream->SerializeInt(&id, "id");

    int commandIndex;
    if (!stream->loading)
    {
        commandIndex = command ? command->index : -1;
        stream->SerializeLong(&commandIndex, "cmdidx");
        return;
    }

    stream->SerializeLong(&commandIndex, "cmdidx");
    command = commandIndex != -1 ? g_commandCatalog->GetCommandByIndex(commandIndex) : nullptr;
}

int CVXCmd::WriteDebugInfo(void* output)
{
    WriteCommandDebugFields(*this, static_cast<CFile*>(output));
    return 0;
}

const char* CVXCmdVoid::GetClassName()
{
    return g_cvxCmdVoidClassName;
}

void* CVXCmdVoid::CastTo(const char* className)
{
    if (className == g_cvxCmdVoidClassName)
        return this;
    if (className == g_cmdClassName)
        return static_cast<CVXCmd*>(this);
    return CVXPersistent::CastTo(className);
}

void CVXCmdVoid::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "cmd");
    CVXCmd::Persist(stream);
    if (stream->loading == 1)
    {
        CVXMapObj* target = static_cast<CVXMapObj*>(obj);
        script = target->definition->FindScriptEntryByNameAndPayload(method.c_str(), g_commandObjectOnlySignature);
    }
}

void CVXCmdVoid::ScheduleScriptCall()
{
    CVXMapObj* target = static_cast<CVXMapObj*>(obj);
    ScriptObjectReference reference;
    reference.handle = target->Handle;
    reference.offset = 0;
    unsigned int delay = 0;
    if (command)
    {
        unsigned int nextCallTime = g_game->lastcmdstarttime + kCommandSchedulingStep;
        if (nextCallTime <= g_game->commandTime)
            nextCallTime = g_game->commandTime;
        g_game->lastcmdstarttime = nextCallTime;
        delay = g_game->lastcmdstarttime - g_game->commandTime;
    }
    ::ScheduleScriptCall(target, 0, script.c_str(), delay, kCommandCallInterval, reference);
}

void CVXCmdVoid::ExecuteScriptCall()
{
    ScriptObjectReference reference;
    reference.handle = static_cast<CVXMapObj*>(obj)->Handle;
    reference.offset = 0;
    ExecuteNamedScript(g_scriptLibrary, script.c_str(), reference);
}

int CVXCmdVoid::WriteDebugInfo(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    char buffer[1024];
    char ending[1024];

    int length = sprintf(buffer, "script=%s ", script.c_str());
    file->Write(buffer, length, nullptr);

    length = sprintf(buffer, "id=%d ", id);
    file->Write(buffer, length, nullptr);

    const char* commandName = command ? command->name.c_str() : "None";
    length = sprintf(buffer, "cmd=%s", commandName);
    file->Write(buffer, length, nullptr);

    length = sprintf(ending, kDumpLineBreak);
    file->Write(ending, length, nullptr);
    return 0;
}

CVXCmdPoint::CVXCmdPoint(const char* method, const char* script, CVXPersistent* obj, int x, int y)
    : CVXCmd(method, script, obj), position(x, y)
{
}

void CVXCmdPoint::ScheduleScriptCall()
{
    CVXMapObj* owner = static_cast<CVXMapObj*>(obj);
    ScriptObjectReference ownerReference = {owner->Handle, 0};
    unsigned int delay = GetCommandScriptDelay(command != nullptr);
    ::ScheduleScriptCall(owner, 0, script.c_str(), delay, CommandScriptInterval,
                         ownerReference, position.x, position.y);
}

void CVXCmdPoint::ExecuteScriptCall()
{
    CVXMapObj* owner = static_cast<CVXMapObj*>(obj);
    ScriptObjectReference ownerReference = {owner->Handle, 0};
    ExecuteNamedScript(g_scriptLibrary, script.c_str(), ownerReference, position.x, position.y);
}

const char* CVXCmdPoint::GetClassName()
{
    return g_cvxCmdPointClassName;
}

void* CVXCmdPoint::CastTo(const char* className)
{
    if (className == g_cvxCmdPointClassName || className == g_cmdClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

void CVXCmdPoint::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "cmd");
    stream->SerializeIntPair(&position.x, "pt");
    CVXCmd::Persist(stream);
    if (stream->loading == PersistLoading)
    {
        CVXMapObj* owner = static_cast<CVXMapObj*>(obj);
        script = owner->definition->FindScriptEntryByNameAndPayload(method.c_str(), g_commandObjectPointSignature);
    }
}

int CVXCmdPoint::WriteDebugInfo(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    WriteCommandDebugFields(*this, file);
    char buffer[1024];
    int length = sprintf(buffer, "point = (%d,%d)\n", position.x, position.y);
    file->Write(buffer, length, nullptr);
    return 0;
}

const char* CVXCmdObject::GetClassName()
{
    return g_cvxCmdObjectClassName;
}

void* CVXCmdObject::CastTo(const char* className)
{
    if (className == g_cvxCmdObjectClassName || className == g_cmdClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

void CVXCmdObject::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "cmd");
    stream->SerializeHandle(&targetObjectId, "handle");
    CVXCmd::Persist(stream);
    if (stream->loading == PersistLoading)
    {
        CVXMapObj* owner = static_cast<CVXMapObj*>(obj);
        script = owner->definition->FindScriptEntryByNameAndPayload(method.c_str(), g_commandObjectTargetSignature);
    }
}

void CVXCmdObject::ScheduleScriptCall()
{
    CVXMapObj* owner = static_cast<CVXMapObj*>(obj);
    ScriptObjectReference ownerReference = {owner->Handle, 0};
    ScriptObjectReference targetReference = {targetObjectId, 0};
    unsigned int delay = GetCommandScriptDelay(command != nullptr);
    ::ScheduleScriptCall(owner, 0, script.c_str(), delay, CommandScriptInterval, ownerReference, targetReference);
}

void CVXCmdObject::ExecuteScriptCall()
{
    CVXMapObj* owner = static_cast<CVXMapObj*>(obj);
    ScriptObjectReference ownerReference = {owner->Handle, 0};
    ScriptObjectReference targetReference = {targetObjectId, 0};
    ExecuteNamedScript(g_scriptLibrary, script.c_str(), ownerReference, targetReference);
}

int CVXCmdObject::WriteDebugInfo(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    WriteCommandDebugFields(*this, file);
    char buffer[1024];
    int length = sprintf(buffer, "handle = %d\n", static_cast<int>(targetObjectId));
    file->Write(buffer, length, nullptr);
    return 0;
}

const char* CVXCmdItemPt::GetClassName()
{
    return kItemPointCommandClassName;
}

void* CVXCmdItemPt::CastTo(const char* className)
{
    if (className == kItemPointCommandClassName || className == g_cmdClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

void CVXCmdItemPt::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "cmd");
    stream->SerializeHandle(&item_handle, "item_handle");
    stream->SerializeIntPair(&dest_point.x, "dest_point");
    CVXCmd::Persist(stream);
    if (stream->loading == kPersistLoading)
    {
        script = static_cast<CVXMapObj*>(obj)->definition->FindScriptEntryByNameAndPayload(
            method.c_str(), g_commandObjectItemTargetSignature);
    }
}

void CVXCmdItemPt::ScheduleScriptCall()
{
    CVXScriptable* object = static_cast<CVXScriptable*>(obj);
    ScriptObjectReference objectReference = {object->Handle, 0};
    ScriptObjectReference itemReference = {item_handle, 0};
    unsigned int delay = GetCommandStartDelay(command);
    ::ScheduleScriptCall(object, 0, script.c_str(), delay, kCommandCallInterval,
                         objectReference, itemReference, dest_point.x, dest_point.y);
}

void CVXCmdItemPt::ExecuteScriptCall()
{
    ScriptObjectReference objectReference = {static_cast<CHandleObject*>(obj)->Handle, 0};
    ScriptObjectReference itemReference = {item_handle, 0};
    ExecuteNamedScript(g_scriptLibrary, script.c_str(), objectReference, itemReference, dest_point.x, dest_point.y);
}

int CVXCmdItemPt::WriteDebugInfo(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    WriteCommandDebugFields(*this, file);
    char buffer[1024];
    int length = sprintf(buffer, "itemhandle = %d pt = %d, %d\n",
                         static_cast<int>(item_handle), dest_point.x, dest_point.y);
    file->Write(buffer, length, nullptr);
    return 0;
}

const char* CVXCmdItemObject::GetClassName()
{
    return kItemObjectCommandClassName;
}

void* CVXCmdItemObject::CastTo(const char* className)
{
    if (className == kItemObjectCommandClassName || className == g_cmdClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

void CVXCmdItemObject::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "cmd");
    stream->SerializeHandle(&item_handle, "item_handle");
    stream->SerializeHandle(&obj_handle, "obj_handle");
    CVXCmd::Persist(stream);
    if (stream->loading == kLoading)
    {
        CVXMapObj* owner = static_cast<CVXMapObj*>(obj);
        const char* scriptName = owner->definition->FindScriptEntryByNameAndPayload(
            method.c_str(), g_commandObjectItemTargetSignature);
        const stl::string::size_type scriptLength = strlen(scriptName);
        if (scriptLength > script.size() && scriptLength > script.capacity())
            DoNothing();
        script = scriptName;
    }
}

void CVXCmdItemObject::ScheduleScriptCall()
{
    CVXScriptable* owner = static_cast<CVXScriptable*>(obj);
    CommandHandleArgument ownerArgument = {static_cast<unsigned short>(owner->Handle), 0};
    CommandHandleArgument itemArgument = {item_handle, 0};
    CommandHandleArgument objectArgument = {obj_handle, 0};
    unsigned int delay = 0;
    if (command)
    {
        unsigned int nextCommandTime = g_game->lastcmdstarttime + kCommandSpacing;
        if (nextCommandTime <= g_game->commandTime)
            nextCommandTime = g_game->commandTime;
        g_game->lastcmdstarttime = nextCommandTime;
        delay = g_game->lastcmdstarttime - g_game->commandTime;
    }
    ::ScheduleScriptCall(owner, 0, script.c_str(), delay, kCommandCallInterval,
        ownerArgument, itemArgument, objectArgument);
}

void CVXCmdItemObject::ExecuteScriptCall()
{
    ScriptObjectReference ownerReference = {static_cast<CHandleObject*>(obj)->Handle, 0};
    ScriptObjectReference itemReference = {item_handle, 0};
    ScriptObjectReference targetReference = {obj_handle, 0};
    ExecuteNamedScript(g_scriptLibrary, script.c_str(), ownerReference, itemReference, targetReference);
}

int CVXCmdItemObject::WriteDebugInfo(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    WriteCommandDebugFields(*this, file);

    char buffer[1024];
    int length = sprintf(buffer, "handle = %d itemhandle\n", static_cast<int>(obj_handle),
        static_cast<int>(item_handle));
    file->Write(buffer, length, nullptr);
    return 0;
}

const char* CVXCmdObjListPoint::GetClassName()
{
    return kObjectListPointCommandClassName;
}

void* CVXCmdObjListPoint::CastTo(const char* className)
{
    if (className == kObjectListPointCommandClassName || className == g_cmdClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

CVXCmdObjListPoint::CVXCmdObjListPoint(const char* method, const char* script, CVXPersistent* obj,
                                     const ScriptObjectList* source, int x, int y)
    : CVXCmd(method, script, obj), objectList(new ScriptObjectList(*source)), point(x, y)
{
}

void CVXCmdObjListPoint::ScheduleScriptCall()
{
    CVXScriptable* object = static_cast<CVXScriptable*>(obj);
    ScriptObjectReference objectReference = {object->Handle, 0};
    ScriptObjectList* arguments = objectList;
    objectList = nullptr;
    unsigned int delay = GetCommandStartDelay(command);
    ::ScheduleScriptCall(object, 0, script.c_str(), delay, kCommandCallInterval,
                         objectReference, arguments, point.x, point.y);
}

void CVXCmdObjListPoint::ExecuteScriptCall()
{
    ScriptObjectReference objectReference = {static_cast<CHandleObject*>(obj)->Handle, 0};
    ScriptObjectList* arguments = objectList;
    objectList = nullptr;
    ExecuteNamedScript(g_scriptLibrary, script.c_str(), objectReference, arguments, point.x, point.y);
}

void CVXCmdObjListPoint::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "cmd");

    if (stream->loading)
    {
        unsigned int hasObjects = 0;
        stream->SerializeUnsignedInt(&hasObjects, "pobjlist");
        if (hasObjects)
        {
            objectList = new ScriptObjectList();
            objectList->Persist(stream);
        }
        else
        {
            objectList = nullptr;
        }
    }
    else
    {
        unsigned int hasObjects = objectList != nullptr;
        stream->SerializeUnsignedInt(&hasObjects, "pobjlist");
        if (objectList)
        {
            objectList->Persist(stream);
        }
    }

    stream->SerializeIntPair(&point.x, "point");
    CVXCmd::Persist(stream);

    if (stream->loading == 1)
    {
        script = static_cast<CVXMapObj*>(obj)->definition->FindScriptEntryByNameAndPayload(
            method.c_str(), g_commandObjectItemTargetSignature);
    }
}

int CVXCmdObjListPoint::WriteDebugInfo(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    WriteCommandDebugFields(*this, file);
    char buffer[1024];
    int length = sprintf(buffer, "point=(%d,%d)\n", point.x, point.y);
    file->Write(buffer, length, nullptr);
    return 0;
}

void DoNothing()
{
}

CVXCmd* DispatchCommandBySignatureType(CVXScriptObj* context, const char* name, int type, ...)
{
    const void* signature;
    switch (type)
    {
    case ObjectOnlySignature:
        signature = g_commandObjectOnlySignature;
        break;
    case ObjectPointSignature:
        signature = g_commandObjectPointSignature;
        break;
    case ObjectTargetSignature:
        signature = g_commandObjectTargetSignature;
        break;
    case ObjectItemTargetSignature:
        signature = g_commandObjectItemTargetSignature;
        break;
    case ObjectItemPointSignature:
        signature = g_commandObjectItemPointSignature;
        break;
    case ObjectListPointSignature:
        signature = g_commandObjectListPointSignature;
        break;
    default:
        return nullptr;
    }

    if (!context->definition->FindScriptEntryByNameAndPayload(name, signature))
    {
        return nullptr;
    }

    return g_commandSignatureDispatch[type]();
}
