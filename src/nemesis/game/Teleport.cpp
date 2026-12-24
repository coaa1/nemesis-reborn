#include "game/Teleport.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "base/TextParsing.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectPlacementTool.h"
#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"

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

const unsigned short InvalidObjectHandle = 0xffff;
const int PlayerCount = 16;
const unsigned int PendingTeleportDrawingArgumentType = 1;
const unsigned int PendingTeleportDrawingMode = 8;

Logger* GetTeleportLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int InvalidDestinationSet = ~0u;
const unsigned short InvalidTeleportHandle = 0xffff;
}

void* CreateTeleportForLoading()
{
    return new CVXTeleport;
}

const char* CVXTeleport::GetClassName()
{
    return g_teleportClassName;
}

void* CVXTeleport::CastTo(const char* className)
{
    if (className == g_teleportClassName)
    {
        return this;
    }
    return CVXBuilding::CastTo(className);
}

CVXTeleport::CVXTeleport(ScriptClassDefinition* source)
    : CVXBuilding(source), destinationId(InvalidObjectHandle), exitVector(source->teleportExitVector),
      traversedPlayers(0)
{
}

void CVXTeleport::UpdateVisibleObject()
{
    CVXBuilding::UpdateVisibleObject();
    if (!g_editorMode)
    {
        return;
    }
    CObject* currentTool = g_currentEditorTool;
    if (!currentTool)
    {
        return;
    }

    CVXObjPlaceTool* tool =
        static_cast<CVXObjPlaceTool*>(currentTool->CastTo(g_cvxObjPlaceToolClassName));
    if (tool && tool->pendingTeleport == this)
    {
        visibleObject->drawingArguments.Append(PendingTeleportDrawingArgumentType, PendingTeleportDrawingMode);
    }
}

void CVXTeleport::LinkDestination(CVXTeleport* other)
{
    destinationId = other->Handle;
    other->destinationId = Handle;
}

unsigned short* CVXTeleport::GetDestinationHandle(unsigned short* output)
{
    *output = destinationId;
    return output;
}

void CVXTeleport::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Teleport");
    CVXBuilding::Persist(stream);
    stream->SerializeHandle(&destinationId, "destination");
    stream->SerializeInt(&traversedPlayers, "traversed");
    exitVector = definition->teleportExitVector;
}

void CVXTeleport::ReadXmlAttributes(void* attributes)
{
    CVXBuilding::ReadXmlAttributes(attributes);

    const XmlElement* element = static_cast<const XmlElement*>(attributes);
    unsigned int destinationSet = InvalidDestinationSet;
    for (unsigned int index = 0; index < element->attributeCount; ++index)
    {
        const XmlAttribute& attribute = element->attributes[index];
        if (_stricmp(attribute.name, "destination_set") == 0)
        {
            destinationSet = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(attribute.value).c_str()));
        }
    }

    if (destinationSet == InvalidDestinationSet)
    {
        if (GetTeleportLogger()->reportInvalidThread)
        {
            LogFormatted(GetTeleportLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetTeleportLogger(), "Incorrect teleport dest");
        }
        return;
    }

    if (destinationSet >= g_world->settlements.size())
    {
        return;
    }

    CVXSettlement* settlement = g_world->settlements[destinationSet];
    if (!settlement)
    {
        return;
    }

    CHandleObject* destination = static_cast<CHandleObject*>(
        ResolveHandle(settlement->buildings.objectIds.front()));
    if (!destination)
    {
        return;
    }

    CObject* object = destination;
    CVXTeleport* other = static_cast<CVXTeleport*>(object->CastTo(g_teleportClassName));
    if (!other)
    {
        return;
    }

    other->destinationId = Handle;
    destinationId = other->Handle;
}

const char* CVXTeleport::WriteXmlAttributes(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    if (destinationId != InvalidTeleportHandle)
    {
        CHandleObject* destination = static_cast<CHandleObject*>(ResolveHandle(destinationId));
        CObject* object = destination;
        CVXTeleport* teleport = object
            ? static_cast<CVXTeleport*>(object->CastTo(g_teleportClassName))
            : nullptr;

        char buffer[1024];
        sprintf(buffer, "\r\n");
        if (const char* error = file->Write(buffer, strlen(buffer), nullptr))
        {
            return error;
        }

        buffer[0] = '\t';
        if (const char* error = file->Write(buffer, 1, nullptr))
        {
            return error;
        }

        CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(teleport->settlementId));
        sprintf(buffer, "%d", settlement->settlementNumber);
        sprintf(buffer, "%s=\"%s\"", "destination_set", EscapeXmlText(buffer).c_str());
        if (const char* error = file->Write(buffer, strlen(buffer), nullptr))
        {
            return error;
        }
    }

    return CVXBuilding::WriteXmlAttributes(output);
}

Point32* CVXTeleport::GetScriptStatePosition(Point32* output)
{
    *output = exitVector;
    return output;
}

bool CVXTeleport::HasPlayerTraversed(int playerIndex)
{
    const PlayerState* playerState =
        playerIndex < PlayerCount ? &g_game->players[playerIndex] : nullptr;
    const unsigned int visibilityMask = playerState->visibilityMask;
    return (traversedPlayers & visibilityMask) != 0;
}
