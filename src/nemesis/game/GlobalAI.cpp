#include "game/GlobalAI.h"

#include "base/Geometry.h"
#include "base/Strings.h"
#include "engine/ScriptObjectList.h"
#include "game/AI.h"
#include "game/AIExecution.h"
#include "game/ArmySquad.h"
#include "game/Command.h"
#include "game/Gaika.h"
#include "game/GaikaManager.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptGaika.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MapDebugOverlay.h"
#include "world/MapObject.h"

#include "stl/deque.h"
#include "stl/vector.h"

namespace
{
constexpr int kPlayerCount = 16;
constexpr unsigned short kSquadAffiliationExcluded = 4;
constexpr unsigned int kAlliedRelation = 2;
constexpr unsigned int kEnemyRelation = 4;

enum SquadRegionMatch : unsigned int
{
    NoRegionMatch = 0,
    AssignedRegionMatch = 1,
    CurrentRegionMatch = 2,
    CompleteRegionMatch = 4
};

const int kGlobalAiPlayerCount = 16;
const unsigned int kSquadOwnerMask = 0x0f;
const unsigned int kUnmatchedRegionClassification = 0;
const unsigned int kDistanceLimitedRegionClassification = 1;
const unsigned int kPromotableRegionClassification = 2;
const unsigned int kFinalRegionClassification = 4;
const unsigned short kInvalidRegionShip = 0xffff;

unsigned short ResolveAssignedSquadRegion(const ArmySquad& squad, const CVXBasicGame& game)
{
    const short orderIndex = static_cast<short>(squad.order);
    if (orderIndex >= 0)
    {
        const unsigned int ownerIndex = squad.id & kSquadOwnerMask;
        CVXAI* ownerAI = game.players[ownerIndex].ai;
        if (ownerAI)
        {
            const AIExecutionOrder& order = ownerAI->executionAI->todo[orderIndex];
            if (order.priority == 0)
            {
                const unsigned short orderedRegion = static_cast<unsigned short>(order.payload);
                if (orderedRegion != 0)
                {
                    return orderedRegion;
                }
            }
        }
    }

    return squad.destinationGaika != 0 ? squad.destinationGaika : squad.gaikaIn;
}

constexpr unsigned int kMaikaHistoryLimit = 512;
constexpr unsigned int kSquadPlayerMask = 0xf;
constexpr unsigned int kSquadIndexShift = 4;
constexpr unsigned int kSquadIndexMask = 0xfff;

void PersistMaikaHistory(CVXPersistStream* archive, stl::deque<MaikaEntry>& history)
{
    PersistTagScope section(archive, "MAIKAs");
    unsigned int count = history.size();
    archive->SerializeInt(&count, "count");
    history.resize(count, MaikaEntry{0, 0, 0});
    for (unsigned int index = 0; index < count; ++index)
    {
        MaikaEntry& entry = history[index];
        archive->SerializeUShort(&entry.source, "src");
        archive->SerializeUShort(&entry.destination, "dst");
        archive->SerializeUShort(&entry.maika, "maika");
    }
}

unsigned int PersistObjectRegionCount(CVXPersistStream* archive, stl::vector<unsigned int>& objectRegions)
{
    XmlTagScope properties(archive, "properties");
    unsigned int count;
    if (archive->loading == 0)
    {
        count = objectRegions.size();
        archive->SerializeInt(&count, "count");
    }
    else
    {
        archive->SerializeInt(&count, "count");
        objectRegions.clear();
    }
    return count;
}

void PersistObjectRegions(CVXPersistStream* archive, stl::vector<unsigned int>& objectRegions)
{
    PersistTagScope section(archive, "setgaika");
    const unsigned int count = PersistObjectRegionCount(archive, objectRegions);
    for (unsigned int index = 0; index < count; ++index)
    {
        XmlTagScope object(archive, "object");
        if (archive->loading == 0)
        {
            archive->SerializeUnsignedInt(&objectRegions[index], "gaikaset");
        }
        else
        {
            DoNothing();
            unsigned int region;
            archive->SerializeUnsignedInt(&region, "gaikaset");
            objectRegions.push_back(region);
        }
    }
}

// Removes the squad and gives up the whole list once it is empty.
stl::deque<unsigned int>::iterator EraseSquad(SquadList& squadList,
                                                     stl::deque<unsigned int>::iterator position)
{
    auto next = squadList->erase(position);
    if (!squadList->empty())
    {
        return next;
    }
    delete squadList.squads;
    squadList = nullptr;
    return squadList.GetEnd();
}

void UnregisterSquad(SquadList& squadList, unsigned int squadHandle)
{
    if (!squadList.squads)
    {
        return;
    }
    auto position = squadList.GetBegin();
    while (position != squadList.GetEnd() &&
           static_cast<unsigned short>(*position) != static_cast<unsigned short>(squadHandle))
    {
        position++;
    }
    if (position != squadList->end())
    {
        EraseSquad(squadList, position);
    }
}

void RegisterSquad(SquadList& squadList, unsigned int squadHandle)
{
    if (!squadList.squads)
    {
        squadList = new stl::deque<unsigned int>();
    }
    if (squadList.squads)
    {
        squadList->push_back(squadHandle);
    }
}

enum
{
    kWorldUnitsPerSlot = 128,
    kRegionIndexMask = 0xffff
};

unsigned short GetSquadAssignmentRegion(ArmySquad& squad)
{
    const unsigned short assignment = squad.GetAssignmentType();
    return assignment ? assignment : squad.destinationGaika;
}

const short DebugBitmapFormat = 6;
const int DebugBitmapOrientation = 1;
const int DefaultBitmapSaveMode = -1;
const unsigned int GridIndexHighBits = 0xffff0000u;

struct BitmapOwner
{
    explicit BitmapOwner(CBitmap* bitmap) : bitmap(bitmap)
    {
    }

