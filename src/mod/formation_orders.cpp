// Directed move orders. A right click on the ground still sends the selection there as before; holding the button and dragging
// away from that point chooses the way the army faces when it arrives. While the button is down the map shows where every soldier
// will stand, an arrow for the front, and in red the places that are blocked. Letting go sends the order shown.
//
// How an order travels (the game is deterministic, and every player's machine and every replay must agree):
//   1. The interface sends the game's own default command (CVXCmdDefault). The facing rides behind it: both places that make
//      default commands, the interface (IssueDefaultCommandAt) and the command factory that rebuilds them from the network,
//      saved games and replays (AllocateFlaggedRecord), now allocate room for an OrderFacing after the game's fields.
//   2. CVXCmdDefault::Serialize writes the facing behind a spare bit of the command's modifier byte, so commands without one,
//      and replays recorded before this change, read exactly as they did.
//   3. CVXCmdDefault::Execute, as it hands the selection on, lays the whole selection out around the clicked point, turned to the facing (planFormation), and
//      the destination the game gives each object (AdjustCommandDestination, called back from ExecuteObjectListCommand) becomes
//      its place in that layout. Each object remembers the facing it is to arrive with.
//   4. A hero's army walks as the game's formation does, sample by sample along the path. Its last sample is turned to the
//      remembered facing instead of the last step's direction; the game then turns every soldier to it on arrival. A unit that
//      walks alone is turned once it has stopped at its place.
// The preview runs the same layout (planFormation) and the game's own slot placement (TransformFormationSlots) on copies of the
// formations' slots: it reads the simulation and never changes it.
#include "formation_orders.h"
#include "painter.h"

#include "base/Geometry.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "game/CommandPump.h"
#include "game/CommandRegistry.h"
#include "game/Formation.h"
#include "game/Hero.h"
#include "game/ObjectSelection.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjects.h"
#include "game/Transportation.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "graphics/MemoryDC.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/MapObject.h"
#include "world/TerrainView.h"
#include "world/Visible.h"
#include "world/World.h"


