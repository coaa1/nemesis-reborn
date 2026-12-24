#include "game/ScriptEnvironment.h"

#include "base/TextLexer.h"
#include "engine/Environment.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/ScriptAI.h"
#include "game/Settlement.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "world/MapFileCodec.h"

#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const int kExportFileOpenFlags = 0x0e;

// A file that is opened for writing and closed when it goes out of scope.
class OutputFile
{
public:
    explicit OutputFile(const char* filename) : error(0)
    {
        file = g_openFile(filename, kExportFileOpenFlags, &error);
    }

    ~OutputFile()
    {
        delete file;
    }

    void Write(const stl::string& text)
    {
        file->Write(text.c_str(), text.size(), 0);
    }

private:
    CFile* file;
    const char* error;
};

// Relative keys lie below the context of the running script.
stl::string ResolveEnvironmentKey(const char* key)
{
    const char* prefix = g_scriptVM ? reinterpret_cast<const char*>(g_scriptVM->context) : 0;
    if (!prefix || *key == '/')
        prefix = kEmptyTextLiteral;
    stl::string path(prefix);
    path += key;
    return stl::string(path);
}

void WriteEnvironmentString(const char* key, const char* value)
{
    g_environment->entries[ResolveEnvironmentKey(key)] = value;
}

enum
{
    DecimalRadix = 10,
    InvalidObjectHandle = 0xffff
};

stl::string MakeEnvironmentKey(const char* key, bool constructEmptyPrefix = false)
{
    if (!g_scriptVM && !constructEmptyPrefix)
    {
        stl::string fullKey;
        fullKey += key;
        return stl::string(fullKey);
    }

    const char* prefix = g_scriptVM ? reinterpret_cast<const char*>(g_scriptVM->context) : 0;
    if (*key == '/' || !prefix)
        prefix = "";

    stl::string fullKey(prefix);
    fullKey += key;
    return stl::string(fullKey);
}

const unsigned short kScriptStringValueType = 0x0b;
const int kEnvironmentStringKeyCapacity = 256;

void FormatBuildingEnvironmentKey(char* path, const CVXBuilding* building, const char* key)
{
    const CVXSettlement* settlement = static_cast<const CVXSettlement*>(ResolveHandle(building->settlementId));
    sprintf(path, "/%s/Settlement%d/Bld%d/%s", g_game->name.c_str(), settlement->settlementNumber,
        building->Handle, key);
}

const int kMaximumEnvironmentObjectHandle = 65535;
const unsigned int kEnvironmentIntOrObjectKeyCapacity = 256;
const unsigned int kScriptHandleBitCount = 16;

unsigned short FormatBuildingKeyReturningHandle(char* path, CVXBuilding* building, const char* key)
{
    unsigned short buildingHandle = building->Handle;
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    sprintf(path, "/%s/Settlement%d/Bld%d/%s",
        g_game->name.c_str(), settlement->settlementNumber, static_cast<unsigned int>(buildingHandle), key);
    return buildingHandle;
}

CHandleObject* ResolveEnvironmentObject(const stl::string& value)
{
    int handle;
    if (sscanf(value.c_str(), "$$%d$$", &handle) != 1 ||
        handle < 0 || handle > kMaximumEnvironmentObjectHandle)
        return 0;
    return static_cast<CHandleObject*>(ResolveHandle(static_cast<unsigned short>(handle)));
}

const int kLargestObjectHandle = 65535;

union EnvironmentObjectValue
{
    ScriptObjectReference reference;
    int handle;
};

void SetAbsoluteEnvironmentString(CVXEnvironment* environment, const char* path, const char* value)
{
    if (!g_scriptVM)
    {
        stl::string key = stl::string(kEmptyTextLiteral).append(path);
        stl::map<stl::string, stl::string>::iterator entry = environment->entries.lower_bound(key);
        if (entry == environment->entries.end() || key < entry->first)
        {
            stl::string emptyValue;
            stl::map<stl::string, stl::string>::value_type newEntry(key, emptyValue);
            entry = environment->entries.insert(entry, newEntry);
        }
        entry->second.assign(value);
        return;
    }

    const char* prefix = reinterpret_cast<const char*>(g_scriptVM->context);
    if (path[0] == '/' || !prefix)
    {
        prefix = kEmptyTextLiteral;
    }
    stl::string key = stl::string(prefix).append(path);
    environment->entries[key].assign(value);
}

