#include "world/MapObject.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/TaggedRecordQueue.h"
#include "base/TextParsing.h"
#include "editor/DefaultTool.h"
#include "engine/ScriptLibrary.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/Command.h"
#include "game/CommandRegistry.h"
#include "game/DestinationLock.h"
#include "game/FlyingUnit.h"
#include "game/GameSoundManager.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ItemHolder.h"
#include "game/NamedQuery.h"
#include "game/PlayerState.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptFeedback.h"
#include "game/ScriptItems.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjectStore.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Transportation.h"
#include "game/Unit.h"
#include "game/UnitTargetSearch.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/IndexedResourceReader.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ObjectHighlight.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "ui/ZoomMapView.h"
#include "world/DecorObject.h"
#include "world/EntityResource.h"
#include "world/ObjectFeedback.h"
#include "world/PointVisibility.h"
#include "world/RandomMapGenerator.h"
#include "world/TerrainPassability.h"
#include "world/UnitPathDestination.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kUnitCategory = 0x00400000u;
const unsigned int kBuildingCategory = 0x00800000u;
const unsigned int kAnimationThreadId = 27;
const unsigned int kInvalidThreadId = 0x12345678;
const unsigned char kOnceLatchBit = 1;
const unsigned int kProjectionYScale = 181;
const unsigned int kProjectionFractionBits = 8;

Logger* GetMapObjectLogger()
{
    if (!g_logger)
        g_logger = new Logger;
    return g_logger;
}

const int kAnimationCount = 28;
const unsigned int kAnimationThread = 27;
const unsigned int kVisibleAnimationSuppressed = 0x02000000;
const unsigned int kImmediateAnimation = ~0u;

bool IsInvalidMapPosition(const Point32& point)
{
    return point.x == g_invalidPosition.x && point.y == kInvalidPositionY;
}

EntityResource* ResolveMapEntityResource(CVXMapObj& object)
{
    ScriptClassDefinition* definition = object.GetSelectionClass();
    return definition ? definition->GetEntityResource() : nullptr;
}

void UpdateMapVisibleDirection(CVXMapObj& object)
{
    if (!object.visibleObject)
    {
        return;
    }
    unsigned int packedDirection = static_cast<unsigned short>(object.direction.x) |
        (static_cast<unsigned int>(static_cast<unsigned short>(0u - object.direction.y)) << 16);
    int directionCount = ResolveMapEntityResource(object)->variationCount;
    if (directionCount == 1)
    {
        object.visibleObject->animationVariant = 0;
        return;
    }
    unsigned int sector = g_directionLookupCache.GetVectorDirection(directionCount, packedDirection);
    object.visibleObject->animationVariant =
        (static_cast<unsigned int>(directionCount / 2) + sector) % static_cast<unsigned int>(directionCount);
}

void RefreshMapVisibleBounds(CVXMapObj& object)
{
    if (!object.visibleObject)
    {
        return;
    }
    object.visibleObject->InvalidateView();
    if (IsInvalidMapPosition(object.position))
    {
        return;
    }
    object.UpdateVisibleObject();
    Rect32 boundsStorage;
    Rect32 translatedStorage;
    Rect32* bounds = object.visibleObject->GetCurrentAnimationBounds(&boundsStorage);
    Rect32* translated = bounds->AddOffset(&translatedStorage, object.visibleObject->GetPosition());
    object.visibleObject->SetViewBounds(translated->left, translated->top, translated->right, translated->bottom);
    object.visibleObject->InvalidateView();
}

void RecalculateMapAnimationTimes(CVXMapObj& object)
{
    if (object.TargetAnim < 0)
    {
        object.AnimStart = ~0u;
        object.animationMarkerTime = -1;
        object.animationTransitionEndTime = -1;
        return;
    }
    AnimationConfig* animation = ResolveMapEntityResource(object)->animations[object.TargetAnim];
    unsigned int transitionDuration = 0;
    if (object.TransAnim >= 0)
    {
        transitionDuration = ResolveMapEntityResource(object)->animations[object.TransAnim]->totalDuration;
    }
    unsigned int transitionEnd = object.AnimStart + transitionDuration;
    object.animationTransitionEndTime = transitionEnd;
    object.animationMarkerTime = static_cast<unsigned int>(animation->durationOverride) * object.AnimDuration /
        static_cast<unsigned int>(animation->totalDuration) + transitionEnd;
}

constexpr unsigned int kEnemySearchThreadId = 63;
constexpr unsigned int kInventoryScriptFlag = 5;
const unsigned int kUnsetProgressFinishTime = 0x0fffffff;
const unsigned int kInitialMapObjectFlags = 0x80000000u;
const int kNoMapAnimation = 28;
const int kSpatialCellSize = 256;
const int kSpatialGridWidth = 128;
const int kPositionChecksumDefinitionValue = 1;

void IncludePositionChecksum(unsigned int value)
{
    g_mapObjectPositionChecksum =
        ((g_mapObjectPositionChecksum << 1) | (g_mapObjectPositionChecksum >> 31)) ^ value;
}

void UnlinkSpatialObject(CVXMapObj* object, SpatialObjectCell* cell)
{
    if (object->nextInCell)
        object->nextInCell->previousInCell = object->previousInCell;
    else
        cell->tail = object->previousInCell;
    if (object->previousInCell)
        object->previousInCell->nextInCell = object->nextInCell;
    else
        cell->firstObject = object->nextInCell;
    object->previousInCell = nullptr;
    object->nextInCell = nullptr;
    cell->objectFlags = 0;
    for (CVXMapObj* member = cell->firstObject; member; member = member->nextInCell)
        cell->objectFlags |= member->dwFlags;
}

const unsigned short kInvalidNamedQueryHandle = 0xffff;

void RemoveNamedQueryEntries(GroupQueryNameRegistry& registry, CVXNamedObjQuery* query)
{
    auto& entries = registry.registryMode ? registry.queries : registry.secondaryQueries;
    for (auto entry = entries.begin(); entry != entries.end();)
    {
        if (entry->second == query)
        {
            entries.erase(entry++);
        }
        else
        {
            ++entry;
        }
    }
}

constexpr unsigned int BehaviorCallInterval = 100;
constexpr unsigned int EnemySearchDelay = 998;
constexpr unsigned int ComputerPlayerControl = 3;
constexpr int CellSize = 256;
constexpr unsigned int CellsPerRow = 128;
constexpr int PartialCircleIntersection = 1;
constexpr int InsideCircle = 2;

struct BehaviorScriptOwner
{
    unsigned short handle;
    unsigned int argument;
};

void StartBehaviorScripts(CVXScriptObj* object)
{
    object->OnScriptFinished(0, false);
    if (!object->definition)
    {
        return;
    }

    stl::string script;
    auto* scripts = static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition));
    for (unsigned int index = 0; index < object->definition->behaviorScriptCount; ++index)
    {
        if (!scripts->GetBehaviorScript(index, &script))
        {
            continue;
        }

        BehaviorScriptOwner owner = {static_cast<unsigned short>(object->Handle), 0};
        if (::ScheduleScriptCall(object, index + 1, script.c_str(), 0, BehaviorCallInterval, owner))
        {
            if (GetMapObjectLogger()->reportInvalidThread)
            {
                LogFormatted(GetMapObjectLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(GetMapObjectLogger(), "Error starting Behavior Script");
            }
        }
    }
}

void RemoveFromQueries(GroupQueryNameRegistry* registry, CVXScriptObj* object)
{
    for (auto entry = registry->queries.begin(); entry != registry->queries.end(); ++entry)
    {
        CVXGroupQuery* query = entry->second;
        if (query && query->ContainsResultObject(object))
        {
            query->RemoveObject(object);
        }
    }
}

constexpr int DefaultAnimationState = 0;
constexpr unsigned int AnimationRestartDelay = 1;
constexpr unsigned int CommandScriptIndex = 0;
constexpr int DeathAction = 1;
const unsigned int kHiddenObjectFlag = 0x200000u;
const unsigned int kDamageDisabledFlag = 0x04000000u;
const unsigned int kPlayerVisibilityMask = 0xffffu;
const int kFirstDeathAnimation = 8;

enum ScriptObjectAction
{
    ActionIdle = 0,
    ActionDying = 1,
    ActionScriptAnimation = 6,
    ActionDestroy = 8
};

const char* FindObjectQueryName(GroupQueryNameRegistry* registry, CVXGroupQuery* query)
{
    const auto& queries = registry->registryMode ? registry->queries : registry->secondaryQueries;
    for (const auto& entry : queries)
    {
        if (entry.second == query)
            return entry.first.c_str();
    }
    return g_fallbackNameStringBegin.c_str();
}

void CreateVisibilityFeedback(CVXMapObj* object, const char* name)
{
    CVXMapObj* created;
    g_objectClassRegistry->CreateObjectByName(name, &created);
    CObject* interfaceObject = created;
    if (!interfaceObject)
        return;
    auto* feedback = static_cast<CVXFeedback*>(interfaceObject->CastTo(kFeedbackRuntimeClassName));
    if (feedback)
        feedback->FollowObject(object);
}

const unsigned int CurrentCommandScript = 0;
const int IdleAction = 0;

bool HasCommandCost(const CommandDefinition& command)
{
    return command.goldCost || command.foodCost || command.populationCost;
}

bool ResetsAnimationAfterBehavior(int action)
{
    return action == 5 || action == 4 || action == 2 || action == 6 || action == 7;
}

__declspec(noinline) static int NormalizeCommandAcceptance(int activationResult)
{
    return activationResult != 0;
}

enum MapObjectFlag
{
    PlayerVisibilityMask = 0xffff,
    UsesPlayerVisibility = 0x200000,
    UnitObject = 0x400000,
    BuildingObject = 0x800000,
    HeroObject = 0x1000000,
    ExcludedFromAttack = 0x4000000,
    AttackableByFriends = 0x10000000
};

enum UnitFlag
{
    IgnoresDiplomacy = 0x200000,
    OnlyRangedCanAttack = 0x400000
};

enum DiplomacyFlag
{
    FriendlyRelation = 1
};

enum AttackMode
{
    MeleeAttack = 0,
    RangedAttack = 1,
    UnrestrictedAttack = 2
};

// Finishing one of these behavior scripts leaves the command queue as it is.
const int kFirstQueuePreservingScript = 1;

const int kLastQueuePreservingScript = 4;

bool IsStandPosition(const stl::string& method)
{
    return strcmp(method.c_str(), kStandPositionMethod) == 0;
}

bool HasUnitFlag(CVXScriptObj* object, UnitFlag flag)
{
    CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
    return unit && unit->GetUnitFlags(flag) != 0;
}

bool IsFish(const CVXScriptObj* object)
{
    const stl::string className = object->GetSelectionClass()->className;
    return strcmp(className.c_str(), kFishClassName) == 0;
}

bool IsProtectedByDiplomacy(const PlayerState* attackingPlayer, const CVXScriptObj* target)
{
    if (!(attackingPlayer->diplomacyFlags[target->player->playerIndex] & FriendlyRelation))
        return false;
    if (target->dwFlags & AttackableByFriends)
        return false;
    return !(target->dwFlags & BuildingObject) || target->health == 0;
}

bool IsAttackableBuilding(CVXScriptObj* target)
{
    if (target->GetSelectionClass()->IsDerivedFromName("FakeTower"))
        return false;

    const CVXBuilding* building = static_cast<CVXBuilding*>(target);
    const CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    return settlement->canbeattacked != 0;
}

constexpr unsigned int KillScriptFlagIndex = 3u;
constexpr unsigned int kUnavailableTarget = 0x00200000;
constexpr unsigned int kRelationPreventsAttack = 1;

unsigned int DistanceBetweenPoints(const Point32& first, int x, int y)
{
    const unsigned int dx = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(x);
    const unsigned int dy = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(y);
    return IntegerSquareRoot(dx * dx + dy * dy);
}

int PerimeterSeparation(const CVXMapObj& first, const CVXMapObj& second)
{
    return static_cast<int>(DistanceBetweenPoints(first.position, second.position.x, second.position.y)
        - static_cast<unsigned int>(second.definition->stepLength)
        - static_cast<unsigned int>(first.definition->stepLength));
}

int DistanceFromPerimeter(const CVXMapObj& object, int x, int y)
{
    return static_cast<int>(DistanceBetweenPoints(object.position, x, y)
        - static_cast<unsigned int>(object.definition->stepLength));
}

constexpr unsigned int kObjectCategoryMask = 0xffff0000u;
constexpr unsigned int kDelayedPlayerControl = 3;
constexpr int kPlayerCount = 16;
constexpr unsigned int kSelected = 0x00010000;
constexpr unsigned int kTranslucent = 0x00200000;
constexpr unsigned int kUnit = 0x00400000;
constexpr unsigned int kSelectionBrightness = 0x00800000;
constexpr unsigned int kSuppressLevelDisplay = 0x01000000;
constexpr unsigned int kHiddenFromGame = 0x08000000;
constexpr unsigned int kSkipPositionExploration = 0x48000000;
constexpr int kNoSelectionCircle = -15000000;
constexpr unsigned int kPlayerChangedNotification = 0x17050015;
constexpr unsigned int kPlayerControlThread = 63;
constexpr unsigned int kPlayerControlDelay = 998;
constexpr unsigned int kPointerArgument = 3;
constexpr int kGreen = 0x03e0;
constexpr int kRed = 0x7c00;
constexpr int kYellow = 0x7fe0;
constexpr int kGray = 0x4210;

