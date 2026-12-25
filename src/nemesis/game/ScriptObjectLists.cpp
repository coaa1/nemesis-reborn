#include "game/ScriptObjectLists.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptBuiltins.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Command.h"
#include "game/CommandRegistry.h"
#include "game/Hero.h"
#include "game/NamedQuery.h"
#include "game/Query.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "resource/HandleObject.h"
#include "resource/Persistent.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    ObjectListCleanupType = 0x17,
    InvalidObjectIdentifier = 0xffff
};

struct ObjectListCleanupRecord
{
    unsigned short previousDistance;
    unsigned short type;
};

void PushObjectListCleanupRecord(ScriptStack& stack)
{
    unsigned char* previous = g_scriptVM->lastCleanupRecord;
    ObjectListCleanupRecord record;
    record.previousDistance = 0;
    record.type = ObjectListCleanupType;
    stack.Push(record);
    ObjectListCleanupRecord* stored = stack.PopStorage<ObjectListCleanupRecord>();
    record.previousDistance = previous
        ? static_cast<unsigned short>(reinterpret_cast<unsigned char*>(stored) - previous)
        : 0;
    stack.Push(record);
    g_scriptVM->lastCleanupRecord = reinterpret_cast<unsigned char*>(stored);
}

ScriptObjListReference PopObjectListReference(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    return stack.Pop<ScriptObjListReference>();
}

__declspec(noinline) ScriptObjectList* GetReferencedList(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
    {
        unsigned char* storage = static_cast<unsigned char*>(ResolveHandle(reference.resourceId));
        reference.cachedObject = storage ? reinterpret_cast<ScriptObjectList*>(storage + reference.offset) : nullptr;
    }
    return reference.cachedObject;
}

ScriptObjectList* PopUntrackedObjectList(ScriptStack& stack)
{
    ScriptObjectList* list = stack.Pop<ScriptObjectList*>();
    if (!list)
        return stack.PopObject<ScriptObjectList>();
    stack.Pop<ScriptObjectReference>();
    return list;
}

ScriptObjectList* PopObjectList(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    return PopUntrackedObjectList(stack);
}

void ReleaseObjectList(ScriptObjectList* list)
{
    if (list && --list->referenceCount == 0 && list->owned == 0)
    {
        delete list;
    }
}

const unsigned short ObjectListValueType = 0x17;
const unsigned short InvalidObjectHandle = 0xffff;
typedef stl::deque<unsigned short> ObjectIdQueue;

// Lies above a value on the script stack and links it into the interpreter's cleanup list.
struct CleanupRecord
{
    unsigned short distanceToPrevious;
    unsigned short valueType;
};

void WriteObjectListCleanupRecordInPlace(ScriptStack& stack)
{
    CleanupRecord* record = reinterpret_cast<CleanupRecord*>(stack.top);
    unsigned char* previous = g_scriptVM->lastCleanupRecord;
    record->distanceToPrevious = previous ? static_cast<unsigned short>(stack.top - previous) : 0;
    record->valueType = ObjectListValueType;
    g_scriptVM->lastCleanupRecord = stack.top;
    stack.top += sizeof(CleanupRecord);
}

// Not inlined: in a caller that has already used the list, the compiler would drop the check for a missing one.
void ReleaseListReference(ScriptObjListReference& reference)
{
    ReleaseObjectList(GetReferencedList(reference));
}

// Counts elements instead of comparing iterators, so iterators of different lists cannot make it run away.
ObjectIdQueue::iterator FindObjectId(ObjectIdQueue::iterator first, ObjectIdQueue::iterator last,
                                            unsigned short objectId)
{
    for (int remaining = last - first; remaining > 0; --remaining, ++first)
    {
        if (*first == objectId)
            return first;
    }
    return last;
}

void AppendObjectIds(ObjectIdQueue& destination, ObjectIdQueue& source)
{
    ObjectIdQueue::iterator objectId = source.begin();
    for (int remaining = source.end() - objectId; remaining > 0; --remaining, ++objectId)
        destination.push_back(*objectId);
}

const unsigned short NO_OBJECT_ID = 0xffff;
const int NO_LEAF = -1;

// The list behind a reference, or null when it no longer exists. The reference remembers a list once found.
ScriptObjectList* GetReferencedListInline(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
    {
        char* base = static_cast<char*>(ResolveHandle(reference.resourceId));
        reference.cachedObject = base ? reinterpret_cast<ScriptObjectList*>(base + reference.offset) : 0;
    }
    return reference.cachedObject;
}

void ReleaseList(ScriptObjListReference& reference)
{
    ScriptObjectList* list = GetReferencedListInline(reference);
    if (list && --list->referenceCount == 0 && !list->owned)
        delete list;
}

// The number of nodes in the smallest binary tree with all levels full that holds the elements.
int GetFullTreeSize(unsigned int elementCount)
{
    unsigned int nodeCount = 1;
    while (nodeCount <= elementCount)
        nodeCount *= 2;
    return static_cast<int>(nodeCount - 1);
}

// Restores the heap order, nearest object first, after the element at index has changed.
void SiftUp(stl::vector<unsigned short>& heap, int index, const Point32* target)
{
    while (index > 0)
    {
        int parent = (index - 1) / 2;
        if (!IsObjectFartherFromPoint(&heap[parent], &heap[index], target))
            return;
        stl::swap(heap[index], heap[parent]);
        index = parent;
    }
}

// The leaf with the farthest object, or NO_LEAF when none is farther than the given object.
int FindFartherLeaf(const stl::vector<unsigned short>& heap, unsigned short objectId, const Point32* target)
{
    const int heapSize = static_cast<int>(heap.size());
    const int treeSize = GetFullTreeSize(heapSize);
    unsigned short farthestId = objectId;
    int farthestLeaf = NO_LEAF;

    for (int node = treeSize - 1; node >= treeSize / 2; --node)
    {
        int leaf = node;
        if (node >= heapSize)
        {
            // A parent without a left child is a leaf itself; the missing right child would only repeat it.
            bool isLeftChild = node % 2 != 0;
            if (!isLeftChild)
                continue;
            leaf = node / 2;
        }

        if (IsObjectFartherFromPoint(&heap[leaf], &farthestId, target))
        {
            farthestId = heap[leaf];
            farthestLeaf = leaf;
        }
    }
    return farthestLeaf;
}

