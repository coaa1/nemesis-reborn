#include "ui/MinimapLabels.h"

#include "base/Geometry.h"
#include "base/NoiseGenerator.h"
#include "base/TextParsing.h"
#include "game/PlayerProfile.h"
#include "game/ScriptMap.h"
#include "game/ScriptUtilities.h"
#include "game/Transportation.h"
#include "graphics/Bitmap.h"
#include "graphics/Font.h"
#include "graphics/MemoryDC.h"
#include "graphics/TextImage.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/XmlParser.h"
#include "ui/ControlDefinitionLoader.h"
#include "world/MapFileCodec.h"

#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kFontResourceType = 13;
const int kNullTerminatedText = -1;
const int kLabelShadowColor = 0;
const int kLabelTextColor = 0x7fff;

void DrawMapLabelText(CMemoryDC& context, CFont* font, int x, int y,
    const char* text, int length, int color)
{
    DrawText(reinterpret_cast<int>(&context), font, x, y, text, length, color);
}

enum
{
    kLabelFileLoadOpenMode = 15,
    kLabelXmlBufferCapacity = 0x800,
    kMissingLabelCoordinate = -1
};

void DrawMapLabelText(CMemoryDC& context, CFont* font, int x, int y, const char* text, int color)
{
    DrawText(reinterpret_cast<int>(&context), font, x, y, text, kNullTerminatedText, color);
}

int ParseCoordinate(const stl::string& text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text.c_str()));
}

// Reads the value of the attribute at index and steps past it if it has the given name.
bool TakeAttribute(const XmlElement& element, unsigned int& index, const char* name, const char*& value)
{
    if (index >= element.attributeCount || _stricmp(element.attributes[index].name, name) != 0)
        return false;

    value = element.attributes[index].value;
    ++index;
    return true;
}

const int kLabelFileSaveOpenMode = 15;
const unsigned int kRootIndent = 1;
const unsigned int kLabelIndent = 2;
const unsigned int kAttributeIndent = 3;
const unsigned int kLineCapacity = 2048;

// Formats the lines of a label file and closes the file when it goes out of scope.
class LabelFileWriter
{
public:
    explicit LabelFileWriter(CFile* file) : file(file)
    {
    }

    LabelFileWriter(const LabelFileWriter&) = delete;
    LabelFileWriter& operator=(const LabelFileWriter&) = delete;

    ~LabelFileWriter()
    {
        delete file;
    }

    const char* WriteIndent(unsigned int depth)
    {
        memset(line, '\t', depth);
        return file->Write(line, depth, nullptr);
    }

    const char* WriteFormatted(const char* format, const char* argument = "")
    {
        int length = sprintf(line, format, argument);
        return file->Write(line, length, nullptr);
    }

    const char* WriteAttribute(const char* name, const char* value)
    {
        sprintf(line, "%s", value);
        return WriteFormattedAttribute(name);
    }

    const char* WriteAttribute(const char* name, int value)
    {
        sprintf(line, "%d", value);
        return WriteFormattedAttribute(name);
    }

private:
    // The unescaped value is expected in the line buffer, which then receives the whole attribute.
    const char* WriteFormattedAttribute(const char* name)
    {
        int length = sprintf(line, "%s=\"%s\"", name, EscapeXmlText(line).c_str());
        return file->Write(line, length, nullptr);
    }

    CFile* file;
    char line[kLineCapacity];
};

template <typename Value>
static const char* WriteAttributeLine(LabelFileWriter& writer, const char* name, Value value)
{
    if (const char* error = writer.WriteFormatted("\r\n"))
        return error;
    if (const char* error = writer.WriteIndent(kAttributeIndent))
        return error;
    return writer.WriteAttribute(name, value);
}

const char* WriteLabel(LabelFileWriter& writer, const MinimapLabel& label)
{
    stl::string tag(kLabelTag);
    if (const char* error = writer.WriteIndent(kLabelIndent))
        return error;
    if (const char* error = writer.WriteFormatted("<%s", kLabelTag))
        return error;
    if (const char* error = WriteAttributeLine<const char*>(writer, "text", label.text))
        return error;
    if (const char* error = WriteAttributeLine(writer, kCoordinateXText, label.x))
        return error;
    if (const char* error = WriteAttributeLine(writer, kCoordinateYText, label.y))
        return error;
    return writer.WriteFormatted("/>\r\n");
}
}

