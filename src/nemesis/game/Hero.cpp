#include "game/Hero.h"

#include "base/Logger.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Formation.h"
#include "game/Item.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/Ship.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/NativeFile.h"
#include "resource/PersistStream.h"
#include "resource/TranslationTable.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotificationManager.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/EntityResource.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/RandomMapGenerator.h"

#include "stl/memory.h"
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

constexpr unsigned int HeroObjectFlag = 0x01000000u;
constexpr unsigned int AnimationThread = 0x1b;
constexpr unsigned int ArmyExperienceThread = 0x1c;
constexpr unsigned int FoodSupplyThread = 0x1f;
constexpr unsigned int EnemySearchThread = 0x3f;
constexpr unsigned int DamageMagicThread = 0x173;
constexpr unsigned int HeroDispatchThread = 0x2a6;
constexpr unsigned int InvalidThread = 0x12345678;
constexpr unsigned int AdditionalHeroThreadCount = 6;
constexpr unsigned int ArmyExperienceDelay = 1011;
constexpr unsigned int HeroDispatchDelay = 2017;
constexpr int InitialArmyExperienceBonus = 15;
constexpr int AnimationSlotCount = 28;

void DetachArmy(CVXHero& hero)
{
    while (!hero.army.objectIds.empty())
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(hero.army.objectIds.front()));
        if (unit && unit->attachedHeroId == static_cast<unsigned short>(hero.Handle))
        {
            unit->DetachHero();
        }
        else
        {
            hero.army.objectIds.pop_front();
        }
    }
}

InlinePathFile* CreateHeroLog(unsigned short handle, const char* name)
{
    char filename[1024];
    sprintf(filename, "%u(%s).log.txt", static_cast<unsigned int>(handle), name);
    InlinePathFile* file = new InlinePathFile(filename);
    file->enabled = g_heroLoggingEnabled != 0;
    return file;
}

const unsigned int ArmyExperienceUpdateDelay = 1013;
const unsigned int FormationNotificationFlag = 0x10000;
const unsigned int HeroObjectFlags = 0x1400000;
const unsigned int UnitAddedToFormationNotification = 0x17050005;
const unsigned int UnitRemovedFromFormationNotification = 0x17050006;
const int HeroLevelNotificationInterval = 5;
const int BaseArmyExperienceBonus = 2;
const int PercentScale = 100;

enum
{
    ObjectPathDestinationMode = 2,
    PersistLoadingMode = 1,
    UnconfiguredArmyExperienceDivider = -1
};

bool IsAboardShip(const CVXUnit& unit)
{
    if (!ResolveHandle(unit.holderId))
        return false;
    return static_cast<CVXHolder*>(ResolveHandle(unit.holderId))->GetShip() != nullptr;
}
}

void* CreateHero()
{
    return new CVXHero;
}

unsigned int CVXHero::GetThreadCount()
{
    return CVXScriptable::GetThreadCount() + AdditionalHeroThreadCount;
}

void CVXHero::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case ArmyExperienceThread:
        ProcessArmyExperienceThread(thread);
        return;
    case HeroDispatchThread:
        RescheduleHeroDispatch(thread);
        return;
    case InvalidThread:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case FoodSupplyThread:
        FindFoodSupply(thread);
        return;
    case DamageMagicThread:
        ClearDamageMagic(thread);
        return;
    case EnemySearchThread:
        SearchForEnemyUnit(thread);
        return;
    case AnimationThread:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
}

const char* CVXHero::GetClassName()
{
    return g_heroClassName;
}

void* CVXHero::CastTo(const char* className)
{
    if (className == g_heroClassName)
    {
        return this;
    }
    return CVXUnit::CastTo(className);
}

