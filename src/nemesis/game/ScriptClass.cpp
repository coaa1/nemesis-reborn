#include "game/ScriptClass.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "editor/ConversationEditor.h"
#include "engine/BytecodeBuffer.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptObjectList.h"
#include "game/AdventureArea.h"
#include "game/Barrack.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/CommandRegistry.h"
#include "game/Druid.h"
#include "game/FlyingUnit.h"
#include "game/Gate.h"
#include "game/Ghost.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ItemHolder.h"
#include "game/NamedQuery.h"
#include "game/Outpost.h"
#include "game/Party.h"
#include "game/PlayerProfile.h"
#include "game/RelationshipQuery.h"
#include "game/Sacrifice.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Ship.h"
#include "game/SightQuery.h"
#include "game/Tavern.h"
#include "game/Teleport.h"
#include "game/TownHall.h"
#include "game/Unit.h"
#include "game/Wagon.h"
#include "graphics/Bitmap.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HandleObject.h"
#include "resource/IndexedHandlePool.h"
#include "resource/NativeFile.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/Area.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int SignatureSlotCount = 16;
constexpr unsigned int SignaturePrefixWordCount = 2;
constexpr unsigned int SignatureHeaderBits = 16;

ScriptLookupPayload MakeLookupPayload(
    unsigned short header, unsigned short headerSentinel, unsigned int storageWord,
    const CommandSignatureSlot (&slots)[SignatureSlotCount])
{
    ScriptLookupPayload payload;
    payload.words[0] = header | (static_cast<unsigned int>(headerSentinel) << SignatureHeaderBits);
    payload.words[1] = storageWord;
    memcpy(&payload.words[SignaturePrefixWordCount], slots, sizeof(slots));
    return payload;
}

enum CommandAvailability
{
    CommandAllowed = 0,
    CommandRejected = 1,
    CommandMissing = 2,
    CommandScriptFailed = 3
};

constexpr unsigned short InvalidScriptHandle = 0xffff;

enum RaceIndex
{
    kGaulRace,
    kRomeRace,
    kCarthageRace,
    kIberiaRace
};

const unsigned int kSelectedObjectFlag = 0x00010000;
const unsigned int kUnitObjectFlag = 0x00400000;
const unsigned int kHeroObjectFlag = 0x01000000;
const unsigned int kSkipSelectionRemovalUnitFlag = 0x00800000;
const unsigned int kOwnerDeathItemFlagIndex = 4;
const unsigned int kRelatedDeathItemFlagIndex = 6;
const unsigned int kPlayerCount = 16;
const unsigned int kSelectionShortcutCount = 10;

ScriptClassDefinition* GetObjectScriptDefinition(CVXMapObj* object)
{
    return static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition));
}

void InsertUniqueResolveEntry(stl::list<unsigned int>& entries, unsigned int entry)
{
    if (stl::find(entries.begin(), entries.end(), entry) == entries.end())
        entries.push_back(entry);
}

const int kUnspecifiedClassProperty = -15000000;
const unsigned int kDefaultAttackMode = 4;
const unsigned int kUnspecifiedExtensionWord = ~0u;
const int kUnspecifiedNumber = -15000000;
const char kUnspecifiedText[] = "**Invalid**";
const char kDoNotInheritText[] = "**DontInherit**";
const unsigned int kUnspecifiedAttackMode = 4;
const unsigned int kInheritExtensionWordMarker = 0xffffffff;
const int kDefaultPlacementGridSize = 1;
const int kDefaultSelectionFlags = 0x30;
const int kResourceStorageCount = 4;

// The sounds of the animations, in the order of the animation numbers.
stl::string ScriptClassDefinition::* const kAnimationSounds[] =
{
    &ScriptClassDefinition::behaviorScriptSources,
    &ScriptClassDefinition::behaviorScriptSources2,
    &ScriptClassDefinition::behaviorScriptSources3,
    &ScriptClassDefinition::behaviorScriptSources4,
    &ScriptClassDefinition::behaviorScriptSources5,
    &ScriptClassDefinition::behaviorScriptSources6,
    &ScriptClassDefinition::behaviorScriptSources7,
    &ScriptClassDefinition::behaviorScriptSources8,
    &ScriptClassDefinition::behaviorScriptSources9,
    &ScriptClassDefinition::behaviorScriptSources10,
    &ScriptClassDefinition::behaviorScriptSources11,
    &ScriptClassDefinition::behaviorScriptSources12,
    &ScriptClassDefinition::behaviorScriptSources13,
    &ScriptClassDefinition::behaviorScriptSources14,
    &ScriptClassDefinition::behaviorScriptSources15,
    &ScriptClassDefinition::behaviorScriptSources16,
    &ScriptClassDefinition::behaviorScriptSources17,
    &ScriptClassDefinition::behaviorScriptSources18,
    &ScriptClassDefinition::behaviorScriptSources19,
    &ScriptClassDefinition::behaviorScriptSources20,
    &ScriptClassDefinition::behaviorScriptSources21,
    &ScriptClassDefinition::behaviorScriptSources22,
    &ScriptClassDefinition::behaviorScriptSources23,
    &ScriptClassDefinition::behaviorScriptSources24,
    &ScriptClassDefinition::behaviorScriptSources25,
    &ScriptClassDefinition::behaviorScriptSources26,
    &ScriptClassDefinition::behaviorScriptSources27,
    &ScriptClassDefinition::behaviorScriptSources28
};

void InheritNumber(int& value, int parentValue)
{
    if (value == kUnspecifiedNumber)
        value = parentValue;
}

void InheritNumberOrDefault(int& value, int parentValue, int defaultValue)
{
    InheritNumber(value, parentValue);
    InheritNumber(value, defaultValue);
}

void InheritText(stl::string& text, const stl::string& parentText)
{
    if (text == kUnspecifiedText)
        text = parentText;
}

// Sounds are inherited when empty; a marker lets a class opt out and stay silent.
void InheritAnimationSound(stl::string& sound, const stl::string& parentSound)
{
    if (sound == kDoNotInheritText)
        sound = "";
    else if (sound.empty())
        sound = parentSound;
}

void InheritResourceStorage(PackedScriptStorage& storage, const PackedScriptStorage& parentStorage)
{
    const bool isSpecified = storage.state != 0;
    if (isSpecified)
        return;

    // A bitwise copy on purpose: the storage is shared with the parent, not duplicated.
    memcpy(&storage, &parentStorage, sizeof(storage));
    storage.state = 1;
    // The allocation still belongs to the parent, so this class must not free it.
    storage.ownsTextScript = 0;
}

void ReleaseOwnedAllocation(PackedScriptStorage& storage)
{
    const bool ownsAllocation = storage.ownsTextScript != 0;
    if (ownsAllocation && storage.textScript)
    {
        GetMemoryPool()->Free(storage.textScript);
        storage.textScript = NULL;
    }
}

Logger* EnsureLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger();
    }
    return g_logger;
}

