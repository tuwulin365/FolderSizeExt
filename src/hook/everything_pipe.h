// Everything 1.5 named-pipe client: GetFolderSize (command 18).
// Wire format (per voidtools SDK3): request = {DWORD code=18, DWORD size} + UTF-8 path (no NUL);
// response = {DWORD code, DWORD size} + uint64 size. code 200 = OK, 404 = not found.
// Short-lived connection per query; measured at ~0.05 ms per call including CreateFile/CloseHandle.
#pragma once
#include <windows.h>
#include <string>

namespace everything {

enum class QueryResult {
    ok,               // size is valid
    notRunning,       // pipe does not exist -> Everything is not running
    notFound,         // Everything answered 404 / returned UINT64_MAX
    error,            // protocol / IO error
};

// Returns the recursive logical size of `folderPath` as tracked by Everything's index.
QueryResult GetFolderSize(const std::wstring& folderPath, unsigned long long& sizeOut);

// Diagnostic detail for the last GetFolderSize on this thread: a Win32 error code, or the server's
// non-200 status code when the server answered with a failure. 0 if the last query succeeded.
DWORD LastError();

// True if the pipe exists (cheap; does not connect).
bool IsRunning();

} // namespace everything
