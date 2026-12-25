#include "game/ItemDefinitionLibrary.h"

#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/ConversationEditor.h"
#include "editor/ItemDefinitionEditor.h"
#include "game/Item.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "graphics/Bitmap.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MultiplayerLobby.h"
#include "world/MapFileCodec.h"

#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const unsigned int InvalidDefinitionIndex = static_cast<unsigned int>(-1);
const unsigned int kItemScriptCount = 9;
const unsigned int kTranslationTemplateBufferSize = 2048;
constexpr unsigned int kScriptFilePrefixLength = 7;
constexpr unsigned int kItemAttributeScratchCount = 4;
constexpr unsigned int kImportantTextScratchIndex = 1;

struct ItemScriptDescription
{
    const char* attribute;

    const char* signature;
};

const ItemScriptDescription kItemScripts[kItemScriptCount] =
{
    {"use_script", "void, Obj owner"},
    {"location_script", "void, Obj owner, point target"},
    {"object_script", "void, Obj owner, Obj target"},
    {"kill_script", "void, Obj owner, Obj victim"},
    {"die_script", "void, Obj owner"},
    {"attachedkill_script", "void, Obj owner, Obj attached, Obj victim"},
    {"attacheddie_script", "void, Obj owner, Obj attached"},
    {"equip_script", "void, Obj owner"},
    {"remove_script", "void, Obj owner"}
};

stl::string& GetItemScript(ItemScripts& scripts, unsigned int scriptIndex)
{
    stl::string* scriptTexts[kItemScriptCount] =
    {
        &scripts.use,
        &scripts.useAtPoint,
        &scripts.useOnObject,
        &scripts.target,
        &scripts.ownerDeath,
        &scripts.twoObjects,
        &scripts.targetedUse,
        &scripts.add,
        &scripts.remove
    };
    return *scriptTexts[scriptIndex];
}

Logger* GetItemLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

template <typename... Arguments>
static void LogItemError(const char* format, Arguments... arguments)
{
    if (!GetItemLogger()->reportInvalidThread)
    {
        return;
    }
    LogFormatted(GetItemLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetItemLogger(), format, arguments...);
}

stl::string DecodeItemAttribute(const XmlAttribute& attribute)
{
    return stl::string(UnescapeXmlText(attribute.value).c_str());
}

int DecodeItemInteger(const XmlAttribute& attribute)
{
    const stl::string text = DecodeItemAttribute(attribute);
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text.c_str()));
}

void ParseItemAttribute(ItemDefinition& definition, const XmlAttribute& attribute, stl::string& important)
{
    struct TextAttribute
    {
        const char* name;
        stl::string* destination;
    };
    const TextAttribute textAttributes[] =
    {
        {"id", &definition.id},
        {"image", &definition.image},
        {"sound", &definition.sound},
        {"description", &definition.description}
    };
    for (const TextAttribute& entry : textAttributes)
    {
        if (stricmp(attribute.name, entry.name) == 0)
        {
            *entry.destination = DecodeItemAttribute(attribute).c_str();
            return;
        }
    }

    if (stricmp(attribute.name, "level") == 0)
    {
        definition.level = DecodeItemInteger(attribute);
        return;
    }
    if (stricmp(attribute.name, "usecount") == 0)
    {
        definition.initialUses = DecodeItemInteger(attribute);
        return;
    }
    for (unsigned int scriptIndex = 0; scriptIndex < kItemScriptCount; ++scriptIndex)
    {
        if (stricmp(attribute.name, kItemScripts[scriptIndex].attribute) == 0)
        {
            GetItemScript(definition.scripts, scriptIndex) = DecodeItemAttribute(attribute).c_str();
            return;
        }
    }
    if (stricmp(attribute.name, "important") == 0)
    {
        important = DecodeItemAttribute(attribute).c_str();
        return;
    }
    if (stricmp(attribute.name, "cursed") == 0)
    {
        definition.auxiliaryValue = DecodeItemInteger(attribute);
    }
}

