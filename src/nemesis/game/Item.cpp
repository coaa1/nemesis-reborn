#include "game/Item.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Strings.h"
#include "editor/ItemDefinitionEditor.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "game/Ship.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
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

enum
{
    CustomDefinitionOrigin = 2,
    ItemScriptCount = 9,
    ItemNameControlId = 0x1000600,
    ScriptEditorControlId = 0x3000805,
    ScriptStatusControlId = 0x300080c,
    ScriptSelectionControlId = 0x300080e,
    ScriptSignatureControlId = 0x3000905,
    ScriptPositionControlId = 0x3000901
};

enum ItemScriptType
{
    UseScript, LocationScript, ObjectScript, KillScript, DieScript,
    AttachedKillScript, AttachedDieScript, EquipScript, RemoveScript
};

Logger* GetHolderLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int InvalidDefinitionIndex = ~0u;
const unsigned short InvalidPersistentHandle = 0xffff;
const unsigned char HolderRegistryDestroyed = 1;

bool ContainsItemDefinition(const ItemDefinitionLibrary& library, const char* id)
{
    return stl::find_if(library.definitionsBegin, library.definitionsEnd,
        [id](const ItemDefinition* definition)
        {
            return CompareStrings(reinterpret_cast<const unsigned char*>(definition->id.c_str()),
                reinterpret_cast<const unsigned char*>(id)) == 0;
        }) != library.definitionsEnd;
}

ItemDefinition* FindItemDefinitionInline(const ItemDefinitionLibrary& library, const char* id)
{
    const auto match = stl::find_if(library.definitionsBegin, library.definitionsEnd,
        [id](const ItemDefinition* definition)
        {
            return CompareStrings(reinterpret_cast<const unsigned char*>(definition->id.c_str()),
                reinterpret_cast<const unsigned char*>(id)) == 0;
        });
    return match == library.definitionsEnd ? nullptr : *match;
}

unsigned int FindItemDefinitionIndex(ItemDefinitionLibrary* library, const char* id)
{
    const auto match = stl::find_if(library->definitionsBegin, library->definitionsEnd,
        [id](const ItemDefinition* definition)
        {
            return CompareStrings(reinterpret_cast<const unsigned char*>(definition->id.c_str()),
                reinterpret_cast<const unsigned char*>(id)) == 0;
        });
    return match == library->definitionsEnd ? InvalidDefinitionIndex
        : static_cast<unsigned int>(stl::distance(library->definitionsBegin, match));
}

stl::deque<unsigned short>::iterator FindHandle(stl::deque<unsigned short>& handles, unsigned short handle)
{
    stl::deque<unsigned short>::iterator position = handles.begin();
    for (int remaining = handles.size(); remaining > 0; --remaining, ++position)
    {
        if (*position == handle)
            return position;
    }
    return handles.end();
}

const unsigned short InvalidHandle = 0xffff;
const int kLoadingMode = 1;
const unsigned short kInvalidItemHandle = 0xffff;
const unsigned int kItemScriptCount = 9;
constexpr unsigned short InvalidItemScriptHandle = 0xffff;
constexpr unsigned int ItemScriptInterval = 100;
constexpr int ItemFeedbackWindowId = 0xa000;
constexpr unsigned int FlagBitIndexMask = 31;

enum ItemAttachmentScriptSlot
{
    TwoObjectScript = 5,
    TargetedUseScript = 6,
    AddScript = 7,
    RemoveScriptSlot = 8
};

ScriptObjectReference GetItemOwnerReference(CVXScriptObj* owner)
{
    ScriptObjectReference reference = {InvalidItemScriptHandle, 0};
    if (owner)
    {
        reference.handle = owner->Handle;
    }
    else if (GetHolderLogger()->reportInvalidThread)
    {
        LogFormatted(GetHolderLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetHolderLogger(), "Using Item without owner");
    }
    return reference;
}

void PlayItemSound(CVXItem& item)
{
    if (!item.definition->sound.empty() && item.owner)
    {
        item.owner->PlaySoundIfVisible(item.definition->sound.c_str());
    }
}

CWindow* FindItemFeedbackWindow()
{
    return g_userInput->commandBar->FindChildById(ItemFeedbackWindowId);
}

