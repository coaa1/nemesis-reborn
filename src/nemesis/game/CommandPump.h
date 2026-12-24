#pragma once
#include "stl/list.h"
#include "base/TextBuffer.h"
#include "game/CommandSubmission.h"
#include "game/GameHashes.h"
#include "resource/File.h"
#include "resource/PersistStream.h"

class CFile;
class CVXCmdBase;
class CVXPersistStream;
struct CommandBuckets;
class GameHashes;
struct PlayerCommandLists;
class StringRing;

#pragma pack(push, 2)
// The sixteen per-player command lists.
struct PlayerCommandLists
{
    stl::list<CVXCmdBase*>& operator[](unsigned int playerIndex)
    {
        return players[playerIndex];
    }
    const stl::list<CVXCmdBase*>& operator[](unsigned int playerIndex) const
    {
        return players[playerIndex];
    }

    stl::list<CVXCmdBase*> players[16];
};

// Sixteen player command lists with their synchronization hashes.
struct CommandBuckets
{
    void Serialize(CVXPersistStream* stream);
    const char* DumpCommands(CFile* output);
    CommandBuckets(const CommandBuckets& source);
    CommandBuckets* Assign(const CommandBuckets* source);
    CommandBuckets() {}
    stl::list<CVXCmdBase*>& operator[](unsigned int playerIndex)
    {
        return commands[playerIndex];
    }
    ~CommandBuckets()
    {
    }

    PlayerCommandLists commands;
    GameHashes checksumState;
};

// Owns pending and local commands.
class CVXCmdPump
{
public:
    CVXCmdPump();
    ~CVXCmdPump();
    void ReplayTick();
    void Tick();
    void QueueNetCommandFront(CVXCmdBase* command);
    void QueueNetCommand(CVXCmdBase* command);
    void QueueLocalCommand(CVXCmdBase* command);
    void FlushLocalCommands();
    void Serialize(CVXPersistStream* archive);
    void SerializeCurrentPlayerCommands(CVXPersistStream* stream);
    const char* DumpCommands(CFile* output);

    unsigned int processedCommandCount;
    CommandBuckets netCommands;
    CommandBuckets localCommands;
};

// Recorded command buckets, checksum state, game tick, and record marker.
class CommandTickRecord
{
public:

    PlayerCommandLists commands;
    GameHashes checksumState;
    unsigned int tick;
    unsigned int marker;
};
#pragma pack(pop)

void InitializeCommandExecutionHistory();
void DestroyCommandExecutionHistory();

extern const char* g_cvxCmdImmediateClassName;
extern const char* g_cmdUIClassName;
extern char g_netCommandDumpHeading[];
extern char g_localCommandDumpHeading[];
extern const char* g_cvxGameClassName;
extern unsigned int g_replayedCommandsExecuted;
extern StringRing g_commandExecutionHistory;
extern StringRing g_commandPumpLogRing;
extern unsigned int g_gameHashesThirdRecordedComponent;
extern unsigned int g_gameHashesFourthRecordedComponent;
extern unsigned int g_commandChecksum;
extern unsigned int g_gameHashesEighthRecordedComponent;
