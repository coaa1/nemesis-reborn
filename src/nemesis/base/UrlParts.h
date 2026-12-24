#pragma once

struct UrlParts;

#pragma pack(push, 2)
// Non-owning URL components stored as five pointer-length pairs.
struct UrlParts
{

    const char* scheme;
    int schemeLength;
    const char* authority;
    int authorityLength;
    const char* directory;
    int directoryLength;
    const char* filename;
    int filenameLength;
    const char* fragment;
    int fragmentLength;
};
#pragma pack(pop)

UrlParts ParseUrl(const char* text);
