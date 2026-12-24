#pragma once
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"

class CFile;
class CVXPersistStream;
class CVXPersistent;

#pragma pack(push, 2)
class GameHashes : public CVXPersistent
{
public:
    virtual void Persist(CVXPersistStream* stream);
    GameHashes* Assign(const GameHashes* source);
    void Reset();
    const char* WriteReport(CFile* output);
    unsigned int GetCombinedHash();
    GameHashes()
        : slots(0),
          threads(0),
          pathfinder(0),
          exploration(0),
          scriptState(0),
          netCommands(0),
          extra(0),
          ai(0)
    {
    }
    GameHashes(const GameHashes& source)
        : CVXPersistent(source),
          slots(source.slots),
          threads(source.threads),
          pathfinder(source.pathfinder),
          exploration(source.exploration),
          scriptState(source.scriptState),
          netCommands(source.netCommands),
          extra(source.extra),
          ai(source.ai)
    {
    }

    unsigned int slots;
    unsigned int threads;
    unsigned int pathfinder;
    unsigned int exploration;
    unsigned int scriptState;
    unsigned int netCommands;
    unsigned int extra;
    unsigned int ai;
};
#pragma pack(pop)

void InitializeGameHashes();
void DestroyGameHashes();

extern const int kGameHashesVirtualBaseOffset;
extern const int* g_gameHashesVirtualBaseTable;