const unsigned short InvalidScriptResource = 0xffff;
const unsigned short ScriptObjectListValueType = 0x17;
const int MaximumPlayerCount = 16;

ScriptObjectList* ResolvePoppedListReference(ScriptStack& stack, ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
    {
        ScriptObjectReference objectReference;
        objectReference.handle = reference.resourceId;
        objectReference.offset = reference.offset;
        stack.Push(objectReference);
        reference.cachedObject = stack.PopObject<ScriptObjectList>();
    }
    return reference.cachedObject;
}

void ReleaseListReference(ScriptStack& stack, ScriptObjListReference& reference)
{
    ScriptObjectList* list = ResolvePoppedListReference(stack, reference);
    if (!list)
        return;

    --list->referenceCount;
    if (list->referenceCount == 0 && list->owned == 0)
        delete static_cast<CVXPersistent*>(list);
}

CVXGroupQuery* FindOrCreateScriptGroup(const char* name)
{
    CVXGroupQuery* group;
    if (g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(name)))
    {
        group = new CVXGroupQuery();
        group->Initialize();
        g_groupQueryNameRegistry->RegisterName(group, stl::string(name));
    }
    return group;
}

void ReleaseObjectListReference(ScriptObjListReference& reference)
{
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    if (!list)
    {
        ScriptObjectReference objectReference;
        objectReference.handle = reference.resourceId;
        objectReference.offset = reference.offset;
        unsigned char storage[sizeof(ScriptObjectReference)];
        ScriptStack resolverStack = {storage};
        resolverStack.Push(objectReference);
        list = resolverStack.PopObject<ScriptObjectList>();
        reference.cachedObject = list;
    }
    if (list && --list->referenceCount == 0 && list->owned == 0)
    {
        delete list;
    }
}

enum CommandTargetMode
{
    NoCommandTarget,
    PositionCommandTarget,
    ObjectCommandTarget
};

const unsigned int kScriptHandleBitCount = 16;

Point32 GetObjectListCenter(ScriptObjectList& list)
{
    unsigned int count = list.objectIds.size();
    Point32 center = {0, 0};
    for (auto cursor = list.objectIds.begin(); cursor != list.objectIds.end(); ++cursor)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*cursor));
        if (!object)
        {
            --count;
            continue;
        }
        Point32 position;
        Point32 sum;
        center = *center.Add(&sum, object->GetTargetPosition(&position));
    }
    if (count)
    {
        center.x = static_cast<unsigned int>(center.x) / count;
        center.y = static_cast<unsigned int>(center.y) / count;
    }
    return center;
}

int AddCoordinate(int coordinate, int displacement)
{
    return static_cast<unsigned int>(coordinate) + static_cast<unsigned int>(displacement);
}

int SubtractCoordinate(int coordinate, int origin)
{
    return static_cast<unsigned int>(coordinate) - static_cast<unsigned int>(origin);
}

ScriptObjectList* ResolveObjectList(ScriptStack& stack, const ScriptObjListReference& reference)
{
    if (reference.cachedObject)
    {
        return static_cast<ScriptObjectList*>(reference.cachedObject);
    }
    ScriptObjectReference objectReference;
    objectReference.handle = reference.resourceId;
    objectReference.offset = reference.offset;
    stack.Push(objectReference);
    return stack.PopObject<ScriptObjectList>();
}

void ReleaseObjectList(ScriptStack& stack, ScriptObjListReference& reference, ScriptObjectList* list)
{
    if (!list)
    {
        list = ResolveObjectList(stack, reference);
    }
    ReleaseObjectList(list);
}

void ResolveAndReleaseObjectList(ScriptStack& stack, ScriptObjListReference& reference, ScriptObjectList* list)
{
    if (!list)
        list = ResolveObjectList(stack, reference);
    if (list && --list->referenceCount == 0 && list->owned == 0)
        delete list;
}

const unsigned short InvalidObjectId = 0xffff;

int SquaredPointDistance(const Point32& first, const Point32& second)
{
    unsigned int deltaX = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(second.x);
    unsigned int deltaY = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(second.y);
    return static_cast<int>(deltaX * deltaX + deltaY * deltaY);
}

ScriptObjectList* ResolveObjectList(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
        {
        ScriptObjectList* list;
        reference.ResolveList(&list);
        reference.cachedObject = list;
    }
    return static_cast<ScriptObjectList*>(reference.cachedObject);
}

void ReleaseObjectListReferenceWithoutCaching(ScriptObjListReference& reference)
{
    ScriptObjectList* list = ResolveObjectList(reference);
    if (list && --list->referenceCount == 0 && list->owned == 0)
        delete list;
}

void PushObjectList(ScriptStack& stack, ScriptObjectList* list)
{
    ++list->referenceCount;
    ScriptObjListReference reference;
    reference.resourceId = InvalidObjectId;
    reference.offset = 0;
    reference.cachedObject = list;
    stack.Push(reference);
    stack.PushCleanupRecord(ObjectListValueType);
}

const unsigned int HeroObjectFlag = 0x01000000;

template<class Callback>
static unsigned int ScriptCallbackAddress(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

enum ScriptBindingType
{
    ScriptVoid = 0,
    ScriptInteger = 1,
    ScriptPosition = 6,
    ScriptBoolean = 7,
    ScriptText = 11,
    ScriptObject = 20,
    ScriptObjectListType = 23,
    ScriptObjectListReferenceType = 0x117
};

bool SettlementNameMatches(const CVXSettlement* settlement, const char* name)
{
    unsigned int length = 0;
    while (name[length])
        ++length;
    if (settlement->name.size() != length)
        return false;
    for (unsigned int index = 0; index < length; ++index)
    {
        if (settlement->name[index] != name[index])
            return false;
    }
    return true;
}

ScriptObjectList* RequireObjectList(ScriptObjListReference& reference)
{
    if (!reference.cachedObject)
    {
        ScriptObjectList* list = nullptr;
        reference.ResolveList(&list);
        reference.cachedObject = list;
    }
    return static_cast<ScriptObjectList*>(reference.cachedObject);
}

void ReleaseObjectList(ScriptObjListReference& reference, ScriptStack values)
{
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    if (!list)
    {
        values.Pop<ScriptObjectList*>();
        list = values.PopObject<ScriptObjectList>();
    }
    if (list && --list->referenceCount == 0 && !list->owned)
        delete list;
}

CVXUnit* ResolveListUnit(unsigned short handle)
{
    CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(handle));
    CObject* polymorphicObject = object;
    return polymorphicObject ? static_cast<CVXUnit*>(polymorphicObject->CastTo(g_unitClassName)) : nullptr;
}
}