const unsigned int ScriptClassXmlBufferCapacity = 2048;

Logger* GetScriptClassLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int kMaximumBehaviorScripts = 4;
const unsigned short kUnspecifiedSignatureFlags = 0x101;
const unsigned short kNoSignatureType = 0xffff;

void InheritScriptEntries(
    stl::map<ScriptLookupKey, stl::string>& destination,
    const stl::map<ScriptLookupKey, stl::string>& source)
{
    for (const auto& entry : source)
    {
        if (destination.find(entry.first) == destination.end())
            destination[entry.first] = entry.second;
    }
}

ScriptLookupPayload MakeOnKillLookupPayload()
{
    ScriptParameterSignature signature;
    signature.flags = g_onKillSignatureHeader;
    signature.type = g_onKillSignatureInvalidWord;
    signature.returnIsOut = static_cast<int>(g_onKillSignatureState);
    memcpy(signature.entries, g_onKillSignatureSlots, sizeof(signature.entries));

    ScriptLookupPayload payload;
    memcpy(&payload, &signature, sizeof(payload));
    return payload;
}

void InheritCommands(stl::list<unsigned int>& commands, const stl::list<unsigned int>& parentCommands,
                            const stl::list<unsigned int>& exclusions)
{
    for (unsigned int command : parentCommands)
    {
        if (stl::find(commands.begin(), commands.end(), command) == commands.end() &&
            stl::find(exclusions.begin(), exclusions.end(), command) == exclusions.end())
        {
            commands.push_back(command);
        }
    }
}

const unsigned int kScriptSignatureParameterCount = 16;
const unsigned int kBitsPerSignatureHeader = 16;
const unsigned int kSignatureHeaderWordCount = 2;

ScriptLookupPayload MakeScriptLookupPayload(unsigned short code, unsigned short sentinel,
    unsigned int state, const CommandSignatureSlot* parameters)
{
    ScriptLookupPayload payload;
    payload.words[0] = static_cast<unsigned int>(code) | (static_cast<unsigned int>(sentinel) << kBitsPerSignatureHeader);
    payload.words[1] = state;
    memcpy(payload.words + kSignatureHeaderWordCount, parameters, sizeof(CommandSignatureSlot) * kScriptSignatureParameterCount);
    return payload;
}

// Exposes a local variable to scripts through a temporary handle.
class ScopedAsyncHandle
{
public:
    explicit ScopedAsyncHandle(void* variable)
    {
        unsigned short allocated;
        handle = *AllocateAsyncHandle(&allocated, variable);
    }
    ~ScopedAsyncHandle()
    {
        ReleaseHandle(handle);
    }

    unsigned short handle;
};

ScriptLookupPayload MakeLookupPayloadFromLayout(unsigned short returnType, unsigned short headerSentinel,
    unsigned int storageWord, const CommandSignatureSlot (&slots)[16])
{
    struct SignatureLayout
    {
        unsigned short returnType;
        unsigned short headerSentinel;
        unsigned int storageWord;
        CommandSignatureSlot slots[16];
    };

    SignatureLayout signature = {returnType, headerSentinel, storageWord};
    memcpy(signature.slots, slots, sizeof(signature.slots));

    ScriptLookupPayload payload;
    memcpy(&payload, &signature, sizeof(payload));
    return payload;
}

// A signature's kind, header and parameter slots are separate globals laid out as one block, so copy them together.
ScriptLookupPayload MakeLookupPayload(const unsigned short& signatureStart)
{
    ScriptLookupPayload payload;
    memcpy(&payload, &signatureStart, sizeof(payload));
    return payload;
}

// Exposes a local variable to a script for as long as the object lives.
struct NonCopyableScopedAsyncHandle
{
    explicit NonCopyableScopedAsyncHandle(void* variable)
    {
        AllocateAsyncHandle(&handle, variable);
    }
    ~NonCopyableScopedAsyncHandle()
    {
        ReleaseHandle(handle);
    }
    NonCopyableScopedAsyncHandle(const NonCopyableScopedAsyncHandle&) = delete;
    NonCopyableScopedAsyncHandle& operator=(const NonCopyableScopedAsyncHandle&) = delete;

    unsigned short handle;
};

ScriptClassDefinition* FindCachedObjectClass(const char* className)
{
    CVXSCRegistry* registry = g_objectClassRegistry;
    auto entry = registry->classes.find(className);
    return entry != registry->classes.end() ? entry->second : nullptr;
}
}

void DerivedClassCollector::AppendMatchingDefinition(stl::string entryName, ScriptClassDefinition* definition)
{
    if (definition->IsDerivedFromName(requiredBaseClassName))
    {
        matchingDefinitions.push_back(definition);
    }
}

const char* GetRaceName(unsigned int race)
{
    switch (race)
    {
    case kGaulRace: return "Gaul";
    case kRomeRace: return "Rome";
    case kCarthageRace: return "Carthage";
    case kIberiaRace: return "Iberia";
    default: return kEmptyTextLiteral;
    }
}

const char* GetRaceLetterPrefix(unsigned int raceIndex, char lowercase)
{
    switch (raceIndex)
    {
    case kGaulRace: return lowercase ? kRacePrefixLowercaseG : kRacePrefixUppercaseG;
    case kRomeRace: return lowercase ? kAreaRadiusAttributeName : kRacePrefixUppercaseR;
    case kCarthageRace: return lowercase ? kRacePrefixLowercaseC : kRacePrefixUppercaseC;
    case kIberiaRace: return lowercase ? kRacePrefixLowercaseI : kRacePrefixUppercaseI;
    default: return kEmptyTextLiteral;
    }
}

