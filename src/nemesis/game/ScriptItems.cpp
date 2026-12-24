#include "game/ScriptItems.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ItemHolder.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "resource/HandleObject.h"
#include "ui/SelectionController.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

enum InventoryRemovalMode
{
    DetachItem = 0,
    RemoveItem = 1
};

enum ItemScriptType
{
    ScriptVoid = 0,
    ScriptInteger = 1,
    ScriptBoolean = 7,
    ScriptText = 11,
    ScriptItemHolder = 28
};

const unsigned int ItemNotFound = static_cast<unsigned int>(-1);

bool InventoryItemMatches(CVXScriptObj* holder, unsigned int index, const char* name)
{
    stl::string requested(name);
    stl::string itemId(holder->GetItem(index)->definition->id);
    return itemId == requested;
}

enum
{
    RemoveInventoryItem = 1
};

const unsigned short kStringValueType = 11;

const char* GetItemName(const CHandleObject* reference)
{
    const CVXItem* item = reference ? static_cast<const CVXItem*>(ResolveHandle(reference->Handle)) : 0;
    if (!item)
    {
        ReportScriptError("The function 'Item::name' called for an uninitialized or invalid object.");
        return kEmptyTextLiteral;
    }

    // A string that was never assigned has no buffer.
    const char* name = item->definition->id.c_str();
    return name ? name : kEmptyTextLiteral;
}

enum ItemBindingValueType
{
    kItemBindingVoid = 0,
    kItemBindingInteger = 1,
    kItemBindingPoint = 6,
    kItemBindingString = 11,
    kItemBindingObject = 20,
    kItemBindingItem = 30
};
}

int Script_ItemHolder_AddItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXItemHolder* holder = stack.PopObject<CVXItemHolder>();
    if (!holder)
    {
        ReportScriptError("The function 'ItemHolder::AddItem' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        ReleaseScriptString(name);
        return 0;
    }

    CVXItem* item = CreateItemById(name->text);
    if (item)
    {
        holder->AddItem(item);
    }
    stack.Push<bool>(item != nullptr);
    ReleaseScriptString(name);
    return 0;
}

int Script_ItemHolder_count(ScriptStack& stack)
{
    CVXItemHolder* holder = stack.PopObject<CVXItemHolder>();
    if (!holder)
    {
        ReportScriptError("The function 'ItemHolder::count' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<unsigned int>(holder->GetItemCount());
    return 0;
}

int Script_ItemHolder_HasItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXItemHolder* holder = stack.PopObject<CVXItemHolder>();
    if (!holder)
    {
        ReportScriptError("The function 'ItemHolder::HasItem' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        ReleaseScriptString(name);
        return 0;
    }

    bool found = false;
    for (unsigned int index = 0; index < holder->GetItemCount(); ++index)
    {
        if (InventoryItemMatches(holder, index, name->text))
        {
            found = true;
            break;
        }
    }
    stack.Push<bool>(found);
    ReleaseScriptString(name);
    return 0;
}

int Script_ItemHolder_RemoveItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXItemHolder* holder = stack.PopObject<CVXItemHolder>();
    if (!holder)
    {
        ReportScriptError("The function 'ItemHolder::RemoveItem' called for an uninitialized or invalid object.");
        ReleaseScriptString(name);
        return 0;
    }

    for (unsigned int index = 0; index < holder->GetItemCount(); ++index)
    {
        if (InventoryItemMatches(holder, index, name->text))
        {
            holder->RemoveItemAt(index, DetachItem);
            ReleaseScriptString(name);
            return 0;
        }
    }
    ReportScriptError("ItemHolder::RemoveItem: Item %s was not found!", name->text);
    ReleaseScriptString(name);
    return 0;
}

int Script_ItemHolder_RemoveAll(ScriptStack& stack)
{
    CVXItemHolder* holder = stack.PopObject<CVXItemHolder>();
    if (!holder)
    {
        ReportScriptError("The function 'ItemHolder::RemoveAll' called for an uninitialized or invalid object.");
        return 0;
    }
    while (holder->GetItemCount() != 0)
    {
        holder->RemoveItemAt(0, RemoveItem);
    }
    return 0;
}

int RegisterItemHolderScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(&Script_ItemHolder_AddItem), "ItemHolder::AddItem",
        ScriptBoolean, 2, ScriptItemHolder, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(&Script_ItemHolder_count), "ItemHolder::count",
        ScriptInteger, 1, ScriptItemHolder);
    RegisterScriptFunction(registry, ScriptCallbackAddress(&Script_ItemHolder_HasItem), "ItemHolder::HasItem",
        ScriptBoolean, 2, ScriptItemHolder, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(&Script_ItemHolder_RemoveItem), "ItemHolder::RemoveItem",
        ScriptVoid, 2, ScriptItemHolder, ScriptText);
    RegisterScriptFunction(registry, ScriptCallbackAddress(&Script_ItemHolder_RemoveAll), "ItemHolder::RemoveAll",
        ScriptVoid, 1, ScriptItemHolder);
    return 0;
}

