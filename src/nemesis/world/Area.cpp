#include "world/Area.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/TextParsing.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"

namespace
{
enum RectangleOverlap
{
    NoRectangleOverlap = 0,
    RectangleIntersection = 1,
    RectangleContainment = 2
};

constexpr unsigned int kXmlAttributeBufferSize = 65536;

void FormatAreaAttribute(char* buffer, const char* name, int value)
{
    sprintf(buffer, "%d", value);
    sprintf(buffer, "%s=\"%s\"", name, EscapeXmlText(buffer).c_str());
}

const char* WriteAreaAttribute(CFile* file, char* buffer, const char* name, int value)
{
    sprintf(buffer, "\r\n");
    if (const char* error = file->Write(buffer, strlen(buffer), nullptr))
    {
        return error;
    }
    buffer[0] = '\t';
    if (const char* error = file->Write(buffer, 1, nullptr))
    {
        return error;
    }
    FormatAreaAttribute(buffer, name, value);
    return file->Write(buffer, strlen(buffer), nullptr);
}

int AreaMidpoint(int first, int second)
{
    return static_cast<int>(static_cast<unsigned int>(first) + static_cast<unsigned int>(second)) / 2;
}

void StoreAreaCircle(CVXArea& area, const Point32& center, unsigned int radius)
{
    area.circle.center.x = center.x;
    area.circle.center.y = center.y;
    area.circle.radius = static_cast<int>(radius);
    area.isCircular = 1;
    area.circle.radiusSquared = static_cast<int>(radius * radius);
}

Logger* GetAreaLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

enum
{
    areaTypeUnset = -1,
    areaTypeRectangle = 0
};

int ParseAreaInteger(const char* text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(text).c_str()));
}
}

int RectangleArea::ClassifyRectangleOverlap(const Rect32* rectangle)
{
    if (bounds.left <= rectangle->left &&
        rectangle->right <= bounds.right &&
        bounds.top <= rectangle->top &&
        rectangle->bottom <= bounds.bottom)
    {
        return RectangleContainment;
    }

    if (rectangle->left <= bounds.right &&
        bounds.left <= rectangle->right &&
        rectangle->top <= bounds.bottom &&
        bounds.top <= rectangle->bottom)
    {
        return RectangleIntersection;
    }

    return NoRectangleOverlap;
}

void* CreateCVXArea()
{
    return new CVXArea;
}

RectangleArea::RectangleArea(const RectangleArea& source)
    : CVXPersistent(), bounds(source.bounds)
{
}

const char* CVXArea::GetClassName()
{
    return g_areaClassName;
}

void* CVXArea::CastTo(const char* className)
{
    if (className == g_areaClassName)
    {
        return this;
    }
    return CVXScriptObj::CastTo(className);
}

CVXArea::CVXArea(ScriptClassDefinition* definition)
    : CVXScriptObj(static_cast<void*>(definition)), rectangle()
{
    circle.radius = -1;
    isCircular = 1;
}

unsigned int CVXArea::SetCircle(int x, int y, unsigned int radius)
{
    Point32 center(x, y);
    SetPosition(&center, 1, 1);
    StoreAreaCircle(*this, center, radius);
    return radius * radius;
}

Point32* CVXArea::GetCenter(Point32* result)
{
    if (isCircular)
    {
        result->x = circle.center.x;
        result->y = circle.center.y;
        return result;
    }
    const int centerY = AreaMidpoint(rectangle.bounds.top, rectangle.bounds.bottom);
    const int centerX = AreaMidpoint(rectangle.bounds.left, rectangle.bounds.right);
    result->y = centerY;
    result->x = centerX;
    return result;
}

Rect32* CVXArea::GetBounds(Rect32* result)
{
    if (isCircular)
    {
        const unsigned int centerX = static_cast<unsigned int>(circle.center.x);
        const unsigned int centerY = static_cast<unsigned int>(circle.center.y);
        const unsigned int radius = static_cast<unsigned int>(circle.radius);
        result->right = static_cast<int>(centerX + radius);
        result->bottom = static_cast<int>(centerY + radius);
        result->left = static_cast<int>(centerX - radius);
        result->top = static_cast<int>(centerY - radius);
    }
    else
    {
        *result = rectangle.bounds;
    }
    return result;
}

