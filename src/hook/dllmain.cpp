// DLL entry. Loader-lock rules: do nothing here beyond recording the instance and starting a
// worker thread. All PDB/DbgHelp/Detours work happens on the worker.
#include "hooks.h"
#include <windows.h>
#include <shlobj.h>
#include <string>

static HMODULE g_self;
static HANDLE g_worker = nullptr;
static HANDLE g_readyEvent = nullptr;   // signaled once the install attempt finished (success or not)
static bool g_result = false;

static std::wstring SelfDir() {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(g_self, p, MAX_PATH);
    std::wstring s = p; return s.substr(0, s.find_last_of(L'\\'));
}

static std::wstring SymbolCacheDir() { return SelfDir() + L"\\symbols"; }

static void Log(const std::wstring& line) {
    // Simple append log next to the DLL; invaluable when debugging an injected DLL.
    std::wstring path = SelfDir() + L"\\foldersize_hook.log";
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        SYSTEMTIME st; GetLocalTime(&st);
        wchar_t prefix[64]; swprintf_s(prefix, L"[%04u-%02u-%02u %02u:%02u:%02u pid=%lu tid=%lu] ", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId(), GetCurrentThreadId());
        DWORD w; WriteFile(h, prefix, (DWORD)(wcslen(prefix) * 2), &w, nullptr);
        WriteFile(h, line.c_str(), (DWORD)(line.size() * 2), &w, nullptr);
        WriteFile(h, L"\r\n", 4, &w, nullptr);
        CloseHandle(h);
    }
}

static DWORD WINAPI Worker(LPVOID) {
    hooks::InstallReport rep;
    {
        wchar_t b[200]; swprintf_s(b, L"worker start: cache=%s", SymbolCacheDir().c_str()); Log(b);
    }
    g_result = hooks::Install(SymbolCacheDir(), rep);
    for (auto& l : rep.lines) Log(l);
    if (!g_result) Log(L"INSTALL FAILED: " + rep.error);
    // NOTE: no SHChangeNotify(SHCNE_ASSOCCHANGED) here. It rebuilds file associations in every
    // shell process (heavy, and it is what crashed explorers when a diagnostic tool loaded this
    // DLL into itself), and measurements showed it does not make already-open views re-query
    // System.Size anyway: the CDefCollection cache is only dropped by navigating away and back.
    SetEvent(g_readyEvent);
    return 0;
}

extern "C" __declspec(dllexport) DWORD WINAPI FolderSizeHook_Status() {
    // Returns 1 if hooks are installed, 0 if not (yet), 2 if install failed.
    if (!g_readyEvent) return 0;
    if (WaitForSingleObject(g_readyEvent, 0) != WAIT_OBJECT_0) return 0;
    return g_result ? 1 : 2;
}

// Fills out[0..18] with the Stats counters (see hooks.h for the order). Designed to be callable via
// CreateRemoteThread: single pointer argument, writes plain int64s, returns the count written.
extern "C" __declspec(dllexport) DWORD WINAPI FolderSizeHook_GetStats(LONG64* out) {
    if (!out) return 0;
    hooks::Stats s = hooks::GetStats();
    const LONG64 v[] = { s.getSizeCalls, s.cacheHits, s.cacheMisses, s.buildPathCalls, s.buildPathUs,
                         s.pipeQueries, s.pipeUs, s.pipeErrors, s.notIndexed,
                         s.getItemPropertyCalls, s.reextractCalls, s.itemGetValueSizeCalls,
                         s.igvRetUi8, s.igvRetBstr, s.igvRetOther, s.igvAccessMask,
                         s.fmtCalls, s.fmtAuto, s.fmtFileAuto };
    for (int i = 0; i < 19; i++) out[i] = v[i];
    return 19;
}

// Re-reads FolderSizeHook.ini (FolderUnit=kb|auto for folders, FileUnit=kb|auto for files). Callable via
// CreateRemoteThread: no arguments. Returns bit 0 = folders auto, bit 1 = files auto. hookstat.exe
// --reload uses this so a settings change does not need an Explorer restart; already-painted rows
// update on the next navigation / F5.
extern "C" __declspec(dllexport) DWORD WINAPI FolderSizeHook_ReloadConfig(LPVOID) {
    hooks::ReloadConfig();
    return (hooks::GetSizeUnit() == hooks::SizeUnit::auto_ ? 1 : 0) | (hooks::GetFileSizeUnit() == hooks::SizeUnit::auto_ ? 2 : 0);
}

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        g_self = h;
        DisableThreadLibraryCalls(h);
        // Escape hatch for diagnostic tools that must NOT install hooks into themselves: any process
        // started with FOLDERSIZE_HOOK_NO_INSTALL set gets the exports but no worker thread.
        if (GetEnvironmentVariableW(L"FOLDERSIZE_HOOK_NO_INSTALL", nullptr, 0) > 0) break;
        g_readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        g_worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        break;
    case DLL_PROCESS_DETACH:
        // Never detach hooks here: other threads may be executing inside trampolines that live in
        // this image. The DLL stays mapped until explorer exits.
        if (g_worker) CloseHandle(g_worker);
        if (g_readyEvent) CloseHandle(g_readyEvent);
        break;
    }
    return TRUE;
}
