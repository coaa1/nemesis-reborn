#include "game/AnnouncementTable.h"

#include "resource/PersistStream.h"
#include "ui/ScriptInterface.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"

namespace
{
const int AnnouncementTableCount = 17;
using AnnouncementMapValue = stl::map<stl::string, AnnouncementEntry>::value_type;

bool AnnouncementComesFirst(const AnnouncementEntry& left, const AnnouncementEntry& right)
{
    return left.order < right.order;
}

void SerializeAnnouncementInteger(CVXPersistStream* stream, int& value, const char* tag)
{
    stream->SerializeUnsignedInt(reinterpret_cast<unsigned int*>(&value), tag);
}

struct AnnouncementInsertion
{
    union
    {
        stl::pair<const stl::string, AnnouncementEntry> value;
    };

    AnnouncementInsertion(const stl::string& key, const AnnouncementEntry& entry)
        : value(key, entry)
    {
    }

    ~AnnouncementInsertion()
    {
        ReleaseAnnouncementBackingBuffers(&value);
    }
};

AnnouncementEntry& FindOrInsertAnnouncement(
    stl::map<stl::string, AnnouncementEntry>& announcements, const stl::string& key)
{
    auto position = announcements.lower_bound(key);
    if (position == announcements.end() || key < position->first)
    {
        AnnouncementEntry entry;
        AnnouncementInsertion announcement(key, entry);
        position = announcements.insert(position, announcement.value);
    }
    return position->second;
}
}

void InitializeAnnouncementTables()
{
    for (AnnouncementTable& table : g_announcementTables)
    {
        new (&table) AnnouncementTable;
    }
    atexit(DestroyAnnouncementTables);
}

void DestroyAnnouncementTables()
{
    for (int index = AnnouncementTableCount; index != 0; --index)
    {
        g_announcementTables[index - 1].~AnnouncementTable();
    }
}

void AnnouncementTable::ShowAnnouncement(const stl::string* key, const stl::string* value)
{
    auto position = announcements.find(*key);
    if (position != announcements.end())
    {
        position->second.hidden = 0;
        position->second.value = *value;
        return;
    }

    AnnouncementEntry entry;
    entry.order = nextOrder++;
    if (key->c_str()[0] == '$')
    {
        entry.order = -entry.order;
    }
    entry.hidden = 0;
    entry.value = *value;

    position = announcements.lower_bound(*key);
    if (position == announcements.end() || *key < position->first)
    {
        AnnouncementEntry emptyEntry;
        AnnouncementInsertion announcement(*key, emptyEntry);
        position = announcements.insert(position, announcement.value);
    }

    position->second.order = entry.order;
    position->second.hidden = entry.hidden;
    position->second.value = entry.value;
}

int AnnouncementTable::CountVisibleAnnouncements(int minimumOrder, int maximumOrder)
{
    int count = 0;
    for (const auto& announcement : announcements)
    {
        const AnnouncementEntry& entry = announcement.second;
        if (entry.hidden == 0 && entry.order >= minimumOrder && entry.order <= maximumOrder)
        {
            ++count;
        }
    }
    return count;
}

void AnnouncementTable::GetVisibleAnnouncements(
    int minimumOrder, int maximumOrder, stl::list<stl::string>* output)
{
    stl::list<AnnouncementEntry> selected;
    for (const auto& announcement : announcements)
    {
        const AnnouncementEntry& entry = announcement.second;
        if (entry.hidden == 0 && entry.order >= minimumOrder && entry.order <= maximumOrder)
        {
            selected.push_back(entry);
        }
    }
    selected.sort(AnnouncementComesFirst);

    output->clear();
    for (const AnnouncementEntry& entry : selected)
    {
        output->push_back(entry.value);
    }
}

void AnnouncementTable::Reset()
{
    announcements.clear();
    nextOrder = 1;
}

void AnnouncementTable::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "announcements");
    int remaining = static_cast<int>(announcements.size());
    stream->SerializeInt(&remaining, "size");
    if (!stream->loading)
    {
        for (auto& announcement : announcements)
        {
            stream->SerializeString(const_cast<stl::string*>(&announcement.first), "key");
            SerializeAnnouncementInteger(stream, announcement.second.order, "order");
            SerializeAnnouncementInteger(stream, announcement.second.hidden, "hidden");
            stream->SerializeString(&announcement.second.value, "value");
        }
    }
    else
    {
        announcements.clear();
        while (remaining != 0)
        {
            --remaining;
            stl::string key;
            stream->SerializeString(&key, "key");
            AnnouncementEntry& entry = FindOrInsertAnnouncement(announcements, key);
            SerializeAnnouncementInteger(stream, entry.order, "order");
            SerializeAnnouncementInteger(stream, entry.hidden, "hidden");
            stream->SerializeString(&entry.value, "value");
        }
    }
    SerializeAnnouncementInteger(stream, nextOrder, "next_free");
}

void __fastcall ReleaseAnnouncementBackingBuffers(stl::pair<const stl::string, AnnouncementEntry>* value)
{
    value->~AnnouncementMapValue();
}
