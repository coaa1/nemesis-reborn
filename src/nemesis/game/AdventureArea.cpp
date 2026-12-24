#include "game/AdventureArea.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/AdventureGame.h"
#include "game/NamedQuery.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/Unit.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/GameMenu.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/deque.h"
#include "stl/string.h"

namespace
{
const unsigned int kAllObjectFlags = ~0u;
const unsigned int kPlayerFilteredObject = 0x200000;
const unsigned int kObjectWithHolder = 0x400000;
const unsigned int kPlayerMaskBits = 0xffff;
const unsigned int kPlayerCount = 16;
const unsigned short kNoHolder = 0xffff;

bool ContainsAreaPoint(const CVXArea& area, const Point32& point, bool circular)
{
    if (circular)
    {
        const unsigned int deltaX = static_cast<unsigned int>(point.x) - static_cast<unsigned int>(area.circle.center.x);
        const unsigned int deltaY = static_cast<unsigned int>(point.y) - static_cast<unsigned int>(area.circle.center.y);
        return static_cast<int>(deltaX * deltaX + deltaY * deltaY) <= area.circle.radiusSquared;
    }
    const Rect32& bounds = area.rectangle.bounds;
    return point.x >= bounds.left && point.x <= bounds.right
        && point.y >= bounds.top && point.y <= bounds.bottom;
}

void CollectAreaObjects(CVXArea& area, stl::deque<void*>& objects, bool circular)
{
    objects.clear();
    FlaggedSpatialObjectCollector collector = {kAllObjectFlags, &objects};
    if (circular)
    {
        g_world->CollectFlaggedObjectsInCircle(&area.circle, &collector);
    }
    else
    {
        g_world->VisitObjectsInRectangle(&area.rectangle, &collector);
    }
}

struct AreaObjectCandidates
{
    stl::deque<void*>* objects;

    AreaObjectCandidates() : objects(new stl::deque<void*>)
    {
    }

    ~AreaObjectCandidates()
    {
        delete objects;
    }

    AreaObjectCandidates(const AreaObjectCandidates&) = delete;
    AreaObjectCandidates& operator=(const AreaObjectCandidates&) = delete;
};

constexpr unsigned int kMapTransitionThread = 50;
constexpr unsigned int kMapTransitionDelay = 1000;
constexpr unsigned int kEnemySearchThread = 63;
constexpr unsigned int kAnimationThread = 27;
constexpr unsigned int kInvalidThread = 0x12345678;
constexpr int kUnfilteredObjectQuery = -1;

struct AreaObjectQuery
{
    int filter;
    stl::deque<int>* objects;
};

void CollectAreaObjects(CVXArea& area, stl::deque<int>& objects, bool circular)
{
    objects.clear();
    AreaObjectQuery query = {kUnfilteredObjectQuery, &objects};
    if (circular)
    {
        g_world->CollectFlaggedObjectsInCircle(&area.circle, &query);
    }
    else
    {
        g_world->VisitObjectsInRectangle(&area.rectangle, &query);
    }
}

void AssignUnescaped(stl::string& destination, const char* text)
{
    destination = UnescapeXmlText(text).c_str();
}

const unsigned int kXmlAttributeBufferSize = 65536;
const unsigned int kMapTransitionCheckInterval = 1000;

void PersistAdventureAreaShape(CVXArea& area, CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Area");
    area.CVXScriptObj::Persist(stream);
    stream->SerializeUnsignedInt(&area.isCircular, "circular");
    if (area.isCircular)
    {
        area.circle.Persist(stream);
    }
    else
    {
        area.rectangle.Persist(stream);
    }
}
}

void* CreateAdvArea()
{
    return new CVXAdvArea;
}

void CVXAdvArea::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case kMapTransitionThread:
        CheckMapTransition(thread);
        return;
    case kInvalidThread:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case kEnemySearchThread:
        SearchForEnemyUnit(thread);
        return;
    case kAnimationThread:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
        return;
    }
}

unsigned int CVXAdvArea::ContainsObject(CVXMapObj* object, unsigned int player, stl::deque<void*>* candidates)
{
    const unsigned int flags = object->dwFlags;
    if (flags & kPlayerFilteredObject)
    {
        const unsigned int mask = player != 0 && player <= kPlayerCount
            ? g_game->players[player - 1].visibilityMask : kAllObjectFlags;
        if ((flags & mask & kPlayerMaskBits) == 0)
        {
            return false;
        }
    }

    const bool circular = isCircular != 0;
    if (ContainsAreaPoint(*this, object->position, circular))
    {
        return true;
    }
    if (!object || !(flags & kObjectWithHolder)
        || static_cast<CVXUnit*>(object)->holderId == kNoHolder)
    {
        return false;
    }
    if (candidates)
    {
        return ContainsResolvedObjectLookupTarget(candidates, object);
    }

    AreaObjectCandidates nearbyObjects;
    CollectAreaObjects(*this, *nearbyObjects.objects, circular);
    return ContainsResolvedObjectLookupTarget(nearbyObjects.objects, object);
}