void CVXArea::ReadXmlAttributes(void* attributes)
{
    CVXScriptObj::ReadXmlAttributes(attributes);

    const XmlElement* element = static_cast<const XmlElement*>(attributes);
    int type = areaTypeUnset;
    int left;
    int top;
    int right;
    int bottom;
    int centerX;
    int centerY;
    int radius;
    unsigned int index = 0;
    if (element->attributeCount)
    {
        while (index < element->attributeCount)
        {
            const unsigned int passStart = index;
            if (_stricmp(element->attributes[index].name, "type") == 0)
            {
                type = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (_stricmp(element->attributes[index].name, "top") == 0)
            {
                top = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (_stricmp(element->attributes[index].name, "bottom") == 0)
            {
                bottom = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (_stricmp(element->attributes[index].name, "left") == 0)
            {
                left = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (_stricmp(element->attributes[index].name, "right") == 0)
            {
                right = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (_stricmp(element->attributes[index].name, "ptx") == 0)
            {
                centerX = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (_stricmp(element->attributes[index].name, "pty") == 0)
            {
                centerY = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (_stricmp(element->attributes[index].name, kAreaRadiusAttributeName) == 0)
            {
                radius = ParseAreaInteger(element->attributes[index].value);
                if (++index >= element->attributeCount)
                    break;
            }
            if (index == passStart)
                ++index;
        }

        if (type != areaTypeUnset)
        {
            if (type != areaTypeRectangle)
            {
                Point32 center(centerX, centerY);
                SetPosition(&center, 1, 1);
                circle.center.x = center.x;
                circle.center.y = center.y;
                circle.radius = radius;
                circle.radiusSquared = radius * radius;
                isCircular = 1;
            }
            else
            {
                Rect32 bounds(left, top, right, bottom);
                Point32 center((left + right) / 2, (top + bottom) / 2);
                SetPosition(&center, 1, 1);
                {
                    RectangleArea area(&bounds);
                    rectangle.CopyBoundsFrom(&area);
                }
                isCircular = 0;
            }
            return;
        }
    }

    if (GetAreaLogger()->reportInvalidThread)
    {
        LogFormatted(GetAreaLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetAreaLogger(), "Can't read Area params");
    }
}

RectangleArea* RectangleArea::CopyBoundsFrom(const RectangleArea* source)
{
    bounds = source->bounds;
    return this;
}

const char* CVXArea::WriteXmlAttributes(void* output)
{
    struct AreaAttribute
    {
        const char* name;
        int value;
    };
    const AreaAttribute circleAttributes[] = {
        {"ptx", circle.center.x}, {"pty", circle.center.y}, {kAreaRadiusAttributeName, circle.radius}};
    const AreaAttribute rectangleAttributes[] = {{"top", rectangle.bounds.top},
                                                 {"bottom", rectangle.bounds.bottom},
                                                 {"right", rectangle.bounds.right},
                                                 {"left", rectangle.bounds.left}};
    const AreaAttribute* attributes = isCircular ? circleAttributes : rectangleAttributes;
    const int attributeCount = isCircular ? 3 : 4;

    CFile* file = static_cast<CFile*>(output);
    char buffer[kXmlAttributeBufferSize];
    if (const char* error = WriteAreaAttribute(file, buffer, "type", isCircular))
    {
        return error;
    }
    for (int index = 0; index < attributeCount; ++index)
    {
        if (const char* error = WriteAreaAttribute(file, buffer, attributes[index].name, attributes[index].value))
        {
            return error;
        }
    }
    return CVXScriptObj::WriteXmlAttributes(output);
}

void CVXArea::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "Area");
    CVXScriptObj::Persist(stream);
    stream->SerializeUnsignedInt(&isCircular, "circular");

    if (isCircular)
    {
        circle.Persist(stream);
    }
    else
    {
        rectangle.Persist(stream);
    }
}

Point32* GetRandomPointInArea(Point32* result, CVXArea* area, int attempts)
{
    Rect32 bounds;
    if (area->isCircular)
    {
        area->circle.GetBoundingRectangle(&bounds);
    }
    else
    {
        bounds = area->rectangle.bounds;
    }

    short left = static_cast<short>(bounds.left);
    short top = static_cast<short>(bounds.top);
    short right = static_cast<short>(bounds.right);
    short bottom = static_cast<short>(bounds.bottom);
    left = stl::max(left, static_cast<short>(g_world->bounds.left));
    top = stl::max(top, static_cast<short>(g_world->bounds.top));
    right = stl::min(right, static_cast<short>(g_world->bounds.right));
    bottom = stl::min(bottom, static_cast<short>(g_world->bounds.bottom));

    int x = area->isCircular ? area->circle.center.x
                            : AreaMidpoint(area->rectangle.bounds.left, area->rectangle.bounds.right);
    int y = area->isCircular ? area->circle.center.y
                            : AreaMidpoint(area->rectangle.bounds.top, area->rectangle.bounds.bottom);
    constexpr unsigned int CellShift = 4;
    constexpr unsigned int WordCoordinateShift = 9;
    constexpr unsigned int BitIndexMask = 31;
    for (int rejected = 0; rejected < attempts;)
    {
        x = g_game->randomGenerators[0].NextInt(left, right);
        y = g_game->randomGenerators[0].NextInt(top, bottom);
        if (area->isCircular)
        {
            unsigned int dx = static_cast<unsigned int>(x) - area->circle.center.x;
            unsigned int dy = static_cast<unsigned int>(y) - area->circle.center.y;
            if (static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy)) > area->circle.radius)
            {
                continue;
            }
        }
        const unsigned int cellX = static_cast<unsigned int>(x);
        const unsigned int cellY = static_cast<unsigned int>(y);
        const unsigned int wordIndex =
            (cellY >> CellShift) * g_world->coverageGrid.wordsPerRow + (cellX >> WordCoordinateShift);
        if (((g_world->coverageGrid.words[wordIndex] >> ((cellX >> CellShift) & BitIndexMask)) & 1u) == 0)
        {
            break;
        }
        ++rejected;
    }
    result->x = x;
    result->y = y;
    return result;
}

void RectangleArea::Persist(CVXPersistStream* stream)
{
    XmlTagScope scope(stream, "RectArea");
    stream->SerializeLong(&bounds.left, "left");
    stream->SerializeLong(&bounds.top, "top");
    stream->SerializeLong(&bounds.right, "right");
    stream->SerializeLong(&bounds.bottom, "bottom");
}
