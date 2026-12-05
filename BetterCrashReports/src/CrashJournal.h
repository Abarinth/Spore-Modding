#pragma once

#include <Windows.h>
#include <Spore/ResourceKey.h>
#include <EASTL/string.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>

namespace BetterCrashReports
{
    // Reporter.cs reads this exact layout from the shared memory mapping
    // 8192 counts UTF16 code units per snapshot including space for the trailing null
    inline constexpr size_t journalSlotChars = 8192;
    struct JournalChannel
    {
        volatile LONG revision;
        wchar_t slots[2][journalSlotChars];
    };
    struct SharedJournal
    {
        JournalChannel activity;
        JournalChannel operations;
    };
    static_assert(sizeof(JournalChannel) == 4 + 2 * journalSlotChars * 2);

    extern SharedJournal* sharedJournal;
    extern std::mutex journalMutex;

    std::wstring Hex(uint32_t value);
    std::wstring KeyText(const ResourceKey& key);
    std::wstring CreatureName(const eastl::string16& value);
    bool WriteFileContents(const std::filesystem::path& path, const void* data, DWORD size);
    bool HasRecentEvent(const std::wstring& prefix);
    void Record(const std::wstring& event, bool important = false, const std::wstring& uniquePrefix = {});

    // Record the start before calling Spore so an operation without a finish can identify where the game crashed
    class Operation
    {
    public:
        Operation(const wchar_t* action, const ResourceKey* key = nullptr, bool important = true) noexcept;
        void Finish(const wchar_t* outcome) const noexcept;
        void Progress(const wchar_t* phase, const ResourceKey* key = nullptr) const noexcept;

    private:
        ULONGLONG started;
        bool important;
        std::wstring description;
    };
}