namespace
{
// ---- plain values (the simulation's own Point32 has constructors, which globals here must not need)

using painting::Colour;
using painting::lengthOf;
using painting::Painter;
using painting::Vector;

struct Area
{
    int left, top, right, bottom;
};

Vector vectorOf(const Point32& point)
{
    Vector result = {point.x, point.y};
    return result;
}

Point32 pointOf(Vector vector)
{
    return Point32(vector.x, vector.y);
}

int roundToInt(double value)
{
    return static_cast<int>(value < 0 ? value - 0.5 : value + 0.5);
}

// ---- settings, from Display.ini beside the game

const int DefaultAimThresholdPixels = 24;       // how far the pointer must move with the button held before it aims
int g_aimThresholdPixels = DefaultAimThresholdPixels;
bool g_settingsRead;

void readSettings()
{
    if (g_settingsRead)
        return;
    g_settingsRead = true;
    typedef unsigned int(__stdcall * ReadInteger)(const char* section, const char* key, int fallback, const char* file);
    ReadInteger readInteger = reinterpret_cast<ReadInteger>(GetProcAddress(LoadLibraryA("kernel32.dll"), "GetPrivateProfileIntA"));
    if (!readInteger)
        return;
    char file[300];
    DWORD length = GetModuleFileNameA(nullptr, file, 260);
    while (length && file[length - 1] != '\\')
        --length;
    const char name[] = "Display.ini";
    for (unsigned int i = 0; i < sizeof name; ++i)
        file[length + i] = name[i];
    int threshold = static_cast<int>(readInteger("Orders", "AimThreshold", DefaultAimThresholdPixels, file));
    g_aimThresholdPixels = threshold < 1 ? 1 : threshold;
}

// ---- the facing behind a default command

const unsigned int GameDefaultCommandSize = 0x18;          // what the game itself allocates for a CVXCmdDefault
static_assert(sizeof(CVXCmdDefault) == GameDefaultCommandSize, "the command's own fields must keep the game's layout");

const unsigned int OrderFacingTag = 0x45434146;            // "FACE": the command was made with room for a facing
const int FacingLength = 4096;                             // facings are kept as vectors of about this length

struct OrderFacing
{
    unsigned int tag;
    short x;
    short y;                                               // (0, 0): the order has no facing of its own
};

OrderFacing* facingOf(CVXCmdDefault* command)
{
    OrderFacing* facing = reinterpret_cast<OrderFacing*>(reinterpret_cast<char*>(command) + sizeof(CVXCmdDefault));
    return facing->tag == OrderFacingTag ? facing : nullptr;
}

Vector normalizedFacing(int x, int y)
{
    Vector facing = {0, 0};
    double length = lengthOf(x, y);
    if (length > 0) {
        facing.x = roundToInt(x * FacingLength / length);
        facing.y = roundToInt(y * FacingLength / length);
    }
    return facing;
}

// The facing the interface gives the next default command it makes; zero outside a directed order.
Vector g_facingOfNextCommand;

void* allocateDefaultCommand(unsigned int size, Vector facing)
{
    char* storage = static_cast<char*>(operator new(size + sizeof(OrderFacing)));
    if (!storage)
        return nullptr;
    OrderFacing* trailer = reinterpret_cast<OrderFacing*>(storage + size);
    trailer->tag = OrderFacingTag;
    trailer->x = static_cast<short>(facing.x);
    trailer->y = static_cast<short>(facing.y);
    return storage;
}

// ---- the layout of a directed order, shared by the simulation and the preview

const int MaximumPlannedObjects = 256;
const int LoneUnitRadius = 24;                  // the room a unit outside an army is given
const int SeparationRounds = 8;
const int MinimumTravelForReference = 32;       // a selection standing on its target keeps its layout unturned

struct PlannedObject
{
    unsigned short handle;
    int radius;
    bool army;                                  // a hero with its army, which marches as one formation
    double left, right, ahead, behind;          // how far its soldiers will stand from its center: across the front, along it
    Vector destination;
};

struct FormationPlan
{
    int count;
    Vector facing;
    double cosine, sine;                        // the turn from the selection's arrangement to the facing
    PlannedObject objects[MaximumPlannedObjects];
};

CVXScriptObj* scriptObjectOf(unsigned short handle)
{
    return static_cast<CVXScriptObj*>(ResolveHandle(handle));
}

CVXHero* heroOf(CVXScriptObj* object)
{
    if (!object)
        return nullptr;
    CObject* base = object;
    return static_cast<CVXHero*>(base->CastTo(g_heroClassName));
}

CVXUnit* unitOf(CVXScriptObj* object)
{
    if (!object)
        return nullptr;
    CObject* base = object;
    return static_cast<CVXUnit*>(base->CastTo(g_unitClassName));
}

const unsigned short NoHolder = 0xffff;         // a unit's holderId when it is not inside a building, ship or the like

bool isInsideHolder(CVXScriptObj* object)
{
    CVXUnit* unit = unitOf(object);
    return unit && unit->holderId != NoHolder;
}

const int MaximumSlotsPerFormation = 256;
void copyFormationSlots(CVXFormObj* formation, FormationEntry* copies, int capacity, stl::list<FormationEntry*>& slots);

// How far the soldiers of `formation` will stand from its center once it has arrived. A slot's x lies across the front, to the
// right, and its y behind (TransformFormationSlots). False: it has no soldiers.
bool measureFormation(CVXFormObj* formation, PlannedObject& planned)
{
    FormationEntry copies[MaximumSlotsPerFormation];
    stl::list<FormationEntry*> slots;
    copyFormationSlots(formation, copies, MaximumSlotsPerFormation, slots);
    if (slots.empty())
        return false;
    planned.left = planned.right = planned.ahead = planned.behind = 0;
    for (FormationEntry* slot : slots) {
        planned.left = slot->x < planned.left ? slot->x : planned.left;
        planned.right = slot->x > planned.right ? slot->x : planned.right;
        planned.ahead = -slot->y > planned.ahead ? -slot->y : planned.ahead;
        planned.behind = -slot->y < planned.behind ? -slot->y : planned.behind;
    }
    planned.left -= LoneUnitRadius, planned.right += LoneUnitRadius;        // room for the soldiers on the edges themselves
    planned.ahead += LoneUnitRadius, planned.behind -= LoneUnitRadius;
    return true;
}

int roomOf(CVXScriptObj* object)
{
    CVXHero* hero = heroOf(object);
    if (hero && hero->formObject)
        return hero->formObject->GetRadius();
    return LoneUnitRadius;
}

// Keeps a destination on the part of the map that can be seen, as the game's own AdjustCommandDestination does.
void clampToMap(Vector& point)
{
    Rect32 bounds;
    const Rect32& projected = g_mapView->projectedMapBounds;
    Rect32* terrain = g_mapView->UnprojectTerrainBounds(&bounds, projected.left, projected.top, projected.right, projected.bottom);
    point.x = point.x < terrain->left ? terrain->left : point.x > terrain->right ? terrain->right : point.x;
    point.y = point.y < terrain->top ? terrain->top : point.y > terrain->bottom ? terrain->bottom : point.y;
}

// Units on their own keep the arrangement they had, turned to the facing; those that would stand too close are pushed apart along
// the line between them.
void pushApart(FormationPlan& plan, double* x, double* y)
{
    const Vector facing = plan.facing;
    double acrossX = -facing.y / static_cast<double>(FacingLength), acrossY = facing.x / static_cast<double>(FacingLength);
    for (int round = 0; round < SeparationRounds; ++round) {
        bool moved = false;
        for (int i = 0; i < plan.count; ++i)
            for (int j = i + 1; j < plan.count; ++j) {
                double dx = x[j] - x[i], dy = y[j] - y[i], distance = lengthOf(dx, dy);
                double needed = plan.objects[i].radius + plan.objects[j].radius;
                if (distance >= needed)
                    continue;
                if (distance < 1) {                              // on top of each other: side by side along the front
                    dx = acrossX;
                    dy = acrossY;
                    distance = 1;
                } else {
                    dx /= distance;
                    dy /= distance;
                }
                double push = (needed - distance) / 2;
                x[i] -= dx * push;
                y[i] -= dy * push;
                x[j] += dx * push;
                y[j] += dy * push;
                moved = true;
            }
        if (!moved)
            break;
    }

}

// One army, or the units on their own, as a block of the line.
struct Block
{
    double across;                              // where it stood across the front before, to keep the order of the line
    double halfWidth, halfDepth;
    double sideways, forwards;                  // from the block's middle to the army's center
    int army;                                   // the army's index in the plan; NoArmy for the block of units on their own
    unsigned short firstHandle;                 // keeps the order the same on every machine when two stood level
};

const int NoArmy = -1;
const double BlockGap = 24;                     // between the blocks of the line

// Sorts `count` items by `before`, keeping the order of equals: the line must come out the same on every machine.
template <class Item, class Before>
void sortStable(Item* items, int count, Before before)
{
    for (int i = 1; i < count; ++i) {
        Item item = items[i];
        int at = i;
        for (; at > 0 && before(item, items[at - 1]); --at)
            items[at] = items[at - 1];
        items[at] = item;
    }
}

struct Loose
{
    int index;
    double across, ahead;
};

// Armies side by side across the front, their front ranks level with the pivot's: from left to right in the order they stood,
// as seen once turned to the facing, so their paths do not cross. The units on their own form one more block, in rows.
void standAbreast(FormationPlan& plan, Vector pivot, double* x, double* y)
{
    const double forwardX = plan.facing.x / static_cast<double>(FacingLength), forwardY = plan.facing.y / static_cast<double>(FacingLength);
    const double acrossX = -forwardY, acrossY = forwardX;
    const double spacing = 2.0 * LoneUnitRadius;

    Block blocks[MaximumPlannedObjects];
    Loose loose[MaximumPlannedObjects];
    int blockCount = 0, looseCount = 0;
    double looseAcross = 0;
    unsigned short looseFirst = 0xffff;
    for (int i = 0; i < plan.count; ++i) {
        const double across = (x[i] - pivot.x) * acrossX + (y[i] - pivot.y) * acrossY;
        const PlannedObject& planned = plan.objects[i];
        if (planned.army) {
            blocks[blockCount++] = {across, (planned.right - planned.left) / 2, (planned.ahead - planned.behind) / 2,
                                    -(planned.left + planned.right) / 2, -(planned.ahead + planned.behind) / 2, i, planned.handle};
        } else {
            loose[looseCount++] = {i, across, (x[i] - pivot.x) * forwardX + (y[i] - pivot.y) * forwardY};
            looseAcross += across;
            if (plan.objects[i].handle < looseFirst)
                looseFirst = plan.objects[i].handle;
        }
    }
    int columns = 0, rows = 0;
    if (looseCount) {
        columns = 1;
        while (columns * columns < looseCount)
            ++columns;
        rows = (looseCount + columns - 1) / columns;
        blocks[blockCount++] = {looseAcross / looseCount, columns * spacing / 2, rows * spacing / 2, 0, 0, NoArmy, looseFirst};
    }
    sortStable(blocks, blockCount, [](const Block& a, const Block& b) {
        return a.across < b.across || (a.across == b.across && a.firstHandle < b.firstHandle);
    });

    double width = BlockGap * (blockCount - 1), deepest = 0;
    for (int b = 0; b < blockCount; ++b) {
        width += 2 * blocks[b].halfWidth;
        if (blocks[b].halfDepth > deepest)
            deepest = blocks[b].halfDepth;
    }
    double left = -width / 2;
    for (int b = 0; b < blockCount; ++b) {
        const Block& block = blocks[b];
        const double side = left + block.halfWidth, ahead = deepest - block.halfDepth;   // the fronts level with the deepest's
        const double centerX = pivot.x + acrossX * side + forwardX * ahead, centerY = pivot.y + acrossY * side + forwardY * ahead;
        left += 2 * block.halfWidth + BlockGap;
        if (block.army != NoArmy) {
            x[block.army] = centerX + acrossX * block.sideways + forwardX * block.forwards;
            y[block.army] = centerY + acrossY * block.sideways + forwardY * block.forwards;
            continue;
        }
        // Front rank first, each rank from left to right; a last rank that is not full stands in the middle.
        sortStable(loose, looseCount, [](const Loose& a, const Loose& b) { return a.ahead > b.ahead; });
        for (int first = 0; first < looseCount; first += columns) {
            const int inRank = looseCount - first < columns ? looseCount - first : columns;
            sortStable(loose + first, inRank, [](const Loose& a, const Loose& b) { return a.across < b.across; });
            const int rank = first / columns;
            for (int k = 0; k < inRank; ++k) {
                const double sideways = -block.halfWidth + spacing * (k + 0.5 + (columns - inRank) / 2.0);
                const double forwards = block.halfDepth - spacing * (rank + 0.5);
                x[loose[first + k].index] = centerX + acrossX * sideways + forwardX * forwards;
                y[loose[first + k].index] = centerY + acrossY * sideways + forwardY * forwards;
            }
        }
    }
}

// Lays the objects out around `pivot`, facing `facing`. Their present arrangement is taken, seen as if they had marched straight
// to the pivot, and turned about it to the facing. Armies then stand side by side across the front (standAbreast); units on
// their own alone keep that arrangement, pushed apart where too close (pushApart).
void planFormation(const unsigned short* handles, int count, Vector pivot, Vector facing, FormationPlan& plan)
{
    plan.count = 0;
    plan.facing = facing;
    plan.cosine = 1;
    plan.sine = 0;
    double centerX = 0, centerY = 0;
    Vector start[MaximumPlannedObjects];
    for (int i = 0; i < count && plan.count < MaximumPlannedObjects; ++i) {
        CVXScriptObj* object = scriptObjectOf(handles[i]);
        if (!object)
            continue;
        PlannedObject& planned = plan.objects[plan.count];
        planned.handle = handles[i];
        planned.radius = roomOf(object);
        CVXHero* hero = heroOf(object);
        planned.army = hero && hero->formObject && measureFormation(hero->formObject, planned);
        start[plan.count] = vectorOf(object->position);
        centerX += start[plan.count].x;
        centerY += start[plan.count].y;
        ++plan.count;
    }
    if (!plan.count)
        return;
    centerX /= plan.count;
    centerY /= plan.count;

    double travelX = pivot.x - centerX, travelY = pivot.y - centerY;
    if (lengthOf(travelX, travelY) < MinimumTravelForReference) {
        travelX = facing.x;
        travelY = facing.y;
    }
    double turn = atan2(static_cast<double>(facing.y), static_cast<double>(facing.x)) - atan2(travelY, travelX);
    double cosine = cos(turn), sine = sin(turn);
    plan.cosine = cosine;
    plan.sine = sine;

    double x[MaximumPlannedObjects], y[MaximumPlannedObjects];
    for (int i = 0; i < plan.count; ++i) {
        double offsetX = start[i].x - centerX, offsetY = start[i].y - centerY;
        x[i] = pivot.x + offsetX * cosine - offsetY * sine;
        y[i] = pivot.y + offsetX * sine + offsetY * cosine;
    }

    bool anyArmy = false;
    for (int i = 0; i < plan.count; ++i)
        anyArmy = anyArmy || plan.objects[i].army;
    if (anyArmy)
        standAbreast(plan, pivot, x, y);
    else
        pushApart(plan, x, y);

    for (int i = 0; i < plan.count; ++i) {
        plan.objects[i].destination.x = roundToInt(x[i]);
        plan.objects[i].destination.y = roundToInt(y[i]);
        clampToMap(plan.objects[i].destination);
    }
}

const PlannedObject* findPlanned(const FormationPlan& plan, unsigned short handle)
{
    for (int i = 0; i < plan.count; ++i)
        if (plan.objects[i].handle == handle)
            return &plan.objects[i];
    return nullptr;
}

// ---- what each object is to face when it arrives (simulation state: changed only while commands execute and ticks pass)

const int MaximumArrivals = 512;
const int ArrivalLifetimeTicks = 2000;          // command ticks (150 ms): a unit that never gets there stops waiting
const int MostTurningTicks = 40;                // 6 seconds for an arrived army's soldiers to finish what they are doing
const int AnimationStateCount = 28;             // CVXMapObj::Anim below this: an animation is playing; from it: a still frame
const int LoneUnitArrivalDistance = 48;
const char MoveScript[] = "move";               // the script a unit walks a move order with; once it ends, the unit is there

struct Arrival
{
    unsigned short handle;
    Vector destination;
    Vector facing;                              // (0, 0): an order queued without a facing, kept so that queued orders stay in step
    int issuedTick;
    bool formationTurned;                       // a hero's: its formation's last sample has been turned to the facing
    int turningTicks;                           // ticks since it stopped there, waiting for its soldiers to stand still
};

Arrival g_arrivals[MaximumArrivals];
int g_arrivalCount;
int g_tick;
const void* g_arrivalsGame;                     // the game the arrivals belong to; a new game starts without any
unsigned int g_arrivalsGameTime;                // that game's simulation time when they were last looked at

// The records belong to one run of one game. Another game, or the same one loaded again or played back as a replay
// (its simulation time starts over), begins without any, so that every run of the same commands turns the same units
// at the same moments: facing is simulation state that scripts read.
void forgetArrivalsOfOtherGames()
{
    const unsigned int gameTime = g_game ? g_game->gameTime.gameTime : 0;
    if (g_arrivalsGame != g_game || gameTime < g_arrivalsGameTime) {
        g_arrivalCount = 0;
        g_tick = 0;
        g_arrivalsGame = g_game;
    }
    g_arrivalsGameTime = gameTime;
}

void removeArrival(int index)
{
    for (int i = index + 1; i < g_arrivalCount; ++i)
        g_arrivals[i - 1] = g_arrivals[i];
    --g_arrivalCount;
}

void forgetArrivals(unsigned short handle)
{
    for (int i = g_arrivalCount - 1; i >= 0; --i)
        if (g_arrivals[i].handle == handle)
            removeArrival(i);
}

void rememberArrival(unsigned short handle, Vector destination, Vector facing)
{
    forgetArrivalsOfOtherGames();
    if (g_arrivalCount == MaximumArrivals)
        removeArrival(0);
    Arrival& arrival = g_arrivals[g_arrivalCount++];
    arrival.handle = handle;
    arrival.destination = destination;
    arrival.facing = facing;
    arrival.issuedTick = g_tick;
    arrival.formationTurned = false;
    arrival.turningTicks = 0;
}

// The facing for the oldest order of the hero `handle` still on its way, if that order went to within `tolerance` of
// `position`, the formation's last sample. True: there was one; it stays, marked, until the hero has stopped there.
bool turnFormationArrival(unsigned short handle, Vector position, int tolerance, Vector& facing)
{
    forgetArrivalsOfOtherGames();
    for (int i = 0; i < g_arrivalCount; ++i) {
        Arrival& arrival = g_arrivals[i];
        if (arrival.handle != handle || arrival.formationTurned)
            continue;
        if (lengthOf(arrival.destination.x - position.x, arrival.destination.y - position.y) > tolerance)
            return false;
        facing = arrival.facing;
        if (!facing.x && !facing.y) {
            removeArrival(i);                   // an order without a facing: nothing to turn
            return true;
        }
        arrival.destination = position;         // where the hero will stand
        arrival.formationTurned = true;
        return true;
    }
    return false;
}

// The order CVXCmdDefault::Execute is carrying out, for AdjustCommandDestination to read.
struct ExecutingOrder
{
    bool active;
    bool replacesQueue;                         // not queued with Shift: the order replaces what the objects were doing
    bool directed;
    FormationPlan plan;
};
ExecutingOrder g_order;

void beginOrder(ScriptObjectList& selection, const Point32& pivot, const OrderFacing* facing, bool replacesQueue)
{
    forgetArrivalsOfOtherGames();
    unsigned short handles[MaximumPlannedObjects];
    int count = 0;
    for (auto id = selection.objectIds.begin(); id != selection.objectIds.end() && count < MaximumPlannedObjects; ++id)
        handles[count++] = *id;
    if (replacesQueue)
        for (int i = 0; i < count; ++i)
            forgetArrivals(handles[i]);
    g_order.active = true;
    g_order.replacesQueue = replacesQueue;
    g_order.directed = facing && (facing->x || facing->y);
    g_order.plan.count = 0;
    if (g_order.directed) {
        Vector direction = {facing->x, facing->y};
        planFormation(handles, count, vectorOf(pivot), direction, g_order.plan);
    }
}

void endOrder()
{
    g_order.active = false;
}

// ---- the preview, drawn over the map while the button is held (interface state only)

enum MarkerKind
{
    SoldierMarker,
    LeaderMarker,
    BlockedMarker,
    BlockedLeaderMarker
};

struct Marker
{
    int x;
    int y;                                      // on the projected map, as the map view draws
    MarkerKind kind;
};

const int MaximumMarkers = 4096;
const int PreviewMargin = 16;                   // pixels around everything drawn, so that the redraw covers it

// The arrow, flat on the ground (world units), just in front of the front rank: a swallowtail, a shaft widening to a broad head.
const int ArrowLength = 240;
const int ArrowGap = 28;                        // between the front rank and the arrow's tail
const int ArrowTailHalfWidth = 10;
const int ArrowTailNotch = 14;
const int ArrowNeckHalfWidth = 18;
const int ArrowHeadHalfWidth = 46;
const int ArrowHeadLength = 72;
const int ShadowOffsetX = 3, ShadowOffsetY = 4;    // pixels: the light comes from the upper left, as the game's shadows

// Colours, and how much of them is laid over the ground (out of 256).
const Colour Gold = {240, 200, 96};
const Colour PaleGold = {255, 236, 170};
const Colour Bronze = {58, 38, 14};
const Colour Crimson = {214, 44, 32};
const Colour Shade = {12, 9, 4};
const int ArrowTailOpacity = 70, ArrowTipOpacity = 215, ArrowRimOpacity = 210, ArrowShadowOpacity = 80;
const int FootprintOpacity = 150, FootprintRimOpacity = 190, BlockedOpacity = 190;
const int LeaderRingOpacity = 235;

// The map view tilts the ground: rows are drawn at 181/256 of their height, lifted by the terrain's height there.
const int ProjectionScale = 181;
const int ProjectionShift = 8;

const int ArrowCorners = 8;

struct Preview
{
    bool shown;
    int markerCount;
    Marker markers[MaximumMarkers];
    Vector arrow[ArrowCorners];                 // its outline, projected
    Vector arrowTail, arrowTip;                 // projected: the opacity grows from the one to the other
    Area bounds;
};
Preview g_preview;
FormationPlan g_previewPlan;

Vector projected(Vector world)
{
    Point32 point(world.x, world.y);
    Vector result = {world.x, ((world.y * ProjectionScale) >> ProjectionShift) - static_cast<int>(g_world->SampleHeight(&point))};
    return result;
}

bool isPassable(Vector world)
{
    const Rect32& bounds = g_world->bounds;
    if (world.x < bounds.left || world.x > bounds.right || world.y < bounds.top || world.y > bounds.bottom)
        return false;
    const unsigned int CellShift = 4, WordShift = 9, BitMask = 31;        // 16-unit cells, 32 to a word, as IsMapPositionPassable
    const SpatialBitGrid& grid = g_world->coverageGrid;
    unsigned int x = static_cast<unsigned int>(world.x), y = static_cast<unsigned int>(world.y);
    unsigned int word = grid.words[(y >> CellShift) * grid.wordsPerRow + (x >> WordShift)];
    return ((word >> ((x >> CellShift) & BitMask)) & 1) == 0;
}

void addMarker(Vector world, bool leader)
{
    if (g_preview.markerCount == MaximumMarkers)
        return;
    Marker& marker = g_preview.markers[g_preview.markerCount++];
    Vector at = projected(world);
    marker.x = at.x;
    marker.y = at.y;
    bool passable = isPassable(world);
    marker.kind = leader ? (passable ? LeaderMarker : BlockedLeaderMarker) : (passable ? SoldierMarker : BlockedMarker);
}

// The state of something the preview must leave as it found, byte for byte.
template <class T>
class SavedBytes
{
public:
    explicit SavedBytes(T& original) : original(original)
    {
        const unsigned char* from = reinterpret_cast<const unsigned char*>(&original);
        for (unsigned int i = 0; i < sizeof(T); ++i)
            bytes[i] = from[i];
    }
    void restore()
    {
        unsigned char* to = reinterpret_cast<unsigned char*>(&original);
        for (unsigned int i = 0; i < sizeof(T); ++i)
            to[i] = bytes[i];
    }

private:
    T& original;
    unsigned char bytes[sizeof(T)];
};

const int FormationGroupCount = 4;             // perimeter, center and the two flanks, as CVXFormObj::RebuildLayout keeps them

// The slots `formation` will march in, as copies in `copies`, listed in `slots` (local coordinates). A formation that has
// gained or lost soldiers, or that has not marched yet, is laid out again by the game as it sets off (CVXFormObj::
// RebuildLayout); that is done here by the game's own layout functions on the copies. They draw on the simulation's random
// numbers for the soldiers' small irregularities (the formation's shape_chaos), so the generator and the layout's running
// maximum are put back afterwards: the simulation does not notice. Only those irregularities can differ from the real march.
void copyFormationSlots(CVXFormObj* formation, FormationEntry* copies, int capacity, stl::list<FormationEntry*>& slots)
{
    bool rebuilds = formation->rebuildPending || !formation->pendingUnits.empty();
    int count = 0;
    for (FormationEntry* entry : formation->unitEntries) {
        if (count == capacity)
            break;
        if (!entry->GetAssignedUnit())
            continue;
        copies[count] = *entry;
        if (rebuilds)                           // laid out again by the soldier's class, as CVXFormObj::ExtractUnits leaves it
            copies[count].unitType = reinterpret_cast<ScriptClassDefinition*>(entry->GetAssignedUnit()->definition);
        ++count;
    }
    if (rebuilds)
        for (CVXUnit* unit : formation->pendingUnits) {
            if (count == capacity)
                break;
            copies[count].unitType = unit->GetSelectionClass();
            copies[count].formation = formation;
            ++count;
        }
    if (!rebuilds) {
        for (int i = 0; i < count; ++i)
            slots.push_back(&copies[i]);
        return;
    }
    stl::list<FormationEntry*> remaining;
    for (int i = 0; i < count; ++i)
        remaining.push_back(&copies[i]);
    stl::list<FormationEntry*> groups[FormationGroupCount];
    SavedBytes<ParkMillerRandomGenerator> random(g_game->randomGenerators[0]);
    const int farthest = g_formationMaxDistanceSquared;
    DistributeFormationEntries(groups, &remaining, formation->formationDefinition);
    g_formationMaxDistanceSquared = 0;
    ArrangeFormationGroups(groups, formation->formationDefinition, formation->owner->definition->stepLength,
        formation->shape_dist, formation->shape_chaos);
    random.restore();
    g_formationMaxDistanceSquared = farthest;
    for (int group = 0; group < FormationGroupCount; ++group)
        slots.insert(slots.begin(), groups[group].begin(), groups[group].end());
}

// Where the soldiers of `hero`'s army will stand around `center`, by the game's own slot placement (TransformFormationSlots).
void addFormationMarkers(CVXHero* hero, Vector center, Vector facing)
{
    CVXFormObj* formation = hero->formObject;
    if (!formation)
        return;
    FormationEntry copies[MaximumSlotsPerFormation];
    stl::list<FormationEntry*> slots;
    copyFormationSlots(formation, copies, MaximumSlotsPerFormation, slots);
    TransformFormationSlots(&slots, center.x, center.y, facing.x, facing.y);
    for (FormationEntry* slot : slots) {
        Vector at = {slot->worldX, slot->worldY};
        addMarker(at, false);
    }
}

void include(Area& bounds, int x, int y)
{
    if (x - PreviewMargin < bounds.left) bounds.left = x - PreviewMargin;
    if (y - PreviewMargin < bounds.top) bounds.top = y - PreviewMargin;
    if (x + PreviewMargin > bounds.right) bounds.right = x + PreviewMargin;
    if (y + PreviewMargin > bounds.bottom) bounds.bottom = y + PreviewMargin;
}

void invalidatePreview()
{
    if (!g_preview.shown || !g_mapView)
        return;
    const Area& area = g_preview.bounds;
    Rect32 bounds(area.left, area.top, area.right, area.bottom);
    g_mapView->InvalidateRectangle(&bounds);
}

void hidePreview()
{
    invalidatePreview();
    g_preview.shown = false;
}

void showPreview(Vector pivot, Vector facing)
{
    invalidatePreview();
    unsigned short handles[MaximumPlannedObjects];
    int count = 0;
    stl::list<unsigned short>& selected = g_userInput->currentSelection.selection.unitHandles;
    for (auto id = selected.begin(); id != selected.end() && count < MaximumPlannedObjects; ++id)
        handles[count++] = *id;
    planFormation(handles, count, pivot, facing, g_previewPlan);

    g_preview.markerCount = 0;
    const double forwardX = facing.x / static_cast<double>(FacingLength), forwardY = facing.y / static_cast<double>(FacingLength);
    double front = 0;                           // how far ahead of the pivot the front rank stands
    for (int i = 0; i < g_previewPlan.count; ++i) {
        const PlannedObject& planned = g_previewPlan.objects[i];
        CVXScriptObj* object = scriptObjectOf(planned.handle);
        CVXHero* hero = heroOf(object);
        if (hero)
            addFormationMarkers(hero, planned.destination, facing);
        addMarker(planned.destination, hero != nullptr);
        const double ahead = (planned.destination.x - pivot.x) * forwardX + (planned.destination.y - pivot.y) * forwardY +
                             (planned.army ? planned.ahead : LoneUnitRadius);
        front = ahead > front ? ahead : front;
    }

    // The arrow's outline, from the left of its tail round its tip to the right of its tail and back to the notch.
    const double tail = front + ArrowGap, neck = tail + ArrowLength - ArrowHeadLength, tip = tail + ArrowLength;
    const double along[ArrowCorners] = {tail, neck, neck, tip, neck, neck, tail, tail + ArrowTailNotch};
    const double across[ArrowCorners] = {-ArrowTailHalfWidth, -ArrowNeckHalfWidth, -ArrowHeadHalfWidth, 0,
                                         ArrowHeadHalfWidth, ArrowNeckHalfWidth, ArrowTailHalfWidth, 0};
    for (int i = 0; i < ArrowCorners; ++i) {
        Vector corner = {pivot.x + roundToInt(forwardX * along[i] - forwardY * across[i]),
                         pivot.y + roundToInt(forwardY * along[i] + forwardX * across[i])};
        g_preview.arrow[i] = projected(corner);
    }
    const Vector tailMiddle = {pivot.x + roundToInt(forwardX * tail), pivot.y + roundToInt(forwardY * tail)};
    g_preview.arrowTail = projected(tailMiddle);
    g_preview.arrowTip = g_preview.arrow[3];

    Area& bounds = g_preview.bounds;
    bounds.left = bounds.right = g_preview.arrowTail.x;
    bounds.top = bounds.bottom = g_preview.arrowTail.y;
    for (int i = 0; i < ArrowCorners; ++i)
        include(bounds, g_preview.arrow[i].x + ShadowOffsetX, g_preview.arrow[i].y + ShadowOffsetY);
    for (int i = 0; i < g_preview.markerCount; ++i)
        include(bounds, g_preview.markers[i].x, g_preview.markers[i].y);
    g_preview.shown = true;
    invalidatePreview();
}

void drawFootprint(Painter& painter, const Marker& marker)
{
    const bool blocked = marker.kind == BlockedMarker || marker.kind == BlockedLeaderMarker;
    if (marker.kind == LeaderMarker || marker.kind == BlockedLeaderMarker) {
        // A hero: a dark-rimmed double ring and a diamond, its standard, in the middle.
        const Colour& colour = blocked ? Crimson : PaleGold;
        painter.ring(marker.x, marker.y, 13, 8, 3.5, Bronze, LeaderRingOpacity / 2);
        painter.ring(marker.x, marker.y, 13, 8, 1.6, colour, LeaderRingOpacity);
        painter.ring(marker.x, marker.y, 8.5, 5, 1.2, colour, LeaderRingOpacity * 3 / 4);
        const Vector diamond[4] = {{marker.x, marker.y - 4}, {marker.x + 3, marker.y}, {marker.x, marker.y + 3}, {marker.x - 3, marker.y}};
        painter.fill(diamond, 4, colour, LeaderRingOpacity);
        return;
    }
    if (blocked) {
        painter.disc(marker.x, marker.y, 5.5, 3.8, Crimson, BlockedOpacity);
        painter.line(Vector{marker.x - 3, marker.y - 2}, Vector{marker.x + 3, marker.y + 2}, 1.3, PaleGold, BlockedOpacity);
        painter.line(Vector{marker.x - 3, marker.y + 2}, Vector{marker.x + 3, marker.y - 2}, 1.3, PaleGold, BlockedOpacity);
        return;
    }
    painter.ring(marker.x, marker.y, 5.5, 3.8, 1.6, Bronze, FootprintRimOpacity);
    painter.disc(marker.x, marker.y, 4.3, 2.8, Gold, FootprintOpacity);
    painter.disc(marker.x - 1, marker.y - 1, 1.8, 1.1, PaleGold, FootprintOpacity);      // a glint, so it reads as raised
}

void drawPreview(CDC* surface, const Rect32& area)
{
    Painter painter(surface, area);
    for (int i = 0; i < g_preview.markerCount; ++i)
        drawFootprint(painter, g_preview.markers[i]);

    painter.fill(g_preview.arrow, ArrowCorners, ShadowOffsetX, ShadowOffsetY, Shade, g_preview.arrowTail, ArrowShadowOpacity / 3,
                 g_preview.arrowTip, ArrowShadowOpacity);
    painter.fill(g_preview.arrow, ArrowCorners, 0, 0, Gold, g_preview.arrowTail, ArrowTailOpacity, g_preview.arrowTip, ArrowTipOpacity);
    painter.outline(g_preview.arrow, ArrowCorners, 1.6, Bronze, ArrowRimOpacity);
    painter.line(g_preview.arrowTail, g_preview.arrowTip, 1.4, PaleGold, ArrowTipOpacity / 2);      // its ridge
}

// ---- the right button over the map

enum MapMessage
{
    MapCaptureLost = 0x3,
    MapPointerMoved = 0x101,
    MapPrimaryPressed = 0x111,
    MapSecondaryPressed = 0x121,
    MapSecondaryReleased = 0x122,
    MapSecondaryRepeated = 0x123
};

const int CommandInputPlayerState = 1;          // the local player still commands (has not left or been replaced)
const unsigned short NoTarget = 0xffff;

struct Aim
{
    bool held;                                  // the right button went down on open ground and is not up yet
    bool aiming;                                // it has moved far enough to choose a facing
    Vector anchor;                              // the clicked point on the map: the order's destination
    int pressX, pressY;                         // where the button went down, in the map window
    Vector facing;
};
Aim g_aim;

CDesktop* desktop()
{
    return static_cast<CDesktop*>(g_uiRootWindow);
}

// A directed order can start here: the player may command the selection, and the press is on open ground, not on something
// a right click would act on (an enemy to attack, a building to enter, a resource to gather): those stay the game's.
bool canBeginDirectedOrder(unsigned int packedPoint)
{
    UserInput* input = g_userInput;
    if (!input || input->inputEnabled || !g_world || !g_mapView || input->zoomMapInputActive || g_editorMode)
        return false;
    if (!g_game->currentPlayer || g_game->currentPlayer->status != CommandInputPlayerState)
        return false;
    if (input->pendingCommand || input->draggingSelection)
        return false;
    if (!input->currentSelection.selectionKind || !input->currentSelection.selection.CanControl())
        return false;
    input->HandleMapInputMessage(MapPointerMoved, packedPoint, 0);  // the game follows the pointer to the pressed point
    CVXMapObj* under = g_mapView->FindObjectNearProjectedPoint(&input->projectedCursorPosition, IsSelectableObject);
    return !(under && CanTargetVisibleObjectAtExploredPoint(under, &input->projectedCursorPosition));
}

void endAim()
{
    g_aim.held = false;
    desktop()->SetMouseCapture(nullptr);
    hidePreview();
}

void updateAim(unsigned int packedPoint)
{
    int x = static_cast<short>(packedPoint & 0xffff), y = static_cast<short>(packedPoint >> 16);
    if (!g_aim.aiming && lengthOf(x - g_aim.pressX, y - g_aim.pressY) < g_aimThresholdPixels)
        return;
    const Point32& pointer = g_userInput->GetMapCursorPosition();
    Vector facing = normalizedFacing(pointer.x - g_aim.anchor.x, pointer.y - g_aim.anchor.y);
    if (!facing.x && !facing.y)
        return;                                 // the pointer is back on the anchor: keep the facing it had
    g_aim.aiming = true;
    g_aim.facing = facing;
    showPreview(g_aim.anchor, facing);
}

void commitAim()
{
    bool aimed = g_aim.aiming;
    Vector facing = g_aim.facing;
    Point32 destination = pointOf(g_aim.anchor);
    endAim();
    unsigned short target = NoTarget;
    if (aimed)
        g_facingOfNextCommand = facing;
    g_userInput->IssueDefaultCommandAt(&destination, &target);
    g_facingOfNextCommand.x = g_facingOfNextCommand.y = 0;
}
}

