# Compiler gaps

These functions have readable source, but a modern compiler cannot produce the machine code Visual C++ 6 generated for them, so they could not be shown to behave exactly like the original. Their source stands in the module files, marked `// Compiler gap`. The game keeps running the original machine code for each of them.

21 functions:

| Address | Function | Module |
|---|---|---|
| 0041eba0 | CMemoryDC::IgnoreTenDrawingArguments | graphics/MemoryDC |
| 0041feb0 | TaggedRecordQueue::~TaggedRecordQueue | base/TaggedRecordQueue |
| 0043f950 | LoadUIImgButtonFromProperties | ui/ControlDefinitionLoader |
| 00457e90 | BuildMiniMapFromTerrainAndObjects | ui/MinimapTerrainRenderer |
| 00477910 | TerrainView::UpdateTerrainAnimation | world/TerrainView |
| 004a0b10 | TranslationTable::ParseTag | resource/TranslationTable |
| 0050c4e0 | CVXShip::CVXShip | game/Ship |
| 005218f0 | GenerateRandomMapFromString | world/RandomMapGenerator |
| 00542810 | World::~World | world/World |
| 0055c690 | CCmdRegistry::ParseTag | game/CommandRegistry |
| 0056afa0 | CommandBuckets::CommandBuckets | game/CommandPump |
| 005761c0 | CVXGameAdv::CapturePartyAndApplyTransfer | game/AdventureGame |
| 00593460 | CVXSequenceManager::EndTag | engine/Sequence |
| 005f92d0 | ScriptInterpreter::Construct | engine/ScriptInterpreter |
| 0063a190 | InitializeEditorTools | editor/MapToolsDialog |
| 0064fe40 | BuildingImportDialog::BuildTemporaryEntity | editor/BuildingImportDialog |
| 0065bfb0 | ExportObjectNameTranslationTemplate | editor/TranslationExport |
| 006707b0 | CVXUIAdventureMenu::Initialize | ui/AdventureMenu |
| 0069f960 | LoadGameDialog::LoadGameDialog | ui/LoadGameDialog |
| 006d9680 | ArmySquad::UpdateSight | game/ArmySquad |
| 006e4490 | PersistGaikaRegion | game/Gaika |
