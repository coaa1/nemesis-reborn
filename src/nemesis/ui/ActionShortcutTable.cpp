#include "ui/ActionShortcutTable.h"

#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/MapEditorGame.h"
#include "engine/ScriptRegistry.h"
#include "game/PlayerProfile.h"
#include "resource/XmlParser.h"
#include "ui/SelectionController.h"

#include "stl/string.h"

namespace
{
enum ShortcutModifier
{
    ShortcutControl = 1u,
    ShortcutAlt = 2u,
    ShortcutShift = 4u,
    ShortcutCharacter = 0x80000000u
};

const unsigned int ShortcutKeyEventMessage = 0x202;
const unsigned int ActionNone = 0;

bool IsDecodedShortcutModifierEnabled(const char* text)
{
    return _stricmp(text, "yes") == 0
        || _stricmp(text, "on") == 0
        || strcmp(text, kEnabledDigitText) == 0;
}

bool IsShortcutDecimalText(const char* text)
{
    for (; *text; ++text)
    {
        if (*text < '0' || *text > '9')
        {
            return false;
        }
    }
    return true;
}

enum ShortcutAction
{
    ActionUndo = 1,
    ActionRedo = 2,
    ActionBrushMinus = 3,
    ActionBrushPlus = 4,
    ActionPreviousTool = 5,
    ActionNextTool = 6,
    ActionToolUp = 7,
    ActionToolDown = 8,
    ActionFirstNumberedTool = 9,
    ActionToolTen = 18,
    ActionDefaultTool = 19,
    ActionDeleteObjects = 20,
    ActionObjectProperties = 21,
    ActionToggleWindow = 22,
    ActionNextWindow = 23,
    ActionPreviousWindow = 24,
    ActionCompileScript = 25,
    ActionYes = 26,
    ActionNo = 27
};

const unsigned int ShortcutXmlBufferCapacity = 0x800;
}

void InitializeActionShortcuts()
{
    new (&g_actionShortcuts) ActionShortcutTable();
    atexit(DestroyActionShortcuts);
}

void DestroyActionShortcuts()
{
    g_actionShortcuts.~ActionShortcutTable();
}

unsigned int ActionShortcutTable::FindActionForKeyEvent(
    unsigned int message, unsigned int wParam, unsigned int lParam)
{
    if (message != ShortcutKeyEventMessage)
    {
        return ActionNone;
    }

    unsigned int modifiers = 0;
    if (g_keyboardInput->IsKeyDown(VK_CONTROL))
    {
        modifiers |= ShortcutControl;
    }
    if (g_keyboardInput->IsKeyDown(VK_MENU))
    {
        modifiers |= ShortcutAlt;
    }
    if (g_keyboardInput->IsKeyDown(VK_SHIFT))
    {
        modifiers |= ShortcutShift;
    }

    ActionShortcutKey characterKey = {modifiers | ShortcutCharacter, static_cast<unsigned short>(lParam)};
    auto binding = bindings.find(characterKey);
    if (binding == bindings.end())
    {
        ActionShortcutKey virtualKey = {modifiers, static_cast<unsigned short>(wParam)};
        binding = bindings.find(virtualKey);
        if (binding == bindings.end())
        {
            return ActionNone;
        }
    }
    return binding->second;
}

void ActionShortcutTable::Load(const char* filename)
{
    loaded = false;
    bindings.clear();
    XmlParseContext context(this, g_memoryPointerPool, false);
    void* error = context.ParseFile(filename, ShortcutXmlBufferCapacity);
    loaded = error == nullptr;
    if (error != nullptr)
    {
        loaded = false;
        bindings.clear();
        FormatSharedString("\nError loading action shortcuts - %s\n", error);
    }
}

void ActionShortcutTable::Clear()
{
    loaded = false;
    bindings.clear();
}