void ParseItemBonus(ItemDefinition& definition, const XmlAttribute& attribute)
{
    struct BonusAttribute
    {
        const char* name;
        int* destination;
    };
    const BonusAttribute bonuses[] =
    {
        {"health", &definition.healthBonus},
        {"attack", &definition.minAttackBonus},
        {"maxattack", &definition.maxAttackBonus},
        {"defense_slash", &definition.meleeDefenseBonus},
        {"defense_pierce", &definition.rangedDefenseBonus},
        {"level", &definition.levelBonus},
        {"experience", &definition.experienceBonus}
    };
    for (const BonusAttribute& bonus : bonuses)
    {
        if (stricmp(attribute.name, bonus.name) == 0)
        {
            *bonus.destination = DecodeItemInteger(attribute);
            return;
        }
    }
}

void CompileItemScripts(ItemDefinitionLibrary& library)
{
    for (unsigned int scriptIndex = 0; scriptIndex < kItemScriptCount; ++scriptIndex)
    {
        stl::string& script = GetItemScript(library.currentDefinition->scripts, scriptIndex);
        if (script.empty())
        {
            continue;
        }

        const short prefixComparison =
            static_cast<short>(CompareStringPrefixIgnoreCase(script.c_str(), "file://", kScriptFilePrefixLength));
        if (prefixComparison == 0)
        {
            const stl::string filename(script.c_str() + kScriptFilePrefixLength);
            char* fileText = LoadFileToBuffer(filename.c_str(), 0, nullptr);
            if (!fileText)
            {
                LogItemError("(ITEM SCRIPTS) ERROR LOADING FILE: %s\n", filename.c_str());
                GetItemScript(library.currentDefinition->scripts, scriptIndex).clear();
                continue;
            }
            GetItemScript(library.currentDefinition->scripts, scriptIndex) = fileText;
            GetMemoryPool()->Free(fileText);
        }
        else
        {
            GetItemScript(library.currentDefinition->scripts, scriptIndex) = script.c_str();
        }

        char message[1024];
        sprintf(message, "\r\nNow compiling script for item '%s'...\r\n", library.currentDefinition->id.c_str());
        if (g_scriptCompilationOutput)
        {
            g_scriptCompilationOutput->Write(message, strlen(message), nullptr);
        }

        char scriptName[1024];
        sprintf(scriptName, "itemscript [%d][%s]", scriptIndex, library.currentDefinition->id.c_str());
        const char* source = GetItemScript(library.currentDefinition->scripts, scriptIndex).c_str();
        if (!g_scriptLibrary->CompileScript(scriptName, source, kItemScripts[scriptIndex].signature, 1))
        {
            library.currentDefinition->flags |= 1u << scriptIndex;
        }
        else
        {
            LogItemError("Compilation failed for script %s", scriptName);
        }
    }
}

const int kCreateForWriting = 15;
const unsigned int kTableDepth = 1;
const unsigned int kEntryDepth = kTableDepth + 1;

bool IsTag(const char* name, const char* expected)
{
    return CompareStrings(reinterpret_cast<const unsigned char*>(name),
                          reinterpret_cast<const unsigned char*>(expected)) == 0;
}

// Writes one XML element line by line; every step returns the file's error, or null.
class XmlElementWriter
{
public:
    XmlElementWriter(CFile* file, const char* tag, unsigned int depth)
        : file(file), tag(tag), elementName(tag), depth(depth)
    {
    }

    const char* WriteOpeningTag()
    {
        const char* error = WriteIndentation(depth);
        return error ? error : WriteTag("<%s>\r\n");
    }

    const char* WriteClosingTag()
    {
        const char* error = WriteIndentation(depth);
        return error ? error : WriteTag("</%s>\r\n");
    }

    const char* BeginAttributes()
    {
        const char* error = WriteIndentation(depth);
        return error ? error : WriteTag("<%s");
    }

    const char* WriteAttribute(const char* name, const char* value)
    {
        sprintf(line, "\r\n");
        if (const char* error = WriteLine())
        {
            return error;
        }
        if (const char* error = WriteIndentation(depth + 1))
        {
            return error;
        }
        sprintf(line, "%s", value);
        sprintf(line, "%s=\"%s\"", name, EscapeXmlText(line).c_str());
        return WriteLine();
    }

    const char* EndAttributes()
    {
        return WriteTag("/>\r\n");
    }

private:
    const char* WriteLine()
    {
        return file->Write(line, strlen(line), 0);
    }

    const char* WriteTag(const char* format)
    {
        const int length = sprintf(line, format, tag);
        return file->Write(line, length, 0);
    }

