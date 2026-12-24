#include "game/Game.h"

#include "app/Application.h"
#include "app/GameSession.h"
#include "app/LaunchOptions.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/StandardString.h"
#include "base/Strings.h"
#include "editor/DefaultTool.h"
#include "editor/ItemDefinitionEditor.h"
#include "editor/MapEditorGame.h"
#include "editor/NoteProperties.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptPersistenceContext.h"
#include "engine/ScriptRegistry.h"
#include "engine/Sequence.h"
#include "engine/ThreadManager.h"
#include "game/AI.h"
#include "game/AdventureArea.h"
#include "game/AdventureGame.h"
#include "game/ArmySquad.h"
#include "game/Barrack.h"
#include "game/Building.h"
#include "game/CFBManager.h"
#include "game/Catapult.h"
#include "game/ClassPlayerAreaQuery.h"
#include "game/Command.h"
#include "game/CommandPump.h"
#include "game/CommandRegistry.h"
#include "game/CommandReplay.h"
#include "game/CommandSubmission.h"
#include "game/DestinationLock.h"
#include "game/Druid.h"
#include "game/FlyingUnit.h"
#include "game/Formation.h"
#include "game/GameOptions.h"
#include "game/GameSettings.h"
#include "game/GameSoundManager.h"
#include "game/Gate.h"
#include "game/Ghost.h"
#include "game/GlobalSpells.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ItemHolder.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/NamedQuery.h"
#include "game/Outpost.h"
#include "game/Party.h"
#include "game/PlayerBonus.h"
#include "game/PlayerProfile.h"
#include "game/PlayerScripts.h"
#include "game/PlayerState.h"
#include "game/Projectile.h"
#include "game/Query.h"
#include "game/RelationshipQuery.h"
#include "game/Sacrifice.h"
#include "game/ScriptAI.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptClass.h"
#include "game/ScriptFeedback.h"
#include "game/ScriptMap.h"
#include "game/ScriptNotes.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjects.h"
#include "game/ScriptPlayers.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/ScriptSquads.h"
#include "game/Settlement.h"
#include "game/SettlementQuery.h"
#include "game/Ship.h"
#include "game/SightQuery.h"
#include "game/SinglePlayerGame.h"
#include "game/Squad.h"
#include "game/Tavern.h"
#include "game/Teleport.h"
#include "game/TownHall.h"
#include "game/Unit.h"
#include "game/Wagon.h"
#include "game/WaitManager.h"
#include "game/Warehouse.h"
#include "graphics/Bitmap.h"
#include "graphics/Palette.h"
#include "network/TcpNetworkSession.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/IdValueRegistry.h"
#include "resource/NativeFile.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/ShadowFile.h"
#include "resource/TranslatedFileSystem.h"
#include "resource/XmlParser.h"
#include "ui/AmbientSoundController.h"
#include "ui/BasicGame.h"
#include "ui/ConversationWindow.h"
#include "ui/GameControlLoader.h"
#include "ui/GameMenu.h"
#include "ui/GlobalSpellsVisible.h"
#include "ui/InfoBar.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/MiniMapWindow.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/MinimapTerrainRenderer.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotificationManager.h"
#include "ui/OptionsDialog.h"
#include "ui/ScriptConversation.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/ExplorationMap.h"
#include "world/FireSmoke.h"
#include "world/Fog.h"
#include "world/MapFileCodec.h"
#include "world/MapMetadata.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/Path.h"
#include "world/Pathfinder.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapSettings.h"
#include "world/SmartPathfinder.h"
#include "world/SmartPathfinderBuilder.h"
#include "world/TerrainDefinition.h"
#include "world/TerrainView.h"
#include "world/World.h"

#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"