int Script_ObjList_Construct(ScriptStack& stack)
{
    ScriptObjectList* list = new ScriptObjectList;
    ++list->referenceCount;
    ScriptObjListReference reference;
    reference.resourceId = InvalidObjectIdentifier;
    reference.offset = 0;
    reference.cachedObject = list;
    stack.Push(reference);
    PushObjectListCleanupRecord(stack);
    return 0;
}

int Script_ObjList_CopyReference(ScriptStack& stack, const ScriptObjListReference* source)
{
    ScriptObjListReference reference = *source;
    ++reference.cachedObject->referenceCount;
    stack.Push(reference);
    WriteObjectListCleanupRecordInPlace(stack);
    return 0;
}

int Script_ObjList_IsNotEmpty(ScriptStack& stack)
{
    ScriptObjectList* list = PopObjectList(stack);
    bool hasObjects = !list->objectIds.empty();
    ReleaseObjectList(list);
    return hasObjects;
}

int Script_ObjList_Discard(ScriptStack& stack)
{
    ReleaseObjectList(PopObjectList(stack));
    return 0;
}

int Script_ObjList_Assign(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference source = stack.Pop<ScriptObjListReference>();
    ScriptObjListReference* destination = stack.PopObject<ScriptObjListReference>();
    ReleaseListReference(*destination);

    ScriptObjectList* replacement = new ScriptObjectList();
    AppendObjectIds(replacement->objectIds, GetReferencedList(source)->objectIds);
    ++replacement->referenceCount;
    destination->resourceId = InvalidObjectHandle;
    destination->offset = 0;
    destination->cachedObject = replacement;
    ReleaseListReference(source);
    return 0;
}

int Script_ObjList_count(ScriptStack& stack)
{
    ScriptObjectList* list = PopObjectList(stack);
    stack.Push<unsigned int>(list->objectIds.size());
    ReleaseObjectList(list);
    return 0;
}

int Script_ObjList_GetAt(ScriptStack& stack)
{
    int index = stack.Pop<int>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = reference.cachedObject;
    unsigned short objectId = InvalidObjectHandle;
    bool valid = false;
    if (index >= 0)
    {
        list = GetReferencedList(reference);
        valid = static_cast<unsigned int>(index) < list->objectIds.size();
        if (valid)
            objectId = list->objectIds[index];
    }
    if (!valid)
        ReportScriptError("ObjList::[] : index [%d] out of range", index);

    stack.PushHandle(objectId);
    ReleaseListReference(reference);
    return 0;
}

int Script_ObjList_Contains(ScriptStack& stack)
{
    ScriptObjectReference object = stack.Pop<ScriptObjectReference>();
    ScriptObjectList* list = PopObjectList(stack);
    bool contains = false;
    for (stl::deque<unsigned short>::iterator member = list->objectIds.begin(); member != list->objectIds.end(); ++member)
    {
        if (*member == object.handle)
        {
            contains = true;
            break;
        }
    }
    stack.Push<bool>(contains);
    ReleaseObjectList(list);
    return 0;
}

int Script_ObjList_AddList(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptStack sourceStorage = stack;
    ScriptObjListReference source = stack.Pop<ScriptObjListReference>();
    stack.PopCleanupRecord();
    ScriptStack destinationStorage = stack;
    ScriptObjListReference destination = stack.Pop<ScriptObjListReference>();

    ScriptObjectList* sourceList = static_cast<ScriptObjectList*>(source.Resolve());
    for (stl::deque<unsigned short>::iterator current = sourceList->objectIds.begin(); ; ++current)
    {
        if (!source.cachedObject)
        {
            ScriptObjectList* resolved = 0;
            source.ResolveList(&resolved);
            source.cachedObject = resolved;
        }
        if (current == static_cast<ScriptObjectList*>(source.cachedObject)->objectIds.end())
            break;
        ScriptObjectList* destinationList = static_cast<ScriptObjectList*>(destination.Resolve());
        stl::deque<unsigned short>::iterator end = destinationList->objectIds.end();
        destinationList = static_cast<ScriptObjectList*>(destination.Resolve());
        stl::deque<unsigned short>::iterator begin = destinationList->objectIds.begin();
        stl::deque<unsigned short>::iterator found = stl::find(begin, end, *current);
        destinationList = static_cast<ScriptObjectList*>(destination.Resolve());
        if (found == destinationList->objectIds.end())
        {
            if (!destination.cachedObject)
            {
                ScriptStack resolver = destinationStorage;
                destination.cachedObject = PopUntrackedObjectList(resolver);
            }
            static_cast<ScriptObjectList*>(destination.cachedObject)->objectIds.push_back(*current);
        }
    }

    if (!destination.cachedObject)
        destination.cachedObject = PopUntrackedObjectList(destinationStorage);
    ReleaseObjectList(static_cast<ScriptObjectList*>(destination.cachedObject));
    if (!source.cachedObject)
        source.cachedObject = PopUntrackedObjectList(sourceStorage);
    ReleaseObjectList(static_cast<ScriptObjectList*>(source.cachedObject));
    return 0;
}

int Script_ObjList_RemoveList(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference source = stack.Pop<ScriptObjListReference>();
    stack.PopCleanupRecord();
    ScriptObjListReference destination = stack.Pop<ScriptObjListReference>();

    if (!source.cachedObject)
        source.ResolveList(&source.cachedObject);
    for (auto current = source.cachedObject->objectIds.begin(); ; ++current)
    {
        if (!source.cachedObject)
            source.ResolveList(&source.cachedObject);
        if (current == source.cachedObject->objectIds.end())
            break;

        ScriptObjectList* list = static_cast<ScriptObjectList*>(destination.Resolve());
        auto end = list->objectIds.end();
        list = static_cast<ScriptObjectList*>(destination.Resolve());
        auto begin = list->objectIds.begin();
        auto found = stl::find(begin, end, *current);
        if (found != GetReferencedList(destination)->objectIds.end())
            static_cast<ScriptObjectList*>(destination.Resolve())->objectIds.erase(found);
    }

    ReleaseListReference(destination);
    ReleaseListReference(source);
    return 0;
}