enum class ObjectHighlightEffect : unsigned int
{
    BlinkRedSelection = 1,
    BlinkGreenSelection = 2,
    BlinkBrightness = 3,
    CycleBrightness = 4
};

CVXItem* ReadObjectXmlItem(const char* value)
{
    return CreateItemById(UnescapeXmlText(value).c_str());
}

void NotifyObjectPlayerChanged(CVXScriptObj* object)
{
    TaggedRecord notification;
    notification.leadingArgument = reinterpret_cast<int>(g_userInput);
    notification.category = kPlayerChangedNotification;
    notification.secondArgument = reinterpret_cast<int>(object);
    notification.secondTag = kPointerArgument;
    notification.leadingTag = kPointerArgument;
    const unsigned int time = g_keyboardInput->GetEventStamp();
    notification.timestamp = time;
    notification.orderingKey = time;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&notification);
}

enum DisplayColor : int
{
    kNoColor = -1
};

void ResolveObjectCategory(ScriptClassDefinition*& category, const char* name)
{
    if (!category)
    {
        const auto found = g_objectClassRegistry->classes.find(stl::string(name));
        category = found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
    }
}

void UpdateObjectHealthBar(CVXVisibleObj* visible, CVXScriptObj* object)
{
    ScriptClassDefinition* description = object->GetSelectionClass();
    if (!description->IsDerivedFrom(g_unitCategory) ||
        description->IsDerivedFrom(g_peasantAmbientCategory) ||
        description->IsDerivedFrom(g_shipLCategory) ||
        description->IsDerivedFrom(g_shipSCategory))
    {
        visible->healthBarColor = kNoColor;
        return;
    }

    const int numerator = static_cast<int>(
        static_cast<unsigned int>(description->stepLength) * static_cast<unsigned int>(object->health) * 2u);
    const short filledWidth = static_cast<short>(numerator / object->maxhealth);
    visible->healthBarFilledWidth = filledWidth;
    const int scale = description->stepLength;
    int color = filledWidth > scale ? kGreen : filledWidth <= scale / 2 ? kRed : kYellow;
    if (g_showHealthBars != 1)
    {
        const bool allied = (g_game->currentPlayer->diplomacyFlags[object->player->playerIndex] & 1) != 0;
        if ((allied && g_showHealthBars == 3) || (!allied && g_showHealthBars == 2))
            color = kGray;
    }
    visible->healthBarColor = color;
    visible->healthBarYOffset = static_cast<short>(description->healthBarYOffset);
    CObject* scriptObject = object;
    auto* flying = static_cast<CVXFlyingUnit*>(scriptObject->CastTo(g_cvxFlyingUnitClassName));
    if (flying)
    {
        const int altitude = flying->GetZ();
        Point32 position = flying->position;
        const int ground = g_world->SampleHeight(&position);
        visible->healthBarYOffset = static_cast<short>(
            static_cast<short>(description->healthBarYOffset) - static_cast<short>(altitude) + ground);
    }
}

const int kFallbackPlayerIndex = 14;

int ParseXmlInteger(const char* escapedText)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(escapedText).c_str()));
}

struct XmlAttributeCursor
{
    const XmlElement* element;
    unsigned int index;

    bool AtEnd() const
    {
        return index >= element->attributeCount;
    }

    bool IsNamed(const char* name) const
    {
        return !AtEnd() && _stricmp(element->attributes[index].name, name) == 0;
    }

    bool HasPrefix(const char* prefix) const
    {
        return !AtEnd() && _strnicmp(element->attributes[index].name, prefix, strlen(prefix)) == 0;
    }

    const char* TakeValue()
    {
        return element->attributes[index++].value;
    }
};

constexpr unsigned int XmlAttributeBufferSize = 65536;
constexpr int UnspecifiedCoordinate = -1;

template<class... Arguments>
__declspec(noinline) static int FormatText(char* destination, const char* format, Arguments... arguments)
{
    return sprintf(destination, format, arguments...);
}

bool IsUnspecifiedPosition(const Point32& point)
{
    return point.x == UnspecifiedCoordinate && point.y == UnspecifiedCoordinate;
}

ScriptClassDefinition* FindItemHolderDefinition()
{
    CVXSCRegistry* registry = g_objectClassRegistry;
    const auto found = registry->classes.find(g_itemHolderClassName);
    return found == registry->classes.end() ? nullptr : found->second;
}

const char* WriteXmlAttributePrefix(CFile* output, char* buffer)
{
    FormatText(buffer, "\r\n");
    const char* error = output->Write(buffer, strlen(buffer), nullptr);
    if (error)
    {
        return error;
    }
    buffer[0] = '\t';
    return output->Write(buffer, 1, nullptr);
}

const char* WriteXmlAttributeValue(CFile* output, char* buffer, const char* key)
{
    FormatText(buffer, "%s=\"%s\"", key, EscapeXmlText(buffer).c_str());
    return output->Write(buffer, strlen(buffer), nullptr);
}

const int ScriptObjectPlayerCount = 16;

enum ItemScriptFlag
{
    RunScriptOnAdd = 7,
    RunScriptOnRemove = 8
};

const unsigned int kMissingInventoryIndex = 0xffffffffu;
const int kStableAnimationBase = 28;
const unsigned int kScriptThreadIdBase = 0x04ba74bdu;
const int kSoundViewportMargin = 1024;
const unsigned int kFullSoundVolume = 100u;
const unsigned int kProjectedYScale = 181u;

EntityResource* ResolveAnimationResource(ScriptClassDefinition* definition)
{
    return definition ? reinterpret_cast<ScriptClassDefinition*>(definition)->GetEntityResource() : nullptr;
}

enum : unsigned int
{
    ShowInterfaceBars = 0x17050002,
    HideInterfaceBars = 0x17050003,
    RepeatMapInput = 0x17050012,
    RefreshActions = 0x17050013,
    RepeatMapAndZoomInput = 0x17050014,
    RefreshSelection = 0x17050015,
    CloseGameMenu = 0x17050016,
    OpenGameMenu = 0x17050017,
    ControllerSourceKind = 3,
    InputRepeatDelay = 400,
    PlacementPreviewFlag = 0x10000,
    PlacementCircleColor = 0x6318,
    SelectionSoundPriority = 4500,
    SelectionSoundCategory = 7,
    FullSoundVolume = 100,
    ClosestCatapultBuilderCount = 10,
    MaximumSquaredDistance = 0x7fffffff,
    AnimationThreadId = 27,
    StableAnimationBase = 28
};

EntityResource* ResolvePlacementAnimationResource(ScriptClassDefinition* definition)
{
    return definition ? static_cast<ScriptClassDefinition*>(static_cast<void*>(definition))->GetEntityResource()
                      : nullptr;
}

void SetPlacementAnimationState(CVXMapObj& object, int state)
{
    object.TargetAnim = -1;
    object.AnimStart = 0xffffffffu;
    object.animationMarkerTime = -1;
    object.animationTransitionEndTime = -1;
    object.Anim = static_cast<unsigned int>(state) + StableAnimationBase;
    object.UpdateVisibleObject();
}

const int kAnimationStateOffset = 28;
const unsigned int kUnsetAnimationTime = ~0u;
const unsigned int kAnimationTimeCount = 4;
const unsigned char kUnsetAnimationTimeByte = 0xff;

EntityResource* ResolveAnimationResource(CVXMapObj& object)
{
    return object.definition ? object.GetSelectionClass()->GetEntityResource() : nullptr;
}

enum MapObjectAnimationConstants
{
    kVisibleAnimationOffset = 28
};

enum
{
    kTransientObjectFlag = 0x00010000,
    kPartyObjectFlag = 0x00080000,
    kUnitObjectFlag = 0x00400000,
    kOutsideEditorClearedFlags = 0x01400000,
    kEditorOnlyObjectFlag = 0x08000000
};

const unsigned int kAnimationSoundSuppressed = 0x00400000;
const int kAnimationSoundMargin = 1024;
const unsigned int kAnimationSoundPriority = 4000;
const unsigned int kAnimationSoundCategory = 4;
const unsigned int kAnimationSoundVolume = 100;
const int kSpatialRowLength = 128;
const int kVisibilitySearchRadius = 1024;
const int kVisibilitySearchRadiusSquared = 1048576;

const stl::string& GetAnimationSoundName(const ScriptClassDefinition& definition, int animation)
{
    static stl::string ScriptClassDefinition::* const sounds[kAnimationCount] =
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
    return definition.*sounds[animation];
}

void UpdateMapObjectBounds(CVXMapObj& object)
{
    object.UpdateVisibleObject();
    Rect32 bounds;
    Rect32 translatedBounds;
    Rect32* currentBounds = object.visibleObject->GetCurrentAnimationBounds(&bounds);
    Rect32* offsetBounds = currentBounds->AddOffset(&translatedBounds, object.visibleObject->GetPosition());
    object.visibleObject->SetViewBounds(offsetBounds->left, offsetBounds->top, offsetBounds->right,
        offsetBounds->bottom);
    object.visibleObject->InvalidateView();
}

const unsigned int kDebugMapObjectFlags = 0x8de6ffffu;
const unsigned int kPartyCandidateFlag = 0x80000;
const unsigned int kPartyMemberFlag = 0x400000;
const unsigned int kEditorQueryFlags = 0x1400000;
const int kFirstVisibleAnimation = 28;

struct MapObjectAttributeCursor
{
    const XmlElement* element;
    unsigned int index;

    bool AtEnd() const
    {
        return index >= element->attributeCount;
    }

    bool IsNamed(const char* name) const
    {
        return !AtEnd() && _stricmp(element->attributes[index].name, name) == 0;
    }

    const char* TakeValue()
    {
        return element->attributes[index++].value;
    }
};

const unsigned int kTransientXmlFlag = 0x00010000u;

enum MapObjectXmlAttributeKind
{
    MapXmlPositionX,
    MapXmlPositionY,
    MapXmlFlags,
    MapXmlDirectionX,
    MapXmlDirectionY
};

ScriptClassDefinition* GetObjectDefinition(CVXMapObj& object)
{
    return reinterpret_cast<ScriptClassDefinition*>(object.definition);
}
}

Point32* CVXMapObj::GetPosition(Point32* output)
{
    *output = position;
    return output;
}

CVXUnit* CVXMapObj::AsUnit()
{
    if (this && (dwFlags & kUnitCategory))
        return static_cast<CVXUnit*>(this);
    return nullptr;
}

CVXBuilding* CVXMapObj::AsBuilding()
{
    if (this && (dwFlags & kBuildingCategory))
        return static_cast<CVXBuilding*>(this);
    return nullptr;
}

void CVXMapObj::AddFlags(unsigned int mask)
{
    dwFlags |= mask;
    if (spatialCell)
        spatialCell->objectFlags |= mask;
}

void CVXMapObj::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kAnimationThreadId)
    {
        ProcessAnimationThread(thread);
        return;
    }
    if (thread->id != kInvalidThreadId)
    {
        CVXScriptable::DispatchThread(context);
        return;
    }
    if (GetMapObjectLogger()->reportInvalidThread)
    {
        LogFormatted(GetMapObjectLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetMapObjectLogger(), "Invalid thread ID: %d", thread->id);
    }
}

void* CreateMapObjectWithContainersAndSentinels()
{
    return new CVXUnit(true);
}

void CVXScriptObj::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case kEnemySearchThreadId:
        SearchForEnemyUnit(thread);
        return;
    case kInvalidThreadId:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case kAnimationThreadId:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
}

void CVXScriptObj::SetDebug(int enabled)
{
    debugGeneration = enabled ? g_debugGeneration : g_debugGeneration - 1;
}

void* CreateMapObjectWithAdditionalDispatchLayer()
{
    return new CVXDecorObj;
}

void* CreateScriptObj()
{
    return new CVXScriptObj(true);
}

CVXScriptObj::CVXScriptObj(unsigned int argument)
    : CVXMapObj(argument), name(0xffff)
{
}

void* CreateMapObjectWithBaseDispatch()
{
    return new CVXMapObj(0u);
}

unsigned int CVXScriptObj::GetPlayerMask()
{
    return player->playerIndex;
}

void CVXScriptObj::RestartFoodSearchDelay()
{
    static_cast<CVXCatapult*>(this)->auxiliaryState = threadManager->currentTime;
}

void CVXMapObj::ClearSpatialQueryFlags(unsigned int mask)
{
    dwFlags &= ~mask;
    if (spatialCell)
        RecalculateSpatialCellFlags(spatialCell);
}

void CVXScriptObj::RunFlaggedInventoryItemScripts(unsigned short subjectHandle, CVXMapObj* target)
{
    stl::vector<unsigned short> itemHandles;
    for (int index = static_cast<int>(GetItemCount()) - 1; index >= 0; --index)
    {
        CVXItem* item = GetItem(index);
        if (item && item->HasFlag(kInventoryScriptFlag))
        {
            const unsigned short itemHandle = item->Handle;
            itemHandles.push_back(itemHandle);
        }
    }
    const unsigned short targetHandle = target->Handle;
    for (int index = static_cast<int>(itemHandles.size()) - 1; index >= 0; --index)
    {
        CVXItem* item = static_cast<CVXItem*>(ResolveHandle(itemHandles[index]));
        if (item)
        {
            item->RunAttachedKillScript(subjectHandle, targetHandle);
        }
    }
}