namespace
{
enum class PersistentClassId : unsigned short
{
    HandleObject = 0xb,
    DestinationLock = 0xc,
    RetryPath = 0xd,
    CooperativePath = 0xe,
    SimplePath = 0xf,
    Unit = 0x10,
    Decoration = 0x11,
    ScriptObject = 0x12,
    Building = 0x13,
    Barrack = 0x14,
    Hero = 0x15,
    Holder = 0x16,
    ItemHolder = 0x17,
    Outpost = 0x18,
    GroupQuery = 0x19,
    NamedObjectQuery = 0x1a,
    Settlement = 0x1b,
    TownHall = 0x1c,
    Wagon = 0x1d,
    Warehouse = 0x1e,
    ItemPointCommand = 0x1f,
    VoidCommand = 0x20,
    PointCommand = 0x21,
    ObjectCommand = 0x22,
    ItemObjectCommand = 0x23,
    ArrowShot = 0x24,
    Feedback = 0x25,
    Formation = 0x26,
    Area = 0x27,
    AdventureArea = 0x28,
    Druid = 0x29,
    MapObject = 0x2a,
    ClassPlayerAreaQuery = 0x2b,
    SetOperationQuery = 0x2c,
    SettlementBuildingsQuery = 0x2d,
    SettlementUnitsQuery = 0x2e,
    PlayerFlagsQuery = 0x2f,
    RectangleFilteredQuery = 0x30,
    AlternateComplexQuery = 0x31,
    ObjectsInSightQuery = 0x32,
    AttachedUnitsQuery = 0x33,
    PartyQuery = 0x34,
    ObjectQuery = 0x35,
    FireSmoke = 0x36,
    FireSmokePoint = 0x37,
    Gate = 0x38,
    Ship = 0x39,
    Tavern = 0x3a,
    Teleport = 0x3b,
    Ghost = 0x3c,
    Army = 0x3d,
    AI = 0x3e,
    Squad = 0x3f,
    GlobalSpells = 0x40,
    Fog = 0x41,
    ExplorationMap = 0x42,
    AIHelper = 0x43,
    TilePathfinder = 0x44,
    SmartPathfinder = 0x45,
    SettingsReader = 0x46,
    CompactConfiguration = 0x47,
    ExtendedConfiguration = 0x48,
    DerivedExtendedConfiguration = 0x49,
    AlternateExtendedConfiguration = 0x4a,
    MultiplayerSettings = 0x4b,
    ConversationFeedback = 0x4c,
    Item = 0x4d,
    Sacrifice = 0x4e,
    SequenceManager = 0x4f,
    Sequence = 0x50,
    PlayerBonus = 0x51,
    FlyingUnit = 0x52,
    ConversationFeedbackManager = 0x53,
    TeamStatus = 0x54,
    Catapult = 0x55,
    CatapultShot = 0x56,
    PlayerScripts = 0x57,
    ProtectiveSacrifice = 0x58,
};

void RegisterInlinedPersistentClass(PersistentClassId id, const char* name, void* (__cdecl* factory)())
{
    IdValueRegistry& registry = *g_persistentClassRegistry;
    const unsigned short classId = static_cast<unsigned short>(id);
    registry.classIds[name] = classId;
    ClassRegistration& registration = registry.factories[classId];
    registration.name = name;
    registration.factory = factory;
    ++registry.registrationCount;
}

enum
{
    ArchiveOpenPreferred = 0x43,
    ArchiveOpenFallback = 0x41,
    ArchiveShadowBlockSize = 1024,
    InventoryCallbacksExcluded = 0x08000000
};

Logger* GetGameLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

constexpr short kHelpOverlayBottomMargin = 80;
constexpr int kDefaultBitmapMode = -1;

void LogProblem(const char* message)
{
    if (!g_logger)
        g_logger = new Logger;
    if (!g_logger->reportInvalidThread)
        return;
    LogFormatted(g_logger, "\r\n ");
    LogFormattedWithContinuationPrefix(g_logger, message);
}

const unsigned short kInvalidObjectId = 0xffff;
const unsigned int kGameInputFlag = 0x400;
const unsigned int kAllObjectFlags = ~0u;
const int kSpatialCellSize = 256;
const unsigned int kSpatialRowCells = 128;
const int kPartiallyOverlappingCell = 1;
const int kFullyOverlappingCell = 2;
const int kFirstStartupPalettePlayer = 15;
const int kSecondStartupPalettePlayer = 14;

bool RunInventoryCallbacksInArea(World* world, RectangleArea& area)
{
    Rect32 scanBounds;
    area.CopyViewBounds(&scanBounds);
    scanBounds.Intersect(&world->bounds);
    const int left = scanBounds.left / kSpatialCellSize;
    const int right = scanBounds.right / kSpatialCellSize;
    const unsigned int lastRow = static_cast<unsigned int>(scanBounds.bottom / kSpatialCellSize);
    for (unsigned int row = static_cast<unsigned int>(scanBounds.top / kSpatialCellSize); row <= lastRow; ++row)
    {
        const int top = static_cast<int>(row * kSpatialCellSize);
        Rect32 cellBounds(left * kSpatialCellSize, top, (left + 1) * kSpatialCellSize, top + kSpatialCellSize);
        for (int column = left; column <= right; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowCells + column];
            if (cell.objectFlags & kAllObjectFlags)
            {
                const int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartiallyOverlappingCell || overlap == kFullyOverlappingCell)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartiallyOverlappingCell && !object->position.IsInside(&area.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & kAllObjectFlags) && !RunEligibleObjectInventoryCallbacks(object))
                        {
                            return false;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
    return true;
}

unsigned int PackRgb555(unsigned int color)
{
    const unsigned int channelMask = 0xff;
    const unsigned int redShift = 16;
    const unsigned int greenShift = 8;
    const unsigned int precisionReduction = 3;
    const unsigned int packedRedShift = 10;
    const unsigned int packedGreenShift = 5;
    const unsigned int red = ((color >> redShift) & channelMask) >> precisionReduction;
    const unsigned int green = ((color >> greenShift) & channelMask) >> precisionReduction;
    const unsigned int blue = (color & channelMask) >> precisionReduction;
    return (red << packedRedShift) + (green << packedGreenShift) + blue;
}

constexpr unsigned int kInventoryCallbacksExcluded = 0x08000000;

CVXScriptObj* AsScriptObject(CObject* object)
{
    return object ? static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName)) : nullptr;
}

void LogGameResourceMessage(const char* message)
{
    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), message);
    }
}

enum SavedGameType
{
    AdventureGame = 1,
    SingleGame = 2,
    MultiplayerGame = 3
};

const int SaveGameMagic = 0x76787367;

TVXBasicGameSettings* CreateSettingsForLoad(unsigned int gameType)
{
    if (gameType == SingleGame)
    {
        return new SessionGameConfiguration(true);
    }
    if (gameType == AdventureGame)
    {
        return new TVXGameAdvSettings(true);
    }
    throw g_iniInvalidIntegerError;
}

const char* const GameSignature = "VXGAME";
const int PersistLoading = 1;

void DestroyCommands(CommandBuckets& buckets)
{
    const unsigned int playerCount = 16;
    for (unsigned int playerIndex = 0; playerIndex < playerCount; ++playerIndex)
    {
        stl::list<CVXCmdBase*>& commands = buckets[playerIndex];
        while (!commands.empty())
        {
            CVXCmdBase* command = commands.front();
            commands.pop_front();
            delete command;
        }
    }
}

// Kept out of line: the original tests the stream for null before deleting it, a test the optimizer would drop here.
__declspec(noinline) void DeleteSaveStream(CVXPersistStream* stream)
{
    delete stream;
}

// Owns the stream a saved game is written to and deletes it when saving is over.
struct SaveStreamOwner
{
    explicit SaveStreamOwner(CVXPersistStreamSave* value) : stream(value)
    {
    }