int Script_ObjList_Add(ScriptStack& stack)
{
    ScriptObjectReference object = stack.Pop<ScriptObjectReference>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    if (!reference.cachedObject)
        reference.ResolveList(&reference.cachedObject);

    ObjectIdQueue::iterator notFound = reference.cachedObject->objectIds.end();
    ObjectIdQueue::iterator end = static_cast<ScriptObjectList*>(reference.Resolve())->objectIds.end();
    ObjectIdQueue::iterator begin = static_cast<ScriptObjectList*>(reference.Resolve())->objectIds.begin();
    if (FindObjectId(begin, end, object.handle) == notFound)
        GetReferencedList(reference)->objectIds.push_back(object.handle);

    ReleaseListReference(reference);
    return 0;
}

int Script_ObjList_Remove(ScriptStack& stack)
{
    ScriptObjectReference object = stack.Pop<ScriptObjectReference>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ObjectIdQueue& objectIds = GetReferencedList(reference)->objectIds;
    ObjectIdQueue::iterator found = FindObjectId(objectIds.begin(), objectIds.end(), object.handle);
    if (found == objectIds.end())
        ReportScriptError("ObjList::Remove: this element does not exist in the list!");
    else
        objectIds.erase(found);

    ReleaseListReference(reference);
    return 0;
}

int Script_ObjList_ClearDead(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    if (!reference.cachedObject)
        reference.ResolveList(&reference.cachedObject);

    for (auto current = reference.cachedObject->objectIds.begin();
         current != GetReferencedList(reference)->objectIds.end(); )
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*current));
        if (IsNullOrDead(object))
            current = static_cast<ScriptObjectList*>(reference.Resolve())->objectIds.erase(current);
        else
            ++current;
    }

    ReleaseListReference(reference);
    return 0;
}

int Script_ObjList_Clear(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();

    GetReferencedListInline(reference)->objectIds.clear();
    ReleaseList(reference);
    return 0;
}

int Script_ObjList_AddToGroup(ScriptStack& stack)
{
    ScriptString* groupName = stack.PopString();
    ScriptObjListReference reference = PopObjectListReference(stack);
    CVXGroupQuery* group = FindOrCreateScriptGroup(groupName->text);

    if (!reference.cachedObject)
        reference.ResolveList(&reference.cachedObject);
    for (auto position = reference.cachedObject->objectIds.begin(); ; ++position)
    {
        if (position == ResolvePoppedListReference(stack, reference)->objectIds.end())
            break;
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*position));
        if (!IsNullOrDead(object))
            group->AddObject(object);
    }

    ReleaseScriptString(groupName);
    ReleaseListReference(stack, reference);
    return 0;
}

int Script_ObjList_RemoveFromGroup(ScriptStack& stack)
{
    ScriptString* groupName = stack.PopString();
    ScriptObjListReference reference = PopObjectListReference(stack);
    CVXGroupQuery* group;
    if (!g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(groupName->text)))
    {
        if (!reference.cachedObject)
            reference.ResolveList(&reference.cachedObject);
        for (auto position = reference.cachedObject->objectIds.begin(); ; ++position)
        {
            if (position == ResolvePoppedListReference(stack, reference)->objectIds.end())
                break;
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*position));
            if (!IsNullOrDead(object))
                group->RemoveObject(object);
        }
    }
    else
    {
        ReportScriptError("Could not find group named '%s' in function 'ObjList::RemoveFromGroup'. Check the spelling.",
            groupName->text);
    }

    ReleaseScriptString(groupName);
    ReleaseListReference(stack, reference);
    return 0;
}

int Script_ObjList_RemoveFromAllGroups(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference objects = stack.Pop<ScriptObjListReference>();
    stl::list<CVXGroupQuery*> groups;
    GroupQueryNameRegistry* registry = g_groupQueryNameRegistry;
    const auto& queries = registry->registryMode == 0 ? registry->secondaryQueries : registry->queries;
    for (const auto& entry : queries)
    {
        groups.push_back(entry.second);
    }
    groups.sort();
    groups.unique();
    for (CVXGroupQuery* group : groups)
    {
        if (!objects.cachedObject)
        {
            ScriptObjectList* resolvedList;
            objects.ResolveList(&resolvedList);
            objects.cachedObject = resolvedList;
        }
        auto iterator = static_cast<ScriptObjectList*>(objects.cachedObject)->objectIds.begin();
        for (;;)
        {
            if (!objects.cachedObject)
            {
                ScriptObjectList* resolvedList;
            objects.ResolveList(&resolvedList);
            objects.cachedObject = resolvedList;
            }
            if (iterator == static_cast<ScriptObjectList*>(objects.cachedObject)->objectIds.end())
            {
                break;
            }
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*iterator));
            if (!IsNullOrDead(object))
            {
                group->RemoveObject(object);
            }
            ++iterator;
        }
    }
    ReleaseObjectListReference(objects);
    return 0;
}

int Script_ObjList_AddCommand(ScriptStack& stack)
{
    ScriptString* commandString = stack.PopString();
    unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool foundDead = false;
    if (g_editorMode == 0)
    {
        const char* commandName = commandString->text;
        {
            ScriptObjectList snapshot(*list);
            for (unsigned short objectId : snapshot.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (!object)
                {
                    continue;
                }
                if (object->IsDead())
                {
                    foundDead = true;
                    continue;
                }
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandName, NoCommandTarget);
                if (command)
                {
                    object->AddCommand(command, insertAfterCurrent);
                }
                else if (stl::string(commandName) != "train")
                {
                    ReportScriptError("ObjList::AddCommandVoid - Command %s not found", commandName);
                }
            }
        }
        if (foundDead)
        {
            ReportScriptError("ObjList::AddCommandVoid dead units in obj list");
        }
    }
    ReleaseScriptString(commandString);
    ReleaseObjectListReference(reference);
    return 0;
}

