#include "platform/DirectoryEnumerator.h"

#include "base/Memory.h"
#include "base/Strings.h"
#include "editor/ConversationEditor.h"
#include "game/ScriptAI.h"
#include "resource/CompressedFile.h"
#include "resource/HPFileSystem.h"
#include "resource/NativeFile.h"

#include "stl/string.h"

namespace
{
const unsigned int kDirectoryAttribute = FILE_ATTRIBUTE_DIRECTORY;
const unsigned char kDirectoryAttributeByte = 0x10;
}

DirectoryEnumerator::DirectoryEnumerator(const char* directory, const char* pattern, int includeDirectories,
    short maximumDepth)
    : searchStack(0),
      depth(0),
      maximumDepth(maximumDepth < 0 ? 0 : maximumDepth),
      finished(0),
      includeDirectories(includeDirectories),
      currentMatches(0),
      directoryPrefixLength(0),
      currentEntry(0),
      error(0)
{
    if (!directory)
    {
        directory = "";
    }
    if (!pattern)
    {
        pattern = "";
    }
    CopyString(this->pattern, pattern);

    const int searchCount = this->maximumDepth + 1;
    searchStack = static_cast<DialogFileSearch*>(GetMemoryPool()->Allocate(searchCount * sizeof(DialogFileSearch)));
    if (!searchStack)
    {
        error = g_errorOutOfMemory;
        return;
    }

    directoryPrefixLength = static_cast<unsigned short>(StringLength(directory));
    CopyString(path, directory);
    if (directoryPrefixLength > 0 && path[directoryPrefixLength - 1] != '/')
    {
        path[directoryPrefixLength++] = '/';
        path[directoryPrefixLength] = '\0';
    }
    rootPrefixLength = directoryPrefixLength;

    error = g_findFirst(searchStack, path);
    if (error)
    {
        return;
    }

    currentEntry = searchStack;
    CopyString(path + directoryPrefixLength, currentEntry->filename);
    if (currentEntry->attributes & kDirectoryAttribute)
    {
        if (includeDirectories)
        {
            currentMatches = 1;
        }
    }
    else if (MatchesWildcard(currentEntry->filename, this->pattern))
    {
        currentMatches = 1;
    }
}

int DirectoryEnumerator::Advance()
{
    if (error || finished)
    {
        return 0;
    }

    currentMatches = 0;
    if ((currentEntry->attributes & kDirectoryAttributeByte) && depth < maximumDepth)
    {
        ++depth;
        directoryPrefixLength = static_cast<unsigned short>(StringLength(path));
        path[directoryPrefixLength++] = '/';
        path[directoryPrefixLength] = 0;
        error = g_findFirst(&searchStack[depth], path);
    }
    else
    {
        error = g_findNext(&searchStack[depth]);
    }

    while (error == g_errorNoMoreFiles)
    {
        g_findClose(&searchStack[depth]);
        if (depth == 0)
        {
            error = nullptr;
            finished = 1;
            return 0;
        }

        --depth;
        if (depth == 0)
        {
            directoryPrefixLength = rootPrefixLength;
            path[rootPrefixLength] = 0;
        }
        else
        {
            path[--directoryPrefixLength] = 0;
            char* parentEnd = FindLastStringCharacter(path + rootPrefixLength, '/') + 1;
            *parentEnd = 0;
            directoryPrefixLength = static_cast<unsigned short>(parentEnd - path);
        }
        error = g_findNext(&searchStack[depth]);
    }

    if (error)
    {
        return 0;
    }

    currentEntry = &searchStack[depth];
    CopyString(path + directoryPrefixLength, currentEntry->filename);
    if (currentEntry->attributes & kDirectoryAttributeByte)
    {
        if (includeDirectories)
        {
            currentMatches = 1;
        }
    }
    else if (MatchesWildcard(currentEntry->filename, pattern))
    {
        currentMatches = 1;
    }
    return 1;
}

DirectoryEnumerator::~DirectoryEnumerator()
{
    if (!finished)
    {
        for (short level = 0; level <= depth; ++level)
            g_findClose(&searchStack[level]);
    }
    GetMemoryPool()->Free(searchStack);
}

const char* DeleteDirectoryRecursively(const char* parent, const char* name)
{
    stl::string path(parent);
    path += kDirectorySlashSuffix;
    path += name;
    bool failed = false;
    DialogFileSearch entry;
    const char* status = g_findFirst(&entry, path.c_str());
    while (!status)
    {
        if (entry.attributes & kDirectoryAttributeByte)
        {
            if (_stricmp(entry.filename, kDirectoryAndExtensionDot) != 0 &&
                _stricmp(entry.filename, "..") != 0 &&
                DeleteDirectoryRecursively(path.c_str(), entry.filename))
            {
                failed = true;
            }
        }
        else
        {
            const stl::string::size_type directoryLength = path.size();
            path += kDirectorySlashSuffix;
            path += entry.filename;
            if (g_deleteFile(path.c_str()))
            {
                failed = true;
            }
            path.erase(directoryLength);
        }
        status = g_findNext(&entry);
    }
    g_findClose(&entry);
    g_removeDirectory(parent, name);
    return failed ? g_variantSelectionError : nullptr;
}
