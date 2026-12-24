#include "resource/PersistStream.h"

#include "base/Object.h"
#include "engine/ScriptRegistry.h"
#include "game/Command.h"
#include "game/ScriptEnvironment.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/IdValueRegistry.h"
#include "resource/IndexedHandlePool.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
void AppendDumpPrefix(stl::string& output, const stl::string& prefix)
{
    output.append(kDumpLineBreak);
    output.append(prefix);
}

void AppendDumpLinePrefix(stl::string* output, const stl::string& prefix)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
}

enum
{
    kPersistencePairBytes = 2 * sizeof(int),
    kSaveFileMode = 15,
    kCompressionBufferSize = 0x20000,
    kCompressionBlockSize = 0x400,
    kCompressionWriteMode = 2,
    kCompressionOwnsStream = 1
};

void WritePersistenceBytes(CFile* stream, const void* data, unsigned int size)
{
    unsigned int written;
    const char* error = stream->Write(data, size, &written);
    if (error)
        throw error;
    if (written != size)
        throw g_errorWriteFailed;
}

const unsigned int kIntPairByteCount = 2 * sizeof(int);
const int kSaveFileOpenMode = 15;

void ThrowPersistenceError(const char* error)
{
    throw error;
}

const unsigned short kUnregisteredPersistenceId = 0xffff;
const int kPersistenceXmlOpenFlags = 14;

void WritePersistenceXmlValue(CFile* stream, const char* tag, int value)
{
    if (!tag)
    {
        tag = "nulltag";
    }
    sprintf(g_persistXmlTagBuffer, "<%s>%d</%s>\n", tag, value, tag);
    const char* error = stream->Write(g_persistXmlTagBuffer, strlen(g_persistXmlTagBuffer), nullptr);
    if (error)
    {
        throw error;
    }
}

const char* const kUntaggedElementName = "nulltag";

void WriteXmlText(CFile* stream, const char* text)
{
    const char* error = stream->Write(text, strlen(text), nullptr);
    if (error)
        throw error;
}

template <class Value>
static void WritePersistenceXmlValue(CFile* stream, const char* tag, const char* format, Value value)
{
    if (!tag)
        tag = "nulltag";
    sprintf(g_persistXmlTagBuffer, format, tag, value, tag);
    const char* error = stream->Write(g_persistXmlTagBuffer, strlen(g_persistXmlTagBuffer), nullptr);
    if (error)
        ThrowPersistenceError(error);
}

enum
{
    kOpenForReading = 1
};

template <class Scalar>
static Scalar ReadScalar(CFile& file)
{
    Scalar value;
    unsigned int bytesRead;
    const char* error = file.Read(&value, sizeof(value), &bytesRead);
    if (error)
        throw error;
    if (bytesRead != sizeof(value))
        throw g_errorReadFailed;
    return value;
}

// Frees the text again when reading it fails half way.
class TextBuffer
{
public:
    explicit TextBuffer(char* characters) : characters(characters)
    {
    }
    ~TextBuffer()
    {
        delete[] characters;
    }
    char* Get() const
    {
        return characters;
    }
    char* Release()
    {
        char* released = characters;
        characters = NULL;
        return released;
    }

private:
    TextBuffer(const TextBuffer&);
    TextBuffer& operator=(const TextBuffer&);

    char* characters;
};

void ReadExactly(CFile& stream, void* buffer, unsigned int byteCount, const char* shortReadError)
{
    unsigned int bytesRead = 0;
    const char* error = stream.Read(buffer, byteCount, &bytesRead);
    if (error)
    {
        throw error;
    }
    if (bytesRead != byteCount)
    {
        throw shortReadError;
    }
}

char* ReadNewText(CFile& stream, unsigned int length)
{
    char* text = new char[length + 1];
    if (length)
    {
        ReadExactly(stream, text, length, g_errorReadFailed);
    }
    text[length] = '\0';
    return text;
}

