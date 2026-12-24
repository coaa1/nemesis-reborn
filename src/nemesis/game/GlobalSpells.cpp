#include "game/GlobalSpells.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/Squad.h"
#include "game/TownHall.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GlobalSpellsVisible.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/StatusVisible.h"
#include "world/Area.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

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
    kGlobalSpellCount = 8,
    kUpdateGlobalSpellsThread = 0x184,
    kInvalidThreadId = 0x12345678,
    kSpellUpdateIntervalMs = 1000,
    kSpatialCellSize = 256,
    kSpatialGridWidth = 128,
    kUninitializedSpellDuration = -2,
    kBloodlustSpellIndex = 5
};

const unsigned int kSpellUpdateThreadId = 0x184;
const int kTrackedGlobalSpellType = 5;
const unsigned short kInvalidObjectHandle = 0xffff;

bool HasActiveTrackedGlobalSpell(const stl::vector<GlobalSpell>& spells)
{
    const CVXBasicGame* game = g_game;
    for (const GlobalSpell& spell : spells)
    {
        if (spell.spellType == kTrackedGlobalSpellType && game &&
            static_cast<int>(static_cast<unsigned int>(g_globalSpellDurations[spell.spellType]) -
                             game->commandTime + spell.startTime) > 0)
        {
            return true;
        }
    }
    return false;
}

void PersistGlobalSpell(CVXPersistStream* stream, GlobalSpell& spell)
{
    XmlTagScope scope(stream, "GlobalSpell");
    unsigned int spellType = spell.spellType;
    stream->SerializeUnsignedInt(&spellType, "spell_type");
    spell.spellType = spellType;
    stream->SerializeLong(&spell.playerId, "player_id");
    stream->SerializeInt(&spell.startTime, "time_begin");
    stream->SerializeInt(&spell.data, "data");
    stream->SerializeUShort(&spell.stonehengeId, "stonehenge");
}

const unsigned int kMillisecondsPerSecond = 1000;

void SetTranslatedSpellName(stl::string& destination, const char* label)
{
    stl::string translated = g_gameLocalization->TranslateNoteText(stl::string(label), stl::string(kEmptyTextLiteral, strlen(kEmptyTextLiteral)));
    destination.assign(translated.c_str());
}

enum GlobalSpellType
{
    kNoGlobalSpell,
    kWindOfWisdomSpell,
    kStarvationSpell,
    kGoldenRainSpell,
    kFinalSacrificeSpell,
    kBloodlustSpell,
    kTeutonDisasterSpell,
    kTributeSpell,
    kGlobalSpellTypeCount
};

const unsigned int kSpellRescheduleIntervalMs = 1000;

bool IsSpellActive(const GlobalSpell& spell)
{
    if (spell.spellType < 0 || spell.spellType >= kGlobalSpellTypeCount || !g_game)
        return false;
    const int remainingTime = g_globalSpellDurations[spell.spellType] - g_game->commandTime + spell.startTime;
    return remainingTime > 0;
}

int CountActiveSpells(const stl::vector<GlobalSpell>& spells)
{
    int activeCount = 0;
    for (unsigned int index = 0; index < spells.size(); ++index)
    {
        if (IsSpellActive(spells[index]))
            ++activeCount;
    }
    return activeCount;
}

bool IsBloodlustActive(const stl::vector<GlobalSpell>& spells)
{
    for (unsigned int index = 0; index < spells.size(); ++index)
    {
        if (spells[index].spellType == kBloodlustSpell && IsSpellActive(spells[index]))
            return true;
    }
    return false;
}

// Only town halls (stonehenges among them) cast global spells; they stay busy while the spell lasts.
void SetCasterBusy(CVXBuilding* caster, bool busy)
{
    static_cast<CVXTownHall*>(caster)->busy = busy;
}

void RemoveSpellOfCaster(CVXGlobalSpells& globalSpells, CVXBuilding* caster)
{
    stl::vector<GlobalSpell>& spells = globalSpells.spellEntries;
    for (auto spell = spells.begin(); spell != spells.end(); ++spell)
    {
        if (spell->stonehengeId == caster->Handle)
        {
            stl::copy(spell + 1, spells.end(), spell);
            spells.pop_back();
            globalSpells.visible->UpdateView();
            break;
        }
    }
    g_isGlobalSpellType5Active = IsBloodlustActive(spells);
    SetCasterBusy(caster, false);
}