    ~BitmapOwner()
    {
        delete bitmap;
    }

    CBitmap* bitmap;
};

void PaintRegionBitmap(GaikaManager& manager, CBitmap* bitmap)
{
    bitmap->Create(manager.width, manager.height, DebugBitmapFormat, nullptr, DebugBitmapOrientation, 0);
    for (unsigned int y = 0; static_cast<unsigned short>(y) < manager.height; ++y)
    {
        for (unsigned int x = 0; static_cast<unsigned short>(x) < manager.width; ++x)
        {
            const unsigned int index = manager.width * static_cast<unsigned short>(y)
                                     + static_cast<unsigned short>(x);
            const unsigned int colorInput = (index & GridIndexHighBits) | manager.regionLabels[index];
            bitmap->SetPixel(x, y, MakeRegionDebugColor(colorInput));
        }
    }
}
}

inline bool operator==(const MaikaEntry& left, const MaikaEntry& right)
{
    return left.source == right.source && left.destination == right.destination && left.maika == right.maika;
}

unsigned int ReadGaikaRegionCodeById(int gaikaId)
{
    if (gaikaId == 0)
        return 0;

    GaikaRegion* region = nullptr;
    if (g_globalAI)
        region = g_globalAI->GetGaika(gaikaId);
    return region->sourceRegion;
}

unsigned int ReadGaikaRegionCodeAtPosition(unsigned int x, unsigned int y)
{
    GaikaRegion* region = nullptr;
    if (g_globalAI)
    {
        unsigned short index = static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(x, y));
        if (g_globalAI)
            region = g_globalAI->GetGaika(index);
    }
    return region->sourceRegion;
}

unsigned int ReadGaikaRegionCodeAtObjectPosition(const CVXMapObj* object)
{
    int x = object->position.x;
    int y = object->position.y;
    GaikaRegion* region = nullptr;
    if (g_globalAI)
    {
        unsigned short index = static_cast<unsigned short>(CVXGlobalAI::GetGaikaAtPosition(x, y));
        if (g_globalAI)
            region = g_globalAI->GetGaika(index);
    }
    return region->sourceRegion;
}

unsigned int GetShipCount(int playerIndex, int recordIndex)
{
    return g_globalAI->regionCategories[recordIndex].unitCounters[playerIndex];
}

int CountAlliedShips(int player, int recordIndex)
{
    unsigned int total = 0;
    for (int otherPlayer = 0; otherPlayer < kPlayerCount; ++otherPlayer)
    {
        if (GetPlayerRelationMask(player, otherPlayer) == kAlliedRelation)
            total += g_globalAI->regionCategories[recordIndex].unitCounters[otherPlayer];
    }
    return static_cast<int>(total);
}

int CountEnemyShips(int player, int recordIndex)
{
    unsigned int total = 0;
    for (int otherPlayer = 0; otherPlayer < kPlayerCount; ++otherPlayer)
    {
        if (GetPlayerRelationMask(player, otherPlayer) == kEnemyRelation)
            total += g_globalAI->regionCategories[recordIndex].unitCounters[otherPlayer];
    }
    return static_cast<int>(total);
}

