#include "app/LaunchOptions.h"

#include "app/Application.h"
#include "app/ScriptConsole.h"
#include "editor/ScriptPathfinderDebug.h"
#include "editor/ScriptTools.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "game/ScriptAreas.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptCatapults.h"
#include "game/ScriptDruids.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptFeedback.h"
#include "game/ScriptGame.h"
#include "game/ScriptGates.h"
#include "game/ScriptHeroes.h"
#include "game/ScriptItems.h"
#include "game/ScriptMap.h"
#include "game/ScriptNotes.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptPathfinder.h"
#include "game/ScriptPlayers.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSacrifice.h"
#include "game/ScriptSequences.h"
#include "game/ScriptSettlements.h"
#include "game/ScriptShips.h"
#include "game/ScriptTeleports.h"
#include "game/ScriptTransportation.h"
#include "game/ScriptUnits.h"
#include "game/ScriptWagons.h"
#include "game/ScriptWaits.h"
#include "graphics/Cursor.h"
#include "platform/CRuntime.h"
#include "platform/NativeWindowPlatform.h"
#include "platform/Win32.h"
#include "resource/File.h"
#include "ui/ScriptConversation.h"
#include "ui/ScriptInterface.h"
#include "ui/ScriptMap.h"
#include "world/MapFileCodec.h"

#include "stl/string.h"

namespace
{
enum LaunchMode
{
    LaunchEditor = 0,
    LaunchNetworkGame = 1,
    LaunchDefault = 2
};

enum NetworkMode
{
    NetworkHost = 0,
    NetworkJoin = 1
};

const int MaximumLaunchAddresses = 16;
const int CompileStatsOpenMode = 14;

bool IsOctet(int value)
{
    return value >= 0 && value <= 255;
}

const char* SkipSpaces(const char* cursor)
{
    while (*cursor && isspace(*cursor))
        ++cursor;
    return cursor;
}

bool IsAtArgumentEnd(const char* cursor)
{
    return !*cursor || isspace(*cursor);
}

// Advances past the option when the text starts with it.
bool ConsumeOption(const char*& cursor, const char* option)
{
    const size_t length = strlen(option);
    if (_strnicmp(cursor, option, length) != 0)
        return false;
    cursor += length;
    return true;
}

bool PackIpAddress(const int (&octets)[4], unsigned int& address)
{
    unsigned int packed = 0;
    for (int i = 0; i < 4; ++i)
    {
        if (!IsOctet(octets[i]))
            return false;
        packed = packed << 8 | octets[i];
    }
    address = packed;
    return true;
}

bool ParseJoinAddress(const char* text, LaunchOptions& options)
{
    int octets[4];
    if (sscanf(text, "%d.%d.%d.%d ", &octets[0], &octets[1], &octets[2], &octets[3]) < 4)
        return false;
    if (!PackIpAddress(octets, options.ipAddresses[0]))
        return false;

    options.addressCount = 1;
    return true;
}

// Reads a list of addresses separated by spaces within one pair of quotes.
bool ParseHostAddresses(const char* text, LaunchOptions& options)
{
    if (*text != '"')
        return false;

    const char* cursor = text + 1;
    const char* closingQuote = strchr(cursor, '"');
    if (!closingQuote)
        return false;

    int parsedCount = 0;
    int consumedCharacters = 0;
    while (parsedCount < MaximumLaunchAddresses && cursor < closingQuote)
    {
        int octets[4];
        if (sscanf(cursor, "%d.%d.%d.%d %n",
                   &octets[0], &octets[1], &octets[2], &octets[3], &consumedCharacters) < 4)
            break;
        if (!PackIpAddress(octets, options.ipAddresses[parsedCount]))
            break;

        cursor += consumedCharacters;
        ++parsedCount;
    }

    // One more than the addresses read, presumably for the host itself.
    options.addressCount = parsedCount + 1;
    return true;
}
}