CVXHero::CVXHero(ScriptClassDefinition* source)
    : CVXUnit(source), army(1u), lastAttackerId(0xffff)
{
    if (g_armyExperienceDivider == -1 && g_gameplayConfiguration)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "ExpFromArmyDivider", &g_armyExperienceDivider);
    }

    maxarmy = source->maxArmySize;
    lastarmyexpbonus = InitialArmyExperienceBonus;
    armyexpgained = 0;

    char filename[1024];
    sprintf(filename, "%u(%s).log.txt", static_cast<unsigned int>(Handle), source->className.c_str());
    log = new InlinePathFile(filename);
    log->enabled = g_heroLoggingEnabled != 0;

    formObject = nullptr;
    formObject = new CVXFormObj(this, g_formationLibrary->defaultName.c_str(), 0, 0);
    dwFlags |= HeroObjectFlags;
    if (spatialCell)
    {
        spatialCell->objectFlags |= HeroObjectFlags;
    }
    lastAttackTime = 0;
}

void CVXHero::Initialize()
{
    CVXUnit::Initialize();
    ScheduleThread(ArmyExperienceThread, ArmyExperienceDelay);
    ScheduleThread(HeroDispatchThread, HeroDispatchDelay);
}

CVXHero::~CVXHero()
{
    if (formObject)
    {
        delete formObject;
        formObject = nullptr;
    }
    if (log)
    {
        delete log;
        log = nullptr;
    }
}

void CVXHero::AddToGame()
{
    log = CreateHeroLog(static_cast<unsigned short>(Handle), definition->className.c_str());
    ScheduleThread(ArmyExperienceThread, ArmyExperienceDelay);
    ScheduleThread(HeroDispatchThread, HeroDispatchDelay);
    formation = nullptr;
    formObject = nullptr;
    formObject = new CVXFormObj(this, g_formationLibrary->defaultName.c_str(), 0, 0);
    CVXUnit::AddToGame();
}

void CVXHero::RemoveFromGame()
{
    DetachArmy(*this);
    if (formObject)
    {
        delete formObject;
        formObject = nullptr;
    }
    if (log)
    {
        delete log;
        log = nullptr;
    }
    CVXUnit::RemoveFromGame();
}

CVXMapObj* CVXHero::Clone(CVXMapObj** result)
{
    CVXHero* clone = new CVXHero(definition);
    *result = clone;
    clone->Initialize();
    return CopyTo(*result);
}

void CVXHero::OnDeath()
{
    HandleScriptObjectDeath(this);
    DetachArmy(*this);
    CVXUnit::OnDeath();
}

void CVXHero::Destroy()
{
    HandleScriptObjectDeath(this);
    if (!g_deferredObjectDestruction)
    {
        while (!army.objectIds.empty())
        {
            CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(army.objectIds.front()));
            if (unit && unit->attachedHeroId == Handle)
            {
                unit->DetachHero();
            }
            else
            {
                army.objectIds.pop_front();
            }
        }
    }
    CVXUnit::Destroy();
}

void CVXHero::AddExperience(unsigned int amount, int notify)
{
    const int previousLevel = GetLevelFromExperience(experience);
    CVXUnit::AddExperience(amount, notify);
    if (!notify)
    {
        return;
    }

    const int currentLevel = GetLevelFromExperience(experience);
    if (previousLevel / HeroLevelNotificationInterval == currentLevel / HeroLevelNotificationInterval)
    {
        return;
    }

    const int currentPlayerIndex = stl::distance(g_game->players, g_game->currentPlayer);
    if (currentPlayerIndex != player->playerIndex ||
        static_cast<int>(GetLevel()) < HeroLevelNotificationInterval)
    {
        return;
    }

    char message[260];
    {
        stl::string heroName = GetDisplayName();
        const int heroLevel = static_cast<int>(GetLevel());
        TranslateFormat(g_gameLocalization, message, "Your hero %s1 has reached level %d2",
                        heroName.c_str(), heroLevel);
    }
    ShowObjectNotification(stl::string("hero level up"), stl::string(message), this);
}