namespace formationOrders
{
bool handleMapMessage(unsigned int message, unsigned int packedPoint)
{
    if (!g_aim.held) {
        if (message != MapSecondaryPressed)
            return false;
        readSettings();
        if (!canBeginDirectedOrder(packedPoint))
            return false;
        g_aim.held = true;
        g_aim.aiming = false;
        g_aim.anchor = vectorOf(g_userInput->GetMapCursorPosition());
        g_aim.pressX = static_cast<short>(packedPoint & 0xffff);
        g_aim.pressY = static_cast<short>(packedPoint >> 16);
        desktop()->SetMouseCapture(g_mapViewport);    // the release must come back here even off the map
        return true;
    }
    switch (message) {
    case MapPointerMoved:
        g_userInput->HandleMapInputMessage(message, packedPoint, 0);
        updateAim(packedPoint);
        return true;
    case MapSecondaryReleased:
        commitAim();
        return true;
    case MapSecondaryPressed:
    case MapSecondaryRepeated:
        return true;
    case MapPrimaryPressed:                     // the left button cancels the order being aimed
        endAim();
        return true;
    case MapCaptureLost:
        g_aim.held = false;
        hidePreview();
        return false;
    }
    return false;
}
}

// ---- the game's functions this takes the place of

// `new CVXCmdDefault` in AllocateFlaggedRecord, the command factory's maker of default commands (network, saved games,
// replays): with room for a facing, which Serialize then reads.
extern "C" void* __cdecl AllocateFactoryDefaultCommand(unsigned int size)
{
    Vector none = {0, 0};
    return allocateDefaultCommand(size, none);
}