unsigned int GetShipNeeds(int playerIndex, int recordIndex)
{
    return g_globalAI->regionCategories[recordIndex].shipNeed[playerIndex];
}

unsigned int EvaluateSquadAffiliationMatch(ArmySquad* squad, short affiliation, int ignoreExclusionFlag)
{
    if (!squad || (!ignoreExclusionFlag && (squad->flags & kSquadAffiliationExcluded)))
        return NoRegionMatch;

    short assignedRegion = static_cast<short>(squad->GetAssignmentType());
    if (assignedRegion == 0)
        assignedRegion = static_cast<short>(squad->destinationGaika);

    bool currentRegionMatches = static_cast<short>(squad->gaikaIn) == affiliation;
    if (assignedRegion == affiliation)
        return currentRegionMatches ? CompleteRegionMatch : AssignedRegionMatch;
    return currentRegionMatches ? CurrentRegionMatch : NoRegionMatch;
}

void RefineSquadRegionClassification(
    unsigned int* classification, ArmySquad* squad, unsigned short regionIndex, int playerIndex)
{
    const unsigned int initialClassification = *classification;
    if (initialClassification == kFinalRegionClassification || playerIndex >= kGlobalAiPlayerCount)
    {
        return;
    }

    CVXAI* playerAI = g_game->players[playerIndex].ai;
    if (!playerAI || playerAI->difficulty == 0)
    {
        return;
    }
    const short distanceLimitIndex = static_cast<short>(playerAI->difficulty);

    const unsigned short assignedRegion = ResolveAssignedSquadRegion(*squad, *g_game);

    if (initialClassification == kPromotableRegionClassification)
    {
        if (assignedRegion == regionIndex)
        {
            *classification = kFinalRegionClassification;
        }
        return;
    }
    if (initialClassification != kDistanceLimitedRegionClassification)
    {
        return;
    }
    if (assignedRegion != regionIndex)
    {
        *classification = kUnmatchedRegionClassification;
        return;
    }

    CVXUnit* leader = squad->GetLeader();
    Point32 leaderPosition;
    leader->GetTargetPosition(&leaderPosition);
    GaikaRegion* region = g_globalAI ? &g_globalAI->regions[regionIndex] : nullptr;
    const Point32& regionPosition = region->seedPosition;
    const unsigned int deltaX = static_cast<unsigned int>(regionPosition.x)
        - static_cast<unsigned int>(leaderPosition.x);
    const unsigned int deltaY = static_cast<unsigned int>(regionPosition.y)
        - static_cast<unsigned int>(leaderPosition.y);
    const int distance = static_cast<int>(IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY));
    if (distance > kSquadTargetDistanceLimits[distanceLimitIndex])
    {
        *classification = kUnmatchedRegionClassification;
    }
}

void PersistLsaRegion(CVXPersistStream* archive, LsaRegion* region)
{
    int type;
    if (archive->loading == 0)
    {
        type = region->category;
        archive->SerializeLong(&type, "type");
    }
    else
    {
        archive->SerializeLong(&type, "type");
        region->category = type;
    }

    archive->SerializeInt(&region->position.y, "coverage");
    archive->SerializeUShort(&region->neighborCount, "adjcount");
    if (archive->loading == 1)
    {
        region->neighbors = region->neighborCount ? new unsigned short[region->neighborCount] : nullptr;
    }
    for (unsigned int index = 0; index < region->neighborCount; ++index)
    {
        archive->SerializeUShort(&region->neighbors[index], "adj");
    }

    int distanceCount;
    if (archive->loading == 0)
    {
        distanceCount = region->distances ? static_cast<int>(g_globalAI->regionCategories.size()) : 0;
        archive->SerializeInt(&distanceCount, "dists");
    }
    else
    {
        archive->SerializeInt(&distanceCount, "dists");
        region->distances = distanceCount ? new unsigned short[distanceCount] : nullptr;
    }
    for (int index = 0; index < distanceCount; ++index)
    {
        archive->SerializeUShort(&region->distances[index], "adj");
    }

    for (unsigned int& shipNeed : region->categoryValues)
    {
        archive->SerializeLong(&shipNeed, "shipneed");
    }
    for (unsigned int& shipCount : region->unitCounters)
    {
        archive->SerializeLong(&shipCount, "shipcount");
    }

    PersistTagScope shipsScope(archive, "ships");
    unsigned int count;
    {
        XmlTagScope propertiesScope(archive, "properties");
        if (archive->loading == 0)
        {
            count = region->units.objectIds.size();
            archive->SerializeInt(&count, "count");
        }
        else
        {
            archive->SerializeInt(&count, "count");
            region->units.objectIds.clear();
        }
    }

    for (unsigned int index = 0; index < count; ++index)
    {
        XmlTagScope objectScope(archive, "object");
        if (archive->loading == 0)
        {
            archive->SerializeHandle(&region->units.objectIds[index], "ship");
        }
        else
        {
            unsigned short ship = kInvalidRegionShip;
            DoNothing();
            archive->SerializeHandle(&ship, "ship");
            region->units.objectIds.push_back(ship);
        }
    }
}