const unsigned int kFileTransferBufferSize = 1024 * 1024;
const int kFileContentsReadMode = 0xc3;
const int kFileContentsWriteMode = 0xcf;

class FileTransferBuffer
{
public:
    FileTransferBuffer() : bytes(::operator new(kFileTransferBufferSize))
    {
    }

    ~FileTransferBuffer()
    {
        ::operator delete(bytes);
    }

    void* bytes;
};

void ThrowAllocatedFileError(const char* message)
{
    const char** error = new const char*(message);
    throw error;
}

void PersistPointerEntries(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects,
    const char* tag, const char* objectType)
{
    PersistTagScope outerScope(stream, tag);
    unsigned int count = reinterpret_cast<unsigned int>(tag);
    {
        XmlTagScope propertiesScope(stream, "properties");
        if (!stream->loading)
        {
            count = objects->size();
            stream->SerializeInt(&count, "count");
        }
        else
        {
            stream->SerializeInt(&count, "count");
            objects->clear();
        }
    }

    CVXPersistent* object = reinterpret_cast<CVXPersistent*>(stream);
    for (unsigned int index = 0; index < count; ++index)
    {
        XmlTagScope objectScope(stream, "object");
        if (stream->loading)
        {
            object = stream->SerializeObject(object, objectType, 0);
            objects->push_back(object);
        }
        else
        {
            stream->SerializeObject((*objects)[index], objectType, 0);
        }
    }
}

void PersistPointerEntriesByIndex(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects,
                                 const char* tag, const char* objectType)
{
    PersistTagScope scope(stream, tag);
    int count = static_cast<int>(reinterpret_cast<unsigned int>(tag));
    {
        XmlTagScope properties(stream, "properties");
        if (!stream->loading)
        {
            count = objects->size();
        }
        stream->SerializeInt(&count, "count");
        if (stream->loading)
        {
            objects->clear();
        }
    }

    CVXPersistent* object = reinterpret_cast<CVXPersistent*>(stream);
    for (volatile unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        XmlTagScope element(stream, "object");
        if (!stream->loading)
        {
            stream->SerializeObject((*objects)[index], objectType, 0);
        }
        else
        {
            object = stream->SerializeObject(object, objectType, 0);
            objects->push_back(object);
        }
    }
}
}

__declspec(noinline) void* CVXPersistStream::CastTo(const char* className)
{
    if (className == g_classNameCVXPersistStream)
    {
        return this;
    }
    return CObject::CastTo(className);
}

const char* CVXPersistStreamLoad::GetClassName()
{
    return g_classNameCVXPersistStreamLoad;
}

void* CVXPersistStreamLoad::CastTo(const char* className)
{
    if (className == g_classNameCVXPersistStreamLoad)
    {
        return this;
    }
    if (className == g_classNameCVXPersistStream)
    {
        return static_cast<CVXPersistStream*>(this);
    }
    return CObject::CastTo(className);
}

const char* CVXPersistStreamSave::GetClassName()
{
    return g_classNameCVXPersistStreamSave;
}

void* CVXPersistStreamSave::CastTo(const char* className)
{
    if (className == g_classNameCVXPersistStreamSave || className == g_classNameCVXPersistStream)
        return this;
    return CObject::CastTo(className);
}

const char* CVXPersistStreamSaveXML::GetClassName()
{
    return g_classNameCVXPersistStreamSaveXML;
}

void* CVXPersistStreamSaveXML::CastTo(const char* className)
{
    if (className == g_classNameCVXPersistStreamSaveXML ||
        className == g_classNameCVXPersistStreamSave ||
        className == g_classNameCVXPersistStream)
        return this;
    return CObject::CastTo(className);
}

