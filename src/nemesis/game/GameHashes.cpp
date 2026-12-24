#include "game/GameHashes.h"

#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"

namespace
{
void SerializeHash(CVXPersistStream* stream, unsigned int& value, const char* tag)
{
    stream->SerializeInt(reinterpret_cast<int*>(&value), tag);
}
}

GameHashes* GameHashes::Assign(const GameHashes* source)
{
    slots = source->slots;
    threads = source->threads;
    pathfinder = source->pathfinder;
    exploration = source->exploration;
    scriptState = source->scriptState;
    netCommands = source->netCommands;
    extra = source->extra;
    ai = source->ai;
    return this;
}

void InitializeGameHashes()
{
    new (&g_gameHashes) GameHashes();
    atexit(DestroyGameHashes);
}

void DestroyGameHashes()
{
    g_gameHashes.~GameHashes();
}

void GameHashes::Reset()
{
    slots = 0;
    threads = 0;
    pathfinder = 0;
    exploration = 0;
    scriptState = 0;
    netCommands = 0;
    extra = 0;
    ai = 0;
}

void GameHashes::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "GameHashes");
    SerializeHash(stream, slots, "slots");
    SerializeHash(stream, threads, "threads");
    SerializeHash(stream, pathfinder, "pathfinder");
    SerializeHash(stream, exploration, "exploration");
    SerializeHash(stream, scriptState, "scriptstate");
    SerializeHash(stream, netCommands, "netcmds");
    SerializeHash(stream, extra, "extra");
    SerializeHash(stream, ai, "ai");
}

const char* GameHashes::WriteReport(CFile* output)
{
    char buffer[1024];
    const unsigned int combined = slots ^ threads ^ pathfinder ^ exploration ^ scriptState ^ netCommands ^ extra ^ ai;
    const int length = sprintf(buffer,
        "\n[HASHES]\nslots = %08x\nthreads = %08x\npathfinder = %08x\nexploration = %08x\n"
        "scriptstate = %08x\nnetcmds = %08x\nextrahash = %08x\naihash = %08x\n"
        "hashofthehashes = %08x\n\n[HASHHISTORY]\n",
        slots, threads, pathfinder, exploration, scriptState, netCommands, extra, ai, combined);
    return output->Write(buffer, length, nullptr);
}

unsigned int GameHashes::GetCombinedHash()
{
    return ai ^ extra ^ netCommands ^ scriptState ^ exploration ^ pathfinder ^ threads ^ slots;
}