enum ItemActionScriptSlot
{
    UseScriptSlot = 0,
    UseAtPointScript = 1,
    UseOnObjectScript = 2,
    TargetScript = 3,
    OwnerDeathScript = 4
};

const unsigned short InvalidItemScriptId = 0xffff;
const unsigned int ItemScriptCallInterval = 100;
const int ItemUseFeedbackControlId = 0xa000;

ScriptObjectReference GetItemOwnerReference(CVXItem* item)
{
    if (item->owner)
    {
        return {item->owner->Handle, 0};
    }

    if (GetHolderLogger()->reportInvalidThread)
    {
        LogFormatted(GetHolderLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetHolderLogger(), "Using Item without owner");
    }
    return {InvalidItemScriptId, 0};
}

ItemScriptContext* CreateItemScriptContext(CVXItem* item, ItemActionScriptSlot slot)
{
    ItemScriptContext* context = new ItemScriptContext(item, slot);
    context->InitializeScripts(1);
    return context;
}

void PlayItemUseFeedback(CVXItem* item, CWindow* feedbackControl)
{
    if (!item->definition->sound.empty() && item->owner)
    {
        item->owner->PlaySoundIfVisible(item->definition->sound.c_str());
    }
    if (feedbackControl)
    {
        feedbackControl->StartItemUseFeedback(item);
    }
}
}

CHandleObject::~CHandleObject()
{
    if (Handle != InvalidPersistentHandle)
    {
        ReleaseHandle(Handle);
    }
}

void* CreateItem()
{
    return new CVXItem;
}

const char* CVXHolder::GetClassName()
{
    return g_holderClassName;
}

void* CVXHolder::CastTo(const char* className)
{
    if (className == g_holderClassName)
    {
        return this;
    }
    return CHandleObject::CastTo(className);
}

void InitializeHolderRegistry()
{
    new (&g_holderRegistry) ScriptObjectList;
    atexit(DestroyHolderRegistry);
}

void DestroyHolderRegistry()
{
    if (g_holderRegistryDestructionGuard & HolderRegistryDestroyed)
        return;
    g_holderRegistryDestructionGuard |= HolderRegistryDestroyed;

    g_holderRegistry.CVXPersistent::~CVXPersistent();
    g_holderRegistry.objectIds.~deque();
}

CVXHolder::CVXHolder(unsigned short settlement, unsigned int capacity)
    : CHandleObject(), settlementId(0xffff), ship(0xffff),
      containedUnits(1), pointLists{0, 0, 0, 0}
{
    settlementId = settlement;
    maxunits = capacity;
    units = 0;
    maxhealth = 0;
    health = 0;
    g_holderRegistry.objectIds.push_back(Handle);
}

CVXHolder::~CVXHolder()
{
    for (auto cursor = containedUnits.objectIds.begin(); cursor != containedUnits.objectIds.end(); ++cursor)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*cursor));
        if (!unit)
            continue;

        const bool clearingObjects = g_world->clearingObjects != 0;
        unit->holderId = InvalidHandle;
        if (clearingObjects)
            delete unit;
        else
            unit->Destroy();
    }

    auto registered = stl::find(g_holderHandles.begin(), g_holderHandles.end(), Handle);
    g_holderHandles.erase(registered);
}

void CVXHolder::LoadGameplayParameters()
{
    if (g_populationRepairBase != -1)
    {
        return;
    }
    int repairBase;
    g_gameplayConfiguration->ReadInteger("GamePlay", "PopulationRepairBase", &repairBase);
    g_populationRepairBase = repairBase;
    if (repairBase < 0 && GetHolderLogger()->reportInvalidThread)
    {
        LogFormatted(GetHolderLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetHolderLogger(), "Invalid Parameter Value : PopulationRepairBase");
    }
}

