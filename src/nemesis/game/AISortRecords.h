#pragma once



#pragma pack(push, 2)
// A squad considered for recruitment with its reserve region and score, sorted by descending score.
struct RecruitCandidate
{

    unsigned short squadId;
    unsigned short reserveRegion;
    int score;
};
#pragma pack(pop)
