#pragma once
#include "stl/deque.h"
#include "stl/hash_map.h"
#include "stl/list.h"
#include "stl/string.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"

class CVXPersistStream;
class CVXScriptable;
class CVXSequence;
class SequenceRecord;
class ThreadManager;

const char* LoadSequences(stl::deque<SequenceRecord>* sequences, int source);

#pragma pack(push, 2)
class CVXSequence : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXSequence()
    {
    }
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void SetStatus(const char* status);
    int GetStatus();
    CVXSequence();
    enum LoadingTag
    {
        kForLoading
    };

    // Leaves the state that Persist reads uninitialized.
    explicit CVXSequence(LoadingTag)
    {
    }

    stl::string name;
    stl::string script;
    unsigned int compiled;
    stl::list<stl::string> prerequisites;
    unsigned int autorunAllowed;
    unsigned int isLocal;
    int scriptId;
    int lastInstructionExceedTime;
};

class CVXSequenceManager : public CVXScriptable, public XmlTagHandler, virtual public CObject
{
public:
    virtual ~CVXSequenceManager();
    virtual void Persist(CVXPersistStream* stream);
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    virtual int AfterScriptExecution(unsigned int scriptIndex, unsigned int executionResult);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXSequenceManager(ThreadManager* manager);
    int RunSequence(stl::string name);
    void RunReadySequences();
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    const char* LoadSequences(const char* filename, unsigned int local);
    void InitializeScriptsUsingStoredMode();
    CVXSequenceManager() : CVXScriptable(false)
    {
    }

    CVXSequence* currentSequence;
    CVXSequence fallbackSequence;
    stl::string scriptFilename;
    stl::hash_map<stl::string, CVXSequence*> sequences;
    int currentId;
    unsigned int loadingLocal;
};

// Sequence metadata containing four strings and an enabled flag.
class SequenceRecord
{
public:
    ~SequenceRecord()
    {
    }
    SequenceRecord() : enabled(1)
    {
    }
    SequenceRecord(const SequenceRecord& source)
        : title(source.title), wizard(source.wizard), filename(source.filename),
          description(source.description), enabled(source.enabled)
    {
    }

    stl::string title;
    stl::string wizard;
    stl::string filename;
    stl::string description;
    int enabled;
};

// Polymorphic XML reader retaining sequence nesting state, destination deque, and pending record.
class SequenceXmlReader : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    explicit SequenceXmlReader(stl::deque<SequenceRecord>* sequences)
        : inSequence(0), sequences(sequences), pendingSequence(nullptr)
    {
    }

    unsigned int inSequence;
    stl::deque<SequenceRecord>* sequences;
    SequenceRecord* pendingSequence;
};
#pragma pack(pop)

void* CreateCVXSequenceManager();
void* CreateCVXSequence();
void DumpSequenceStatus();
const char* SaveSequences(stl::deque<SequenceRecord>* sequences, int destination);

extern const char* const kSequenceRuntimeClassName;
extern const char* const kSequenceManagerRuntimeClassName;
extern const char g_sequenceXmlPrerequisiteTag[13];
extern const char g_sequenceXmlSequenceTag[9];
extern const char g_sequenceXmlRootTag[10];
extern const char* const kPrerequisiteOutsideSequenceErrorText;
extern const char* const kMisplacedSequenceErrorText;
