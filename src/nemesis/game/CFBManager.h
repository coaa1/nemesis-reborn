#pragma once
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/ThreadManager.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
class CVXThreadable;
class ScriptObjectList;
class ThreadManager;
struct ThreadRecord;

#pragma pack(push, 2)
class CVXCFBMan : public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXCFBMan();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void InitializeThreads();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCFBMan(ThreadManager* manager, int allocateHandle, int handleMode);
    void RefreshFeedback();
    ThreadRecord* OnRefreshThread(ThreadRecord* thread);
    CVXCFBMan() : CVXThreadable(), feedbackObjects()
    {
    }

    ScriptObjectList feedbackObjects;
};
#pragma pack(pop)

void* CreateCVXCFBMan();

extern const char* g_cfbManClassName;
extern int g_convFeedbackStayLitInterval;
extern int g_convFeedbackRefreshInterval;
