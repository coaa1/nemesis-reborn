#include "engine/BytecodeBuffer.h"

#include "base/Memory.h"
#include "base/PtrPool.h"
#include "engine/ScriptRegistry.h"

#include "stl/algorithm.h"

namespace
{
constexpr unsigned int InitialScriptMask = 1u << 31;
const unsigned int BytecodeCapacityIncrement = 1024;
const unsigned int InstructionByteCount = 5;
}

PackedScriptStorage::PackedScriptStorage()
{
    state = 0;
    textScript = nullptr;
    bitmap = nullptr;
    playerMask = InitialScriptMask;
    ownsTextScript = 1;
}

BytecodeBuffer::BytecodeBuffer()
    : size(0), capacity(0)
{
    data = static_cast<unsigned char*>(GetMemoryPool()->Allocate(BytecodeCapacityIncrement));
    stl::fill_n(data, BytecodeCapacityIncrement, 0);
    if (data)
    {
        capacity = BytecodeCapacityIncrement;
    }
}

void BytecodeBuffer::ReleaseStorage()
{
    capacity = 0;
    size = 0;
    if (data)
    {
        GetMemoryPool()->Free(data);
        data = nullptr;
    }
}

const char* BytecodeBuffer::ReserveForAppend(int additionalSize)
{
    if (size + static_cast<unsigned int>(additionalSize) <= capacity)
    {
        return nullptr;
    }

    CPtrPool* pool = GetMemoryPool();
    unsigned char* expandedData = static_cast<unsigned char*>(
        data ? pool->Reallocate(data, capacity + BytecodeCapacityIncrement)
             : pool->Allocate(capacity + BytecodeCapacityIncrement));
    if (!expandedData)
    {
        return g_outOfMemoryError;
    }

    data = expandedData;
    stl::fill_n(data + capacity, BytecodeCapacityIncrement, 0);
    capacity += BytecodeCapacityIncrement;
    return nullptr;
}

const char* BytecodeBuffer::AppendFiveByteInstruction(const void* instruction)
{
    if (ReserveForAppend(InstructionByteCount))
    {
        return g_outOfMemoryError;
    }

    CopyMemory(data + size, instruction, InstructionByteCount);
    size += InstructionByteCount;
    return nullptr;
}