const char* MinimapLabelXmlHandler::EndTag(unsigned int unused, void* element)
{
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 259 of 269 trials agree. First difference: memory at 0x18: original leaves 0x00002765, rebuilt leaves 0x00006c65). The game runs the original machine code for this function.
void DrawMapLabels(CBitmap* surface, stl::vector<MinimapLabel*>* labels, unsigned int excludedIndex, bool translate)
{
    if (!surface)
        return;

    CFont* font;
    if (g_resourceManager->AcquireResource(kFontResourceType, "Fonts/tahoma16b.apf", &font, -1) || !font)
        return;

    const int height = surface->height;
    const int width = surface->width;
    const int mapWidth = g_world->bounds.right - g_world->bounds.left + 1;
    const int mapHeight = g_world->bounds.bottom - g_world->bounds.top + 1;

    new CBitmap(*surface);
    {
        CMemoryDC context(surface);
        for (unsigned int index = 0; index < labels->size(); ++index)
        {
            if (index == excludedIndex)
                continue;

            const MinimapLabel* label = (*labels)[index];
            short x = static_cast<short>(label->x * width / mapWidth);
            short y = static_cast<short>(label->y * height / mapHeight);

            const int halfWidth =
                (static_cast<short>(MeasureTextWidth(font, label->text, kNullTerminatedText)) + 1) / 2;
            x = static_cast<short>(x - halfWidth);
            if (x < 0)
                x = 0;
            if (x + static_cast<short>(2 * halfWidth) > width)
                x = static_cast<short>(width - 2 * halfWidth);

            ListFontMetrics metrics;
            const int fullHeight = static_cast<int>(
                static_cast<double>(font->GetListMetrics(&metrics)->height) + static_cast<double>(kUnitFloat));
            const short textHeight = static_cast<short>(fullHeight);
            y = static_cast<short>(y - textHeight / 2);
            if (y < 0)
                y = 0;
            if (y + textHeight > height)
                y = static_cast<short>(height - fullHeight);

            if (translate && g_localAdventureLocalization)
            {
                DrawMapLabelText(context, font, x + 1, y + 1,
                    GetTranslatedStringData(g_localAdventureLocalization->TranslateNoteText(label->text, "map label")),
                    kNullTerminatedText, kLabelShadowColor);
                DrawMapLabelText(context, font, x, y,
                    GetTranslatedStringData(g_localAdventureLocalization->TranslateNoteText(label->text, "map label")),
                    kNullTerminatedText, kLabelTextColor);
            }
            else
            {
                DrawMapLabelText(context, font, x + 1, y + 1, label->text, kNullTerminatedText, kLabelShadowColor);
                DrawMapLabelText(context, font, x, y, label->text, kNullTerminatedText, kLabelTextColor);
            }
        }
    }
    g_resourceManager->ReleaseResource(kFontResourceType, &font);
}

void* LoadMapLabels(const char* filename, stl::vector<MinimapLabel*>* labels)
{
    MinimapLabelXmlHandler handler(labels);
    labels->clear();
    XmlParseContext context(&handler, g_memoryPointerPool, 0);
    return context.ParseFile(filename, kLabelXmlBufferCapacity);
}

const char* MinimapLabelXmlHandler::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (_stricmp(element.name, "label") != 0)
        return nullptr;

    stl::string text;
    Point32 position = {-1, -1};
    for (unsigned int index = 0; index < element.attributeCount;)
    {
        const unsigned int firstUnread = index;
        const char* value;
        if (TakeAttribute(element, index, "text", value))
            text = UnescapeXmlText(value).c_str();
        if (TakeAttribute(element, index, kCoordinateXText, value))
            position.x = ParseCoordinate(UnescapeXmlText(value));
        if (TakeAttribute(element, index, kCoordinateYText, value))
            position.y = ParseCoordinate(UnescapeXmlText(value));

        const bool isUnknownAttribute = index == firstUnread;
        if (isUnknownAttribute)
            ++index;
    }

    labels->push_back(new MinimapLabel(text.c_str(), &position));
    return nullptr;
}

const char* MinimapLabelXmlHandler::SaveFile(const char* filename)
{
    const char* openError = nullptr;
    LabelFileWriter writer(g_openFile(filename, kLabelFileSaveOpenMode, &openError));
    if (openError)
        return openError;

    stl::string rootTag(kRootTag);
    if (const char* error = writer.WriteIndent(kRootIndent))
        return error;
    if (const char* error = writer.WriteFormatted("<%s>\r\n", kRootTag))
        return error;

    for (unsigned int index = 0; index < labels->size(); ++index)
    {
        if (const char* error = WriteLabel(writer, *(*labels)[index]))
            return error;
    }

    if (const char* error = writer.WriteIndent(kRootIndent))
        return error;
    return writer.WriteFormatted("</%s>\r\n", kRootTag);
}
