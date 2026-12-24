#include "game/TownHall.h"

#include "base/TextParsing.h"
#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/ScriptAI.h"
#include "game/ScriptBuildings.h"
#include "game/ScriptClass.h"
#include "game/Settlement.h"
#include "game/Transportation.h"
#include "game/Warehouse.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
enum
{
    InvalidHandle = 0xffff,
    BuildingStateWithoutClassRules = 3,
    SuppliesDiplomacyFlag = 4
};

CVXSettlement* GetWarehouseSettlement(unsigned short warehouseHandle)
{
    CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(warehouseHandle));
    return static_cast<CVXSettlement*>(ResolveHandle(warehouse->settlement_handle));
}

bool PaysTribute(const CVXWarehouse* warehouse)
{
    if (warehouse->supplyTarget.warehouseHandle == InvalidHandle)
    {
        return false;
    }

    CVXSettlement* receiver = GetWarehouseSettlement(warehouse->supplyTarget.warehouseHandle);
    CVXSettlement* payer = static_cast<CVXSettlement*>(ResolveHandle(warehouse->settlement_handle));
    if (receiver->player == payer->player)
    {
        return true;
    }

    payer = static_cast<CVXSettlement*>(ResolveHandle(warehouse->settlement_handle));
    receiver = GetWarehouseSettlement(warehouse->supplyTarget.warehouseHandle);
    return (receiver->player->diplomacyFlags[payer->player->playerIndex] & SuppliesDiplomacyFlag) != 0;
}

enum class TributeCommandRestriction
{
    None,
    TributeAlreadyActive,
    TributeNotActive
};

constexpr int NoTownHallData = -1;
const int kLoadingMode = 1;
const int kNoInn = -1;
}

void* CreateTownHall()
{
    return new CVXTownHall();
}

CVXTownHall::~CVXTownHall()
{
}

const char* CVXTownHall::GetClassName()
{
    return g_townHallClassName;
}

void* CVXTownHall::CastTo(const char* className)
{
    if (className == g_townHallClassName)
    {
        return this;
    }
    return CVXBuilding::CastTo(className);
}

int CVXTownHall::CanExecuteCommand(int command)
{
    if (buildingState == BuildingStateWithoutClassRules)
    {
        return CVXBuilding::CanExecuteCommand(command);
    }

    ScriptClassDefinition* townHallClass = GetSelectionClass();
    if (townHallClass->IsDerivedFromName("BaseVillage") || townHallClass->IsDerivedFromName("BaseShipyard"))
    {
        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
        CVXWarehouse* warehouse = static_cast<CVXWarehouse*>(ResolveHandle(settlement->warehouseId));
        const bool paysTribute = PaysTribute(warehouse);
        if (command == g_commandCatalog->GetCommandIndex("tribute") && paysTribute)
        {
            return false;
        }
        if (command == g_commandCatalog->GetCommandIndex("stoptribute") && !paysTribute)
        {
            return false;
        }
        return CVXBuilding::CanExecuteCommand(command);
    }

    // None of the remaining town hall classes restricts its commands any further.
    if (!townHallClass->IsDerivedFromName("Outpost") && !townHallClass->IsDerivedFromName("Inn") &&
        !townHallClass->IsDerivedFromName("Stonehenge") && !townHallClass->IsDerivedFromName("Oracle"))
    {
        townHallClass->IsDerivedFromName("BaseTownhall");
    }
    return CVXBuilding::CanExecuteCommand(command);
}

CVXMapObj* CVXTownHall::Clone(CVXMapObj** result)
{
    *result = new CVXTownHall(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

void CVXTownHall::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "townhall");
    CVXBuilding::Persist(stream);
    stream->SerializeLong(&innId, "data");
    stream->SerializeUnsignedInt(&busy, "busy");

    if (stream->loading != kLoadingMode || !GetSelectionClass()->IsDerivedFromName("Inn") || innId == kNoInn)
    {
        return;
    }

    stl::string innKey = GetInnKeyById(innId);
    bool valid = !innKey.empty();
    if (valid && GetName())
    {
        const char* ownName = GetName();
        valid = GetInnName(innKey) == ownName;
    }
    if (valid)
    {
        valid = GetInnMapFolder(innKey) == g_game->name;
    }
    if (!valid)
    {
        innId = kNoInn;
    }
}

const char* CVXTownHall::WriteXmlAttributes(void* output)
{
    CFile* stream = static_cast<CFile*>(output);
    char buffer[65536];
    sprintf(buffer, "\r\n");
    const char* error = stream->Write(buffer, strlen(buffer), nullptr);
    if (error)
    {
        return error;
    }
    buffer[0] = '\t';
    error = stream->Write(buffer, 1, nullptr);
    if (error)
    {
        return error;
    }
    sprintf(buffer, "%d", data);
    sprintf(buffer, "%s=\"%s\"", "data", EscapeXmlText(buffer).c_str());
    error = stream->Write(buffer, strlen(buffer), nullptr);
    if (error)
    {
        return error;
    }
    return CVXBuilding::WriteXmlAttributes(output);
}

void CVXTownHall::ReadXmlAttributes(void* attributes)
{
    CVXBuilding::ReadXmlAttributes(attributes);
    data = NoTownHallData;
    XmlElement* element = static_cast<XmlElement*>(attributes);
    for (unsigned int index = 0; index < element->attributeCount; ++index)
    {
        const XmlAttribute& attribute = element->attributes[index];
        if (_stricmp(attribute.name, "data") == 0)
        {
            data = ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(attribute.value).c_str()));
        }
    }
}