    ~SaveStreamOwner()
    {
        DeleteSaveStream(stream);
    }

    CVXPersistStreamSave* stream;
};

// Owns the stream a saved game is read from and deletes it when loading is over.
struct LoadStreamOwner
{
    explicit LoadStreamOwner(CVXPersistStreamLoad* value) : stream(value)
    {
    }

    ~LoadStreamOwner()
    {
        DeleteSaveStream(stream);
    }

    CVXPersistStreamLoad* stream;
};
}

void InitializePersistentClassRegistry()
{
    g_persistentClassRegistry = new IdValueRegistry;
    RegisterInlinedPersistentClass(PersistentClassId::HandleObject,
        g_classNameCHandleObject, CreateHandleObject);
    RegisterInlinedPersistentClass(PersistentClassId::DestinationLock,
        g_cvxDestLockClassName, CreateHandleObjectWithLayeredVirtualBases);
    RegisterInlinedPersistentClass(PersistentClassId::RetryPath,
        kRetryPathClassName, CreatePathRetry);
    RegisterInlinedPersistentClass(PersistentClassId::CooperativePath,
        kCooperativePathClassName, CreatePathCoop);
    RegisterInlinedPersistentClass(PersistentClassId::SimplePath,
        g_cvxsPathClassName, CreateSPath);
    RegisterInlinedPersistentClass(PersistentClassId::Unit,
        g_unitClassName, CreateMapObjectWithContainersAndSentinels);
    RegisterInlinedPersistentClass(PersistentClassId::Decoration,
        g_decorObjectClassName, CreateMapObjectWithAdditionalDispatchLayer);
    RegisterInlinedPersistentClass(PersistentClassId::ScriptObject,
        g_scriptObjClassName, CreateScriptObj);
    RegisterInlinedPersistentClass(PersistentClassId::Building,
        g_cvxBarrackClassName, CreateBuildingWithReservedNameBuffer);
    RegisterInlinedPersistentClass(PersistentClassId::Barrack,
        g_buildingClassName, CreateBarrack);
    RegisterInlinedPersistentClass(PersistentClassId::Hero,
        g_heroClassName, CreateHero);
    RegisterInlinedPersistentClass(PersistentClassId::Holder,
        g_holderClassName, CreateHolder);
    RegisterInlinedPersistentClass(PersistentClassId::ItemHolder,
        g_cvxItemHolderClassName, CreateItemHolder);
    RegisterInlinedPersistentClass(PersistentClassId::Outpost,
        g_outpostClassName, CreateBuildingVariantWithReservedNameBuffer);
    RegisterInlinedPersistentClass(PersistentClassId::GroupQuery,
        g_groupQueryClassName, CreateGroupQuery);
    RegisterInlinedPersistentClass(PersistentClassId::NamedObjectQuery,
        g_namedObjQueryClassName, CreateNamedObjQuery);
    RegisterInlinedPersistentClass(PersistentClassId::Settlement,
        kSettlementRuntimeClassName, CreateSettlement);
    RegisterInlinedPersistentClass(PersistentClassId::TownHall,
        g_townHallClassName, CreateTownHall);
    RegisterInlinedPersistentClass(PersistentClassId::Wagon,
        g_cvxWagonClassName, CreateWagon);
    RegisterInlinedPersistentClass(PersistentClassId::Warehouse,
        g_warehouseClassName, CreateWarehouse);
    RegisterInlinedPersistentClass(PersistentClassId::ItemPointCommand,
        kItemPointCommandClassName, CreateCVXCmdItemPt);
    RegisterInlinedPersistentClass(PersistentClassId::VoidCommand,
        g_cvxCmdVoidClassName, CreateCVXCmdVoid);
    RegisterInlinedPersistentClass(PersistentClassId::PointCommand,
        g_cvxCmdPointClassName, CreateCVXCmdPoint);
    RegisterInlinedPersistentClass(PersistentClassId::ObjectCommand,
        g_cvxCmdObjectClassName, CreateCVXCmdObject);
    RegisterInlinedPersistentClass(PersistentClassId::ItemObjectCommand,
        kItemObjectCommandClassName, CreateCVXCmdItemObject);
    RegisterInlinedPersistentClass(PersistentClassId::ArrowShot,
        g_cvxArrowShotClassName, CreateCVXArrowShot);
    RegisterInlinedPersistentClass(PersistentClassId::Feedback,
        kFeedbackRuntimeClassName, CreateCVXFeedback);
    RegisterInlinedPersistentClass(PersistentClassId::Formation,
        g_cvxFormObjClassName, CreateCVXFormObj);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Area),
        g_areaClassName, CreateCVXArea);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::AdventureArea),
        kAdventureAreaClassName, CreateAdvArea);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Druid),
        g_cvxDruidClassName, CreateDruid);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::MapObject),
        kMapObjectClassToken, CreateMapObjectWithBaseDispatch);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ClassPlayerAreaQuery),
        g_classPlayerAreaQueryClassName, CreateClassPlayerAreaQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::SetOperationQuery),
        g_setOpQueryClassName, CreateCVXSetOpQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::SettlementBuildingsQuery),
        g_buildingsInSettlementQueryClassName, CreateCVXBuildingsInSettlementQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::SettlementUnitsQuery),
        g_unitsInSettlementQueryClassName, CreateCVXUnitsInSettlementQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::PlayerFlagsQuery),
        g_playerFlagsQueryClassName, CreateCVXPlayerFlagsQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::RectangleFilteredQuery),
        kRectangleFilteredQueryTypeName, CreateThreadableWithNestedVirtualBaseAndText);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::AlternateComplexQuery),
        kAlternateComplexQueryTypeName, CreateThreadableWithObjectListAndText);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ObjectsInSightQuery),
        g_objsInSightQueryClassName, CreateCVXObjsInSightQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::AttachedUnitsQuery),
        g_attachedUnitsQueryClassName, CreateCVXAttachedUnitsQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::PartyQuery),
        g_partyQueryClassName, CreatePartyQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ObjectQuery),
        g_objQueryClassName, CreateObjQuery);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::FireSmoke),
        g_cvxFireSmokeClassName, CreateFireSmoke);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::FireSmokePoint),
        kFireSmokePointClassName, CreateFireSmokePoint);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Gate),
        kGateRuntimeClassName, CreateGate);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Ship),
        g_cvxShipClassName, CreateShip);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Tavern),
        kTavernRuntimeClassName, CreateTavern);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Teleport),
        g_teleportClassName, CreateTeleportForLoading);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Ghost),
        g_cvxGhostClassName, CreateGhost);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Army),
        g_cvxArmyClassName, CreateArmy);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::AI),
        kAiRuntimeClassName, CreateAI);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Squad),
        g_squadClassName, AllocatePairedObjectListsWithThreadState);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::GlobalSpells),
        kGlobalSpellsClassToken, CreateGlobalSpells);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Fog),
        g_fogClassName, AllocateVisibleRadialMaskContainer);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ExplorationMap),
        kThreadableRuntimeClassToken, CreateExplorationMap);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::AIHelper),
        g_cvxAIHelperClassName, CreateAIHelper);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::TilePathfinder),
        kTilePathfinderTypeName, CreateTilePathfinder);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::SmartPathfinder),
        g_smartPathfinderClassName, CreateSmartPathfinder);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::SettingsReader),
        kSettingsReaderTypeToken, AllocateGameSettingsReader);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::CompactConfiguration),
        kCompactConfigurationTypeToken, CreateCompactGameConfiguration);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ExtendedConfiguration),
        kExtendedConfigurationTypeToken, CreateExtendedGameConfiguration);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::DerivedExtendedConfiguration),
        kDerivedExtendedConfigurationTypeToken, CreateDerivedExtendedGameConfiguration);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::AlternateExtendedConfiguration),
        kAlternateExtendedConfigurationTypeToken, CreateAlternateExtendedGameConfiguration);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::MultiplayerSettings),
        kMultiplayerSettingsClassToken, CreateMultiplayerGameSettings);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ConversationFeedback),
        g_convFeedbackClassName, CreateConvFeedback);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Item),
        kItemClassToken, CreateItem);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Sacrifice),
        g_cvxSacrificeClassName, CreateSacrifice);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::SequenceManager),
        kSequenceManagerRuntimeClassName, CreateCVXSequenceManager);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Sequence),
        kSequenceRuntimeClassName, CreateCVXSequence);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::PlayerBonus),
        g_playerBonusClassName, CreateCVXPlayerBonus);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::FlyingUnit),
        g_cvxFlyingUnitClassName, CreateCVXFlyingUnit);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ConversationFeedbackManager),
        g_cfbManClassName, CreateCVXCFBMan);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::TeamStatus),
        g_cvxTeamStatusClassName, CreatePlayerRecordVectorSet);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::Catapult),
        g_cvxCatapultClassName, CreateCatapult);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::CatapultShot),
        g_catapultShotClassName, CreateCatapultShot);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::PlayerScripts),
        g_cvxPlayerScriptsClassName, CreatePlayerScripts);
    g_persistentClassRegistry->RegisterValue(static_cast<unsigned short>(PersistentClassId::ProtectiveSacrifice),
        g_cvxProtectiveSacrificeClassName, CreateProtectiveSacrifice);
}