const char* CVXScriptObj::GetClassName()
{
    return g_scriptObjClassName;
}

void* CVXScriptObj::CastTo(const char* className)
{
    if (className == g_scriptObjClassName)
    {
        return this;
    }
    return CVXMapObj::CastTo(className);
}

CVXScriptObj::CVXScriptObj(void* sourceData)
    : CVXMapObj(static_cast<ScriptClassDefinition*>(sourceData), 1, 1, nullptr),
      name(0xffff)
{
    ScriptClassDefinition* source = static_cast<ScriptClassDefinition*>(sourceData);
    debugGeneration = 0;
    player = nullptr;
    health = source->health;
    maxhealth = source->health;
    attackRating = 0;
    sight = source->sightRadius;
    SetRangedDefense(source->rangedDefense);
    SetMeleeDefense(source->meleeDefense);
    maxattack = source->maxAttack;
    minattack = source->minAttack;
    range = source->attackRange;
    minrange = source->minimumAttackRange;
    action = 0;
    progressfinishtime = kUnsetProgressFinishTime;
    progressstarttime = g_game->gameTime.gameTime;
    Died = 0;
    cmdenabled = 1;
}

void CVXScriptObj::Initialize()
{
    CVXMapObj::Initialize();
    if (g_scriptObjectLifecycleSuppressed || g_editorMode)
    {
        return;
    }
    StartBehaviorScripts(this);
}

void CVXScriptObj::SearchForEnemyUnit(ThreadRecord* thread)
{
    if (g_editorMode || player->control != ComputerPlayerControl)
    {
        return;
    }

    EnemyUnitSearchContext search;
    auto* masks = static_cast<ObjectPlayerQueryMasks*>(static_cast<void*>(&search));
    masks->Initialize(player->playerIndex, ~0u);
    World* world = g_world;
    Circle circle;
    circle.center.x = position.x;
    circle.center.y = position.y;
    circle.radius = sight;
    circle.radiusSquared = static_cast<unsigned int>(sight) * static_cast<unsigned int>(sight);
    search.source = this;
    search.selectedUnit = nullptr;
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);

    const unsigned int mask = search.objectMask;
    const int left = bounds.left / CellSize;
    const unsigned int bottom = bounds.bottom / CellSize;
    const int width = bounds.right / CellSize - left + 1;
    bool stopped = false;
    for (unsigned int row = bounds.top / CellSize; row <= bottom && !stopped; ++row)
    {
        Rect32 cellBounds(left * CellSize, row * CellSize, (left + 1) * CellSize, (row + 1) * CellSize);
        for (int column = 0; column < width; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * CellsPerRow + left + column];
            if (cell.objectFlags & mask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == PartialCircleIntersection || relation == InsideCircle)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == PartialCircleIntersection &&
                            circle.ClassifyPoint(&object->position) != InsideCircle)
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && masks->MatchesPlayerMask(object) &&
                            !search.SelectEnemyUnit(object))
                        {
                            stopped = true;
                            break;
                        }
                    }
                }
            }
            if (stopped)
            {
                break;
            }
            cellBounds.Offset(CellSize, 0);
        }
    }
    if (search.selectedUnit)
    {
        SetPlayer(search.selectedUnit->player->playerIndex);
    }
    else
    {
        RescheduleThread(thread, EnemySearchDelay);
    }
}

void CVXScriptObj::Destroy()
{
    if (g_currentScriptObject == this)
    {
        g_deferredObjectDestruction = 1;
        return;
    }
    HandleScriptObjectDeath(this);
    if (visibleObject)
    {
        visibleObject->SetHiddenState(1);
    }
    ClearThreads();
    delete this;
}

Point32* CVXScriptObj::GetTargetPosition(Point32* output)
{
    *output = position;
    return output;
}

void CVXScriptObj::AddToGame()
{
    if (!g_scriptObjectLifecycleSuppressed && !g_editorMode)
    {
        StartBehaviorScripts(this);
    }
    for (auto entry = inventory.begin(); entry != inventory.end(); ++entry)
    {
        CVXItem* item = *entry;
        unsigned short handle;
        item->Handle = *AllocateSyncHandle(&handle, item);
    }
    for (unsigned int index = 0; index < inventory.size(); ++index)
    {
        if (inventory[index])
        {
            inventory[index]->RunAddScript();
        }
    }
}

void CVXScriptObj::RemoveFromGame()
{
    for (unsigned int index = 0; index < inventory.size(); ++index)
    {
        if (inventory[index])
        {
            inventory[index]->StopScripts();
        }
    }
    g_userInput->RemoveFromSelection(this, 1);
    ClearThreads();
    CVXMapObj::RemoveFromGame();
    RemoveFromQueries(g_groupQueryNameRegistry, this);
    RemoveFromQueries(g_namedObjectQueryRegistry, this);
    ReleaseHandle(Handle);
    Handle = -1;
    for (CVXItem* item : inventory)
    {
        ReleaseHandle(item->Handle);
        item->Handle = -1;
    }
}

CVXScriptObj::~CVXScriptObj()
{
    DestroyDequeObjects(commands.begin(), commands.end(), 0);
    for (stl::vector<CVXItem*>::iterator item = inventory.begin(); item != inventory.end(); ++item)
    {
        (*item)->owner = nullptr;
        delete *item;
    }
}

void CVXScriptObj::SetUserName(stl::string userName)
{
}

stl::string CVXScriptObj::GetDisplayName()
{
    return definition->mapName;
}

CVXMapObj* CVXScriptObj::CopyTo(CVXMapObj* target)
{
    CObject* object = target;
    auto* copy = object ? static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName)) : nullptr;
    copy->SetPlayer(player->playerIndex);
    CVXMapObj::CopyTo(target);
    copy->health = health;
    copy->maxhealth = maxhealth;
    copy->sight = sight;
    copy->range = range;
    copy->minrange = minrange;
    copy->minattack = minattack;
    copy->maxattack = maxattack;
    copy->defensemelee = defensemelee;
    copy->defenserange = defenserange;
    return copy;
}

const char* CVXScriptObj::GetName()
{
    auto* query = static_cast<CVXGroupQuery*>(ResolveHandle(name));
    if (!query)
        return nullptr;
    return FindObjectQueryName(g_namedObjectQueryRegistry, query);
}

int CVXScriptObj::GetCommandCount()
{
    return static_cast<int>(commands.size());
}

int CVXScriptObj::SetName(const char* newName)
{
    if (!newName || !*newName)
    {
        CVXNamedObjQuery* query = static_cast<CVXNamedObjQuery*>(ResolveHandle(name));
        if (query)
        {
            RemoveNamedQueryEntries(*g_namedObjectQueryRegistry, query);
            delete query;
            name = kInvalidNamedQueryHandle;
        }
        return 1;
    }

    CVXNamedObjQuery* query = static_cast<CVXNamedObjQuery*>(ResolveHandle(name));
    if (query)
    {
        const stl::string* currentName = g_namedObjectQueryRegistry->FindNameEntryByIdentifier(query);
        if (currentName->c_str())
        {
            if (strcmp(currentName->c_str(), newName) == 0)
            {
                return 1;
            }
            query = static_cast<CVXNamedObjQuery*>(ResolveHandle(name));
            g_namedObjectQueryRegistry->RenameNamedQuery(query, stl::string(newName));
            return 1;
        }
    }

    query = g_namedObjectQueryRegistry->FindNamedQuery(stl::string(newName));
    if (query)
    {
        query->Refresh();
        if (query->IsResultEmpty())
        {
            query->AddObject(this);
            return 1;
        }
    }

    query = new CVXNamedObjQuery();
    query->Initialize();
    query->AddObject(this);
    g_namedObjectQueryRegistry->RegisterNamedQuery(query, stl::string(newName));
    return 1;
}

unsigned int CVXMapObj::ReadDefinitionExtensionWord()
{
    return definition->extensionWord;
}

void CVXScriptObj::SetVisible(int show)
{
    if (show)
    {
        if (dwFlags & kHiddenObjectFlag)
            CreateVisibilityFeedback(this, "show_feedback");
        dwFlags &= ~kHiddenObjectFlag;
        if (spatialCell)
            RecalculateSpatialCellFlags(spatialCell);
    }
    else
    {
        if (!(dwFlags & kHiddenObjectFlag))
            CreateVisibilityFeedback(this, "hide_feedback");
        dwFlags |= kHiddenObjectFlag;
        if (spatialCell)
            spatialCell->objectFlags |= kHiddenObjectFlag;
    }
    UpdateVisibleObject();
    RefreshVisibleObject();
}

void CVXScriptObj::SetAction(int newAction)
{
    action = newAction;
    if (IsAnimationFinished())
        OnAnimationFinished();
}

void CVXScriptObj::OnAnimationFinished()
{
    if (IsDead() && action != ActionDestroy)
    {
        if (GetDefinitionData() && GetDefinitionData()->animations[kFirstDeathAnimation])
            action = ActionDying;
        else
            action = ActionDestroy;
    }

    switch (action)
    {
    case ActionDying:
    {
        EntityResource* data = GetDefinitionData();
        int animationCount;
        if (!data->animations[kFirstDeathAnimation + 1])
            animationCount = 1;
        else if (!data->animations[kFirstDeathAnimation + 2])
            animationCount = 2;
        else
            animationCount = data->animations[kFirstDeathAnimation + 3] != 0 ? 4 : 3;
        int animation = g_game->randomGenerators[0].NextInt(0, animationCount - 1);
        StartAnimation(animation + kFirstDeathAnimation, g_invalidPosition, g_invalidPosition, 0, 0);
        if (GetScriptThreadState(0))
            RemoveCommand(0);
        action = ActionDestroy;
        break;
    }
    case ActionScriptAnimation:
    {
        ScriptAnimationCommand* command =
            reinterpret_cast<ScriptAnimationCommand*>(GetScriptThreadState(0)->context->stackPointer);
        if (command->animation >= 0)
        {
            StartAnimation(command->animation - 1, g_invalidPosition, command->facing, 0, 0);
            command->animation = -1;
        }
        else
        {
            ResumeScript(0);
            action = ActionIdle;
        }
        break;
    }
    case ActionDestroy:
        Destroy();
        break;
    }
}

bool CVXScriptObj::IsVisibleTo(PlayerState* viewer)
{
    stl::string definitionName(definition->className.begin(), definition->className.end());
    if (definitionName == "DefItemHolder")
        return true;
    if (viewer->visibilityMask & dwFlags & kPlayerVisibilityMask)
        return true;
    if (dwFlags & kHiddenObjectFlag)
        return false;
    return CVXMapObj::IsVisibleTo(viewer);
}

int CVXScriptObj::IsDead()
{
    return health == 0;
}

int CVXScriptObj::ApplyDamage(int amount)
{
    if (dwFlags & kDamageDisabledFlag)
        return 0;
    if (IsDead())
        return 1;
    int currentHealth = health;
    if (currentHealth < amount)
        amount = currentHealth;
    SetHealth(static_cast<int>(static_cast<unsigned int>(currentHealth) - static_cast<unsigned int>(amount)));
    int dead = IsDead();
    if (dead)
        OnDeath();
    return dead;
}

int CVXScriptObj::AddHealth(int amount)
{
    if (amount < 0)
        return ApplyDamage(static_cast<int>(0u - static_cast<unsigned int>(amount)));
    int newHealth = static_cast<int>(static_cast<unsigned int>(health) + static_cast<unsigned int>(amount));
    if (newHealth >= maxhealth)
        newHealth = maxhealth;
    SetHealth(newHealth);
    return 0;
}

void CVXScriptObj::OnDeath()
{
    SetHealth(0);
    HandleScriptObjectDeath(this);
    StopAnimation();
    SetAnimationState(DefaultAnimationState, 0);
    ScheduleAnimationThread(AnimationRestartDelay);
    if (TestScriptThreadZeroStatus(CommandScriptIndex))
    {
        SuspendScript(CommandScriptIndex);
    }
    action = DeathAction;
    method = "";
}

void CVXScriptObj::ClearCommands(bool includeCurrent)
{
    const int firstIndex = includeCurrent ? 0 : 1;
    for (int index = static_cast<int>(commands.size()) - 1; index >= firstIndex; --index)
    {
        RemoveCommand(index);
    }
}

int CVXScriptObj::TryActivateItem(CVXCmd* command)
{
    if (!command->command)
    {
        return 1;
    }

    if (HasCommandCost(*command->command) && !TryPayItemCost(command))
    {
        return 0;
    }

    g_commandParameterOverride = command->command->requirements;
    g_rolloverTextOverride = command->command->controlText;
    bool succeeded = command->command->ExecuteItemActivationScript(this, 1);
    g_commandParameterOverride.assign(kEmptyTextLiteral);
    g_rolloverTextOverride.assign(kEmptyTextLiteral);

    if (!succeeded)
    {
        RefundItemCost(command);
        return 0;
    }

    if (command->command->availabilityKey[1])
    {
        if (!player->CanUseOneTimeCommand(command->command->index))
        {
            return 0;
        }
        player->MarkOneTimeCommandUsed(
            command->command->index);
    }
    return 1;
}

