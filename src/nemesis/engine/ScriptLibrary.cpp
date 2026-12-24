#include "engine/ScriptLibrary.h"

#include "base/IntrusiveHashTable.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptStrings.h"
#include "game/NamedQuery.h"
#include "game/ScriptExecution.h"
#include "resource/File.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const unsigned int ScriptHashModulus = 0xffffffffu;
const int ScriptFileReadMode = 1;
const unsigned int ScriptParameterCommentCapacity = 512;

void InitializeHashedScriptName(HashedString& key, const char* name)
{
    CPtrPool* pool = GetMemoryPool();
    key.text = static_cast<char*>(pool->Allocate(StringLength(name) + 1));
    CopyString(key.text, name);
    key.hash = HashString(key.text, ScriptHashModulus);
}

stl::pair<unsigned int, ScriptLibraryEntry> MakeScriptLibraryValue(const ScriptTextEntry& entry)
{
    ScriptLibraryEntry stored;
    stored.name = entry.key.text;
    stored.compiledScript = entry.record.compiledScript;
    stored.hash = entry.record.checksum;
    return stl::make_pair(entry.key.hash, stored);
}

const unsigned short kDefaultMetadataState = 0x0101;
const unsigned short kNoMetadataIndex = 0xffff;
}

ScriptLibrary::ScriptLibrary()
{
}

ScriptLibrary::~ScriptLibrary()
{
    for (const auto& script : scripts)
    {
        GetMemoryPool()->Free(script.second.compiledScript);
    }
    metadata.clear();
    scripts.clear();
}

const char* ScriptLibrary::CompileScriptFile(const char* name, const char* filename, const char* options, int replace)
{
    bool exists;
    {
        HashedString key(name);
        exists = scripts.find(key.hash) != scripts.end();
    }
    if (!replace && exists)
        return nullptr;

    const char* error;
    CFile* volatile file = g_openFile(filename, ScriptFileReadMode, &error);
    if (error)
    {
        const char* openError = error;
        delete file;
        return openError;
    }

    unsigned int length = file->GetSize();
    char* text = static_cast<char*>(GetMemoryPool()->Allocate(length + 1));
    file->ReadAt(text, 0, length, nullptr);
    text[length] = '\0';
    delete file;

    const char* compileError = CompileScript(name, text, options, replace);
    if (text)
        GetMemoryPool()->Free(text);
    return compileError;
}

const char* ScriptLibrary::CompileScriptFileWithMetadata(
    const char* name, const char* filename, int force, ScriptMetadata* output)
{
    if (output && !force)
    {
        ScriptMetadata* cached = FindScriptMetadata(name);
        if (cached)
        {
            *output = *cached;
            return nullptr;
        }
    }

    const char* error;
    CFile* volatile file = g_openFile(filename, ScriptFileReadMode, &error);
    if (error)
    {
        const char* openError = error;
        delete file;
        return openError;
    }

    unsigned int length = file->GetSize();
    char* text = static_cast<char*>(GetMemoryPool()->Allocate(length + 1));
    file->ReadAt(text, 0, length, nullptr);
    text[length] = '\0';
    delete file;

    ScriptMetadata temporary;
    if (!output)
        output = &temporary;

    char scratch[ScriptParameterCommentCapacity];
    char parameters[ScriptParameterCommentCapacity];
    ExtractLeadingLineComment(text, scratch);

    ScriptMetadata* cached = nullptr;
    if (!force)
        cached = FindScriptMetadata(name);
    if (cached)
    {
        *output = *cached;
        error = nullptr;
    }
    else
    {
        ExtractLeadingLineComment(text, parameters);
        error = g_scriptCompilerDiagnostics->ParseParameterSignature(output, parameters)
            ? CompileScript(name, text, parameters, force)
            : nullptr;
    }

    if (text)
        GetMemoryPool()->Free(text);
    return error;
}

const char* ScriptLibrary::CompileScript(const char* name, const char* source, const char* options, int replace)
{
    auto existing = scripts.end();
    {
        HashedString key;
        InitializeHashedScriptName(key, name);
        existing = scripts.find(key.hash);
    }
    if (!replace && existing != scripts.end())
        return nullptr;

    unsigned int compiledSize = StringLength(source);
    ScriptBytecodeHeader* compiled = CompileScriptWithParameterString(source, options, &compiledSize);
    if (!compiled)
        return "\"Unknown error\"";

    const unsigned int checksum = HashBytes(
        reinterpret_cast<const unsigned char*>(compiled), compiled->codeSize, ScriptHashModulus);
    if (existing != scripts.end())
        GetMemoryPool()->Free(existing->second.compiledScript);

    {
        HashedString key;
        InitializeHashedScriptName(key, name);
        auto position = scripts.lower_bound(key.hash);
        if (position == scripts.end() || key.hash < position->first)
        {
            CompiledScriptData record;
            record.compiledScript = compiled;
            record.checksum = checksum;
            position = scripts.insert(position, MakeScriptLibraryValue(ScriptTextEntry(key, record)));
        }
        position->second.compiledScript = compiled;
        position->second.hash = checksum;
    }

    ScriptMetadata parsed;
    g_scriptCompilerDiagnostics->ParseParameterSignature(&parsed, options);
    metadata[stl::string(name)] = parsed;
    return nullptr;
}

ScriptMetadata::ScriptMetadata()
    : state(kDefaultMetadataState), selectedIndex(kNoMetadataIndex)
{
    for (auto& entry : entries)
        entry.state = kDefaultMetadataState;
}

ScriptMetadata* ScriptLibrary::FindScriptMetadata(const char* name)
{
    stl::string key(name);
    if (metadata.find(key) == metadata.end())
    {
        return nullptr;
    }
    return &metadata[key];
}

void* ScriptLibrary::FindScript(const char* name)
{
    HashedString key;
    InitializeHashedScriptName(key, name);
    auto entry = scripts.find(key.hash);
    return entry == scripts.end() ? nullptr : &*entry;
}

const char* ScriptLibrary::FindScriptName(const void* compiledScript)
{
    for (const auto& entry : scripts)
    {
        if (entry.second.compiledScript == compiledScript)
            return entry.second.name;
    }
    return nullptr;
}

const char* ExecuteNamedScript(ScriptLibrary* library, const char* name, ...)
{
    ScriptExecutionEntry* script = static_cast<ScriptExecutionEntry*>(library->FindScript(name));
    if (!script)
    {
        return g_iniKeyNotFoundError;
    }
    va_list arguments;
    va_start(arguments, name);
    const char* error = ExecuteScriptCommandWithArguments(script->bytecode, arguments);
    va_end(arguments);
    return error;
}

AllocatedScriptObjectOwner::~AllocatedScriptObjectOwner()
{
    if (!allocation)
    {
        return;
    }
    if (allocation->object)
    {
        delete allocation->object;
        allocation->object = nullptr;
    }
    delete allocation;
}

__declspec(noinline) ScriptTextEntry::ScriptTextEntry(
    const HashedString& source, const CompiledScriptData& metadata)
    : key(source), record(metadata)
{
}