void HandleScriptObjectDeath(CVXScriptObj* object)
{
    if (!object || object->Died)
        return;

    if (object->dwFlags & kSelectedObjectFlag)
        g_userInput->RemoveObjectFromSelection(object);
    GetObjectScriptDefinition(object)->RunOnDieScript(object);

    {
        stl::vector<unsigned short> ownerDeathItems;
        for (int index = static_cast<int>(object->GetItemCount()) - 1; index >= 0; --index)
        {
            CVXItem* item = object->GetItem(index);
            if (item->HasFlag(kOwnerDeathItemFlagIndex))
                ownerDeathItems.push_back(item->Handle);
        }

        CVXHero* hero = nullptr;
        if (object->dwFlags & kHeroObjectFlag)
            hero = static_cast<CVXHero*>(object);
        else if (object->dwFlags & kUnitObjectFlag)
            hero = static_cast<CVXUnit*>(object)->GetHero();

        stl::vector<unsigned short> relatedDeathItems;
        if (hero)
        {
            for (int index = static_cast<int>(hero->GetItemCount()) - 1; index >= 0; --index)
            {
                CVXItem* item = hero->GetItem(index);
                if (item->HasFlag(kRelatedDeathItemFlagIndex))
                    relatedDeathItems.push_back(item->Handle);
            }
        }

        for (auto handle = ownerDeathItems.rbegin(); handle != ownerDeathItems.rend(); ++handle)
        {
            CVXItem* item = static_cast<CVXItem*>(ResolveHandle(*handle));
            if (item)
                item->OnOwnerDeath();
        }
        for (auto handle = relatedDeathItems.rbegin(); handle != relatedDeathItems.rend(); ++handle)
        {
            CVXItem* item = static_cast<CVXItem*>(ResolveHandle(*handle));
            if (item)
                item->RunTargetedUseScript(object->Handle);
        }
    }

    object->DropAllItems(true, Point32{-1, -1});
    bool skipSelectionRemoval = false;
    if (object->dwFlags & kUnitObjectFlag)
    {
        g_game->RemovePartyUnit(static_cast<CVXUnit*>(object));
        if (object->dwFlags & kUnitObjectFlag)
        {
            skipSelectionRemoval =
                static_cast<CVXUnit*>(object)->GetUnitFlags(kSkipSelectionRemovalUnitFlag) != 0;
        }
    }

    if (!skipSelectionRemoval)
    {
        for (unsigned int playerIndex = 0; playerIndex < kPlayerCount; ++playerIndex)
        {
            for (unsigned int shortcutIndex = 0; shortcutIndex < kSelectionShortcutCount; ++shortcutIndex)
            {
                const unsigned short handle = object->Handle;
                g_game->players[playerIndex].selectionShortcuts[shortcutIndex].RemoveObject(&handle);
            }
        }
    }
    InvalidateObjsInSightQueriesForObject(object);
    InvalidateAttachedUnitsQueriesForHero(object);
    object->Died = 1;
}

// Compiler gap: not proven equal to the original (different: 35 of 82 trials agree. First difference: memory at 0x8: original leaves 0xbb1c0900, rebuilt leaves 0x00000900). The game runs the original machine code for this function.
ScriptClassDefinition::ScriptClassDefinition()
    : XmlTagHandler(), entityNames(), behaviorScripts(), resourceStorage()
{
    for (int index = 0; index != 4; ++index)
    {
        resourceStorage[index].textScript = nullptr;
    }

    entityOptionEnabled = false;
    health = kUnspecifiedClassProperty;
    minAttack = kUnspecifiedClassProperty;
    maxAttack = kUnspecifiedClassProperty;
    attackMode = kDefaultAttackMode;
    attackDelay = kUnspecifiedClassProperty;
    meleeDefense = kUnspecifiedClassProperty;
    rangedDefense = kUnspecifiedClassProperty;
    initialUnitFlags = kUnspecifiedClassProperty;
    foodRequired = kUnspecifiedClassProperty;
    sightRadius = kUnspecifiedClassProperty;
    attackRange = kUnspecifiedClassProperty;
    minimumAttackRange = kUnspecifiedClassProperty;
    repairRate = kUnspecifiedClassProperty;
    maxArmySize = kUnspecifiedClassProperty;
    numericPropertiesAfterMovementSpeed = kUnspecifiedClassProperty;
    radialDamageRadius = kUnspecifiedClassProperty;
    catapultTargetPriority = kUnspecifiedClassProperty;
    deathMagicEnabled = kUnspecifiedClassProperty;
    foodConsumptionEnabled = kUnspecifiedClassProperty;
    feedingEntries = kUnspecifiedClassProperty;
    foragingFoodRecovery = kUnspecifiedClassProperty;
    usesPlayerVisibility = kUnspecifiedClassProperty;
    damageStateRepairDisabled = kUnspecifiedClassProperty;
    garrisonExitInterval = kUnspecifiedClassProperty;
    selectionFlags = kUnspecifiedClassProperty;
    sharedBitmap = nullptr;

    mapName = "**Invalid**";
    alternateMapName = "**Invalid**";
    placementName = "**Invalid**";
    projectileAnimationName = "**Invalid**";
    projectileShadowName = "**Invalid**";
    projectileTrailName = "**Invalid**";
    projectileImpactName = "**Invalid**";
    ambientPrefix = "**Invalid**";
    environmentalSoundPrefix = "**Invalid**";
    projectileLaunchSlope = kUnspecifiedClassProperty;
    projectileLaunchHeight = kUnspecifiedClassProperty;
    help = "**Invalid**";
    cargoCapacity = kUnspecifiedClassProperty;
    removeWhenEmpty = kUnspecifiedClassProperty;
    parent = nullptr;
    entityResource = nullptr;
    entityResourceResolved = 0;
    scriptInheritanceResolved = false;
    listInheritanceResolved = false;
    inheritanceVisitState = 0;
    inheritanceDepth = 0;
    formationGroupKey = kUnspecifiedClassProperty;
    formationRadiusOverride = kUnspecifiedClassProperty;
    stepLength = kUnspecifiedClassProperty;
    formationRadius = kUnspecifiedClassProperty;
    movementSpeed = kUnspecifiedClassProperty;
    placementGridSize = kUnspecifiedClassProperty;

    behaviorScriptSources = "";
    behaviorScriptSources2 = "";
    behaviorScriptSources3 = "";
    behaviorScriptSources4 = "";
    behaviorScriptSources5 = "";
    behaviorScriptSources6 = "";
    behaviorScriptSources7 = "";
    behaviorScriptSources8 = "";
    behaviorScriptSources9 = "";
    behaviorScriptSources10 = "";
    behaviorScriptSources11 = "";
    behaviorScriptSources12 = "";
    behaviorScriptSources13 = "";
    behaviorScriptSources14 = "";
    behaviorScriptSources15 = "";
    behaviorScriptSources16 = "";
    behaviorScriptSources17 = "";
    behaviorScriptSources18 = "";
    behaviorScriptSources19 = "";
    behaviorScriptSources20 = "";
    behaviorScriptSources21 = "";
    behaviorScriptSources22 = "";
    behaviorScriptSources23 = "";
    behaviorScriptSources24 = "";
    behaviorScriptSources25 = "";
    behaviorScriptSources26 = "";
    behaviorScriptSources27 = "";
    behaviorScriptSources28 = "";

    behaviorScriptCount = 0;
    settlementMaxGarrisonUnits = kUnspecifiedClassProperty;
    settlementMaxPopulation = kUnspecifiedClassProperty;
    settlementInitialPopulation = kUnspecifiedClassProperty;
    settlementMaxGold = kUnspecifiedClassProperty;
    settlementMaxFood = kUnspecifiedClassProperty;
    settlementInitialGold = kUnspecifiedClassProperty;
    settlementInitialFood = kUnspecifiedClassProperty;
    deleteWithoutConfirmation = kUnspecifiedClassProperty;
    producesSettlementFood = kUnspecifiedClassProperty;
    producesSettlementGold = kUnspecifiedClassProperty;
    settlementCanBeAttacked = kUnspecifiedClassProperty;
    settlementCanBeCaptured = kUnspecifiedClassProperty;
    requiresGroupedDeletion = kUnspecifiedClassProperty;
    settlementResourceName = "**Invalid**";
    settlementTemplateName = settlementResourceName;
    editorCloneEnabled = kUnspecifiedClassProperty;
    teleportExitVector.x = kUnspecifiedClassProperty;
    teleportExitVector.y = kUnspecifiedClassProperty;
    settlementPopulationContribution = kUnspecifiedClassProperty;
    armyExperienceBonusPercent = kUnspecifiedClassProperty;
    positionChecksumMode = kUnspecifiedClassProperty;
    alternateProjectileAnimationName = "**Invalid**";
    captureHealthPercent = kUnspecifiedClassProperty;
    talkSound = "**Invalid**";
    selectionSound = talkSound;
    targetEligibility = kUnspecifiedClassProperty;
    usesWaterApproach = kUnspecifiedClassProperty;
    shipConstructionVariation = kUnspecifiedClassProperty;
    maxTransportUnits = kUnspecifiedClassProperty;
    inventoryCapacity = kUnspecifiedClassProperty;
    replenishedItemId = "**Invalid**";
    itemReplenishmentInterval = kUnspecifiedClassProperty;
    inventoryVisible = kUnspecifiedClassProperty;
    itemTypes = "**Invalid**";
    minimumItemLevel = kUnspecifiedClassProperty;
    levelPerItem = kUnspecifiedClassProperty;
    coverageMaskDisabled = kUnspecifiedClassProperty;
    unitFlagOption = kUnspecifiedClassProperty;
    settlementIconColor = "**Invalid**";
    healthBarYOffset = kUnspecifiedClassProperty;
    unitTemplateName = "**Invalid**";
    initialFlightHeight = kUnspecifiedClassProperty;
    explorationMarkerEnabled = kUnspecifiedClassProperty;
    extensionWord = kUnspecifiedExtensionWord;
}

