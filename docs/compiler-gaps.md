# Compiler gaps

These functions have readable source, but a modern compiler cannot produce the machine code Visual C++ 6 generated for them, so they could not be shown to behave exactly like the original. Their source stands in the module files, marked `// Compiler gap`. The game keeps running the original machine code for each of them.

4 functions:

| Address | Function | Module |
|---|---|---|
| 00403100 | IndexedResourceReader::LayoutText | resource/IndexedResourceReader |
| 0058eea0 | GenerateAIPlayerName | game/GameSettings |
| 005bfb90 | ActiveNoteCollection::GiveNote | game/MapNotes |
| 005f92d0 | ScriptInterpreter::Construct | engine/ScriptInterpreter |
