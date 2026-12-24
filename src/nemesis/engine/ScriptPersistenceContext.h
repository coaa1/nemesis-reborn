#pragma once
#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "engine/ScriptInterpreter.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CVXPersistStream;
struct ScriptBytecodeHeader;
class ScriptInterpreter;

#pragma pack(push, 2)
class ScriptPersistenceContext : public CVXPersistent
{
public:
    virtual ~ScriptPersistenceContext();
    virtual void Persist(CVXPersistStream* stream);
    ScriptPersistenceContext();
    void RegisterScriptObject(const char* name, ScriptInterpreter* object);
    void RegisterNamedValue(const char* name, ScriptInterpreter* value);

    stl::map<stl::string, ScriptBytecodeHeader*> codeBlocks;
    stl::vector<stl::pair<ScriptInterpreter*, stl::string>> bindings;
    unsigned int ownsCodeBlocks;
};
#pragma pack(pop)