// `new CVXCmdDefault` in UserInput::IssueDefaultCommandAt: with room for the facing of the order being given.
extern "C" void* __cdecl AllocateIssuedDefaultCommand(unsigned int size)
{
    return allocateDefaultCommand(size, g_facingOfNextCommand);
}

namespace
{
// The modifier bit that says a facing follows the command's handle. The game uses the five bits below it.
const unsigned char UserCommandModifier0 = 1, UserCommandModifier1 = 2, UserCommandHasX = 4, UserCommandHasY = 8,
                    UserCommandHasHandle = 16, UserCommandHasFacing = 32;
const int UserCommandPlayerCount = 16;
const unsigned short InvalidUserCommandHandle = 0xffff;
}

void CVXCmdDefault::Serialize(CVXPersistStream* archive)
{
    {
        XmlTagScope baseScope(archive, "CmdBase");
        signed char playerId;
        if (!archive->loading) {
            playerId = static_cast<signed char>(player->playerIndex);
            archive->SerializeSChar(&playerId, "playerid");
        } else {
            archive->SerializeSChar(&playerId, "playerid");
            player = playerId < UserCommandPlayerCount ? &g_game->players[playerId] : nullptr;
        }
    }

    XmlTagScope userScope(archive, "CmdUser");
    unsigned short coordinateX = static_cast<unsigned short>(x.x);
    unsigned short coordinateY = static_cast<unsigned short>(x.y);
    OrderFacing* facing = facingOf(this);
    unsigned short facingX = facing ? static_cast<unsigned short>(facing->x) : 0;
    unsigned short facingY = facing ? static_cast<unsigned short>(facing->y) : 0;
    unsigned char modifiers;
    if (!archive->loading) {
        modifiers = static_cast<unsigned char>((modifier1 << 1) | modifier0);
        if (coordinateX != 0)
            modifiers |= UserCommandHasX;
        if (coordinateY != 0)
            modifiers |= UserCommandHasY;
        if (handle != InvalidUserCommandHandle)
            modifiers |= UserCommandHasHandle;
        if (facingX || facingY)
            modifiers |= UserCommandHasFacing;
        archive->SerializeUChar(&modifiers, "modifiers");
    } else {
        archive->SerializeUChar(&modifiers, "modifiers");
        coordinateX = 0;
        coordinateY = 0;
        facingX = facingY = 0;
        modifier0 = modifiers & UserCommandModifier0;
        modifier1 = (modifiers & UserCommandModifier1) >> 1;
        handle = InvalidUserCommandHandle;
    }

    if (modifiers & UserCommandHasX)
        archive->SerializeUShort(&coordinateX, kCoordinateXText);
    if (modifiers & UserCommandHasY)
        archive->SerializeUShort(&coordinateY, kCoordinateYText);
    if (modifiers & UserCommandHasHandle)
        archive->SerializeUShort(&handle, "handle");
    if (modifiers & UserCommandHasFacing) {
        archive->SerializeUShort(&facingX, "facingx");
        archive->SerializeUShort(&facingY, "facingy");
    }

    x.y = static_cast<short>(coordinateY);
    x.x = static_cast<short>(coordinateX);
    if (archive->loading && facing) {
        facing->x = static_cast<short>(facingX);
        facing->y = static_cast<short>(facingY);
    }
}

