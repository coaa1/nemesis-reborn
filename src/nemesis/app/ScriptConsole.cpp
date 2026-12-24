#include "app/ScriptConsole.h"

#include "app/Application.h"
#include "app/GameSession.h"
#include "base/Profiler.h"
#include "editor/ScriptEditor.h"
#include "engine/Environment.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/GaikaManager.h"
#include "game/GlobalAI.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptGame.h"
#include "game/ScriptMap.h"
#include "game/ScriptPlayers.h"
#include "game/ScriptUnits.h"
#include "resource/File.h"
#include "resource/TranslationTable.h"
#include "ui/DiplomacyWindow.h"
#include "ui/GameConsole.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "world/MapFileCodec.h"
#include "world/RandomMapGenerator.h"

#include "stl/deque.h"

namespace
{
enum FileOpenMode
{
    CreateWritableFile = 3,
    OpenWritableFile = 7
};

int MemoryStatsDetail(int count)
{
    return count == -1 ? 0 : count;
}

constexpr unsigned int MillisecondsPerSecond = 1000;
constexpr int SecondsPerMinute = 60;
constexpr int MinutesPerHour = 60;
constexpr int ClockTextCapacity = 32;
constexpr unsigned short ScriptStringValueType = 11;
constexpr int ScriptCallSucceeded = 0;
constexpr int ScriptStringAllocationFailed = 2;

enum
{
    DumpObjectLatentParameter = 4
};
}

int Script_AppendFile(ScriptStack& stack)
{
    ScriptString* text = stack.PopString();
    ScriptString* filename = stack.PopString();
    CFile* file = g_openFile(filename->text, OpenWritableFile, nullptr);
    if (!file)
    {
        file = g_openFile(filename->text, CreateWritableFile, nullptr);
    }
    if (file)
    {
        unsigned int length = strlen(text->text);
        file->WriteAt(text->text, file->GetSize(), length, nullptr);
        delete file;
    }
    ReleaseScriptString(text);
    ReleaseScriptString(filename);
    return 0;
}

int Script_quit(ScriptStack& stack)
{
    g_game->InvokeKeyboardInputCallback();
    return 0;
}

int Script_switch(ScriptStack& stack)
{
    RequestGameSwitch();
    return 0;
}

int Script_ProfileStart(ScriptStack& stack)
{
    g_profiler->Start();
    return 0;
}

int Script_ProfileStop(ScriptStack& stack)
{
    g_profiler->Stop();
    return 0;
}

int Script_ReloadConstIni(ScriptStack& stack)
{
    g_gameplayConfiguration->Clear();
    g_gameplayConfiguration->GetFile()->LoadFromFile("data/Const.ini");
    return ScriptCallSucceeded;
}

int Script_PrintMemStats(ScriptStack& stack)
{
    PrintConsoleFormatted(g_game->console, "Memory statistics:");
    PrintConsoleFormatted(g_game->console, "Handles: %d (%d) ",
        g_memoryStatsHandleCount, MemoryStatsDetail(g_memoryStatsParenthesizedHandleCount));
    if (g_memoryStatsLockedCount != 0)
    {
        PrintConsoleFormatted(g_game->console, "Locked: %d (%d)",
            g_memoryStatsLockedCount, MemoryStatsDetail(g_memoryStatsParenthesizedLockedCount));
    }
    PrintConsoleFormatted(g_game->console, "Pointers: %d (%d)",
        g_memoryStatsPointerCount, MemoryStatsDetail(g_memoryStatsParenthesizedPointerCount));
    PrintConsoleFormatted(g_game->console, "operator new: %d (%d)",
        g_memoryStatsOperatorNewCount, MemoryStatsDetail(g_memoryStatsParenthesizedNewCount));
    return 0;
}

int Script_sd(ScriptStack& stack)
{
    OpenDiplomacyWindow();
    return 0;
}

int Script_DumpFuncToXML(ScriptStack& stack)
{
    g_scriptRegistry.DumpFunctionsToXml("dump_try.xml");
    PrintConsoleFormatted(g_game->console, "DumpFuncToXML: done.");
    return 0;
}

int Script_TTest(ScriptStack& stack)
{
    ScriptString* text = stack.PopString();
    PrintConsoleFormatted(g_game->console, "Translation: [%s] -> [%s]", text->text,
        g_gameLocalization->TranslateNoteText(text->text, kEmptyTextLiteral));
    ReleaseScriptString(text);
    return 0;
}

