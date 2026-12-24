#include "engine/Sequence.h"

#include "base/AllocationHolder.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "engine/Environment.h"
#include "engine/ScriptRegistry.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Command.h"
#include "game/NamedQuery.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "platform/Diagnostics.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/SmartPathfinderBuilder.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"

namespace
{
const int kCreateForWriting = 15;

enum SequenceStatus
{
    SequenceWaiting = 0,
    SequenceRunning = 1,
    SequenceFinished = 2
};

const int kGameSequenceSource = 1;
const unsigned int kSequenceXmlBufferCapacity = 2048;
const unsigned int kUseHashedScripts = 1;
const unsigned int kSkipHandleAllocation = 0;
const int kLoadingMode = 1;

Logger* GetSequenceLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

enum
{
    kInitialSequenceBuckets = 100,
    kSynchronousHandle = 1
};

const char* SequencesFileName(int source)
{
    return source == kGameSequenceSource
        ? "CurrentGame/sequences/sequences.xml"
        : "CurrentMap/sequences/sequences.xml";
}

struct SequencesXmlWriter
{
    CFile* file;
    const char* error;
    char* buffer;

    SequencesXmlWriter(CFile* stream, char* output) : file(stream), error(nullptr), buffer(output)
    {
    }

    void Write(unsigned int length)
    {
        if (!error)
            error = file->Write(buffer, length, nullptr);
    }

    void Indent(unsigned int depth)
    {
        if (error)
            return;
        stl::fill_n(buffer, depth, '\t');
        Write(depth);
    }

    void Text(const char* text)
    {
        if (error)
            return;
        sprintf(buffer, text);
        Write(strlen(buffer));
    }

    void Attribute(const char* name, const char* value)
    {
        if (error)
            return;
        sprintf(buffer, "%s", value);
        {
            stl::string escaped = EscapeXmlText(buffer);
            sprintf(buffer, "%s=\"%s\"", name, escaped.c_str());
        }
        Write(strlen(buffer));
    }

    void Open(const char* name, unsigned int depth, bool root)
    {
        Indent(depth);
        if (!error)
            Write(sprintf(buffer, root ? "<%s>\r\n" : "<%s", name));
    }

    void Close(const char* name, unsigned int depth)
    {
        Indent(depth);
        if (!error)
            Write(sprintf(buffer, "</%s>\r\n", name));
    }
};

bool IsSequenceAttribute(const XmlElement& element, unsigned int index, const char* name)
{
    return index < element.attributeCount && stricmp(element.attributes[index].name, name) == 0;
}

void ReportSequenceScriptError(const stl::string& scriptFilename)
{
    if (GetSequenceLogger()->reportInvalidThread)
    {
        LogFormatted(GetSequenceLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSequenceLogger(), "Error compiling sequence script %s", scriptFilename.c_str());
    }
}

void StoreFinishedScriptSequenceStatus(const CVXSequence& sequence)
{
    const stl::string path = "/SequenceStatus/" + g_game->name + kDirectorySlashSuffix + sequence.name;
    g_environment->SetString(path.c_str(), "Finished");
}

void PersistSequenceEntry(
    CVXPersistStream* stream, stl::string& key, CVXPersistent*& sequence)
{
    {
        XmlTagScope keyScope(stream, "key");
        DoNothing();
        stream->SerializeString(&key, "sequence");
    }
    {
        XmlTagScope valueScope(stream, "value");
        PersistObjectReference(&sequence, stream, "sequence");
    }
}
}

void* CreateCVXSequenceManager()
{
    return new CVXSequenceManager;
}

void* CreateCVXSequence()
{
    return new CVXSequence(CVXSequence::kForLoading);
}

const char* CVXSequence::GetClassName()
{
    return kSequenceRuntimeClassName;
}

void* CVXSequence::CastTo(const char* className)
{
    if (className == kSequenceRuntimeClassName)
        return this;
    return CVXPersistent::CastTo(className);
}

