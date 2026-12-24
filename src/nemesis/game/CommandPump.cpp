#include "game/CommandPump.h"

#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextBuffer.h"
#include "engine/Scriptable.h"
#include "game/CommandRegistry.h"
#include "game/CommandReplay.h"
#include "game/CommandSubmission.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/ScriptAI.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/InterfaceCommand.h"
#include "world/FireSmoke.h"
#include "world/MapObject.h"

#include "stl/list.h"

namespace
{
enum
{
    PlayerCommandBucketCount = 16,
    CommandDumpBufferSize = 1024
};

const unsigned int kCommandPlayerCount = 16;
const unsigned int kCommandHistoryCapacity = 1000;

void AccumulateCommandChecksum(const CVXCmdBase* command)
{
    g_commandChecksum = ((g_commandChecksum >> 31) | (g_commandChecksum << 1))
        ^ (static_cast<unsigned int>(command->commandTypeId) << 8) ^ command->player->playerIndex;
}

const int kSignedCommandPlayerCount = 16;
const unsigned int kCommandRecordMarker = 0x4d6f7264;

void LogCommand(CVXCmdBase* command)
{
    CVXCmdUI* ui = command ? static_cast<CVXCmdUI*>(command->CastTo(g_cmdUIClassName)) : nullptr;
    if (ui)
    {
        AppendFormattedStringToRing(&g_commandPumpLogRing,
            "CVXCmdPump::Tick() --- Cmd: %s\n", ui->commandDefinition->name.c_str());
    }
    else
    {
        AppendFormattedStringToRing(&g_commandPumpLogRing,
            "CVXCmdPump::Tick() --- CmdNotUI, idx: %d\n", command->commandTypeId);
    }
}

bool IsImmediate(CVXCmdBase* command)
{
    return command && command->CastTo(g_cvxCmdImmediateClassName);
}
}

void CommandBuckets::Serialize(CVXPersistStream* stream)
{
    checksumState.Persist(stream);
    unsigned int count;
    if (!stream->loading)
    {
        for (unsigned int playerIndex = 0; playerIndex < PlayerCommandBucketCount; ++playerIndex)
        {
            stl::list<CVXCmdBase*>& playerCommands = commands[playerIndex];
            {
                XmlTagScope scope(stream, "NetTick");
                count = static_cast<unsigned int>(playerCommands.size());
                stream->SerializeInt(&count, "size");
            }

            for (stl::list<CVXCmdBase*>::iterator entry = playerCommands.begin(); entry != playerCommands.end(); ++entry)
            {
                CVXCmdBase* command = *entry;
                g_commandCatalog->TransferIndexedObject(stream, &command);
            }
        }
        return;
    }

    CVXCmdBase* command = nullptr;
    for (unsigned int playerIndex = 0; playerIndex < PlayerCommandBucketCount; ++playerIndex)
    {
        {
            XmlTagScope scope(stream, "NetTick");
            stream->SerializeInt(&count, "size");
        }

        for (; count != 0; --count)
        {
            g_commandCatalog->TransferIndexedObject(stream, &command);
            commands[playerIndex].push_back(command);
        }
    }
}

const char* CommandBuckets::DumpCommands(CFile* output)
{
    char buffer[CommandDumpBufferSize];
    for (unsigned int playerIndex = 0; playerIndex < PlayerCommandBucketCount; ++playerIndex)
    {
        stl::list<CVXCmdBase*>& playerCommands = commands[playerIndex];
        int index = 0;
        for (stl::list<CVXCmdBase*>::iterator entry = playerCommands.begin();
             index < static_cast<int>(playerCommands.size()) && entry != playerCommands.end(); ++entry, ++index)
        {
            CVXCmdBase* command = *entry;
            int length = sprintf(buffer, "cmd%d = id(%d),player(%d)\n",
                index, command->commandTypeId, command->player->playerIndex);
            const char* error = output->Write(buffer, length, nullptr);
            if (error)
                return error;
        }
    }
    return nullptr;
}

CVXCmdPump::CVXCmdPump()
{
    processedCommandCount = 0;
}

CVXCmdPump::~CVXCmdPump()
{
    for (unsigned int playerIndex = 0; playerIndex < kCommandPlayerCount; ++playerIndex)
    {
        for (CVXCmdBase* command : localCommands.commands[playerIndex])
        {
            delete command;
        }
        for (CVXCmdBase* command : netCommands.commands[playerIndex])
        {
            delete command;
        }
        localCommands.commands[playerIndex].clear();
        netCommands.commands[playerIndex].clear();
    }
}