int CheckForExistingInstance()
{
    g_instanceMutex = CreateMutexA(nullptr, FALSE, g_instanceMutexName);
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

void RestoreTerminalWindow()
{
    HWND terminalWindow = FindWindowA("TermClass", nullptr);
    if (!terminalWindow)
        return;

    ShowWindow(terminalWindow, SW_RESTORE);
    SetFocus(terminalWindow);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previousInstance, LPSTR commandLine, int showCommand)
{
    g_applicationInstance = instance;
    g_savedApplicationSecondArgument = reinterpret_cast<unsigned int>(previousInstance);
    g_commandLine = commandLine;
    g_savedApplicationFourthArgument = showCommand;
    const short exitCode = static_cast<short>(RunApplication());
    FinishApplicationShutdown();
    if (g_instanceMutex)
        CloseHandle(g_instanceMutex);
    return exitCode;
}

void RegisterGameScriptBindings()
{
    ScriptBindingLoader loaders[] =
    {
        {RegisterMapScriptFunctions},
        {RegisterScriptObjectTypesAndFunctions},
        {reinterpret_cast<int (*)(ScriptBindingRegistry*)>(Script_NothingToDo)},
        {RegisterQueryScriptFunctions},
        {RegisterBuildingScriptFunctions},
        {RegisterCatapultScriptFunctions},
        {RegisterUnitScriptFunctions},
        {RegisterHeroScriptFunctions},
        {RegisterDruidScriptFunctions},
        {RegisterScriptEditorFunctions},
        {RegisterDialogEditorScriptFunctions},
        {RegisterChoiceAndListingScriptFunctions},
        {RegisterMiniMapScriptFunctions},
        {RegisterZoomMapScriptFunctions},
        {RegisterWagonScriptFunctions},
        {reinterpret_cast<int (*)(ScriptBindingRegistry*)>(Script_NothingToDo)},
        {RegisterSettlementScriptFunctions},
        {RegisterItemHolderScriptFunctions},
        {RegisterSettlementSupplyScriptFunctions},
        {RegisterObjListScriptBindings},
        {RegisterConversationScriptBindings},
        {RegisterEnvironmentScriptFunctions},
        {RegisterSequenceScriptFunctions},
        {RegisterGameScriptFunctions},
        {RegisterAreaScriptFunctions},
        {RegisterSacrificeScriptFunctions},
        {RegisterNoteScriptFunctions},
        {RegisterFeedbackScriptFunctions},
        {RegisterDiplomacyScriptFunctions},
        {RegisterGateScriptBindings},
        {RegisterTeleportScriptFunctions},
        {RegisterShipScriptFunctions},
        {RegisterUnitBonusScriptFunctions},
        {RegisterItemScriptFunctions},
        {RegisterFlyingAndGeometryScriptFunctions},
        {RegisterAIScriptBindings},
        {RegisterConsoleScriptFunctions},
        {RegisterScriptWaitFunctions},
        {RegisterNotificationScriptFunctions},
        {RegisterAIHelperScriptFunctions},
        {RegisterPathfinderDebugScripts},
        {RegisterSmartPathfinderScriptFunctions},
        {RegisterInnStateScriptFunctions},
        {RegisterGameUtilityScriptFunctions},
        {RegisterEditorToolScriptFunctions},
        {RegisterPlayerScriptFunctions},
        {RegisterAnnouncementAndPlayerStatusScriptFunctions},
        {RegisterAdditionalGameScriptFunctions}
    };

    CFile* compilationOutput = g_openFile(g_scriptCompileStatsFilename, CompileStatsOpenMode, 0);
    g_scriptRegistry.Initialize(loaders, sizeof(loaders) / sizeof(loaders[0]), compilationOutput);
}

bool ClearLaunchOptionByte(unsigned char* target)
{
    *target = 0;
    return false;
}

LaunchOptions* ParseLaunchOptions(const char* commandLine)
{
    if (ClearLaunchOptionByte(&g_exitAtSaveStateTransfer))
    {
        g_showingBetaExpiryMessage = true;
        ShowUtf8MessageBox("The Druid King", "This beta release has expired. Press OK to exit.", 0);
        g_showingBetaExpiryMessage = false;
        exit(0);
    }

    LaunchOptions* options = new LaunchOptions;
    options->launchMode = LaunchDefault;
    options->playerName = kEmptyTextLiteral;

    if (!commandLine)
        return options;

    const char* cursor = SkipSpaces(commandLine);
    if (!*cursor)
        return options;

    if (ConsumeOption(cursor, "-edit"))
    {
        if (IsAtArgumentEnd(cursor))
            options->launchMode = LaunchEditor;
        return options;
    }

    if (ConsumeOption(cursor, "-name"))
    {
        if (!IsAtArgumentEnd(cursor))
            return options;

        cursor = SkipSpaces(cursor);
        if (*cursor != '"')
            return options;

        const char* nameBegin = cursor + 1;
        const char* nameEnd = strchr(nameBegin, '"');
        if (!nameEnd)
            return options;

        options->playerName = stl::string(nameBegin, nameEnd);

        cursor = nameEnd + 1;
        if (!IsAtArgumentEnd(cursor))
            return options;
    }

    cursor = SkipSpaces(cursor);

    NetworkMode networkMode;
    if (ConsumeOption(cursor, "-host"))
        networkMode = NetworkHost;
    else if (ConsumeOption(cursor, "-join"))
        networkMode = NetworkJoin;
    else
        return options;

    if (!IsAtArgumentEnd(cursor))
        return options;
    options->networkMode = networkMode;

    cursor = SkipSpaces(cursor);

    const bool hasAddresses = networkMode == NetworkHost
        ? ParseHostAddresses(cursor, *options)
        : ParseJoinAddress(cursor, *options);
    if (hasAddresses)
        options->launchMode = LaunchNetworkGame;
    return options;
}
