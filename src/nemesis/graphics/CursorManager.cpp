#include "graphics/CursorManager.h"

#include "app/Application.h"
#include "base/TextParsing.h"
#include "game/NamedQuery.h"
#include "game/PlayerProfile.h"
#include "graphics/Cursor.h"
#include "platform/NativeWindowPlatform.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "ui/SelectionController.h"

#include "stl/map.h"
#include "stl/string.h"

namespace
{
bool IsAttribute(const XmlElement& tag, unsigned int index, const char* name)
{
    return index < tag.attributeCount && _stricmp(tag.attributes[index].name, name) == 0;
}

__forceinline void ParseInteger(const char* escapedText)
{
    ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(escapedText).c_str()));
}

const unsigned int CursorXmlBufferCapacity = 2048;
}

const char* CursorManager::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& tag = *static_cast<const XmlElement*>(node);
    stl::string file;
    stl::string name;
    stl::string id;
    stl::string alternateId;
    if (_stricmp(tag.name, "cursor") == 0)
    {
        unsigned int index = 0;
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "name"))
                name = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (IsAttribute(tag, index, "file"))
                file = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (IsAttribute(tag, index, "id"))
                id = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (IsAttribute(tag, index, "transpx"))
                ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, "transpy"))
                ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, "hotx"))
                ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, "hoty"))
                ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, "id98"))
                alternateId = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (index == firstUnread)
                ++index;
        }

        if (IsWindows9x() && !alternateId.empty())
            id = alternateId;
        CWinCursor* cursor = new CWinCursor(id.c_str(), 1);
        cursors[name] = cursor;
    }
    return nullptr;
}

const char* CursorManager::LoadCursors(const char* filename)
{
    XmlParseContext context(this, g_memoryPointerPool, false);
    context.ParseFile(filename, CursorXmlBufferCapacity);
    return SelectCursor("default") ? g_iniInvalidIntegerError : nullptr;
}

const char* CursorManager::SelectCursor(const char* name)
{
    stl::map<stl::string, CWinCursor*>::iterator entry;
    {
        stl::string key;
        key.assign(name);
        entry = cursors.find(key);
    }
    const char* error = nullptr;
    if (entry == cursors.end())
    {
        {
            stl::string fallback;
            fallback.assign(g_defaultCursorName);
            entry = cursors.find(fallback);
        }
        if (entry == cursors.end())
        {
            return g_iniKeyNotFoundError;
        }
        error = g_iniKeyNotFoundError;
    }

    selectedCursor = entry->second;
    g_applicationWindowInterface->SetCursorResource(selectedCursor);
    g_keyboardInput->SetCursorResource(selectedCursor);
    return error;
}

const char* SelectCursor(const char* name)
{
    return g_cursorManager->SelectCursor(name);
}