void CVXHolder::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Holder");
    CHandleObject::Persist(stream);
    if (stream->loading == kLoadingMode &&
        stl::find(g_holderHandles.begin(), g_holderHandles.end(), Handle) == g_holderHandles.end())
    {
        g_holderHandles.push_back(Handle);
    }
    stream->SerializeHandle(&settlementId, "settlement");
    stream->SerializeHandle(&ship, "ship");
    stream->SerializeLong(&maxunits, "maxunits");
    stream->SerializeLong(&units, "units");
    stream->SerializeLong(&maxhealth, "maxhealth");
    stream->SerializeLong(&health, "health");
    containedUnits.Persist(stream);
    for (unsigned short unitHandle : containedUnits.objectIds)
    {
        auto unit = static_cast<CVXUnit*>(ResolveHandle(unitHandle));
        stream->SerializeObject(unit, "unit", 0);
    }
}

int CVXHolder::AddUnit(unsigned short unitHandle, int force)
{
    stl::deque<unsigned short>& unitHandles = containedUnits.objectIds;
    if (FindHandle(unitHandles, unitHandle) != unitHandles.end())
        return true;
    if (units >= maxunits && !force)
        return false;

    if (ResolveHandle(settlementId))
    {
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        settlement->NotifyUnitAdded(unitHandle);
    }
    unitHandles.push_back(unitHandle);
    ++units;
    return true;
}

stl::deque<unsigned short>::iterator* CVXHolder::RemoveUnit(stl::deque<unsigned short>::iterator* position,
    unsigned short unitHandle)
{
    auto& unitHandles = containedUnits.objectIds;
    auto found = unitHandles.begin();
    for (; found != unitHandles.end(); ++found)
    {
        if (*found == unitHandle)
        {
            found = unitHandles.erase(found);
            --units;
            break;
        }
    }
    if (ResolveHandle(settlementId))
    {
        auto settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        settlement->NotifyUnitRemoved(unitHandle);
    }
    *position = found;
    return position;
}

unsigned int CVXHolder::CalculateRepairRate()
{
    unsigned int total = 0;
    for (unsigned short unitHandle : containedUnits.objectIds)
    {
        auto unit = static_cast<CVXUnit*>(ResolveHandle(unitHandle));
        total += unit->repair_rate;
    }
    if (ResolveHandle(settlementId))
    {
        auto settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        total += static_cast<unsigned int>(settlement->population) * g_populationRepairBase;
        settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        auto centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        total += centralBuilding->definition->repairRate;
    }
    return IntegerSquareRoot(total);
}

void CVXHolder::SetShip(unsigned short shipHandle)
{
    ship = shipHandle;
}

CVXShip* CVXHolder::GetShip()
{
    return static_cast<CVXShip*>(ResolveHandle(ship));
}

bool GenerateGuidHexString(char* destination, unsigned int capacity)
{
    const unsigned int digitCount = capacity - 1;
    if (digitCount == 0)
    {
        destination[0] = '\0';
        return true;
    }

    GUID guid;
    if (CoCreateGuid(&guid) != S_OK)
        return false;

    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&guid);
    for (unsigned int index = 0; index < sizeof(guid); ++index)
    {
        char* digits = destination + index * 2;
        if (index >= digitCount / 2)
        {
            // An odd digit count leaves room for only the high half of the last byte.
            if (index * 2 < digitCount)
                sprintf(digits, "%1x", bytes[index] >> 4);
            return true;
        }
        sprintf(digits, "%02X", bytes[index]);
    }
    return true;
}

ItemScriptContext::ItemScriptContext(CVXItem* item, int slot)
    : CVXScriptable(g_game->threadManagers[0], 1, 1, 1),
      itemHandle(item->Handle)
{
    g_game->itemScriptContexts.push_back(this);
    scriptSlot = slot;
    item->scriptIds[slot] = Handle;
}

void ItemScriptContext::OnScriptFinished(int scriptId, unsigned int result)
{
    delete this;
}

void ItemScriptContext::Persist(CVXPersistStream* stream)
{
    CVXScriptable::Persist(stream);
    stream->SerializeHandle(&itemHandle, "item");
    int slot = scriptSlot;
    stream->SerializeLong(&slot, "type");
    scriptSlot = slot;
}

int ItemScriptContext::WriteDebugInfo(void* output)
{
    char buffer[1024];
    int length = sprintf(buffer, "item handle=%d, script type=%d\n", static_cast<int>(itemHandle), scriptSlot);
    static_cast<CFile*>(output)->Write(buffer, length, nullptr);
    return 0;
}

