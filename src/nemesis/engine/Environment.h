#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;

#pragma pack(push, 2)
class CVXEnvironment : public CVXPersistent, virtual public CObject
{
public:
    virtual ~CVXEnvironment();
    virtual void Persist(CVXPersistStream* stream);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXEnvironment();
    static stl::string ResolveStringPath(stl::string path, const char* prefix);
    void SetString(stl::string key, stl::string value);
    void SetInt(stl::string key, int value);
    stl::string GetString(stl::string key);
    int GetInt(stl::string key);
    void SetInt(const char* key, int value);
    stl::string GetString(const char* key);
    int GetInt(const char* key);
    stl::string* GetString(stl::string* result, const char* key)
    {
        *result = GetString(key);
        return result;
    }
    void SetString(const char* key, const char* value)
    {
        const stl::string resolvedKey = ResolveScriptEnvironmentKey(key);
        entries[resolvedKey] = value;
    }
    static stl::string ResolveScriptEnvironmentKey(const char* key)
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
        path += key;
        return stl::string(path);
    }

    stl::map<stl::string, stl::string> entries;
};
#pragma pack(pop)

stl::string ResolveEnvironmentPath(const char* path, const char* prefix);
stl::string FormatEnvironmentEntries(const char* filter, bool searchValues);
void DumpScriptEnvironment();

extern const char* g_cvxEnvironmentClassName;