int Script_Obj_ExchangeItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXItem* item = stack.PopObject<CVXItem>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("ExchangeItem called for invalid object");
        ReleaseScriptString(name);
        stack.Push<bool>(false);
        return 0;
    }

    bool exchanged = false;
    CVXItem* replacement = CreateItemById(name->text);
    if (replacement)
    {
        unsigned int index = object->FindInventoryItem(item);
        if (index != ItemNotFound)
        {
            object->ReplaceInventoryItem(index, replacement);
            exchanged = true;
        }
    }
    ReleaseScriptString(name);
    stack.Push<bool>(exchanged);
    return 0;
}

int Script_Obj_AddItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("Obj::AddItem called for an uninitialized or invalid object.");
        ReleaseScriptString(name);
        stack.Push<bool>(false);
        return 0;
    }

    CVXItem* item = CreateItemById(name->text);
    if (item && object->AddItem(item))
    {
        stack.Push<bool>(true);
        object->RecalculateStats();
        ReleaseScriptString(name);
        return 0;
    }

    stack.Push<bool>(false);
    delete item;
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_GiveItem(ScriptStack& stack)
{
    CVXScriptObj* recipient = stack.PopObject<CVXScriptObj>();
    CVXItem* item = stack.PopObject<CVXItem>();
    CVXScriptObj* owner = stack.PopObject<CVXScriptObj>();
    bool transferred = false;
    if (!owner)
    {
        ReportScriptError("The function 'Obj::GiveItem' called for an uninitialized or invalid object.");
    }
    else if (owner->IsDead())
    {
        ReportScriptError("The function 'Obj::GiveItem' called for a dead object");
    }
    else if (!item)
    {
        ReportScriptError("Parameter #1 in function 'Obj::GiveItem' is uninitialized or invalid object.");
    }
    else if (!recipient)
    {
        ReportScriptError("Parameter #2 in function 'Obj::GiveItem' is uninitialized or invalid object.");
    }
    else if (recipient->IsDead())
    {
        ReportScriptError("Parameter #2 refers to dead object in function \"Obj::GiveItem\"");
    }
    else if (item->owner == owner && !recipient->IsDead())
    {
        unsigned int index = owner->FindInventoryItem(item);
        if (index != ItemNotFound)
        {
            owner->RemoveItemAt(index, DetachItem);
            if (!recipient->AddItem(item))
            {
                owner->AddItem(item);
            }
            else
            {
                NotifySelectedObjectItemRemoved(owner, item);
                NotifySelectedObjectItemAdded(recipient, item);
                transferred = true;
            }
        }
    }
    stack.Push<bool>(transferred);
    return 0;
}