    const char* WriteIndentation(unsigned int tabCount)
    {
        memset(line, '\t', tabCount);
        return file->Write(line, tabCount, 0);
    }

    CFile* file;
    const char* tag;
    stl::string elementName;   // Not printed: tags are written straight from the literal.
    unsigned int depth;
    char line[2048];
};

const char* WriteUntranslatedEntry(CFile* file, const char* text)
{
    XmlElementWriter entry(file, g_translationEntryTag, kEntryDepth);
    if (const char* error = entry.BeginAttributes())
    {
        return error;
    }
    if (const char* error = entry.WriteAttribute("text", text))
    {
        return error;
    }
    if (const char* error = entry.WriteAttribute("result", ""))
    {
        return error;
    }
    return entry.EndAttributes();
}

const char* WriteTranslationTemplate(CFile* file, ItemDefinition** begin, ItemDefinition** end)
{
    XmlElementWriter table(file, g_translationTableTag, kTableDepth);
    if (const char* error = table.WriteOpeningTag())
    {
        return error;
    }
    for (ItemDefinition** definition = begin; definition != end; ++definition)
    {
        if (const char* error = WriteUntranslatedEntry(file, (*definition)->id.c_str()))
        {
            return error;
        }
        if (const char* error = WriteUntranslatedEntry(file, (*definition)->description.c_str()))
        {
            return error;
        }
    }
    return table.WriteClosingTag();
}

const unsigned int kXmlLineBufferSize = 2048;

enum ItemXmlDepth
{
    kItemsDepth = 1,
    kItemDepth = 2,
    kItemAttributeDepth = 3,
    kBonusDepth = 3,
    kBonusAttributeDepth = 4
};

// An element being written; it keeps a copy of its tag name for as long as it is open.
struct ItemXmlElement
{
    explicit ItemXmlElement(const char* tagName) : tagName(tagName), ownedTagName(tagName)
    {
    }

    const char* tagName;
    stl::string ownedTagName;
};

// Writes indented XML into one line buffer; the first error is kept and turns every later call into a no-op.
class ItemXmlWriter
{
public:
    explicit ItemXmlWriter(CFile* output) : output(output), error(nullptr)
    {
    }

    const char* Error() const
    {
        return error;
    }

    void Indent(unsigned int depth)
    {
        if (!error)
        {
            memset(buffer, '\t', depth);
            Write(depth);
        }
    }

    void WriteTag(const char* format, const ItemXmlElement& element)
    {
        if (!error)
        {
            Write(sprintf(buffer, format, element.tagName));
        }
    }

    void WriteText(const char* text)
    {
        if (!error)
        {
            Write(sprintf(buffer, text));
        }
    }

    void EndLine()
    {
        if (!error)
        {
            sprintf(buffer, "\r\n");
            Write(strlen(buffer));
        }
    }

    // The opening of an element whose attributes follow on lines of their own.
    void OpenElement(const ItemXmlElement& element, unsigned int depth)
    {
        Indent(depth);
        WriteTag("<%s", element);
        EndLine();
    }

    void WriteAttribute(const char* attributeName, const stl::string& value, unsigned int depth)
    {
        Indent(depth);
        if (!error)
        {
            sprintf(buffer, "%s", value.c_str());
            WriteEscapedAttribute(attributeName);
        }
    }

    void WriteAttribute(const char* attributeName, int value, unsigned int depth)
    {
        Indent(depth);
        if (!error)
        {
            sprintf(buffer, "%d", value);
            WriteEscapedAttribute(attributeName);
        }
    }

    void WriteYesNoAttribute(const char* attributeName, bool value, unsigned int depth)
    {
        Indent(depth);
        if (!error)
        {
            {
                const stl::string text(value ? "yes" : "no");
                sprintf(buffer, "%s", text.c_str());
            }
            WriteEscapedAttribute(attributeName);
        }
    }

    void WriteAttributeLine(const char* attributeName, const stl::string& value, unsigned int depth)
    {
        WriteAttribute(attributeName, value, depth);
        EndLine();
    }

    void WriteAttributeLine(const char* attributeName, int value, unsigned int depth)
    {
        WriteAttribute(attributeName, value, depth);
        EndLine();
    }

private:
    void Write(unsigned int length)
    {
        error = output->Write(buffer, length, nullptr);
    }