enum
{
    kEnvironmentPathBufferCapacity = 256,
    kObjectHandleTextCapacity = 64,
    kInvalidObjectHandleValue = 0xffff,
    kMaximumObjectHandle = 0xffff
};

stl::string CopyAbsoluteEnvironmentPath(const char* path)
{
    stl::string joined("");
    joined += path;
    return stl::string(joined);
}

void WriteAbsoluteEnvironmentEntry(CVXEnvironment& environment, const char* path, const char* value)
{
    stl::string fullPath = CopyAbsoluteEnvironmentPath(path);
    if (g_scriptVM)
    {
        environment.entries[fullPath].assign(value, value + strlen(value));
        return;
    }

    auto position = environment.entries.lower_bound(fullPath);
    if (position == environment.entries.end() || fullPath < position->first)
    {
        position = environment.entries.insert(position, stl::make_pair(fullPath, stl::string()));
    }
    position->second.assign(value, value + strlen(value));
}

enum
{
    kEnvironmentPathCapacity = 256,
    kDecimalValueCapacity = 128,
    kDecimalRadix = 10
};

stl::string BuildEnvironmentKey(const char* key)
{
    const char* prefix = "";
    if (g_scriptVM)
    {
        prefix = reinterpret_cast<const char*>(g_scriptVM->context);
        if (*key == '/' || !prefix)
        {
            prefix = "";
        }
    }
    stl::string path(prefix);
    path.append(key);
    return stl::string(path);
}

enum
{
    kIntegerTextCapacity = 128
};

// Relative keys belong to the directory of the running script; keys that start with a slash are absolute.
stl::string ResolveScriptDirectoryEnvironmentKey(const char* key)
{
    const char* scriptDirectory = g_scriptVM ? reinterpret_cast<const char*>(g_scriptVM->context) : 0;
    stl::string resolvedKey(key[0] == '/' || !scriptDirectory ? kEmptyTextLiteral : scriptDirectory);
    resolvedKey += key;
    return stl::string(resolvedKey);
}

void StoreEnvironmentValue(CVXEnvironment* environment, const char* key, const char* value)
{
    environment->entries[ResolveScriptDirectoryEnvironmentKey(key)] = value;
}

void PushScriptString(ScriptStack& stack, const stl::string& text)
{
    stack.Push(CreateScriptString(text.c_str()));
    stack.PushCleanupRecord(kScriptStringValueType);
}

const unsigned short kInvalidObjectHandle = 0xffff;
const int kEnvironmentObjectOrStringPathCapacity = 256;
const int kObjectTextCapacity = 64;

stl::string MakeAbsoluteEnvironmentPath(const char* path)
{
    const char* prefix = kEmptyTextLiteral;
    if (g_scriptVM)
    {
        prefix = reinterpret_cast<const char*>(g_scriptVM->context);
        if (path[0] == '/' || !prefix)
        {
            prefix = kEmptyTextLiteral;
        }
    }
    stl::string temporary(prefix);
    temporary += path;
    return stl::string(temporary);
}

enum
{
    ScriptStringValueType = 0x0b,
    EnvironmentPathCapacity = 256,
    IntegerTextCapacity = 128,
    MaximumObjectHandle = 0xffff
};

const unsigned short kNullObjectHandle = 0xffff;
const unsigned int kUnsignedEnvironmentPathCapacity = 256;
const unsigned int kUnsignedObjectHandleTextCapacity = 64;

stl::string BuildAbsoluteOrScopedEnvironmentKey(const char* path)
{
    if (!g_scriptVM)
    {
        stl::string absolutePath(kEmptyTextLiteral, strlen(kEmptyTextLiteral));
        absolutePath += path;
        return stl::string(absolutePath);
    }

    const char* prefix = reinterpret_cast<const char*>(g_scriptVM->context);
    if (path[0] == '/' || !prefix)
        prefix = kEmptyTextLiteral;
    stl::string scopedPath(prefix);
    scopedPath += path;
    return stl::string(scopedPath);
}

const unsigned int kNoMoreTokens = 0xffffffff;

const char* GetScriptEnvironmentPrefix()
{
    return g_scriptVM ? reinterpret_cast<const char*>(g_scriptVM->context) : "";
}

