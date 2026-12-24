#pragma once
#include "stl/string.h"
#include "engine/ScriptInterpreter.h"
#include "graphics/Bitmap.h"

struct ScriptBytecodeHeader;
class SharedBitmap;

#pragma pack(push, 2)
// One selection text slot of a class: portrait bitmap, compiled text script and whether the class owns it, the players it is shown to, its state, and its help text.
class PackedScriptStorage
{
public:
    PackedScriptStorage();
    ~PackedScriptStorage() {}

    SharedBitmap* bitmap;
    ScriptBytecodeHeader* textScript;
    unsigned int ownsTextScript;
    unsigned int playerMask;
    unsigned int state;
    stl::string help;
};

// Allocator-owned compiler output buffer with byte size and capacity.
class BytecodeBuffer
{
public:
    BytecodeBuffer();
    void ReleaseStorage();
    const char* ReserveForAppend(int additionalSize);
    const char* AppendFiveByteInstruction(const void* instruction);

    unsigned char* data;
    unsigned int size;
    unsigned int capacity;
};
#pragma pack(pop)