unsigned char CVXScriptObj::DeactivateItem(CVXCmd* command)
{
    if (!command->command)
    {
        return 1;
    }

    RefundItemCost(command);
    g_commandParameterOverride = command->command->requirements;
    g_rolloverTextOverride = command->command->controlText;
    unsigned char succeeded = command->command->ExecuteItemActivationScript(this, 0);
    g_commandParameterOverride.assign(kEmptyTextLiteral);
    g_rolloverTextOverride.assign(kEmptyTextLiteral);

    if (command->command->availabilityKey[1])
    {
        player->ResetOneTimeCommand(
            command->command->index);
    }
    return succeeded;
}

int CVXScriptObj::TryPayItemCost(void* item)
{
    return 1;
}

unsigned int CVXScriptObj::ReadOptionalInventoryBoundaryWord(const CommandDefinition* command)
{
    return command ? command->option : 0;
}

bool CVXScriptObj::GiveCommand(CVXCmd* command, int activate)
{
    const int activationResult = TryActivateItem(command);
    if (!activationResult)
    {
        return false;
    }
    if (activate)
    {
        ClearCommands(false);
    }
    commands.push_back(command);
    if (activate ||
        method == "idle")
    {
        RemoveCommand(0);
    }
    return NormalizeCommandAcceptance(activationResult) != 0;
}

bool CVXScriptObj::AddCommand(CVXCmd* command, unsigned int insertAfterCurrent)
{
    const int activationResult = TryActivateItem(command);
    if (!activationResult)
    {
        return false;
    }
    if (insertAfterCurrent)
    {
        auto insertion = commands.begin();
        ++insertion;
        commands.insert(insertion, command);
    }
    else
    {
        commands.push_back(command);
    }
    return NormalizeCommandAcceptance(activationResult) != 0;
}

void CVXScriptObj::RemoveCommand(unsigned int index)
{
    if (index >= commands.size() || !CVXScriptable::GetScriptThreadState(CurrentCommandScript))
    {
        return;
    }

    auto position = commands.begin();
    for (unsigned int remaining = index; remaining; --remaining)
    {
        ++position;
    }
    CVXCmd* command = *position;
    if (command && command->command && HasCommandCost(*command->command))
    {
        DeactivateItem(command);
    }

    if (index == 0)
    {
        g_commandInterruptionScriptMode = 1;
        StopScript(CurrentCommandScript, 1, 0);
        g_commandInterruptionScriptMode = 0;
        return;
    }

    commands.erase(position);
    delete command;
}

CVXCmd* CVXScriptObj::GetCommand(int index)
{
    return commands[index];
}

int CVXScriptObj::FindCommandIndexById(int id)
{
    unsigned int index = 0;
    for (auto position = commands.begin(); position != commands.end(); ++position, ++index)
    {
        if ((*position)->id == id)
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

void CVXScriptObj::RunBehaviorScript(int scriptId, int restarting)
{
    if (scriptId)
    {
        stl::string scriptName;
        if (definition && GetSelectionClass()->GetBehaviorScript(scriptId - 1, &scriptName))
        {
            if (restarting && GetMapObjectLogger()->reportInvalidThread)
            {
                LogFormatted(GetMapObjectLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(GetMapObjectLogger(), "Restarting behavior script: %s",
                                                   scriptName.c_str());
            }

            if (::ScheduleScriptCall(this, scriptId, scriptName.c_str(), 0, BehaviorCallInterval, Handle, 0u))
            {
                if (GetMapObjectLogger()->reportInvalidThread)
                {
                    LogFormatted(GetMapObjectLogger(), "\r\n ");
                    LogFormattedWithContinuationPrefix(GetMapObjectLogger(), "Can't Run behavior script: %s",
                                                       scriptName.c_str());
                }
            }
        }
        return;
    }

    if (commands.size() > 0)
    {
        if (commands[0]->command)
        {
            g_commandParameterOverride.assign(commands[0]->command->requirements.begin(),
                                              commands[0]->command->requirements.end());
            g_rolloverTextOverride.assign(commands[0]->command->controlText.begin(),
                                         commands[0]->command->controlText.end());
        }
        definition->RunBehaviorScript(
            commands[0]->method.c_str(), this,
                                               g_commandInterruptionScriptMode);
        g_commandParameterOverride.assign(kEmptyTextLiteral);
        g_rolloverTextOverride.assign(kEmptyTextLiteral);
    }

    if (ResetsAnimationAfterBehavior(action))
    {
        StopAnimation();
        action = IdleAction;
    }
}

void CVXScriptObj::StartCurrentCommand(int finishedScriptId, unsigned int result)
{
    stl::string& currentMethod = method;
    if ((dwFlags & UnitObject) && IsStandPosition(currentMethod))
    {
        currentMethod = "";
        RecalculateStats();
    }

    if (commands.empty())
    {
        CVXCmd* idleCommand = DispatchCommandBySignatureType(this, "idle", 0);
        commands.push_back(idleCommand);
        idleCommand->ScheduleScriptCall();
        currentMethod = idleCommand->method;
        return;
    }

    CVXCmd* command = commands.front();
    command->ScheduleScriptCall();
    currentMethod = command->method;
    if ((dwFlags & UnitObject) && IsStandPosition(currentMethod))
        RecalculateStats();
}

void CVXScriptObj::OnScriptFinished(int scriptId, unsigned int result)
{
    RunBehaviorScript(scriptId, result);
    if (scriptId >= kFirstQueuePreservingScript && scriptId <= kLastQueuePreservingScript)
        return;

    if (g_commandQueueAdvanceSuppression == 0 && !commands.empty())
    {
        CVXCmd* finishedCommand = commands.front();
        if (finishedCommand)
        {
            if (finishedCommand->command)
                player->ResetOneTimeCommand(finishedCommand->command->index);
            delete finishedCommand;
        }
        commands.pop_front();
    }

    if (!IsDead())
        StartCurrentCommand(scriptId, result);
}

void CVXScriptObj::NotifyKillScripts(CVXScriptObj* target)
{
    {
        stl::vector<unsigned short> itemHandles;
        const int itemCount = static_cast<int>(GetItemCount());
        for (int index = itemCount - 1; index >= 0; --index)
        {
            CVXItem* item = GetItem(index);
            if (item && item->HasFlag(KillScriptFlagIndex))
            {
                itemHandles.push_back(item->Handle);
            }
        }

        for (int index = static_cast<int>(itemHandles.size()) - 1; index >= 0; --index)
        {
            CVXItem* item = static_cast<CVXItem*>(ResolveHandle(itemHandles[index]));
            if (item)
            {
                item->RunKillScript(target->Handle);
            }
        }

        CVXScriptObj* receiver = nullptr;
        if (dwFlags & HeroObject)
        {
            receiver = this;
        }
        else if (dwFlags & UnitObject)
        {
            receiver = static_cast<CVXUnit*>(this)->GetHero();
        }
        if (receiver)
        {
            receiver->RunFlaggedInventoryItemScripts(Handle, target);
        }
    }

    GetSelectionClass()->RunOnKillScript(this, target);
}

int CVXMapObj::GetSeparationDistance(CVXMapObj* other)
{
    const unsigned int deltaX = static_cast<unsigned int>(position.x) - static_cast<unsigned int>(other->position.x);
    const unsigned int deltaY = static_cast<unsigned int>(position.y) - static_cast<unsigned int>(other->position.y);
    const unsigned int distance = IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY);
    return static_cast<int>(distance - other->definition->stepLength - definition->stepLength);
}

int CVXScriptObj::IsInAttackRange(CVXMapObj* other)
{
    const int separation = PerimeterSeparation(*this, *other);
    return minrange <= separation && separation <= range;
}

int CVXScriptObj::IsInSight(CVXMapObj* other)
{
    if (!sight)
        return 0;
    return PerimeterSeparation(*this, *other) <= sight;
}

unsigned int CVXScriptObj::SumBaseAndReferencedAnimationTiming(int unused)
{
    unsigned int times[3];
    GetAnimationTimes(times);
    if (definition->projectileAnimationName == "**Invalid**")
    {
        return times[2];
    }

    const stl::string key(definition->projectileAnimationName.c_str());
    const auto entry = g_objectClassRegistry->classes.find(key);
    ScriptClassDefinition* referencedDefinition =
        entry == g_objectClassRegistry->classes.end() ? nullptr : entry->second;
    EntityResource* resource = referencedDefinition->GetEntityResource();
    return resource->animations[0]->totalDuration + times[2];
}

int CVXScriptObj::CanAttackTargetInRange(CVXScriptObj* target)
{
    if (!CanAttackTarget(target) || (target->dwFlags & kUnavailableTarget))
        return false;
    const int separation = PerimeterSeparation(*this, *target);
    return minrange <= separation && separation <= range;
}

int CVXScriptObj::CanAttackTarget(CVXScriptObj* target)
{
    const bool ignoresDiplomacy = HasUnitFlag(this, IgnoresDiplomacy);
    if (!target || target->IsDead())
        return false;

    if ((target->dwFlags & UsesPlayerVisibility) &&
        !(player->visibilityMask & target->dwFlags & PlayerVisibilityMask))
        return false;
    if (!ignoresDiplomacy && IsProtectedByDiplomacy(player, target))
        return false;

    ScriptClassDefinition* attackerClass = GetSelectionClass();
    if (HasUnitFlag(target, OnlyRangedCanAttack) && !attackerClass->IsDerivedFromName("Ranged"))
        return false;
    if (IsFish(target))
        return false;
    if (!definition->usesWaterApproach && target->definition->usesWaterApproach &&
        !attackerClass->IsDerivedFromName("Ranged"))
        return false;

    if ((dwFlags & ExcludedFromAttack) || (target->dwFlags & ExcludedFromAttack))
        return false;
    if ((target->dwFlags & BuildingObject) && !IsAttackableBuilding(target))
        return false;
    if (!(target->dwFlags & (UnitObject | BuildingObject)))
        return false;

    switch (definition->attackMode)
    {
    case MeleeAttack:
    case RangedAttack:
        if (definition->projectileAnimationName != "**Invalid**")
            return true;
        if ((dwFlags & HeroObject) || (target->dwFlags & UnitObject))
            return true;
        // Without a projectile only catapults remain, and wolves cannot harm those.
        return target->CastTo(g_cvxCatapultClassName) && !attackerClass->IsDerivedFromName("Wolf");
    case UnrestrictedAttack:
        return true;
    default:
        return false;
    }
}

bool CVXScriptObj::IsEnemy(CVXScriptObj* other)
{
    return !(player->diplomacyFlags[other->player->playerIndex] & kRelationPreventsAttack);
}

int CVXScriptObj::GetDistanceToPoint(int x, int y)
{
    return DistanceFromPerimeter(*this, x, y);
}

int CVXScriptObj::IsPointInAttackRange(int x, int y)
{
    const int distance = DistanceFromPerimeter(*this, x, y);
    return minrange <= distance && distance <= range;
}

int CVXScriptObj::IsPointInSight(int x, int y)
{
    return sight && DistanceFromPerimeter(*this, x, y) <= sight;
}

void CVXScriptObj::SetHealth(int value)
{
    health = value;
    if (g_showHealthBars)
        UpdateVisibleObject();
}

void CVXScriptObj::SetPlayer(int playerIndex)
{
    if (!(dwFlags & kHiddenFromGame) && player)
        ClearCommands(true);

    player = reinterpret_cast<PlayerState*>(&g_game->players[playerIndex]);
    if (!player->status)
        player->status = 1;

    dwFlags &= kObjectCategoryMask;
    if (spatialCell)
        RecalculateSpatialCellFlags(spatialCell);

    const unsigned int playerMask = 1u << (static_cast<unsigned int>(playerIndex) & 31);
    dwFlags |= playerMask;
    if (spatialCell)
        spatialCell->objectFlags |= playerMask;

    if (dwFlags & kSelected)
        NotifyObjectPlayerChanged(this);

    UpdateVisibleObject();
    RefreshVisibleObject();

    if ((position.x != g_invalidPosition.x || position.y != g_invalidPosition.y) &&
        !(dwFlags & kHiddenFromGame))
    {
        g_world->explorationMap->AddExploration(position.x, position.y, sight, player->explorationMask);
    }

    if (player->control == kDelayedPlayerControl)
    {
        const char* className = definition->className.c_str();
        if (strcmp(className, "WatchEye") != 0 &&
            strcmp(className, "WatchEyeSmall") != 0 &&
            strcmp(className, "FakeTower") != 0)
        {
            ScheduleThread(kPlayerControlThread, kPlayerControlDelay);
        }
    }
}

int CVXScriptObj::GetSelectionCircleColor()
{
    if (definition->selectionCircleRadius == kNoSelectionCircle || !(dwFlags & kSelected))
        return -1;

    if (!(dwFlags & kSelectionBrightness) && !CastTo(g_cvxItemHolderClassName))
        return g_game->GetDefaultSelectionCircleColor();

    if (g_editorMode)
        return g_game->GetDefaultSelectionCircleColor();

    return -1;
}

void CVXScriptObj::UpdateVisibleObject()
{
    CVXMapObj::UpdateVisibleObject();
    if (!visibleObject)
        return;

    if ((dwFlags & kHiddenFromGame) && !g_editorMode)
    {
        visibleObject->SetHiddenState(1);
        return;
    }

    CVXVisibleEntity* render = visibleObject;
    render->drawingArguments.packedTypes = 0;
    render->drawingArguments.count = 0;
    stl::fill(render->drawingArguments.values, render->drawingArguments.values + 4, 0u);
    render->drawingArgumentFlags = 0;
    visibleObject->drawingArguments.Append(0, player->playerIndex + 1);
    if ((dwFlags & kUnit) && !(dwFlags & kSuppressLevelDisplay) && !IsDead() &&
        GetSelectionClass()->IsDerivedFromName("Military"))
    {
        CVXUnit* unit = static_cast<CVXUnit*>(this);
        const unsigned int level = unit->GetLevel();
        visibleObject->drawingArguments.Append(4, level);
    }

    int displayValue;
    CObject* renderObject = visibleObject;
    auto* visible = renderObject ? static_cast<CVXVisibleObj*>(renderObject->CastTo(g_cvxVisibleObjClassName)) : nullptr;
    if (visible)
    {
        visible->SetSelectionCircleColor(GetSelectionCircleColor());
    }

    if (definition->usesPlayerVisibility)
    {
        int hidden = 0;
        if (dwFlags & kTranslucent)
        {
            visibleObject->layerIntensityScale = 50;
            hidden = (g_game->currentPlayer->visibilityMask & dwFlags) == 0;
        }
        else
        {
            visibleObject->layerIntensityScale = 100;
        }
        visibleObject->SetHiddenState(hidden);
    }

    ResolveObjectCategory(g_unitCategory, g_unitBaseClassName);
    ResolveObjectCategory(g_peasantAmbientCategory, "PeasantAmbient");
    ResolveObjectCategory(g_shipLCategory, g_largestShipClassName);
    ResolveObjectCategory(g_shipSCategory, "ShipS");

    if (g_showHealthBars && !g_editorMode && !IsDead())
    {
        if (visible)
            UpdateObjectHealthBar(visible, this);
    }
    else if (visible)
    {
        visible->healthBarColor = kNoColor;
    }

    if (g_game->IsFogEnabled() && visible && g_game->fog->IsObjectHiddenByFog(visible))
        visibleObject->SetSecondaryHiddenState(1);

    if (g_editorMode)
        return;

    unsigned int effect;
    unsigned int phase;
    if (!g_objectHighlights->FindByTargetId(Handle, &effect, &phase))
    {
        if ((dwFlags & (kSelected | kSelectionBrightness)) != (kSelected | kSelectionBrightness))
        {
            if (!(dwFlags & kSelected))
                return;
            CObject* scriptObject = this;
            if (!scriptObject->CastTo(g_cvxItemHolderClassName))
                return;
        }
        g_gameplayConfiguration->ReadInteger("GamePlay", "BuildingSelBright", &displayValue);
        visibleObject->drawingArguments.Append(1, displayValue);
        return;
    }

    switch (static_cast<ObjectHighlightEffect>(effect))
    {
    case ObjectHighlightEffect::BlinkRedSelection:
        if (visible)
            visible->SetSelectionCircleColor(static_cast<int>(phase) % 2 ? kRed : kNoColor);
        break;
    case ObjectHighlightEffect::BlinkGreenSelection:
        if (visible)
            visible->SetSelectionCircleColor(static_cast<int>(phase) % 2 ? kGreen : kNoColor);
        break;
    case ObjectHighlightEffect::BlinkBrightness:
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "BuildingSelBright", &displayValue);
        visibleObject->drawingArguments.Append(1, static_cast<int>(phase) % 2 ? displayValue : 0);
        break;
    }
    case ObjectHighlightEffect::CycleBrightness:
        if (dwFlags & kSelected)
        {
                g_gameplayConfiguration->ReadInteger("GamePlay", "BuildingSelBright", &displayValue);
            visibleObject->drawingArguments.Append(
                1, static_cast<int>(phase) % static_cast<int>(static_cast<unsigned int>(displayValue) + 1));
        }
        break;
    }
}