void SetUpgradeValue(const char* pathFormat, int ownerNumber, const stl::string& key, const char* value)
{
    char path[kEnvironmentPathCapacity];
    sprintf(path, pathFormat, g_game->name.c_str(), ownerNumber, key.c_str());
    CVXEnvironment* environment = g_environment;
    environment->entries[ResolveEnvironmentPath(path, GetScriptEnvironmentPrefix())] = value;
}

enum
{
    EnvironmentLatentParameter = 4,
    ScriptVoidReturnType = 0
};

void RegisterEnvironmentBinding(ScriptBindingRegistry* registry, int (*callback)(ScriptStack&),
    const char* name, const char* signature)
{
    registry->RegisterFunctionFromSignature(reinterpret_cast<unsigned int>(callback), name,
        reinterpret_cast<const unsigned char*>(signature));
}

void RegisterLatentEnvironmentBinding(ScriptBindingRegistry* registry, int (*callback)(ScriptStack&),
    const char* name, const char* signature)
{
    registry->RegisterLatentFunctionFromSignature(reinterpret_cast<unsigned int>(callback), name,
        EnvironmentLatentParameter, reinterpret_cast<const unsigned char*>(signature));
}
}

int Script_EnvWriteString(ScriptStack& stack)
{
    ScriptString* value = stack.PopString();
    ScriptString* key = stack.PopString();
    WriteEnvironmentString(key->text, value->text);
    ReleaseScriptString(value);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteInt(ScriptStack& stack)
{
    int value = stack.Pop<int>();
    ScriptString* key = stack.PopString();
    CVXEnvironment* environment = g_environment;
    char number[128];
    _ltoa(value, static_cast<char*>(number), DecimalRadix);
    environment->entries[MakeEnvironmentKey(key->text)] = number;
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteObj(ScriptStack& stack)
{
    CHandleObject* object = stack.PopObject<CHandleObject>();
    ScriptString* key = stack.PopString();
    CVXEnvironment* environment = g_environment;
    unsigned short handle = object ? object->Handle : InvalidObjectHandle;
    char encoded[64];
    sprintf(encoded, "$$%d$$", static_cast<unsigned int>(handle));
    environment->entries[MakeEnvironmentKey(key->text, true)] = encoded;
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadString(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    stl::string value = g_environment->GetString(key->text);
    stack.Push(CreateScriptString(value.c_str()));
    stack.PushCleanupRecord(kScriptStringValueType);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadInt(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    int number;
    {
        stl::string value = g_environment->GetString(key->text);
        number = static_cast<int>(atol(value.c_str()));
    }
    stack.Push(number);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadObj(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    CHandleObject* object;
    {
        stl::string value = g_environment->GetString(key->text);
        object = ResolveEnvironmentObject(value);
    }
    if (object)
        stack.PushHandle(object->Handle);
    else
        stack.PushNullObject();
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvExport(ScriptStack& stack)
{
    ScriptString* filename = stack.PopString();
    stl::string entries = FormatEnvironmentEntries(kEmptyTextLiteral, false);
    {
        OutputFile file(filename->text);
        file.Write(entries);
    }
    ReleaseScriptString(filename);
    return 0;
}

int Script_EnvReadInt_2(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("Parameter #Building in function 'EnvReadInt' is uninitialized or invalid object.");
        return 0;
    }
    char path[kEnvironmentIntOrObjectKeyCapacity];
    FormatBuildingKeyReturningHandle(path, building, key->text);
    int number;
    {
        stl::string value = g_environment->GetString(path);
        number = static_cast<int>(atol(value.c_str()));
    }
    stack.Push(number);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadString_2(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("Parameter #Building in function 'EnvReadStr' is uninitialized or invalid object.");
        return 0;
    }

    char path[kEnvironmentStringKeyCapacity];
    FormatBuildingEnvironmentKey(path, building, key->text);
    stl::string value = g_environment->GetString(path);
    stack.Push(CreateScriptString(value.c_str()));
    stack.PushCleanupRecord(kScriptStringValueType);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadObj_2(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    ScriptObjectReference buildingReference = stack.Pop<ScriptObjectReference>();
    // Preserve the reference for the scan's initial value.
    stack.Push(buildingReference);
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("Parameter #Building in function 'EnvReadObj' is uninitialized or invalid object.");
        return 0;
    }
    char path[kEnvironmentIntOrObjectKeyCapacity];
    unsigned short buildingHandle = FormatBuildingKeyReturningHandle(path, building, key->text);
    CHandleObject* object;
    {
        stl::string value = g_environment->GetString(path);
        int handle = static_cast<int>(
            (buildingReference.offset << kScriptHandleBitCount) | buildingHandle);
        object = 0;
        if (sscanf(value.c_str(), "$$%d$$", &handle) == 1 &&
            handle >= 0 && handle <= kMaximumEnvironmentObjectHandle)
        {
            object = static_cast<CHandleObject*>(ResolveHandle(static_cast<unsigned short>(handle)));
        }
    }
    if (object)
        stack.PushHandle(object->Handle);
    else
        stack.PushNullObject();
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteString_2(ScriptStack& stack)
{
    ScriptString* value = stack.PopString();
    ScriptString* key = stack.PopString();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("Parameter #Building in function 'EnvWriteStr' is uninitialized or invalid object.");
        return 0;
    }

    unsigned short buildingHandle = building->Handle;
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    char path[256];
    sprintf(path, "/%s/Settlement%d/Bld%d/%s", g_game->name.c_str(),
        settlement->settlementNumber, static_cast<unsigned int>(buildingHandle), key->text);
    SetAbsoluteEnvironmentString(g_environment, path, value->text);
    ReleaseScriptString(value);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteInt_2(ScriptStack& stack)
{
    int value = stack.Pop<int>();
    ScriptString* key = stack.PopString();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("Parameter #Building in function 'EnvWriteInt' is uninitialized or invalid object.");
        return 0;
    }

    unsigned short buildingHandle = building->Handle;
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    char path[256];
    sprintf(path, "/%s/Settlement%d/Bld%d/%s", g_game->name.c_str(),
        settlement->settlementNumber, static_cast<unsigned int>(buildingHandle), key->text);
    CVXEnvironment* environment = g_environment;
    char decimal[128];
    _ltoa(value, decimal, 10);
    SetAbsoluteEnvironmentString(environment, path, decimal);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteObj_2(ScriptStack& stack)
{
    CHandleObject* object = stack.PopObject<CHandleObject>();
    ScriptString* key = stack.PopString();
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("Parameter #Building in function 'EnvWriteObj' is uninitialized or invalid object.");
        return 0;
    }

    unsigned short buildingHandle = building->Handle;
    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    char path[kEnvironmentPathBufferCapacity];
    sprintf(path, "/%s/Settlement%d/Bld%d/%s",
        g_game->name.c_str(), settlement->settlementNumber, buildingHandle, key->text);

    CVXEnvironment* environment = g_environment;
    unsigned short objectHandle = object ? object->Handle : kInvalidObjectHandleValue;
    char value[kObjectHandleTextCapacity];
    sprintf(value, "$$%d$$", objectHandle);
    WriteAbsoluteEnvironmentEntry(*environment, path, value);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadInt_3(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    int value = 0;
    if (!settlement)
    {
        ReportScriptError("Parameter #Settlement in function 'EnvReadStr' is uninitialized or invalid object.");
    }
    else
    {
        char path[256];
        sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key->text);
        stl::string storedValue = g_environment->GetString(path);
        value = atol(storedValue.c_str());
    }

    stack.Push(value);
    ReleaseScriptString(key);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 88 of 101 trials agree. First difference: call #2: original calls 0070aa80, rebuilt calls 005f6f00). The game runs the original machine code for this function.
int Script_EnvReadString_3(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    stl::string value;
    if (settlement)
    {
        char path[kEnvironmentPathCapacity];
        sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key->text);
        value.insert(0, g_environment->GetString(path));
    }
    else
    {
        ReportScriptError("Parameter #Settlement in function 'EnvReadStr' is uninitialized or invalid object.");
    }
    stack.Push(CreateScriptString(value.c_str()));
    stack.PushCleanupRecord(kScriptStringValueType);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadObj_3(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    EnvironmentObjectValue value;
    value.reference = stack.Pop<ScriptObjectReference>();
    stack.Push(value.reference);
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #Settlement in function 'EnvReadObj' is uninitialized or invalid object.");
        return 0;
    }

    char path[256];
    sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key->text);
    CHandleObject* object = 0;
    {
        stl::string storedValue = g_environment->GetString(path);
        int matched = sscanf(storedValue.c_str(), "$$%d$$", &value.handle);
        if (matched == 1 && value.handle >= 0 && value.handle <= kLargestObjectHandle)
        {
            object = static_cast<CHandleObject*>(ResolveHandle(static_cast<unsigned short>(value.handle)));
        }
    }

    value.reference.handle = object ? object->Handle : 0xffff;
    value.reference.offset = 0;
    stack.Push(value.reference);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteString_3(ScriptStack& stack)
{
    ScriptString* value = stack.PopString();
    ScriptString* key = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #Settlement in function 'EnvWriteStr' is uninitialized or invalid object.");
        return 0;
    }

    char path[kEnvironmentPathCapacity];
    sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key->text);
    StoreEnvironmentValue(g_environment, path, value->text);
    ReleaseScriptString(value);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteInt_3(ScriptStack& stack)
{
    int value = stack.Pop<int>();
    ScriptString* key = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #Settlement in function 'EnvWriteInt' is uninitialized or invalid object.");
        return 0;
    }

    char path[kEnvironmentPathCapacity];
    sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key->text);
    CVXEnvironment* environment = g_environment;
    char number[kIntegerTextCapacity];
    _ltoa(value, number, 10);
    StoreEnvironmentValue(environment, path, number);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteObj_3(ScriptStack& stack)
{
    CHandleObject* object = stack.PopObject<CHandleObject>();
    ScriptString* key = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError("Parameter #Settlement in function 'EnvWriteObj' is uninitialized or invalid object.");
        return 0;
    }

    char path[kEnvironmentObjectOrStringPathCapacity];
    sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key->text);
    CVXEnvironment* environment = g_environment;
    unsigned short handle = object ? object->Handle : kInvalidObjectHandle;
    char value[kObjectTextCapacity];
    sprintf(value, "$$%d$$", static_cast<unsigned int>(handle));
    environment->entries[path] = value;
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadInt_4(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    int player = stack.Pop<int>();
    char path[EnvironmentPathCapacity];
    sprintf(path, "/%s/Player%d/%s", g_game->name.data(), player, key->text);
    int number;
    {
        stl::string value = g_environment->GetString(path);
        number = static_cast<int>(atol(value.data()));
    }
    stack.Push(number);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadString_4(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    int player = stack.Pop<int>();
    char path[kEnvironmentPathCapacity];
    sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(), player, key->text);
    stl::string value = g_environment->GetString(path);
    PushScriptString(stack, value);
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvReadObj_4(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    int player = stack.Pop<int>();
    char path[EnvironmentPathCapacity];
    sprintf(path, "/%s/Player%d/%s", g_game->name.data(), player, key->text);
    CHandleObject* object = 0;
    {
        stl::string value = g_environment->GetString(path);
        int objectId;
        if (sscanf(value.data(), "$$%d$$", &objectId) == 1 &&
            objectId >= 0 && objectId <= MaximumObjectHandle)
        {
            object = static_cast<CHandleObject*>(ResolveHandle(static_cast<unsigned short>(objectId)));
        }
    }

    if (object)
        stack.PushHandle(object->Handle);
    else
        stack.PushNullObject();
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteString_4(ScriptStack& stack)
{
    ScriptString* value = stack.PopString();
    ScriptString* key = stack.PopString();
    int player = stack.Pop<int>();
    char path[kEnvironmentObjectOrStringPathCapacity];
    sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(), player, key->text);
    CVXEnvironment* environment = g_environment;
    {
        stl::string fullPath = MakeAbsoluteEnvironmentPath(path);
        if (g_scriptVM)
        {
            environment->entries[fullPath] = value->text;
        }
        else
        {
            stl::map<stl::string, stl::string>::iterator position = environment->entries.lower_bound(fullPath);
            if (position == environment->entries.end() || fullPath < position->first)
            {
                position = environment->entries.insert(position, stl::make_pair(fullPath, stl::string()));
            }
            position->second = value->text;
        }
    }
    ReleaseScriptString(value);
    ReleaseScriptString(key);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 236 of 240 trials agree. First difference: original: return ; rebuilt: fault access to 0x85000000 (after 2 calls)). The game runs the original machine code for this function.
int Script_EnvWriteInt_4(ScriptStack& stack)
{
    const int value = stack.Pop<int>();
    ScriptString* key = stack.PopString();
    const int player = stack.Pop<int>();
    char path[kEnvironmentPathCapacity];
    char number[kDecimalValueCapacity];
    sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(), player, key->text);
    CVXEnvironment* environment = g_environment;
    _ltoa(value, number, kDecimalRadix);
    {
        const stl::string environmentKey = BuildEnvironmentKey(path);
        environment->entries[environmentKey] = number;
    }
    ReleaseScriptString(key);
    return 0;
}

int Script_EnvWriteObj_4(ScriptStack& stack)
{
    CHandleObject* object = stack.PopObject<CHandleObject>();
    ScriptString* key = stack.PopString();
    const int player = stack.Pop<int>();

    char path[kUnsignedEnvironmentPathCapacity];
    sprintf(path, "/%s/Player%d/%s", g_game->name.c_str(), player, key->text);
    CVXEnvironment* environment = g_environment;
    const unsigned short handle = object ? object->Handle : kNullObjectHandle;

    char value[kUnsignedObjectHandleTextCapacity];
    sprintf(value, "$$%d$$", static_cast<unsigned int>(handle));
    environment->entries[BuildAbsoluteOrScopedEnvironmentKey(path)] = value;
    ReleaseScriptString(key);
    return 0;
}

int Script_RegisterSettlementUpgrade(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        ReportScriptError(
            "Parameter #Settlement in function 'RegisterSettlementUpgrade' is uninitialized or invalid object.");
        return 0;
    }

    CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName->text);
    if (!command)
    {
        ReportScriptError("No such upgrade %s", commandName->text);
        ReleaseScriptString(commandName);
        return 0;
    }

    stl::string data(command->requirements.begin(), command->requirements.end());
    unsigned int position = 0;
    do
    {
        stl::string kind = ReadNextDelimitedToken(&data, &position);
        stl::string key = ReadNextDelimitedToken(&data, &position);
        stl::string value = ReadNextDelimitedToken(&data, &position);

        if (kind == "NamePlr")
        {
            ReportScriptError("%s is not settlement upgrade", commandName->text);
            ReleaseScriptString(commandName);
            return 0;
        }

        if (kind == "NameSet")
        {
            char path[kEnvironmentPathCapacity];
            sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key.c_str());
            CVXEnvironment* environment = g_environment;
            stl::string environmentKey = ResolveEnvironmentPath(
                path, g_scriptVM ? reinterpret_cast<const char*>(g_scriptVM->context) : kEmptyTextLiteral);
            environment->entries[environmentKey] = "researched";
        }

        if (kind == "SetsSet")
        {
            char path[kEnvironmentPathCapacity];
            sprintf(path, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, key.c_str());
            const char* text = value.c_str();
            CVXEnvironment* environment = g_environment;
            if (!g_scriptVM)
            {
                const stl::string environmentKey = ResolveEnvironmentPath(path, kEmptyTextLiteral);
                environment->entries[environmentKey].assign(text, text + strlen(text));
            }
            else
            {
                const stl::string environmentKey = ResolveEnvironmentPath(
                    path, reinterpret_cast<const char*>(g_scriptVM->context));
                environment->entries[environmentKey] = text;
            }
        }
    }
    while (position != static_cast<unsigned int>(-1));

    ReleaseScriptString(commandName);
    return 0;
}

