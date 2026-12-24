#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "game/CommandPump.h"
#include "game/GameSettings.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"

class CVXPersistStream;
struct CommandBuckets;
class ReplayTickRecord;
class TVXGameSettings;

#pragma pack(push, 2)
// One recorded tick of a replay: the sixteen player command lists with their checksums, the game time and tick metadata.
class ReplayTickRecord
{
public:
    ReplayTickRecord(const ReplayTickRecord& source);
    ReplayTickRecord* Assign(const ReplayTickRecord* source);
    ~ReplayTickRecord();
    ReplayTickRecord()
    {
    }

    CommandBuckets commands;
    unsigned int time;
    unsigned int tickMetadata;
};

// Command tick record vector, saved time, and owned game settings.
class CommandReplayState
{
public:
    CommandReplayState();
    ~CommandReplayState();
    void Serialize(CVXPersistStream* archive);
    TVXGameSettings* SerializeGameSettings(CVXPersistStream* archive);
    ReplayTickRecord* GetCurrentTickRecord();

    unsigned int nextTickIndex;
    int savedTime;
    stl::vector<ReplayTickRecord> tickRecords;
    TVXGameSettings* gameSettings;
};
#pragma pack(pop)

const char* SaveCommandReplay(stl::string filename);
const char* LoadCommandReplay(const char* filename);

extern int g_currentPersistenceVersion;
