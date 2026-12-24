#include "game/AdventureGame.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Object.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "game/Command.h"
#include "game/CommandReplay.h"
#include "game/Game.h"
#include "game/GameSettings.h"
#include "game/NamedQuery.h"
#include "game/Party.h"
#include "game/Query.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/TownHall.h"
#include "game/Unit.h"
#include "resource/FileCopy.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameMenu.h"
#include "ui/MapNoteMarker.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/RandomMapSettings.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"

namespace
{
void PlaceTransferredParty(CVXPartyList* state, CObject* destination)
{
    CVXArea* area = destination ? static_cast<CVXArea*>(destination->CastTo(g_areaClassName)) : nullptr;
    if (area)
    {
        state->PlacePartyOnMap(area, 0);
        return;
    }

    CVXTownHall* townHall = destination
        ? static_cast<CVXTownHall*>(destination->CastTo(g_townHallClassName))
        : nullptr;
    state->PlacePartyAroundObject(townHall);
}

const unsigned int kArchiveBlockSize = 4096;
const unsigned int kUnlimitedArchiveBlocks = static_cast<unsigned int>(-1);
const unsigned int kMapChangeWindowFlag = 0x400;
const int kMinimumGameSpeed = 1;
const int kMaximumGameSpeed = 100000;

void SaveMapState(CVXBasicGame& game)
{
    stl::string path = "AdvSave/";
    path += game.name;
    path += ".svg";
    CVXPersistStreamSave* archive = new CVXPersistStreamSave;
    archive->Open(path.c_str());
    archive->SerializeInt(&g_currentPersistenceVersion, "version");
    archive->SerializeLong(&game.mapLoadParameters.width, "sizex");
    archive->SerializeLong(&game.mapLoadParameters.height, "sizey");
    game.SerializeSimulationState(archive);
    archive->Close();
    delete archive;
}

const char* RestoreMapState(CVXBasicGame& game, const stl::string& mapName)
{
    stl::string path = "AdvSave/";
    path += mapName;
    path += ".svg";
    CVXPersistStreamLoad* archive = new CVXPersistStreamLoad;
    archive->Open(path.c_str());
    game.SelectMap(const_cast<char*>(mapName.c_str()));
    g_localizationMountState.MountLocalGameAndMapFolders(game.name.c_str());
    const char* error = MapLoadParameters::ParseXmlFile("CurrentMap/map.xml");
    if (error)
    {
        delete archive;
        return error;
    }
    archive->SerializeInt(&g_persistenceVersion, "version");
    archive->SerializeLong(&g_editableGameSettings->sizeX, "sizex");
    archive->SerializeLong(&g_editableGameSettings->sizeY, "sizey");
    g_editableGameSettings->configurationValue = 1;
    game.InitializeMap(const_cast<char*>(mapName.c_str()), 1, 0, game.season, nullptr);
    game.SerializeSimulationState(archive);
    game.CreateGameInterface();
    g_editableGameSettings->configurationValue = 0;
    archive->Close();
    delete archive;
    return nullptr;
}

const char kAdventureSavePrefix[] = "AdvSave/";
const unsigned int SaveArchiveBlockSize = 4096;
const unsigned int UnlimitedArchiveBlocks = ~0u;
constexpr unsigned int kCenterViewOnParty = 1;
const unsigned int ProjectionScale = 181;
const unsigned int ProjectionShift = 8;
const unsigned int kStatisticsIntervalMilliseconds = 1000;
const unsigned int kFrameRateScale = 100;
const int kAdventureTickDuration = 150;
const int MapChangeCounterVersion = 102;
const unsigned int PartyMemberFlag = 0x80000;
typedef stl::deque<unsigned short> HandleQueue;

HandleQueue::iterator FindHandle(HandleQueue& handles, unsigned short handle)
{
    HandleQueue::iterator position = handles.begin();
    for (int remaining = handles.end() - position; remaining > 0; --remaining, ++position)
    {
        if (*position == handle)
            return position;
    }
    return handles.end();
}
}

const char* CVXGameAdv::GetClassName()
{
    return g_cvxGameAdvClassName;
}

void* CVXGameAdv::CastTo(const char* className)
{
    if (className == g_cvxGameAdvClassName)
    {
        return this;
    }
    return CVXGame::CastTo(className);
}