void DestroyPersistentClassRegistry()
{
    if (!g_persistentClassRegistry)
    {
        return;
    }

    delete g_persistentClassRegistry;
    g_persistentClassRegistry = nullptr;
}

unsigned int CVXGame::ReadEditorWindowStoredWord()
{
    return reinterpret_cast<unsigned int>(sharedBaseTrailingWord.c_str());
}

const char* MountCurrentGameArchive(const char* filename, CBFHP** archiveOut, CHPFS** directoryOut,
    CFile** streamOut, int* fallbackOut, CFile* context)
{
    stl::string path(filename);
    path.append(g_gameArchiveExtension);
    const char* openError;
    CFile* file = g_openFile(path.c_str(), ArchiveOpenPreferred, &openError);
    if (!file)
    {
        file = g_openFile(path.c_str(), ArchiveOpenFallback, &openError);
        if (fallbackOut)
            *fallbackOut = 1;
    }
    else if (fallbackOut)
    {
        *fallbackOut = 0;
    }
    if (!file)
        return g_fileNotFoundError;

    unsigned int signature;
    file->Read(&signature, sizeof(signature), nullptr);
    if (signature != g_hpfsSignature)
    {
        delete file;
        return g_variantSelectionError;
    }

    *archiveOut = new CBFHP(nullptr, 1);
    if (context && streamOut)
        *streamOut = new CShadowFile(context, file, ArchiveShadowBlockSize, 1);

    CFile* stream = streamOut && *streamOut ? *streamOut : file;
    if ((*archiveOut)->Open(stream))
    {
        if (streamOut && *streamOut)
        {
            delete *streamOut;
            *streamOut = nullptr;
        }
        else
        {
            delete file;
        }
        delete *archiveOut;
        *archiveOut = nullptr;
        return g_outOfMemoryError;
    }
    *directoryOut = new CHPFS(*archiveOut);
    RegisterFileService("CurrentGame/", *directoryOut, 0);
    return nullptr;
}

int UnmountCurrentGameArchive(CBFHP** archiveOut, CHPFS** directoryOut, CFile** optionalStreamOut)
{
    UnregisterFileService("CurrentGame/");
    if (*directoryOut)
    {
        delete *directoryOut;
        *directoryOut = nullptr;
        *archiveOut = nullptr;
        if (optionalStreamOut)
            *optionalStreamOut = nullptr;
    }
    return 0;
}

