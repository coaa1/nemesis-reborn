#include "engine/Environment.h"

#include "engine/ScriptInterpreter.h"
#include "game/ScriptEnvironment.h"
#include "platform/Diagnostics.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"

#include "stl/memory.h"
#include "stl/string.h"

namespace
{
constexpr int kSavingEnvironment = 0;
constexpr int kLoadingEnvironment = 1;
constexpr int kDecimalRadix = 10;
constexpr unsigned int kIntegerTextBufferSize = 128;

stl::string ResolveEnvironmentKey(const char* key)
{
    const char* prefix = "";
    if (g_scriptVM && *key != '/' && g_scriptVM->context)
    {
        prefix = reinterpret_cast<const char*>(g_scriptVM->context);
    }
    stl::string resolvedKey(prefix);
    resolvedKey += key;
    return stl::string(resolvedKey);
}

void PersistEnvironmentEntry(CVXPersistStream* stream, stl::string& key, stl::string& value)
{
    {
        XmlTagScope keyScope(stream, "key");
        PersistString(&key, stream, "env-item");
    }
    {
        XmlTagScope valueScope(stream, "value");
        PersistString(&value, stream, "env-item");
    }
}
}

const char* CVXEnvironment::GetClassName()
{
    return g_cvxEnvironmentClassName;
}

void* CVXEnvironment::CastTo(const char* className)
{
    if (className == g_cvxEnvironmentClassName)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

CVXEnvironment::CVXEnvironment() : entries(stl::less<stl::string>())
{
}

stl::string ResolveEnvironmentPath(const char* path, const char* prefix)
{
    if (*path == '/' || prefix == 0)
    {
        prefix = kEmptyTextLiteral;
    }

    stl::string resolved(prefix);
    resolved += path;
    return stl::string(resolved);
}

stl::string CVXEnvironment::ResolveStringPath(stl::string path, const char* prefix)
{
    if (path[0] == '/' || !prefix)
    {
        prefix = kEmptyTextLiteral;
    }
    stl::string resolved(prefix);
    resolved += path;
    return stl::string(resolved);
}

void CVXEnvironment::SetString(stl::string key, stl::string value)
{
    const char* prefix = g_scriptVM ? reinterpret_cast<const char*>(g_scriptVM->context) : kEmptyTextLiteral;
    entries[ResolveStringPath(key, prefix)] = value;
}

void CVXEnvironment::SetInt(stl::string key, int value)
{
    char number[128];
    _ltoa(value, number, 10);
    SetString(key, stl::string(number));
}

stl::string CVXEnvironment::GetString(stl::string key)
{
    stl::string value(kEmptyTextLiteral);
    const char* prefix = g_scriptVM ? reinterpret_cast<const char*>(g_scriptVM->context) : kEmptyTextLiteral;
    key = ResolveStringPath(key, prefix);
    if (entries.find(key) != entries.end())
    {
        value = entries[key];
    }
    return stl::string(value);
}

int CVXEnvironment::GetInt(stl::string key)
{
    const stl::string value = GetString(key);
    return static_cast<int>(atol(value.c_str()));
}

void CVXEnvironment::SetInt(const char* key, int value)
{
    char digits[kIntegerTextBufferSize];
    _ltoa(value, digits, kDecimalRadix);
    entries[ResolveEnvironmentKey(key)].assign(digits, digits + strlen(digits));
}

stl::string CVXEnvironment::GetString(const char* key)
{
    const char* empty = "";
    stl::string value(empty, empty);
    stl::string resolvedKey;
    {
        const stl::string combinedKey = ResolveEnvironmentKey(key);
        resolvedKey.assign(combinedKey.begin(), combinedKey.end());
    }
    const auto position = entries.find(resolvedKey);
    if (position != entries.end())
    {
        value.assign(position->second.begin(), position->second.end());
    }
    return stl::string(value);
}

int CVXEnvironment::GetInt(const char* key)
{
    const stl::string value = GetString(key);
    return atol(value.c_str());
}

void CVXEnvironment::Persist(CVXPersistStream* stream)
{
    if (stream->loading == kLoadingEnvironment)
    {
        entries.clear();
    }

    PersistTagScope environmentScope(stream, "environment");
    XmlTagScope propertiesScope(stream, "properties");
    unsigned int count = reinterpret_cast<unsigned int>(this);
    if (stream->loading == kSavingEnvironment)
    {
        count = entries.size();
        stream->SerializeInt(&count, "count");
        for (const auto& entry : entries)
        {
            stl::string key(entry.first.begin(), entry.first.end());
            stl::string value(entry.second.begin(), entry.second.end());
            PersistEnvironmentEntry(stream, key, value);
        }
        return;
    }

    stream->SerializeInt(&count, "count");
    entries.clear();
    for (unsigned int index = 0; index != count; ++index)
    {
        stl::string key;
        stl::string value;
        PersistEnvironmentEntry(stream, key, value);
        entries[key] = value;
    }
}

stl::string FormatEnvironmentEntries(const char* filter, bool searchValues)
{
    stl::string formatted;
    for (const auto& entry : g_environment->entries)
    {
        const stl::string::size_type keyPosition = entry.first.find(filter);
        const bool include = searchValues
            ? keyPosition != stl::string::npos || entry.second.find(filter) != stl::string::npos
            : keyPosition == 0;
        if (!include)
        {
            continue;
        }
        formatted += entry.first;
        formatted += " = \"";
        formatted += entry.second;
        formatted += "\"\r\n";
    }
    return stl::string(formatted);
}

void DumpScriptEnvironment()
{
    AppendDiagnosticText("\r\n--------[ Script environment ]--------\r\n");
    AppendDiagnosticText(FormatEnvironmentEntries(kEmptyTextLiteral, false).c_str());
}