    // The unescaped value is expected in the buffer.
    void WriteEscapedAttribute(const char* attributeName)
    {
        sprintf(buffer, "%s=\"%s\"", attributeName, EscapeXmlText(buffer).c_str());
        Write(strlen(buffer));
    }

    CFile* output;
    const char* error;
    char buffer[kXmlLineBufferSize];
};

void WriteItemBonus(ItemXmlWriter& writer, const ItemDefinition& item)
{
    const ItemXmlElement bonus("bonus");
    writer.OpenElement(bonus, kBonusDepth);
    writer.WriteAttributeLine("health", item.healthBonus, kBonusAttributeDepth);
    writer.WriteAttributeLine("attack", item.minAttackBonus, kBonusAttributeDepth);
    writer.WriteAttributeLine("maxattack", item.maxAttackBonus, kBonusAttributeDepth);
    writer.WriteAttributeLine("defense_slash", item.meleeDefenseBonus, kBonusAttributeDepth);
    writer.WriteAttributeLine("defense_pierce", item.rangedDefenseBonus, kBonusAttributeDepth);
    writer.WriteAttributeLine("level", item.levelBonus, kBonusAttributeDepth);
    writer.WriteAttribute("experience", item.experienceBonus, kBonusAttributeDepth);
    writer.WriteTag("/>\r\n", bonus);
}

void WriteItem(ItemXmlWriter& writer, const ItemDefinition& item)
{
    const ItemXmlElement element("item");
    writer.OpenElement(element, kItemDepth);
    writer.WriteAttributeLine("id", item.id, kItemAttributeDepth);
    writer.WriteAttributeLine("image", item.image, kItemAttributeDepth);
    writer.WriteAttributeLine("sound", item.sound, kItemAttributeDepth);
    writer.WriteAttributeLine("level", item.level, kItemAttributeDepth);
    writer.WriteAttributeLine("description", item.description, kItemAttributeDepth);
    writer.WriteAttributeLine("usecount", item.initialUses, kItemAttributeDepth);
    writer.WriteAttributeLine("use_script", item.scripts.use, kItemAttributeDepth);
    writer.WriteAttributeLine("location_script", item.scripts.useAtPoint, kItemAttributeDepth);
    writer.WriteAttributeLine("object_script", item.scripts.useOnObject, kItemAttributeDepth);
    writer.WriteAttributeLine("kill_script", item.scripts.target, kItemAttributeDepth);
    writer.WriteAttributeLine("die_script", item.scripts.ownerDeath, kItemAttributeDepth);
    writer.WriteAttributeLine("attachedkill_script", item.scripts.twoObjects, kItemAttributeDepth);
    writer.WriteAttributeLine("attacheddie_script", item.scripts.targetedUse, kItemAttributeDepth);
    writer.WriteAttributeLine("equip_script", item.scripts.add, kItemAttributeDepth);
    writer.WriteAttributeLine("remove_script", item.scripts.remove, kItemAttributeDepth);
    writer.WriteYesNoAttribute("important", item.retainedWhenDropped != 0, kItemAttributeDepth);
    writer.EndLine();
    writer.WriteAttribute("cursed", static_cast<int>(item.auxiliaryValue), kItemAttributeDepth);
    writer.WriteText(">\r\n");
    if (writer.Error())
    {
        return;
    }

    WriteItemBonus(writer, item);
    writer.Indent(kItemDepth);
    writer.WriteTag("</%s>\r\n", element);
}

int FindDefinitionIndex(const ItemDefinitionLibrary& library, const char* id)
{
    int index = 0;
    for (ItemDefinition* const* current = library.definitionsBegin; current != library.definitionsEnd; ++current)
    {
        if (CompareStrings(reinterpret_cast<const unsigned char*>((*current)->id.c_str()),
                           reinterpret_cast<const unsigned char*>(id)) == 0)
        {
            return index;
        }
        ++index;
    }
    return -1;
}
}

