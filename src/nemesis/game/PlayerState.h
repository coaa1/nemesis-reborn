#pragma once
#include "stl/list.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/SortRecords.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/Persistent.h"

class CVXAI;
class CVXArmy;
class CVXPersistStream;
class CVXScriptObj;
struct IntPair;
class OneTimeCommandRegistry;
class PlayerSelection;
class PlayerState;
class Point32;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
// Records, by command index, whether each one-time command has been used.
class OneTimeCommandRegistry
{
public:
    void MarkCommandUsed(int command);
    void ResetCommand(int command);
    bool IsCommandUsed(int command);
    void Persist(CVXPersistStream* stream);
    OneTimeCommandRegistry() : usedCommands(stl::less<int>())
    {
    }

    stl::map<int, unsigned char> usedCommands;
};

// Provisional selection collection used for current selection and ten shortcuts.
class PlayerSelection
{
public:
    virtual ~PlayerSelection();
    PlayerSelection(PlayerState* newPlayer);
    void CopySelectedObjectIds(ScriptObjectList* destination);
    ScriptClassDefinition* GetCommonClass();
    void AddObject(const unsigned short* objectId);
    void RemoveObject(const unsigned short* objectId);
    void Clear();
    void Revalidate();
    void SetPlayer(PlayerState* newPlayer);
    PlayerSelection* Assign(PlayerSelection* source);
    void AddSelection(const PlayerSelection* source);
    unsigned short* FindObjectByClass(unsigned short* result, ScriptClassDefinition* objectClass);
    void Persist(CVXPersistStream* stream);
    int CanControl();
    PlayerSelection() : selectionKind(0), control(1), player(nullptr) {}
    CVXScriptObj* GetFirstObject()
    {
        return unitHandles.empty() ? nullptr : static_cast<CVXScriptObj*>(ResolveHandle(unitHandles.front()));
    }
    template <typename SelectionCollection>
    void AddSelection(const SelectionCollection* source)
    {
        AddSelection(&source->selection);
    }
    template <typename SelectionCollection>
    PlayerSelection* Assign(SelectionCollection* source)
    {
        return Assign(&source->selection);
    }

    unsigned int selectionPriority;
    unsigned int selectionKind;
    unsigned int control;
    PlayerState* player;
    stl::list<unsigned short> unitHandles;
    stl::list<ScriptClassDefinition*> objectClasses;
};

class PlayerState : public CVXPersistent
{
public:
    virtual ~PlayerState();
    virtual void Persist(CVXPersistStream* stream);
    Point32 GetInitialCameraPosition();
    PlayerState();
    void InitializeForPlayer(int playerIndex);
    void ReleaseOwnedGameStateObject();
    void SetDiplomacy(PlayerState* other, unsigned int flags);
    void RecallSelectionShortcut(unsigned int index, int preserveSelection);
    bool CanUseOneTimeCommand(unsigned int command);
    void MarkOneTimeCommandUsed(int command);
    void ResetOneTimeCommand(int command);

    unsigned int playerIndex;
    unsigned int playerMask;
    unsigned int enemyMask;
    unsigned int explorationMask;
    unsigned int visibilityMask;
    unsigned int supplyMask;
    unsigned int controlMask;
    unsigned int diplomacyFlags[16];
    unsigned int allianceSetting;
    Point32 startPoint;
    OneTimeCommandRegistry oneTimeCommands;
    unsigned int race;
    unsigned int control;
    int experienceModifier;
    CVXAI* ai;
    CVXArmy* army;
    stl::string name;
    PlayerSelection selectionShortcuts[10];
    PlayerSelection selection;
    unsigned int status;
    unsigned short colorPalette[64];
    unsigned int minimapColor;
};

// Ten lists of stored per-player records.
struct PlayerTransferEntries
{

    stl::list<IntPair> players[10];
};
#pragma pack(pop)

int LoadPlayerColors();
void CollectPlayerAndActiveAllies(PlayerState* player, stl::vector<PlayerState*>* output);
void DefeatPlayers(stl::vector<PlayerState*>* players);
void DeclarePlayerVictory(PlayerState* winner, stl::vector<PlayerState*>* winners);
int CanPlayersWinTogether(const stl::vector<PlayerState*>* players);
unsigned int GetPlayerRelationMask(int sourcePlayer, int targetPlayer);