const char* CVXGameAdv::MountGameArchive(char* name)
{
    const char* error = CVXGame::MountGameArchive(name);
    if (error)
        return error;
    CBFHP* archive = new CBFHP(nullptr, 1);
    if (!archive)
        return g_outOfMemoryError;
    error = g_scriptObjectLifecycleSuppressed
        ? archive->OpenFile("currentadv.bfhp")
        : archive->CreateFromFileReference("currentadv.bfhp", kArchiveBlockSize, kUnlimitedArchiveBlocks);
    if (error)
        return error;
    adventureSaveArchive = new CHPFS(archive);
    RegisterFileService("AdvSave/", adventureSaveArchive, 0);
    return nullptr;
}

int CVXGameAdv::UnmountGameArchive()
{
    UnregisterFileService(kAdventureSavePrefix);
    if (adventureSaveArchive)
    {
        delete adventureSaveArchive;
        adventureSaveArchive = nullptr;
    }
    return CVXGame::UnmountGameArchive();
}

const char* CVXGameAdv::InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects, int unusedInterfaceOption, RandomMapSettings* randomMapSettings)
{
    return CVXGame::InitializeMap(selectedMapName, unusedLoadOption, initializeObjects, unusedInterfaceOption, randomMapSettings);
}

const char* CVXGameAdv::SaveGameArchive(const char* filename)
{
    CBFHP* archive = new CBFHP(nullptr, 1);
    if (!archive)
        return g_outOfMemoryError;
    if (archive->CreateFromFileReference(filename, SaveArchiveBlockSize, UnlimitedArchiveBlocks))
        return g_outOfMemoryError;

    CHPFS* fileSystem = new CHPFS(archive);
    RegisterFileService(kAdventureSaveGamePrefix, fileSystem, 0);

    stl::string path(kAdventureSaveGamePrefix);
    path += filename;
    const char* error = CVXGame::SaveGameArchive(path.c_str());
    if (!error)
    {
        adventureSaveArchive->backend->CompactStep();
        adventureSaveArchive->backend->Flush();
        error = CopyFileContents("AdvSaveGame/currentadv.bfhp", "currentadv.bfhp");
    }
    if (error)
        return error;

    UnregisterFileService(kAdventureSaveGamePrefix);
    delete fileSystem;
    return nullptr;
}

const char* CVXGameAdv::ImportGameSettingsFromArchive(const char* filename)
{
    CBFHP* archive = new CBFHP(nullptr, 1);
    if (!archive)
        return g_outOfMemoryError;
    if (archive->OpenFile(filename))
        return g_outOfMemoryError;

    CHPFS* fileSystem = new CHPFS(archive);
    RegisterFileService(kAdventureSaveGamePrefix, fileSystem, 0);

    stl::string path(kAdventureSaveGamePrefix);
    path += filename;
    const char* error = CopyFileContents("currentadv.bfhp", "AdvSaveGame/currentadv.bfhp");
    if (error)
        return error;
    error = CVXGame::ImportGameSettingsFromArchive(path.c_str());
    if (error)
        return error;

    UnregisterFileService(kAdventureSaveGamePrefix);
    delete fileSystem;
    return nullptr;
}

void CVXGameAdv::ApplyMapTransferState()
{
    if (g_namedObjectQueryRegistry)
    {
        CVXGroupQuery* query;
        if (g_namedObjectQueryRegistry->ResolveActiveName(&query, transferDestinationName) == 0)
        {
            ScriptObjectList destinations(*query->GetResults());
            CObject* destination = destinations.objectIds.empty()
                ? static_cast<CObject*>(query)
                : static_cast<CObject*>(static_cast<CVXMapObj*>(ResolveHandle(destinations.objectIds.front())));
            PlaceTransferredParty(mapTransferState, destination);
        }
    }

    delete mapTransferState;
    mapTransferState = nullptr;
}

