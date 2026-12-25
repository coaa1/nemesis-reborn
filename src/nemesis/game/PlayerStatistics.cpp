#include "game/PlayerStatistics.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/AI.h"
#include "game/Building.h"
#include "game/GameSettings.h"
#include "game/Item.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "game/Wagon.h"
#include "game/Warehouse.h"
#include "platform/LocalDateTime.h"
#include "resource/HPFileSystem.h"
#include "resource/HandleObject.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "ui/GameMenu.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const int kStatisticsPlayerCount = 16;
const int kActivePlayerState = 1;
const unsigned int kAlliedDiplomacyFlag = 1u;
const int kPlayerCount = 16;
const unsigned int kScorePercent = 100;
const unsigned int kGoldPerAchievementPoint = 500;
const unsigned int kResourcesPerPowerPoint = 100;
const unsigned int kMilitaryDamageBonus = 1000;
const unsigned int kMilitaryDefenseBonus = 10000;
const unsigned int kPlayerMaskShiftMask = 31;

unsigned int CalculateMilitaryRatio(const PlayerGameStatistics& statistics)
{
    const unsigned int inflicted = static_cast<unsigned int>(statistics.damageInflicted);
    const unsigned int taken = static_cast<unsigned int>(statistics.damageTaken);
    const unsigned int killed = static_cast<unsigned int>(statistics.killHealths);
    const unsigned int lost = static_cast<unsigned int>(statistics.dieHealths);
    return ((killed / 2 + inflicted + kMilitaryDamageBonus) * kScorePercent)
        / (lost / 2 + taken + kMilitaryDefenseBonus);
}

const unsigned int kInflictedScoreBaseline = 1000;
const unsigned int kTakenScoreBaseline = 10000;
const unsigned int kPercentageScale = 100;
constexpr unsigned int UnitObjectFlag = 0x00400000u;
constexpr unsigned int ExcludedFromScoreFlag = 0x08000000u;
constexpr unsigned int StrengthValueMask = 0xffffu;
constexpr unsigned int PlayerBitMask = 31u;
constexpr int ActivePlayerState = 1;
constexpr int SpatialCellSize = 256;
constexpr unsigned int TownHallPoints = 20;
constexpr unsigned int OtherSettlementPoints = 3;
constexpr unsigned int AssetScoreDivisor = 100;
constexpr unsigned int GoldBonusDivisor = 500;
constexpr unsigned int InflictedDamageBaseline = 1000;
constexpr unsigned int TakenDamageBaseline = 10000;
constexpr unsigned int PercentageScale = 100;

void AccumulateSettlementScores(PlayerScoreTotals& totals, bool callUnitConversion)
{
    for (CVXSettlement* settlement : g_world->settlements)
    {
        if (!settlement)
        {
            continue;
        }

        if ((1u << (settlement->player->playerIndex & PlayerBitMask)) == totals.ownerMask)
        {
            CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
            if (warehouse)
            {
                totals.primaryResources += warehouse->cur_gold;
                totals.secondaryResources += warehouse->cur_food;
            }

            CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
            totals.settlementPoints += reinterpret_cast<ScriptClassDefinition*>(building->definition)->IsDerivedFromName("BaseTownhall")
                ? TownHallPoints : OtherSettlementPoints;
        }

        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(settlement->unitHolderId));
        if (!holder)
        {
            continue;
        }

        for (unsigned short unitId : holder->containedUnits.objectIds)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(unitId));
            if (!object || !(object->dwFlags & totals.ownerMask) || (object->dwFlags & ExcludedFromScoreFlag))
            {
                continue;
            }

            CVXUnit* unit = callUnitConversion ? object->AsUnit()
                : ((object->dwFlags & UnitObjectFlag) ? static_cast<CVXUnit*>(object) : nullptr);
            totals.settlementUnitValue += static_cast<unsigned int>(CalculateUnitStrength(unit)) & StrengthValueMask;
        }
    }
}