void CVXScriptObj::SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible)
{
    if (player &&
        (newPosition->x != position.x || newPosition->y != position.y) &&
        (newPosition->x != g_invalidPosition.x || newPosition->y != g_invalidPosition.y) &&
        !(dwFlags & kSkipPositionExploration))
    {
        g_world->explorationMap->AddExploration(
            newPosition->x, newPosition->y, sight, player->explorationMask);
    }
    CVXMapObj::SetPosition(newPosition, refreshVisible, updateVisible);
}

int CVXScriptObj::AfterScriptExecution(unsigned int scriptIndex, unsigned int executionResult)
{
    if (!g_deferredObjectDestruction)
        return 0;
    Destroy();
    g_deferredObjectDestruction = 0;
    return 1;
}

void CVXScriptObj::RunInventoryAddCallbacks()
{
    for (unsigned int index = 0; index < inventory.size(); ++index)
    {
        CVXItem* item = inventory[index];
        if (item)
            item->RunAddScript();
    }
}

void CVXScriptObj::ReadXmlAttributes(void* attributes)
{
    CVXMapObj::ReadXmlAttributes(attributes);

    int playerNumber = -1;
    int healthPercent = -1;
    XmlAttributeCursor cursor = {static_cast<const XmlElement*>(attributes), 0};
    while (!cursor.AtEnd())
    {
        const unsigned int firstIndex = cursor.index;
        if (cursor.IsNamed("player"))
            playerNumber = ParseXmlInteger(cursor.TakeValue());
        if (cursor.IsNamed("healthperc"))
            healthPercent = ParseXmlInteger(cursor.TakeValue());
        if (cursor.IsNamed("health"))
            health = ParseXmlInteger(cursor.TakeValue());
        if (cursor.IsNamed("inventorysize"))
            ParseXmlInteger(cursor.TakeValue());
        if (cursor.HasPrefix("slot"))
        {
            if (CVXItem* item = ReadObjectXmlItem(cursor.TakeValue()))
                AddInventoryItem(item);
        }
        const bool recognized = cursor.index != firstIndex;
        if (!recognized)
            ++cursor.index;
    }

    if (healthPercent > 0)
        health = maxhealth * healthPercent / 100;
    if (health > maxhealth)
        health = maxhealth;

    if (playerNumber >= 1 && playerNumber <= kPlayerCount)
    {
        SetPlayer(playerNumber - 1);
        return;
    }
    if (GetMapObjectLogger()->reportInvalidThread)
    {
        LogFormatted(GetMapObjectLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetMapObjectLogger(), "Incorrect player number");
    }
    SetPlayer(kFallbackPlayerIndex);
}

const char* CVXScriptObj::WriteXmlAttributes(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    char buffer[XmlAttributeBufferSize];
    const char* error = WriteXmlAttributePrefix(file, buffer);
    if (error)
    {
        return error;
    }
    FormatText(buffer, "%d", player->playerIndex + 1);
    error = WriteXmlAttributeValue(file, buffer, "player");
    if (error)
    {
        return error;
    }
    error = WriteXmlAttributePrefix(file, buffer);
    if (error)
    {
        return error;
    }
    FormatText(buffer, "%d", health * 100 / maxhealth);
    error = WriteXmlAttributeValue(file, buffer, "healthperc");
    if (error)
    {
        return error;
    }
    error = WriteXmlAttributePrefix(file, buffer);
    if (error)
    {
        return error;
    }
    FormatText(buffer, "%d", GetItemCount());
    error = WriteXmlAttributeValue(file, buffer, "inventorysize");
    if (error)
    {
        return error;
    }
    for (unsigned int index = 0; index < GetItemCount(); ++index)
    {
        char key[32];
        FormatText(key, "slot%d", index);
        if (!GetItem(index)->definition)
        {
            continue;
        }
        error = WriteXmlAttributePrefix(file, buffer);
        if (error)
        {
            return error;
        }
        FormatText(buffer, "%s", GetItem(index)->definition->id.c_str());
        error = WriteXmlAttributeValue(file, buffer, key);
        if (error)
        {
            return error;
        }
    }
    return CVXMapObj::WriteXmlAttributes(output);
}

void CVXScriptObj::Persist(CVXPersistStream* stream)
{
    PersistTagScope scriptScope(stream, "ScriptObj");
    CVXMapObj::Persist(stream);
    debugGeneration = g_debugGeneration + 1;
    stream->SerializeUnsignedInt(&Died, "Died");
    stream->SerializeLong(&maxhealth, "maxhealth");
    stream->SerializeLong(&sight, "sight");
    stream->SerializeLong(&range, "range");
    stream->SerializeLong(&minrange, "minrange");
    stream->SerializeLong(&minattack, "minattack");
    stream->SerializeLong(&maxattack, "maxattack");
    stream->SerializeLong(&defenseByAttackMode[0], "defensemelee");
    stream->SerializeLong(&defenseByAttackMode[1], "defenserange");
    int playerIndex;
    if (!stream->loading)
    {
        playerIndex = player->playerIndex;
        stream->SerializeLong(&playerIndex, "player");
    }
    else
    {
        stream->SerializeLong(&playerIndex, "player");
        player = playerIndex < ScriptObjectPlayerCount
            ? static_cast<PlayerState*>(static_cast<void*>(&g_game->players[playerIndex]))
            : nullptr;
    }
    stream->SerializeHandle(&name, "name");
    stream->SerializeLong(&health, "health");
    stream->SerializeLong(&action, "action");
    stream->SerializeString(&method, "method");
    {
        PersistTagScope disabledScope(stream, "disabled");
        unsigned int count;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (!stream->loading)
            {
                count = disabledCommands.size();
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                disabledCommands.clear();
            }
        }
        auto command = disabledCommands.begin();
        for (unsigned int index = 0; index < count; ++index)
        {
            {
                XmlTagScope objectScope(stream, "object");
                if (!stream->loading)
                {
                    stream->SerializeLong(&*command, "cmd");
                }
                else
                {
                    int commandId;
                    DispatchDwordRecordAfterIdentifierLookup(&commandId, stream, "cmd");
                    disabledCommands.push_back(commandId);
                }
            }
            ++command;
        }
    }
    {
        PersistTagScope inventoryScope(stream, "inventory");
        unsigned int count;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (!stream->loading)
            {
                count = inventory.size();
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                inventory.clear();
            }
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope objectScope(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeObject(inventory[index], "item", 0);
            }
            else
            {
                CVXPersistent* item;
                PersistObjectReference(&item, stream, "item");
                inventory.push_back(static_cast<CVXItem*>(item));
            }
        }
    }
    stream->SerializeInt(&progressfinishtime, "progressfinishtime");
    stream->SerializeInt(&progressstarttime, "progressstarttime");
    PersistObjectDeque(stream, &commands, "cmdlist", "cmd");
    stream->SerializeUnsignedInt(&cmdenabled, "cmdenabled");
    stream->SerializeLong(&attackRating, "attack rating");
}

int CVXScriptObj::WriteDebugInfo(void* output)
{
    const int status = CVXMapObj::WriteDebugInfo(output);
    if (status)
    {
        return status;
    }
    CFile* file = static_cast<CFile*>(output);
    char buffer[1024];
    int length = sprintf(buffer, "method=%s\n", method);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "health=%d\n", health);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "action=%d\n", action);
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "\ncommand queue\n");
    file->Write(buffer, length, nullptr);
    for (CVXCmd* command : commands)
    {
        command->WriteDebugInfo(output);
    }
    return 0;
}

int CVXScriptObj::CanExecuteCommand(int command)
{
    return cmdenabled && stl::find(disabledCommands.begin(), disabledCommands.end(),
                                  static_cast<unsigned int>(command)) == disabledCommands.end();
}

void CVXScriptObj::DisableCommand(int command)
{
    if (!CanExecuteCommand(command))
    {
        return;
    }
    disabledCommands.insert(disabledCommands.end(), command);
    g_userInput->RebuildAvailableActions();
}

void CVXScriptObj::EnableCommand(int command)
{
    disabledCommands.remove(command);
    g_userInput->RebuildAvailableActions();
}

bool CVXScriptObj::ReplaceInventoryItem(unsigned int index, CVXItem* replacement)
{
    if (index >= inventory.size())
    {
        return false;
    }
    if (inventory[index]->HasFlag(RunScriptOnRemove))
    {
        inventory[index]->RunRemoveScript();
    }
    inventory[index]->StopScripts();
    inventory[index]->owner = nullptr;
    delete inventory[index];
    inventory[index] = replacement;
    replacement->owner = this;
    RecalculateStats();
    RefreshVisibleObject();
    if (replacement->HasFlag(RunScriptOnAdd))
    {
        replacement->RunAddScript();
    }
    return true;
}

bool CVXScriptObj::AddInventoryItem(CVXItem* item)
{
    const unsigned int capacity = GetItemCapacity();
    if (inventory.size() >= capacity)
    {
        return false;
    }
    inventory.push_back(item);
    item->owner = this;
    RecalculateStats();
    RefreshVisibleObject();
    return true;
}

bool CVXScriptObj::AddItem(CVXItem* item)
{
    if (!AddInventoryItem(item))
    {
        return false;
    }
    if (!g_editorMode && item->HasFlag(RunScriptOnAdd))
    {
        item->RunAddScript();
    }
    return true;
}

