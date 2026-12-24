#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "resource/File.h"
#include "resource/Persistent.h"
#include "ui/GameControlLoader.h"

class CFile;
class CVXBuildingsInSettlementQuery;
class CVXPersistStream;
class CVXPersistent;
class CVXPlayerFlagsQuery;
class IdValueRegistry;

#pragma pack(push, 2)
class CVXPersistStream : virtual public CObject
{
public:
    virtual ~CVXPersistStream()
    {
    }
    virtual void AttachStream(void* stream, int ownsStream) = 0;
    virtual void Open(const char* filename) = 0;
    virtual void Close() = 0;
    virtual unsigned int GetAuxiliaryWord() = 0;
    virtual void SetAuxiliaryWord(unsigned int word) = 0;
    virtual void SerializeHandle(unsigned short* value, const char* tag) = 0;
    virtual void SerializeIntPair(int* values, const char* tag) = 0;
    virtual void SerializeBytes(void* buffer, unsigned int byteCount, const char* tag) = 0;
    virtual void SerializeString(stl::string* value, const char* tag) = 0;
    virtual void SerializeText(const char** text, const char* tag) = 0;
    virtual void SerializeStringValue(const char** value, const char* tag) = 0;
    virtual void SerializeSChar(signed char* value, const char* tag) = 0;
    virtual void SerializeUChar(unsigned char* value, const char* tag) = 0;
    virtual void SerializeUShort(unsigned short* value, const char* tag) = 0;
    virtual void Serialize32BitValue(float* value, const char* tag) = 0;
    virtual void SerializeInt(int* value, const char* tag) = 0;
    virtual void SerializeLong(int* value, const char* tag) = 0;
    virtual void SerializeUnsignedInt(unsigned int* value, const char* tag) = 0;
    virtual CVXPersistent* SerializeObject(CVXPersistent* object, const char* tag, unsigned int flags) = 0;
    virtual void SerializeObjectReference(CVXPersistent* object, const char* tag);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    static const char* StaticClassName();
    void SerializeUChar(char* value, const char* tag)
    {
        SerializeUChar(reinterpret_cast<unsigned char*>(value), tag);
    }
    void SerializeLong(unsigned int* value, const char* tag)
    {
        SerializeLong(reinterpret_cast<int*>(value), tag);
    }
    void SerializeInt(unsigned int* value, const char* tag)
    {
        SerializeInt(reinterpret_cast<int*>(value), tag);
    }
    void SerializeIntPair(const int* values, const char* tag)
    {
        SerializeIntPair(const_cast<int*>(values), tag);
    }
    void SerializeUShort(unsigned int* value, const char* tag)
    {
        SerializeUShort(reinterpret_cast<unsigned short*>(value), tag);
    }
    void SerializeUShort(int* value, const char* tag)
    {
        SerializeUShort(reinterpret_cast<unsigned short*>(value), tag);
    }
    void SerializeStringValue(const unsigned char** value, const char* tag)
    {
        SerializeStringValue(reinterpret_cast<const char**>(value), tag);
    }
    void SerializeUShort(short* value, const char* tag)
    {
        SerializeUShort(reinterpret_cast<unsigned short*>(value), tag);
    }

    CFile* stream;
    int ownsStream;
    int loading;
};

class CVXPersistStreamDump : public CVXPersistStream, virtual public CObject
{
public:
    virtual ~CVXPersistStreamDump()
    {
    }
    virtual void AttachStream(void* stream, int ownsStream);
    virtual void Open(const char* filename);
    virtual void Close();
    virtual unsigned int GetAuxiliaryWord();
    virtual void SetAuxiliaryWord(unsigned int word);
    virtual void SerializeHandle(unsigned short* value, const char* tag);
    virtual void SerializeIntPair(int* values, const char* tag);
    virtual void SerializeBytes(void* buffer, unsigned int byteCount, const char* tag);
    virtual void SerializeString(stl::string* value, const char* tag);
    virtual void SerializeText(const char** text, const char* tag);
    virtual void SerializeStringValue(const char** value, const char* tag);
    virtual void SerializeSChar(signed char* value, const char* tag);
    virtual void SerializeUChar(unsigned char* value, const char* tag);
    virtual void SerializeUShort(unsigned short* value, const char* tag);
    virtual void Serialize32BitValue(float* value, const char* tag);
    virtual void SerializeInt(int* value, const char* tag);
    virtual void SerializeLong(int* value, const char* tag);
    virtual void SerializeUnsignedInt(unsigned int* value, const char* tag);
    virtual CVXPersistent* SerializeObject(CVXPersistent* object, const char* tag, unsigned int flags);
    virtual void SerializeObjectReference(CVXPersistent* object, const char* tag);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPersistStreamDump(stl::string* output);
    void BeginSection(const char* name);
    void EndSection();

