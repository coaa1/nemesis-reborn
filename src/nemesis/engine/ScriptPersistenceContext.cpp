#include "engine/ScriptPersistenceContext.h"

#include "base/Memory.h"
#include "engine/ScriptInterpreter.h"
#include "resource/PersistStream.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"

ScriptPersistenceContext::ScriptPersistenceContext() : codeBlocks(stl::less<stl::string>()), ownsCodeBlocks(0)
{
}

ScriptPersistenceContext::~ScriptPersistenceContext()
{
    if (ownsCodeBlocks)
    {
        for (const auto& entry : codeBlocks)
        {
            GetMemoryPool()->Free(entry.second);
        }
    }
}

void ScriptPersistenceContext::RegisterScriptObject(const char* name, ScriptInterpreter* object)
{
    {
        stl::pair<ScriptInterpreter*, stl::string> binding;
        binding.first = object;
        binding.second.assign(name);
        bindings.push_back(binding);
    }

    stl::string codeName(name);
    codeBlocks[codeName] =
        reinterpret_cast<ScriptBytecodeHeader*>(object->code - sizeof(ScriptBytecodeHeader));
}

void ScriptPersistenceContext::RegisterNamedValue(const char* name, ScriptInterpreter* value)
{
    const stl::pair<ScriptInterpreter*, stl::string> binding(stl::make_pair(value, name));
    bindings.insert(bindings.end(), binding);
}

void ScriptPersistenceContext::Persist(CVXPersistStream* stream)
{
    unsigned int count = codeBlocks.size();
    stream->SerializeInt(&count, "size");

    if (!stream->loading)
    {
        for (auto& block : codeBlocks)
        {
            stream->SerializeString(const_cast<stl::string*>(&block.first), "id");
            ScriptBytecodeHeader* header = block.second;
            stream->SerializeInt(&header->codeSize, "codesize");
            stream->SerializeBytes(header, header->codeSize + sizeof(ScriptBytecodeHeader), "code");
        }

        for (const auto& binding : bindings)
        {
            binding.first->Persist(stream);
        }
        return;
    }

    codeBlocks.clear();
    ownsCodeBlocks = 1;

    unsigned int codeSize;
    for (unsigned int index = 0; index < count; ++index)
    {
        stl::string name;
        stream->SerializeString(&name, "id");
        stream->SerializeInt(&codeSize, "size");
        ScriptBytecodeHeader* header = static_cast<ScriptBytecodeHeader*>(
            GetMemoryPool()->Allocate(codeSize + sizeof(ScriptBytecodeHeader)));
        stream->SerializeBytes(header, codeSize + sizeof(ScriptBytecodeHeader), "code");
        codeBlocks[name] = header;
    }

    for (const auto& binding : bindings)
    {
        ScriptInterpreter* object = binding.first;
        object->Initialize(codeBlocks[binding.second], object->handlers);
        object->Persist(stream);
    }
}