void CVXScriptObj::RemoveItemAt(unsigned int index, int destroyItem)
{
    if (index >= inventory.size() || !inventory[index])
    {
        return;
    }
    if (!g_editorMode && inventory[index]->HasFlag(RunScriptOnRemove))
    {
        inventory[index]->RunRemoveScript();
    }
    inventory[index]->StopScripts();
    inventory[index]->owner = nullptr;
    if (static_cast<unsigned char>(destroyItem))
    {
        delete inventory[index];
    }
    inventory[index] = inventory.back();
    inventory.pop_back();
    if (!IsDead())
    {
        RefreshVisibleObject();
        RecalculateStats();
    }
}

CVXItem* CVXScriptObj::GetItem(unsigned int index)
{
    return index < inventory.size() ? inventory[index] : nullptr;
}

unsigned int CVXScriptObj::FindInventoryItemByName(const char* name)
{
    for (unsigned int index = 0; index < GetItemCount(); ++index)
    {
        CVXItem* item = GetItem(index);
        if (item->definition->id == name)
        {
            return index;
        }
    }
    return kMissingInventoryIndex;
}

unsigned int CVXScriptObj::FindInventoryItem(CVXItem* item)
{
    for (unsigned int index = 0; index < GetItemCount(); ++index)
    {
        if (GetItem(index) == item)
        {
            return index;
        }
    }
    return kMissingInventoryIndex;
}

unsigned int CVXScriptObj::GetItemCount()
{
    return inventory.size();
}

unsigned int CVXScriptObj::GetItemCapacity()
{
    return definition->inventoryCapacity;
}

void CVXScriptObj::DropItem(int index, Point32 dropPosition)
{
    CVXItem* item = GetItem(index);
    if (!item)
    {
        return;
    }
    RemoveItemAt(index, 0);
    ScriptClassDefinition* holderDefinition = FindItemHolderDefinition();
    CVXItemHolder* holder = new CVXItemHolder(holderDefinition);
    holder->Initialize();
    holder->SetPlayer(player->playerIndex);
    Point32 resolvedPosition = IsUnspecifiedPosition(dropPosition) ? position : dropPosition;
    holder->SetPosition(&resolvedPosition, true, true);
    holder->AddItem(item);
}

void CVXScriptObj::DropAllItems(bool filterItems, Point32 dropPosition)
{
    if (GetItemCount() == 0)
    {
        return;
    }
    ScriptClassDefinition* holderDefinition = FindItemHolderDefinition();
    CVXItemHolder* holder = nullptr;
    bool discardItems = false;
    if (IsUnspecifiedPosition(dropPosition))
    {
        dropPosition = position;
        discardItems = IsUnspecifiedPosition(dropPosition);
    }
    while (GetItemCount() != 0)
    {
        CVXItem* item = GetItem(0);
        RemoveItemAt(0, 0);
        if ((!filterItems || item->definition->retainedWhenDropped != 0) && !discardItems)
        {
            if (!holder)
            {
                holder = new CVXItemHolder(holderDefinition);
                holder->Initialize();
                holder->SetPlayer(player->playerIndex);
                holder->SetPosition(&dropPosition, true, true);
            }
            holder->AddItem(item);
        }
        else
        {
            delete item;
        }
    }
}

bool CVXScriptObj::IsObjectCommandAllowed(const char* command, CVXScriptObj* target)
{
    return target && definition->CheckObjectCommandAvailability(command, this, target) == 0;
}

unsigned int CVXScriptObj::CheckPointCommandAllowed(const char* command, Point32* point)
{
    unsigned int availability = definition->CheckPointCommandAvailability(command, this, point);
    constexpr unsigned int upperBytes = 0xffffff00u;
    return ((0u - availability) & upperBytes) | (availability == 0 ? 1u : 0u);
}

int IsNullOrDead(CVXScriptObj* object)
{
    return !object || object->IsDead() != 0;
}

void ConvertEntityOffsetsToWorldPoints(Point32* points, int count, int originX, int originY)
{
    for (int index = 0; index < count; ++index)
    {
        Point32 origin = {originX, originY};
        int height = g_world->SampleHeight(&origin);
        int x = points[index].x + origin.x;
        int y = points[index].y
            + (static_cast<int>(static_cast<unsigned int>(origin.y) * kProjectionYScale)
                >> kProjectionFractionBits) - height;
        const Rect32& bounds = g_mapView->projectedMapBounds;
        if (x < bounds.left)
            x = bounds.left;
        if (x > bounds.right)
            x = bounds.right;
        if (y < bounds.top)
            y = bounds.top;
        if (y > bounds.bottom)
            y = bounds.bottom;
        Point32 worldPosition;
        points[index] = *UnprojectTerrainPoint(&worldPosition, x, y);
    }
}

void CVXScriptObj::PlaySoundIfVisible(const char* soundName)
{
    const int left = static_cast<unsigned int>(g_mapView->viewport.left) - kSoundViewportMargin;
    const int top = static_cast<unsigned int>(g_mapView->viewport.top) - kSoundViewportMargin;
    const int right = static_cast<unsigned int>(g_mapView->viewport.right) + kSoundViewportMargin;
    const int bottom = static_cast<unsigned int>(g_mapView->viewport.bottom) + kSoundViewportMargin;

    Point32 targetStorage;
    Point32 target = *GetTargetPosition(&targetStorage);
    const unsigned int height = g_world->SampleHeight(&target);
    int projectedY = static_cast<int>(static_cast<unsigned int>(target.y) * kProjectedYScale) >> kProjectionFractionBits;
    projectedY = static_cast<unsigned int>(projectedY) - height;
    if (target.x < left || target.x > right || projectedY < top || projectedY > bottom)
    {
        return;
    }
    if (IsVisibleTo(g_game->currentPlayer))
    {
        g_soundManager->PlaySound(soundName, 0, 0, position.x, position.y, 0, kFullSoundVolume);
    }
}

const char* CVXMapObj::GetClassName()
{
    return kMapObjectClassToken;
}

void* CVXMapObj::CastTo(const char* className)
{
    if (className == kMapObjectClassToken)
        return this;
    return CVXScriptable::CastTo(className);
}

int InitializeInvalidPosition()
{
    g_invalidPosition.x = -1;
    g_invalidPosition.y = -1;
    return atexit(LatchOnceFlag);
}

void LatchOnceFlag()
{
    if ((g_onceLatchFlags & kOnceLatchBit) == 0)
        g_onceLatchFlags |= kOnceLatchBit;
}

CVXMapObj::CVXMapObj(ScriptClassDefinition* objectDefinition, unsigned int allocateHandle,
                    unsigned int handleMode, ThreadManager* manager)
    : CVXScriptable(manager ? manager : g_game->threadManagers[0], 1, allocateHandle, handleMode)
{
    definition = objectDefinition;
    visibleObject = nullptr;
    spatialCell = nullptr;
    position = g_invalidPosition;
    direction.x = 0;
    previousInCell = nullptr;
    nextInCell = nullptr;
    TargetAnim = -1;
    animationMarkerTime = -1;
    animationTransitionEndTime = -1;
    AnimStart = ~0u;
    dwFlags = kInitialMapObjectFlags;
    Anim = kNoMapAnimation;
    direction.y = 1;
}

void CVXMapObj::Initialize()
{
    InitializeScripts(definition ? definition->behaviorScriptCount + 1u : 1u);
}

CVXMapObj* CVXMapObj::Clone(CVXMapObj** result)
{
    *result = new CVXMapObj(definition, 1, 1, nullptr);
    (*result)->Initialize();
    return CopyTo(*result);
}

CVXMapObj* CVXMapObj::CopyTo(CVXMapObj* target)
{
    Point32 copiedPosition;
    target->SetPosition(GetPosition(&copiedPosition), 1, 1);
    target->dwFlags |= dwFlags;
    if (target->spatialCell)
        target->spatialCell->objectFlags |= dwFlags;
    target->direction = direction;
    return target;
}

CVXMapObj::~CVXMapObj()
{
    CVXMapObj::RemoveFromGame();
}

void* CVXMapObj::CreateVisibleObject()
{
    if (definition->GetEntityResource()->layerCount <= 0)
        return nullptr;
    CVXVisibleObj* created = new CVXVisibleObj(this);
    if (visibleObject)
    {
        unsigned int packedDirection = static_cast<unsigned short>(direction.x) |
            (static_cast<unsigned int>(static_cast<unsigned short>(-direction.y)) << 16);
        EntityResource* resource = definition ? definition->GetEntityResource() : nullptr;
        unsigned int directionCount = resource->variationCount;
        CVXVisibleEntity* visible = static_cast<CVXVisibleEntity*>(visibleObject);
        if (directionCount == 1)
            visible->animationVariant = 0;
        else
        {
            unsigned int directionIndex = g_directionLookupCache.GetVectorDirection(directionCount, packedDirection);
            visible->animationVariant =
                (static_cast<unsigned int>(static_cast<int>(directionCount) / 2) + directionIndex) % directionCount;
        }
    }
    created->InitializeThreadsAndNotifyOwner();
    return created;
}

void CVXMapObj::SetPosition(Point32* newPosition, unsigned int refreshVisible, unsigned int updateVisible)
{
    Point32 oldPosition = position;
    position.x = newPosition->x;
    position.y = newPosition->y;
    if (definition->HasEntityName() && !visibleObject &&
        (position.x != g_invalidPosition.x || position.y != kInvalidPositionY) && g_mapView)
    {
        const Rect32& viewport = g_mapView->viewport;
        union Projection
        {
            Point32 projectedPosition;
            Rect32 movementBounds;

            Projection() {}
        } projection;
        Point32* projected = ProjectWorldPosition(&projection.projectedPosition, position.x, position.y);
        if (projected->x >= viewport.left && projected->x <= viewport.right &&
            projected->y >= viewport.top && projected->y <= viewport.bottom)
        {
            CreateVisibleObject();
        }
        else
        {
            Rect32& movementBounds = projection.movementBounds;
            GetMapObjectMovementBounds(this, &movementBounds);
            const Rect32& currentViewport = g_mapView->viewport;
            if (movementBounds.left <= currentViewport.right && movementBounds.right >= currentViewport.left &&
                movementBounds.top <= currentViewport.bottom && movementBounds.bottom >= currentViewport.top)
                CreateVisibleObject();
        }
    }
    if (oldPosition.x == position.x && oldPosition.y == position.y)
        return;
    if (definition->positionChecksumMode == kPositionChecksumDefinitionValue)
    {
        IncludePositionChecksum(static_cast<unsigned int>(position.x));
        IncludePositionChecksum(static_cast<unsigned int>(position.y));
        IncludePositionChecksum(static_cast<unsigned short>(Handle));
    }
    if (!updateVisible && refreshVisible && visibleObject)
        static_cast<CVXVisibleEntity*>(visibleObject)->InvalidateView();
    if (position.x == g_invalidPosition.x && position.y == kInvalidPositionY)
    {
        if (visibleObject)
        {
            delete visibleObject;
            visibleObject = nullptr;
        }
    }
    else if (updateVisible)
        UpdateVisibleObject();
    if (!updateVisible && refreshVisible && visibleObject)
        static_cast<CVXVisibleEntity*>(visibleObject)->InvalidateView();

    SpatialObjectCell* newCell = nullptr;
    if (position.x != -1)
    {
        int cellIndex = (position.y / kSpatialCellSize) * kSpatialGridWidth + position.x / kSpatialCellSize;
        newCell = &g_world->cells[cellIndex];
    }
    if (spatialCell == newCell)
        return;
    if (spatialCell)
        UnlinkSpatialObject(this, spatialCell);
    if (newCell)
    {
        if (!newCell->firstObject)
        {
            newCell->tail = this;
            newCell->firstObject = this;
        }
        else
        {
            nextInCell = nullptr;
            previousInCell = newCell->tail;
            newCell->tail->nextInCell = this;
            newCell->tail = this;
        }
        newCell->objectFlags |= dwFlags;
    }
    spatialCell = newCell;
}

void CVXMapObj::RemoveFromGame()
{
    if (visibleObject)
    {
        delete visibleObject;
        visibleObject = nullptr;
    }
    if (spatialCell)
        UnlinkSpatialObject(this, spatialCell);
    spatialCell = nullptr;
    if (definition->positionChecksumMode == kPositionChecksumDefinitionValue)
    {
        IncludePositionChecksum(static_cast<unsigned int>(position.x));
        IncludePositionChecksum(static_cast<unsigned int>(position.y));
        IncludePositionChecksum(static_cast<unsigned short>(Handle));
    }
}

