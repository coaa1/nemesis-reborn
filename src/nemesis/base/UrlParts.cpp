#include "base/UrlParts.h"

#include "base/Memory.h"

UrlParts ParseUrl(const char* text)
{
    UrlParts parts;
    FillMemory(&parts, 0, sizeof(parts));
    if (!text)
    {
        return UrlParts(parts);
    }

    const char* cursor = text;
    parts.filename = text;
    while (*cursor && *cursor != ':' && *cursor != '/' && *cursor != '#')
    {
        ++cursor;
    }

    if (*cursor == ':')
    {
        parts.scheme = text;
        parts.schemeLength = static_cast<int>(cursor - text);
        parts.filename = ++cursor;
    }

    if (cursor == text || parts.scheme)
    {
        if (cursor[0] == '/' && cursor[1] == '/')
        {
            cursor += 2;
            parts.authority = cursor;
            parts.filename = cursor;
            while (*cursor && *cursor != '/' && *cursor != '#')
            {
                ++cursor;
            }
            parts.authorityLength = static_cast<int>(cursor - parts.authority);
            parts.filename = cursor;
        }

        if (*cursor == '/')
        {
            parts.directory = cursor;
            const char* lastSlash = cursor;
            while (*cursor && *cursor != '#')
            {
                if (*cursor == '/')
                {
                    lastSlash = cursor;
                }
                ++cursor;
            }
            parts.directoryLength = static_cast<int>(lastSlash - parts.directory) + 1;
            cursor = lastSlash + 1;
            parts.filename = cursor;
        }
    }

    while (*cursor && *cursor != '#')
    {
        ++cursor;
    }
    parts.filenameLength = static_cast<int>(cursor - parts.filename);

    if (*cursor == '#')
    {
        parts.fragment = ++cursor;
        while (*cursor)
        {
            ++cursor;
        }
        parts.fragmentLength = static_cast<int>(cursor - parts.fragment);
    }

    return UrlParts(parts);
}