    stl::string prefix;
    stl::string* output;
};

class CVXPersistStreamLoad : public CVXPersistStream, virtual public CObject
{
public:
    virtual ~CVXPersistStreamLoad();
    virtual void AttachStream(void* stream, int ownsStream);
    virtual void Open(const char* filename);
    virtual void Close();
    virtual unsigned int GetAuxiliaryWord();
    virtual void SetAuxiliaryWord(unsigned int word);
    virtual void SerializeHandle(unsigned short* value, const char* tag);
    virtual void SerializeIntPair(int* values, const char* tag);
    virtual void SerializeBytes(void* buffer, unsigned int byteCount, const char* tag);
    virtual void SerializeString(stl::string* value, const char* tag);
    virtual void SerializeText(const char** text, const char* tag);
    virtual void SerializeStringValue(const char** value, const char* tag);
    virtual void SerializeSChar(signed char* value, const char* tag);
    virtual void SerializeUChar(unsigned char* value, const char* tag);
    virtual void SerializeUShort(unsigned short* value, const char* tag);
    virtual void Serialize32BitValue(float* value, const char* tag);
    virtual void SerializeInt(int* value, const char* tag);
    virtual void SerializeLong(int* value, const char* tag);
    virtual void SerializeUnsignedInt(unsigned int* value, const char* tag);
    virtual CVXPersistent* SerializeObject(CVXPersistent* object, const char* tag, unsigned int flags);
    virtual void PrepareTag(const char* tag);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPersistStreamLoad();
    CVXPersistent* ReadObjectReference()
    {
        unsigned int objectIndex;
        CVXPersistStream::SerializeInt(&objectIndex, "dw");
        if (objectIndex >= primaryWords.size())
            throw static_cast<const char*>(g_iniInvalidIntegerError);
        return primaryWords[objectIndex];
    }

    stl::vector<CVXPersistent*> primaryWords;
    stl::vector<CVXPersistent*> secondaryWords;
    unsigned int auxiliaryWord;
};

class CVXPersistStreamSave : public CVXPersistStream, virtual public CObject
{
public:
    virtual ~CVXPersistStreamSave()
    {
        if (stream)
        {
            if (ownsStream)
                delete stream;
            stream = nullptr;
            objectIds.clear();
            activeObjects.clear();
        }
    }
    virtual void AttachStream(void* stream, int ownsStream);
    virtual void Open(const char* filename);
    virtual void Close();
    virtual unsigned int GetAuxiliaryWord();
    virtual void SetAuxiliaryWord(unsigned int word);
    virtual void SerializeHandle(unsigned short* value, const char* tag);
    virtual void SerializeIntPair(int* values, const char* tag);
    virtual void SerializeBytes(void* buffer, unsigned int byteCount, const char* tag);
    virtual void SerializeString(stl::string* value, const char* tag);
    virtual void SerializeText(const char** text, const char* tag);
    virtual void SerializeStringValue(const char** value, const char* tag);
    virtual void SerializeSChar(signed char* value, const char* tag);
    virtual void SerializeUChar(unsigned char* value, const char* tag);
    virtual void SerializeUShort(unsigned short* value, const char* tag);
    virtual void Serialize32BitValue(float* value, const char* tag);
    virtual void SerializeInt(int* value, const char* tag);
    virtual void SerializeLong(int* value, const char* tag);
    virtual void SerializeUnsignedInt(unsigned int* value, const char* tag);
    virtual CVXPersistent* SerializeObject(CVXPersistent* object, const char* tag, unsigned int flags);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPersistStreamSave();

