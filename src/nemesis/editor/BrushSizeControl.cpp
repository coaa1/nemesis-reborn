#include "editor/BrushSizeControl.h"

#include "base/Logger.h"
#include "base/Strings.h"
#include "game/ScriptAI.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/GameControlLoader.h"
#include "ui/ImageStripSelector.h"
#include "ui/Window.h"

namespace
{
Logger* GetBrushSizeLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger();
    }
    return g_logger;
}

const char* ReportInvalidBrushSizeProperty(const char* message)
{
    if (GetBrushSizeLogger()->reportInvalidThread)
    {
        LogFormatted(GetBrushSizeLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetBrushSizeLogger(), message);
    }
    return g_iniInvalidIntegerError;
}
}

const char* LoadBrushSizeFromProperties(
    CWindow** output, CWindow* parent, TemplatePropertyReader* reader)
{
    struct PropertyBuffers
    {
        short imageCoordinates[2];
        char frameText[20];
    } properties;

    if (!*output)
    {
        *output = new ImageStripSelector(parent);
    }

    ImageStripSelector* brush = static_cast<ImageStripSelector*>(*output);
    if (!LoadPropertyImageWithCoordinates(reader, "Image", &brush->image, properties.imageCoordinates))
    {
        return ReportInvalidBrushSizeProperty(
            "'Image' key not found or has invalid value while loading a 'BrushSize' control!");
    }
    if (!ReadShortProperty(reader, "ItemWidth", &brush->frameWidth))
    {
        return ReportInvalidBrushSizeProperty(
            "'ItemWidth' key not found or has invalid value while loading a 'BrushSize' control!");
    }
    if (!ReadShortProperty(reader, "ItemHeight", &brush->frameHeight))
    {
        return ReportInvalidBrushSizeProperty(
            "'ItemHeight' key not found or has invalid value while loading a 'BrushSize' control!");
    }
    if (reader->ReadString("Frames", properties.frameText, sizeof(properties.frameText)))
    {
        return ReportInvalidBrushSizeProperty(
            "'Frames' key not found or has invalid value while loading a 'BrushSize' control!");
    }

    for (unsigned int index = 0;
         index < static_cast<unsigned int>(StringLength(properties.frameText)); ++index)
    {
        brush->frames[index] = static_cast<signed char>(properties.frameText[index]) - '1';
    }
    brush->frameCount = StringLength(properties.frameText);
    return LoadControlProperties(output, parent, reader);
}