void InitializeGameSubsystems()
{
    InitializePersistentClassRegistry();
    RegisterGameScriptBindings();
    g_objectClassRegistry = new CVXSCRegistry;
    g_scriptLibrary = new ScriptLibrary;
    g_defaultItemDefinitions = new ItemDefinitionLibrary;
    g_customItemDefinitions = new ItemDefinitionLibrary;
    CreateCommandRegistry("data/commands/");
}

int ShutdownGameSubsystems()
{
    if (g_customItemDefinitions)
    {
        delete g_customItemDefinitions;
        g_customItemDefinitions = nullptr;
    }
    if (g_defaultItemDefinitions)
    {
        delete g_defaultItemDefinitions;
        g_defaultItemDefinitions = nullptr;
    }
    DestroyCommandRegistry();
    if (g_scriptLibrary)
    {
        delete g_scriptLibrary;
        g_scriptLibrary = nullptr;
    }
    if (g_objectClassRegistry)
    {
        delete g_objectClassRegistry;
        g_objectClassRegistry = nullptr;
    }
    ClearEntityResourceCache();
    DestroyPersistentClassRegistry();
    g_scriptRegistry.Shutdown();
    return 0;
}

const char* CVXGame::GetClassName()
{
    return g_cvxGameClassName;
}

void* CVXGame::CastTo(const char* className)
{
    if (className == g_cvxGameClassName)
    {
        return this;
    }
    if (className == g_cvxBasicGameClassName)
    {
        return static_cast<CObject*>(this);
    }
    return CObject::CastTo(className);
}

const char* CVXGame::InitializeGameResources()
{
    CVXBasicGame& basicGame = static_cast<CVXBasicGame&>(static_cast<CObject&>(*this));
    return basicGame.CVXBasicGame::InitializeGameResources();
}

const char* CVXGame::DestroyGameResources()
{
    return CVXBasicGame::DestroyGameResources();
}

const char* CVXGame::InitializeMap(char* selectedMapName, int unusedLoadOption, int initializeObjects,
    int unusedInterfaceOption, RandomMapSettings* randomMapSettings)
{
    lastcmdstarttime = 0;
    const char* error = CVXBasicGame::InitializeMap(selectedMapName, unusedLoadOption, initializeObjects,
        unusedInterfaceOption, randomMapSettings);
    if (error)
    {
        return error;
    }

    if (!g_editableGameSettings->IsLoadingSavedGame())
    {
        g_mapNoteDefinitions->LoadXml("CurrentMap/Notes.xml", 0, 0);
        g_mapNoteDefinitions->LoadTranslations("LocalGameData/Maps/", 0);
        g_globalSpells = new CVXGlobalSpells();
        g_globalSpells->InitializeThreads();
    }

    if (!g_editableGameSettings->IsLoadingSavedGame())
    {
        g_world->sequenceManager->RunReadySequences();
        currentPlayer->status = 1;
    }

    if (!g_editableGameSettings->IsLoadingSavedGame())
    {
        cfbManager = new CVXCFBMan(threadManagers[1], 0, 0);
        cfbManager->InitializeThreads();
    }

    InitializeNotifications();
    return nullptr;
}

const char* CVXGame::ReleaseGameState()
{
    ReleaseNotifications();
    if (g_globalSpells)
    {
        delete g_globalSpells;
        g_globalSpells = nullptr;
    }
    if (cfbManager)
    {
        delete cfbManager;
        cfbManager = nullptr;
    }
    const char* error = CVXBasicGame::ReleaseGameState();
    if (g_scriptPersistenceContext)
    {
        delete g_scriptPersistenceContext;
        g_scriptPersistenceContext = nullptr;
    }
    return error;
}

void CVXGame::SerializeSimulationState(CVXPersistStream* stream)
{
    PersistHandleFreeLists(stream);

    ScriptPersistenceContext* savedContext;
    if (!stream->loading)
        savedContext = g_scriptPersistenceContext;
    g_scriptPersistenceContext = new ScriptPersistenceContext();

    CVXBasicGame::SerializeSimulationState(stream);
    g_playerBonus = static_cast<CVXPlayerBonus*>(stream->SerializeObject(g_playerBonus, "playerbonus", 0));
    g_playerScripts = static_cast<CVXPlayerScripts*>(stream->SerializeObject(g_playerScripts, "playerscripts", 0));
    g_scriptPersistenceContext->Persist(stream);

    if (!stream->loading)
    {
        delete g_scriptPersistenceContext;
        g_scriptPersistenceContext = savedContext;
    }
    else
    {
        g_mapNoteDefinitions->LoadXml("CurrentMap/Notes.xml", 0, 0);
        g_mapNoteDefinitions->LoadTranslations("LocalGameData/Maps/", 0);
    }

    g_globalSpells = static_cast<CVXGlobalSpells*>(stream->SerializeObject(g_globalSpells, "globalspells", 0));
    cfbManager = static_cast<CVXCFBMan*>(stream->SerializeObject(cfbManager, "cfbman", 0));
    SerializeReferencePathfinder(stream);
}

void CVXGame::SetHelpOverlayHiddenState(int hidden)
{
    if (helpOverlay)
    {
        helpOverlay->SetHiddenState(static_cast<unsigned char>(hidden));
    }
}

void CVXGame::DarkenHelpOverlay(void* surface, const Point16* offset)
{
    if (helpOverlay)
    {
        helpOverlay->DarkenOffsetLocalRectangle(surface, offset);
    }
}