PersistTagScope::PersistTagScope(CVXPersistStream* owner, const char* tagName)
    : owner(owner)
{
    CObject* object = owner ? static_cast<CObject*>(owner) : nullptr;
    CVXPersistStreamDump* dump = object
        ? static_cast<CVXPersistStreamDump*>(object->CastTo(g_classNameCVXPersistStreamDump)) : nullptr;
    if (dump)
    {
        dump->BeginSection(tagName);
        return;
    }

    object = owner ? static_cast<CObject*>(owner) : nullptr;
    void* xml = object ? object->CastTo(g_classNameCVXPersistStreamSaveXML) : nullptr;
    outputStream = xml ? owner->stream : nullptr;
    if (!outputStream)
    {
        return;
    }

    ++g_persistXmlTagDepth;
    this->tagName = tagName;
    positionStream = owner->stream;
    startPositionOrLength = positionStream->GetPosition();
    sprintf(g_persistXmlTagBuffer, "<%s>\r\n", this->tagName.c_str());
    outputStream->Write(g_persistXmlTagBuffer, strlen(g_persistXmlTagBuffer), nullptr);
}

PersistTagScope::~PersistTagScope()
{
    CObject* object = owner ? static_cast<CObject*>(owner) : nullptr;
    CVXPersistStreamDump* dump = object
        ? static_cast<CVXPersistStreamDump*>(object->CastTo(g_classNameCVXPersistStreamDump)) : nullptr;
    if (dump)
    {
        dump->EndSection();
        return;
    }

    if (!outputStream)
    {
        return;
    }

    --g_persistXmlTagDepth;
    startPositionOrLength = positionStream->GetPosition() - startPositionOrLength;
    sprintf(g_persistXmlTagBuffer, "</%s>\r\n", tagName.c_str());
    outputStream->Write(g_persistXmlTagBuffer, strlen(g_persistXmlTagBuffer), nullptr);
}

void CVXPersistStream::SerializeObjectReference(CVXPersistent* object, const char* tag)
{
    object->Persist(this);
}

CVXPersistStreamSave::CVXPersistStreamSave()
    : objectIds(stl::less<CVXPersistent*>())
{
    stream = nullptr;
    g_persistXmlTagDepth = 0;
    loading = 0;
}

void CVXPersistStreamSave::Open(const char* filename)
{
    const char* error = filename;
    stream = g_openFile(filename, kSaveFileOpenMode, &error);
    if (error)
    {
        ThrowPersistenceError(error);
    }
    stream = new CLzisFile(stream, kCompressionBufferSize, kCompressionBlockSize, kCompressionWriteMode, 1);
    ownsStream = 1;
}

void CVXPersistStreamSave::Close()
{
    if (ownsStream && stream)
    {
        delete stream;
    }
    stream = nullptr;
    objectIds.clear();
    activeObjects.clear();
}

void CVXPersistStreamSave::Serialize32BitValue(float* value, const char* tag)
{
    unsigned int bytesWritten;
    const char* error = stream->Write(value, sizeof(*value), &bytesWritten);
    if (error)
    {
        ThrowPersistenceError(error);
    }
    if (bytesWritten != sizeof(*value))
    {
        ThrowPersistenceError(g_errorWriteFailed);
    }
}

void CVXPersistStreamSave::SerializeUShort(unsigned short* value, const char* tag)
{
    WritePersistenceBytes(stream, value, sizeof(*value));
}

void CVXPersistStreamSave::SerializeSChar(signed char* value, const char* tag)
{
    WritePersistenceBytes(stream, value, sizeof(*value));
}

void CVXPersistStreamSave::SerializeText(const char** text, const char* tag)
{
    unsigned int length = strlen(*text);
    unsigned int bytesWritten;
    const char* error = stream->Write(&length, sizeof(length), &bytesWritten);
    if (error)
    {
        throw error;
    }
    if (bytesWritten != sizeof(length))
    {
        throw g_errorWriteFailed;
    }
    if (length)
    {
        error = stream->Write(*text, length, &bytesWritten);
        if (error)
        {
            throw error;
        }
        if (bytesWritten != length)
        {
            throw g_errorWriteFailed;
        }
    }
}