void CVXGameAdv::RestoreSelection(unsigned int centerView)
{
    CVXBasicGame& game = static_cast<CVXBasicGame&>(static_cast<CObject&>(*this));
    g_userInput->ClearSelection(1u);
    for (auto handle = game.party.objectIds.begin(); handle != game.party.objectIds.end(); ++handle)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*handle));
        g_userInput->AddToSelection(object, 1);
    }
    if (!centerView)
        return;

    unsigned int count = game.party.objectIds.size();
    unsigned int sumX = 0;
    unsigned int sumY = 0;
    if (count)
    {
        for (auto handle = game.party.objectIds.begin(); handle != game.party.objectIds.end(); ++handle)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*handle));
            if (!object)
            {
                --count;
                continue;
            }

            Point32 temporary;
            Point32* position = object->GetTargetPosition(&temporary);
            sumX += position->x;
            sumY += position->y;
        }
        if (count)
        {
            sumX /= count;
            sumY /= count;
        }
    }

    Point32 position(static_cast<int>(sumX), static_cast<int>(sumY));
    unsigned int height = g_world->SampleHeight(&position);
    position.y = (static_cast<int>(sumY * ProjectionScale) >> ProjectionShift) - height;
    g_mapView->CenterOn(position.x, position.y, 0);
}

const char* CVXGameAdv::ChangeMap(const stl::string* name)
{
    g_uiRootWindow->ModifyFlags(kMapChangeWindowFlag, 0, 0);
    mapTransferState = new CVXPartyList;
    mapTransferState->StorePartyBeforeMapChange();
    CVXBasicGame& game = *this;
    game.party.objectIds.clear();
    if (game.mapNames.find(*name) == game.mapNames.end())
        return g_variantSelectionError;
    SaveMapState(game);
    if (stl::find(savedMapNames.begin(), savedMapNames.end(), game.name) == savedMapNames.end())
        savedMapNames.push_back(game.name);
    const int previousSpeed = game.gameTime.gameSpeed;
    if (const char* error = game.ReleaseGameState())
        return error;
    if (game.nextseason)
        game.season = game.nextseason;
    const char* loadError = nullptr;
    if (stl::find(savedMapNames.begin(), savedMapNames.end(), *name) == savedMapNames.end())
        loadError = game.InitializeMap(const_cast<char*>(name->c_str()), 1, 1, game.season, nullptr);
    else if (const char* error = RestoreMapState(game, *name))
        return error;
    game.gameTime.gameSpeed = stl::min(stl::max(previousSpeed, kMinimumGameSpeed), kMaximumGameSpeed);
    g_userInput->GetSelection()->Clear();
    g_userInput->ClearSelection(0);
    ApplyMapTransferState();
    RestoreSelection(1);
    CreateCurrentMapNoteMarkers();
    game.activeMapState = 1;
    g_inputUnlockTick = game.gameTime.gameTime + 1;
    ++mapChangeMarker;
    return loadError;
}

CVXGameAdv::CVXGameAdv()
    : CVXBasicGame(), CVXGame(), transferDestinationName(), savedMapNames()
{
    transferDestinationName = kEmptyTextLiteral;
    mapTransferState = nullptr;
    adventureSaveArchive = nullptr;
    mapChangeMarker = 0;
}

// Compiler gap: not proven equal to the original (different: 68 of 72 trials agree. First difference: call #5 to 0070aa80: stack argument 1 is 0x282ff in the original, 0x1001c000 in the rebuilt). The game runs the original machine code for this function.
CVXGameAdv::~CVXGameAdv()
{
    delete adventureSaveArchive;
    adventureSaveArchive = nullptr;
}

const char* CVXGameAdv::InitializeGameFromSettings(TVXBasicGameSettings* settings)
{
    ScenarioSettings& scenario = settings->scenario;
    if (scenario.startPlayer < 16)
        scenario.userInterface = settings->players[scenario.startPlayer].race;

    const char* error = CVXGame::InitializeGameFromSettings(settings);
    if (error)
        return error;

    mapTransferState = nullptr;
    if (!settings->IsLoadingSavedGame())
        g_mapView->CenterOn(mapLoadParameters.startX, mapLoadParameters.startY, 0);
    return nullptr;
}

const char* CVXGameAdv::EndGame()
{
    delete mapTransferState;
    mapTransferState = nullptr;
    return CVXGame::EndGame();
}