int Script_ObjList_SetCommand(ScriptStack& stack)
{
    ScriptString* commandString = stack.PopString();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool foundDead = false;
    if (g_editorMode == 0)
    {
        const char* commandName = commandString->text;
        {
            ScriptObjectList snapshot(*list);
            for (unsigned short objectId : snapshot.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (!object)
                {
                    continue;
                }
                if (object->IsDead())
                {
                    foundDead = true;
                    continue;
                }
                object->ClearCommands(false);
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandName, NoCommandTarget);
                if (command)
                {
                    object->AddCommand(command, 0);
                }
                else
                {
                    ReportScriptError("ObjList::SetCommandVoid - Command %s not found", commandName);
                }
                object->RemoveCommand(0);
            }
        }
        if (foundDead)
        {
            ReportScriptError("ObjList::SetCommandVoid dead units in obj list");
        }
    }
    ReleaseScriptString(commandString);
    ReleaseObjectListReference(reference);
    return 0;
}

int Script_ObjList_AddCommand_2(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    ScriptString* commandString = stack.PopString();
    unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool foundDead = false;
    if (g_editorMode == 0)
    {
        const char* commandName = commandString->text;
        {
            ScriptObjectList snapshot(*list);
            for (unsigned short objectId : snapshot.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (!object)
                {
                    ReportScriptError("ObjList::AddCommandPoint - Command %s not found", commandName);
                    continue;
                }
                if (object->IsDead())
                {
                    foundDead = true;
                    continue;
                }
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandName, PositionCommandTarget, target.x, target.y);
                if (command)
                {
                    object->AddCommand(command, insertAfterCurrent);
                }
            }
        }
        if (foundDead)
        {
            ReportScriptError("ObjList::AddCommandPoint dead units in obj list");
        }
    }
    ReleaseScriptString(commandString);
    ReleaseObjectListReference(reference);
    return 0;
}

int Script_ObjList_SetCommand_2(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    ScriptString* commandString = stack.PopString();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool foundDead = false;
    if (g_editorMode == 0)
    {
        const char* commandName = commandString->text;
        {
            ScriptObjectList snapshot(*list);
            for (unsigned short objectId : snapshot.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (!object)
                {
                    continue;
                }
                if (object->IsDead())
                {
                    foundDead = true;
                    continue;
                }
                object->ClearCommands(false);
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandName, PositionCommandTarget, target.x, target.y);
                if (command)
                {
                    object->AddCommand(command, 0);
                }
                else
                {
                    ReportScriptError("ObjList::SetCommandPoint - Command %s not found", commandName);
                }
                object->RemoveCommand(0);
            }
        }
        if (foundDead)
        {
            ReportScriptError("ObjList::SetCommandPoint dead units in obj list");
        }
    }
    ReleaseScriptString(commandString);
    ReleaseObjectListReference(reference);
    return 0;
}

int Script_ObjList_AddCommandOffset(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    ScriptString* commandString = stack.PopString();
    bool insertAfterCurrent = stack.Pop<bool>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool deadUnits = false;
    if (!g_editorMode)
    {
        if (!list)
        {
            list = ResolveObjectList(stack, reference);
        }
        Point32 center = GetObjectListCenter(*list);
        Point32 offset = {SubtractCoordinate(target.x, center.x), SubtractCoordinate(target.y, center.y)};
        {
            ScriptObjectList snapshot(*list);
            for (auto cursor = snapshot.objectIds.begin(); cursor != snapshot.objectIds.end(); ++cursor)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*cursor));
                if (!object)
                {
                    continue;
                }
                if (object->IsDead())
                {
                    deadUnits = true;
                    continue;
                }
                Point32 position;
                Point32* objectTarget = object->GetTargetPosition(&position);
                int x = AddCoordinate(objectTarget->x, offset.x);
                int y = AddCoordinate(objectTarget->y, offset.y);
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandString->text, PositionCommandTarget, x, y);
                if (command)
                {
                    object->AddCommand(command, insertAfterCurrent);
                }
                else
                {
                    ReportScriptError("ObjList::AddCommandOffset - Command %s not found", commandString->text);
                }
            }
        }
        if (deadUnits)
        {
            ReportScriptError("ObjList::AddCommandOffset dead units in obj list");
        }
    }
    ReleaseScriptString(commandString);
    if (!list)
    {
        list = ResolveObjectList(stack, reference);
    }
    ReleaseObjectList(list);
    return 0;
}

int Script_ObjList_SetCommandOffset(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    ScriptString* commandString = stack.PopString();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    bool deadUnits = false;
    if (!g_editorMode)
    {
        ScriptObjectList* list = ResolveObjectList(stack, reference);
        reference.cachedObject = list;
        Point32 center = GetObjectListCenter(*list);
        Point32 offset = {SubtractCoordinate(target.x, center.x), SubtractCoordinate(target.y, center.y)};
        {
            ScriptObjectList snapshot(*list);
            for (auto cursor = snapshot.objectIds.begin(); cursor != snapshot.objectIds.end(); ++cursor)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*cursor));
                if (!object)
                {
                    continue;
                }
                if (object->IsDead())
                {
                    deadUnits = true;
                    continue;
                }
                object->ClearCommands(false);
                Point32 position;
                Point32* objectTarget = object->GetTargetPosition(&position);
                int x = AddCoordinate(objectTarget->x, offset.x);
                int y = AddCoordinate(objectTarget->y, offset.y);
                if (x < g_world->bounds.left)
                {
                    x = g_world->bounds.left;
                }
                if (x > g_world->bounds.right)
                {
                    x = g_world->bounds.right;
                }
                if (y < g_world->bounds.top)
                {
                    y = g_world->bounds.top;
                }
                if (y > g_world->bounds.bottom)
                {
                    y = g_world->bounds.bottom;
                }
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandString->text, PositionCommandTarget, x, y);
                if (command)
                {
                    object->AddCommand(command, 0);
                }
                else
                {
                    ReportScriptError("ObjList::SetCommandOffset - Command %s not found", commandString->text);
                }
                object->RemoveCommand(0);
            }
        }
        if (deadUnits)
        {
            ReportScriptError("ObjList::SetCommandOffset dead units in obj list");
        }
    }
    ReleaseScriptString(commandString);
    ScriptObjectList* releaseList = reference.cachedObject;
    if (!releaseList)
    {
        reference.ResolveList(&releaseList);
    }
    ReleaseObjectList(releaseList);
    return 0;
}

