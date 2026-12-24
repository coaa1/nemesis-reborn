#include "ui/KeyScriptBindings.h"

#include "base/Memory.h"
#include "base/TextParsing.h"
#include "engine/BytecodeBuffer.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "engine/Scriptable.h"
#include "game/PlayerProfile.h"
#include "game/Projectile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "world/World.h"

#include "stl/map.h"
#include "stl/string.h"

namespace
{
typedef stl::map<unsigned short, stl::string> KeyScriptBindings;
const unsigned int kScriptConfigurationBufferCapacity = 2048;
const unsigned int kWatchedClassSelectionFlags = 16;
const unsigned int kWatchSlotCount = 4;
const unsigned int kWatchScriptType = 2;
const unsigned int kWatchInitialState = 0x80000000;
const unsigned int kKeyScriptIndex = 8;
const unsigned int kKeyScriptInitialState = 1;
const unsigned int kKeyScriptCallInterval = 100;

struct KeyBindingName
{
    const char* name;
    unsigned short key;
};

unsigned short FindBindingKey(const stl::string& id)
{
    static const KeyBindingName names[] =
    {
        {"F1", VK_F1}, {"F2", VK_F2}, {"F3", VK_F3}, {"F4", VK_F4},
        {"F5", VK_F5}, {"F6", VK_F6}, {"F7", VK_F7}, {"F8", VK_F8},
        {"F9", VK_F9}, {"F10", VK_F10}, {"F11", VK_F11}, {"F12", VK_F12},
        {"Pause", VK_PAUSE}, {"Add", VK_ADD}, {"Sub", VK_SUBTRACT}, {"Mul", VK_MULTIPLY},
        {"Del", VK_DELETE}, {"Ins", VK_INSERT}, {kLetterDToken, 'D'},
        {"Backspace", VK_BACK}, {"Tab", VK_TAB}
    };

    for (const KeyBindingName& binding : names)
    {
        if (id == binding.name)
            return binding.key;
    }
    return 0;
}

void LoadBindingScriptFile(const stl::string& filename, stl::string& script)
{
    if (filename.empty())
        return;

    char* contents = LoadFileToBuffer(filename.c_str(), 0, nullptr);
    if (!contents)
        return;

    script = contents;
    GetMemoryPool()->Free(contents);
}

bool IsAttribute(const XmlElement& element, unsigned int index, const char* name)
{
    return index < element.attributeCount && stricmp(element.attributes[index].name, name) == 0;
}
}

void InitializeKeyScriptBindings()
{
    new (&g_keyScriptBindings) KeyScriptBindings();
    atexit(DestroyKeyScriptBindings);
}

void DestroyKeyScriptBindings()
{
    g_keyScriptBindings.~KeyScriptBindings();
}

const char* ParseScriptConfigurationElement(unsigned int context, XmlElement* node, int enabled)
{
    if (!enabled)
        return nullptr;

    stl::string id;
    stl::string script;
    stl::string file;
    const char* error = nullptr;
    const XmlElement& element = *node;
    if (stricmp(element.name, "key") == 0)
    {
        // <key id="F1" script="..."/>, or the script read from a file.
        unsigned int index = 0;
        while (index < element.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(element, index, "id"))
                id = UnescapeXmlText(element.attributes[index++].value).c_str();
            if (IsAttribute(element, index, "script"))
                script = UnescapeXmlText(element.attributes[index++].value).c_str();
            if (IsAttribute(element, index, "file"))
                file = UnescapeXmlText(element.attributes[index++].value).c_str();
            if (index == firstUnread)
                ++index;
        }
        LoadBindingScriptFile(file, script);

        const unsigned short key = FindBindingKey(id);
        if (key)
            g_keyScriptBindings[key] = script;
    }
    else if (stricmp(element.name, "watch") == 0)
    {
        // <watch class="..." slot="0" script="..."/>: a script whose text the class shows in a slot.
        int slot = -1;
        unsigned int index = 0;
        while (index < element.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(element, index, "class"))
                id = UnescapeXmlText(element.attributes[index++].value).c_str();
            if (IsAttribute(element, index, "slot"))
                slot = ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(
                    UnescapeXmlText(element.attributes[index++].value).c_str()));
            if (IsAttribute(element, index, "script"))
                script = UnescapeXmlText(element.attributes[index++].value).c_str();
            if (IsAttribute(element, index, "file"))
                file = UnescapeXmlText(element.attributes[index++].value).c_str();
            if (index == firstUnread)
                ++index;
        }

        ScriptClassDefinition* watched = nullptr;
        if (element.attributeCount && slot >= 0 && slot < static_cast<int>(kWatchSlotCount))
            watched = g_objectClassRegistry->FindClass(id.c_str());
        void* compiled = nullptr;
        if (watched)
        {
            LoadBindingScriptFile(file, script);
            unsigned int compiledSize;
            compiled = CompileScriptWithParameterString(script.c_str(), "str OUT, Obj this", &compiledSize);
        }
        if (compiled)
        {
            if (watched->selectionFlags == 0)
                watched->selectionFlags = kWatchedClassSelectionFlags;
            PackedScriptStorage& watch = watched->resourceStorage[slot];
            watch.state = kWatchScriptType;
            watch.playerMask = kWatchInitialState;
            watch.textScript = static_cast<ScriptBytecodeHeader*>(compiled);
        }
        else
        {
            error = g_variantSelectionError;
        }
    }
    return error;
}

void LoadScriptConfiguration(const char* filename)
{
    XmlParseContext parser(ParseScriptConfigurationElement, g_memoryPointerPool, 0);
    parser.ParseFile(filename, kScriptConfigurationBufferCapacity);
}

void ExecuteKeyBoundScript(unsigned short key)
{
    KeyScriptBindings::iterator binding = g_keyScriptBindings.find(key);
    if (binding == g_keyScriptBindings.end())
        return;

    const char* text = g_keyScriptBindings[key].c_str();
    unsigned int programSize = 0;
    ScriptBytecodeHeader* program = CompileScriptWithParameterString(text, "void", &programSize);
    if (!program)
    {
        PrintConsoleFormatted(g_game->console, "error in key-bound script: '%s'", text);
        return;
    }

    if (program->schedulingMarker)
    {
        ScheduleScriptProgramCall(g_world, kKeyScriptIndex, program, kKeyScriptInitialState, 0, kKeyScriptCallInterval);
        return;
    }

    ExecuteScriptCommand(program);
    GetMemoryPool()->Free(program);
}