ItemDefinition::ItemDefinition()
    : image_24(nullptr),
      level(0),
      healthBonus(0),
      maxAttackBonus(0),
      minAttackBonus(0),
      meleeDefenseBonus(0),
      rangedDefenseBonus(0),
      levelBonus(0),
      experienceBonus(0),
      initialUses(0),
      retainedWhenDropped(0),
      auxiliaryValue(0),
      absentFromOtherLibrary(1),
      index(InvalidDefinitionIndex),
      flags(0),
      trailingValue(0)
{
}

ItemDefinitionLibrary::ItemDefinitionLibrary()
    : XmlTagHandler(), definitionsBegin(nullptr), definitionsEnd(nullptr), definitionsCapacityEnd(nullptr),
      insideItem(0), insideBonus(0), currentDefinition(nullptr), translations(nullptr)
{
}

ItemDefinitionLibrary::~ItemDefinitionLibrary()
{
    for (ItemDefinition** entry = definitionsBegin; entry != definitionsEnd; ++entry)
    {
        delete *entry;
    }
    definitionsEnd = definitionsBegin;
    delete translations;
    delete currentDefinition;
    currentDefinition = nullptr;
    if (definitionsBegin)
    {
        stl::allocator<ItemDefinition*>().deallocate(definitionsBegin, definitionsCapacityEnd - definitionsBegin);
    }
}

const char* ItemDefinitionLibrary::ParseTag(unsigned int context, void* element)
{
    const XmlElement& tag = *static_cast<XmlElement*>(element);
    if (stricmp(tag.name, "items") == 0)
    {
        return nullptr;
    }

    if (stricmp(tag.name, "item") == 0)
    {
        if (insideItem)
        {
            LogItemError("Nested Item tags not allowed!!!");
            return nullptr;
        }

        insideItem = 1;
        delete currentDefinition;
        currentDefinition = nullptr;
        currentDefinition = new ItemDefinition;
        currentDefinition->trailingValue = translations;

        stl::string attributeScratch[kItemAttributeScratchCount];
        stl::string& important = attributeScratch[kImportantTextScratchIndex];
        for (unsigned int attributeIndex = 0; attributeIndex < tag.attributeCount; ++attributeIndex)
        {
            ParseItemAttribute(*currentDefinition, tag.attributes[attributeIndex], important);
        }

        if (translations || this == g_defaultItemDefinitions)
        {
            TranslationTable* localization = translations ? translations : g_gameLocalization;
            currentDefinition->description =
                localization->TranslateNoteText(currentDefinition->description, stl::string());
        }

        CompileItemScripts(*this);
        currentDefinition->retainedWhenDropped =
            CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(important.c_str()),
                reinterpret_cast<const unsigned char*>("yes")) == 0;

        const char* imageError;
        currentDefinition->image_24 = AcquireSharedBitmap(currentDefinition->image.c_str(), &imageError);
        if (imageError)
        {
            LogItemError("can't load Item image");
        }
        return nullptr;
    }

    if (stricmp(tag.name, "bonus") == 0)
    {
        if (insideBonus)
        {
            LogItemError("nested bonus tags not allowed!");
            return nullptr;
        }
        if (!insideItem)
        {
            LogItemError("bonus tags can occur only inside Item tags!");
            return nullptr;
        }

        insideBonus = 1;
        for (unsigned int attributeIndex = 0; attributeIndex < tag.attributeCount; ++attributeIndex)
        {
            ParseItemBonus(*currentDefinition, tag.attributes[attributeIndex]);
        }
        return nullptr;
    }

    LogItemError("Unrecognized tag in Items reader: <%s>", tag.name);
    return nullptr;
}

const char* ItemDefinitionLibrary::ExportTranslationTemplate(const char* filename)
{
    const char* error = 0;
    CFile* file = g_openFile(filename, kCreateForWriting, &error);
    if (!error)
    {
        error = WriteTranslationTemplate(file, definitionsBegin, definitionsEnd);
    }
    delete file;
    return error;
}

const char* ItemDefinitionLibrary::EndTag(unsigned int unused, void* element)
{
    const char* tagName = static_cast<XmlElement*>(element)->name;
    if (!IsTag(tagName, "item"))
    {
        if (IsTag(tagName, "bonus"))
        {
            insideBonus = 0;
        }
        return 0;
    }

    if (insideBonus)
    {
        if (GetItemLogger()->reportInvalidThread)
        {
            LogFormatted(GetItemLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetItemLogger(), "bonus tag not closed!");
        }
        insideBonus = 0;
    }

    currentDefinition->index = nextDefinitionIndex++;
    AddDefinition(currentDefinition);
    currentDefinition = 0;
    insideItem = 0;
    return 0;
}