int Script_Obj_OpenItemHolder(ScriptStack& stack)
{
    CVXItemHolder* holder = stack.PopObject<CVXItemHolder>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::OpenItemHolder' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::OpenItemHolder' called for a dead object");
        stack.Push<bool>(false);
        return 0;
    }
    if (!holder)
    {
        ReportScriptError("Parameter #1 in function 'Obj::OpenItemHolder' is uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    bool transferred = holder->TransferItemsTo(object) != 0;
    if (transferred)
    {
        object->PlaySoundIfVisible("ItemGotFromHolder");
    }
    stack.Push<bool>(transferred);
    return 0;
}

int Script_Obj_PutItem(ScriptStack& stack)
{
    CVXItemHolder* holder = stack.PopObject<CVXItemHolder>();
    CVXItem* item = stack.PopObject<CVXItem>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    bool stored = false;
    if (!object)
    {
        ReportScriptError("The function 'Obj::StoreItem' called for an uninitialized or invalid object.");
    }
    else if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::StoreItem' called for a dead object");
    }
    else if (!item)
    {
        ReportScriptError("Parameter #1 in function 'Obj::StoreItem' is uninitialized or invalid object.");
    }
    else if (!holder)
    {
        ReportScriptError("Parameter #2 in function 'Obj::StoreItem' is uninitialized or invalid object.");
    }
    else
    {
        unsigned int index = object->FindInventoryItem(item);
        object->RemoveItemAt(index, DetachItem);
        if (holder->AddItem(item))
        {
            NotifySelectedObjectItemRemoved(object, item);
            NotifySelectedObjectItemAdded(holder, item);
            object->PlaySoundIfVisible("ItemPutInHolder");
            stored = true;
        }
        else
        {
            object->AddItem(item);
        }
    }
    stack.Push<bool>(stored);
    return 0;
}

int Script_Obj_DropItem(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    CVXItem* item = stack.PopObject<CVXItem>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::DropItem' called for an uninitialized or invalid object.");
    }
    else if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::DropItem' called for a dead object");
    }
    else if (!item)
    {
        ReportScriptError("Parameter #1 in function 'Obj::DropItem' is uninitialized or invalid object.");
    }
    else
    {
        unsigned int index = object->FindInventoryItem(item);
        if (index != static_cast<unsigned int>(-1))
        {
            object->DropItem(static_cast<int>(index), position);
            NotifySelectedObjectItemRemoved(object, item);
            object->PlaySoundIfVisible("ItemDrop");
        }
    }
    stack.Push<bool>(false);
    return 0;
}