const char* CVXSequenceManager::GetClassName()
{
    return kSequenceManagerRuntimeClassName;
}

void* CVXSequenceManager::CastTo(const char* className)
{
    if (className == kSequenceManagerRuntimeClassName)
    {
        return this;
    }
    return CVXScriptable::CastTo(className);
}

// Compiler gap: not proven equal to the original (different: 59 of 180 trials agree. First difference: memory at this+0x74 or 0x10040074: original leaves 0x01011031, rebuilt leaves 0x10011031). The game runs the original machine code for this function.
CVXSequenceManager::CVXSequenceManager(ThreadManager* manager)
    : CVXScriptable(manager, kUseHashedScripts, kSkipHandleAllocation, kSynchronousHandle)
{
    currentId = 0;
}

// Compiler gap: not proven equal to the original (different: 60 of 64 trials agree. First difference: call #4 to 0070aa80: stack argument 1 is 0x90000 in the original, 0xa00 in the rebuilt). The game runs the original machine code for this function.
CVXSequenceManager::~CVXSequenceManager()
{
    for (const auto& entry : sequences)
    {
        delete entry.second;
    }
}

void CVXSequence::SetStatus(const char* status)
{
    stl::string statusPath = "/SequenceStatus/" + g_game->name;
    stl::string gamePath = statusPath + "/";
    stl::string key = gamePath + name;
    g_environment->SetString(key.c_str(), status);
}

int CVXSequence::GetStatus()
{
    const stl::string path = stl::string("/SequenceStatus/") + g_game->name + "/" + name;
    stl::string status;
    g_environment->GetString(&status, path.c_str());
    if (status == "Waiting")
        return SequenceWaiting;
    if (status == "Running")
        return SequenceRunning;
    if (status == "Finished")
        return SequenceFinished;
    if (status.empty())
    {
        const stl::string initialPath = stl::string("/SequenceStatus/") + g_game->name + "/" + name;
        g_environment->SetString(initialPath.c_str(), "Waiting");
    }
    return SequenceWaiting;
}

int CVXSequenceManager::RunSequence(stl::string name)
{
    if (sequences.find(name) == sequences.end())
    {
        if (GetSequenceLogger()->reportInvalidThread)
        {
            LogFormatted(GetSequenceLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetSequenceLogger(),
                "Invalid sequence %s -- check sequence name or if the script compiled OK", name.c_str());
        }
        return 0;
    }
    CVXSequence* sequence = sequences[name];
    if (!sequence->compiled)
    {
        sequence->SetStatus("Finished");
        return 0;
    }
    if (sequence->GetStatus() == SequenceRunning)
    {
        if (!sequence->compiled)
        {
            sequence->SetStatus("Finished");
        }
        return 0;
    }

    int interval;
    g_gameplayConfiguration->ReadInteger("GamePlay", "SequenceExecutionInterval", &interval);
    ::ScheduleScriptCall(this, sequence->scriptId, sequence->name.c_str(), 0, interval);
    GetScriptThreadState(sequence->scriptId)->context->ReplaceText(kDirectorySlashSuffix);
    sequence->SetStatus("Running");
    return 1;
}