void CVXPersistStreamSave::SerializeString(stl::string* value, const char* tag)
{
    unsigned int length = value->size();
    unsigned int bytesWritten;
    const char* error = stream->Write(&length, sizeof(length), &bytesWritten);
    if (error)
    {
        throw error;
    }
    if (bytesWritten != sizeof(length))
    {
        throw g_errorWriteFailed;
    }
    if (length)
    {
        error = stream->Write(value->data(), length, &bytesWritten);
        if (error)
        {
            throw error;
        }
        if (bytesWritten != length)
        {
            throw g_errorWriteFailed;
        }
    }
}

void CVXPersistStreamSave::SerializeBytes(void* buffer, unsigned int byteCount, const char* tag)
{
    unsigned int bytesWritten = reinterpret_cast<unsigned int>(buffer);
    const char* error = stream->Write(buffer, byteCount, &bytesWritten);
    if (error)
    {
        throw error;
    }
    if (bytesWritten != byteCount)
    {
        throw g_errorWriteFailed;
    }
}

void CVXPersistStreamSave::SerializeIntPair(int* values, const char* tag)
{
    unsigned int bytesWritten;
    const char* error = stream->Write(values, kIntPairByteCount, &bytesWritten);
    if (error)
    {
        throw error;
    }
    if (bytesWritten != kIntPairByteCount)
    {
        throw g_errorWriteFailed;
    }
}

void CVXPersistStreamLoad::SerializeHandle(unsigned short* value, const char* tag)
{
    SerializeUShort(value, tag);
}

CVXPersistent* CVXPersistStreamSave::SerializeObject(CVXPersistent* object, const char* tag, unsigned int flags)
{
    if (!object)
    {
        unsigned short persistenceId = g_nullPersistenceId;
        SerializeUShort(&persistenceId, "pid");
        return object;
    }

    auto found = objectIds.find(object);
    if (found != objectIds.end())
    {
        int objectId = static_cast<int>(found->second);
        unsigned short persistenceId = g_referencePersistenceId;
        SerializeUShort(&persistenceId, "pid");
        SerializeInt(&objectId, "dw");
        return object;
    }

    const char* className = object->GetClassName();
    auto registration = g_persistentClassRegistry->classIds.find(className);
    unsigned short persistenceId = registration == g_persistentClassRegistry->classIds.end()
        ? kUnregisteredPersistenceId : registration->second;
    if (persistenceId == g_nullPersistenceId)
    {
        throw g_invalidCompressionArgumentError;
    }

    const unsigned int objectId = objectIds.size();
    objectIds[object] = objectId;
    activeObjects.push_back(object);
    SerializeUShort(&persistenceId, "pid");
    object->Persist(this);
    activeObjects.pop_back();
    return object;
}

CVXPersistStreamSaveXML::CVXPersistStreamSaveXML() : CVXPersistStreamSave()
{
}

CVXPersistStreamSaveXML::~CVXPersistStreamSaveXML()
{
}

void CVXPersistStreamSaveXML::Open(const char* filename)
{
    stl::string path(filename);
    path += ".debug.xml";
    const char* error = nullptr;
    stream = g_openFile(path.c_str(), kPersistenceXmlOpenFlags, &error);
    if (error)
    {
        throw error;
    }
    ownsStream = 1;
}

void CVXPersistStreamSaveXML::Close()
{
    if (!stream)
        return;
    delete stream;
    stream = nullptr;
}

unsigned int CVXPersistStreamSave::GetAuxiliaryWord()
{
    return auxiliaryWord;
}

void CVXPersistStreamSave::SetAuxiliaryWord(unsigned int word)
{
    auxiliaryWord = word;
}

void CVXPersistStreamSaveXML::SerializeUnsignedInt(unsigned int* value, const char* tag)
{
    WritePersistenceXmlValue(stream, tag, static_cast<int>(*value));
}

void CVXPersistStreamSaveXML::SerializeLong(int* value, const char* tag)
{
    WritePersistenceXmlValue(stream, tag, *value);
}

