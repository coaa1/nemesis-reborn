#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "base/AllocationHolder.h"
#include "graphics/Cursor.h"
#include "resource/XmlParser.h"

class CWinCursor;

const char* SelectCursor(const char* name);

#pragma pack(push, 2)
// Provisional named cursor registry with selected cursor; minimum observed size.
class CursorManager : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    const char* LoadCursors(const char* filename);
    const char* SelectCursor(const char* name);
    ~CursorManager()
    {
        stl::map<stl::string, void*>& ownedCursors = reinterpret_cast<stl::map<stl::string, void*>&>(cursors);
        FreeTreePointerValues(ownedCursors.begin(), ownedCursors.end(), 0);
    }

    stl::map<stl::string, CWinCursor*> cursors;
    CWinCursor* selectedCursor;
};
#pragma pack(pop)

extern char g_defaultCursorName[8];