#pragma optimize("", off)
void CVXSequenceManager::RunReadySequences()
{
    bool changed;
    do
    {
        changed = false;
        for (const auto& entry : sequences)
        {
            CVXSequence* sequence = entry.second;
            FormatSharedString("[%s - %d]", entry.first.c_str(), sequence->scriptId);
            if (!sequence || sequence->GetStatus() != SequenceWaiting || !sequence->autorunAllowed)
            {
                continue;
            }

            bool ready = true;
            for (const stl::string& prerequisite : sequence->prerequisites)
            {
                auto found = sequences.find(prerequisite);
                if (found == sequences.end() || !found->second)
                {
                    Logger* logger = GetSequenceLogger();
                    if (logger->reportInvalidThread)
                    {
                        LogFormatted(GetSequenceLogger(), "\r\n ");
                        LogFormattedWithContinuationPrefix(
                            GetSequenceLogger(), "%s sequence not found", prerequisite.c_str());
                    }
                }
                else if (found->second->GetStatus() != SequenceFinished)
                {
                    ready = false;
                    break;
                }
            }
            if (!ready)
            {
                continue;
            }

            if (sequence->compiled && sequence->GetStatus() != SequenceRunning)
            {
                int interval;
                g_gameplayConfiguration->ReadInteger("GamePlay", "SequenceExecutionInterval", &interval);
                ::ScheduleScriptCall(this, sequence->scriptId, sequence->name.c_str(), 0, interval);
                ScriptExecutionState* state = GetScriptThreadState(sequence->scriptId);
                state->context->ReplaceText(kDirectorySlashSuffix);
                sequence->SetStatus("Running");
            }
            else if (!sequence->compiled)
            {
                stl::string path = "/SequenceStatus/" + g_game->name;
                stl::string expanded = path + kDirectorySlashSuffix;
                stl::string key = expanded + sequence->name;
                g_environment->SetString(key.c_str(), "Finished");
            }
            changed = true;
        }
    } while (changed);
}
#pragma optimize("", on)

// Compiler gap: not proven equal to the original (different: 220 of 270 trials agree. First difference: memory at 0x28: original leaves 0x00000000, rebuilt leaves 0x00000001). The game runs the original machine code for this function.
const char* CVXSequenceManager::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (stricmp(element.name, "sequence") == 0)
    {
        currentSequence = new CVXSequence;
        currentSequence->scriptId = currentId++;
        currentSequence->autorunAllowed = 1;
        currentSequence->isLocal = loadingLocal;

        unsigned int index = 0;
        while (index < element.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsSequenceAttribute(element, index, "name"))
            {
                currentSequence->name = UnescapeXmlText(element.attributes[index].value).c_str();
                const bool duplicate =
                    sequences.find(stl::string(UnescapeXmlText(element.attributes[index].value).c_str())) != sequences.end();
                if (duplicate)
                {
                    if (GetSequenceLogger()->reportInvalidThread)
                    {
                        LogFormatted(GetSequenceLogger(), "\r\n ");
                        stl::string sequenceName = UnescapeXmlText(element.attributes[index].value);
                        LogFormattedWithContinuationPrefix(GetSequenceLogger(), "%s duplicate sequence name", sequenceName.c_str());
                    }
                    delete currentSequence;
                    currentSequence = &fallbackSequence;
                }
                else
                {
                    sequences[stl::string(UnescapeXmlText(element.attributes[index].value).c_str())] = currentSequence;
                }
                ++index;
            }
            if (IsSequenceAttribute(element, index, "script"))
            {
                scriptFilename = UnescapeXmlText(element.attributes[index++].value).c_str();
            }
            if (IsSequenceAttribute(element, index, "autorunallowed"))
            {
                if (strcmp(UnescapeXmlText(element.attributes[index++].value).c_str(), "no") == 0)
                {
                    currentSequence->autorunAllowed = 0;
                }
            }
            if (index == firstUnread)
            {
                ++index;
            }
        }
    }
    else if (stricmp(element.name, "prerequisite") == 0)
    {
        if (!currentSequence)
        {
            return g_iniInvalidIntegerError;
        }

        unsigned int index = 0;
        while (index < element.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsSequenceAttribute(element, index, "sequencename"))
            {
                currentSequence->prerequisites.push_back(stl::string(UnescapeXmlText(element.attributes[index++].value).c_str()));
            }
            if (index == firstUnread)
            {
                ++index;
            }
        }
    }
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 264 of 268 trials agree. First difference: original: return ; rebuilt: fault too many calls (after 200 calls)). The game runs the original machine code for this function.
const char* CVXSequenceManager::EndTag(unsigned int unused, void* element)
{
    const XmlElement& closed = *static_cast<const XmlElement*>(element);
    if (stricmp(closed.name, "sequence") != 0)
    {
        return nullptr;
    }
    if (scriptFilename == kEmptyTextLiteral)
    {
        return g_iniInvalidIntegerError;
    }

    const char* openError;
    FileHandle file(g_openFile(scriptFilename.c_str(), 1, &openError));
    if (openError)
    {
        currentSequence->compiled = 0;
        ReportSequenceScriptError(scriptFilename);
    }

    const unsigned int size = file.stream->GetSize();
    AllocationHolder buffer;
    buffer.allocation = GetMemoryPool()->Allocate(size + 1);
    char* text = static_cast<char*>(buffer.allocation);
    file.stream->ReadAt(text, 0, size, 0);
    text[size] = 0;
    delete file.stream;
    file.stream = nullptr;

    {
        const stl::string script = BuildQueryScriptDeclarations() + stl::string(text) + "\n}";
        if (g_scriptLibrary->CompileScript(currentSequence->name.c_str(), script.c_str(), g_scriptVoidTypeName, 1))
        {
            currentSequence->compiled = 0;
            ReportSequenceScriptError(scriptFilename);
        }
        else
        {
            currentSequence->compiled = 1;
            currentSequence->script = script;
        }

        currentSequence = nullptr;
        scriptFilename = kEmptyTextLiteral;
    }
    buffer.Release();
    return nullptr;
}

