#pragma once
#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"
#include "resource/PersistStream.h"

struct AnnouncementEntry;
class CVXPersistStream;

#pragma pack(push, 2)
// Announcement order, hidden integer, and owned text string.
struct AnnouncementEntry
{

    int order;
    int hidden;
    stl::string value;
};

// Packed string-keyed announcement tree with a next-order counter.
class AnnouncementTable
{
public:
    void ShowAnnouncement(const stl::string* key, const stl::string* value);
    int CountVisibleAnnouncements(int minimumOrder, int maximumOrder);
    void GetVisibleAnnouncements(int minimumOrder, int maximumOrder, stl::list<stl::string>* output);
    void Reset();
    void Persist(CVXPersistStream* stream);
    AnnouncementTable() : nextOrder(1)
    {
    }

    stl::map<stl::string, AnnouncementEntry> announcements;
    int nextOrder;
};

// An announcement key and its associated entry.
struct AnnouncementRecord
{

    stl::string key;
    AnnouncementEntry entry;
};
#pragma pack(pop)

void InitializeAnnouncementTables();
void DestroyAnnouncementTables();
void __fastcall ReleaseAnnouncementBackingBuffers(stl::pair<const stl::string, AnnouncementEntry>* value);

extern unsigned char g_announcementTablesPastEnd;
