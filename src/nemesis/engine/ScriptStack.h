#pragma once
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptStrings.h"
#include "resource/HandleObject.h"



#pragma pack(push, 2)
// The value stack through which script functions receive their arguments and hand back their result.
// Arguments are popped last one first. Strings and object wrappers lie below a cleanup record that links them into the interpreter's list.
class ScriptStack
{
public:
    template<class T> T Pop()
    {
        top -= sizeof(T);
        return *reinterpret_cast<T*>(top);
    }

    template<class T> void Push(const T& value)
    {
        *reinterpret_cast<T*>(top) = value;
        top += sizeof(T);
    }

    // Takes the topmost value off the interpreter's cleanup list: the function that pops it now owns it.
    void PopCleanupRecord()
    {
        top -= 4;
        unsigned short distanceToPrevious = *reinterpret_cast<unsigned short*>(top);
        if (distanceToPrevious)
            g_scriptVM->lastCleanupRecord -= distanceToPrevious;
        else
            g_scriptVM->lastCleanupRecord = 0;
    }

    // The caller releases the string with ReleaseScriptString.
    ScriptString* PopString()
    {
        PopCleanupRecord();
        return Pop<ScriptString*>();
    }

    // Puts the topmost value on the interpreter's cleanup list, which releases it when nobody pops it.
    void PushCleanupRecord(unsigned short valueType)
    {
        unsigned short* record = reinterpret_cast<unsigned short*>(top);
        unsigned char* previous = g_scriptVM->lastCleanupRecord;
        record[0] = previous ? static_cast<unsigned short>(top - previous) : 0;
        record[1] = valueType;
        g_scriptVM->lastCleanupRecord = top;
        top += 2 * sizeof(unsigned short);
    }

    // A place on the stack where a function that waits keeps a value between its calls.
    template<class T> T* PopStorage()
    {
        top -= sizeof(T);
        return reinterpret_cast<T*>(top);
    }

    // The object behind a reference, or null when it no longer exists.
    template<class T> T* PopObject()
    {
        ScriptObjectReference reference = Pop<ScriptObjectReference>();
        char* base = static_cast<char*>(ResolveHandle(*reinterpret_cast<unsigned int*>(&reference)));
        return base ? reinterpret_cast<T*>(base + reference.offset) : 0;
    }

    // For objects derived from CHandleObject, whose handle is the reference.
    void PushHandle(unsigned short handle)
    {
        ScriptObjectReference reference;
        reference.handle = handle;
        reference.offset = 0;
        Push(reference);
    }

    void PushNullObject()
    {
        PushHandle(0xffff);
    }

    unsigned char* top;
};
#pragma pack(pop)
