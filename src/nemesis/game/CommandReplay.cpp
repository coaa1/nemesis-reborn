#include "game/CommandReplay.h"

#include "app/GameSession.h"
#include "base/Object.h"
#include "game/AdventureGame.h"
#include "game/CFBManager.h"
#include "game/CommandPump.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/ScriptAI.h"
#include "game/SinglePlayerGame.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/BasicGame.h"
#include "ui/GameControlLoader.h"
#include "ui/GameMenu.h"
#include "ui/MultiplayerLobby.h"

#include "stl/string.h"

namespace
{
const unsigned int kReplayMagic = 0x76787367;
const unsigned int kReplayGameType = 3;
const int kObserverPlayer = 9;
const unsigned int kRecordedPlayerCount = 8;
const unsigned int kObserverDiplomacy = 0x35;

// The settings classes are persistent objects, which their declarations do not show.
struct PersistentSettings : virtual public CVXPersistent
{
    virtual void* Clone() = 0;
};

PersistentSettings* AsPersistent(TVXBasicGameSettings* settings)
{
    return reinterpret_cast<PersistentSettings*>(settings);
}

// The game classes share one basic game, which their declarations do not show.
struct RecordedGame : virtual public CVXBasicGame
{
    CVXCFBMan* cfbManager;
    int resetOnConstruction;
    CommandReplayState replayState;
};

struct RecordedSingleGame : virtual public CVXBasicGame, virtual public RecordedGame
{
};

// Owns the stream of a replay file together with the header that identifies it.
struct ReplayArchive
{
    explicit ReplayArchive(CVXPersistStream* ownedStream)
        : stream(ownedStream), magic(kReplayMagic), gameType(kReplayGameType)
    {
    }

    ~ReplayArchive()
    {
        delete stream;
    }

    void Open(const char* filename)
    {
        g_persistenceVersion = g_currentPersistenceVersion;
        stream->Open(filename);
    }

    void WriteHeader()
    {
        stream->SerializeInt(&magic, "magic");
        stream->SerializeInt(&g_buildNumber, "build");
        stream->SerializeUnsignedInt(&gameType, "gametype");
    }

    bool ReadHeader()
    {
        stream->SerializeInt(&magic, "magic");
        stream->SerializeInt(&build, "build");
        if (magic != kReplayMagic || build != g_buildNumber)
            return false;

        stream->SerializeUnsignedInt(&gameType, "gametype");
        return gameType == kReplayGameType;
    }

    CVXPersistStream* stream;
    unsigned int magic;
    unsigned int build;
    unsigned int gameType;
};

void* CastObject(CObject* object, const char* className)
{
    return object ? object->CastTo(className) : nullptr;
}

TVXGameAdvSettings* CloneAsAdventureSettings(TVXGameSettings* source)
{
    PersistentSettings* copy = static_cast<PersistentSettings*>(source->Clone());
    return static_cast<TVXGameAdvSettings*>(CastObject(copy, kDerivedExtendedConfigurationTypeToken));
}

const char* RecreateSinglePlayerGame()
{
    bool hadGame = g_game != nullptr;
    if (hadGame)
    {
        g_game->EndGame();
        delete g_game;
    }
    g_game = reinterpret_cast<RecordedSingleGame*>(new CVXGameSingle);
    g_editableGameSettings->configurationValue = 0;
    return hadGame ? nullptr : g_game->InitializeGameResources();
}

void SwitchToObserver(CVXBasicGame* game)
{
    g_game->players[kObserverPlayer].race = game->currentPlayer->race;
    game->SetCurrentPlayer(kObserverPlayer);
    game->currentPlayer->allianceSetting = 1;
    for (unsigned int i = 0; i < kRecordedPlayerCount; ++i)
    {
        PlayerState* player = &game->players[i];
        player->SetDiplomacy(game->currentPlayer, kObserverDiplomacy);
        game->currentPlayer->SetDiplomacy(player, kObserverDiplomacy);
    }
}

const char* StartReplay(CVXPersistStream* stream)
{
    CommandReplayState replay;
    replay.SerializeGameSettings(stream);
    TVXGameAdvSettings* settings = CloneAsAdventureSettings(replay.gameSettings);
    if (!settings)
        return g_iniInvalidIntegerError;

    settings->playDemo = 1;
    delete AsPersistent(g_editableGameSettings);
    g_editableGameSettings = settings;

    const char* error = RecreateSinglePlayerGame();
    if (error)
        return error;

    RecordedSingleGame* game = static_cast<RecordedSingleGame*>(CastObject(g_game, kSingleGameClassName));
    game->replayState = replay;
    game->InitializeGameFromSettings(g_editableGameSettings);
    game->replayState.Serialize(stream);
    game->ApplyFogDisable();
    SwitchToObserver(game);
    stream->Close();
    return nullptr;
}
}