// CVXCmdDefault::Execute handing the selection on to ExecuteObjectListDefaultCommand. It passes the command's own `x` as the
// position, so the command, and the facing behind it, are found from there. `replaceQueue` is the command's modifier1.
extern "C" void __cdecl ExecuteDefaultCommandSelection(ScriptObjectList* selection, Point32* position, unsigned short* targetId,
    unsigned int* replaceQueue, unsigned char* scriptFlag, unsigned int depth)
{
    CVXCmdDefault* command = reinterpret_cast<CVXCmdDefault*>(reinterpret_cast<char*>(position) - offsetof(CVXCmdDefault, x));
    beginOrder(*selection, *position, facingOf(command), *replaceQueue != 0);
    ExecuteObjectListDefaultCommand(selection, position, targetId, replaceQueue, scriptFlag, depth);
    endOrder();
}

// ExecuteObjectListCommand spreading a group's destinations: a directed order puts each object at its place in the layout.
extern "C" void __cdecl AdjustGroupMemberDestination(CVXScriptObj* object, Point32* position, int radius)
{
    const PlannedObject* planned = g_order.active && g_order.directed && object && !isInsideHolder(object)
                                       ? findPlanned(g_order.plan, object->Handle)
                                       : nullptr;
    if (!planned) {
        AdjustCommandDestination(object, position, radius);
        if (object && g_order.active && !g_order.replacesQueue) {
            Vector none = {0, 0};
            rememberArrival(object->Handle, vectorOf(*position), none);
        } else if (object && !g_order.active) {
            forgetArrivals(object->Handle);     // a script or the computer moved it: its own orders are gone
        }
        return;
    }
    *position = pointOf(planned->destination);
    rememberArrival(object->Handle, planned->destination, g_order.plan.facing);
}