int Script_TTestf(ScriptStack& stack)
{
    char buffer[256];
    PrintConsoleFormatted(g_game->console, "Translatef test: This is the [s2] ([d1]) test ");
    char* translated = TranslateFormat(g_gameLocalization, buffer,
        "This is the %s2 (%d1) %s4 %s3 test", 1, "First", "Second", "Third");
    PrintConsoleFormatted(g_game->console, "Result: [%s]", translated);
    return 0;
}

int Script_LSA(ScriptStack& stack)
{
    GaikaManager manager;
    stl::deque<MaikaEntry> pendingRecords;
    manager.BuildRegions();
    return 0;
}

int Script_cvar1(ScriptStack& stack)
{
    int value = stack.Pop<int>();
    g_environment->SetInt("/cvar1", value);
    return 0;
}

int Script_cvar1_2(ScriptStack& stack)
{
    int value = g_environment->GetInt("/cvar1");
    stack.Push(value);
    return 0;
}

int Script_cvar2(ScriptStack& stack)
{
    const int newValue = stack.Pop<int>();
    g_environment->SetInt("/cvar2", newValue);
    return ScriptCallSucceeded;
}

int Script_cvar2_2(ScriptStack& stack)
{
    stack.Push<int>(g_environment->GetInt("/cvar2"));
    return ScriptCallSucceeded;
}

int Script_clock(ScriptStack& stack)
{
    char buffer[ClockTextCapacity];
    const int seconds = g_game->gameTime.gameTime / MillisecondsPerSecond;
    const int minutes = seconds / SecondsPerMinute;
    const int hours = minutes / MinutesPerHour;
    sprintf(buffer, "%d:%02d:%02d", hours, minutes % MinutesPerHour, seconds % SecondsPerMinute);
    ScriptString* text = CreateScriptString(buffer);
    if (!text)
    {
        return ScriptStringAllocationFailed;
    }
    stack.Push(text);
    stack.PushCleanupRecord(ScriptStringValueType);
    return ScriptCallSucceeded;
}

int RegisterConsoleScriptFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterFunctionFromSignature(Script_AppendFile, "AppendFile", "void, str file, str string");
    registry->RegisterFunctionFromSignature(Script_pr, "pr", "void, str n");
    registry->RegisterFunctionFromSignature(Script_pr_2, "pr", "void, int n");
    registry->RegisterFunctionFromSignature(Script_pr_3, "pr", "void, bool b");
    registry->RegisterFunctionFromSignature(Script_cls, "cls", "void");
    registry->RegisterFunctionFromSignature(Script_quit, "quit", "void");
    registry->RegisterFunctionFromSignature(Script_switch, "switch", "void");
    registry->RegisterFunctionFromSignature(Script_Black, "_Black", "void");
    registry->RegisterFunctionFromSignature(Script_Place_2, "_Place", "void, str cls, int x, int y");
    registry->RegisterFunctionFromSignature(Script_InvalidateAllToggle, "_InvalidateAllToggle", "void");
    registry->RegisterFunctionFromSignature(Script_ToggleInvRects, "_ToggleInvRects", "void");
    registry->RegisterFunctionFromSignature(Script_SetCursor, "_SetCursor", "void, str name");
    registry->RegisterFunctionFromSignature(Script_ProfileStart, "ProfileStart", "void");
    registry->RegisterFunctionFromSignature(Script_ProfileStop, "ProfileStop", "void");
    registry->RegisterFunctionFromSignature(Script_NothingToDo, "PerlinTest", "void");
    registry->RegisterFunctionFromSignature(Script_ShrinkEntities, "ShrinkEntities", "void");
    registry->RegisterFunctionFromSignature(Script_ReloadConstIni, "ReloadConstIni", "void");
    registry->RegisterFunctionFromSignature(Script_BuildSPF, "BuildSPF", "void");
    registry->RegisterFunctionFromSignature(Script_BuildRLEMMap, "BuildRLEMMap", "void");
    registry->RegisterFunctionFromSignature(Script_PrintMemStats, "PrintMemStats", "void");
    registry->RegisterLatentFunctionFromSignature(
        Script_ShowSelectedObject, "DumpObj", DumpObjectLatentParameter, "void");
    registry->RegisterFunctionFromSignature(Script_ConvTerrains, "ConvTerrains", "void");
    registry->RegisterFunctionFromSignature(Script_CheckClasses, "CheckClasses", "void");
    registry->RegisterFunctionFromSignature(Script_MakePassable, "MakePassable", "void");
    registry->RegisterFunctionFromSignature(Script_SetPlayer, "SetPlayer", "void, int playerID");
    registry->RegisterFunctionFromSignature(Script_CurPlayer, "CurPlayer", "int");
    registry->RegisterFunctionFromSignature(Script_ToggleFog, "ToggleFog", "void");
    registry->RegisterFunctionFromSignature(Script_SetFog, "SetFog", "void, bool bFog");
    registry->RegisterFunctionFromSignature(Script_ExploreAll, "ExploreAll", "void");
    registry->RegisterFunctionFromSignature(Script_F5, "Invalidate", "void");
    registry->RegisterFunctionFromSignature(Script_Render, "Render", "void");
    registry->RegisterFunctionFromSignature(Script_ScreenShot, "ScreenShot", "void");
    registry->RegisterFunctionFromSignature(Script_DebugSelected, "DebugSelected", "void");
    registry->RegisterFunctionFromSignature(Script_Save, "Save", "void");
    registry->RegisterFunctionFromSignature(Script_ExportObjs, "ExportObjs", "void, str name");
    registry->RegisterFunctionFromSignature(Script_ExportTerrain, "ExportTerrain", "void, str name");
    registry->RegisterFunctionFromSignature(Script_Load, "Load", "void");
    registry->RegisterFunctionFromSignature(Script_Save_2, "Save", "void, str name");
    registry->RegisterFunctionFromSignature(Script_Load_2, "Load", "void, str name");
    registry->RegisterFunctionFromSignature(Script_ChMap, "ChMap", "void, str Map");
    registry->RegisterFunctionFromSignature(Script_MousePos, "MousePos", "void");
    registry->RegisterFunctionFromSignature(Script_Conv, "Conv", "void");
    registry->RegisterFunctionFromSignature(Script_ToggleVis, "ToggleVis", "void");
    registry->RegisterFunctionFromSignature(Script_Spawn, "Spawn", "void, int our, int enemy");
    registry->RegisterFunctionFromSignature(Script_RemoveDecors, "RemoveDecors", "void");
    registry->RegisterFunctionFromSignature(Script_Explorer, "Explorer", "void");
    registry->RegisterFunctionFromSignature(Script_Dlg, "Dlg", "void, str INI_name");
    registry->RegisterFunctionFromSignature(Script_DumpStats, "DumpStats", "void, Obj unit");
    registry->RegisterFunctionFromSignature(Script_selu, "selu", "Unit");
    registry->RegisterFunctionFromSignature(Script_selb, "selb", "Building");
    registry->RegisterFunctionFromSignature(Script_sels, "sels", "Settlement");
    registry->RegisterFunctionFromSignature(Script_selsq, "selsq", "Squad");
    registry->RegisterFunctionFromSignature(Script_Desync, "Desync", "void");
    registry->RegisterFunctionFromSignature(Script_PFPersist, "PFPersist", "void, bool save");
    registry->RegisterFunctionFromSignature(Script_AddFD, "AddFD", "void");
    registry->RegisterFunctionFromSignature(Script_RemFD, "RemFD", "void");
    registry->RegisterFunctionFromSignature(Script_RebuildPass, "RebuildPass", "void");
    registry->RegisterFunctionFromSignature(Script_Splash, "Splash", "void, str sIni, str sSection");
    registry->RegisterFunctionFromSignature(Script_F5, "F5", "void");
    registry->RegisterFunctionFromSignature(Script_FlatTerrain, "FlatTerrain", "void");
    registry->RegisterFunctionFromSignature(Script_Pause, "Pause", "void");
    registry->RegisterFunctionFromSignature(Script_TestLoad, "TestLoad", "void");
    registry->RegisterFunctionFromSignature(Script_TestSave, "TestSave", "void");
    registry->RegisterFunctionFromSignature(Script_sd, "sd", "void");
    registry->RegisterFunctionFromSignature(Script_RedrawAll, "_RedrawAll", "void");
    registry->RegisterFunctionFromSignature(Script_InsDecor, "InsDecor", "void, int x, int y, int decor");
    registry->RegisterFunctionFromSignature(Script_DelDecor, "DelDecor", "void, int x, int y");
    registry->RegisterFunctionFromSignature(Script_PreLit, "PreLit", "void");
    registry->RegisterFunctionFromSignature(Script_DeepWater, "DeepWater", "void, int Level, int Step, int Size");
    registry->RegisterFunctionFromSignature(Script_RayOfLight, "RayOfLight", "void, int X, int Y, int Z, int Ambient");
    registry->RegisterFunctionFromSignature(Script_DumpFuncToXML, "DumpFuncToXML", "void");
    registry->RegisterFunctionFromSignature(Script_USR, "USR", "void");
    registry->RegisterFunctionFromSignature(Script_ToggleLD, "ToggleLD", "void");
    registry->RegisterFunctionFromSignature(Script_ChangeFormation, "ChangeFormation", "void, str name");
    registry->RegisterFunctionFromSignature(Script_UndoMemory, "UndoMemory", "void");
    registry->RegisterFunctionFromSignature(Script_AdvExplorer, "AdvExplorer", "void");
    registry->RegisterFunctionFromSignature(Script_AdvExplorer, "ae", "void");
    registry->RegisterFunctionFromSignature(Script_TTest, "TTest", "void, str teststr");
    registry->RegisterFunctionFromSignature(Script_TTestf, "TTestf", "void");
    registry->RegisterFunctionFromSignature(Script_SaveEdit, "SaveEdit", "void");
    registry->RegisterFunctionFromSignature(Script_EdgeOfForever, "EdgeOfForever", "void");
    registry->RegisterFunctionFromSignature(Script_TestAdventure, "TestAdventure", "void");
    registry->RegisterFunctionFromSignature(Script_TestAdventureDebug, "TestAdventureDebug", "void");
    registry->RegisterFunctionFromSignature(Script_SettlementCount, "SettlementCount", "void");
    registry->RegisterFunctionFromSignature(Script_LSA, "LSA", "void");
    registry->RegisterFunctionFromSignature(Script_GAIKAFD, "GAIKAFD", "void");
    registry->RegisterFunctionFromSignature(Script_ESG, "ESG", "void, int idPlayer1, int idPlayer2");
    registry->RegisterFunctionFromSignature(Script_GS, "GS", "void, int idPlayer");
    registry->RegisterFunctionFromSignature(Script_cvar1, "cvar1", "void, int nNewValue");
    registry->RegisterFunctionFromSignature(Script_cvar1_2, "cvar1", "int");
    registry->RegisterFunctionFromSignature(Script_cvar2, "cvar2", "void, int nNewValue");
    registry->RegisterFunctionFromSignature(Script_cvar2_2, "cvar2", "int");
    registry->RegisterFunctionFromSignature(Script_TogglePtDraw, "TogglePtDraw", "void, int ptTypeToToggle");
    registry->RegisterFunctionFromSignature(Script_DisablePtDraw, "DisablePtDraw", "void");
    registry->RegisterFunctionFromSignature(Script_EnablePtDraw, "EnablePtDraw", "void");
    registry->RegisterFunctionFromSignature(Script_Unit_GetAnimState, "Unit::GetAnimState", "int, Unit u");
    registry->RegisterFunctionFromSignature(Script_ClearDecors, "ClearDecors", "void");
    registry->RegisterFunctionFromSignature(Script_NothingToDo, "GenTransTables", "void");
    registry->RegisterFunctionFromSignature(Script_GetItem, "GetItem", "void, str sItemID");
    registry->RegisterFunctionFromSignature(Script_PlayersAlly, "_PlayersAlly", "void, int p1, int p2");
    registry->RegisterFunctionFromSignature(Script_PlayersShareControl, "_PlayersShareControl", "void, int p1, int p2");
    registry->RegisterFunctionFromSignature(Script_PlayersShareView, "_PlayersShareView", "void, int p1, int p2");
    registry->RegisterFunctionFromSignature(Script_PlayersShareSupport, "_PlayersShareSupport", "void, int p1, int p2");
    registry->RegisterFunctionFromSignature(Script_PlayersMakeEnemies, "_PlayersMakeEnemies", "void, int p1, int p2");
    registry->RegisterFunctionFromSignature(Script_chs, "_chs", "void, str season");
    registry->RegisterFunctionFromSignature(Script_SetNextSeason_2, "_SetNextSeason", "void, str season");
    registry->RegisterFunctionFromSignature(Script_NothingToDo, "IngameDebugSelected", "void");
    registry->RegisterFunctionFromSignature(Script_gmp, "gmp", "void");
    registry->RegisterFunctionFromSignature(Script_BlurTerrain, "BlurTerrain", "void, int i");
    registry->RegisterFunctionFromSignature(Script_ShowFlatTerrain, "ShowFlatTerrain", "void");
    registry->RegisterFunctionFromSignature(Script_clock, "clock", "str");
    registry->RegisterFunctionFromSignature(Script_DbgSel, "_DbgSel", "void");
    return ScriptCallSucceeded;
}