void CVXPersistStreamSaveXML::SerializeInt(int* value, const char* tag)
{
    if (!tag)
        tag = kUntaggedElementName;
    sprintf(g_persistXmlTagBuffer, "<%s>%d</%s>\n", tag, *value, tag);
    WriteXmlText(stream, g_persistXmlTagBuffer);
}

void CVXPersistStreamSaveXML::Serialize32BitValue(float* value, const char* tag)
{
    WritePersistenceXmlValue(stream, tag, "<%s>%f</%s>\n", static_cast<double>(*value));
}

void CVXPersistStreamSaveXML::SerializeUShort(unsigned short* value, const char* tag)
{
    WritePersistenceXmlValue(stream, tag, "<%s>%d</%s>\n", static_cast<int>(*value));
}

void CVXPersistStreamSaveXML::SerializeUChar(unsigned char* value, const char* tag)
{
    WritePersistenceXmlValue(stream, tag, "<%s>%d</%s>\n", static_cast<int>(*value));
}

void CVXPersistStreamSaveXML::SerializeSChar(signed char* value, const char* tag)
{
    WritePersistenceXmlValue(stream, tag, "<%s>%d</%s>\n", static_cast<int>(*value));
}

void CVXPersistStreamSaveXML::SerializeStringValue(const char** value, const char* tag)
{
    if (!tag)
        tag = kUntaggedElementName;
    sprintf(g_persistXmlTagBuffer, "<%s>%s</%s>\n", tag, *value, tag);
    WriteXmlText(stream, g_persistXmlTagBuffer);
}

void CVXPersistStreamSaveXML::SerializeText(const char** text, const char* tag)
{
    if (!tag)
        tag = kUntaggedElementName;
    sprintf(g_persistXmlTagBuffer, "<%s>%s</%s>\n", tag, *text, tag);
    WriteXmlText(stream, g_persistXmlTagBuffer);
}

void CVXPersistStreamSaveXML::SerializeString(stl::string* value, const char* tag)
{
    if (!tag)
        tag = kUntaggedElementName;
    sprintf(g_persistXmlTagBuffer, "<%s>%s</%s>\n", tag, value->c_str(), tag);
    WriteXmlText(stream, g_persistXmlTagBuffer);
}

void CVXPersistStreamSaveXML::SerializeIntPair(int* values, const char* tag)
{
    if (tag)
    {
        const char* error = stream->Write(tag, strlen(tag), nullptr);
        if (error)
        {
            ThrowPersistenceError(error);
        }
    }
    else
    {
        tag = "nulltag";
    }

    sprintf(g_persistXmlTagBuffer, "<%s>%d,%d</%s>\n", tag, values[0], values[1], tag);

    const char* error = stream->Write(g_persistXmlTagBuffer, strlen(g_persistXmlTagBuffer), nullptr);
    if (error)
    {
        ThrowPersistenceError(error);
    }
}

CVXPersistStreamLoad::CVXPersistStreamLoad()
{
    stream = nullptr;
    g_persistXmlTagDepth = 0;
    loading = 1;
}

CVXPersistStreamLoad::~CVXPersistStreamLoad()
{
    if (stream)
    {
        if (ownsStream)
            delete stream;
        stream = nullptr;
    }
}

void CVXPersistStreamLoad::Open(const char* filename)
{
    // An opener that does not report a status leaves the file name as the error.
    const char* error = filename;
    stream = g_openFile(filename, kOpenForReading, &error);
    if (error)
    {
        throw error;
    }
    ownsStream = 1;
}

void CVXPersistStreamLoad::AttachStream(void* attachedStream, int takeOwnership)
{
    stream = static_cast<CFile*>(attachedStream);
    ownsStream = takeOwnership;
}

void CVXPersistStreamLoad::Close()
{
    if (ownsStream && stream)
        delete stream;
    stream = nullptr;
}

unsigned int CVXPersistStreamLoad::GetAuxiliaryWord()
{
    return auxiliaryWord;
}