void CVXSequenceManager::OnScriptFinished(int scriptId, unsigned int result)
{
    for (const auto& entry : sequences)
    {
        CVXSequence* sequence = entry.second;
        if (sequence->scriptId == scriptId)
        {
            StoreFinishedScriptSequenceStatus(*sequence);
        }
    }
    RunReadySequences();
}

const char* CVXSequenceManager::LoadSequences(const char* filename, unsigned int local)
{
    currentSequence = nullptr;
    XmlParseContext parser(this, g_memoryPointerPool, 0);
    loadingLocal = local;
    return static_cast<const char*>(parser.ParseFile(filename, 4096));
}

void CVXSequenceManager::InitializeScriptsUsingStoredMode()
{
    const unsigned int sequenceCount = sequences.size();
    InitializeScripts(sequenceCount == 0 ? 1 : sequenceCount);
}

void DumpSequenceStatus()
{
    AppendDiagnosticText("\r\n---------------[ Sequence status ]--------------\r\n");
    char text[256];
    CVXSequenceManager* manager = g_world->sequenceManager;
    for (auto sequence = manager->sequences.begin(); sequence != manager->sequences.end(); ++sequence)
    {
        switch (sequence->second->GetStatus())
        {
        case SequenceWaiting:
            sprintf(text, "'%s' waiting.\r\n", sequence->first.c_str());
            break;
        case SequenceRunning:
        {
            ScriptExecutionState* execution =
                g_world->sequenceManager->GetScriptThreadState(sequence->second->scriptId);
            if (execution)
                sprintf(text, "'%s' running. [Line %d]\r\n", sequence->first.c_str(),
                        execution->context->sourceLine);
            else
                sprintf(text, "'%s' ERROR\r\n", sequence->first.c_str());
            break;
        }
        case SequenceFinished:
            sprintf(text, "'%s' finished.\r\n", sequence->first.c_str());
            break;
        }
        AppendDiagnosticText(text);
    }
}

CVXSequence::CVXSequence()
    : compiled(0), autorunAllowed(0), isLocal(0), scriptId(0), lastInstructionExceedTime(0)
{
}

