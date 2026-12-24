#include "game/ScriptUtilities.h"

#include "base/Geometry.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "resource/TranslationTable.h"
#include "ui/MultiplayerLobby.h"
#include "world/RandomMapGenerator.h"

#include "stl/string.h"

namespace
{
const unsigned short kScriptStringValueType = 11;
const unsigned int kTranslationBufferSize = 4096;

enum TranslationSource
{
    kGameTranslationSource,
    kAdventureTranslationSource,
    kTranslationSourceCount
};

void AssignScriptTranslation(stl::string& destination, const stl::string& source)
{
    if (&destination == &source)
    {
        return;
    }
    destination.replace(destination.begin(), destination.end(), source.begin(), source.end());
}
}

int Script_GetConst(ScriptStack& stack)
{
    ScriptString* id = stack.PopString();
    int value;
    g_gameplayConfiguration->ReadInteger("GamePlay", id->text, &value);
    ReleaseScriptString(id);
    stack.Push(value);
    return 0;
}

int Script_GetConstStr(ScriptStack& stack)
{
    ScriptString* id = stack.PopString();
    const char* text = g_gameplayConfiguration->GetString("GamePlay", id->text);
    ReleaseScriptString(id);
    stack.Push(CreateScriptString(text ? text : kEmptyTextLiteral));
    stack.PushCleanupRecord(kScriptStringValueType);
    return 0;
}

int Script_rand(ScriptStack& stack)
{
    const int exclusiveMaximum = stack.Pop<int>();
    const unsigned int inclusiveMaximum = static_cast<unsigned int>(exclusiveMaximum) - 1;
    const int value = g_game->randomGenerators[0].NextInt(0, static_cast<int>(inclusiveMaximum));
    stack.Push(value);
    return 0;
}

int Script_Translate(ScriptStack& stack)
{
    ScriptString* input = stack.PopString();
    const char* scriptName = FindExecutingScriptName();
    stl::string key;
    stl::string translation;
    key.assign(input->text);
    for (int source = kGameTranslationSource; source != kTranslationSourceCount; ++source)
    {
        TranslationTable* table = source == kGameTranslationSource ? g_gameLocalization : g_localAdventureLocalization;
        if (!table || (source == kAdventureTranslationSource && translation != key))
        {
            continue;
        }
        AssignScriptTranslation(translation, table->TranslateNoteText(
            key, scriptName ? scriptName : kEmptyTextLiteral));
    }
    stack.Push(CreateScriptString(translation.c_str()));
    stack.PushCleanupRecord(kScriptStringValueType);
    ReleaseScriptString(input);
    return 0;
}

// Compiler gap: not proven equal to the original (different: 30 of 31 trials agree. First difference: call #2 to 004a0760: stack argument 1 is 0x1002c300 in the original, 0x1000a200 in the rebuilt). The game runs the original machine code for this function.
int Script_Translatef(ScriptStack& stack)
{
    ScriptString* argument = stack.PopString();
    ScriptString* format = stack.PopString();
    char output[kTranslationBufferSize];
    output[0] = '\0';
    stl::string key;
    stl::string translation;
    key.assign(format->text);
    if (g_gameLocalization)
    {
        translation = g_gameLocalization->TranslateNoteText(key, kEmptyTextLiteral);
        TranslationTable* table = g_gameLocalization;
        if (translation == key && g_localAdventureLocalization)
        {
            table = g_localAdventureLocalization;
        }
        TranslateFormat(table, output, format->text, argument->text);
    }
    stack.Push(CreateScriptString(output));
    stack.PushCleanupRecord(kScriptStringValueType);
    ReleaseScriptString(format);
    ReleaseScriptString(argument);
    return 0;
}

int Script_Translatef_2(ScriptStack& stack)
{
    ScriptString* secondArgument = stack.PopString();
    ScriptString* firstArgument = stack.PopString();
    ScriptString* format = stack.PopString();
    char output[kTranslationBufferSize];
    output[0] = '\0';
    stl::string key;
    stl::string translation;
    key.assign(format->text);
    if (g_gameLocalization)
    {
        translation = g_gameLocalization->TranslateNoteText(key, kEmptyTextLiteral);
        TranslationTable* table = g_gameLocalization;
        if (translation == key && g_localAdventureLocalization)
        {
            table = g_localAdventureLocalization;
        }
        TranslateFormat(table, output, format->text, firstArgument->text, secondArgument->text);
    }
    stack.Push(CreateScriptString(output));
    stack.PushCleanupRecord(kScriptStringValueType);
    ReleaseScriptString(format);
    ReleaseScriptString(firstArgument);
    ReleaseScriptString(secondArgument);
    return 0;
}

int Script_Translatef_3(ScriptStack& stack)
{
    ScriptString* thirdArgument = stack.PopString();
    ScriptString* secondArgument = stack.PopString();
    ScriptString* firstArgument = stack.PopString();
    ScriptString* format = stack.PopString();
    char output[kTranslationBufferSize];
    output[0] = '\0';
    stl::string key;
    stl::string translation;
    key.assign(format->text);
    if (g_gameLocalization)
    {
        translation = g_gameLocalization->TranslateNoteText(key, kEmptyTextLiteral);
        TranslationTable* table = g_gameLocalization;
        if (translation == key && g_localAdventureLocalization)
        {
            table = g_localAdventureLocalization;
        }
        TranslateFormat(table, output, format->text, firstArgument->text, secondArgument->text, thirdArgument->text);
    }
    stack.Push(CreateScriptString(output));
    stack.PushCleanupRecord(kScriptStringValueType);
    ReleaseScriptString(format);
    ReleaseScriptString(firstArgument);
    ReleaseScriptString(secondArgument);
    ReleaseScriptString(thirdArgument);
    return 0;
}

int Script_GetVec(ScriptStack& stack)
{
    const int magnitude = stack.Pop<int>();
    const Point32 end = stack.Pop<Point32>();
    const Point32 start = stack.Pop<Point32>();
    const int dx = static_cast<int>(static_cast<unsigned int>(end.x) - static_cast<unsigned int>(start.x));
    const int dy = static_cast<int>(static_cast<unsigned int>(end.y) - static_cast<unsigned int>(start.y));
    const unsigned int squaredLength =
        static_cast<unsigned int>(dx) * static_cast<unsigned int>(dx) +
        static_cast<unsigned int>(dy) * static_cast<unsigned int>(dy);
    const int length = static_cast<int>(IntegerSquareRoot(squaredLength));
    Point32 direction;
    direction.x = static_cast<int>(static_cast<unsigned int>(dx) * static_cast<unsigned int>(magnitude)) / length;
    direction.y = static_cast<int>(static_cast<unsigned int>(dy) * static_cast<unsigned int>(magnitude)) / length;
    stack.Push(direction);
    return 0;
}

int Script_RandomOffset(ScriptStack& stack)
{
    const int radius = stack.Pop<int>();
    const int lower = static_cast<int>(0u - static_cast<unsigned int>(radius));
    const int y = g_game->randomGenerators[0].NextInt(lower, radius);
    const int x = g_game->randomGenerators[0].NextInt(lower, radius);
    stack.Push<int>(x);
    stack.Push<int>(y);
    return 0;
}