int Script_ObjList_Face(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    if (!reference.cachedObject)
    {
        reference.ResolveList(reinterpret_cast<ScriptObjectList**>(&reference.cachedObject));
    }
    if (!reference.cachedObject)
    {
        reference.cachedObject = ResolveObjectList(stack, reference);
        if (!reference.cachedObject)
        {
            return 0;
        }
    }
    auto cursor = static_cast<ScriptObjectList*>(reference.cachedObject)->objectIds.begin();
    for (;; ++cursor)
    {
        if (!reference.cachedObject)
        {
            reference.cachedObject = ResolveObjectList(stack, reference);
        }
        ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
        if (cursor == list->objectIds.end())
        {
            break;
        }
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*cursor));
        if (object)
        {
            object->StopAnimation();
            object->FacePoint(target);
            object->ClearCommands(true);
        }
    }
    if (!reference.cachedObject)
    {
        reference.cachedObject = ResolveObjectList(stack, reference);
        if (!reference.cachedObject)
        {
            return 0;
        }
    }
    ReleaseObjectList(static_cast<ScriptObjectList*>(reference.cachedObject));
    return 0;
}

int Script_ObjList_AddCommand_3(ScriptStack& stack)
{
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    ScriptString* commandString = stack.PopString();
    bool insertAfterCurrent = stack.Pop<bool>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool deadUnits = false;
    unsigned int targetToken = target.handle | (target.offset << kScriptHandleBitCount);
    if (!ResolveHandle(targetToken))
    {
        ReportScriptError("Parameter #3 in function 'ObjList::AddCommand' is uninitialized or invalid object.");
    }
    else if (!g_editorMode)
    {
        {
            ScriptObjectList snapshot(*list);
            for (auto cursor = snapshot.objectIds.begin(); cursor != snapshot.objectIds.end(); ++cursor)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*cursor));
                if (!object)
                {
                    ReportScriptError("ObjList::AddCommandObject - Command %s not found", commandString->text);
                    continue;
                }
                if (object->IsDead())
                {
                    deadUnits = true;
                    continue;
                }
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandString->text, ObjectCommandTarget, target);
                if (command)
                {
                    object->AddCommand(command, insertAfterCurrent);
                }
            }
        }
        if (deadUnits)
        {
            ReportScriptError("ObjList::AddCommandObject dead units in obj list");
        }
    }
    ReleaseScriptString(commandString);
    if (!list)
    {
        list = ResolveObjectList(stack, reference);
    }
    ReleaseObjectList(list);
    return 0;
}

int Script_ObjList_SetCommand_3(ScriptStack& stack)
{
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    ScriptString* commandName = stack.PopString();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = ResolveObjectList(stack, reference);
    bool foundDeadUnits = false;

    if (!list)
    {
        ReportScriptError("The function 'ObjList::SetCommand' called for an uninitialized or invalid object.");
    }
    else if (!ResolveHandle(target.handle | (target.offset << kScriptHandleBitCount)))
    {
        ReportScriptError("Parameter #2 in function 'ObjList::SetCommand' is uninitialized or invalid object.");
    }
    else if (!g_editorMode)
    {
        {
            ScriptObjectList snapshot(*list);
            for (unsigned short handle : snapshot.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
                if (!object)
                {
                    continue;
                }
                if (object->IsDead())
                {
                    foundDeadUnits = true;
                    continue;
                }
                object->ClearCommands(false);
                CVXCmd* command = DispatchCommandBySignatureType(
                    object, commandName->text, ObjectCommandTarget, target);
                if (command)
                {
                    object->AddCommand(command, 0);
                }
                else
                {
                    ReportScriptError("ObjList::SetCommandObject - Command %s not found", commandName->text);
                }
                object->RemoveCommand(0);
            }
        }
        if (foundDeadUnits)
        {
            ReportScriptError("ObjList::SetCommandObject dead units in obj list");
        }
    }

    ReleaseScriptString(commandName);
    ReleaseObjectList(stack, reference, list);
    return 0;
}

int Script_ObjList_KillCommand(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool foundDeadUnits = false;
    if (!g_editorMode)
    {
        {
            ScriptObjectList snapshot(*list);
            for (unsigned short handle : snapshot.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
                if (!object)
                    continue;
                if (object->IsDead())
                    foundDeadUnits = true;
                else
                    object->RemoveCommand(0);
            }
        }
        if (foundDeadUnits)
            ReportScriptError("ObjList::KillCommand dead units in obj list");
    }
    ResolveAndReleaseObjectList(stack, reference, list);
    return 0;
}

int Script_ObjList_ClearCommands(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    bool foundDeadUnits = false;
    if (!g_editorMode)
    {
        {
            ScriptObjectList snapshot(*list);
            for (unsigned short handle : snapshot.objectIds)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
                if (!object)
                    continue;
                if (object->IsDead())
                    foundDeadUnits = true;
                else
                    object->ClearCommands(false);
            }
        }
        if (foundDeadUnits)
            ReportScriptError("ObjList::ClearCommands dead units in obj list");
    }
    ResolveAndReleaseObjectList(stack, reference, list);
    return 0;
}

int Script_ObjList_ExecDefaultCmd(ScriptStack& stack)
{
    unsigned char scriptFlag = stack.Pop<unsigned char>();
    unsigned int queueFlags = stack.Pop<unsigned char>();
    CHandleObject* target = stack.PopObject<CHandleObject>();
    Point32 position = stack.Pop<Point32>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    unsigned short targetId = target ? static_cast<unsigned short>(target->Handle) : InvalidObjectHandle;
    ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
    ExecuteObjectListDefaultCommand(list, &position, &targetId, &queueFlags, &scriptFlag, -1);
    ResolveAndReleaseObjectList(stack, reference, list);
    return 0;
}

int Script_ObjList_ExecCmd(ScriptStack& stack)
{
    unsigned int queueFlags = stack.Pop<unsigned char>();
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    Point32 destination = stack.Pop<Point32>();
    ScriptString* commandName = stack.PopString();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    CommandDefinition* command = g_commandCatalog->FindCommandByName(commandName->text);
    if (!command)
    {
        ReportScriptError("Invalid command '%s' for script function 'ExecCmd'", commandName->text);
    }
    else
    {
        ScriptObjectList* list = static_cast<ScriptObjectList*>(reference.cachedObject);
        unsigned int count = list->objectIds.size();
        g_commandObjectCenterX = 0;
        g_commandObjectCenterY = 0;
        if (count)
        {
            for (auto iterator = list->objectIds.begin(); iterator != list->objectIds.end(); ++iterator)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*iterator));
                if (object)
                {
                    Point32 position;
                    Point32* targetPosition = object->GetTargetPosition(&position);
                    g_commandObjectCenterX += targetPosition->x;
                    g_commandObjectCenterY += targetPosition->y;
                }
                else
                {
                    --count;
                }
            }
            if (count)
            {
                g_commandObjectCenterX /= count;
                g_commandObjectCenterY /= count;
            }
        }
        unsigned char scriptFlag = 0;
        ExecuteObjectListCommand(list, command, &destination, &target.handle, &queueFlags, &scriptFlag, -1);
    }
    ReleaseScriptString(commandName);
    ResolveAndReleaseObjectList(stack, reference, static_cast<ScriptObjectList*>(reference.cachedObject));
    return 0;
}

