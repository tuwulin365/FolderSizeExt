#include "everything_pipe.h"
#include <vector>

namespace everything {

static const wchar_t kPipeName[] = L"\\\\.\\pipe\\Everything IPC";
static const DWORD kCmdGetFolderSize = 18;
static const DWORD kRespOk = 200;
static const unsigned long long kNotFoundSentinel = 0xFFFFFFFFFFFFFFFFULL;

// Last failure detail for diagnostics (Win32 error, or the server status code if the server answered
// with a non-200 code). Thread-local so the hook's UI-thread queries don't race each other.
thread_local DWORD t_lastError = 0;
DWORD LastError() { return t_lastError; }

bool IsRunning() {
    // WaitNamedPipe with zero timeout would fail if all instances are busy even though Everything
    // is running; probing with CreateFile is the authoritative check but we keep this cheap
    // variant for callers that only need a hint.
    return GetFileAttributesW(kPipeName) != INVALID_FILE_ATTRIBUTES;
}

QueryResult GetFolderSize(const std::wstring& folderPath, unsigned long long& sizeOut) {
    sizeOut = 0;
    t_lastError = 0;
    // The pipe has few server instances; a previous client that just closed its handle may not have
    // been released by the server yet, so CreateFile can fail with ERROR_PIPE_BUSY. Wait briefly and
    // retry instead of surfacing a spurious "error" (which the hook would cache as a negative hit).
    HANDLE h = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 5; attempt++) {
        h = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        DWORD e = GetLastError();
        if (e != ERROR_PIPE_BUSY) {
            t_lastError = e;
            return (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) ? QueryResult::notRunning : QueryResult::error;
        }
        if (!WaitNamedPipeW(kPipeName, 50)) { t_lastError = GetLastError(); return QueryResult::error; }
    }
    if (h == INVALID_HANDLE_VALUE) { t_lastError = GetLastError(); return QueryResult::error; }

    int u8len = WideCharToMultiByte(CP_UTF8, 0, folderPath.c_str(), (int)folderPath.size(), nullptr, 0, nullptr, nullptr);
    std::string u8((size_t)u8len, '\0');
    if (u8len > 0) WideCharToMultiByte(CP_UTF8, 0, folderPath.c_str(), (int)folderPath.size(), &u8[0], u8len, nullptr, nullptr);

    struct Header { DWORD code; DWORD size; };
    Header req = { kCmdGetFolderSize, (DWORD)u8.size() };
    DWORD n = 0;
    bool ok = WriteFile(h, &req, sizeof(req), &n, nullptr) && n == sizeof(req)
           && WriteFile(h, u8.data(), (DWORD)u8.size(), &n, nullptr) && n == u8.size();

    Header resp = {};
    ok = ok && ReadFile(h, &resp, sizeof(resp), &n, nullptr) && n == sizeof(resp);

    unsigned long long value = 0;
    if (ok && resp.code == kRespOk && resp.size == sizeof(value)) {
        ok = ReadFile(h, &value, sizeof(value), &n, nullptr) && n == sizeof(value);
    }
    if (!ok) t_lastError = GetLastError();
    else if (resp.code != kRespOk) t_lastError = resp.code;   // server-side status code (e.g. 404)
    CloseHandle(h);

    if (!ok) return QueryResult::error;
    if (value == kNotFoundSentinel) return QueryResult::notFound;
    sizeOut = value;
    return QueryResult::ok;
}

} // namespace everything