void CVXPersistStreamLoad::SetAuxiliaryWord(unsigned int word)
{
    throw new const char*(g_rleMappingError);
}

void CVXPersistStreamLoad::SerializeInt(int* value, const char* tag)
{
    PrepareTag(tag);

    int loadedValue;
    unsigned int bytesRead;
    const char* error = stream->Read(&loadedValue, sizeof(loadedValue), &bytesRead);
    if (error)
    {
        throw error;
    }
    if (bytesRead != sizeof(loadedValue))
    {
        throw g_errorReadFailed;
    }
    *value = loadedValue;
}

void CVXPersistStreamLoad::Serialize32BitValue(float* value, const char* tag)
{
    PrepareTag(tag);
    *value = ReadScalar<float>(*stream);
}

void CVXPersistStreamLoad::SerializeUShort(unsigned short* value, const char* tag)
{
    PrepareTag(tag);
    *value = ReadScalar<unsigned short>(*stream);
}

void CVXPersistStreamLoad::SerializeSChar(signed char* value, const char* tag)
{
    PrepareTag(tag);
    *value = ReadScalar<signed char>(*stream);
}

void CVXPersistStreamLoad::SerializeStringValue(const char** value, const char* tag)
{
    unsigned int bytesRead = 0xffffffff;
    PrepareTag(tag);

    unsigned int length;
    const char* error = stream->Read(&length, sizeof(length), &bytesRead);
    if (error)
        throw error;
    if (bytesRead != sizeof(length))
        throw g_errorWriteFailed;

    TextBuffer text(new char[length + 1]);
    if (!text.Get())
        throw g_outOfMemoryError;
    if (length > 0)
    {
        error = stream->Read(text.Get(), length, &bytesRead);
        if (error)
            throw error;
        if (bytesRead != length)
            throw g_errorReadFailed;
    }
    text.Get()[length] = '\0';
    *value = text.Release();
}

void CVXPersistStreamLoad::SerializeText(const char** text, const char* tag)
{
    PrepareTag(tag);
    unsigned int length;
    ReadExactly(*stream, &length, sizeof(length), g_errorWriteFailed);
    *text = ReadNewText(*stream, length);
}

void CVXPersistStreamLoad::SerializeString(stl::string* value, const char* tag)
{
    PrepareTag(tag);
    unsigned int length;
    ReadExactly(*stream, &length, sizeof(length), g_errorWriteFailed);
    if (!length)
    {
        *value = kEmptyTextLiteral;
        return;
    }
    if (length < sizeof(g_persistStringReadBuffer))
    {
        ReadExactly(*stream, g_persistStringReadBuffer, length, g_errorReadFailed);
        g_persistStringReadBuffer[length] = '\0';
        *value = g_persistStringReadBuffer;
        return;
    }

    char* text = ReadNewText(*stream, length);
    *value = text;
    delete[] text;
}

void CVXPersistStreamLoad::SerializeBytes(void* buffer, unsigned int byteCount, const char* tag)
{
    PrepareTag(tag);
    ReadExactly(*stream, buffer, byteCount, g_errorReadFailed);
}

void CVXPersistStreamLoad::SerializeIntPair(int* values, const char* tag)
{
    PrepareTag(tag);
    ReadExactly(*stream, values, 2 * sizeof(*values), nullptr);
}

