#pragma once
#include "stl/string.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "game/CommandRegistry.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXCmd;
class CVXPersistStream;
class CVXPersistent;
class CVXScriptObj;
class CommandDefinition;
class Point32;
class ScriptObjectList;

#pragma pack(push, 2)
class CVXCmd : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXCmd() {}
    virtual void Persist(CVXPersistStream* stream);
    virtual void ScheduleScriptCall();
    virtual void ExecuteScriptCall() = 0;
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmd(const char* method, const char* script, CVXPersistent* obj);
    CVXCmd() {}

    stl::string script;
    CVXPersistent* obj;
    int id;
    CommandDefinition* command;
    stl::string method;
};

class CVXCmdItemObject : public CVXCmd, virtual public CObject
{
public:
    virtual ~CVXCmdItemObject();
    virtual void Persist(CVXPersistStream* stream);
    virtual void ScheduleScriptCall();
    virtual void ExecuteScriptCall();
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdItemObject() : item_handle(static_cast<unsigned short>(-1)), obj_handle(static_cast<unsigned short>(-1)) {}

    unsigned short item_handle;
    unsigned short obj_handle;
};

class CVXCmdItemPt : public CVXCmd, virtual public CObject
{
public:
    virtual ~CVXCmdItemPt();
    virtual void Persist(CVXPersistStream* stream);
    virtual void ScheduleScriptCall();
    virtual void ExecuteScriptCall();
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdItemPt() : item_handle(static_cast<unsigned short>(-1)) {}

    unsigned short item_handle;
    Point32 dest_point;
};

class CVXCmdObjListPoint : public CVXCmd, virtual public CObject
{
public:
    virtual ~CVXCmdObjListPoint();
    virtual void Persist(CVXPersistStream* stream);
    virtual void ScheduleScriptCall();
    virtual void ExecuteScriptCall();
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdObjListPoint(const char* method, const char* script, CVXPersistent* obj, const ScriptObjectList* source, int x, int y);

    ScriptObjectList* objectList;
    Point32 point;
};

class CVXCmdObject : public CVXCmd, virtual public CObject
{
public:
    virtual ~CVXCmdObject();
    virtual void Persist(CVXPersistStream* stream);
    virtual void ScheduleScriptCall();
    virtual void ExecuteScriptCall();
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdObject() : targetObjectId(static_cast<unsigned short>(-1)) {}

    unsigned short targetObjectId;
};

class CVXCmdPoint : public CVXCmd, virtual public CObject
{
public:
    virtual ~CVXCmdPoint();
    virtual void Persist(CVXPersistStream* stream);
    virtual void ScheduleScriptCall();
    virtual void ExecuteScriptCall();
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdPoint(const char* method, const char* script, CVXPersistent* obj, int x, int y);
    CVXCmdPoint() {}

    Point32 position;
};

class CVXCmdVoid : public CVXCmd, virtual public CObject
{
public:
    virtual ~CVXCmdVoid();
    virtual void Persist(CVXPersistStream* stream);
    virtual void ScheduleScriptCall();
    virtual void ExecuteScriptCall();
    virtual int WriteDebugInfo(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdVoid()
    {
    }
};
#pragma pack(pop)

void* CreateCVXCmdItemPt();
void* CreateCVXCmdVoid();
void* CreateCVXCmdPoint();
void* CreateCVXCmdObject();
void* CreateCVXCmdItemObject();
void DoNothing();
CVXCmd* DispatchCommandBySignatureType(CVXScriptObj* context, const char* name, int type, ...);

extern CVXCmd* (*g_commandSignatureDispatch[6])();
extern const char* g_cmdClassName;
extern const char* g_cvxCmdVoidClassName;
extern const char* g_cvxCmdPointClassName;
extern const char* const kItemPointCommandClassName;
extern const char* const kItemObjectCommandClassName;
extern const char* const kObjectListPointCommandClassName;
extern unsigned char g_commandObjectItemTargetSignature[];
extern unsigned char g_commandObjectPointSignature[];
extern unsigned char g_commandObjectTargetSignature[];
extern unsigned char g_commandObjectOnlySignature[];
