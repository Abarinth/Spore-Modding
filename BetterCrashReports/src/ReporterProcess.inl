#pragma once

#include "EditorSnapshot.inl"

namespace
{
    // Extract the embedded viewer so it can read the journal after Spore exits
    bool PublishReporter(const fs::path& folder, fs::path& reporter)
    {
        HRSRC resource = FindResourceW(moduleHandle, MAKEINTRESOURCEW(101), RT_RCDATA);
        if (!resource)
            return false;
        const DWORD size = SizeofResource(moduleHandle, resource);
        const auto* bytes = static_cast<const unsigned char*>(LockResource(LoadResource(moduleHandle, resource)));
        if (!bytes || !size)
            return false;

        // Hash the viewer with FNV1a so different builds can share the cache
        // https://en.wikipedia.org/wiki/Fowler%E2%80%93Noll%E2%80%93Vo_hash_function
        uint64_t fingerprint = 14695981039346656037ULL;
        for (DWORD i = 0; i < size; ++i)
            fingerprint = (fingerprint ^ bytes[i]) * 1099511628211ULL;
        reporter = folder / (L"Reporter-" + std::to_wstring(fingerprint) + L".exe");

        // Use a UNIQUE temporary file so launches never publish a partial executable
        const auto scratch = folder / (L"Reporter-" + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(GetTickCount64()) + L".tmp");
        
        if (!fs::exists(reporter) && WriteFileContents(scratch, bytes, size))
        {
            MoveFileExW(scratch.c_str(), reporter.c_str(), 0);
            DeleteFileW(scratch.c_str());
        }
        return fs::exists(reporter);
    }

    bool LaunchReporter(const fs::path& reporter, const fs::path& gameFolder, HANDLE journalMapping)
    {
        // CreateProcessW allows 32767 UTF16 code units including the terminator
        wchar_t command[32767];
        HANDLE gameProcess;
        if (!DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(),
                &gameProcess, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0))
            return false;

        HANDLE reader;
        if (!DuplicateHandle(GetCurrentProcess(), journalMapping, GetCurrentProcess(),
                &reader, FILE_MAP_READ, TRUE, 0))
        {
            CloseHandle(gameProcess);
            return false;
        }

        // The inherited handles keep both objects available after the game exits
        HANDLE inherited[]{gameProcess, reader};
        SIZE_T bytes = 0;

        // The first call measures the attribute storage before allocating it
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        auto* attributes = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
            HeapAlloc(GetProcessHeap(), 0, bytes));
        if (!attributes || !InitializeProcThreadAttributeList(attributes, 1, 0, &bytes))
        {
            if (attributes)
                HeapFree(GetProcessHeap(), 0, attributes);
            CloseHandle(reader);
            CloseHandle(gameProcess);
            return false;
        }

        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION child{};

        const int commandLength = _snwprintf_s(command, ARRAYSIZE(command), _TRUNCATE,
            L"\"%ls\" --watch %llu \"%ls\" %llu", reporter.c_str(),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(gameProcess)), gameFolder.c_str(),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(reader)));
        
        // Restrict inheritance to the process and journal handles named on the command line
        const bool started = commandLength >= 0 &&
            UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                inherited, sizeof(inherited), nullptr, nullptr) &&
            CreateProcessW(reporter.c_str(), command, nullptr, nullptr, TRUE,
                EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &child);

        DeleteProcThreadAttributeList(attributes);
        HeapFree(GetProcessHeap(), 0, attributes);
        CloseHandle(reader);
        CloseHandle(gameProcess);
        if (started)
        {
            CloseHandle(child.hThread);
            CloseHandle(child.hProcess);
        }
        return started;
    }
}