int Script_ObjList_GetCanExecCmd(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    ScriptObjListReference reference = PopObjectListReference(stack);
    ScriptObjectList* matches = new ScriptObjectList();
    int command = g_commandCatalog->GetCommandIndex(commandName->text);
    if (command >= 0)
    {
        ScriptObjectList* input = static_cast<ScriptObjectList*>(reference.Resolve());
        for (auto position = input->objectIds.begin(); ; ++position)
        {
            if (!reference.cachedObject)
                reference.ResolveList(&reference.cachedObject);
            if (position == reference.cachedObject->objectIds.end())
                break;
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*position));
            if (object && object->CanExecuteCommand(command))
                matches->objectIds.push_back(*position);
        }
    }

    ReleaseScriptString(commandName);
    ReleaseListReference(stack, reference);
    ++matches->referenceCount;
    ScriptObjListReference output;
    output.resourceId = InvalidScriptResource;
    output.offset = 0;
    output.cachedObject = matches;
    stack.Push(output);
    stack.PushCleanupRecord(ScriptObjectListValueType);
    return 0;
}

bool IsObjectFartherFromPoint(
    const unsigned short* firstId, const unsigned short* secondId, const Point32* target)
{
    CVXScriptObj* second = static_cast<CVXScriptObj*>(ResolveHandle(*secondId));
    if (!second)
        return false;
    CVXScriptObj* first = static_cast<CVXScriptObj*>(ResolveHandle(*firstId));
    if (!first)
        return true;
    Point32 firstPosition;
    first->GetTargetPosition(&firstPosition);
    int firstDistance = SquaredPointDistance(*target, firstPosition);
    Point32 secondBuffer;
    Point32* secondPosition = second->GetTargetPosition(&secondBuffer);
    return firstDistance > SquaredPointDistance(*target, *secondPosition);
}

void SelectClosestObjects(ScriptObjectList* source, ScriptObjectList* destination, const Point32* target, int limit)
{
    stl::vector<unsigned short> closestIds;
    int closestCount = 0;

    if (limit > 0)
    {
        closestIds.resize(limit, NO_OBJECT_ID);

        stl::deque<unsigned short>::const_iterator objectId;
        for (objectId = source->objectIds.begin(); objectId != source->objectIds.end(); ++objectId)
        {
            int position = closestCount < limit ? closestCount++ : FindFartherLeaf(closestIds, *objectId, target);
            if (position == NO_LEAF)
                continue;

            closestIds[position] = *objectId;
            SiftUp(closestIds, position, target);
        }
    }

    // The source may be the destination, so it is replaced only after everything has been read.
    destination->objectIds.clear();
    for (int index = 0; index < closestCount; ++index)
        destination->objectIds.push_back(closestIds[index]);
}

int Script_ObjList_FilterClosest(ScriptStack& stack)
{
    int count = stack.Pop<int>();
    Point32 target = stack.Pop<Point32>();
    stack.PopCleanupRecord();
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    ScriptObjectList* output = new ScriptObjectList;
    ScriptObjectList* source = ResolveObjectList(reference);
    SelectClosestObjects(source, output, &target, count);
    PushObjectList(stack, output);
    ReleaseObjectListReferenceWithoutCaching(reference);
    return 0;
}

int Script_ObjList_SetPlayer(ScriptStack& stack)
{
    int player = stack.Pop<int>();
    ScriptObjListReference reference = PopObjectListReference(stack);
    if (player < 1 || player > MaximumPlayerCount)
    {
        ReportScriptError("ObjList::SetPlayer: the parameter should be between 1 and 16 !");
    }
    else
    {
        if (!reference.cachedObject)
            reference.ResolveList(&reference.cachedObject);
        for (auto position = reference.cachedObject->objectIds.begin(); ; ++position)
        {
            if (position == ResolvePoppedListReference(stack, reference)->objectIds.end())
                break;
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*position));
            if (object)
                object->SetPlayer(player - 1);
        }
    }

    ReleaseListReference(stack, reference);
    return 0;
}

int Script_ObjList_SetFood(ScriptStack& stack)
{
    int food = stack.Pop<int>();
    ScriptObjListReference reference = PopObjectListReference(stack);
    if (food < 0)
    {
        ReportScriptError("ObjList::SetFood: the parameter should be positive!");
    }
    else
    {
        if (!reference.cachedObject)
            reference.ResolveList(&reference.cachedObject);
        for (auto position = reference.cachedObject->objectIds.begin(); ; ++position)
        {
            if (!reference.cachedObject)
                reference.ResolveList(&reference.cachedObject);
            if (position == reference.cachedObject->objectIds.end())
                break;
            CObject* object = static_cast<CVXMapObj*>(ResolveHandle(*position));
            if (!object)
                continue;
            CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
            if (unit)
            {
                unit->food = food;
                unit->UpdateFoodAvailabilityFlag();
            }
        }
    }

    ReleaseListReference(stack, reference);
    return 0;
}

int Script_ObjList_InHolder(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    ScriptStack referenceValues = stack;
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    int count = 0;
    bool found = false;
    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement || !SettlementNameMatches(settlement, name->text))
            continue;
        found = true;
        ScriptObjectList* list = RequireObjectList(reference);
        for (auto position = list->objectIds.begin();
             position != RequireObjectList(reference)->objectIds.end(); ++position)
        {
            CVXUnit* unit = ResolveListUnit(*position);
            if (unit && unit->holderId == settlement->unitHolderId)
                ++count;
        }
        break;
    }
    if (!found)
        ReportScriptError("Could not find settlement named '%s' in function 'ObjList::InHolder'. Check the spelling.",
                          name->text);
    ReleaseScriptString(name);
    ReleaseObjectList(reference, referenceValues);
    stack.Push(count);
    return 0;
}