ReplayTickRecord::ReplayTickRecord(const ReplayTickRecord& source)
    : commands(source.commands), time(source.time), tickMetadata(source.tickMetadata)
{
}

CommandReplayState::CommandReplayState()
    : nextTickIndex(0), savedTime(0), gameSettings(nullptr)
{
}

// Compiler gap: not proven equal to the original (different: 73 of 84 trials agree. First difference: call #1: original calls 0070aa80, rebuilt calls 0070ce14). The game runs the original machine code for this function.
CommandReplayState::~CommandReplayState()
{
    if (gameSettings)
    {
        delete gameSettings;
        gameSettings = nullptr;
    }
}

// Compiler gap: not proven equal to the original (different: 54 of 204 trials agree. First difference: call #1: original calls 00000017, rebuilt calls 0070ce14). The game runs the original machine code for this function.
void CommandReplayState::Serialize(CVXPersistStream* archive)
{
    unsigned int recordCount = tickRecords.size();
    archive->SerializeInt(&recordCount, "count");
    tickRecords.resize(recordCount, ReplayTickRecord());

    for (unsigned int recordIndex = 0; recordIndex < recordCount; ++recordIndex)
    {
        ReplayTickRecord& record = tickRecords[recordIndex];
        record.commands.Serialize(archive);
        archive->SerializeInt(&record.time, "tick_exec_time");
        archive->SerializeInt(&record.tickMetadata, "hash");
    }

    savedTime = g_game->commandTime;
    archive->SerializeInt(&savedTime, "saved_time");
}

TVXGameSettings* CommandReplayState::SerializeGameSettings(CVXPersistStream* archive)
{
    CVXPersistent* loaded = archive->SerializeObject(AsPersistent(gameSettings), "game_settings", 0);
    gameSettings = static_cast<TVXGameSettings*>(CastObject(loaded, kExtendedConfigurationTypeToken));
    return gameSettings;
}

ReplayTickRecord* CommandReplayState::GetCurrentTickRecord()
{
    return &tickRecords[nextTickIndex];
}

ReplayTickRecord* ReplayTickRecord::Assign(const ReplayTickRecord* source)
{
    for (int player = 0; player < 16; ++player)
        commands.commands[player] = source->commands.commands[player];
    commands.checksumState.slots = source->commands.checksumState.slots;
    commands.checksumState.threads = source->commands.checksumState.threads;
    commands.checksumState.pathfinder = source->commands.checksumState.pathfinder;
    commands.checksumState.exploration = source->commands.checksumState.exploration;
    commands.checksumState.scriptState = source->commands.checksumState.scriptState;
    commands.checksumState.netCommands = source->commands.checksumState.netCommands;
    commands.checksumState.extra = source->commands.checksumState.extra;
    commands.checksumState.ai = source->commands.checksumState.ai;
    time = source->time;
    tickMetadata = source->tickMetadata;
    return this;
}

const char* SaveCommandReplay(stl::string filename)
{
    CVXGame* game = static_cast<CVXGame*>(CastObject(g_game, g_cvxGameClassName));
    if (!game)
        return nullptr;

    ReplayArchive archive(new CVXPersistStreamSave);
    archive.Open(filename.data());
    archive.WriteHeader();
    game->replayState.SerializeGameSettings(archive.stream);
    game->replayState.Serialize(archive.stream);
    archive.stream->Close();
    return nullptr;
}

const char* LoadCommandReplay(const char* filename)
{
    ReplayArchive archive(new CVXPersistStreamLoad);
    archive.Open(filename);
    if (!archive.ReadHeader())
        return g_iniInvalidIntegerError;
    return StartReplay(archive.stream);
}

// Compiler gap: not proven equal to the original (different: 0 of 14 trials agree. First difference: original: return ; rebuilt: still running (a loop the original does not have, such as clearing a buffer it le). The game runs the original machine code for this function.
ReplayTickRecord::~ReplayTickRecord() = default;