const char* CVXGame::CreateGameInterface()
{
    const char* error = CVXBasicGame::CreateGameInterface();
    if (error)
        return error;

    int darkHeight;
    if (!g_gameplayConfiguration->ReadInteger("HelpText", "DarkRect", &darkHeight) && darkHeight)
    {
        Rect16 overlayBounds;
        g_mapViewport->GetBounds(&overlayBounds);
        error = g_gameplayConfiguration->ReadInteger("HelpText", "DarkH", &darkHeight);
        if (error)
        {
            LogProblem("Can't Read DarkH from GameConfig");
            return error;
        }
        overlayBounds.bottom -= kHelpOverlayBottomMargin;
        overlayBounds.top = static_cast<short>(overlayBounds.bottom - darkHeight);
        helpOverlay = new ViewDarkeningOverlay(&overlayBounds);
    }

    g_userInput->InitializeInterface();
    if (!g_world->minimapBitmap)
        BuildMiniMapFromTerrainAndObjects("", nullptr);

    error = g_zoomMap->SetMapImage(reinterpret_cast<const Rect16&>(g_mapViewport->bounds), g_world->minimapBitmap);

    const Rect16& sourceBounds = g_world->minimapSourceBounds;
    if (static_cast<short>(sourceBounds.right - sourceBounds.left + 1) > 1)
        g_zoomMap->SetSourceBounds(sourceBounds);

    if (g_saveMinimapBitmap)
    {
        const stl::string bitmapPath = g_batchRunLogPath + g_sessionOutputStem + ".bmp";
        SaveBitmapToFile(bitmapPath.c_str(), g_world->minimapBitmap, kDefaultBitmapMode);
    }

    delete g_world->minimapBitmap;
    g_world->minimapBitmap = nullptr;
    return error;
}

void CVXGame::DestroyGameInterface()
{
    delete helpOverlay;
    helpOverlay = nullptr;
    delete g_miniMapWindow;
    g_miniMapWindow = nullptr;
    g_userInput->DestroyInterfaceWindows();
    CVXBasicGame::DestroyGameInterface();
}

const char* CVXGame::InitializeGameFromSettings(TVXBasicGameSettings* input)
{
    g_uiRootWindow->ModifyFlags(kGameInputFlag, 0, 0);
    g_inputUnlockTick = 1;
    CObject* settingsObject = input;
    TVXGameSettings* settings = settingsObject
        ? static_cast<TVXGameSettings*>(settingsObject->CastTo(kExtendedConfigurationTypeToken)) : nullptr;
    TVXGameSettings* clonedSettings = static_cast<TVXGameSettings*>(settings->Clone());
    CObject* clonedObject = clonedSettings;
    replayState.gameSettings = clonedObject
        ? static_cast<TVXGameSettings*>(clonedObject->CastTo(kExtendedConfigurationTypeToken)) : nullptr;
    g_desyncDetected = 0;
    colorize = settings->colorize;
    randomGenerators[0].SetSeed(settings->syncSeed);
    randomGenerators[1].SetSeed(settings->normalSeed);
    seed = 0;
    InitializeAIProfiles();

    const char* error = CVXBasicGame::InitializeGameFromSettings(input);
    if (error)
    {
        return error;
    }

    if (input->random && !input->configurationValue)
    {
        World* world = g_world;
        for (unsigned int index = 0; index < world->settlements.size(); ++index)
        {
            CVXSettlement* settlement = world->settlements[index];
            if (!settlement || settlement->player != currentPlayer)
            {
                continue;
            }
            CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
            if (building->GetSelectionClass()->IsDerivedFromName("BaseTownhall"))
            {
                building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
                Point32 position;
                Point32 screenPosition;
                Point32* location = building->GetPosition(&position);
                Point32* screen = ProjectWorldPosition(&screenPosition, location->x, location->y);
                g_mapView->CenterOn(screen->x, screen->y, 0);
                break;
            }
            world = g_world;
        }
    }

    g_gameNoteDefinitions->LoadXml("CurrentGame/Notes.xml", 0, 1);
    g_gameNoteDefinitions->LoadTranslations("LocalGameData/Notes.xml", 1);
    if (!input->configurationValue)
    {
        gameStatistics.InitializePlayers(input);
    }
    SaveDefaultProfileSelection(g_currentProfile);

    if (!savedGameActionsEnabled)
    {
        LoadPlayerColors();
        const unsigned int packedColor = PackRgb555(g_startupRgbColor);
        g_game->players[kFirstStartupPalettePlayer].minimapColor = packedColor;
        BuildRgb555SaturationValuePalette(packedColor, g_game->players[kFirstStartupPalettePlayer].colorPalette);
        g_game->players[kSecondStartupPalettePlayer].minimapColor = packedColor;
        BuildRgb555SaturationValuePalette(packedColor, g_game->players[kSecondStartupPalettePlayer].colorPalette);
    }

    ApplySoundOptions(&g_options);
    g_ambientSoundController->SetSoundSuffix(GetSeasonName(g_game->season));
    if (!g_editorMode && !input->configurationValue)
    {
        g_ambientSoundController->InitializeViewportOnce();
    }

    {
        RectangleArea area(&g_world->bounds);
        RunInventoryCallbacksInArea(g_world, area);
    }

    stl::deque<void*> holders;
    {
        RectangleArea area(&g_world->bounds);
        holders.clear();
        FlaggedSpatialObjectCollector collector;
        collector.objectMask = kAllObjectFlags;
        collector.results = &holders;
        g_world->VisitObjectsInRectangle(&area, &collector);
    }
    for (stl::deque<void*>::iterator holderEntry = holders.begin(); holderEntry != holders.end(); ++holderEntry)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(*holderEntry);
        if (!holder)
        {
            continue;
        }
        for (stl::deque<unsigned short>::iterator member = holder->containedUnits.objectIds.begin();
             member != holder->containedUnits.objectIds.end(); ++member)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*member));
            if (object)
            {
                object->RunInventoryAddCallbacks();
            }
        }
    }
    return nullptr;
}