void* ItemDefinitionLibrary::LoadXml(const char* filename)
{
    nextDefinitionIndex = 1;
    definitionsEnd = definitionsBegin;
    XmlParseContext reader(this, g_memoryPointerPool, 0);
    if (translations)
    {
        delete translations;
        translations = nullptr;
    }
    const char* suffix = kCustomItemsFilename;
    unsigned int suffixLength = strlen(suffix);
    unsigned int filenameLength = strlen(filename);
    if (_stricmp(filename + filenameLength - suffixLength, suffix) == 0)
    {
        translations = g_localizationMountState.CreateTranslationsWhenEnabled("LocalGameData/itemsCustom.loc.xml");
    }
    return reader.ParseFile(filename, kTranslationTemplateBufferSize);
}

// Compiler gap: not proven equal to the original (different: 177 of 202 trials agree. First difference: memory at 0x10016604: original leaves 0x0000fa73, rebuilt leaves 0x00760073). The game runs the original machine code for this function.
const char* ItemDefinitionLibrary::SaveXml(const char* filename)
{
    const char* openError = nullptr;
    const FileHandle file(g_openFile(filename, kCreateForWriting, &openError));
    if (openError)
    {
        return openError;
    }

    const ItemXmlElement items(kItemsTag);
    ItemXmlWriter writer(file.stream);
    writer.Indent(kItemsDepth);
    writer.WriteTag("<%s>\r\n", items);
    for (ItemDefinition** definition = definitionsBegin; definition != definitionsEnd && !writer.Error(); ++definition)
    {
        WriteItem(writer, **definition);
    }

    writer.Indent(kItemsDepth);
    writer.WriteTag("</%s>\r\n", items);
    return writer.Error();
}

void ItemDefinitionLibrary::MarkDefinitionsAbsentFrom(ItemDefinitionLibrary* other)
{
    for (ItemDefinition** current = definitionsBegin; current != definitionsEnd; ++current)
    {
        ItemDefinition* definition = *current;
        definition->absentFromOtherLibrary = FindDefinitionIndex(*other, definition->id.c_str()) == -1;
    }
}

unsigned int ItemDefinitionLibrary::GetLastDefinitionIndex()
{
    const stl::ptrdiff_t definitionCount = definitionsEnd - definitionsBegin;
    if (definitionCount == 0)
    {
        return 0;
    }
    return definitionsBegin[definitionCount - 1]->index;
}

ItemDefinition* ItemDefinitionLibrary::FindById(const char* id)
{
    for (ItemDefinition** current = definitionsBegin; current != definitionsEnd; ++current)
    {
        ItemDefinition* definition = *current;
        if (CompareStrings(reinterpret_cast<const unsigned char*>(definition->id.c_str()),
                           reinterpret_cast<const unsigned char*>(id)) == 0)
        {
            return definition;
        }
    }
    return nullptr;
}

int ItemDefinitionLibrary::FindIndexById(const char* id)
{
    return FindDefinitionIndex(*this, id);
}

ItemDefinition* ItemDefinitionLibrary::GetDefinition(int index)
{
    return definitionsBegin[index];
}

ItemDefinition* ItemDefinition::Assign(const ItemDefinition* source)
{
    id = source->id;
    image = source->image;
    sound = source->sound;
    image_24 = source->image_24;
    description = source->description;
    level = source->level;
    healthBonus = source->healthBonus;
    maxAttackBonus = source->maxAttackBonus;
    minAttackBonus = source->minAttackBonus;
    meleeDefenseBonus = source->meleeDefenseBonus;
    rangedDefenseBonus = source->rangedDefenseBonus;
    levelBonus = source->levelBonus;
    experienceBonus = source->experienceBonus;
    initialUses = source->initialUses;
    retainedWhenDropped = source->retainedWhenDropped;
    auxiliaryValue = source->auxiliaryValue;
    absentFromOtherLibrary = source->absentFromOtherLibrary;
    index = source->index;
    scripts = source->scripts;
    flags = source->flags;
    trailingValue = source->trailingValue;
    return this;
}