void CVXSequence::Persist(CVXPersistStream* stream)
{
    PersistTagScope sequenceScope(stream, "sequence");
    stream->SerializeString(&name, "name");
    stream->SerializeUnsignedInt(&compiled, "compiled-successfully");
    {
        PersistTagScope prerequisiteScope(stream, "prerequisite");
        int count;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (!stream->loading)
            {
                count = prerequisites.size();
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                prerequisites.erase(prerequisites.begin(), prerequisites.end());
            }
        }
        stl::list<stl::string>::iterator prerequisite = prerequisites.begin();
        for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
        {
            {
                XmlTagScope objectScope(stream, "object");
                if (!stream->loading)
                {
                    stream->SerializeString(&*prerequisite, "sequence");
                }
                else
                {
                    stl::string value;
                    DoNothing();
                    stream->SerializeString(&value, "sequence");
                    prerequisites.push_back(value);
                }
            }
            ++prerequisite;
        }
    }
    stream->SerializeUnsignedInt(&autorunAllowed, "autorun");
    stream->SerializeUnsignedInt(&isLocal, "local");
    stream->SerializeLong(&scriptId, "id");
    stream->SerializeInt(&lastInstructionExceedTime, "lastinstrexceedtime");
    if (compiled)
    {
        stream->SerializeString(&script, "source");
        if (stream->loading == kLoadingMode && g_scriptLibrary->CompileScript(name.c_str(), script.c_str(), "void", 1))
        {
            FormatSharedString("sequence from savegame does not compile : %d\n", name.c_str());
        }
    }
}

void CVXSequenceManager::Persist(CVXPersistStream* stream)
{
    PersistTagScope managerScope(stream, "sequencemanager");
    {
        PersistTagScope sequencesScope(stream, "sequences");
        XmlTagScope propertiesScope(stream, "properties");
        int count;
        CVXPersistent* sequence = nullptr;
        if (!stream->loading)
        {
            count = sequences.size();
            stream->SerializeInt(&count, "count");
            for (const auto& entry : sequences)
            {
                stl::string key = entry.first;
                sequence = entry.second;
                PersistSequenceEntry(stream, key, sequence);
            }
        }
        else
        {
            stream->SerializeInt(&count, "count");
            sequences.clear();
            for (unsigned int index = 0; index != static_cast<unsigned int>(count); ++index)
            {
                stl::string key;
                PersistSequenceEntry(stream, key, sequence);
                sequences[key] = static_cast<CVXSequence*>(sequence);
            }
        }
    }
    CVXScriptable::Persist(stream);
    stream->SerializeString(&scriptFilename, "script");
    stream->SerializeInt(&currentId, "curid");
    stream->SerializeUnsignedInt(&loadingLocal, "loading-local");
}

const char* LoadSequences(stl::deque<SequenceRecord>* sequences, int source)
{
    sequences->clear();
    SequenceXmlReader reader(sequences);
    XmlParseContext xml(&reader, g_memoryPointerPool, 0);
    return static_cast<const char*>(xml.ParseFile(SequencesFileName(source), kSequenceXmlBufferCapacity));
}

const char* SequenceXmlReader::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (stricmp(element.name, "sequence") == 0)
    {
        if (inSequence)
        {
            delete pendingSequence;
            return kMisplacedSequenceErrorText;
        }

        pendingSequence = new SequenceRecord;
        inSequence = 1;

        unsigned int index = 0;
        while (index < element.attributeCount)
        {
            bool consumed = false;
            if (stricmp(element.attributes[index].name, "name") == 0)
            {
                pendingSequence->title = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    return nullptr;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "wizard") == 0)
            {
                pendingSequence->wizard = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    return nullptr;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "script") == 0)
            {
                pendingSequence->filename = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    return nullptr;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "autorunallowed") == 0)
            {
                pendingSequence->enabled = stricmp(UnescapeXmlText(element.attributes[index].value).c_str(), "yes") == 0;
                if (++index >= element.attributeCount)
                {
                    return nullptr;
                }
                consumed = true;
            }
            if (!consumed)
            {
                ++index;
            }
        }
    }
    else if (stricmp(element.name, "prerequisite") == 0)
    {
        if (!inSequence)
        {
            return kPrerequisiteOutsideSequenceErrorText;
        }

        unsigned int index = 0;
        while (index < element.attributeCount)
        {
            bool consumed = false;
            if (stricmp(element.attributes[index].name, "sequencename") == 0)
            {
                stl::string& prerequisites = pendingSequence->description;
                if (!prerequisites.empty())
                {
                    prerequisites += kSemicolonToken;
                }
                pendingSequence->description += UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    return nullptr;
                }
                consumed = true;
            }
            if (!consumed)
            {
                ++index;
            }
        }
    }
    return nullptr;
}

