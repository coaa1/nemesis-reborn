# Compiler gaps

These functions have readable source, but a modern compiler cannot produce the machine code Visual C++ 6 generated for them, so they could not be shown to behave exactly like the original. Their source stands in the module files, marked `// Compiler gap`. The game keeps running the original machine code for each of them.

53 functions:

| Address | Function | Module |
|---|---|---|
| 00405580 | LogFormattedWithContinuationPrefix | base/Logger |
| 0041eba0 | CMemoryDC::IgnoreTenDrawingArguments | graphics/MemoryDC |
| 0041feb0 | TaggedRecordQueue::~TaggedRecordQueue | base/TaggedRecordQueue |
| 00439520 | DrawAndMeasureWideText | graphics/Font |
| 0043f950 | LoadUIImgButtonFromProperties | ui/ControlDefinitionLoader |
| 00457e90 | BuildMiniMapFromTerrainAndObjects | ui/MinimapTerrainRenderer |
| 0045c520 | EntityNameNormalizer::Normalize | world/EntityShrinker |
| 00477910 | TerrainView::UpdateTerrainAnimation | world/TerrainView |
| 00489b60 | CVXPersistStreamLoad::SerializeObject | resource/PersistStream |
| 004a0b10 | TranslationTable::ParseTag | resource/TranslationTable |
| 004a30b0 | SmartPathNode::Persist | world/SmartPathGraph |
| 004c2740 | PersistTaggedObjectPointerSequence | resource/PersistStream |
| 0050c4e0 | CVXShip::CVXShip | game/Ship |
| 005218f0 | GenerateRandomMapFromString | world/RandomMapGenerator |
| 00542810 | World::~World | world/World |
| 005570a0 | PersistFormations | game/Formation |
| 00557520 | FormationDefinition::FormationDefinition | game/FormationLibrary |
| 005579a0 | FormationLibrary::FormationLibrary | game/FormationLibrary |
| 0055c690 | CCmdRegistry::ParseTag | game/CommandRegistry |
| 0056afa0 | CommandBuckets::CommandBuckets | game/CommandPump |
| 005761c0 | CVXGameAdv::CapturePartyAndApplyTransfer | game/AdventureGame |
| 005768b0 | CVXPartyList::CVXPartyList | game/Party |
| 0057da20 | CVXBasicGame::SerializeGameState | ui/BasicGame |
| 0058a2f0 | SaveScreenshotPreview | ui/SaveGameDialog |
| 00593460 | CVXSequenceManager::EndTag | engine/Sequence |
| 00596210 | TranslationDateLog::TranslationDateLog | resource/TranslationTable |
| 00597160 | UserInput::UserInput | ui/UserInput |
| 005ac100 | ClassPairValueTable::ClassPairValueTable | game/CombatBonusTable |
| 005aee20 | CVXCFBMan::~CVXCFBMan | game/CFBManager |
| 005b26a0 | InitializeGlobalSpellConfiguration | game/GlobalSpells |
| 005bbcf0 | MapNoteCollection::SaveXml | game/MapNotes |
| 005c47f0 | PlayerSelection::PlayerSelection | game/PlayerState |
| 005c9740 | PlayerGameStatistics::Serialize | game/PlayerStatistics |
| 005d38c0 | ScriptClassDefinition::ScriptClassDefinition | game/ScriptClass |
| 005e9450 | ScriptStringMap::ScriptStringMap | engine/ScriptArrays |
| 005f8fb0 | ScriptBindingRegistry::SetScriptBindingByteForKey | engine/ScriptRegistry |
| 005f92d0 | ScriptInterpreter::Construct | engine/ScriptInterpreter |
| 0060aeb0 | Script_EnvWriteInt_4 | game/ScriptEnvironment |
| 0060c800 | AdventureSettingsDialog::Initialize | editor/GameProperties |
| 00610710 | ConversationEditor::SaveAsNewConversation | editor/ConversationEditor |
| 0061aac0 | ItemTypePropertiesDialog::Refresh | editor/ItemDefinitionEditor |
| 0061be80 | ItemTypePropertiesDialog::CreateCustomItemDefinition | editor/ItemDefinitionEditor |
| 0063a190 | InitializeEditorTools | editor/MapToolsDialog |
| 0064fe40 | BuildingImportDialog::BuildTemporaryEntity | editor/BuildingImportDialog |
| 006707b0 | CVXUIAdventureMenu::Initialize | ui/AdventureMenu |
| 00677600 | CVXUIMultiplayerGame::PopulateAIProfileList | ui/MultiplayerLobby |
| 00681b00 | PopulateProfileStatistics | ui/ProfileMenu |
| 0069f960 | LoadGameDialog::LoadGameDialog | ui/LoadGameDialog |
| 006b4160 | UpdateAIUnitPosition | game/Unit |
| 006d9300 | ArmySquad::Persist | game/ArmySquad |
| 006d9680 | ArmySquad::UpdateSight | game/ArmySquad |
| 006dd2b0 | PersistStringIntegerProperties | game/Party |
| 006eeb00 | ShutdownApplicationSubsystems | app/Application |