void CVXGlobalAI::Persist(CVXPersistStream* archive)
{
    FormatSharedString("CVXGlobalAI::Persist()\n");
    {
        PersistTagScope section(archive, "GAIKAs");
        stl::vector<GaikaRegion>& gaikas = objectRegionIndices.regions;
        unsigned int count = gaikas.size();
        archive->SerializeInt(&count, "count");
        {
            const GaikaRegion emptyRegion;
            gaikas.resize(count, emptyRegion);
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            PersistGaikaRegion(archive, &gaikas[index]);
        }
    }
    {
        PersistTagScope section(archive, "LSAs");
        stl::vector<LsaRegion>& categories = objectRegionIndices.regionRecords;
        unsigned int count = categories.size();
        archive->SerializeInt(&count, "count");
        {
            const LsaRegion emptyCategory;
            categories.resize(count, emptyCategory);
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            PersistLsaRegion(archive, &categories[index]);
        }
    }

    archive->SerializeUShort(&objectRegionIndices.width, "slotresx");
    archive->SerializeUShort(&objectRegionIndices.height, "slotresy");
    const unsigned int slotCount = objectRegionIndices.width * objectRegionIndices.height;
    if (archive->loading == 1)
    {
        delete[] objectRegionIndices.regionLabels;
        objectRegionIndices.regionLabels = nullptr;
        objectRegionIndices.regionLabels = new unsigned short[slotCount];
    }
    archive->SerializeBytes(objectRegionIndices.regionLabels, slotCount * sizeof(unsigned short), "GAIKASlots");

    PersistMaikaHistory(archive, maikaHistory);
    PersistObjectRegions(archive, objectRegionIndices.objectRegionIndices);
    PersistSquadLists(archive);
}

GaikaRegion* CVXGlobalAI::GetGaika(unsigned short index)
{
    return &regions[index];
}

// Compiler gap: not proven equal to the original (different: 239 of 256 trials agree. First difference: original: return ; rebuilt: fault access to 0x5b39 (after 0 calls)). The game runs the original machine code for this function.
unsigned int __stdcall CVXGlobalAI::GetGaikaAtPosition(int x, int y)
{
    if (x < 0 || y < 0)
    {
        return 0;
    }

    const unsigned int column = (static_cast<unsigned int>(x) / kWorldUnitsPerSlot) & kRegionIndexMask;
    const unsigned int row = (static_cast<unsigned int>(y) / kWorldUnitsPerSlot) & kRegionIndexMask;
    return g_globalAI->objectRegionIndices.regionLabels[row * g_globalAI->objectRegionIndices.width + column];
}

void CVXGlobalAI::RecordMaika(unsigned short source, unsigned short destination, unsigned short maika)
{
    const MaikaEntry entry = {source, destination, maika};
    auto known = maikaHistory.begin();
    int remaining = static_cast<int>(maikaHistory.size());
    while (remaining > 0 && !(*known == entry))
    {
        ++known;
        --remaining;
    }
    if (remaining > 0)
    {
        if (known == maikaHistory.begin())
        {
            return;
        }
        maikaHistory.erase(known);
    }
    else if (maikaHistory.size() >= kMaikaHistoryLimit)
    {
        maikaHistory.pop_back();
    }
    maikaHistory.push_front(entry);
}