// Compiler gap: not proven equal to the original (different: 246 of 269 trials agree. First difference: return value: original 0x10000700, rebuilt 0xd). The game runs the original machine code for this function.
CVXPersistent* CVXPersistStreamLoad::SerializeObject(CVXPersistent* object, const char* tag, unsigned int flags)
{
    unsigned short persistenceId;
    SerializeUShort(&persistenceId, "pid");
    if (persistenceId == g_nullPersistenceId)
    {
        return nullptr;
    }
    if (persistenceId == g_referencePersistenceId)
    {
        unsigned int objectIndex;
        CVXPersistStream::SerializeInt(&objectIndex, "dw");
        if (objectIndex >= primaryWords.size())
        {
            throw static_cast<const char*>(g_iniInvalidIntegerError);
        }
        return primaryWords[objectIndex];
    }

    const auto registration = g_persistentClassRegistry->factories.find(persistenceId);
    object = registration != g_persistentClassRegistry->factories.end() && registration->second.factory
        ? static_cast<CVXPersistent*>(registration->second.factory()) : nullptr;
    if (!object)
    {
        throw static_cast<const char*>(g_variantSelectionError);
    }
    primaryWords.push_back(object);
    secondaryWords.push_back(object);
    object->Persist(this);
    secondaryWords.pop_back();
    return object;
}

void PersistFileContents(CVXPersistStream* stream, const char* filename)
{
    FileTransferBuffer buffer;
    const char* error;
    unsigned int remaining;
    unsigned int transferred;
    CFile* volatile file;

    if (!stream->loading)
    {
        file = g_openFile(filename, kFileContentsReadMode, &error);
        if (error)
        {
            ThrowAllocatedFileError(error);
        }

        remaining = file->GetSize();
        stream->SerializeInt(&remaining, "filesize");
        while (remaining)
        {
            const unsigned int count = stl::min(remaining, kFileTransferBufferSize);
            error = file->Read(buffer.bytes, count, &transferred);
            if (transferred != count || error)
            {
                ThrowAllocatedFileError(g_iniInvalidIntegerError);
            }

            stream->SerializeBytes(buffer.bytes, count, "data");
            remaining -= count;
        }
    }
    else
    {
        file = g_openFile(filename, kFileContentsWriteMode, &error);
        if (error)
        {
            ThrowAllocatedFileError(error);
        }

        file->Seek(0, FILE_BEGIN);
        stream->SerializeInt(&remaining, "filesize");
        while (remaining)
        {
            const unsigned int count = stl::min(remaining, kFileTransferBufferSize);
            stream->SerializeBytes(buffer.bytes, count, "data");
            error = file->Write(buffer.bytes, count, &transferred);
            if (transferred != count || error)
            {
                ThrowAllocatedFileError(g_iniInvalidIntegerError);
            }

            remaining -= count;
        }
    }

    delete file;
}

const char* CVXPersistStream::StaticClassName()
{
    return g_classNameCVXPersistStream;
}

const char* CVXPersistStreamDump::GetClassName()
{
    return g_classNameCVXPersistStreamDump;
}

void* CVXPersistStreamDump::CastTo(const char* className)
{
    if (className == g_classNameCVXPersistStreamDump)
    {
        return this;
    }
    return CVXPersistStream::CastTo(className);
}

CVXPersistStreamDump::CVXPersistStreamDump(stl::string* output)
    : output(output)
{
    loading = 0;
}

unsigned int CVXPersistStreamDump::GetAuxiliaryWord()
{
    return static_cast<unsigned int>(-1);
}