    stl::map<CVXPersistent*, unsigned int> objectIds;
    stl::vector<CVXPersistent*> activeObjects;
    unsigned int auxiliaryWord;
};

class CVXPersistStreamSaveXML : public CVXPersistStreamSave, virtual public CObject
{
public:
    virtual ~CVXPersistStreamSaveXML();
    virtual void AttachStream(void* stream, int ownsStream);
    virtual void Open(const char* filename);
    virtual void Close();
    virtual void SerializeIntPair(int* values, const char* tag);
    virtual void SerializeBytes(void* buffer, unsigned int byteCount, const char* tag);
    virtual void SerializeString(stl::string* value, const char* tag);
    virtual void SerializeText(const char** text, const char* tag);
    virtual void SerializeStringValue(const char** value, const char* tag);
    virtual void SerializeSChar(signed char* value, const char* tag);
    virtual void SerializeUChar(unsigned char* value, const char* tag);
    virtual void SerializeUShort(unsigned short* value, const char* tag);
    virtual void Serialize32BitValue(float* value, const char* tag);
    virtual void SerializeInt(int* value, const char* tag);
    virtual void SerializeLong(int* value, const char* tag);
    virtual void SerializeUnsignedInt(unsigned int* value, const char* tag);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPersistStreamSaveXML();
};

// Scoped dump section or XML element with owned tag and position tracking.
class PersistTagScope
{
public:
    PersistTagScope(CVXPersistStream* owner, const char* tagName);
    ~PersistTagScope();

    CFile* outputStream;
    CFile* positionStream;
    unsigned int startPositionOrLength;
    stl::string tagName;
    CVXPersistStream* owner;
};

// Owns a persistence stream and deletes it on destruction.
struct PersistStreamHandle
{
    explicit PersistStreamHandle(CVXPersistStream* value) : stream(value) {}

    CVXPersistStream* stream;
};
#pragma pack(pop)

void PersistFileContents(CVXPersistStream* stream, const char* filename);
void PersistObjectPointerVector(CVXPersistStream* stream, stl::vector<CVXBuildingsInSettlementQuery*>* objects, const char* tag, const char* objectType);
void PersistObjectPointerVectorEntries(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects, const char* tag, const char* objectType);
void PersistObjectPointerSequence(CVXPersistStream* stream, stl::vector<CVXPlayerFlagsQuery*>* objects, const char* tag, const char* objectType);
void PersistTaggedObjectPointerVector(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects, const char* tag, const char* objectType);
void PersistTaggedObjectPointerSequence(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects, const char* tag, const char* objectType);
void PersistString(stl::string* value, CVXPersistStream* stream, const char* tag);
void PersistInt(unsigned int* value, CVXPersistStream* stream, const char* tag);
void PersistObjectReference(CVXPersistent** reference, CVXPersistStream* stream, const char* tag);

extern unsigned short g_nullPersistenceId;
extern unsigned short g_referencePersistenceId;
extern const unsigned char kCStringPointerThrowInfo[16];
extern const unsigned char kAllocatedPointerExceptionThrowInfo[16];
extern const char* g_errorReadFailed;
extern const char* g_errorWriteFailed;
extern const char* g_classNameCVXPersistStream;
extern const char* g_classNameCVXPersistStreamLoad;
extern const char* g_classNameCVXPersistStreamSave;
extern const char* g_classNameCVXPersistStreamSaveXML;
extern const char* g_classNameCVXPersistStreamDump;
extern const char kDumpLineBreak[2];
extern const char kDumpIndentation[4];
extern const char kDumpSectionOpening[3];
extern const char kClosingBraceToken[2];
extern const char kClosingBraceTokenTerminator;
extern char g_persistStringReadBuffer[2048];
extern char g_persistXmlTagBuffer[];
extern unsigned int g_persistXmlTagDepth;
extern IdValueRegistry* g_persistentClassRegistry;
extern char g_persistDumpFormatBuffer[];