void CVXHero::UpdateArmyExperience()
{
    if (static_cast<int>(armyexpgained) >= g_armyExperienceDivider)
    {
        AddExperience(armyexpgained / static_cast<unsigned int>(g_armyExperienceDivider) +
                      static_cast<unsigned int>(experience), 1);
        armyexpgained %= static_cast<unsigned int>(g_armyExperienceDivider);
    }

    const unsigned int heroLevel = GetLevel();
    const unsigned int threshold = GetLevelExperienceThreshold(heroLevel);
    const int scaledBonus = static_cast<int>(static_cast<unsigned int>(definition->armyExperienceBonusPercent) *
                                            threshold);
    const int updatedBonus = scaledBonus / PercentScale + BaseArmyExperienceBonus;
    if (lastarmyexpbonus == updatedBonus)
    {
        return;
    }

    lastarmyexpbonus = updatedBonus;
    for (unsigned short unitId : army.objectIds)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(unitId));
        if (unit)
        {
            unit->RecalculateStats();
        }
    }
}

void CVXHero::AddArmyExperience(int amount)
{
    armyexpgained += static_cast<unsigned int>(amount);
}

ThreadRecord* CVXHero::ProcessArmyExperienceThread(ThreadRecord* thread)
{
    UpdateArmyExperience();
    return RescheduleThread(thread, ArmyExperienceUpdateDelay);
}

ThreadRecord* CVXHero::RescheduleHeroDispatch(ThreadRecord* thread)
{
    return RescheduleThread(thread, HeroDispatchDelay);
}

void CVXHero::ReadXmlAttributes(void* attributes)
{
    CVXUnit::ReadXmlAttributes(attributes);
}

const char* CVXHero::WriteXmlAttributes(void* output)
{
    return CVXUnit::WriteXmlAttributes(output);
}

void CVXHero::AddUnitToFormation(CVXUnit* unit)
{
    formObject->AddUnit(unit);
    if (dwFlags & FormationNotificationFlag)
    {
        CWindow* commandBar = g_userInput->commandBar;
        commandBar->SubmitTimedEvent(commandBar, UnitAddedToFormationNotification,
                                    reinterpret_cast<unsigned int>(unit), 0, 0);
    }
    RefreshAIUnitSquad(unit, this);
}

void CVXHero::RemoveUnitFromFormation(CVXUnit* unit)
{
    formObject->RemoveUnit(unit);
    if ((dwFlags & FormationNotificationFlag) && g_userInput)
    {
        CWindow* commandBar = g_userInput->commandBar;
        if (commandBar)
        {
            commandBar->SubmitTimedEvent(commandBar, UnitRemovedFromFormationNotification,
                                        reinterpret_cast<unsigned int>(unit), 0, 0);
        }
    }
    RefreshAIUnitSquad(unit, this);
}

bool CVXHero::IsInFormation()
{
    return formation != nullptr;
}

void CVXHero::LeaveFormation()
{
    DebugLogSection section;
    DebugLogOutput* output = reinterpret_cast<DebugLogOutput*>(log);
    section.BeginSection(output);
    PrintIndentedDebugLog(output, "Unit %u(%s) tend to live the formation\n",
                         static_cast<unsigned int>(Handle), definition->className.c_str());
    if (formation && formation->pathResetOption != formObject)
    {
        formation->pathResetOption->RemoveUnit(this);
        delete formation;
        formation = nullptr;
    }
    section.EndSection();
}

int IsHeroObject(void* object)
{
    CVXMapObj* mapObject = static_cast<CVXMapObj*>(object);
    if ((mapObject->dwFlags & HeroObjectFlag) == 0)
    {
        return 0;
    }
    CObject* runtimeObject = mapObject;
    return runtimeObject && runtimeObject->CastTo(g_heroClassName) != nullptr;
}

void CVXHero::CancelArmyBoard()
{
    const bool aboardShip = IsAboardShip(*this);
    for (auto member = army.objectIds.begin(); member != army.objectIds.end();)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (unit && IsAboardShip(*unit) != aboardShip)
        {
            unit->DetachHero();
            member = army.objectIds.begin();
            continue;
        }
        ++member;
    }

    if (!aboardShip)
    {
        CVXShip* ship = static_cast<CVXShip*>(ResolveHandle(shiptoboard));
        if (ship)
            ship->CancelUnitBoarding(this);
    }
}

unsigned int CVXHero::HasPath()
{
    if (path)
        return true;
    for (unsigned short memberId : army.objectIds)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(memberId));
        if (unit && unit->path &&
            static_cast<CVXPathRetry*>(unit->path)->destinationMode == ObjectPathDestinationMode)
            return true;
    }
    return false;
}