bool __stdcall RunEligibleObjectInventoryCallbacks(CVXMapObj* object)
{
    if (object && !(object->dwFlags & kInventoryCallbacksExcluded))
    {
        if (CVXScriptObj* scriptObject = AsScriptObject(object))
        {
            scriptObject->RunInventoryAddCallbacks();
        }
    }
    return true;
}

const char* CVXGame::EndGame()
{
    g_viewLocked = 0;
    g_soundManager->StopAllSoundSlots();
    g_followedUnitId = kInvalidObjectId;
    ReleaseGameState();
    DestroyConversationWindows();
    if (g_globalConversations)
    {
        delete g_globalConversations;
        g_globalConversations = nullptr;
    }
    if (g_localConversations)
    {
        delete g_localConversations;
        g_localConversations = nullptr;
    }
    UnmountGameArchive();
    activeMapState = 0;
    g_uiRootWindow->ModifyFlags(0, kGameInputFlag, 0);
    return nullptr;
}

const char* CVXGame::MountGameArchive(char* folderName)
{
    if (archiveDirectory || gameArchive)
    {
        LogGameResourceMessage("Game folder not unmounted cleanly. This is a warning.");
    }

    const char* error = MountCurrentGameArchive(folderName, &gameArchive, &archiveDirectory, nullptr, nullptr, nullptr);
    if (error)
    {
        LogGameResourceMessage("Can't mount game folder");
        return error;
    }

    archiveName = folderName;
    mapNames.clear();
    error = EnumerateMapNames("CurrentGame/Maps/", &mapNames);
    if (error)
    {
        LogGameResourceMessage("Could not open game folder or pack file, check your configuration files");
    }
    return error;
}

int CVXGame::UnmountGameArchive()
{
    UnregisterFileService("CurrentGame/");
    if (archiveDirectory)
    {
        delete archiveDirectory;
        archiveDirectory = nullptr;
        gameArchive = nullptr;
    }
    return 0;
}

int CVXGame::SelectMap(char* selectedMapName)
{
    name.assign(selectedMapName, selectedMapName + strlen(selectedMapName));
    stl::string mapPath;
    mapPath.assign(g_currentGameMapsFolder);
    mapPath += selectedMapName;
    mapPath += kDirectorySlashSuffix;
    if (RegisterFileServiceAlias("CurrentMap/", mapPath.c_str()))
    {
        if (!g_logger)
        {
            g_logger = new Logger();
        }
        if (g_logger->reportInvalidThread)
        {
            if (!g_logger)
            {
                g_logger = new Logger();
            }
            LogFormatted(g_logger, "\r\n ");
            if (!g_logger)
            {
                g_logger = new Logger();
            }
            LogFormattedWithContinuationPrefix(g_logger, "Game not found!");
        }
        return reinterpret_cast<int>(g_variantSelectionError);
    }
    return 0;
}

const char* CVXGame::Update()
{
    GetLogger()->messageLength = gameTime.gameTime;
    if (g_uiRootWindow->HasFlags(0x400) &&
        (g_editorMode || gameTime.gameTime > g_inputUnlockTick || g_activeConversation || g_multiplayerSynchronizer))
    {
        g_uiRootWindow->ModifyFlags(0, 0x400, 1);
    }
    else if (g_mapViewport->UpdateMapViewportRedraw())
    {
        ++frame;
    }
    if (g_inputUnlockTick - gameTime.gameTime > 2)
    {
        g_inputUnlockTick = gameTime.gameTime + 2;
    }
    UpdateAutomaticProfiling();
    if (updateStartTime == 0xffffffff)
    {
        updateStartTime = g_keyboardInput->GetEventStamp();
    }
    threadManagers[2]->DispatchThreadsThrough(g_keyboardInput->GetEventStamp() - updateStartTime);
    return nullptr;
}

void CVXGame::SerializeGameState(CVXPersistStream* stream)
{
    const char* signature;
    if (!stream->loading)
    {
        signature = GameSignature;
        stream->SerializeStringValue(&signature, "signature");
    }
    else
    {
        stream->SerializeStringValue(&signature, "signature");
        if (CompareStrings(reinterpret_cast<const unsigned char*>(signature), reinterpret_cast<const unsigned char*>(GameSignature)))
        {
            delete signature;
            throw g_iniInvalidIntegerError;
        }
        delete signature;
    }

    CVXBasicGame::SerializeGameState(stream);
    {
        XmlTagScope viewScope(stream, "ViewPos");
        Point32 view;
        if (!stream->loading)
        {
            Point32 center;
            view = *g_mapView->viewport.GetCenter(&center);
        }
        stream->SerializeLong(&view.x, "vx");
        stream->SerializeLong(&view.y, "vy");
        if (stream->loading == PersistLoading)
        {
            CreateGameInterface();
            g_mapView->CenterOn(view.x, view.y, 0);
        }
    }

    g_userInput->Persist(stream);
    g_activeNotes->Persist(stream);
    if (GetInfoBarManager())
        GetInfoBarManager()->ReloadImages();
    stream->SerializeHandle(&g_followedUnitId, "followed_unit");
    RebuildVisibleDecor();

    if (g_game->savedGameActionsEnabled && !stream->loading)
    {
        CommandReplayState replay;
        replay.SerializeGameSettings(stream);
        replay.Serialize(stream);
    }
    else
    {
        replayState.SerializeGameSettings(stream);
        replayState.Serialize(stream);
    }
}

int CVXGame::SaveCurrentMap()
{
    CVXBasicGame& basicGame = static_cast<CVXBasicGame&>(static_cast<CObject&>(*this));
    const int saved = basicGame.CVXBasicGame::SaveCurrentMap();
    g_mapNoteDefinitions->SaveXml("CurrentMap/Notes.xml", 0);
    return saved;
}

