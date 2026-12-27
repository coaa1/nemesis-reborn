# Compiler gaps

These functions have readable source, but a modern compiler cannot produce the machine code Visual C++ 6 generated for them, so they could not be shown to behave exactly like the original. Their source stands in the module files, marked `// Compiler gap`. The game keeps running the original machine code for each of them.

12 functions:

| Address | Function | Module |
|---|---|---|
| 0041feb0 | TaggedRecordQueue::~TaggedRecordQueue | base/TaggedRecordQueue |
| 004a0b10 | TranslationTable::ParseTag | resource/TranslationTable |
| 005218f0 | GenerateRandomMapFromString | world/RandomMapGenerator |
| 005405a0 | CVXMapObj::Persist | world/MapObject |
| 00542810 | World::~World | world/World |
| 0055c690 | CCmdRegistry::ParseTag | game/CommandRegistry |
| 00593460 | CVXSequenceManager::EndTag | engine/Sequence |
| 005f92d0 | ScriptInterpreter::Construct | engine/ScriptInterpreter |
| 0065bfb0 | ExportObjectNameTranslationTemplate | editor/TranslationExport |
| 00690a20 | PopulateRandomMapTemplateList | ui/RandomMapSetupDialog |
| 0069f960 | LoadGameDialog::LoadGameDialog | ui/LoadGameDialog |
| 006d9680 | ArmySquad::UpdateSight | game/ArmySquad |