void CVXPersistStreamDump::SerializeUnsignedInt(unsigned int* value, const char* tag)
{
    AppendDumpPrefix(*output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %d", tag, static_cast<int>(*value));
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeLong(int* value, const char* tag)
{
    AppendDumpPrefix(*output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %d", tag, *value);
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeInt(int* value, const char* tag)
{
    AppendDumpPrefix(*output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %d", tag, *value);
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::Serialize32BitValue(float* value, const char* tag)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %g", tag, static_cast<double>(*value));
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeUShort(unsigned short* value, const char* tag)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %d", tag, static_cast<unsigned int>(*value));
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeUChar(unsigned char* value, const char* tag)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %d", tag, static_cast<unsigned int>(*value));
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeSChar(signed char* value, const char* tag)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %d", tag, static_cast<int>(*value));
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeStringValue(const char** value, const char* tag)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %s", tag, *value);
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeText(const char** text, const char* tag)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %s", tag, *text);
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeString(stl::string* value, const char* tag)
{
    output->append(kDumpLineBreak);
    output->append(prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: %s", tag, value->c_str());
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeObjectReference(CVXPersistent* object, const char* tag)
{
    AppendDumpLinePrefix(output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: (Persistent&)", tag);
    output->append(g_persistDumpFormatBuffer);

    CObject* referencedObject = object;
    if (referencedObject)
    {
        CHandleObject* handleObject = static_cast<CHandleObject*>(referencedObject->CastTo(g_classNameCHandleObject));
        if (handleObject)
        {
            sprintf(g_persistDumpFormatBuffer, "handle %d", static_cast<unsigned short>(handleObject->Handle));
        }
    }
}

CVXPersistent* CVXPersistStreamDump::SerializeObject(CVXPersistent* object, const char* tag, unsigned int flags)
{
    AppendDumpLinePrefix(output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: (CVXPersistent*)", tag);
    output->append(g_persistDumpFormatBuffer);

    CObject* referencedObject = object;
    if (referencedObject)
    {
        CHandleObject* handleObject = static_cast<CHandleObject*>(referencedObject->CastTo(g_classNameCHandleObject));
        if (handleObject)
        {
            sprintf(g_persistDumpFormatBuffer, "handle %d", static_cast<unsigned short>(handleObject->Handle));
        }
    }
    return nullptr;
}

void CVXPersistStreamDump::SerializeBytes(void* buffer, unsigned int byteCount, const char* tag)
{
    AppendDumpLinePrefix(output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: (memory - %d bytes)", tag, byteCount);
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeIntPair(int* values, const char* tag)
{
    AppendDumpLinePrefix(output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: [%d, %d]", tag, values[0], values[1]);
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::SerializeHandle(unsigned short* value, const char* tag)
{
    AppendDumpLinePrefix(output, prefix);
    sprintf(g_persistDumpFormatBuffer, "%s: [%d]", tag, static_cast<unsigned int>(*value));
    output->append(g_persistDumpFormatBuffer);
}

void CVXPersistStreamDump::BeginSection(const char* name)
{
    AppendDumpLinePrefix(output, prefix);
    output->append(name);
    output->append(kDumpSectionOpening);
    prefix.append(kDumpIndentation);
}

void CVXPersistStreamDump::EndSection()
{
    output->append(kDumpLineBreak);
    prefix.erase(0, 2);
    output->append(prefix);
    output->append(kClosingBraceToken);
}

void PersistObjectPointerVector(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects,
    const char* tag, const char* objectType)
{
    PersistPointerEntries(stream, objects, tag, objectType);
}

void PersistObjectPointerVectorEntries(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects,
            const char* tag, const char* objectType)
{
    PersistPointerEntriesByIndex(stream, objects, tag, objectType);
}

void PersistObjectPointerSequence(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects,
    const char* tag, const char* objectType)
{
    PersistPointerEntries(stream, objects, tag, objectType);
}

void PersistTaggedObjectPointerVector(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects,
    const char* tag, const char* objectType)
{
    PersistPointerEntries(stream, objects, tag, objectType);
}

// Compiler gap: not proven equal to the original (different: 41 of 123 trials agree. First difference: call #7: original calls 0070aa80, rebuilt calls 00487c60). The game runs the original machine code for this function.
void PersistTaggedObjectPointerSequence(CVXPersistStream* stream, stl::vector<CVXPersistent*>* objects,
            const char* tag, const char* objectType)
{
    PersistPointerEntriesByIndex(stream, objects, tag, objectType);
}

void PersistString(stl::string* value, CVXPersistStream* stream, const char* tag)
{
    DoNothing();
    stream->SerializeString(value, tag);
}

void PersistInt(unsigned int* value, CVXPersistStream* stream, const char* tag)
{
    DoNothing();
    stream->SerializeUnsignedInt(value, tag);
}

void PersistObjectReference(CVXPersistent** reference, CVXPersistStream* stream, const char* tag)
{
    *reference = stream->SerializeObject(*reference, tag, 0);
}