ScriptClassDefinition::~ScriptClassDefinition()
{
    if (sharedBitmap)
        ReleaseSharedBitmap(sharedBitmap);

    for (PackedScriptStorage& storage : resourceStorage)
        ReleaseOwnedAllocation(storage);
}

EntityResource* ScriptClassDefinition::GetEntityResource()
{
    if (!entityResourceResolved)
    {
        LoadEntityResource();
        if (!entityResource && parent)
        {
            entityResource = parent->GetEntityResource();
        }
        entityResourceResolved = 1;
    }
    return entityResource;
}

int ScriptClassDefinition::HasEntityName()
{
    return !entityNames[0].text.empty() || !entityNames[g_game->season].text.empty();
}

const char* ScriptClassDefinition::LoadEntityResource()
{
    const stl::string& seasonalName = entityNames[g_game->season].text;
    const char* entityName = seasonalName.empty() ? entityNames[0].text.c_str() : seasonalName.c_str();
    if (!entityName || !*entityName)
    {
        return 0;
    }

    EntityResource* loadedResource;
    const char* error = ::LoadEntityResource(entityName, &loadedResource);
    if (error)
    {
        if (EnsureLogger()->reportInvalidThread)
        {
            LogFormatted(EnsureLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(EnsureLogger(), "Invalid entity (%s) specified for script class %s",
                entityName, className.c_str());
        }
        return error;
    }

    entityResource = loadedResource;
    return 0;
}

const char* ScriptClassDefinition::LoadFromXml(const char* filename)
{
    XmlParseContext context(this, g_memoryPointerPool, 0);
    const char* error = static_cast<const char*>(context.ParseFile(filename, ScriptClassXmlBufferCapacity));
    if (error)
    {
        return error;
    }

    if (className.empty())
    {
        Logger* logger = GetScriptClassLogger();
        if (logger->reportInvalidThread)
        {
            LogFormatted(logger, "\r\n ");
            LogFormattedWithContinuationPrefix(GetScriptClassLogger(),
                "Script class in file %s has no name", filename);
        }
        return g_iniInvalidIntegerError;
    }

    if (cppClassName.empty())
    {
        Logger* logger = GetScriptClassLogger();
        if (logger->reportInvalidThread)
        {
            LogFormatted(logger, "\r\n ");
            const char* name = className.c_str();
            LogFormattedWithContinuationPrefix(GetScriptClassLogger(),
                "Script class %s in file %s has no CPP class specified", name, filename);
        }
        return g_iniInvalidIntegerError;
    }

    return nullptr;
}

const char* ScriptClassDefinition::InheritProperties()
{
    if (!parent)
        return NULL;

    // The parent must be complete before its values can be handed down.
    if (const char* error = parent->InheritProperties())
        return error;

    inheritanceDepth = parent->inheritanceDepth + 1;

    InheritNumber(health, parent->health);
    InheritNumber(minAttack, parent->minAttack);
    InheritNumber(maxAttack, parent->maxAttack);
    InheritNumber(attackDelay, parent->attackDelay);
    InheritNumber(sightRadius, parent->sightRadius);
    InheritNumber(attackRange, parent->attackRange);
    InheritNumber(maxArmySize, parent->maxArmySize);
    InheritNumber(armyExperienceBonusPercent, parent->armyExperienceBonusPercent);
    InheritNumber(minimumAttackRange, parent->minimumAttackRange);
    InheritNumber(cargoCapacity, parent->cargoCapacity);
    InheritNumber(numericPropertiesAfterMovementSpeed, parent->numericPropertiesAfterMovementSpeed);
    InheritNumber(radialDamageRadius, parent->radialDamageRadius);
    InheritNumber(catapultTargetPriority, parent->catapultTargetPriority);
    InheritNumber(foodRequired, parent->foodRequired);
    InheritNumber(repairRate, parent->repairRate);
    InheritNumber(damageStateRepairDisabled, parent->damageStateRepairDisabled);
    InheritNumber(garrisonExitInterval, parent->garrisonExitInterval);
    InheritNumber(removeWhenEmpty, parent->removeWhenEmpty);
    InheritNumber(formationGroupKey, parent->formationGroupKey);
    InheritNumber(formationRadiusOverride, parent->formationRadiusOverride);
    InheritNumber(stepLength, parent->stepLength);
    InheritNumber(formationRadius, parent->formationRadius);
    InheritNumber(movementSpeed, parent->movementSpeed);
    InheritNumber(deathMagicEnabled, parent->deathMagicEnabled);
    InheritNumber(foodConsumptionEnabled, parent->foodConsumptionEnabled);
    InheritNumber(feedingEntries, parent->feedingEntries);
    InheritNumber(foragingFoodRecovery, parent->foragingFoodRecovery);
    InheritNumber(usesPlayerVisibility, parent->usesPlayerVisibility);
    InheritNumber(initialUnitFlags, parent->initialUnitFlags);
    InheritNumber(settlementPopulationContribution, parent->settlementPopulationContribution);
    InheritNumber(positionChecksumMode, parent->positionChecksumMode);
    InheritNumber(placementGridSize, parent->placementGridSize);

    InheritText(settlementTemplateName, parent->settlementTemplateName);
    InheritText(mapName, parent->mapName);
    InheritText(alternateMapName, parent->alternateMapName);
    InheritText(placementName, parent->placementName);
    InheritText(help, parent->help);
    InheritText(defenceGroup, parent->defenceGroup);
    InheritText(projectileAnimationName, parent->projectileAnimationName);
    InheritText(projectileShadowName, parent->projectileShadowName);
    InheritText(projectileTrailName, parent->projectileTrailName);
    InheritText(projectileImpactName, parent->projectileImpactName);
    InheritText(ambientPrefix, parent->ambientPrefix);
    InheritText(environmentalSoundPrefix, parent->environmentalSoundPrefix);
    InheritNumber(projectileLaunchSlope, parent->projectileLaunchSlope);
    InheritNumber(projectileLaunchHeight, parent->projectileLaunchHeight);

    InheritText(unitTemplateName, parent->unitTemplateName);
    InheritNumber(inventoryVisible, parent->inventoryVisible);
    InheritNumber(minimumItemLevel, parent->minimumItemLevel);
    InheritNumber(levelPerItem, parent->levelPerItem);
    InheritText(itemTypes, parent->itemTypes);
    InheritNumber(healthBarYOffset, parent->healthBarYOffset);
    InheritNumber(initialFlightHeight, parent->initialFlightHeight);

    // Properties that no ancestor specifies either fall back to a default.
    InheritNumber(placementGridSize, kDefaultPlacementGridSize);
    if (settlementTemplateName == kUnspecifiedText)
        settlementTemplateName = "";
    InheritNumber(garrisonExitInterval, 0);
    InheritNumberOrDefault(initialUnitFlags, parent->initialUnitFlags, 0);
    InheritNumberOrDefault(inventoryCapacity, parent->inventoryCapacity, 0);
    InheritNumberOrDefault(selectionFlags, parent->selectionFlags, kDefaultSelectionFlags);

    for (int index = 0; index < kResourceStorageCount; ++index)
        InheritResourceStorage(resourceStorage[index], parent->resourceStorage[index]);

    if (!sharedBitmap && parent->sharedBitmap)
    {
        sharedBitmap = parent->sharedBitmap;
        sharedBitmap->AddReference();
    }

    if (attackMode == kUnspecifiedAttackMode)
        attackMode = parent->attackMode;
    if (extensionWord == kInheritExtensionWordMarker)
        extensionWord = parent->extensionWord;
    InheritNumber(meleeDefense, parent->meleeDefense);
    InheritNumber(rangedDefense, parent->rangedDefense);

    for (stl::string ScriptClassDefinition::* sound : kAnimationSounds)
        InheritAnimationSound(this->*sound, parent->*sound);

    InheritNumber(requiresGroupedDeletion, parent->requiresGroupedDeletion);
    InheritNumber(settlementCanBeCaptured, parent->settlementCanBeCaptured);
    InheritNumber(settlementCanBeAttacked, parent->settlementCanBeAttacked);
    InheritNumber(producesSettlementGold, parent->producesSettlementGold);
    InheritNumber(producesSettlementFood, parent->producesSettlementFood);
    InheritNumber(deleteWithoutConfirmation, parent->deleteWithoutConfirmation);
    InheritNumber(settlementInitialFood, parent->settlementInitialFood);
    InheritNumber(settlementInitialGold, parent->settlementInitialGold);
    InheritNumber(settlementMaxFood, parent->settlementMaxFood);
    InheritNumber(settlementMaxGold, parent->settlementMaxGold);
    InheritNumber(settlementInitialPopulation, parent->settlementInitialPopulation);
    InheritNumber(settlementMaxPopulation, parent->settlementMaxPopulation);
    InheritNumber(settlementMaxGarrisonUnits, parent->settlementMaxGarrisonUnits);

    InheritText(settlementResourceName, parent->settlementResourceName);
    InheritText(alternateProjectileAnimationName, parent->alternateProjectileAnimationName);
    InheritText(selectionSound, parent->selectionSound);
    InheritText(talkSound, parent->talkSound);

    InheritNumber(editorCloneEnabled, parent->editorCloneEnabled);
    InheritNumber(captureHealthPercent, parent->captureHealthPercent);
    InheritNumber(targetEligibility, parent->targetEligibility);
    InheritNumber(usesWaterApproach, parent->usesWaterApproach);
    InheritNumber(shipConstructionVariation, parent->shipConstructionVariation);
    InheritNumber(maxTransportUnits, parent->maxTransportUnits);

    // These two only make sense together, so a half specified pair is replaced as a whole.
    if (teleportExitVector.x == kUnspecifiedNumber ||
        teleportExitVector.y == kUnspecifiedNumber)
    {
        teleportExitVector.x = parent->teleportExitVector.x;
        teleportExitVector.y = parent->teleportExitVector.y;
    }

    InheritText(replenishedItemId, parent->replenishedItemId);
    InheritNumber(itemReplenishmentInterval, parent->itemReplenishmentInterval);
    InheritNumber(coverageMaskDisabled, parent->coverageMaskDisabled);
    InheritNumber(unitFlagOption, parent->unitFlagOption);
    InheritNumber(explorationMarkerEnabled, parent->explorationMarkerEnabled);
    InheritText(settlementIconColor, parent->settlementIconColor);
    return NULL;
}

// Compiler gap: not proven equal to the original (different: 263 of 269 trials agree. First difference: memory at 0x10008604: original leaves 0x100000ff, rebuilt leaves 0x10002700). The game runs the original machine code for this function.
const char* ScriptClassDefinition::ResolveScriptInheritance()
{
    if (scriptInheritanceResolved)
        return nullptr;

    if (parent)
    {
        const char* error = parent->ResolveScriptInheritance();
        if (error)
            return error;

        unsigned int inheritedCount = 0;
        while (inheritedCount < parent->behaviorScriptCount && behaviorScriptCount < kMaximumBehaviorScripts)
        {
            unsigned int destinationIndex = behaviorScriptCount++;
            behaviorScripts[destinationIndex].name = parent->behaviorScripts[inheritedCount++].name;
        }

        if (inheritedCount < parent->behaviorScriptCount && GetScriptClassLogger()->reportInvalidThread)
        {
            LogFormatted(GetScriptClassLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetScriptClassLogger(), "class can't inherit behavior from parent. Too many behavior scripts");
        }

        InheritScriptEntries(eventScripts, parent->eventScripts);
        InheritScriptEntries(availabilityScripts, parent->availabilityScripts);
        InheritScriptEntries(behaviorScriptEntries, parent->behaviorScriptEntries);
    }

    ScriptParameterSignature signature;
    signature.flags = kUnspecifiedSignatureFlags;
    signature.type = kNoSignatureType;
    for (auto& parameter : signature.entries)
        parameter.flags = kUnspecifiedSignatureFlags;
    g_scriptCompilerDiagnostics->ParseParameterSignature(&signature, "void, Obj this");

    ScriptLookupPayload lookupPayload;
    memcpy(&lookupPayload, &signature, sizeof(lookupPayload));
    bool hasIdleMethod;
    {
        ScriptLookupKey idleKey("idle", lookupPayload);
        hasIdleMethod = eventScripts.find(idleKey) != eventScripts.end();
    }
    if (!hasIdleMethod)
    {
        if (GetScriptClassLogger()->reportInvalidThread)
        {
            LogFormatted(GetScriptClassLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetScriptClassLogger(), "Script class %s has no idle method", className.c_str());
        }
        return kMissingIdleMethodReturnTable[0];
    }

    scriptInheritanceResolved = true;
    return nullptr;
}

void ScriptClassDefinition::ResolveListInheritance()
{
    if (listInheritanceResolved)
        return;

    listInheritanceResolved = true;
    if (parent)
    {
        parent->ResolveListInheritance();
        InheritCommands(commonCommands, parent->commonCommands, inheritanceExclusions);
        InheritCommands(specificCommands, parent->specificCommands, inheritanceExclusions);
    }
    inheritanceExclusions.clear();
}

bool ScriptClassDefinition::GetBehaviorScript(unsigned int index, stl::string* destination)
{
    if (index >= behaviorScriptCount)
        return false;

    *destination = behaviorScripts[index].name;
    return true;
}

void ScriptClassDefinition::RunBehaviorScript(const char* name, CVXScriptObj* subject, unsigned int argument)
{
    if (!*name)
    {
        return;
    }

    ScriptLookupKey key(stl::string(name), MakeScriptLookupPayload(g_voidObjectCancellationSignature,
        g_voidObjectCancellationSignatureHeaderSentinel, g_behaviorSignatureState, g_voidObjectCancellationSignatureSlots));
    auto entry = behaviorScriptEntries.find(key);
    if (entry != behaviorScriptEntries.end())
    {
        ScriptObjectReference subjectReference = {subject->Handle, 0};
        ExecuteNamedScript(g_scriptLibrary, entry->second.c_str(), subjectReference, argument);
    }
}

void ScriptClassDefinition::RunOnDieScript(CHandleObject* subject)
{
    ScriptParameterSignature signature;
    signature.flags = g_onDieSignatureHeader;
    signature.type = g_onDieSignatureInvalidWord;
    signature.returnIsOut = g_onDieSignatureState;
    for (unsigned int index = 0; index < 16; ++index)
        memcpy(&signature.entries[index], &g_onDieSignatureSlots[index], sizeof(signature.entries[index]));

    ScriptLookupPayload payload;
    memcpy(&payload, &signature, sizeof(payload));
    ScriptLookupKey key("ondie", payload);
    auto entry = eventScripts.find(key);
    if (entry == eventScripts.end())
        return;

    ScriptObjectReference reference;
    reference.handle = subject->Handle;
    reference.offset = 0;
    ExecuteNamedScript(g_scriptLibrary, entry->second.c_str(), reference);
}

// Compiler gap: not proven equal to the original (different: 154 of 170 trials agree. First difference: memory at 0x1001a104: original leaves 0x00ff6c6c, rebuilt leaves 0x10006c6c). The game runs the original machine code for this function.
void ScriptClassDefinition::RunOnKillScript(CHandleObject* killer, CHandleObject* victim)
{
    ScriptLookupKey key(stl::string("onkill"), MakeOnKillLookupPayload());
    auto entry = eventScripts.find(key);
    if (entry == eventScripts.end())
        return;

    ScriptObjectReference victimReference = {victim->Handle, 0};
    ScriptObjectReference killerReference = {killer->Handle, 0};
    ExecuteNamedScript(g_scriptLibrary, entry->second.c_str(), killerReference, victimReference);
}

void ScriptClassDefinition::RunOnEnterScript(CHandleObject* entering, CHandleObject* previous)
{
    ScriptLookupPayload payload = MakeLookupPayload(
        g_onEnterSignatureHeader, g_onEnterSignatureInvalidWord,
        g_onEnterSignatureStorageWord, g_onEnterSignatureSlots);
    ScriptLookupKey key("onenter", payload);
    ScriptObjectReference previousReference{previous ? previous->Handle : InvalidScriptHandle, 0};
    auto script = eventScripts.find(key);
    if (script == eventScripts.end())
    {
        return;
    }

    ScriptObjectReference enteringReference{entering->Handle, 0};
    ExecuteNamedScript(g_scriptLibrary, script->second.c_str(), enteringReference, previousReference);
}

int ScriptClassDefinition::CheckCommandAvailability(const char* name, CHandleObject* source)
{
    bool available = true;
    ScriptLookupKey availabilityKey(name, MakeLookupPayloadFromLayout(g_boolObjectSignature,
        g_boolObjectSignatureHeaderSentinel, g_boolObjectSignatureStorageWord, g_boolObjectSignatureSlots));
    auto script = availabilityScripts.find(availabilityKey);
    if (script != availabilityScripts.end())
    {
        ScriptObjectReference sourceReference = {source->Handle, 0};
        const char* error;
        {
            ScopedAsyncHandle availableHandle(&available);
            ScriptObjectReference availableReference = {availableHandle.handle, 0};
            error = ExecuteNamedScript(g_scriptLibrary, script->second.c_str(), availableReference, sourceReference);
        }
        if (error)
        {
            return CommandScriptFailed;
        }
        return available ? CommandAllowed : CommandRejected;
    }

    ScriptLookupKey commandKey(name, MakeLookupPayloadFromLayout(g_voidObjectSignature,
        g_voidObjectSignatureHeaderSentinel, g_voidObjectSignatureStorageWord, g_voidObjectSignatureSlots));
    return eventScripts.find(commandKey) != eventScripts.end() ? CommandAllowed : CommandMissing;
}

int ScriptClassDefinition::CheckPointCommandAvailability(const char* name, CHandleObject* source, Point32* point)
{
    bool available = true;
    ScriptLookupKey availabilityKey(name, MakeLookupPayloadFromLayout(g_boolObjectPointSignature,
        g_boolObjectPointSignatureHeaderSentinel, g_boolObjectPointSignatureStorageWord,
        g_boolObjectPointSignatureSlots));
    auto script = availabilityScripts.find(availabilityKey);
    if (script != availabilityScripts.end())
    {
        ScriptObjectReference sourceReference = {source->Handle, 0};
        const char* error;
        {
            ScopedAsyncHandle availableHandle(&available);
            ScriptObjectReference availableReference = {availableHandle.handle, 0};
            error = ExecuteNamedScript(
                g_scriptLibrary, script->second.c_str(), availableReference, sourceReference, point->x, point->y);
        }
        if (error)
        {
            return CommandScriptFailed;
        }
        return available ? CommandAllowed : CommandRejected;
    }

    ScriptLookupKey commandKey(name, MakeLookupPayloadFromLayout(g_voidObjectPointSignature,
        g_voidObjectPointSignatureHeaderSentinel, g_voidObjectPointSignatureStorageWord,
        g_voidObjectPointSignatureSlots));
    return eventScripts.find(commandKey) != eventScripts.end() ? CommandAllowed : CommandMissing;
}

int ScriptClassDefinition::CheckObjectCommandAvailability(const char* name, CHandleObject* source, CHandleObject* target)
{
    if (!target)
    {
        return CommandMissing;
    }

    ScriptLookupKey availabilityKey(name, MakeLookupPayload(g_boolObjectPairSignature));
    auto script = availabilityScripts.find(availabilityKey);
    if (script != availabilityScripts.end())
    {
        bool available = true;
        ScriptObjectReference targetReference;
        targetReference.Initialize(target->Handle, 0);
        ScriptObjectReference sourceReference{source->Handle, 0};
        NonCopyableScopedAsyncHandle availableHandle(&available);
        ScriptObjectReference availableReference{availableHandle.handle, 0};
        const char* error = ExecuteNamedScript(
            g_scriptLibrary, script->second.c_str(), availableReference, sourceReference, targetReference);
        if (error)
        {
            return CommandScriptFailed;
        }
        return available ? CommandAllowed : CommandRejected;
    }

    ScriptLookupKey commandKey(name, MakeLookupPayload(g_voidObjectPairSignature));
    return eventScripts.find(commandKey) != eventScripts.end() ? CommandAllowed : CommandMissing;
}

void ScriptClassDefinition::InsertUniquePrimaryResolveEntry(unsigned int entry)
{
    InsertUniqueResolveEntry(commonCommands, entry);
}

void ScriptClassDefinition::InsertUniqueSecondaryResolveEntry(unsigned int entry)
{
    InsertUniqueResolveEntry(specificCommands, entry);
}

void ScriptClassDefinition::InsertUniqueTertiaryResolveEntry(unsigned int entry)
{
    InsertUniqueResolveEntry(inheritanceExclusions, entry);
}

CVXSCRegistry::CVXSCRegistry()
    : classes(stl::less<stl::string>()), initialized(0), primaryResolveCount(0), secondaryResolveCount(0)
{
}

CVXSCRegistry::~CVXSCRegistry()
{
    stl::vector<ScriptClassDefinition*> canonicalClasses;
    for (const auto& entry : classes)
    {
        if (entry.first == entry.second->className.c_str())
            canonicalClasses.push_back(entry.second);
    }
    for (ScriptClassDefinition* definition : canonicalClasses)
        delete definition;
}

const char* CVXSCRegistry::Initialize(const char* directory)
{
    if (initialized)
        return nullptr;

    const char* error = Load(directory);
    if (error)
        return error;

    initialized = 1;
    error = ResolveClassInheritance();
    if (error)
        return error;

    for (const auto& entry : classes)
    {
        error = entry.second->InheritProperties();
        if (error)
            return error;
        error = entry.second->ResolveScriptInheritance();
        if (error)
            return error;
    }
    return nullptr;
}

const char* CVXSCRegistry::Load(const char* directory)
{
    stl::string path(directory);
    stl::string fullName;
    path += '/';

    DialogFileSearch search;
    const char* error = g_findFirst(&search, directory);
    if (error)
    {
        if (GetScriptClassLogger()->reportInvalidThread)
        {
            LogFormatted(GetScriptClassLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetScriptClassLogger(), "Empty directory specified for CVXSCRegistry::Load");
        }
        return error;
    }

    for (;;)
    {
        const char* suffix = ".sc.xml";
        const size_t suffixLength = strlen(suffix);
        const size_t filenameLength = strlen(search.filename);
        if (_stricmp(search.filename + filenameLength - suffixLength, suffix) == 0)
        {
            fullName = path + search.filename;
            error = LoadClass(fullName.c_str());
            if (error)
            {
                if (GetLogger()->reportInvalidThread)
                {
                    LogFormatted(GetLogger(), "\r\n ");
                    LogFormattedWithContinuationPrefix(
                        GetLogger(), "CVXScriptClass::AddClass failed for %s", search.filename);
                }
                g_findClose(&search);
                return error;
            }
        }

        error = g_findNext(&search);
        if (error)
        {
            if (error == g_iniKeyNotFoundError || error == g_fileNotFoundError || error == g_errorNoMoreFiles)
            {
                return nullptr;
            }
            return error;
        }
    }
}

const char* CVXSCRegistry::ResolveClassInheritance()
{
    for (auto& entry : classes)
    {
        ScriptClassDefinition* scriptClass = entry.second;
        if (scriptClass->parentName.empty())
        {
            continue;
        }

        if (classes.find(scriptClass->parentName) == classes.end())
        {
            if (GetScriptClassLogger()->reportInvalidThread)
            {
                LogFormatted(GetScriptClassLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(
                    GetScriptClassLogger(), "Undefined class specified for parent of class %s",
                    scriptClass->className.c_str());
            }
            return g_undefinedParentClassError;
        }

        scriptClass->parent = classes[scriptClass->parentName];
    }

    for (auto& entry : classes)
    {
        ScriptClassDefinition* scriptClass = entry.second;
        ScriptClassDefinition* ancestor = scriptClass;
        do
        {
            ancestor = ancestor->parent;
        } while (ancestor && ancestor != scriptClass);

        if (ancestor || !scriptClass)
        {
            if (GetScriptClassLogger()->reportInvalidThread)
            {
                LogFormatted(GetScriptClassLogger(), "\r\n ");
                const char* className = scriptClass->className.c_str();
                LogFormattedWithContinuationPrefix(
                    GetScriptClassLogger(), "Script class %s derives from itself.", className);
            }
            return g_cyclicClassInheritanceError;
        }
    }
    return nullptr;
}

bool CVXSCRegistry::HasClass(const char* name)
{
    const stl::string className(name);
    const auto end = classes.end();
    return classes.find(className) != end;
}

const char* CVXSCRegistry::CreateObjectByName(const char* name, CVXMapObj** result)
{
    *result = nullptr;
    if (classes.find(stl::string(name)) == classes.end())
    {
        if (GetScriptClassLogger()->reportInvalidThread)
        {
            LogFormatted(GetScriptClassLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(
                GetScriptClassLogger(), "Attempting to instanciate an object of undefined class %s", name);
        }
        return g_iniKeyNotFoundError;
    }
    return CreateObject(classes[stl::string(name)], result);
}

const char* CVXSCRegistry::CreateObject(ScriptClassDefinition* description, CVXMapObj** result)
{
    if (!description)
    {
        return g_invalidCompressionArgumentError;
    }

    const stl::string& nativeClass = description->cppClassName;
    CVXMapObj* object;
    if (nativeClass == "CVXScriptObj")
    {
        object = new CVXScriptObj(description);
    }
    else if (nativeClass == "CVXUnit")
    {
        object = new CVXUnit(description);
    }
    else if (nativeClass == "CVXBuilding")
    {
        object = new CVXBuilding(description);
    }
    else if (nativeClass == "CVXBarrack")
    {
        object = new CVXBarrack(description);
    }
    else if (nativeClass == "CVXTownHall")
    {
        object = new CVXTownHall(description);
    }
    else if (nativeClass == "CVXHero")
    {
        object = new CVXHero(description);
    }
    else if (nativeClass == "CVXDruid")
    {
        object = new CVXDruid(description);
    }
    else if (nativeClass == "CVXGhost")
    {
        object = new CVXGhost(description);
    }
    else if (nativeClass == "CVXWagon")
    {
        object = new CVXWagon(description);
    }
    else if (nativeClass == "CVXCatapult")
    {
        object = new CVXCatapult(description);
    }
    else if (nativeClass == "CVXItemHolder")
    {
        object = new CVXItemHolder(description);
    }
    else if (nativeClass == "CVXArea")
    {
        object = new CVXArea(description);
    }
    else if (nativeClass == "CVXAdvArea")
    {
        object = new CVXAdvArea(description);
    }
    else if (nativeClass == "CVXSacrifice")
    {
        object = new CVXSacrifice(description);
    }
    else if (nativeClass == "CVXProtectiveSacrifice")
    {
        object = new CVXProtectiveSacrifice(description);
    }
    else if (nativeClass == "CVXDecor")
    {
        object = new CVXDecorObj(description);
    }
    else if (nativeClass == "CVXFeedback")
    {
        object = new CVXFeedback(description);
    }
    else if (nativeClass == "CVXMapObj")
    {
        object = new CVXMapObj(description, 1, 1, nullptr);
    }
    else if (nativeClass == "CVXGate")
    {
        object = new CVXGate(description);
    }
    else if (nativeClass == "CVXTavern")
    {
        object = new CVXTavern(description);
    }
    else if (nativeClass == "CVXTeleport")
    {
        object = new CVXTeleport(description);
    }
    else if (nativeClass == "CVXOutpost")
    {
        object = new CVXOutpost(description);
    }
    else if (nativeClass == "CVXShip")
    {
        object = new CVXShip(description);
    }
    else if (nativeClass == "CVXFlyingUnit")
    {
        object = new CVXFlyingUnit(description);
    }
    else
    {
        return g_invalidCompressionArgumentError;
    }

    *result = object;
    object->Initialize();
    return nullptr;
}

const char* CVXSCRegistry::LoadClass(const char* filename)
{
    ScriptClassDefinition* definition = new ScriptClassDefinition;
    const char* error = definition->LoadFromXml(filename);
    if (error)
    {
        if (GetScriptClassLogger()->reportInvalidThread)
        {
            LogFormatted(GetScriptClassLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetScriptClassLogger(),
                "Load of script class from file %s failed\n", filename);
        }
        delete definition;
        return error;
    }

    classes[definition->className] = definition;
    if (!definition->alias.empty())
    {
        classes[definition->alias] = definition;
    }
    return nullptr;
}

void CVXSCRegistry::ClearTreeEntryFlagsAndCounters()
{
    for (const auto& entry : classes)
    {
        ScriptClassDefinition* definition = entry.second;
        definition->inheritanceVisitState = 0;
        definition->entityResourceResolved = 0;
        definition->entityResource = 0;
    }
    primaryResolveCount = 0;
    secondaryResolveCount = 0;
}

int ScriptClassDefinition::IsBaseOf(ScriptClassDefinition* other)
{
    for (ScriptClassDefinition* current = other; current; current = current->parent)
    {
        if (current == this)
            return true;
    }
    return false;
}

int ScriptClassDefinition::IsDerivedFrom(ScriptClassDefinition* target)
{
    for (ScriptClassDefinition* current = this; current; current = current->parent)
    {
        if (current == target)
            return true;
    }
    return false;
}

int ScriptClassDefinition::IsDerivedFromName(const char* name)
{
    CVXSCRegistry* registry = g_objectClassRegistry;
    auto entry = registry->classes.find(stl::string(name));
    if (entry == registry->classes.end() || !entry->second)
        return false;

    for (ScriptClassDefinition* current = this; current; current = current->parent)
    {
        if (current == entry->second)
            return true;
    }
    return false;
}

ScriptClassDefinition* ScriptClassDefinition::FindCommonAncestor(ScriptClassDefinition* other)
{
    ScriptClassDefinition* shallower = this;
    ScriptClassDefinition* deeper = other;
    if (inheritanceDepth > other->inheritanceDepth)
    {
        shallower = other;
        deeper = this;
    }

    int depth = shallower->inheritanceDepth;
    while (depth < deeper->inheritanceDepth)
        deeper = deeper->parent;

    while (shallower && deeper && shallower != deeper)
    {
        shallower = shallower->parent;
        deeper = deeper->parent;
    }
    return shallower;
}

void CVXSCRegistry::LoadClassAndResolveNamedInheritance(const char* filename, const char* className)
{
    if (LoadClass(filename))
    {
        return;
    }

    auto entry = classes.find(stl::string(className));
    ScriptClassDefinition* definition = entry == classes.end() ? nullptr : entry->second;
    if (!ResolveClassInheritance() && !definition->InheritProperties())
    {
        definition->ResolveScriptInheritance();
    }
}

int StoredUnsignedOffset::Apply(int offset)
{
    return static_cast<int>(baseValue + static_cast<unsigned int>(offset));
}

void CheckClassRace(stl::string className, const ScriptClassDefinition* objectClass)
{
    if (objectClass->extensionWord > kIberiaRace)
        FormatSharedString("class %s has no race\n", className.c_str());
}

int IsPeacefulOrAnimal(CVXMapObj* object)
{
    if (!object || !object->GetSelectionClass())
    {
        return 0;
    }

    ScriptClassDefinition* peaceful = g_peacefulClassDefinition;
    if (!peaceful)
    {
        peaceful = FindCachedObjectClass(g_peacefulClassName);
        g_peacefulClassDefinition = peaceful;
        if (!peaceful)
        {
            return 0;
        }
    }

    if (!g_animalClassDefinition)
    {
        g_animalClassDefinition = FindCachedObjectClass(g_animalClassName);
        if (!g_animalClassDefinition)
        {
            return 0;
        }
        peaceful = g_peacefulClassDefinition;
    }

    if (object->GetSelectionClass()->IsDerivedFrom(peaceful))
    {
        return 1;
    }
    return object->GetSelectionClass()->IsDerivedFrom(g_animalClassDefinition) ? 1 : 0;
}

const char* ScriptClassDefinition::FindScriptEntryByNameAndPayload(const char* text, const void* payload)
{
    ScriptLookupKey key(stl::string(text), *static_cast<const ScriptLookupPayload*>(payload));
    auto entry = eventScripts.find(key);
    return entry == eventScripts.end() ? nullptr : entry->second.c_str();
}
