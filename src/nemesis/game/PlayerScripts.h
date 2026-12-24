#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
class CVXScoreVisible;
class CVXScriptable;
class CVXStatusVisible;
class CVXThreadable;
struct PlayerScriptSlots;
struct PlayerStatusEntry;
struct PlayerStatusLists;
class Point32;
struct ThreadRecord;

#pragma pack(push, 2)
// Status string paired with an integer importance flag.
struct PlayerStatusEntry
{

    stl::string text;
    unsigned int important;
};

// Fixed storage for the status entry vector of each of sixteen players.
struct PlayerStatusLists
{

    stl::vector<PlayerStatusEntry> statuses[16];
};

class CVXTeamStatus : public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXTeamStatus();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXTeamStatus();
    void Initialize();
    void RefreshDisplay(int refreshGlobalSpells);
    ThreadRecord* RefreshDisplayThread(ThreadRecord* thread);
    void SetPlayerStatus(int player, int index, const char* text, int important);
    void SetPlayerStatusImportant(int player, int index, int important);
    unsigned short GetStatusDisplayHeight();
    void PreviousScoreMode();
    void NextScoreMode();
    void ToggleStatusOnly();
    void DrawZoomMapStatusOverlay(void* surface, Point32 position);
    void DrawZoomMapScoreOverlay(void* surface, Point32 position);
    explicit CVXTeamStatus(int forLoading) : CVXThreadable() {}
    stl::vector<PlayerStatusEntry>& GetPlayerStatuses(int playerIndex)
    {
        switch (playerIndex)
        {
        case 0: return playerStatuses;
        case 1: return player1Statuses;
        case 2: return player2Statuses;
        case 3: return player3Statuses;
        case 4: return player4Statuses;
        case 5: return player5Statuses;
        case 6: return player6Statuses;
        case 7: return player7Statuses;
        case 8: return player8Statuses;
        case 9: return player9Statuses;
        case 10: return player10Statuses;
        case 11: return player11Statuses;
        case 12: return player12Statuses;
        case 13: return player13Statuses;
        case 14: return player14Statuses;
        case 15: return player15Statuses;
        }
        return playerStatuses;
    }
    using PlayerStatusLists = stl::vector<PlayerStatusEntry>[16];

    CVXStatusVisible* statusDisplay;
    CVXScoreVisible* scoreDisplay;
    int scoremode;
    unsigned int status_only;
    stl::vector<PlayerStatusEntry> playerStatuses;
    stl::vector<PlayerStatusEntry> player1Statuses;
    stl::vector<PlayerStatusEntry> player2Statuses;
    stl::vector<PlayerStatusEntry> player3Statuses;
    stl::vector<PlayerStatusEntry> player4Statuses;
    stl::vector<PlayerStatusEntry> player5Statuses;
    stl::vector<PlayerStatusEntry> player6Statuses;
    stl::vector<PlayerStatusEntry> player7Statuses;
    stl::vector<PlayerStatusEntry> player8Statuses;
    stl::vector<PlayerStatusEntry> player9Statuses;
    stl::vector<PlayerStatusEntry> player10Statuses;
    stl::vector<PlayerStatusEntry> player11Statuses;
    stl::vector<PlayerStatusEntry> player12Statuses;
    stl::vector<PlayerStatusEntry> player13Statuses;
    stl::vector<PlayerStatusEntry> player14Statuses;
    stl::vector<PlayerStatusEntry> player15Statuses;
};

// Fixed storage for the script names of sixteen players, with eight slots per player.
struct PlayerScriptSlots
{

    stl::string scriptNames[128];
};

class CVXPlayerScripts : public CVXScriptable, virtual public CObject
{
public:
    virtual ~CVXPlayerScripts();
    virtual void Persist(CVXPersistStream* stream);
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPlayerScripts();
    void StartPlayerScript(int playerIndex, const char* scriptName);
    explicit CVXPlayerScripts(int forLoading) : CVXScriptable(forLoading)
    {
    }
    stl::string& GetPlayerScriptName(int slot)
    {
        return playerScripts[slot];
    }
    using PlayerScriptSlots = stl::string[128];

    PlayerScriptSlots playerScripts;
};

// Source of one behavior script of a script class, empty when the class does not specify it.
struct BehaviorScriptSource
{

    stl::string text;
};

// Name of one behavior script of a class.
struct BehaviorScriptName
{

    stl::string name;
};
#pragma pack(pop)

void* CreatePlayerRecordVectorSet();
void* CreatePlayerScripts();

extern const char* g_cvxPlayerScriptsClassName;
extern const char* g_cvxTeamStatusClassName;