void CVXGlobalAI::UpdateSquadRegionRegistration(unsigned int squadHandle, unsigned int oldRegion,
                                                unsigned int newRegion)
{
    const unsigned short previousRegion = static_cast<unsigned short>(oldRegion);
    const unsigned short nextRegion = static_cast<unsigned short>(newRegion);
    if (previousRegion == nextRegion)
    {
        return;
    }
    const ArmySquad* squad =
        GetPlayerSquad(squadHandle & kSquadPlayerMask, (squadHandle >> kSquadIndexShift) & kSquadIndexMask);
    if (!squad)
    {
        return;
    }
    if (previousRegion != 0 && previousRegion != squad->gaikaIn)
    {
        UnregisterSquad(objectRegionIndices.regions[previousRegion].squadList, squadHandle);
    }
    if (nextRegion != 0 && nextRegion != squad->gaikaIn)
    {
        RegisterSquad(objectRegionIndices.regions[nextRegion].squadList, squadHandle);
    }
}

void CVXGlobalAI::UpdateObjectGaika(unsigned int objectId, unsigned int oldGaika, unsigned int newGaika)
{
    const unsigned short oldRegion = static_cast<unsigned short>(oldGaika);
    const unsigned short newRegion = static_cast<unsigned short>(newGaika);
    if (oldRegion == newRegion)
    {
        return;
    }
    ArmySquad* squad = GetPlayerSquad(objectId & kSquadPlayerMask,
                                    (objectId >> kSquadIndexShift) & kSquadIndexMask);
    if (!squad)
    {
        return;
    }
    if (oldRegion != 0)
    {
        const unsigned short assignment = GetSquadAssignmentRegion(*squad);
        if (oldRegion != assignment)
        {
            GaikaRegion* region = &objectRegionIndices.regions[oldRegion];
            if (region && region->squadList.squads)
            {
                SquadList& list = region->squadList;
                auto position = list.GetBegin();
                for (; position != list.GetEnd(); ++position)
                {
                    if (static_cast<unsigned short>(*position) == static_cast<unsigned short>(objectId))
                    {
                        break;
                    }
                }
                if (position != list.GetEnd())
                {
                    list.squads->erase(position);
                    if (list.squads->empty())
                    {
                        delete list.squads;
                        list.squads = nullptr;
                        list.GetEnd();
                    }
                }
            }
        }
    }
    if (newRegion != 0)
    {
        const unsigned short assignment = GetSquadAssignmentRegion(*squad);
        if (newRegion != assignment)
        {
            GaikaRegion* region = &objectRegionIndices.regions[newRegion];
            if (region)
            {
                SquadList& list = region->squadList;
                if (!list.squads)
                {
                    list.squads = new stl::deque<unsigned int>();
                }
                if (list.squads)
                {
                    list.squads->push_back(objectId);
                }
            }
        }
    }
    squad->gaikaIn = newRegion;
}

unsigned int CVXGlobalAI::ReadAIRegionCounter(int column, unsigned int row)
{
    return regionCategories[static_cast<unsigned short>(row)].unitCounters[column];
}

void CVXGlobalAI::WriteAIRegionCounter(int column, unsigned int row, unsigned int count)
{
    regionCategories[static_cast<unsigned short>(row)].unitCounters[column] = count;
}

__declspec(noinline) unsigned int CVXGlobalAI::ReadRegionTagAtWorldPosition(int x, int y)
{
    unsigned short regionIndex = 0;
    if (x >= 0 && y >= 0)
    {
        const unsigned int column = static_cast<unsigned short>(static_cast<unsigned int>(x) >> 7);
        const unsigned int row = static_cast<unsigned short>(static_cast<unsigned int>(y) >> 7);
        regionIndex = gaikaSlots[row * slotResolutionX + column];
    }
    const GaikaRegion* region = regions + regionIndex;
    return region ? region->sourceRegion : 0;
}

void CVXGlobalAI::AppendUnitIdentifierToRegionQueue(const CHandleObject* item, unsigned int index)
{
    regionCategories[static_cast<unsigned short>(index)].units.objectIds.push_back(
        static_cast<unsigned short>(item->Handle));
}

ScriptObjectList* CVXGlobalAI::FindRegionUnitQueue(unsigned int recordId)
{
    const unsigned int index = static_cast<unsigned short>(recordId);
    return index < regionCategories.size() ? &regionCategories[index].units : nullptr;
}

void CVXGlobalAI::SaveDebugBitmap(const char* filename)
{
    BitmapOwner owner(new CBitmap());
    PaintRegionBitmap(objectRegionIndices, owner.bitmap);
    SaveBitmapToFile(filename, owner.bitmap, DefaultBitmapSaveMode);
}