const char* ActionShortcutTable::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<XmlElement*>(node);
    if (_stricmp(element.name, "table") == 0 || _stricmp(element.name, "shortcut") != 0)
    {
        return nullptr;
    }

    unsigned int modifiers = 0;
    stl::string keyText;
    stl::string actionText;
    for (unsigned int index = 0; index < element.attributeCount;)
    {
        bool consumed = false;
        if (_stricmp(element.attributes[index].name, "ctrl") == 0)
        {
            if (IsDecodedShortcutModifierEnabled(UnescapeXmlText(element.attributes[index].value).c_str()))
            {
                modifiers |= ShortcutControl;
            }
            consumed = true;
            if (++index >= element.attributeCount)
            {
                break;
            }
        }
        if (_stricmp(element.attributes[index].name, "alt") == 0)
        {
            if (IsDecodedShortcutModifierEnabled(UnescapeXmlText(element.attributes[index].value).c_str()))
            {
                modifiers |= ShortcutAlt;
            }
            consumed = true;
            if (++index >= element.attributeCount)
            {
                break;
            }
        }
        if (_stricmp(element.attributes[index].name, "shift") == 0)
        {
            if (IsDecodedShortcutModifierEnabled(UnescapeXmlText(element.attributes[index].value).c_str()))
            {
                modifiers |= ShortcutShift;
            }
            consumed = true;
            if (++index >= element.attributeCount)
            {
                break;
            }
        }
        if (_stricmp(element.attributes[index].name, "key") == 0)
        {
            keyText.assign(UnescapeXmlText(element.attributes[index].value).c_str());
            consumed = true;
            if (++index >= element.attributeCount)
            {
                break;
            }
        }
        if (_stricmp(element.attributes[index].name, "action") == 0)
        {
            actionText.assign(UnescapeXmlText(element.attributes[index].value).c_str());
            consumed = true;
            if (++index >= element.attributeCount)
            {
                break;
            }
        }
        if (!consumed)
        {
            ++index;
        }
    }

    const int action = ParseShortcutAction(actionText.c_str());
    if (action == ActionNone)
    {
        return kUnrecognizedShortcutActionError;
    }

    ActionShortcutKey shortcut = {modifiers, 0};
    const char* key = keyText.c_str();
    const unsigned int length = strlen(key);
    if (length == 1)
    {
        shortcut.modifiers |= ShortcutCharacter;
        shortcut.key = static_cast<signed char>(*key);
    }
    else if (length > 1 && IsShortcutDecimalText(key))
    {
        shortcut.key = ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(key));
    }
    else
    {
        shortcut.key = ParseShortcutKeyName(key);
        if (shortcut.key == 0)
        {
            return kInvalidShortcutKeyError;
        }
    }

    if (bindings.find(shortcut) != bindings.end())
    {
        return kDuplicateShortcutError;
    }

    bindings[shortcut] = action;
    return nullptr;
}

int ParseShortcutAction(const char* text)
{
    static const char* const firstActions[] =
    {
        "undo", "redo", "brushminus", "brushplus", "toolprev", "toolnext", "toolup", "tooldown"
    };
    for (unsigned int index = 0; index < sizeof(firstActions) / sizeof(firstActions[0]); ++index)
    {
        if (_stricmp(text, firstActions[index]) == 0)
        {
            return ActionUndo + index;
        }
    }

    if (_strnicmp(text, "tool", 4) == 0 && text[4] >= '1' && text[4] <= '9' && text[5] == '\0')
    {
        return ActionFirstNumberedTool + text[4] - '1';
    }

    static const char* const remainingActions[] =
    {
        "tool10", "tooldefault", "delobjects", "objprops", "togglewnd",
        "nextwnd", "prevwnd", "compilescript", "yes", "no"
    };
    for (unsigned int index = 0; index < sizeof(remainingActions) / sizeof(remainingActions[0]); ++index)
    {
        if (_stricmp(text, remainingActions[index]) == 0)
        {
            return ActionToolTen + index;
        }
    }
    return ActionNone;
}

unsigned short ParseShortcutKeyName(const char* name)
{
    static const char* const functionKeyNames[] =
    {
        "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10"
    };
    for (unsigned int index = 0; index < sizeof(functionKeyNames) / sizeof(functionKeyNames[0]); ++index)
    {
        if (_stricmp(name, functionKeyNames[index]) == 0)
        {
            return static_cast<unsigned short>(VK_F1 + index);
        }
    }

    struct NamedKey
    {
        const char* name;
        unsigned short code;
    };
    static const NamedKey navigationKeys[] =
    {
        {"space", VK_SPACE}, {"esc", VK_ESCAPE}, {"del", VK_DELETE}, {"insert", VK_INSERT},
        {"back", VK_BACK}, {"tab", VK_TAB}, {"enter", VK_RETURN}, {"up", VK_UP},
        {"down", VK_DOWN}, {"left", VK_LEFT}, {"right", VK_RIGHT}, {"end", VK_END},
        {"home", VK_HOME}, {"pageup", VK_PRIOR}, {"pagedown", VK_NEXT}
    };
    for (const NamedKey& key : navigationKeys)
    {
        if (_stricmp(name, key.name) == 0)
        {
            return key.code;
        }
    }
    return 0;
}
