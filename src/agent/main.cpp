// FolderSizeAgent: finds every explorer.exe (the shell process AND each "/factory,...-Embedding"
// folder-window process), injects FolderSizeHook.dll into those that don't have it yet, and keeps
// doing so every couple of seconds so that explorer restarts / new window processes are covered.
// After a fresh injection it nudges open Explorer windows to refresh so sizes appear immediately.
#include <windows.h>
#include <tlhelp32.h>
#define PSAPI_VERSION 2        // pull LIST_MODULES_64 etc. from psapi.h; link against psapi.lib for the K32* forwarders
#include <psapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdarg.h>
#include <string>
#include <vector>
#include <map>

#pragma comment(lib, "psapi.lib")

static const wchar_t kDllName[] = L"FolderSizeHook.dll";
static const DWORD kPollMs = 2000;

struct Injected { DWORD pid; FILETIME started; };

static std::wstring ExeDir() {
    wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p; return s.substr(0, s.find_last_of(L'\\'));
}

static std::wstring DllPath() { return ExeDir() + L"\\" + kDllName; }

// Logs to foldersize_agent.log next to the exe (UTF-16, same as the DLL's log). The agent is a GUI
// subsystem binary with no console, so there is no stdout to write to; a file also survives the
// process and is what uninstall.ps1 keeps for diagnosis.
static void Log(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap; va_start(ap, fmt); vswprintf_s(buf, fmt, ap); va_end(ap);
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t line[1200];
    swprintf_s(line, L"[%04u-%02u-%02u %02u:%02u:%02u] %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, buf);
    std::wstring path = ExeDir() + L"\\foldersize_agent.log";
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    if (GetFileSize(h, nullptr) == 0) { DWORD w; WriteFile(h, "\xFF\xFE", 2, &w, nullptr); }   // BOM so Get-Content -Encoding Unicode reads it
    DWORD written; WriteFile(h, line, (DWORD)(wcslen(line) * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(h);
}

static bool GetProcessStartTime(HANDLE proc, FILETIME& ft) {
    FILETIME c, e, k, u;
    if (!GetProcessTimes(proc, &c, &e, &k, &u)) return false;
    ft = c; return true;
}

static bool FileTimeEq(const FILETIME& a, const FILETIME& b) { return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime; }

static bool IsExplorerExe(HANDLE proc) {
    wchar_t path[MAX_PATH];
    DWORD n = (DWORD)_countof(path);
    if (!QueryFullProcessImageNameW(proc, 0, path, &n)) return false;
    return _wcsicmp(path, L"C:\\Windows\\explorer.exe") == 0;
}

static bool HasOurDll(HANDLE proc) {
    HMODULE mods[2048]; DWORD needed = 0;
    if (!EnumProcessModulesEx(proc, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) return false;
    int count = (int)(needed / sizeof(HMODULE));
    if (count > _countof(mods)) count = _countof(mods);
    for (int i = 0; i < count; i++) {
        wchar_t m[MAX_PATH];
        if (GetModuleFileNameExW(proc, mods[i], m, MAX_PATH) && _wcsicmp(m, DllPath().c_str()) == 0) return true;
    }
    return false;
}

// Classic CreateRemoteThread(LoadLibraryW). Works for same-bitness, same-session, same-integrity
// targets, which is exactly the explorer.exe situation for a per-user agent with UAC off or the
// agent running at the same integrity level as explorer.
static bool Inject(DWORD pid, std::wstring& err) {
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!proc) { err = L"OpenProcess failed " + std::to_wstring(GetLastError()); return false; }
    bool ok = false;
    LPVOID remote = nullptr;
    do {
        std::wstring dll = DllPath();
        SIZE_T cb = (dll.size() + 1) * sizeof(wchar_t);
        remote = VirtualAllocEx(proc, nullptr, cb, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remote) { err = L"VirtualAllocEx failed " + std::to_wstring(GetLastError()); break; }
        if (!WriteProcessMemory(proc, remote, dll.c_str(), cb, nullptr)) { err = L"WriteProcessMemory failed " + std::to_wstring(GetLastError()); break; }
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        auto pLoadLibraryW = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
        HANDLE th = CreateRemoteThread(proc, nullptr, 0, pLoadLibraryW, remote, 0, nullptr);
        if (!th) { err = L"CreateRemoteThread failed " + std::to_wstring(GetLastError()); break; }
        if (WaitForSingleObject(th, 15000) != WAIT_OBJECT_0) { err = L"LoadLibrary thread timed out"; CloseHandle(th); break; }
        DWORD exitCode = 0; GetExitCodeThread(th, &exitCode); CloseHandle(th);
        if (exitCode == 0) { err = L"LoadLibraryW returned NULL in target (DLL or a dependency missing)"; break; }
        ok = true;
    } while (false);
    // Free the path buffer; the DLL itself stays loaded (refcount held by the loader).
    if (remote) VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    return ok;
}

// Ask every top-level Explorer window (class CabinetWClass) to refresh its view.
static void PostF5(HWND h) {
    PostMessageW(h, WM_KEYDOWN, VK_F5, 0);
    PostMessageW(h, WM_KEYUP, VK_F5, 0);
}

static BOOL CALLBACK FindDefViewProc(HWND h, LPARAM lp) {
    wchar_t cls[64];
    if (GetClassNameW(h, cls, 64) && wcscmp(cls, L"SHELLDLL_DefView") == 0) { *(HWND*)lp = h; return FALSE; }
    return TRUE;
}

static BOOL CALLBACK EnumWndProc(HWND h, LPARAM /*lp*/) {
    wchar_t cls[64];
    if (!GetClassNameW(h, cls, 64) || wcscmp(cls, L"CabinetWClass") != 0) return TRUE;
    // On Win10 the view is nested: CabinetWClass > ShellTabWindowClass > DUIViewWndClassName >
    // SHELLDLL_DefView. It handles F5 directly; fall back to the top-level window if not found.
    HWND defView = nullptr;
    EnumChildWindows(h, FindDefViewProc, (LPARAM)&defView);
    if (defView) PostF5(defView); else PostF5(h);
    return TRUE;
}

static void RefreshExplorerWindows() {
    EnumWindows(EnumWndProc, 0);
}

int wmain() {
    // Single instance guard. A mutex can briefly outlive the process that owned it (the kernel
    // releases it asynchronously after a kill), so retry for a few seconds before giving up.
    HANDLE mutex = nullptr;
    for (int i = 0; i < 25; i++) {
        mutex = CreateMutexW(nullptr, TRUE, L"Local\\FolderSizeExtAgent");
        if (mutex && GetLastError() != ERROR_ALREADY_EXISTS) break;
        if (mutex) { CloseHandle(mutex); mutex = nullptr; }
        Sleep(200);
    }
    if (!mutex) { Log(L"another agent is already running; exiting"); return 0; }

    std::wstring dll = DllPath();
    if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) { Log(L"missing %s", dll.c_str()); return 1; }
    Log(L"agent started; dll=%s", dll.c_str());

    std::map<DWORD, Injected> injected;
    while (true) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe = {}; pe.dwSize = sizeof(pe);
            for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
                if (_wcsicmp(pe.szExeFile, L"explorer.exe") != 0) continue;
                HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pe.th32ProcessID);
                if (!proc) continue;
                FILETIME started{};
                bool isExplorer = IsExplorerExe(proc);
                if (isExplorer) GetProcessStartTime(proc, started);
                bool has = isExplorer && HasOurDll(proc);
                CloseHandle(proc);
                if (!isExplorer) continue;
                auto it = injected.find(pe.th32ProcessID);
                if (it != injected.end() && FileTimeEq(it->second.started, started)) continue; // already handled this process instance
                if (has) { injected[pe.th32ProcessID] = { pe.th32ProcessID, started }; continue; }
                std::wstring err;
                if (Inject(pe.th32ProcessID, err)) {
                    Log(L"injected into explorer pid %lu", pe.th32ProcessID);
                    injected[pe.th32ProcessID] = { pe.th32ProcessID, started };
                    // Ask open views to repaint. Measured behaviour on Win10 19044: F5 re-enumerates
                    // the view but CDefCollection keeps its property cache, so a window that was
                    // already showing a folder stays blank until the user navigates away and back.
                    // Kept because it is cheap and does make windows opened after injection show
                    // sizes one repaint sooner; do not rely on it for already-open windows.
                    RefreshExplorerWindows();
                } else {
                    Log(L"inject pid %lu failed: %s", pe.th32ProcessID, err.c_str());
                    // Do not record; retry next poll. (A process we cannot open will log every poll;
                    // acceptable for a per-user tool, and avoids permanently missing a process that
                    // becomes accessible later.)
                }
            }
            CloseHandle(snap);
        }
        Sleep(kPollMs);
    }
    return 0;
}