void InvalidateMapUnder(const CVXVisible& visible)
{
    const Rect32 bounds = visible.updateBounds;
    g_mapView->InvalidateRectangle(&bounds);
}
}

void* CreateGlobalSpells()
{
    return new CVXGlobalSpells(0);
}

void CVXGlobalSpells::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kUpdateGlobalSpellsThread)
    {
        UpdateSpells(thread);
    }
    else if (thread->id == kInvalidThreadId && GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

void ClearDamageMagicReferences(unsigned short magicId)
{
    World* world = g_world;
    DamageMagicReferenceClearVisitor visitor;
    visitor.magicId = magicId;
    visitor.objectMask = ~0u;
    RectangleArea query(world->bounds);
    Rect32 bounds = query.bounds;
    bounds.Intersect(&world->bounds);
    const int firstColumn = bounds.left / kSpatialCellSize;
    const unsigned int lastRow = bounds.bottom / kSpatialCellSize;
    const int lastColumn = bounds.right / kSpatialCellSize;
    for (unsigned int row = bounds.top / kSpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
            (firstColumn + 1) * kSpatialCellSize, row * kSpatialCellSize + kSpatialCellSize);
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialGridWidth + column];
            if (cell.objectFlags & visitor.objectMask)
            {
                const int overlap = query.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == 1 || overlap == 2)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == 1 && !object->position.IsInside(&query.bounds))
                            continue;
                        if ((object->dwFlags & visitor.objectMask) && !visitor.VisitObject(object))
                            return;
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

bool DamageMagicReferenceClearVisitor::VisitObject(CVXMapObj* object)
{
    CObject* query = object;
    if (query)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(query->CastTo(g_unitClassName));
        if (unit && unit->damage_magic == magicId)
        {
            unit->damage_magic = kInvalidObjectHandle;
        }
    }
    return true;
}

void InitializeGlobalSpellNames()
{
    for (int index = 0; index < kGlobalSpellCount; ++index)
        new (&g_globalSpellNames[index]) stl::string();
    atexit(DestroyGlobalSpellNames);
}

void DestroyGlobalSpellNames()
{
    if (g_globalSpellNamesDestroyed & 1)
        return;
    g_globalSpellNamesDestroyed |= 1;
    for (int index = kGlobalSpellCount - 1; index >= 0; --index)
        g_globalSpellNames[index].~string();
}

// Compiler gap: not proven equal to the original (different: 16 of 180 trials agree. First difference: call #8 to 0070aa80: stack argument 1 is 0x1002e100 in the original, 0xc in the rebuilt). The game runs the original machine code for this function.
void InitializeGlobalSpellConfiguration()
{
    if (g_globalSpellDurations[0] != kUninitializedSpellDuration)
        return;

    g_globalSpellDurations[0] = -1;
    const char* durationKeys[] =
    {
        "StonehengeDurationWindOfWisdom", "StonehengeDurationStarvation",
        "StonehengeDurationGoldenRain", "StonehengeDurationFinalSacrifice",
        "StonehengeDurationBloodlust", "StonehengeDurationTeutonDisaster", "TributeDuration"
    };
    int seconds;
    for (int index = 1; index < kGlobalSpellCount; ++index)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", durationKeys[index - 1], &seconds);
        g_globalSpellDurations[index] = static_cast<unsigned int>(seconds) * kMillisecondsPerSecond;
    }

    g_globalSpellNames[0] = kEmptyTextLiteral;
    const char* spellNames[] =
    {
        "Wind of wisdom", "Starvation", "Golden rain", "Death wish",
        "Bloodlust", "Teuton uprising", "Tribute"
    };
    for (int index = 1; index < kGlobalSpellCount; ++index)
    {
        SetTranslatedSpellName(g_globalSpellNames[index], spellNames[index - 1]);
    }
}

CVXGlobalSpells::CVXGlobalSpells()
    : CVXThreadable(g_game->threadManagers[0], 0, 1)
{
    CVXGlobalSpellsVisible* spellDisplay = new CVXGlobalSpellsVisible(this);
    is_thread_running = 0;
    visible = spellDisplay;
}

CVXGlobalSpells::~CVXGlobalSpells()
{
    DeleteThread(kUpdateGlobalSpellsThread);
}