const char* GetItemScriptTypeName(unsigned int scriptType)
{
    switch (scriptType)
    {
    case UseScript: return "Use";
    case LocationScript: return "Location";
    case ObjectScript: return "Object";
    case KillScript: return "Kill";
    case DieScript: return "Die";
    case AttachedKillScript: return "AttachedKill";
    case AttachedDieScript: return "AttachedDie";
    case EquipScript: return "Equip";
    case RemoveScript: return "Remove";
    default: return "!error!";
    }
}

const char* GetItemScriptTypeSignature(unsigned int scriptType)
{
    switch (scriptType)
    {
    case UseScript:
    case DieScript:
    case EquipScript:
    case RemoveScript:
        return "void, Obj owner";
    case LocationScript:
        return "void, Obj owner, point target";
    case ObjectScript:
        return "void, Obj owner, Obj target";
    case KillScript:
        return "void, Obj owner, Obj victim";
    case AttachedKillScript:
        return "void, Obj owner, Obj attached, Obj victim";
    case AttachedDieScript:
        return "void, Obj owner, Obj attached";
    default:
        return "!error!";
    }
}

const char* CVXItem::GetClassName()
{
    return kItemClassToken;
}

void* CVXItem::CastTo(const char* className)
{
    if (className == kItemClassToken)
    {
        return this;
    }
    return CHandleObject::CastTo(className);
}

CVXItem::CVXItem(ItemDefinition* definition, int assignHandle)
    : CHandleObject(0), owner(nullptr), definition(definition), remainingUses(definition->initialUses)
{
    if (assignHandle)
    {
        unsigned short allocatedHandle;
        Handle = *AllocateSyncHandle(&allocatedHandle, this);
    }
    stl::fill(scriptIds, scriptIds + kItemScriptCount, kInvalidItemHandle);
}

CVXItem::~CVXItem()
{
    if (owner)
    {
        owner->RemoveItemAt(owner->FindInventoryItem(this), 0);
    }
    for (unsigned short scriptId : scriptIds)
    {
        CVXScriptable* script = static_cast<CVXScriptable*>(ResolveHandle(scriptId));
        if (script)
        {
            ScriptExecutionState* state = script->GetScriptThreadState(0);
            if (static_cast<const void*>(g_scriptVM) != static_cast<const void*>(state->context))
            {
                script->StopScript(0, 1, 0);
            }
        }
    }
}

void CVXItem::Persist(CVXPersistStream* stream)
{
    CHandleObject::Persist(stream);
    stl::string definitionId;
    if (stream->loading == 1)
    {
        stream->SerializeString(&definitionId, g_itemDefinitionTag);
        if (ContainsItemDefinition(*g_customItemDefinitions, definitionId.c_str()))
        {
            definition = g_customItemDefinitions->FindById(definitionId.c_str());
        }
        else if (ContainsItemDefinition(*g_defaultItemDefinitions, definitionId.c_str()))
        {
            definition = FindItemDefinitionInline(*g_defaultItemDefinitions, definitionId.c_str());
        }
        else
        {
            definition = nullptr;
        }
    }
    else
    {
        stream->SerializeString(&definition->id, g_itemDefinitionTag);
    }
    stream->SerializeLong(&remainingUses, "usecount");
    for (unsigned short& scriptId : scriptIds)
    {
        stream->SerializeHandle(&scriptId, "script");
    }
    owner = static_cast<CVXScriptObj*>(stream->SerializeObject(owner, "owner", 1));
}

int CVXItem::WriteDebugInfo(void* output)
{
    int status = CHandleObject::WriteDebugInfo(output);
    if (status)
    {
        return status;
    }
    auto file = static_cast<CFile*>(output);
    char buffer[1024];
    int length = sprintf(buffer, "type=%s\n", definition->id.c_str());
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "owner handle=%d\n", static_cast<int>(owner->Handle));
    file->Write(buffer, length, nullptr);
    length = sprintf(buffer, "usecount=%d\n", remainingUses);
    file->Write(buffer, length, nullptr);
    return 0;
}