// CVXFormObj::CreateNextSample placing the formation at its next sample: the last one of a directed order takes its facing.
extern "C" void __fastcall PlaceNextFormationSample(CVXFormObj* formation, int, Point32 position, Point32 direction)
{
    if (!formation->pathActive && formation->owner) {
        Vector facing;
        int tolerance = 2 * formation->GetRadius() + LoneUnitArrivalDistance;
        if (turnFormationArrival(formation->owner->Handle, vectorOf(position), tolerance, facing) && (facing.x || facing.y)) {
            direction = pointOf(facing);
            formation->sampleDirection = direction;     // what the game turns the hero and every soldier to on arrival
        }
    }
    formation->PlaceSample(position, direction);
}

namespace
{
// Turns `unit` to `facing` if it has stopped walking. True: it has.
bool faceWhenStill(CVXUnit* unit, Vector facing)
{
    if (!unit || (unit->direction.x == facing.x && unit->direction.y == facing.y))
        return true;
    // Walking, or in the middle of an animation (a fidget, a blow): CVXMapObj::SetDirection would then ask its picture for
    // animation -1 and read outside the table. The game itself turns units only when they stand.
    if (unit->path || unit->Anim < AnimationStateCount)
        return false;
    unit->SetDirection(facing.x, facing.y);
    return true;
}

// After each command tick, what has stopped at the place of a directed order turns to its facing: a unit on its own, or a
// hero and the soldiers of its army that stand still. The hero's own walk ends facing the way it walked, so it is turned here.
void faceArrivedUnits()
{
    forgetArrivalsOfOtherGames();
    ++g_tick;
    for (int i = g_arrivalCount - 1; i >= 0; --i) {
        const Arrival& arrival = g_arrivals[i];
        CVXScriptObj* object = scriptObjectOf(arrival.handle);
        CVXUnit* unit = unitOf(object);
        if (!unit || g_tick - arrival.issuedTick > ArrivalLifetimeTicks) {
            removeArrival(i);
            continue;
        }
        CVXHero* hero = heroOf(object);
        if (hero && !arrival.formationTurned)
            continue;                           // its formation has not reached its last sample yet
        bool earlier = false;                   // an earlier order of the same unit comes first
        for (int j = 0; j < i && !earlier; ++j)
            earlier = g_arrivals[j].handle == arrival.handle;
        if (earlier || unit->path)
            continue;
        bool atPlace = lengthOf(unit->position.x - arrival.destination.x, unit->position.y - arrival.destination.y) <=
                    LoneUnitArrivalDistance;
        if (!atPlace && unit->method == MoveScript)
            continue;                           // between two legs of its walk: the move is not over

        if (arrival.facing.x || arrival.facing.y) {
            bool turned = faceWhenStill(unit, arrival.facing);
            if (hero && hero->formObject)
                for (FormationEntry* entry : hero->formObject->unitEntries)
                    turned = faceWhenStill(entry->GetAssignedUnit(), arrival.facing) && turned;
            if (!turned && ++g_arrivals[i].turningTicks < MostTurningTicks)
                continue;                       // again at the next tick, once they stand still
        }
        removeArrival(i);
    }
}
}