CVXGame::~CVXGame()
{
    static_cast<CVXBasicGame*>(this)->VisitDirtyRegionMask();
    g_loadGameFilename = "";
    for (unsigned int recordIndex = 0; recordIndex < replayState.tickRecords.size(); ++recordIndex)
    {
        DestroyCommands(replayState.tickRecords[recordIndex].commands);
    }
}

void InitializeLoadGameFilename()
{
    new (&g_loadGameFilename) stl::string;
    atexit(DestroyLoadGameFilename);
}

void DestroyLoadGameFilename()
{
    g_loadGameFilename.~string();
}

const char* SaveGame(const char* filename)
{
    SaveStreamOwner owner(new CVXPersistStreamSave);
    CVXPersistStreamSave* stream = owner.stream;
    GamePersistence persistence;
    stream->Open(filename);
    persistence.Persist(stream);
    stream->Close();
    return nullptr;
}

const char* GamePersistence::LoadGame(const char* filename)
{
    int savedSuppression = g_scriptObjectLifecycleSuppressed;
    g_scriptObjectLifecycleSuppressed = 1;
    g_loadGameFilename = filename;

    LoadStreamOwner owner(new CVXPersistStreamLoad);
    CVXPersistStreamLoad* stream = owner.stream;
    GamePersistence persistence;
    stream->Open(filename);
    g_gameLoadStream = stream;
    persistence.Persist(stream);
    stream->Close();

    if (g_editableGameSettings)
        g_editableGameSettings->configurationValue = 0;
    g_scriptObjectLifecycleSuppressed = savedSuppression;
    return nullptr;
}

void GamePersistence::Persist(CVXPersistStream* archive)
{
    if (!archive->loading)
    {
        int magic = SaveGameMagic;
        archive->SerializeInt(&magic, "magic");
        archive->SerializeInt(&g_currentPersistenceVersion, "version");
        unsigned int gameType;
        if (g_game && g_game->CastTo(g_cvxGameAdvClassName))
        {
            gameType = AdventureGame;
        }
        else
        {
            if (!(g_game && g_game->CastTo(kSingleGameClassName)))
            {
                if (!(g_game && g_game->CastTo(kMultiplayerGameClassName)))
                {
                    throw g_rleMappingError;
                }
                TcpNetworkSession* session = g_multiplayerSynchronizer->networkSession;
                if (session && session->enabledPeerMask)
                {
                    throw g_rleMappingError;
                }
            }
            gameType = SingleGame;
        }
        archive->SerializeUnsignedInt(&gameType, "gametype");
        g_editableGameSettings->sizeX = g_world->bounds.right - g_world->bounds.left + 1;
        g_editableGameSettings->sizeY = g_world->bounds.bottom - g_world->bounds.top + 1;
        g_editableGameSettings->Persist(archive);
        int season = g_game->season;
        archive->SerializeLong(&season, nullptr);
        if (gameType == AdventureGame)
        {
            CVXGameAdv* adventure = g_game
                ? static_cast<CVXGameAdv*>(g_game->CastTo(g_cvxGameAdvClassName)) : nullptr;
            adventure->PersistCurrentAdventure(archive);
        }
        g_localizationMountState.Persist(archive);
        bool paused = g_game->IsPaused() != 0;
        int inputEnabled = g_game->CanProcessInput();
        if (paused)
        {
            g_game->OnPlayerLeft(0);
        }
        g_game->SerializeGameState(archive);
        if (paused)
        {
            g_game->OnPlayerJoined(0);
            if (!inputEnabled)
            {
                g_game->VisitDirtyRegionMask();
            }
        }
        return;
    }

    int magic;
    archive->SerializeInt(&magic, "magic");
    if (magic != SaveGameMagic)
    {
        throw g_iniInvalidIntegerError;
    }
    archive->SerializeInt(&g_persistenceVersion, "version");
    unsigned int gameType;
    archive->SerializeUnsignedInt(&gameType, "gametype");

    CommandReplayState replay;
    TVXBasicGameSettings* settings = CreateSettingsForLoad(gameType);
    static_cast<CVXPersistent*>(settings)->Persist(archive);
    int season;
    archive->SerializeLong(&season, nullptr);
    settings->scenario.season = season;
    delete static_cast<CVXPersistent*>(g_editableGameSettings);
    bool hadGame = g_game != nullptr;
    g_editableGameSettings = settings;
    if (hadGame)
    {
        g_game->EndGame();
        delete g_game;
    }
    if (gameType == SingleGame)
    {
        g_game = new CVXGameSingle();
        g_editableGameSettings->configurationValue = 1;
    }
    else if (gameType == AdventureGame)
    {
        g_game = new CVXGameAdv();
        g_editableGameSettings->configurationValue = 1;
        CVXGameAdv* adventure = g_game
            ? static_cast<CVXGameAdv*>(g_game->CastTo(g_cvxGameAdvClassName)) : nullptr;
        adventure->PersistCurrentAdventure(archive);
    }
    else
    {
        throw g_rleMappingError;
    }
    if (!hadGame)
    {
        const char* error = g_game->InitializeGameResources();
        if (error)
        {
            throw error;
        }
    }
    if (gameType != MultiplayerGame)
    {
        g_localizationMountState.Persist(archive);
        g_game->InitializeGameFromSettings(g_editableGameSettings);
        g_game->SerializeGameState(archive);
    }
}

BuildingFileCopy::~BuildingFileCopy()
{
    delete copy;
}

void LogPlayError()
{
    if (g_game->Update() && GetGameLogger()->reportInvalidThread)
    {
        LogFormatted(GetGameLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetGameLogger(), "An error occured during play");
    }
}