const char* CVXItem::Use()
{
    if (!definition || definition->scripts.use.empty() || scriptIds[UseScriptSlot] != InvalidItemScriptId)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(this);
    ItemScriptContext* context = CreateItemScriptContext(this, UseScriptSlot);
    CWindow* feedbackControl = g_userInput->commandBar->FindChildById(ItemUseFeedbackControlId);
    char scriptKey[1024];
    sprintf(scriptKey, "itemscript [%d][%s]", UseScriptSlot, definition->id.c_str());
    const char* error = ScheduleScriptCall(context, 0, scriptKey, 0, ItemScriptCallInterval, ownerReference);
    PlayItemUseFeedback(this, feedbackControl);
    return error;
}

const char* CVXItem::UseAtPoint(unsigned int x, unsigned int y)
{
    if (!definition || definition->scripts.useAtPoint.empty() ||
        scriptIds[UseAtPointScript] != InvalidItemScriptId)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(this);
    ItemScriptContext* context = CreateItemScriptContext(this, UseAtPointScript);
    CWindow* feedbackControl = g_userInput->commandBar->FindChildById(ItemUseFeedbackControlId);
    char scriptKey[1024];
    sprintf(scriptKey, "itemscript [%d][%s]", UseAtPointScript, definition->id.c_str());
    const char* error = ScheduleScriptCall(context, 0, scriptKey, 0, ItemScriptCallInterval, ownerReference, x, y);
    PlayItemUseFeedback(this, feedbackControl);
    return error;
}

const char* CVXItem::UseOnObject(unsigned short targetHandle)
{
    if (!definition || definition->scripts.useOnObject.empty() ||
        scriptIds[UseOnObjectScript] != InvalidItemScriptId)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(this);
    ScriptObjectReference targetReference = {targetHandle, 0};
    ItemScriptContext* context = CreateItemScriptContext(this, UseOnObjectScript);
    CWindow* feedbackControl = g_userInput->commandBar->FindChildById(ItemUseFeedbackControlId);
    char scriptKey[1024];
    sprintf(scriptKey, "itemscript [%d][%s]", UseOnObjectScript, definition->id.c_str());
    const char* error = ScheduleScriptCall(
        context, 0, scriptKey, 0, ItemScriptCallInterval, ownerReference, targetReference);
    PlayItemUseFeedback(this, feedbackControl);
    return error;
}

const char* CVXItem::RunKillScript(unsigned short targetHandle)
{
    if (!definition || definition->scripts.target.empty() || scriptIds[TargetScript] != InvalidItemScriptId)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(this);
    ScriptObjectReference targetReference = {targetHandle, 0};
    ItemScriptContext* context = CreateItemScriptContext(this, TargetScript);
    CWindow* feedbackControl = g_userInput->commandBar->FindChildById(ItemUseFeedbackControlId);
    char scriptKey[1024];
    sprintf(scriptKey, "itemscript [%d][%s]", TargetScript, definition->id.c_str());
    const char* error = ScheduleScriptCall(
        context, 0, scriptKey, 0, ItemScriptCallInterval, ownerReference, targetReference);
    PlayItemUseFeedback(this, feedbackControl);
    return error;
}

const char* CVXItem::OnOwnerDeath()
{
    if (!definition || definition->scripts.ownerDeath.empty() ||
        scriptIds[OwnerDeathScript] != InvalidItemScriptId)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(this);
    CWindow* feedbackControl = g_userInput->commandBar->FindChildById(ItemUseFeedbackControlId);
    char scriptKey[1024];
    sprintf(scriptKey, "itemscript [%d][%s]", OwnerDeathScript, definition->id.c_str());
    const char* error = ExecuteNamedScript(g_scriptLibrary, scriptKey, ownerReference);
    PlayItemUseFeedback(this, feedbackControl);
    return error;
}

const char* CVXItem::RunAttachedKillScript(unsigned short firstHandle, unsigned short secondHandle)
{
    if (!definition || definition->scripts.twoObjects.empty() ||
        scriptIds[TwoObjectScript] != InvalidItemScriptHandle)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(owner);
    ScriptObjectReference firstReference = {firstHandle, 0};
    ScriptObjectReference secondReference = {secondHandle, 0};
    ItemScriptContext* context = new ItemScriptContext(this, TwoObjectScript);
    context->InitializeScripts(1);
    CWindow* feedbackWindow = FindItemFeedbackWindow();
    char scriptName[1024];
    sprintf(scriptName, "itemscript [%d][%s]", TwoObjectScript, definition->id.c_str());
    const char* error = ScheduleScriptCall(context, 0, scriptName, 0, ItemScriptInterval,
        ownerReference, firstReference, secondReference);
    PlayItemSound(*this);
    if (feedbackWindow)
    {
        feedbackWindow->StartItemUseFeedback(this);
    }
    return error;
}