const char* SequenceXmlReader::EndTag(unsigned int context, void* element)
{
    const XmlElement& tag = *static_cast<const XmlElement*>(element);
    if (_stricmp(tag.name, "sequence") != 0)
        return nullptr;

    sequences->push_back(*pendingSequence);
    delete pendingSequence;
    pendingSequence = nullptr;
    inSequence = 0;
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 254 of 269 trials agree. First difference: call #7: original calls 0070aa80, rebuilt calls 00000000). The game runs the original machine code for this function.
const char* SaveSequences(stl::deque<SequenceRecord>* sequences, int destination)
{
    const char* error = nullptr;
    FileHandle file(g_openFile(SequencesFileName(destination), kCreateForWriting, &error));
    if (error)
        return error;

    char buffer[kSequenceXmlBufferCapacity];
    SequencesXmlWriter writer(file.stream, buffer);
    stl::string rootTag(g_sequenceXmlRootTag);
    writer.Open(g_sequenceXmlRootTag, 1, true);
    if (writer.error)
        return writer.error;
    for (stl::deque<SequenceRecord>::iterator sequence = sequences->begin();
         sequence != sequences->end() && !writer.error; ++sequence)
    {
        stl::string sequenceTag(g_sequenceXmlSequenceTag);
        writer.Open(g_sequenceXmlSequenceTag, 2, false);
        writer.Text("\r\n");
        writer.Indent(3);
        writer.Attribute("name", sequence->title.c_str());
        writer.Text("\r\n");
        writer.Indent(3);
        writer.Attribute("wizard", sequence->wizard.c_str());
        writer.Text("\r\n");
        writer.Indent(3);
        writer.Attribute("script", sequence->filename.c_str());
        if (!sequence->enabled)
        {
            writer.Text("\r\n");
            writer.Indent(3);
            writer.Attribute("autorunallowed", "no");
        }
        writer.Text(">\r\n");
        if (writer.error)
            return writer.error;
    
        for (stl::string::size_type position = 0; position < sequence->description.size();)
        {
            if (writer.error)
                return writer.error;
            stl::string::size_type separator = sequence->description.find(';', position);
            if (separator == stl::string::npos)
                separator = sequence->description.size();
            stl::string prerequisiteTag(g_sequenceXmlPrerequisiteTag);
            writer.Open(g_sequenceXmlPrerequisiteTag, 3, false);
            writer.Text("\r\n");
            writer.Indent(4);
            if (writer.error)
                return writer.error;
            if (!writer.error)
            {
                {
                    stl::string prerequisite = sequence->description.substr(position, separator - position);
                    sprintf(writer.buffer, "%s", prerequisite.c_str());
                }
                {
                    stl::string escaped = EscapeXmlText(writer.buffer);
                    sprintf(writer.buffer, "%s=\"%s\"", "sequencename", escaped.c_str());
                }
                writer.Write(strlen(writer.buffer));
            }
            writer.Text("/>\r\n");
            if (writer.error)
                return writer.error;
            position = separator + 1;
        }
        writer.Close(g_sequenceXmlSequenceTag, 2);
    
    }
    writer.Close(g_sequenceXmlRootTag, 1);
    return writer.error;
}