unsigned int CalculateAssetScore(const PlayerScoreTotals& totals)
{
    unsigned int assets = (totals.secondaryResources >> 1) + totals.worldUnitValue
        + totals.settlementUnitValue + totals.primaryResources;
    return totals.settlementPoints + assets / AssetScoreDivisor;
}

const int SpatialCellsPerRow = 128;
const int PartialRectangleOverlap = 1;
const int FullRectangleOverlap = 2;
const unsigned int PlayerMaskBitIndexMask = 31;
const unsigned int ExcludedFromSettlementScoreFlag = 0x08000000;
const unsigned int TownHallScorePoints = 20;
const unsigned int OtherSettlementScorePoints = 3;

void AccumulateWorldObjects(PlayerScoreTotals& totals)
{
    RectangleArea query(g_world->bounds);
    World* world = g_world;
    Rect32 clipped;
    query.CopyViewBounds(&clipped);
    clipped.Intersect(&world->bounds);

    const unsigned int scanMask = totals.scanMask;
    const int firstX = clipped.left / SpatialCellSize;
    const int lastX = clipped.right / SpatialCellSize;
    const unsigned int lastY = clipped.bottom / SpatialCellSize;
    const unsigned int firstY = clipped.top / SpatialCellSize;

    for (unsigned int y = firstY; y <= lastY; ++y)
    {
        const int top = y * SpatialCellSize;
        Rect32 cellBounds(firstX * SpatialCellSize, top, (firstX + 1) * SpatialCellSize,
                          top + SpatialCellSize);

        for (int x = firstX; x <= lastX; ++x)
        {
            SpatialObjectCell& cell = world->cells[y * SpatialCellsPerRow + x];
            if (cell.objectFlags & scanMask)
            {
                const int overlap = query.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == PartialRectangleOverlap || overlap == FullRectangleOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == PartialRectangleOverlap && !object->position.IsInside(&query.bounds))
                        {
                            continue;
                        }
                        if ((object->dwFlags & scanMask) && !totals.AccumulateUnit(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}
}

void GameStatistics::InitializePlayers(TVXBasicGameSettings* configuration)
{
    const bool multiplayer = g_game && g_game->CastTo(kMultiplayerGameClassName);
    players[0].Initialize(multiplayer, configuration->players[0].race);
    players[0].playerId = 0;
    for (int playerIndex = 1; playerIndex < kStatisticsPlayerCount; ++playerIndex)
    {
        players[playerIndex] = players[0];
        players[playerIndex].race = configuration->players[playerIndex].race;
        players[playerIndex].playerId = playerIndex;
    }

    for (int playerIndex = 0; playerIndex < kStatisticsPlayerCount; ++playerIndex)
    {
        PlayerState& player = g_game->players[playerIndex];
        for (int otherIndex = 0; otherIndex < kStatisticsPlayerCount; ++otherIndex)
        {
            if (playerIndex == otherIndex)
            {
                continue;
            }
            PlayerState& other = g_game->players[otherIndex];
            if (player.status != kActivePlayerState || other.status != kActivePlayerState)
            {
                continue;
            }
            if ((player.diplomacyFlags[other.playerIndex] & kAlliedDiplomacyFlag) == 0)
            {
                ++players[playerIndex].enemyCount;
            }
            else
            {
                ++players[playerIndex].allyCount;
            }
        }
    }
}

PlayerGameStatistics* PlayerGameStatistics::GetActivePlayerStatistics(int playerIndex)
{
    PlayerState* player = playerIndex < kPlayerCount ? &g_game->players[playerIndex] : nullptr;
    if (player->status != kActivePlayerState)
        return this;
    return &this[static_cast<unsigned int>(playerIndex) + 1u];
}

PlayerGameStatistics* PlayerGameStatistics::GetPlayerStatistics(int playerIndex)
{
    return &this[static_cast<unsigned int>(playerIndex) + 1u];
}

void PlayerGameStatistics::Initialize(unsigned char multiplayerValue, unsigned int raceValue)
{
    char identifier[256];
    GenerateGuidHexString(identifier, sizeof(identifier));
    id = identifier;
    multiplayer = multiplayerValue;
    race = raceValue;

    LocalDateTime date;
    date.ReadLocalTime();
    year = date.year;
    month = date.month;
    day = date.day;
    hour = date.hour;
    minute = date.minute;
}

const char* PlayerGameStatistics::WriteIni(const char* section, IniConfiguration* writer)
{
    favoriteUnit.clear();
    unsigned int greatestGoldSpent = 0;
    for (const auto& entry : goldSpentByClass)
    {
        if (static_cast<unsigned int>(entry.second) > greatestGoldSpent)
        {
            greatestGoldSpent = static_cast<unsigned int>(entry.second);
            favoriteUnit = entry.first->mapName;
        }
    }

    const char* error = writer->SetString(section, "id", id.c_str());
    if (error)
        return error;
    error = writer->SetInteger(section, "year", year);
    if (error)
        return error;
    error = writer->SetInteger(section, "month", month);
    if (error)
        return error;
    error = writer->SetInteger(section, "day", day);
    if (error)
        return error;
    error = writer->SetInteger(section, "hour", hour);
    if (error)
        return error;
    error = writer->SetInteger(section, "minute", minute);
    if (error)
        return error;
    error = writer->SetInteger(section, "duration", duration);
    if (error)
        return error;
    error = writer->SetInteger(section, "mapsize", mapSize);
    if (error)
        return error;
    error = writer->SetInteger(section, "multi", multiplayer);
    if (error)
        return error;
    error = writer->SetInteger(section, "lost", result);
    if (error)
        return error;
    error = writer->SetInteger(section, "gold", goldUsed);
    if (error)
        return error;
    error = writer->SetInteger(section, "food", foodUsed);
    if (error)
        return error;
    error = writer->SetInteger(section, "units_prod", unitsProduced);
    if (error)
        return error;
    error = writer->SetInteger(section, "units_killed", unitsKilled);
    if (error)
        return error;
    error = writer->SetInteger(section, "units_lost", unitsLost);
    if (error)
        return error;
    error = writer->SetInteger(section, "units_max", maximumUnits);
    if (error)
        return error;
    error = writer->SetInteger(section, "level_max", highestLevel);
    if (error)
        return error;
    error = writer->SetString(section, "level_max_unit", highestLevelUnit.c_str());
    if (error)
        return error;
    error = writer->SetInteger(section, "health_sacr", healthSacrificed);
    if (error)
        return error;
    error = writer->SetInteger(section, "priests", priests);
    if (error)
        return error;
    error = writer->SetString(section, "favorite", favoriteUnit.c_str());
    if (error)
        return error;
    error = writer->SetInteger(section, "enemies", enemyCount);
    if (error)
        return error;
    error = writer->SetInteger(section, "allies", allyCount);
    if (error)
        return error;
    error = writer->SetInteger(section, "race", race);
    if (error)
        return error;
    error = writer->SetInteger(section, "damage_taken", damageTaken);
    if (error)
        return error;
    error = writer->SetInteger(section, "damage_inflicted", damageInflicted);
    if (error)
        return error;
    error = writer->SetInteger(section, "player_id", playerId);
    if (error)
        return error;
    error = writer->SetInteger(section, "poser_score", powerScore);
    if (error)
        return error;
    error = writer->SetInteger(section, "kill_healths", killHealths);
    if (error)
        return error;
    error = writer->SetInteger(section, "die_healths", dieHealths);
    if (error)
        return error;
    return nullptr;
}

const char* PlayerGameStatistics::ReadIni(const char* section, IniConfiguration* reader)
{
    const char* text = reader->GetString(section, "id");
    if (!text)
        return g_variantSelectionError;
    id = text;

    int value = 0;
    if (const char* error = reader->ReadInteger(section, "year", &value))
        return error;
    year = static_cast<unsigned short>(value);

    if (const char* error = reader->ReadInteger(section, "month", &value))
        return error;
    month = static_cast<unsigned short>(value);

    if (const char* error = reader->ReadInteger(section, "day", &value))
        return error;
    day = static_cast<unsigned short>(value);

    if (const char* error = reader->ReadInteger(section, "hour", &value))
        return error;
    hour = static_cast<unsigned short>(value);

    if (const char* error = reader->ReadInteger(section, "minute", &value))
        return error;
    minute = static_cast<unsigned short>(value);

    if (const char* error = reader->ReadInteger(section, "duration", &value))
        return error;
    duration = value;

    if (const char* error = reader->ReadInteger(section, "mapsize", &value))
        return error;
    mapSize = value;

    if (const char* error = reader->ReadInteger(section, "multi", &value))
        return error;
    multiplayer = value != 0;

    if (const char* error = reader->ReadInteger(section, "lost", &value))
        return error;
    result = value != 0;

    if (const char* error = reader->ReadInteger(section, "gold", &value))
        return error;
    goldUsed = value;

    if (const char* error = reader->ReadInteger(section, "food", &value))
        return error;
    foodUsed = value;

    if (const char* error = reader->ReadInteger(section, "units_prod", &value))
        return error;
    unitsProduced = value;

    if (const char* error = reader->ReadInteger(section, "units_killed", &value))
        return error;
    unitsKilled = value;

    if (const char* error = reader->ReadInteger(section, "units_lost", &value))
        return error;
    unitsLost = value;

    if (const char* error = reader->ReadInteger(section, "units_max", &value))
        return error;
    maximumUnits = value;

    if (const char* error = reader->ReadInteger(section, "level_max", &value))
        return error;
    highestLevel = value;

    text = reader->GetString(section, "level_max_unit");
    if (!text)
        return g_variantSelectionError;
    highestLevelUnit = text;

    if (const char* error = reader->ReadInteger(section, "health_sacr", &value))
        return error;
    healthSacrificed = value;

    if (const char* error = reader->ReadInteger(section, "priests", &value))
        return error;
    priests = value;

    text = reader->GetString(section, "favorite");
    if (!text)
        return nullptr;
    favoriteUnit = text;

    if (const char* error = reader->ReadInteger(section, "enemies", &value))
        return error;
    enemyCount = value;

    if (const char* error = reader->ReadInteger(section, "allies", &value))
        return error;
    allyCount = value;

    if (const char* error = reader->ReadInteger(section, "race", &value))
        return error;
    race = static_cast<unsigned int>(value);

    if (const char* error = reader->ReadInteger(section, "damage_taken", &value))
        return error;
    damageTaken = value;

    if (const char* error = reader->ReadInteger(section, "damage_inflicted", &value))
        return error;
    damageInflicted = value;

    if (const char* error = reader->ReadInteger(section, "player_id", &playerId))
        return error;
    if (const char* error = reader->ReadInteger(section, "poser_score", &powerScore))
        return error;

    if (const char* error = reader->ReadInteger(section, "kill_healths", &value))
        return error;
    killHealths = value;

    if (const char* error = reader->ReadInteger(section, "die_healths", &value))
        return error;
    dieHealths = value;

    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 69 of 163 trials agree. First difference: call #35: original calls 00000000, rebuilt calls 00487b60). The game runs the original machine code for this function.
void PlayerGameStatistics::Serialize(CVXPersistStream* archive)
{
    PersistTagScope scope(archive, "gamestats");

    archive->SerializeString(&id, "id");
    archive->SerializeUShort(&year, "year");
    archive->SerializeUShort(&month, "month");
    archive->SerializeUShort(&day, "day");
    archive->SerializeUShort(&hour, "hour");
    archive->SerializeUShort(&minute, "minute");
    archive->SerializeInt(&duration, "duration");
    archive->SerializeInt(&mapSize, "map_size");
    unsigned char flag = multiplayer;
    archive->SerializeUChar(&flag, "multiplayer");
    multiplayer = flag != 0;

    flag = result;
    archive->SerializeUChar(&flag, "singleplayer");
    result = flag != 0;
    archive->SerializeInt(&goldUsed, "gold_used");
    archive->SerializeInt(&foodUsed, "food_used");
    archive->SerializeInt(&unitsProduced, "units_produced");
    archive->SerializeInt(&unitsKilled, "units_killed");
    archive->SerializeInt(&unitsLost, "units_lost");
    archive->SerializeInt(&maximumUnits, "units_max");
    archive->SerializeInt(&highestLevel, "highest_level");
    archive->SerializeString(&highestLevelUnit, "highest_level_unit");
    archive->SerializeInt(&healthSacrificed, "health_sacrificed");
    archive->SerializeInt(&priests, "priests");
    archive->SerializeString(&favoriteUnit, "favorite_unit");
    archive->SerializeInt(&enemyCount, "enemies_count");
    archive->SerializeInt(&allyCount, "allies_count");
    archive->SerializeLong(&race, "race");
    archive->SerializeInt(&damageTaken, "damage_taken");
    archive->SerializeInt(&damageInflicted, "damage_inflicted");
    archive->SerializeLong(&playerId, "player_id");
    archive->SerializeLong(&goldCaptured, "gold_captured");
    archive->SerializeInt(&townHallGold, "gold_townhall");
    archive->SerializeInt(&outpostGold, "gold_outpost");
    archive->SerializeLong(&powerScore, "power_score");
    archive->SerializeInt(&killHealths, "kill_healths");
    archive->SerializeInt(&dieHealths, "die_healths");

    if (!archive->loading)
    {
        unsigned int count = goldSpentByClass.size();
        archive->SerializeInt(&count, "size");
        for (auto entry = goldSpentByClass.begin(); entry != goldSpentByClass.end(); ++entry)
        {
            int gold = entry->second;
            stl::string className(entry->first->className.c_str());
            archive->SerializeInt(&gold, "gold");
            archive->SerializeString(&className, "class");
        }
        return;
    }

    unsigned int count;
    archive->SerializeInt(&count, "size");
    for (; count != 0; --count)
    {
        stl::string className;
        int gold;
        archive->SerializeInt(&gold, "gold");
        archive->SerializeString(&className, "class");

        ScriptClassDefinition* objectClass = g_objectClassRegistry->FindClass(className.c_str());
        if (objectClass)
        {
            goldSpentByClass[objectClass] = gold;
        }
    }
}

void PlayerGameStatistics::AddClassGoldSpent(ScriptClassDefinition* objectClass, unsigned int amount)
{
    int& total = goldSpentByClass[objectClass];
    total = static_cast<int>(static_cast<unsigned int>(total) + amount);
}

void PlayerGameStatistics::SubtractItemCost(ScriptClassDefinition* objectClass, int amount)
{
    auto entry = goldSpentByClass.find(objectClass);
    if (entry == goldSpentByClass.end())
        return;
    entry->second = static_cast<int>(static_cast<unsigned int>(entry->second) - static_cast<unsigned int>(amount));
}

unsigned int PlayerGameStatistics::GetScoreMultiplier()
{
    unsigned int numerator = (static_cast<unsigned int>(killHealths) >> 1)
        + static_cast<unsigned int>(damageInflicted) + kInflictedScoreBaseline;
    unsigned int denominator = (static_cast<unsigned int>(dieHealths) >> 1)
        + static_cast<unsigned int>(damageTaken) + kTakenScoreBaseline;
    return numerator * kPercentageScale / denominator;
}

unsigned int PlayerGameStatistics::GetOverallScore()
{
    PlayerState* player = static_cast<int>(playerId) < 16 ? &g_game->players[playerId] : nullptr;
    if (player->status != ActivePlayerState)
    {
        return powerScore;
    }

    unsigned int mask = 1u << (playerId & PlayerBitMask);
    PlayerScoreTotals totals = {mask, 0, 0, 0, 0, 0, mask};
    {
        RectangleArea query(&g_world->bounds);
        g_world->AccumulateUnitAndWagonTotals(&query, &totals);
    }
    AccumulateSettlementScores(totals, true);
    powerScore = CalculateAssetScore(totals);
    return powerScore;
}

unsigned int PlayerGameStatistics::GetPowerScoreBonus()
{
    return static_cast<unsigned int>(goldUsed) / GoldBonusDivisor;
}

int PlayerGameStatistics::GetPowerScore()
{
    PlayerState* player = static_cast<int>(playerId) < 16 ? &g_game->players[playerId] : nullptr;
    int assetScore;
    if (player->status == ActivePlayerState)
    {
        unsigned int mask = 1u << (playerId & PlayerBitMask);
        PlayerScoreTotals totals = {mask, 0, 0, 0, 0, 0, mask};
        totals.AccumulateWorld();
        powerScore = CalculateAssetScore(totals);
        assetScore = static_cast<int>(powerScore);
    }
    else
    {
        assetScore = static_cast<int>(powerScore);
    }

    unsigned int numerator = ((static_cast<unsigned int>(killHealths) >> 1)
        + static_cast<unsigned int>(damageInflicted) + InflictedDamageBaseline) * PercentageScale;
    unsigned int denominator = (static_cast<unsigned int>(dieHealths) >> 1)
        + static_cast<unsigned int>(damageTaken) + TakenDamageBaseline;
    int scaledScore = static_cast<int>((numerator / denominator) * static_cast<unsigned int>(assetScore));
    return static_cast<int>(static_cast<unsigned int>(scaledScore / static_cast<int>(PercentageScale))
        + static_cast<unsigned int>(goldUsed) / GoldBonusDivisor);
}

void PlayerScoreTotals::AccumulateWorld()
{
    AccumulateWorldObjects(*this);

    for (auto settlement = g_world->settlements.begin(); settlement != g_world->settlements.end(); ++settlement)
    {
        CVXSettlement* current = *settlement;
        if (!current)
        {
            continue;
        }

        if ((1u << (current->player->playerIndex & PlayerMaskBitIndexMask)) == ownerMask)
        {
            CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(current->warehouseId));
            if (warehouse)
            {
                primaryResources += warehouse->resourceValues[0];
                secondaryResources += warehouse->resourceValues[1];
            }

            CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(current->centralBuildingId));
            const bool townHall = centralBuilding->GetSelectionClass()->IsDerivedFromName("BaseTownhall") != 0;
            settlementPoints += townHall ? TownHallScorePoints : OtherSettlementScorePoints;
        }

        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(current->unitHolderId));
        if (!holder)
        {
            continue;
        }

        for (auto memberId = holder->containedUnits.objectIds.begin();
             memberId != holder->containedUnits.objectIds.end(); ++memberId)
        {
            CVXMapObj* member = static_cast<CVXMapObj*>(ResolveHandle(*memberId));
            if (!member || !(ownerMask & member->dwFlags) || (member->dwFlags & ExcludedFromSettlementScoreFlag))
            {
                continue;
            }

            CVXUnit* unit = (member->dwFlags & UnitObjectFlag) ? static_cast<CVXUnit*>(member) : nullptr;
            settlementUnitValue += static_cast<unsigned short>(CalculateUnitStrength(unit));
        }
    }
}

bool PlayerScoreTotals::AccumulateUnit(CVXMapObj* object)
{
    unsigned int flags = object->dwFlags;
    if ((flags & ExcludedFromScoreFlag) || !object || !(flags & UnitObjectFlag))
    {
        return true;
    }

    CVXUnit* unit = static_cast<CVXUnit*>(object);
    worldUnitValue += static_cast<unsigned int>(CalculateUnitStrength(unit)) & StrengthValueMask;
    if (object->dwFlags & UnitObjectFlag)
    {
        CObject* interfaceObject = static_cast<CObject*>(object);
        if (!interfaceObject)
        {
            return true;
        }
        CVXWagon* wagon = static_cast<CVXWagon*>(interfaceObject->CastTo(g_cvxWagonClassName));
        if (wagon)
        {
            if (wagon->cargoType == 0)
            {
                primaryResources += wagon->cargoAmount;
            }
            else
            {
                secondaryResources += wagon->cargoAmount;
            }
        }
    }
    return true;
}

unsigned int GetTeamMilitaryScore(int playerIndex)
{
    stl::vector<PlayerState*> players;
    PlayerState* player = playerIndex < kPlayerCount ? &g_game->players[playerIndex] : nullptr;
    CollectPlayerAndActiveAllies(player, &players);

    unsigned int total = 0;
    for (unsigned int index = 0; index < players.size(); ++index)
    {
        PlayerGameStatistics* statistics = g_game->gameStatistics.GetPlayerStatistics(players[index]->playerIndex);
        total += CalculateMilitaryRatio(*statistics);
    }
    return players.empty() ? 0 : total / static_cast<unsigned int>(players.size());
}

unsigned int GetTeamPowerScore(int playerIndex)
{
    stl::vector<PlayerState*> players;
    PlayerState* player = playerIndex < kPlayerCount ? &g_game->players[playerIndex] : nullptr;
    CollectPlayerAndActiveAllies(player, &players);

    unsigned int total = 0;
    for (unsigned int index = 0; index < players.size(); ++index)
    {
        PlayerGameStatistics* statistics = g_game->gameStatistics.GetPlayerStatistics(players[index]->playerIndex);
        const int ownerIndex = static_cast<int>(statistics->playerId);
        PlayerState* owner = ownerIndex < kPlayerCount ? &g_game->players[ownerIndex] : nullptr;
        unsigned int score;
        if (owner->status == kActivePlayerState)
        {
            const unsigned int ownerMask = 1u << (static_cast<unsigned int>(ownerIndex) & kPlayerMaskShiftMask);
            PlayerScoreTotals totals = {ownerMask, 0, 0, 0, 0, 0, ownerMask};
            totals.AccumulateWorld();
            score = totals.settlementPoints
                + (totals.secondaryResources / 2 + totals.worldUnitValue
                    + totals.settlementUnitValue + totals.primaryResources) / kResourcesPerPowerPoint;
            statistics->powerScore = static_cast<int>(score);
        }
        else
        {
            score = static_cast<unsigned int>(statistics->powerScore);
        }
        total += score;
    }
    return players.empty() ? 0 : total / static_cast<unsigned int>(players.size());
}

unsigned int GetTeamAchievementsScore(int playerIndex)
{
    stl::vector<PlayerState*> players;
    PlayerState* player = playerIndex < kPlayerCount ? &g_game->players[playerIndex] : nullptr;
    CollectPlayerAndActiveAllies(player, &players);

    unsigned int total = 0;
    for (unsigned int index = 0; index < players.size(); ++index)
    {
        PlayerGameStatistics* statistics = g_game->gameStatistics.GetPlayerStatistics(players[index]->playerIndex);
        total += static_cast<unsigned int>(statistics->goldUsed) / kGoldPerAchievementPoint;
    }
    return players.empty() ? 0 : total / static_cast<unsigned int>(players.size());
}

unsigned int GetTeamOverallScore(int playerIndex)
{
    stl::vector<PlayerState*> players;
    PlayerState* player = playerIndex < kPlayerCount ? &g_game->players[playerIndex] : nullptr;
    CollectPlayerAndActiveAllies(player, &players);

    unsigned int total = 0;
    for (unsigned int index = 0; index < players.size(); ++index)
    {
        PlayerGameStatistics* statistics = g_game->gameStatistics.GetPlayerStatistics(players[index]->playerIndex);
        const unsigned int achievements = static_cast<unsigned int>(statistics->goldUsed) / kGoldPerAchievementPoint;
        const unsigned int score = statistics->GetOverallScore();
        const int militaryScore = static_cast<int>(score * CalculateMilitaryRatio(*statistics));
        total += static_cast<unsigned int>(militaryScore / static_cast<int>(kScorePercent)) + achievements;
    }
    return players.empty() ? 0 : total / static_cast<unsigned int>(players.size());
}