int Script_ObjList_AddToHolder(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    ScriptStack referenceValues = stack;
    ScriptObjListReference reference = stack.Pop<ScriptObjListReference>();
    bool found = false;
    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement || !SettlementNameMatches(settlement, name->text))
            continue;
        ResolveHandle(settlement->unitHolderId);
        ScriptObjectList* list = RequireObjectList(reference);
        for (auto position = list->objectIds.begin();
             position != RequireObjectList(reference)->objectIds.end(); ++position)
        {
            CVXUnit* unit = ResolveListUnit(*position);
            if (unit)
                unit->EnterHolder(settlement->unitHolderId, 1);
        }
        found = true;
        break;
    }
    if (!found)
        ReportScriptError("Could not find settlement named '%s' in function 'ObjList::AddToHolder'. Check the spelling.",
                          name->text);
    ReleaseScriptString(name);
    ReleaseObjectList(reference, referenceValues);
    return 0;
}

int Script_ObjList_SetVisible(ScriptStack& stack)
{
    unsigned char visible = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    ScriptObjectList* list = stack.Pop<ScriptObjectList*>();
    if (list)
        stack.Pop<ScriptObjectReference>();
    else
        list = stack.PopObject<ScriptObjectList>();
    for (unsigned short handle : list->objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (!object || !(object->dwFlags & HeroObjectFlag))
            continue;
        CVXHero* hero = static_cast<CVXHero*>(object);
        for (unsigned short memberHandle : hero->army.objectIds)
        {
            CVXScriptObj* member = static_cast<CVXScriptObj*>(ResolveHandle(memberHandle));
            if (member)
                member->SetVisible(visible);
        }
    }
    for (unsigned short handle : list->objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (object)
            object->SetVisible(visible);
    }
    return 0;
}

int RegisterObjListScriptBindings(ScriptBindingRegistry* registry)
{
    registry->SetTypeImportExportCallbacks(ScriptObjectListType, reinterpret_cast<void*>(EmitScriptObjListReference),
                                      reinterpret_cast<void*>(Script_NothingToDo));
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_Assign), kAssignmentOperatorText, ScriptVoid, 2,
                           ScriptObjectListReferenceType, ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_count), "ObjList::count", ScriptInteger, 1,
                           ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_GetAt), kSubscriptOperatorText, ScriptObject, 2,
                           ScriptObjectListType, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_Contains), "ObjList::Contains", ScriptBoolean, 2,
                           ScriptObjectListType, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_Add), "ObjList::Add", ScriptVoid, 2,
                           ScriptObjectListType, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_Remove), "ObjList::Remove", ScriptVoid, 2,
                           ScriptObjectListType, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_ClearDead), "ObjList::ClearDead", ScriptVoid, 1,
                           ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_AddList), "ObjList::AddList", ScriptVoid, 2,
                           ScriptObjectListType, ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_RemoveList), "ObjList::RemoveList", ScriptVoid, 2,
                           ScriptObjectListType, ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_Clear), "ObjList::Clear", ScriptVoid, 1,
                           ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_AddToGroup), "ObjList::AddToGroup", ScriptVoid, 2,
                           ScriptObjectListType, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_RemoveFromGroup), "ObjList::RemoveFromGroup", ScriptVoid, 2,
                           ScriptObjectListType, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_RemoveFromAllGroups), "ObjList::RemoveFromAllGroups", ScriptVoid, 1,
                           ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_KillCommand), "ObjList::KillCommand", ScriptVoid, 1,
                           ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_ClearCommands), "ObjList::ClearCommands", ScriptVoid, 1,
                           ScriptObjectListType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_AddCommand), "ObjList::AddCommand", ScriptVoid, 3,
                           ScriptObjectListType, ScriptBoolean, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_AddCommand_2), "ObjList::AddCommand", ScriptVoid, 4,
                           ScriptObjectListType, ScriptBoolean, ScriptText, ScriptPosition);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_AddCommand_3), "ObjList::AddCommand", ScriptVoid, 4,
                           ScriptObjectListType, ScriptBoolean, ScriptText, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_AddCommandOffset), "ObjList::AddCommandOffset", ScriptVoid, 4,
                           ScriptObjectListType, ScriptBoolean, ScriptText, ScriptPosition);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_ExecDefaultCmd), "ObjList::ExecDefaultCmd", ScriptVoid, 5,
                           ScriptObjectListType, ScriptPosition, ScriptObject, ScriptBoolean, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_ExecCmd), "ObjList::ExecCmd", ScriptVoid, 5,
                           ScriptObjectListType, ScriptText, ScriptPosition, ScriptObject, ScriptBoolean);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_SetCommand), "ObjList::SetCommand", ScriptVoid, 2,
                           ScriptObjectListType, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_SetCommand_2), "ObjList::SetCommand", ScriptVoid, 3,
                           ScriptObjectListType, ScriptText, ScriptPosition);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_SetCommand_3), "ObjList::SetCommand", ScriptVoid, 3,
                           ScriptObjectListType, ScriptText, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_SetCommandOffset), "ObjList::SetCommandOffset", ScriptVoid, 3,
                           ScriptObjectListType, ScriptText, ScriptPosition);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_GetCanExecCmd), "ObjList::GetCanExecCmd", ScriptObjectListType, 2,
                           ScriptObjectListType, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_FilterClosest), "ObjList::FilterClosest", ScriptObjectListType, 3,
                           ScriptObjectListType, ScriptPosition, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_Face), "ObjList::Face", ScriptVoid, 2,
                           ScriptObjectListType, ScriptPosition);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_SetFood), "ObjList::SetFood", ScriptVoid, 2,
                           ScriptObjectListType, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_SetPlayer), "ObjList::SetPlayer", ScriptVoid, 2,
                           ScriptObjectListType, ScriptInteger);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_InHolder), "ObjList::InHolder", ScriptInteger, 2,
                           ScriptObjectListType, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_AddToHolder), "ObjList::AddToHolder", ScriptVoid, 2,
                           ScriptObjectListType, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ObjList_SetVisible), "ObjList::SetVisible", ScriptVoid, 2,
                           ScriptObjectListType, ScriptBoolean);
    return 0;
}