const char* CVXGameAdv::Update()
{
    if (const char* error = CVXGame::Update())
    {
        return error;
    }
    unsigned int before = gameTime.gameTime;
    unsigned int now = g_keyboardInput->GetEventStamp();
    gameTime.Update(now);
    if (gameTime.currentTime >= gameTime.tickEnd)
    {
        gameTime.BeginTick(kAdventureTickDuration, 0);
        commandPump.Tick();
    }
    gameStatistics.GetActivePlayerStatistics(currentPlayer - players)->duration += gameTime.gameTime - before;
    if (now > lastprinttime + kStatisticsIntervalMilliseconds)
    {
        FPS = (frame * kFrameRateScale * kStatisticsIntervalMilliseconds
            - lastprintframe * kFrameRateScale * kStatisticsIntervalMilliseconds) / (now - lastprinttime);
        sprintf(g_fpsStatusText, "FPS: %d.%02d Mem: %d K Tick: %d",
            FPS / kFrameRateScale, FPS % kFrameRateScale, g_displayedMemoryBytes >> 10,
            gameTime.gameTimeTickEnd - gameTime.gameTimeTickStart);
        g_performanceStatisticsTextLine->SetText(g_showFpsStatus ? g_fpsStatusText : kEmptyTextLiteral);
        lastprinttime = now;
        lastprintframe = frame;
    }
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 8 of 99 trials agree. First difference: call #1: original calls 00404960, rebuilt calls 005768b0). The game runs the original machine code for this function.
void CVXGameAdv::CapturePartyAndApplyTransfer(stl::string transferText)
{
    mapTransferState = new CVXPartyList;
    mapTransferState->StorePartyBeforeMapChange();
    party.objectIds.clear();
    transferDestinationName = transferText;
    ApplyMapTransferState();
    RestoreSelection(kCenterViewOnParty);
}

void CVXGameAdv::StoreTransferTextAndRequestMap(const stl::string* mapName, stl::string transferText)
{
    transferDestinationName = transferText;
    RequestMapChange(*mapName);
}

void CVXGameAdv::SerializeGameState(CVXPersistStream* stream)
{
    unsigned int count;
    {
        PersistTagScope maps(stream, "maps");
        {
            XmlTagScope properties(stream, "properties");
            if (!stream->loading)
            {
                count = savedMapNames.size();
                stream->SerializeInt(reinterpret_cast<int*>(&count), "count");
            }
            else
            {
                stream->SerializeInt(reinterpret_cast<int*>(&count), "count");
                savedMapNames.clear();
            }
        }

        stl::list<stl::string>::iterator name = savedMapNames.begin();
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope object(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeString(&*name, "map");
            }
            else
            {
                stl::string loaded;
                DoNothing();
                stream->SerializeString(&loaded, "map");
                savedMapNames.push_back(loaded);
            }
            ++name;
        }
    }

    if (stream->loading && static_cast<unsigned int>(g_persistenceVersion) < MapChangeCounterVersion)
        mapChangeMarker = 0;
    else
        stream->SerializeLong(&mapChangeMarker, "mapchangecounter");
    CVXGame::SerializeGameState(stream);
}

void CVXGameAdv::PersistCurrentAdventure(CVXPersistStream* stream)
{
    if (!stream->loading)
    {
        adventureSaveArchive->backend->Flush();
    }
    PersistFileContents(stream, "currentadv.bfhp");
}

void CVXGameAdv::AddPartyUnit(CVXUnit* unit)
{
    if (!unit)
        return;

    unit->dwFlags |= PartyMemberFlag;
    if (unit->spatialCell)
        unit->spatialCell->objectFlags |= PartyMemberFlag;

    unsigned short handle = unit->Handle;
    HandleQueue& members = party.objectIds;
    if (FindHandle(members, handle) == members.end())
        members.push_back(handle);
}

void CVXGameAdv::RemovePartyUnit(CVXUnit* unit)
{
    if (!unit)
        return;

    HandleQueue& members = party.objectIds;
    HandleQueue::iterator found = FindHandle(members, unit->Handle);
    if (found != members.end())
        members.erase(found);

    unit->dwFlags &= ~PartyMemberFlag;
    if (unit->spatialCell)
        RecalculateSpatialCellFlags(unit->spatialCell);
}

void CVXGameAdv::OnPlayerJoined(int playerId)
{
    CVXGame::OnPlayerJoined(0);
    SetPaused(1);
}

void CVXGameAdv::OnPlayerLeft(int playerId)
{
    CVXGame::OnPlayerLeft(0);
    SetPaused(0);
}

void CVXGameAdv::OnPlayerDefeated(int playerId)
{
    CVXGame::OnPlayerDefeated(0);
    SetPaused(!IsPaused());
}
