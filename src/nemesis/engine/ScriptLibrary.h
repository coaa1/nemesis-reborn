#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptMethodKey.h"
#include "engine/ScriptStrings.h"
#include "resource/Persistent.h"

struct AllocatedScriptObjectRecord;
class CVXPersistent;
struct CompiledScriptData;
class HashedString;
struct ScriptBytecodeHeader;
class ScriptInterpreter;
class ScriptLibrary;
struct ScriptLibraryEntry;
struct ScriptLookupPayload;
class ScriptMetadata;
struct ScriptMetadataEntry;

#pragma pack(push, 2)
// 186-word payload copied into a script lookup key.
struct ScriptLookupPayload
{

    unsigned int words[186];
};

// Owned twelve-byte string followed by a 744-byte lookup payload.
class ScriptLookupKey
{
public:
    bool operator<(const ScriptLookupKey& other) const
    {
        return CompareScriptMethodKeys(this, &other);
    }
    ScriptLookupKey(stl::string sourceName, ScriptLookupPayload payload)
        : sourceName(sourceName), payload(payload)
    {
    }

    stl::string sourceName;
    ScriptLookupPayload payload;
};

// A compiled script with its name, bytecode, and persistence hash.
struct ScriptLibraryEntry
{

    const char* name;
    void* compiledScript;
    int hash;
};

// A metadata entry with a two-byte state and a forty-four-byte payload.
struct ScriptMetadataEntry
{

    unsigned short state;
    unsigned int typeDetail;
    char name[40];
};

// Cached script metadata containing an eight-byte header and sixteen forty-six-byte entries.
class ScriptMetadata
{
public:
    ScriptMetadata();

    unsigned short state;
    unsigned short selectedIndex;
    int returnIsOut;
    ScriptMetadataEntry entries[16];
};

// Owns a hash-keyed compiled-script tree and string-keyed script metadata cache.
class ScriptLibrary
{
public:
    ScriptLibrary();
    ~ScriptLibrary();
    const char* CompileScriptFile(const char* name, const char* filename, const char* options, int replace);
    const char* CompileScriptFileWithMetadata(const char* name, const char* filename, int force, ScriptMetadata* output);
    const char* CompileScript(const char* name, const char* source, const char* options, int replace);
    ScriptMetadata* FindScriptMetadata(const char* name);
    void* FindScript(const char* name);
    const char* FindScriptName(const void* compiledScript);

    stl::map<unsigned int, ScriptLibraryEntry> scripts;
    stl::map<stl::string, ScriptMetadata> metadata;
};

// An allocated record containing an owned polymorphic object.
struct AllocatedScriptObjectRecord
{

    const char* scriptId;
    CVXPersistent* object;
};

// Owns an allocated record and its object.
struct AllocatedScriptObjectOwner
{
    ~AllocatedScriptObjectOwner();

    AllocatedScriptObjectRecord* allocation;
};

// A bytecode checksum paired with its compiled allocation.
struct CompiledScriptData
{

    unsigned int checksum;
    void* compiledScript;
};

// An owned hashed name paired with compiled script data.
struct ScriptTextEntry
{
    ScriptTextEntry(const HashedString& source, const CompiledScriptData& metadata);

    HashedString key;
    CompiledScriptData record;
};

// A named script lookup result containing its bytecode header.
struct ScriptExecutionEntry
{

    unsigned int key;
    const char* name;
    ScriptBytecodeHeader* bytecode;
};

// Compiled script name, bytecode, and persistence hash.
struct ScriptLibraryRecord
{

    const char* name;
    ScriptBytecodeHeader* compiledScript;
    int hash;
};

// Associates a script interpreter with its persistence name.
struct ScriptBinding
{
    ScriptBinding(const char* bindingName, ScriptInterpreter* interpreter) : object(interpreter), name(bindingName)
    {
    }

    ScriptInterpreter* object;
    stl::string name;
};
#pragma pack(pop)

const char* ExecuteNamedScript(ScriptLibrary* library, const char* name, ...);