ScriptObjectList* CVXAdvArea::FilterObjects(ScriptObjectList* objects, unsigned int player)
{
    ScriptObjectList* filtered = new ScriptObjectList;
    stl::deque<void*> candidates;
    CollectAreaObjects(*this, candidates, isCircular != 0);

    for (auto cursor = objects->objectIds.begin(); cursor != objects->objectIds.end(); ++cursor)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*cursor));
        if (object && ContainsObject(object, player, &candidates))
        {
            filtered->objectIds.push_back(*cursor);
        }
    }
    return filtered;
}

const char* CVXAdvArea::GetClassName()
{
    return kAdventureAreaClassName;
}

void* CVXAdvArea::CastTo(const char* className)
{
    if (className == kAdventureAreaClassName || className == g_areaClassName)
    {
        return this;
    }
    return CVXScriptObj::CastTo(className);
}

CVXAdvArea::CVXAdvArea(ScriptClassDefinition* definition)
    : CVXArea(definition), NextMap(), TargetArea(), bEnabled(true)
{
    NextMap = kEmptyTextLiteral;
}

void CVXAdvArea::Initialize()
{
    CVXScriptObj::Initialize();
    if (!g_editorMode)
    {
        ScheduleThread(kMapTransitionThread, kMapTransitionDelay);
    }
}

void CVXAdvArea::ReadXmlAttributes(void* attributes)
{
    CVXArea::ReadXmlAttributes(attributes);

    const XmlElement* element = static_cast<const XmlElement*>(attributes);
    unsigned int index = 0;
    while (index < element->attributeCount)
    {
        const unsigned int passStart = index;
        if (_stricmp(element->attributes[index].name, "nextmap") == 0)
        {
            AssignUnescaped(NextMap, element->attributes[index].value);
            if (++index >= element->attributeCount)
            {
                return;
            }
        }
        if (_stricmp(element->attributes[index].name, "targetarea") == 0)
        {
            AssignUnescaped(TargetArea, element->attributes[index].value);
            ++index;
        }
        if (index == passStart)
        {
            ++index;
        }
    }
}

const char* CVXAdvArea::WriteXmlAttributes(void* output)
{
    CFile* file = static_cast<CFile*>(output);
    char buffer[kXmlAttributeBufferSize];
    const stl::string* values[] = { &NextMap, &TargetArea };
    const char* names[] = { "nextmap", "targetarea" };

    for (unsigned int index = 0; index < 2; ++index)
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

        sprintf(buffer, "%s", values[index]->c_str());
        sprintf(buffer, "%s=\"%s\"", names[index], EscapeXmlText(buffer).c_str());

        error = file->Write(buffer, strlen(buffer), nullptr);
        if (error)
        {
            return error;
        }
    }

    return CVXArea::WriteXmlAttributes(output);
}

void CVXAdvArea::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "AdventureArea");
    PersistAdventureAreaShape(*this, stream);
    stream->SerializeString(&NextMap, "NextMap");
    stream->SerializeString(&TargetArea, "TargetArea");
    stream->SerializeUnsignedInt(&bEnabled, "bEnabled");
}

void CVXAdvArea::CheckMapTransition(ThreadRecord* thread)
{
    if (NextMap == kEmptyTextLiteral || TargetArea == kEmptyTextLiteral || !bEnabled)
    {
        return;
    }

    ScriptObjectList* eligibleObjects = FilterObjects(&g_game->party, 0);
    if (eligibleObjects->objectIds.size() != 0 &&
        eligibleObjects->objectIds.size() == g_game->party.objectIds.size() && g_game)
    {
        CVXGameAdv* adventure = static_cast<CVXGameAdv*>(g_game->CastTo(g_cvxGameAdvClassName));
        if (adventure)
        {
            adventure->StoreTransferTextAndRequestMap(&NextMap, stl::string(TargetArea.c_str(), TargetArea.size()));
        }
    }

    RescheduleThread(thread, kMapTransitionCheckInterval);
    delete static_cast<CVXPersistent*>(eligibleObjects);
}
