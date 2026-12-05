#include "CrashJournal.h"

#include <algorithm>
#include <atomic>
#include <deque>

namespace BetterCrashReports
{
    SharedJournal* sharedJournal;
    std::mutex journalMutex;

    namespace
    {
        std::deque<std::wstring> recent;
        std::deque<std::wstring> operations;
        std::atomic<unsigned> nextOperation;
    }

    std::wstring Hex(uint32_t value)
    {
        wchar_t text[9];
        swprintf_s(text, L"%08X", value);
        return text;
    }

    std::wstring KeyText(const ResourceKey& key)
    {
        wchar_t text[27];
        swprintf_s(text, L"%08X!%08X.%08X", key.groupID, key.instanceID, key.typeID);
        return text;
    }

    std::wstring CreatureName(const eastl::string16& value)
    {
        std::wstring name;
        for (const auto ch : value)
        {
            // Keep the whole surrogate pair if a long name is cut there
            if (name.size() >= 128 && !(ch >= 0xDC00 && ch <= 0xDFFF &&
                name.back() >= 0xD800 && name.back() <= 0xDBFF))
                break;
            // Replace line separators and control characters so a name stays on one journal line
            name += ch < 0x20 || ch == 0x7F || ch == 0x2028 || ch == 0x2029 ? L' ' :
                static_cast<wchar_t>(ch);
        }
        return name;
    }

    bool WriteFileContents(const std::filesystem::path& path, const void* data, DWORD size)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        const bool ok = WriteFile(file, data, size, &written, nullptr) && written == size;
        CloseHandle(file);
        return ok;
    }

    static bool ContainsJournalEvent(const std::deque<std::wstring>& entries, const std::wstring& prefix)
    {
        // HH:MM:SS and two spaces
        constexpr size_t timestampWidth = 10;
        return std::any_of(entries.begin(), entries.end(), [&](const std::wstring& line) {
            return line.size() >= timestampWidth &&
                line.compare(timestampWidth, prefix.size(), prefix) == 0;
        });
    }

    bool HasRecentEvent(const std::wstring& prefix)
    {
        const std::lock_guard<std::mutex> lock(journalMutex);
        return ContainsJournalEvent(recent, prefix);
    }

    void Record(const std::wstring& event, bool important, const std::wstring& uniquePrefix)
    {
        const std::lock_guard<std::mutex> lock(journalMutex);
        if (!sharedJournal)
            return;
        auto& entries = important ? operations : recent;
        if (!uniquePrefix.empty() && ContainsJournalEvent(entries, uniquePrefix))
            return;
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t timestamp[16];
        swprintf_s(timestamp, L"%02u:%02u:%02u  ", now.wHour, now.wMinute, now.wSecond);
        entries.push_back(timestamp + event);

        // Chatter in the activity log shouldn't crowd out the last operation
        if (entries.size() > (important ? 24u : 32u))
            entries.pop_front();

        // Write to the spare slot so a crash during the write leaves the last snapshot readable
        auto& channel = important ? sharedJournal->operations : sharedJournal->activity;
        auto& slot = channel.slots[(static_cast<unsigned long>(channel.revision) + 1) & 1];
        size_t remaining = journalSlotChars - 1;

        // Fit the newest complete entries into the slot and leave space for the null terminator
        auto oldest = entries.rbegin();
        for (; oldest != entries.rend() && oldest->size() + 1 <= remaining; ++oldest)
            remaining -= oldest->size() + 1;
        auto* destination = slot;

        // The reverse iterators base points to the first retained entry in chronological order
        for (auto line = oldest.base(); line != entries.end(); ++line)
        {
            destination = std::copy(line->begin(), line->end(), destination);
            *destination++ = L'\n';
        }
        *destination = L'\0';

        // Publish the slot only after the whole snapshot and its terminator are visible
        InterlockedIncrement(&channel.revision);
    }

    // Log the start before Spore gets a chance to crash
    Operation::Operation(const wchar_t* action, const ResourceKey* key, bool important) noexcept
        : started(action ? GetTickCount64() : 0), important(important)
    {
        if (!action)
            return;
        try
        {
            description = L"#" + std::to_wstring(++nextOperation) + L" " + action;
            if (key && key->instanceID && key->instanceID != ResourceKey::kWildcardID)
                description += L" " + KeyText(*key);
            Record(description + L" started", important);
        }
        catch (...) { /* Do nothing */ }
    }

    void Operation::Finish(const wchar_t* outcome) const noexcept
    {
        if (description.empty())
            return;
        try
        {
            Record(description + L" returned (" + outcome + L", " +
                std::to_wstring(GetTickCount64() - started) + L" ms)", important);
        }
        catch (...) { /* Do nothing */ }
    }

    void Operation::Progress(const wchar_t* phase, const ResourceKey* key) const noexcept
    {
        if (description.empty())
            return;
        try
        {
            std::wstring message = description + L" \u2014 " + phase;
            if (key && key->instanceID)
                message += L" " + KeyText(*key);
            Record(message, important);
        }
        catch (...) { /* Do nothing */ }
    }
}