void CVXCmdPump::ReplayTick()
{
    CVXGame* game = g_game ? static_cast<CVXGame*>(g_game->CastTo(g_cvxGameClassName)) : nullptr;
    CommandReplayState& replay = game->replayState;
    if (replay.nextTickIndex >= replay.tickRecords.size())
    {
        g_game->OnPlayerJoined(0);
        g_game->VisitDirtyRegionMask();
        return;
    }

    ReplayTickRecord* record = replay.GetCurrentTickRecord();
    CVXBasicGame* replayGame = static_cast<CVXBasicGame*>(static_cast<CObject*>(game));
    unsigned int tick = replayGame->commandTime;
    if (replay.GetCurrentTickRecord()->time != tick)
        return;

    for (unsigned int playerIndex = 0; playerIndex < PlayerCommandBucketCount; ++playerIndex)
    {
        auto& commands = record->commands[playerIndex];
        for (auto position = commands.begin(); position != commands.end(); ++position)
        {
            CVXCmdBase* command = *position;
            bool immediate = command && command->CastTo(g_cvxCmdImmediateClassName);
            if (g_commandCatalog->FindRegistryPayload(command))
            {
                if (!immediate)
                    AccumulateCommandChecksum(command);
                ++g_replayedCommandsExecuted;
                command->Execute();
            }
            else
            {
                FormatSharedString("Skipped command %s\n", g_cmdBaseClassName);
            }
            ++processedCommandCount;
        }
    }
    ++replay.nextTickIndex;
}

// Compiler gap: not proven equal to the original (different: 34 of 41 trials agree. First difference: original makes 3 calls, rebuilt 4; the rebuilt also calls 0070ce14). The game runs the original machine code for this function.
void CVXCmdPump::Tick()
{
    AppendFormattedStringToRing(&g_commandPumpLogRing,
        "CVXCmdPump::Tick --- Time: %d\n", g_game->commandTime);
    CVXGame* game = g_game ? static_cast<CVXGame*>(g_game->CastTo(g_cvxGameClassName)) : nullptr;

    if (HasEnabledGameSettingsFlag())
    {
        AppendFormattedStringToRing(&g_commandPumpLogRing,
            "CVXCmdPump::Tick() --- YOU SHOULD NOT BE LOOKING AT THIS TEXT\n");
        for (int playerIndex = 0; playerIndex < kSignedCommandPlayerCount; ++playerIndex)
        {
            auto& bucket = netCommands.commands[playerIndex];
            while (!bucket.empty())
            {
                CVXCmdBase* command = bucket.front();
                bucket.pop_front();
                if (!g_commandCatalog->FindRegistryPayload(command))
                {
                    command->Execute();
                }
                ++processedCommandCount;
                delete command;
            }
        }
    }
    else
    {
        bool hadCommands = false;
        ReplayTickRecord record;
        for (int playerIndex = 0; playerIndex < kSignedCommandPlayerCount; ++playerIndex)
        {
            record.commands.commands[playerIndex] = netCommands.commands[playerIndex];
        }
        record.commands.checksumState.Assign(&netCommands.checksumState);

        for (int playerIndex = 0; playerIndex < kSignedCommandPlayerCount; ++playerIndex)
        {
            auto& bucket = netCommands.commands[playerIndex];
            if (!bucket.empty())
            {
                hadCommands = true;
            }
            while (!bucket.empty())
            {
                CVXCmdBase* command = bucket.front();
                bucket.pop_front();
                void* immediate = command ? command->CastTo(g_cvxCmdImmediateClassName) : nullptr;
                unsigned int accepted = g_commandCatalog->FindRegistryPayload(command);
                if (!immediate)
                {
                    if (accepted)
                    {
                        g_commandChecksum = ((g_commandChecksum >> 31) | (g_commandChecksum << 1))
                            ^ (static_cast<unsigned int>(command->commandTypeId) << 8)
                            ^ command->player->playerIndex;
                    }
                    LogCommand(command);
                    command->Execute();
                    ++processedCommandCount;
                }
                if (g_game->savedGameActionsEnabled)
                {
                    delete command;
                }
            }
        }

        if (hadCommands && !g_game->savedGameActionsEnabled)
        {
            record.time = g_game->commandTime;
            record.commands.checksumState.slots = g_mapObjectPositionChecksum;
            record.commands.checksumState.threads = g_gameHashesThreadManagerComponent;
            record.commands.checksumState.pathfinder = g_gameHashesThirdRecordedComponent;
            record.commands.checksumState.exploration = g_gameHashesFourthRecordedComponent;
            record.commands.checksumState.scriptState = g_gameHashesScriptExecutionComponent;
            record.commands.checksumState.netCommands = g_commandChecksum;
            record.commands.checksumState.extra = g_fireSmokePointConstructionAccumulator;
            record.commands.checksumState.ai = g_gameHashesEighthRecordedComponent;
            record.tickMetadata = kCommandRecordMarker;
            game->replayState.tickRecords.push_back(record);
        }
    }

    for (int playerIndex = 0; playerIndex < kSignedCommandPlayerCount; ++playerIndex)
    {
        auto& bucket = localCommands.commands[playerIndex];
        while (!bucket.empty())
        {
            CVXCmdBase* command = bucket.front();
            bucket.pop_front();
            QueueNetCommand(command);
        }
    }
}

