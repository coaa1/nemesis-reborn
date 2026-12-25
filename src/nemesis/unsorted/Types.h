#pragma once



#pragma pack(push, 2)
// Key of the action shortcut table: modifier flags and a virtual key or character code.
struct ActionShortcutKey
{
    bool operator==(const ActionShortcutKey& other) const
    {
        return modifiers == other.modifiers && key == other.key;
    }
    explicit operator unsigned int() const
    {
        return modifiers ^ (static_cast<unsigned int>(key) << 8);
    }

    unsigned int modifiers;
    unsigned short key;
};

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