// The command pump's tick, in adventures (CVXGameAdv::Update), single player (CVXGameSingle::Update) and multiplayer.
extern "C" void __fastcall TickAdventureCommandPump(CVXCmdPump* pump, int)
{
    pump->Tick();
    faceArrivedUnits();
}
extern "C" void __fastcall TickSinglePlayerCommandPump(CVXCmdPump* pump, int)
{
    pump->Tick();
    faceArrivedUnits();
}
extern "C" void __fastcall TickMultiplayerCommandPump(CVXCmdPump* pump, int)
{
    pump->Tick();
    faceArrivedUnits();
}

namespace
{
const unsigned int SelectionOutlineColor = 0xffff;
const unsigned int SelectionOutlinePattern = 0xffff;

Rect16 narrowed(const Rect32& source)
{
    Rect16 result;
    result.left = static_cast<short>(source.left);
    result.top = static_cast<short>(source.top);
    result.right = static_cast<short>(source.right);
    result.bottom = static_cast<short>(source.bottom);
    return result;
}
}

// The map view drawing a part of itself: the game's own drawing, then the preview over everything but the selection box.
void MapView::DrawRegion(void* target, const Rect32* bounds, void* items)
{
    CDC* surface = static_cast<CDC*>(target);
    const auto& nodes = *static_cast<stl::vector<VisibleSortNode*>*>(items);
    Rect16 savedClip;
    surface->GetClipRect(&savedClip);
    Rect16 clip = narrowed(*bounds);
    surface->SetClipRect(&clip);
    g_world->terrainView->Draw(surface);

    const unsigned int regionMask = GetRegionMask(bounds->left, bounds->top, bounds->right, bounds->bottom);
    for (auto position = nodes.begin(); position != nodes.end(); ++position) {
        VisibleSortNode* node = *position;
        CVXVisible* object = node->owner;
        if (object->viewRegionMask & regionMask)
            object->Draw(surface, reinterpret_cast<int>(node));
    }
    if (g_preview.shown && g_preview.bounds.left <= bounds->right && g_preview.bounds.right >= bounds->left &&
        g_preview.bounds.top <= bounds->bottom && g_preview.bounds.bottom >= bounds->top)
        drawPreview(surface, *bounds);
    if (selectionOutline.left <= selectionOutline.right && selectionOutline.top <= selectionOutline.bottom) {
        clip = narrowed(selectionOutline);
        surface->DrawRect(&clip, SelectionOutlineColor, SelectionOutlinePattern);
    }
    surface->SetClipRect(&savedClip);
}