void CVXCmdPump::QueueNetCommandFront(CVXCmdBase* command)
{
    if (IsImmediate(command))
    {
        LogCommand(command);
        command->Execute();
        ++processedCommandCount;
    }
    netCommands.commands[command->player->playerIndex].push_front(command);
}

void CVXCmdPump::QueueNetCommand(CVXCmdBase* command)
{
    if (IsImmediate(command))
    {
        LogCommand(command);
        command->Execute();
        ++processedCommandCount;
    }
    netCommands.commands[command->player->playerIndex].push_back(command);
}

void CVXCmdPump::QueueLocalCommand(CVXCmdBase* command)
{
    localCommands.commands[command->player->playerIndex].push_back(command);
}

void CVXCmdPump::FlushLocalCommands()
{
    for (unsigned int playerIndex = 0; playerIndex < kCommandPlayerCount; ++playerIndex)
    {
        stl::list<CVXCmdBase*>& commands = localCommands.commands[playerIndex];
        while (!commands.empty())
        {
            CVXCmdBase* command = commands.front();
            commands.pop_front();
            if (command && command->CastTo(g_cvxCmdImmediateClassName))
            {
                CVXCmdUI* uiCommand = static_cast<CVXCmdUI*>(command->CastTo(g_cmdUIClassName));
                if (uiCommand)
                {
                    AppendFormattedStringToRing(&g_commandPumpLogRing,
                        "CVXCmdPump::Tick() --- Cmd: %s\n", uiCommand->commandDefinition->name.c_str());
                }
                else
                {
                    AppendFormattedStringToRing(&g_commandPumpLogRing,
                        "CVXCmdPump::Tick() --- CmdNotUI, idx: %d\n", command->commandTypeId);
                }
                command->Execute();
                ++processedCommandCount;
            }
            netCommands.commands[command->player->playerIndex].push_back(command);
        }
    }
}

void CVXCmdPump::Serialize(CVXPersistStream* archive)
{
    PersistTagScope objectScope(archive, "CmdPump");
    localCommands.Serialize(archive);
    netCommands.Serialize(archive);
    XmlTagScope propertyScope(archive, "Property");
    archive->SerializeInt(&processedCommandCount, "cmdsprocessed");
}

void CVXCmdPump::SerializeCurrentPlayerCommands(CVXPersistStream* stream)
{
    const int playerIndex = g_game->currentPlayer - g_game->players;
    stl::list<CVXCmdBase*>& commands = localCommands.commands[playerIndex];
    for (auto entry = commands.begin(); entry != commands.end(); ++entry)
    {
        CVXCmdBase* command = *entry;
        g_commandCatalog->TransferIndexedObject(stream, &command);
    }
}

const char* CVXCmdPump::DumpCommands(CFile* output)
{
    char buffer[1024];
    int length = sprintf(buffer, "\n[CMDPUMP]\ncmdsprocessed = %08x\n", processedCommandCount);
    const char* error = output->Write(buffer, length, nullptr);
    if (error)
        return error;

    error = output->Write(g_localCommandDumpHeading, strlen(g_localCommandDumpHeading), nullptr);
    if (error)
        return error;
    error = localCommands.DumpCommands(output);
    if (error)
        return error;

    error = output->Write(g_netCommandDumpHeading, strlen(g_netCommandDumpHeading), nullptr);
    if (error)
        return error;
    return netCommands.DumpCommands(output);
}

// Compiler gap: not proven equal to the original (different: 161 of 165 trials agree. First difference: memory at 0x5c: original leaves 0x77500000, rebuilt leaves 0xb2dc0000). The game runs the original machine code for this function.
CommandBuckets::CommandBuckets(const CommandBuckets& source)
    : commands(source.commands), checksumState(source.checksumState)
{
}

void InitializeCommandExecutionHistory()
{
    new (&g_commandExecutionHistory) StringRing(kCommandHistoryCapacity);
    atexit(DestroyCommandExecutionHistory);
}

void DestroyCommandExecutionHistory()
{
    g_commandExecutionHistory.~StringRing();
}

CommandBuckets* CommandBuckets::Assign(const CommandBuckets* source)
{
    for (int player = 0; player < 16; ++player)
        commands[player] = source->commands[player];
    checksumState.slots = source->checksumState.slots;
    checksumState.threads = source->checksumState.threads;
    checksumState.pathfinder = source->checksumState.pathfinder;
    checksumState.exploration = source->checksumState.exploration;
    checksumState.scriptState = source->checksumState.scriptState;
    checksumState.netCommands = source->checksumState.netCommands;
    checksumState.extra = source->checksumState.extra;
    checksumState.ai = source->checksumState.ai;
    return this;
}