int Script_RegisterPlayerUpgrade(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    int player = stack.Pop<int>();

    CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName->text);
    if (!command)
    {
        ReportScriptError("No such upgrade %s", commandName->text);
        ReleaseScriptString(commandName);
        return 0;
    }

    if (command->actionName != "research")
    {
        ReportScriptError("%s is not upgrade command", commandName->text);
        ReleaseScriptString(commandName);
        return 0;
    }

    stl::string requirements(command->requirements);
    unsigned int position = 0;
    do
    {
        const stl::string operation = ReadNextDelimitedToken(&requirements, &position);
        const stl::string key = ReadNextDelimitedToken(&requirements, &position);
        const stl::string value = ReadNextDelimitedToken(&requirements, &position);

        if (operation == "NameSet")
        {
            ReportScriptError("%s is not player upgrade", commandName->text);
            ReleaseScriptString(commandName);
            return 0;
        }

        if (operation == "NamePlr")
        {
            SetUpgradeValue("/%s/Player%d/%s", player, key, "researched");
        }

        if (operation == "SetsPlr")
        {
            SetUpgradeValue("/%s/Player%d/%s", player, key, value.c_str());
        }
    } while (position != kNoMoreTokens);

    ReleaseScriptString(commandName);
    return 0;
}

int Script_ClearEnv(ScriptStack&)
{
    g_environment->entries.clear();
    return 0;
}

int RegisterEnvironmentScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterEnvironmentBinding(registry, Script_EnvWriteString, "EnvWriteString",
        "void, str key, str val");
    RegisterEnvironmentBinding(registry, Script_EnvWriteInt, "EnvWriteInt",
        "void, str key, int val");
    RegisterEnvironmentBinding(registry, Script_EnvReadString, "EnvReadString",
        "str,  str key");
    RegisterEnvironmentBinding(registry, Script_EnvReadInt, "EnvReadInt",
        "int,  str key");
    RegisterEnvironmentBinding(registry, Script_EnvWriteObj, "EnvWriteObj",
        "void, str key, Obj o");
    RegisterEnvironmentBinding(registry, Script_EnvReadObj, "EnvReadObj",
        "Obj,  str key");
    RegisterEnvironmentBinding(registry, Script_EnvWriteString_3, "EnvWriteString",
        "void, Settlement set, str key, str val");
    RegisterEnvironmentBinding(registry, Script_EnvWriteInt_3, "EnvWriteInt",
        "void, Settlement set, str key, int val");
    RegisterEnvironmentBinding(registry, Script_EnvReadString_3, "EnvReadString",
        "str,  Settlement set, str key");
    RegisterEnvironmentBinding(registry, Script_EnvReadInt_3, "EnvReadInt",
        "int,  Settlement set, str key");
    RegisterEnvironmentBinding(registry, Script_EnvWriteObj_3, "EnvWriteObj",
        "void, Settlement set, str key, Obj o");
    RegisterEnvironmentBinding(registry, Script_EnvReadObj_3, "EnvReadObj",
        "Obj,  Settlement set, str key");
    RegisterEnvironmentBinding(registry, Script_EnvWriteString_2, "EnvWriteString",
        "void, Building bld, str key, str val");
    RegisterEnvironmentBinding(registry, Script_EnvWriteInt_2, "EnvWriteInt",
        "void, Building bld, str key, int val");
    RegisterEnvironmentBinding(registry, Script_EnvReadString_2, "EnvReadString",
        "str,  Building bld, str key");
    RegisterEnvironmentBinding(registry, Script_EnvReadInt_2, "EnvReadInt",
        "int,  Building bld, str key");
    RegisterEnvironmentBinding(registry, Script_EnvWriteObj_2, "EnvWriteObj",
        "void, Building bld, str key, Obj o");
    RegisterEnvironmentBinding(registry, Script_EnvReadObj_2, "EnvReadObj",
        "Obj,  Building bld, str key");
    RegisterEnvironmentBinding(registry, Script_EnvWriteString_4, "EnvWriteString",
        "void, int plr, str key, str val");
    RegisterEnvironmentBinding(registry, Script_EnvWriteInt_4, "EnvWriteInt",
        "void, int plr, str key, int val");
    RegisterEnvironmentBinding(registry, Script_EnvReadString_4, "EnvReadString",
        "str,  int plr, str key");
    RegisterEnvironmentBinding(registry, Script_EnvReadInt_4, "EnvReadInt",
        "int,  int plr, str key");
    RegisterEnvironmentBinding(registry, Script_EnvWriteObj_4, "EnvWriteObj",
        "void, int plr, str key, Obj o");
    RegisterEnvironmentBinding(registry, Script_EnvReadObj_4, "EnvReadObj",
        "Obj,  int plr, str key");
    RegisterLatentEnvironmentBinding(registry, Script_ShowEnvironment, "EnvList",
        "void, str key");
    RegisterLatentEnvironmentBinding(registry, Script_ShowSettlementEnvironment, "EnvList",
        "void, Settlement set, str key");
    RegisterLatentEnvironmentBinding(registry, Script_SearchEnvironment, "EnvFind",
        "void, str key");
    RegisterEnvironmentBinding(registry, Script_EnvExport, "EnvExport", "void, str filename");
    RegisterScriptFunction(registry, reinterpret_cast<unsigned int>(Script_ClearEnv), "_ClearEnv", ScriptVoidReturnType, 0);
    RegisterEnvironmentBinding(registry, Script_RegisterSettlementUpgrade, "RegisterSettlementUpgrade",
        "void, Settlement set, str name_of_command_from_commands_xml");
    RegisterEnvironmentBinding(registry, Script_RegisterPlayerUpgrade, "RegisterPlayerUpgrade",
        "void, int player, str name_of_command_from_commands_xml");
    return 0;
}