const char* CVXItem::RunTargetedUseScript(unsigned short targetId)
{
    if (!definition || definition->scripts.targetedUse.empty() ||
        scriptIds[TargetedUseScript] != InvalidItemScriptHandle)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(owner);
    ScriptObjectReference targetReference = {targetId, 0};
    ItemScriptContext* context = new ItemScriptContext(this, TargetedUseScript);
    context->InitializeScripts(1);
    CWindow* feedbackWindow = FindItemFeedbackWindow();
    char scriptName[1024];
    sprintf(scriptName, "itemscript [%d][%s]", TargetedUseScript, definition->id.c_str());
    const char* error = ScheduleScriptCall(context, 0, scriptName, 0, ItemScriptInterval,
        ownerReference, targetReference);
    PlayItemSound(*this);
    if (feedbackWindow)
    {
        feedbackWindow->StartItemUseFeedback(this);
    }
    return error;
}

const char* CVXItem::RunAddScript()
{
    if (!definition || definition->scripts.add.empty() ||
        scriptIds[AddScript] != InvalidItemScriptHandle)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(owner);
    ItemScriptContext* context = new ItemScriptContext(this, AddScript);
    context->InitializeScripts(1);
    char scriptName[1024];
    sprintf(scriptName, "itemscript [%d][%s]", AddScript, definition->id.c_str());
    const char* error = ScheduleScriptCall(context, 0, scriptName, 0, ItemScriptInterval, ownerReference);
    PlayItemSound(*this);
    CWindow* feedbackWindow = FindItemFeedbackWindow();
    if (feedbackWindow)
    {
        feedbackWindow->StartItemUseFeedback(this);
    }
    return error;
}

const char* CVXItem::RunRemoveScript()
{
    if (!definition || definition->scripts.remove.empty() ||
        scriptIds[RemoveScriptSlot] != InvalidItemScriptHandle)
    {
        return g_variantSelectionError;
    }

    ScriptObjectReference ownerReference = GetItemOwnerReference(owner);
    CWindow* feedbackWindow = FindItemFeedbackWindow();
    char scriptName[1024];
    sprintf(scriptName, "itemscript [%d][%s]", RemoveScriptSlot, definition->id.c_str());
    const char* error = ExecuteNamedScript(g_scriptLibrary, scriptName, ownerReference);
    PlayItemSound(*this);
    if (feedbackWindow)
    {
        feedbackWindow->StartItemUseFeedback(this);
    }
    return error;
}

bool CVXItem::HasFlag(unsigned int bitIndex)
{
    return definition && (definition->flags & (1u << (bitIndex & FlagBitIndexMask))) != 0;
}

void CVXItem::StopScripts()
{
    for (unsigned int slot = 0; slot < ItemScriptCount; ++slot)
    {
        CVXScriptable* context = static_cast<CVXScriptable*>(ResolveHandle(scriptIds[slot]));
        if (!context)
        {
            continue;
        }
        ScriptExecutionState* state = context->GetScriptThreadState(0);
        const void* activeInterpreter = g_scriptVM;
        if (state->context != activeInterpreter)
        {
            context->StopScript(0, 1, 0);
        }
    }
}

CVXItem* CreateItemById(const char* id)
{
    unsigned int index = FindItemDefinitionIndex(g_customItemDefinitions, id);
    if (index != InvalidDefinitionIndex)
    {
        return new CVXItem(g_customItemDefinitions->definitionsBegin[index], 1);
    }
    index = FindItemDefinitionIndex(g_defaultItemDefinitions, id);
    if (index == InvalidDefinitionIndex)
    {
        return nullptr;
    }
    return new CVXItem(g_defaultItemDefinitions->definitionsBegin[index], 1);
}
