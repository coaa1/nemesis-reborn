#pragma once

class CVXScriptable;
class ScriptBindingRegistry;
class ScriptStack;

int Script_ItemHolder_AddItem(ScriptStack& stack);
int Script_ItemHolder_count(ScriptStack& stack);
int Script_ItemHolder_HasItem(ScriptStack& stack);
int Script_ItemHolder_RemoveItem(ScriptStack& stack);
int Script_ItemHolder_RemoveAll(ScriptStack& stack);
int RegisterItemHolderScriptFunctions(ScriptBindingRegistry* registry);
int Script_Obj_ExchangeItem(ScriptStack& stack);
int Script_Obj_AddItem(ScriptStack& stack);
int Script_Obj_GiveItem(ScriptStack& stack);
int Script_Obj_OpenItemHolder(ScriptStack& stack);
int Script_Obj_PutItem(ScriptStack& stack);
int Script_Obj_DropItem(ScriptStack& stack);
int Script_Obj_FindItem(ScriptStack& stack);
int Script_Obj_GetItemIndex(ScriptStack& stack);
int Script_Obj_RemoveItem(ScriptStack& stack);
int Script_Obj_RemoveItem_2(ScriptStack& stack);
int Script_Obj_RemoveAllItems(ScriptStack& stack);
int Script_Obj_GetItem(ScriptStack& stack);
int Script_Obj_RemoveItemsOfType(ScriptStack& stack);
int Script_Obj_item_count(ScriptStack& stack);
int Script_Obj_max_items(ScriptStack& stack);
int Script_Item_IsValid(ScriptStack& stack);
int Script_ItemUsed(ScriptStack& stack);
int Script_GetUseCount(ScriptStack& stack);
int Script_Item_use_count(ScriptStack& stack);
int Script_SetUseCount(ScriptStack& stack);
int Script_Item_SetUseCount(ScriptStack& stack);
int Script_Item_name(ScriptStack& stack);
int Script_Item_Use(ScriptStack& stack);
int Script_Item_Use_2(ScriptStack& stack);
int Script_Item_Use_3(ScriptStack& stack);
int Script_GetThis(ScriptStack& stack);
int RegisterItemScriptFunctions(ScriptBindingRegistry* registry);

extern const char* const kScriptableClassToken;
extern CVXScriptable* g_currentScriptObject;