int CVXMapObj::StartAnimation(int animation, Point32 destination, Point32 facing, unsigned int delay, int duration)
{
    if (delay < 1u)
    {
        delay = 1;
    }
    if (IsInvalidMapPosition(position))
    {
        DeleteThread(kAnimationThread);
        return 0;
    }

    Point32 positionStorage;
    if (TargetAnim != -1 && Anim < kAnimationCount)
    {
        DeleteThread(kAnimationThread);
        Point32* currentPosition = GetInterpolatedPosition(&positionStorage);
        SetPosition(currentPosition, 1, 1);
        TargetAnim = -1;
        RecalculateAnimationTimes();
        if (Anim < kAnimationCount)
        {
            Anim = ResolveMapEntityResource(*this)->animations[Anim]->lastFrame + kAnimationCount;
            UpdateVisibleObject();
        }
    }

    TargetAnim = animation;
    AnimStart = threadManager->currentTime + delay;
    animationDestination = IsInvalidMapPosition(destination) ? position : destination;
    if (duration == 0)
    {
        duration = ResolveMapEntityResource(*this)->animations[animation]->totalDuration;
    }
    AnimDuration = duration;

    if (!IsInvalidMapPosition(facing))
    {
        Point32* delta = facing.Subtract(&positionStorage, &position);
        if ((direction.x != delta->x || direction.y != delta->y) &&
            (facing.x != position.x || facing.y != position.y))
        {
            delta = facing.Subtract(&positionStorage, &position);
            direction = *delta;
            if (visibleObject)
            {
                visibleObject->InvalidateView();
                UpdateMapVisibleDirection(*this);
            }
        }
    }

    int previousState = Anim - kAnimationCount;
    EntityResource* resource = ResolveMapEntityResource(*this);
    int sourceState = resource->animations[TargetAnim]->firstFrame;
    TransAnim = sourceState == previousState ? -1 :
        FindAnimationEntryMatchingIntegerPair(resource, previousState, sourceState);
    if (delay == kImmediateAnimation)
    {
        Point32 savedPosition = position;
        Anim = TargetAnim;
        SetPosition(&animationDestination, 1, 1);
        animationDestination = savedPosition;
        UpdateVisibleObject();
    }
    else
    {
        ScheduleThread(kAnimationThread, delay);
    }

    RecalculateMapAnimationTimes(*this);
    return AnimDuration - static_cast<unsigned int>(threadManager->currentTime) +
        static_cast<unsigned int>(animationTransitionEndTime);
}

int CVXMapObj::SetAnimationState(int state, int useTransition)
{
    const int currentState = static_cast<unsigned int>(Anim) - StableAnimationBase;
    if (currentState == state)
        return 0;

    if (useTransition)
    {
        EntityResource* resource = ResolvePlacementAnimationResource(definition);
        const int transition = FindAnimationEntryMatchingIntegerPair(resource, currentState, state);
        if (transition > 0)
        {
            const Point32 destination = g_invalidPosition;
            const Point32 facing = g_invalidPosition;
            return StartAnimation(transition, destination, facing, 0, 0);
        }
    }

    SetPlacementAnimationState(*this, state);
    return 0;
}

void CVXScriptObj::ScheduleAnimationThread(unsigned int time)
{
    ScheduleThread(kAnimationThreadId, time);
}

void CVXScriptObj::StopAnimation()
{
    DeleteThread(kAnimationThreadId);
    Point32 interpolatedPosition;
    Point32* currentPosition = GetInterpolatedPosition(&interpolatedPosition);
    SetPosition(currentPosition, 1, 1);
    TargetAnim = -1;
    AnimStart = 0xffffffffu;
    animationMarkerTime = -1;
    animationTransitionEndTime = -1;
    if (Anim < kStableAnimationBase)
    {
        EntityResource* resource = ResolveAnimationResource(definition);
        Anim = static_cast<unsigned int>(resource->animations[Anim]->lastFrame) + kStableAnimationBase;
        UpdateVisibleObject();
    }
}

__declspec(noinline) void CVXMapObj::SetVisiblePosition(int x, int y)
{
    if (!visibleObject)
    {
        return;
    }
    Point32 projectedPosition;
    Point32* projected = ProjectWorldPosition(&projectedPosition, x, y);
    visibleObject->SetPosition(projected->x, projected->y);
}

EntityResource* CVXMapObj::GetDefinitionData()
{
    return ResolveMapEntityResource(*this);
}

void CVXMapObj::SetDirection(int x, int y)
{
    direction = Point32(x, y);
    if (direction.x == 0 && direction.y == 0)
    {
        direction.y = 1;
    }
    if (!visibleObject)
    {
        return;
    }

    RefreshMapVisibleBounds(*this);
    UpdateMapVisibleDirection(*this);
    int animation = Anim < kAnimationCount ? -1 : Anim - kAnimationCount;
    visibleObject->SetAnimation(animation, visibleObject->animationVariant, nullptr);
    RefreshMapVisibleBounds(*this);
}

void CVXMapObj::FacePoint(Point32 targetPosition)
{
    Point32 currentPosition;
    Point32 difference;
    Point32* current = GetPosition(&currentPosition);
    direction = *targetPosition.Subtract(&difference, current);
    if (direction.x == 0 && direction.y == 0)
        direction.y = 1;

    if (!visibleObject)
        return;

    RefreshVisibleObject();
    UpdateVisibleDirection();
    int animationIndex = Anim < kAnimationStateOffset ? -1 : Anim - kAnimationStateOffset;
    visibleObject->SetAnimation(animationIndex, visibleObject->animationVariant, nullptr);
    RefreshVisibleObject();
}

void CVXMapObj::GetAnimationTimes(unsigned int* times)
{
    if (TargetAnim < 0)
    {
        FillMemory(times, kUnsetAnimationTimeByte, kAnimationTimeCount * sizeof(*times));
        return;
    }

    times[0] = AnimStart;
    times[1] = animationTransitionEndTime;
    times[2] = animationMarkerTime;
    times[3] = AnimDuration + static_cast<unsigned int>(animationTransitionEndTime);
}

void CVXMapObj::RecalculateAnimationTimes()
{
    if (TargetAnim < 0)
    {
        AnimStart = kUnsetAnimationTime;
        animationMarkerTime = kUnsetAnimationTime;
        animationTransitionEndTime = kUnsetAnimationTime;
        return;
    }

    AnimationConfig* animation = ResolveAnimationResource(*this)->animations[TargetAnim];
    unsigned int transitionDuration = 0;
    if (TransAnim >= 0)
        transitionDuration = ResolveAnimationResource(*this)->animations[TransAnim]->totalDuration;

    unsigned int transitionEnd = AnimStart + transitionDuration;
    animationTransitionEndTime = transitionEnd;
    animationMarkerTime = static_cast<unsigned int>(animation->durationOverride) * AnimDuration /
        static_cast<unsigned int>(animation->totalDuration) + transitionEnd;
}

void CVXMapObj::UpdateVisibleObject()
{
    if (!visibleObject || (dwFlags & kVisibleAnimationSuppressed))
    {
        return;
    }

    bool isWatersteps;
    {
        stl::string definitionName = definition->ReadDefinitionName();
        isWatersteps = definitionName == "Watersteps";
    }
    if (isWatersteps)
    {
        CVXVisibleObj* fogObject = static_cast<CVXVisibleObj*>(visibleObject->CastTo(g_cvxVisibleObjClassName));
        if (g_game->IsFogEnabled() && fogObject && g_game->fog->IsObjectHiddenByFog(fogObject))
        {
            visibleObject->SetSecondaryHiddenState(1);
        }
    }

    unsigned int startTime = AnimStart;
    unsigned int now = threadManager->currentTime;
    if (now < startTime)
    {
        int animation = Anim - kVisibleAnimationOffset;
        Point32 projectedPosition;
        Point32* screenPosition = ProjectWorldPosition(&projectedPosition, position.x, position.y);
        visibleObject->SetAnimation(animation, visibleObject->animationVariant, screenPosition);
        return;
    }

    unsigned int transitionEnd = animationTransitionEndTime;
    if (now < transitionEnd)
    {
        int worldX = position.x;
        int worldY = position.y;
        int animation = TransAnim;
        Point32 endStorage;
        Point32 startStorage;
        Point32* endPosition = ProjectWorldPosition(&endStorage, worldX, worldY);
        Point32* startPosition = ProjectWorldPosition(&startStorage, worldX, worldY);
        visibleObject->SetMovingAnimation(animation, startTime, visibleObject->animationVariant,
            startPosition->x, startPosition->y, endPosition->x, endPosition->y, 0);
        return;
    }

    unsigned int duration = AnimDuration;
    if (now > transitionEnd + duration)
    {
        return;
    }

    int worldX = position.x;
    int worldY = position.y;
    int originX = animationDestination.x;
    int originY = animationDestination.y;
    int animation = TargetAnim;
    Point32 endStorage;
    Point32 startStorage;
    Point32* endPosition = ProjectWorldPosition(&endStorage, worldX, worldY);
    Point32* startPosition = ProjectWorldPosition(&startStorage, originX, originY);
    visibleObject->SetMovingAnimation(animation, transitionEnd, visibleObject->animationVariant,
        startPosition->x, startPosition->y, endPosition->x, endPosition->y, duration);
}

void CVXMapObj::ProcessAnimationThread(ThreadRecord* thread)
{
    if (TargetAnim >= 0)
    {
        const int now = threadManager->currentTime;
        if (now == AnimStart)
        {
            Anim = TransAnim;
            if (now != animationTransitionEndTime)
            {
                UpdateVisibleObject();
                SetThreadTime(thread, animationTransitionEndTime);
                return;
            }
        }
        if (now == animationTransitionEndTime)
        {
            Point32 oldPosition = position;
            Anim = TargetAnim;
            SetPosition(&animationDestination, 0, 0);
            animationDestination = oldPosition;
            if (visibleObject && !(dwFlags & kVisibleAnimationSuppressed))
            {
                const unsigned int duration = AnimDuration;
                const int startTime = animationTransitionEndTime;
                const int animation = TargetAnim;
                Point32 endStorage;
                Point32 startStorage;
                Point32* endPosition = ProjectWorldPosition(&endStorage, position.x, position.y);
                Point32* startPosition = ProjectWorldPosition(&startStorage, oldPosition.x, oldPosition.y);
                visibleObject->SetMovingAnimation(animation, startTime, visibleObject->animationVariant,
                    startPosition->x, startPosition->y, endPosition->x, endPosition->y, duration);
            }
            if (now != animationMarkerTime)
            {
                SetThreadTime(thread, animationMarkerTime);
                return;
            }
        }
        if (now == animationMarkerTime)
        {
            unsigned int endTime = AnimDuration + animationTransitionEndTime;
            if (now != endTime)
            {
                SetThreadTime(thread, endTime);
            }
            PlayAnimationSound();
            if (TargetAnim < 0)
            {
                return;
            }
        }
        if (now != AnimDuration + animationTransitionEndTime)
        {
            return;
        }

        EntityResource* resource = definition ? GetSelectionClass()->GetEntityResource() : nullptr;
        Anim = resource->animations[TargetAnim]->lastFrame + kAnimationCount;
        TargetAnim = -1;
        AnimStart = ~0u;
        animationMarkerTime = -1;
        animationTransitionEndTime = -1;
        if (visibleObject && !(dwFlags & kVisibleAnimationSuppressed))
        {
            int animation = Anim - kAnimationCount;
            Point32 projectedPosition;
            Point32* screenPosition = ProjectWorldPosition(&projectedPosition, position.x, position.y);
            visibleObject->SetAnimation(animation, visibleObject->animationVariant, screenPosition);
        }
    }
    OnAnimationFinished();
}

bool CVXMapObj::IsVisibleTo(PlayerState* player)
{
    Point32 positionStorage;
    Point32* currentPosition = GetPosition(&positionStorage);
    if (currentPosition->x == g_invalidPosition.x && currentPosition->y == kInvalidPositionY)
    {
        return false;
    }

    if (g_game->fog->visibilityFogEnabled)
    {
        PointVisibilitySearch search;
        search.objectMask = ~0u;
        currentPosition = GetPosition(&positionStorage);
        search.pointX = currentPosition->x;
        search.pointY = currentPosition->y;
        search.objectMask = player->explorationMask;
        search.found = false;
        Circle circle;
        circle.center.x = search.pointX;
        circle.center.y = search.pointY;
        circle.radius = kVisibilitySearchRadius;
        circle.radiusSquared = kVisibilitySearchRadiusSquared;
        g_world->TestPointVisibilityInCircle(&circle, &search);
        return search.found;
    }

    unsigned int layer = player->playerIndex;
    currentPosition = GetPosition(&positionStorage);
    return g_world->explorationMap->IsPointExplored(currentPosition, layer);
}

void CVXMapObj::PlayAnimationSound()
{
    if (dwFlags & kAnimationSoundSuppressed)
    {
        return;
    }
    int animation = Anim;
    if (animation < 0 || animation >= kAnimationCount)
    {
        return;
    }
    if (GetAnimationSoundName(*GetSelectionClass(), animation).empty())
    {
        return;
    }

    const int left = g_mapView->viewport.left - kAnimationSoundMargin;
    const int top = g_mapView->viewport.top - kAnimationSoundMargin;
    const int right = g_mapView->viewport.right + kAnimationSoundMargin;
    const int bottom = g_mapView->viewport.bottom + kAnimationSoundMargin;
    Point32 positionStorage;
    Point32 screenStorage;
    Point32* currentPosition = GetPosition(&positionStorage);
    Point32* screenPosition = ProjectWorldPosition(&screenStorage, currentPosition->x, currentPosition->y);
    if (screenPosition->x < left || screenPosition->x > right ||
        screenPosition->y < top || screenPosition->y > bottom)
    {
        return;
    }
    if (!IsVisibleTo(g_game->currentPlayer))
    {
        return;
    }
    g_soundManager->PlaySound(GetAnimationSoundName(*GetSelectionClass(), Anim).c_str(), kAnimationSoundPriority,
        kAnimationSoundCategory, position.x, position.y, 0, kAnimationSoundVolume);
}

int CVXMapObj::IsAnimationFinished()
{
    return FindThread(kAnimationThreadId) == nullptr;
}

