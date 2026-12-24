#pragma once



#pragma pack(push, 2)
// One open loop while a script compiles: what break and continue need to leave or restart it.
struct ScriptLoopContext
{

    short scope;
    unsigned int frameDepth;
    unsigned char* continueCode;
    unsigned int continueCodeSize;
    unsigned int continueTarget;
    unsigned int* breakJumpOffsets;
    unsigned short breakJumpCount;
    unsigned short breakJumpCapacity;
};
#pragma pack(pop)