void CVXHero::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Hero");
    CVXUnit::Persist(stream);
    stream->SerializeLong(&maxarmy, "maxarmy");
    stream->SerializeLong(&lastarmyexpbonus, "lastarmyexpbonus");
    stream->SerializeLong(&armyexpgained, "armyexpgained");
    stream->SerializeInt(&lastAttackTime, "lastattack");
    stream->SerializeHandle(&lastAttackerId, "lastattacker");
    stream->SerializeObjectReference(&army, "army");

    if (stream->loading == PersistLoadingMode)
    {
        char filename[1024];
        sprintf(filename, "%u(%s).log.txt", static_cast<unsigned int>(Handle), definition->className.c_str());
        log = new InlinePathFile(filename);
        log->enabled = g_heroLoggingEnabled != 0;
        formObject = nullptr;
    }

    if (g_armyExperienceDivider == UnconfiguredArmyExperienceDivider && g_gameplayConfiguration)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "ExpFromArmyDivider", &g_armyExperienceDivider);
    }
}

void HeroStatsAccumulator::AccumulateHeroClassStats(const char* className,
                                                  ScriptClassDefinition* classDefinition)
{
    if (!classDefinition->IsDerivedFromName("Hero"))
        return;
    if (!classDefinition->GetEntityResource())
        return;
    if (classDefinition->GetEntityResource()->animationCount == 0)
        return;

    const char* definitionName = classDefinition->className.c_str();
    EntityResource* description = classDefinition->GetEntityResource();
    fprintf(output, "class: %s   entity: %s\n", definitionName, description->name);

    EntityResource* resource = classDefinition->GetEntityResource();
    for (int animationIndex = 0; animationIndex < resource->animationCount; ++animationIndex)
    {
        AnimationConfig* animation = resource->animations[animationIndex];
        if (!animation || animation->maxFrameIndex == 0)
            continue;
        HeroStatTotals& totals = statTotals[animationIndex];
        totals.frames += animation->maxFrameIndex;
        totals.defaultDuration += resource->animations[animationIndex]->defaultFrameDuration;
        totals.duration += resource->animations[animationIndex]->totalDuration;
        totals.actionTime += resource->animations[animationIndex]->durationOverride;
    }
    ++heroClassCount;
}

void RescaleHeroStatDistribution(EntityResource* resource, int statIndex, int newTotal, int newDurationOverride)
{
    if (!resource || statIndex < 0 || statIndex >= AnimationSlotCount)
    {
        return;
    }

    AnimationConfig* distribution = resource->animations[statIndex];
    if (!distribution)
    {
        return;
    }

    int oldTotal = 0;
    for (int index = 0; index < distribution->maxFrameIndex; ++index)
    {
        oldTotal = static_cast<int>(static_cast<unsigned int>(oldTotal)
            + static_cast<unsigned int>(distribution->frameDurations[index]));
    }

    int assigned = 0;
    for (int index = 0; index < distribution->maxFrameIndex; ++index)
    {
        int value = distribution->frameDurations[index];
        if (value != 0)
        {
            int scaled = static_cast<int>(static_cast<unsigned int>(value)
                * static_cast<unsigned int>(newTotal)) / oldTotal;
            assigned = static_cast<int>(static_cast<unsigned int>(assigned) + static_cast<unsigned int>(scaled));
            distribution->frameDurations[index] = scaled;
        }
        distribution = resource->animations[statIndex];
    }

    distribution = resource->animations[statIndex];
    // The rounding remainder goes to the second-to-last frame.
    int& remainderEntry = distribution->frameDurations[distribution->maxFrameIndex - 2];
    remainderEntry = static_cast<int>(static_cast<unsigned int>(remainderEntry)
        + static_cast<unsigned int>(newTotal) - static_cast<unsigned int>(assigned));
    resource->animations[statIndex]->totalDuration = newTotal;
    if (newDurationOverride != 0)
    {
        resource->animations[statIndex]->durationOverride = newDurationOverride;
    }
}