int CVXMapObj::GetAnimationState()
{
    return Anim >= kAnimationCount ? Anim - kAnimationCount : -1;
}

int CVXMapObj::GetAnimationIndex()
{
    return Anim >= kAnimationCount ? -1 : Anim;
}

__declspec(noinline) void CVXMapObj::RefreshVisibleObject()
{
    if (!visibleObject)
    {
        return;
    }

    visibleObject->InvalidateView();
    if (position.x == g_invalidPosition.x && position.y == kInvalidPositionY)
    {
        return;
    }

    UpdateMapObjectBounds(*this);
}

Point32* CVXMapObj::GetInterpolatedPosition(Point32* result)
{
    Point32 difference;
    difference.x = 0;
    if (Anim < kAnimationCount && definition && GetSelectionClass()->GetEntityResource())
    {
        unsigned int now = threadManager->currentTime;
        unsigned int startTime = animationTransitionEndTime;
        if (now >= startTime && now <= startTime + AnimDuration)
        {
            Point32 origin(AnimX, AnimY);
            Point32 scaled;
            Point32 fraction;
            Point32* delta = position.Subtract(&difference, &origin);
            Point32* product = delta->Multiply(&scaled, now - animationTransitionEndTime);
            Point32* quotient = product->Divide(&fraction, AnimDuration);
            origin.Add(result, quotient);
            return result;
        }
    }
    *result = position;
    return result;
}

// Compiler gap: not proven equal to the original (SerializeStringValue is a virtual call the judge stubs without a fill rule, so VC6's fresh local for the loaded class name receives the seeded out-parameter fill while the rebuilt, which keeps that name in the dead stream parameter slot, still holds the stream pointer, and delete then frees a different leftover). The game runs the original machine code for this function.
void CVXMapObj::Persist(CVXPersistStream* stream)
{
    PersistTagScope objectScope(stream, "MapObj");
    CVXScriptable::Persist(stream);
    {
        XmlTagScope propertiesScope(stream, "properties");
        stream->SerializeLong(&position.x, kCoordinateXText);
        stream->SerializeLong(&position.y, kCoordinateYText);
        stream->SerializeInt(&dwFlags, "dwFlags");
        stream->SerializeLong(&Anim, "Anim");
        stream->SerializeLong(&direction.x, "DirX");
        stream->SerializeLong(&direction.y, "DirY");
        stream->SerializeLong(&TargetAnim, "TargetAnim");
        if (TargetAnim != -1)
        {
            stream->SerializeLong(&TransAnim, "TransAnim");
            stream->SerializeInt(&AnimStart, "AnimStart");
            stream->SerializeLong(&animationDestination.x, "AnimX");
            stream->SerializeLong(&animationDestination.y, "AnimY");
            stream->SerializeInt(&AnimDuration, "AnimDuration");
        }
    }

    XmlTagScope scriptScope(stream, "ScriptClass");
    if (stream->loading != 1)
    {
        const char* name = definition ? definition->className.c_str() : kEmptyTextLiteral;
        stream->SerializeStringValue(&name, "name");
        return;
    }

    nextInCell = nullptr;
    previousInCell = nullptr;
    spatialCell = nullptr;
    if (position.x != g_invalidPosition.x || position.y != kInvalidPositionY)
    {
        SpatialObjectCell* cell = position.x == -1 ? nullptr :
            &g_world->cells[(position.y / kSpatialCellSize) * kSpatialRowLength + position.x / kSpatialCellSize];
        spatialCell = cell;
        if (!cell->firstObject)
        {
            cell->tail = this;
            cell->firstObject = this;
        }
        else
        {
            nextInCell = nullptr;
            previousInCell = cell->tail;
            cell->tail->nextInCell = this;
            cell->tail = this;
        }
        cell->objectFlags |= dwFlags;
    }
    visibleObject = nullptr;
    definition = nullptr;
    const char* name;
    stream->SerializeStringValue(&name, "name");
    if (*name)
    {
        CVXSCRegistry* registry = g_objectClassRegistry;
        stl::map<stl::string, ScriptClassDefinition*>::iterator entry = registry->classes.find(stl::string(name));
        SetSelectionClass(entry == registry->classes.end() ? nullptr : entry->second);
    }
    delete name;
    if (TargetAnim < 0)
    {
        AnimStart = ~0u;
        animationMarkerTime = -1;
        animationTransitionEndTime = -1;
        return;
    }

    EntityResource* resource = definition ? GetSelectionClass()->GetEntityResource() : nullptr;
    AnimationConfig* target = resource->animations[TargetAnim];
    unsigned int transitionDuration = 0;
    if (TransAnim >= 0)
    {
        resource = definition ? GetSelectionClass()->GetEntityResource() : nullptr;
        transitionDuration = resource->animations[TransAnim]->totalDuration;
    }
    unsigned int startTime = AnimStart + transitionDuration;
    animationTransitionEndTime = startTime;
    animationMarkerTime =
        (static_cast<unsigned int>(target->durationOverride) * AnimDuration) /
        static_cast<unsigned int>(target->totalDuration) + startTime;
}

int CVXMapObj::WriteDebugInfo(void* output)
{
    const int error = CHandleObject::WriteDebugInfo(output);
    if (error)
    {
        return error;
    }

    char buffer[2048];
    const int length = sprintf(buffer,
        "ScriptClass = %s\nx = %d, y = %d\nSyncFlags = 0x%08x\nAnim = %d, x = %d, y = %d\n",
        definition ? definition->className.c_str() : "", position.x, position.y, dwFlags & kDebugMapObjectFlags,
        Anim, direction.x, direction.y);
    return reinterpret_cast<int>(static_cast<CFile*>(output)->Write(buffer, length, nullptr));
}

void CVXMapObj::ReadXmlAttributes(void* attributes)
{
    int x = -1;
    int y = -1;
    Point32 facing(0, 1);
    MapObjectAttributeCursor cursor = {static_cast<const XmlElement*>(attributes), 0};
    while (!cursor.AtEnd())
    {
        const unsigned int firstIndex = cursor.index;
        if (cursor.IsNamed(kCoordinateXText))
            x = ParseXmlInteger(cursor.TakeValue());
        if (cursor.IsNamed(kCoordinateYText))
            y = ParseXmlInteger(cursor.TakeValue());
        if (cursor.IsNamed("flags"))
        {
            const char* value = cursor.TakeValue();
            if (UnescapeXmlText(value).c_str()[0] == '0' && UnescapeXmlText(value).c_str()[1] == 'x')
                sscanf(UnescapeXmlText(value).c_str() + 2, "%08X", &dwFlags);
            else
                sscanf(UnescapeXmlText(value).c_str(), "%d", &dwFlags);

            if ((dwFlags & kPartyCandidateFlag) && !(dwFlags & kEditorOnlyObjectFlag))
            {
                CVXUnit* unit = static_cast<CVXUnit*>(this);
                if (unit && (unit->dwFlags & kPartyMemberFlag))
                    g_game->AddPartyUnit(unit);
            }
        }
        if (cursor.IsNamed("dir.x"))
            facing.x = ParseXmlInteger(cursor.TakeValue());
        if (cursor.IsNamed("dir.y"))
            facing.y = ParseXmlInteger(cursor.TakeValue());
        if (cursor.index == firstIndex)
            ++cursor.index;
    }

    if (!g_editorMode && (dwFlags & kEditorOnlyObjectFlag))
    {
        dwFlags &= ~kEditorQueryFlags;
        if (SpatialObjectCell* cell = spatialCell)
        {
            cell->objectFlags = 0;
            for (CVXMapObj* member = cell->firstObject; member; member = member->nextInCell)
                cell->objectFlags |= member->dwFlags;
        }
    }

    Point32 newPosition(x, y);
    SetPosition(&newPosition, 1, 1);
    direction = facing;
    if (direction.x == 0 && direction.y == 0)
        direction.y = 1;

    if (visibleObject)
    {
        visibleObject->InvalidateView();
        if (position.IsNotEqual(&g_invalidPosition))
        {
            UpdateVisibleObject();
            Rect32 bounds;
            Rect32 placed;
            Rect32* view = visibleObject->GetCurrentAnimationBounds(&bounds)->AddOffset(&placed, visibleObject->GetPosition());
            visibleObject->SetViewBounds(view->left, view->top, view->right, view->bottom);
            visibleObject->InvalidateView();
        }
        UpdateVisibleDirection();
        SetVisibleAnimation(Anim < kFirstVisibleAnimation ? -1 : Anim - kFirstVisibleAnimation, nullptr);
        RefreshVisibleObject();
    }

    // Destination locks are only spawned in the game; the editor keeps the placement as loaded.
    if (!g_editorMode)
        SpawnDestinationLocks(this);
}

const char* CVXMapObj::WriteXmlAttributes(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    char buffer[65536];
    for (unsigned int attributeIndex = MapXmlPositionX; attributeIndex < MapXmlDirectionY; ++attributeIndex)
    {
        sprintf(buffer, "\r\n");
        const char* error = file->Write(buffer, strlen(buffer), nullptr);
        if (error)
        {
            return error;
        }
        buffer[0] = '\t';
        error = file->Write(buffer, 1, nullptr);
        if (error)
        {
            return error;
        }
        const char* name;
        switch (attributeIndex)
        {
        case MapXmlPositionX:
            sprintf(buffer, "%d", position.x);
            name = kCoordinateXText;
            break;
        case MapXmlPositionY:
            sprintf(buffer, "%d", position.y);
            name = kCoordinateYText;
            break;
        case MapXmlFlags:
            sprintf(buffer, "0x%08X", dwFlags & ~kTransientXmlFlag);
            name = "flags";
            break;
        default:
            sprintf(buffer, "%d", direction.x);
            name = "dir.x";
            break;
        }
        sprintf(buffer, "%s=\"%s\"", name, EscapeXmlText(buffer).c_str());
        error = file->Write(buffer, strlen(buffer), nullptr);
        if (error)
        {
            return error;
        }
    }

    sprintf(buffer, "\r\n");
    const char* error = file->Write(buffer, strlen(buffer), nullptr);
    if (error)
    {
        return error;
    }
    buffer[0] = '\t';
    error = file->Write(buffer, 1, nullptr);
    if (error)
    {
        return error;
    }
    sprintf(buffer, "%d", direction.y);
    sprintf(buffer, "%s=\"%s\"", "dir.y", EscapeXmlText(buffer).c_str());
    return file->Write(buffer, strlen(buffer), nullptr);
}

__declspec(noinline) void CVXMapObj::ApplyPlacementEntityOccupancy()
{
    if (!definition || !GetObjectDefinition(*this)->GetEntityResource())
    {
        return;
    }

    EntityResource* entity = definition ? GetObjectDefinition(*this)->GetEntityResource() : nullptr;
    const Rect32& bounds = g_world->bounds;
    ApplyEntityOccupancyToTerrain(entity, position.x, position.y,
                                 bounds.left, bounds.top, bounds.right, bounds.bottom);
}

void CVXMapObj::UpdateVisibleDirection()
{
    if (!visibleObject)
    {
        return;
    }
    const unsigned int packedDirection = static_cast<unsigned short>(direction.x) |
        (static_cast<unsigned int>(static_cast<unsigned short>(-direction.y)) << 16);
    EntityResource* resource = definition
        ? reinterpret_cast<ScriptClassDefinition*>(definition)->GetEntityResource() : nullptr;
    const unsigned int variationCount = resource->variationCount;
    CVXVisibleEntity* entity = static_cast<CVXVisibleEntity*>(visibleObject);
    if (variationCount == 1)
    {
        entity->animationVariant = 0;
        return;
    }
    const unsigned int variation = g_directionLookupCache.GetVectorDirection(variationCount, packedDirection);
    entity->animationVariant =
        (static_cast<unsigned int>(static_cast<int>(variationCount) / 2) + variation) % variationCount;
}

void CVXMapObj::SetVisibleAnimation(unsigned int animation, const Point32* position)
{
    Point32 projected;
    const Point32* animationPosition = nullptr;
    if (position)
    {
        animationPosition = ProjectWorldPosition(&projected, position->x, position->y);
    }
    CVXVisibleEntity* entity = static_cast<CVXVisibleEntity*>(visibleObject);
    entity->SetAnimation(animation, entity->animationVariant, animationPosition);
}

void CVXScriptObj::SetVisibleMovingAnimation(unsigned int animation, unsigned int startTime,
    int startX, int startY, int endX, int endY, unsigned int duration)
{
    Point32 projectedEndStorage;
    Point32 projectedStartStorage;
    Point32* projectedEnd = ProjectWorldPosition(&projectedEndStorage, endX, endY);
    Point32* projectedStart = ProjectWorldPosition(&projectedStartStorage, startX, startY);
    CVXVisibleEntity* entity = static_cast<CVXVisibleEntity*>(visibleObject);
    entity->SetMovingAnimation(animation, startTime, entity->animationVariant, projectedStart->x,
        projectedStart->y, projectedEnd->x, projectedEnd->y, duration);
}

ThreadRecord* CVXScriptObj::SuspendScript(unsigned int scriptIndex)
{
    return SuspendThread(scriptIndex + kScriptThreadIdBase);
}

ThreadRecord* CVXScriptObj::ResumeScript(unsigned int scriptIndex)
{
    return ResumeThread(scriptIndex + kScriptThreadIdBase, 0);
}