int Script_Obj_FindItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    CVXItem* item = nullptr;
    if (object)
    {
        unsigned int index = object->FindInventoryItemByName(name->text);
        item = object->GetItem(index);
    }
    else
    {
        ReportScriptError("The function 'Obj::FindItem' called for an uninitialized or invalid object.");
    }
    if (item)
    {
        stack.PushHandle(item->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_GetItemIndex(ScriptStack& stack)
{
    CVXItem* item = stack.PopObject<CVXItem>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!item || !object)
    {
        ReportScriptError("The function 'Obj::FindIndex' called for an uninitialized or invalid object.");
        stack.Push<int>(-1);
        return 0;
    }
    stack.Push<unsigned int>(object->FindInventoryItem(item) + 1);
    return 0;
}

int Script_Obj_RemoveItem(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (object)
    {
        int index = static_cast<int>(object->FindInventoryItemByName(name->text));
        if (index >= 0)
        {
            object->RemoveItemAt(static_cast<unsigned int>(index), RemoveInventoryItem);
        }
    }
    else
    {
        ReportScriptError("The function 'Obj::RemoveItem' called for an uninitialized or invalid object.");
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_Obj_RemoveItem_2(ScriptStack& stack)
{
    int index = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::RemoveItemIdx' called for an uninitialized or invalid object.");
        return 0;
    }
    if (index > 0 && index <= static_cast<int>(object->GetItemCount()))
    {
        object->RemoveItemAt(static_cast<unsigned int>(index - 1), RemoveInventoryItem);
    }
    return 0;
}

int Script_Obj_RemoveAllItems(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::RemoveAllItems' called for an uninitialized or invalid object.");
        return 0;
    }
    while (object->GetItemCount() != 0)
    {
        object->RemoveItemAt(0, RemoveInventoryItem);
    }
    return 0;
}

int Script_Obj_GetItem(ScriptStack& stack)
{
    int index = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    CVXItem* item = nullptr;
    if (object)
    {
        item = object->GetItem(static_cast<unsigned int>(index) - 1);
    }
    else
    {
        ReportScriptError("The function 'Obj::GetItem' called for an uninitialized or invalid object.");
    }
    if (item)
    {
        stack.PushHandle(item->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    return 0;
}

int Script_Obj_RemoveItemsOfType(ScriptStack& stack)
{
    ScriptString* typeName = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::RemoveItemsOfType' called for an uninitialized or invalid object.");
        ReleaseScriptString(typeName);
        stack.Push<int>(0);
        return 0;
    }
    int removedCount = 0;
    for (int index = static_cast<int>(object->GetItemCount()) - 1; index >= 0; --index)
    {
        CVXItem* item = object->GetItem(static_cast<unsigned int>(index));
        if (item && item->definition->id == typeName->text)
        {
            object->RemoveItemAt(static_cast<unsigned int>(index), RemoveInventoryItem);
            ++removedCount;
        }
    }
    stack.Push<int>(removedCount);
    ReleaseScriptString(typeName);
    return 0;
}

int Script_Obj_item_count(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::item_count' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<unsigned int>(object->GetItemCount());
    return 0;
}

int Script_Obj_max_items(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::max_items' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<unsigned int>(object->GetItemCapacity());
    return 0;
}

int Script_Item_IsValid(ScriptStack& stack)
{
    CHandleObject* object = stack.PopObject<CHandleObject>();
    stack.Push<bool>(object != nullptr);
    return 0;
}

int Script_ItemUsed(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    CObject* currentObject = g_currentScriptObject;
    ItemScriptContext* context = currentObject
        ? static_cast<ItemScriptContext*>(currentObject->CastTo(kScriptableClassToken)) : nullptr;
    if (!context)
    {
        ReportScriptError("Function item used called in object that is not item");
        return 0;
    }
    CVXItem* item = static_cast<CVXItem*>(ResolveHandle(context->itemHandle));
    if (item)
    {
        item->remainingUses = static_cast<int>(
            static_cast<unsigned int>(item->remainingUses) - static_cast<unsigned int>(amount));
        if (item->remainingUses <= 0)
        {
            delete item;
        }
    }
    return 0;
}

int Script_GetUseCount(ScriptStack& stack)
{
    CObject* currentObject = g_currentScriptObject;
    ItemScriptContext* context = currentObject
        ? static_cast<ItemScriptContext*>(currentObject->CastTo(kScriptableClassToken)) : nullptr;
    if (context)
    {
        CVXItem* item = static_cast<CVXItem*>(ResolveHandle(context->itemHandle));
        if (item)
        {
            stack.Push<int>(item->remainingUses);
            return 0;
        }
    }
    ReportScriptError("Function GetUseCount called in object that is not item");
    stack.Push<int>(0);
    return 0;
}

int Script_Item_use_count(ScriptStack& stack)
{
    CVXItem* reference = stack.PopObject<CVXItem>();
    if (!reference)
    {
        ReportScriptError("The function 'Item::GetUseCount' called for an uninitialized or invalid object.");
        stack.Push<int>(-1);
        return 0;
    }
    CVXItem* item = static_cast<CVXItem*>(ResolveHandle(static_cast<unsigned short>(reference->Handle)));
    if (!item)
    {
        ReportScriptError("The function 'Item::GetUseCount' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.Push<int>(item->remainingUses);
    return 0;
}

int Script_SetUseCount(ScriptStack& stack)
{
    int useCount = stack.Pop<int>();
    CObject* object = g_currentScriptObject;
    ItemScriptContext* context = object
        ? static_cast<ItemScriptContext*>(object->CastTo(kScriptableClassToken)) : nullptr;
    if (!context)
    {
        ReportScriptError("Function SetUseCount count called in object that is not item");
        return 0;
    }
    CVXItem* item = static_cast<CVXItem*>(ResolveHandle(context->itemHandle));
    if (!item)
    {
        ReportScriptError("Function SetUseCount called in object that is not item");
        return 0;
    }
    item->remainingUses = useCount;
    return 0;
}

int Script_Item_SetUseCount(ScriptStack& stack)
{
    int useCount = stack.Pop<int>();
    CHandleObject* reference = stack.PopObject<CHandleObject>();
    CVXItem* item = reference ? static_cast<CVXItem*>(ResolveHandle(
        static_cast<unsigned short>(reference->Handle))) : nullptr;
    if (!item)
    {
        ReportScriptError("The function 'Item::SetUseCount' called for an uninitialized or invalid object.");
        return 0;
    }
    item->remainingUses = useCount;
    return 0;
}

int Script_Item_name(ScriptStack& stack)
{
    const char* name = GetItemName(stack.PopObject<CHandleObject>());
    stack.Push(CreateScriptString(name));
    stack.PushCleanupRecord(kStringValueType);
    return 0;
}

int Script_Item_Use(ScriptStack& stack)
{
    CHandleObject* reference = stack.PopObject<CHandleObject>();
    CVXItem* item = reference ? static_cast<CVXItem*>(ResolveHandle(
        static_cast<unsigned short>(reference->Handle))) : nullptr;
    if (!item)
    {
        ReportScriptError("The function 'Item::Use' called for an uninitialized or invalid object.");
        return 0;
    }
    if (item->Use())
        ReportScriptError("Item::Use failed");
    return 0;
}

int Script_Item_Use_2(ScriptStack& stack)
{
    CHandleObject* target = stack.PopObject<CHandleObject>();
    CHandleObject* reference = stack.PopObject<CHandleObject>();
    if (!target)
        ReportScriptError("Invalid target for Item::Use");
    CVXItem* item = reference ? static_cast<CVXItem*>(ResolveHandle(
        static_cast<unsigned short>(reference->Handle))) : nullptr;
    if (!item)
    {
        ReportScriptError("The function 'Item::Use' called for an uninitialized or invalid object.");
        return 0;
    }
    if (item->UseOnObject(static_cast<unsigned short>(target->Handle)))
        ReportScriptError("Item::Use failed");
    return 0;
}

int Script_Item_Use_3(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    CHandleObject* reference = stack.PopObject<CHandleObject>();
    const Rect32& bounds = g_world->bounds;
    if (target.x < bounds.left)
        target.x = bounds.left;
    if (target.x > bounds.right)
        target.x = bounds.right;
    if (target.y < bounds.top)
        target.y = bounds.top;
    if (target.y > bounds.bottom)
        target.y = bounds.bottom;
    CVXItem* item = reference ? static_cast<CVXItem*>(ResolveHandle(
        static_cast<unsigned short>(reference->Handle))) : nullptr;
    if (!item)
    {
        ReportScriptError("The function 'Item::Use' called for an uninitialized or invalid object.");
        return 0;
    }
    if (item->UseAtPoint(target.x, target.y))
        ReportScriptError("Item::Use failed");
    return 0;
}

int Script_GetThis(ScriptStack& stack)
{
    CObject* object = g_currentScriptObject;
    ItemScriptContext* context = object
        ? static_cast<ItemScriptContext*>(object->CastTo(kScriptableClassToken)) : nullptr;
    if (!context)
    {
        ReportScriptError("Function GetThis(item) called in object that is not item");
        return 0;
    }
    if (!ResolveHandle(context->itemHandle))
    {
        ReportScriptError("Function GetThis called in object that is not item");
        stack.PushNullObject();
        return 0;
    }
    stack.PushHandle(context->itemHandle);
    return 0;
}

int RegisterItemScriptFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterFunction(Script_ItemUsed, "ItemUsed", kItemBindingVoid, 1, kItemBindingInteger);
    registry->RegisterFunction(Script_GetUseCount, "GetUseCount", kItemBindingInteger, 0);
    registry->RegisterFunction(Script_Item_use_count, "Item::use_count", kItemBindingInteger, 1, kItemBindingItem);
    registry->RegisterFunction(Script_Item_name, "Item::name", kItemBindingString, 1, kItemBindingItem);
    registry->RegisterFunction(Script_Item_Use, "Item::Use", kItemBindingVoid, 1, kItemBindingItem);
    registry->RegisterFunction(
        Script_Item_Use_2, "Item::Use", kItemBindingVoid, 2, kItemBindingItem, kItemBindingObject);
    registry->RegisterFunction(
        Script_Item_Use_3, "Item::Use", kItemBindingVoid, 2, kItemBindingItem, kItemBindingPoint);
    registry->RegisterFunction(Script_GetThis, "GetThis", kItemBindingItem, 0);
    return 0;
}