void CVXGlobalSpells::UpdateSpells(ThreadRecord* thread)
{
    const int activeCount = CountActiveSpells(spellEntries);
    if (activeCount > 0)
    {
        InvalidateMapUnder(*visible);
        if (visible->hidden)
            RefreshTeamStatusDisplay();
        visible->SetHiddenState(false);
        visible->SetHeight(activeCount);
        InvalidateMapUnder(*visible);
        RescheduleThread(thread, kSpellRescheduleIntervalMs);
    }
    else
    {
        if (!visible->hidden)
            RefreshTeamStatusDisplay();
        InvalidateMapUnder(*visible);
        visible->SetHiddenState(true);
        is_thread_running = false;
    }

    // Removing a spell shifts the ones behind it, so scan again until nothing expired is left.
    bool removed;
    do
    {
        removed = false;
        for (unsigned int index = 0; index < spellEntries.size(); ++index)
        {
            const GlobalSpell& spell = spellEntries[index];
            if (IsSpellActive(spell))
                continue;
            RemoveSpellOfCaster(*this, static_cast<CVXBuilding*>(ResolveHandle(spell.stonehengeId)));
            removed = true;
        }
    } while (removed);
}

int CVXGlobalSpells::StartSpell(CVXBuilding* building, int spellType, int playerId, unsigned int data)
{
    InitializeGlobalSpellConfiguration();

    GlobalSpell spell;
    spell.spellType = spellType;
    spell.playerId = playerId;
    spell.startTime = g_game->commandTime;
    spell.stonehengeId = building->Handle;
    spell.data = data;
    spellEntries.push_back(spell);

    if (!is_thread_running)
    {
        is_thread_running = true;
        ScheduleThread(kSpellUpdateThreadId, 0);
    }

    InvalidateMapUnder(*visible);
    visible->SetHeight(visible->unscaledHeight + 1);
    InvalidateMapUnder(*visible);

    g_isGlobalSpellType5Active = IsBloodlustActive(spellEntries);
    SetCasterBusy(building, true);
    return g_isGlobalSpellType5Active;
}

void CVXGlobalSpells::StopSpell(CVXBuilding* building)
{
    RemoveSpellOfCaster(*this, building);
}

unsigned int CVXGlobalSpells::GetSpellType(const CVXBuilding* building)
{
    for (const GlobalSpell& spell : spellEntries)
    {
        if (spell.stonehengeId == building->Handle)
        {
            return spell.spellType;
        }
    }
    return 0;
}

void CVXGlobalSpells::SetSpellData(const CVXBuilding* building, unsigned int data)
{
    for (GlobalSpell& spell : spellEntries)
    {
        if (spell.stonehengeId == building->Handle)
        {
            spell.data = data;
        }
    }
}

void CVXGlobalSpells::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "GlobalSpells");
    CVXThreadable::Persist(stream);
    stream->SerializeUnsignedInt(&is_thread_running, "is_thread_running");

    int spellCount = static_cast<int>(spellEntries.size());
    stream->SerializeInt(&spellCount, "spells_count");
    if (stream->loading != 1)
    {
        for (unsigned int index = 0; index < static_cast<unsigned int>(spellCount); ++index)
        {
            PersistGlobalSpell(stream, spellEntries[index]);
        }
        return;
    }

    InitializeGlobalSpellConfiguration();
    spellEntries.clear();
    GlobalSpell spell;
    for (unsigned int index = 0; index < static_cast<unsigned int>(spellCount); ++index)
    {
        spell.stonehengeId = kInvalidObjectHandle;
        InitializeGlobalSpellConfiguration();
        PersistGlobalSpell(stream, spell);
        spellEntries.push_back(spell);
        if (!is_thread_running)
        {
            is_thread_running = 1;
            ScheduleThread(kSpellUpdateThreadId, 0);
        }
    }

    visible = new CVXGlobalSpellsVisible(this);
    visible->SetHeight(spellCount);
    g_isGlobalSpellType5Active = HasActiveTrackedGlobalSpell(spellEntries);
}

void CVXGlobalSpells::DrawZoomMap(void* surface, Point32 position)
{
    position.x = static_cast<unsigned int>(visible->x) + static_cast<unsigned int>(position.x) -
                 static_cast<unsigned int>(g_mapView->viewport.left);
    position.y = static_cast<unsigned int>(visible->y) + static_cast<unsigned int>(position.y) -
                 static_cast<unsigned int>(g_mapView->viewport.top);
    visible->DrawSpellEntries(surface, &position);
}

const char* CVXGlobalSpells::GetClassName()
{
    return kGlobalSpellsClassToken;
}

void* CVXGlobalSpells::CastTo(const char* className)
{
    if (className == kGlobalSpellsClassToken)
    {
        return this;
    }
    return CVXThreadable::CastTo(className);
}
