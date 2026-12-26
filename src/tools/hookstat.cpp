// hookstat: read the FolderSizeHook counters from a running explorer.exe via CreateRemoteThread on
// the exported FolderSizeHook_GetStats. Usage: hookstat.exe [pid]   (default: every explorer.exe)
//
// IMPORTANT: this tool must never LoadLibrary("FolderSizeHook.dll") into itself. Doing so runs
// DllMain here, which starts the worker that installs Detours hooks, loads dbghelp, and so on - and
// that process dying mid-install is a reliable way to take the injected explorers down with it
// (0xc0000409). Instead the export address is resolved in the REMOTE image with ReadProcessMemory:
// the remote module is really loaded, so its RVAs are valid addresses (base + RVA).
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <shlwapi.h>
#include <stdio.h>
#include <string>
#include <vector>
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shlwapi.lib")

static const wchar_t kDllName[] = L"FolderSizeHook.dll";
static const char kExport[] = "FolderSizeHook_GetStats";

struct Remote { DWORD pid; HANDLE proc; HMODULE remoteDll; };

static bool FindInjected(std::vector<Remote>& out) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = {}; pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"explorer.exe") != 0) continue;
        HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pe.th32ProcessID);
        if (!proc) continue;
        HMODULE mods[2048]; DWORD needed = 0;
        HMODULE found = nullptr;
        if (EnumProcessModulesEx(proc, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) {
            int n = (int)(needed / sizeof(HMODULE)); if (n > _countof(mods)) n = _countof(mods);
            for (int i = 0; i < n; i++) {
                wchar_t m[MAX_PATH];
                if (GetModuleFileNameExW(proc, mods[i], m, MAX_PATH) && _wcsicmp(PathFindFileNameW(m), kDllName) == 0) { found = mods[i]; break; }
            }
        }
        if (found) out.push_back({ pe.th32ProcessID, proc, found }); else CloseHandle(proc);
    }
    CloseHandle(snap);
    return !out.empty();
}

template <typename T> static bool RemoteRead(HANDLE proc, DWORD64 addr, T& out) {
    SIZE_T rd = 0;
    return ReadProcessMemory(proc, (LPCVOID)addr, &out, sizeof(out), &rd) && rd == sizeof(out);
}

// Address of an export in the REMOTE image. Everything is read from the target process; the
// export tables are tiny (a handful of entries), so the cost is a few ReadProcessMemory calls.
static DWORD64 RemoteExport(HANDLE proc, HMODULE remoteBase, const char* name) {
    DWORD64 base = (DWORD64)remoteBase;
    IMAGE_DOS_HEADER dos; if (!RemoteRead(proc, base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) return 0;
    IMAGE_NT_HEADERS64 nt; if (!RemoteRead(proc, base + dos.e_lfanew, nt) || nt.Signature != IMAGE_NT_SIGNATURE) return 0;
    DWORD expRva = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
    if (!expRva) return 0;
    IMAGE_EXPORT_DIRECTORY exp; if (!RemoteRead(proc, base + expRva, exp)) return 0;
    std::vector<DWORD> names(exp.NumberOfNames); std::vector<WORD> ord(exp.NumberOfNames);
    if (!ReadProcessMemory(proc, (LPCVOID)(base + exp.AddressOfNames), names.data(), names.size() * sizeof(DWORD), nullptr)) return 0;
    if (!ReadProcessMemory(proc, (LPCVOID)(base + exp.AddressOfNameOrdinals), ord.data(), ord.size() * sizeof(WORD), nullptr)) return 0;
    char nm[128];
    for (DWORD i = 0; i < exp.NumberOfNames; i++) {
        SIZE_T rd = 0;
        if (!ReadProcessMemory(proc, (LPCVOID)(base + names[i]), nm, sizeof(nm) - 1, &rd)) continue;
        nm[rd] = 0;
        if (strcmp(nm, name) == 0) {
            DWORD fnRva = 0;
            if (!RemoteRead(proc, base + exp.AddressOfFunctions + ord[i] * sizeof(DWORD), fnRva)) return 0;
            return base + fnRva;
        }
    }
    return 0;
}

// Runs a no-argument exported function (DWORD WINAPI(LPVOID)) in the remote process and returns its
// exit code, or 0xFFFFFFFF on failure.
static DWORD RemoteCall0(HANDLE proc, const char* exportName) {
    HMODULE mods[2048]; DWORD needed = 0;
    if (!EnumProcessModulesEx(proc, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) return 0xFFFFFFFF;
    int n = (int)(needed / sizeof(HMODULE)); if (n > _countof(mods)) n = _countof(mods);
    HMODULE base = nullptr;
    for (int i = 0; i < n; i++) {
        wchar_t m[MAX_PATH];
        if (GetModuleFileNameExW(proc, mods[i], m, MAX_PATH) && _wcsicmp(PathFindFileNameW(m), kDllName) == 0) { base = mods[i]; break; }
    }
    if (!base) return 0xFFFFFFFF;
    DWORD64 fnAddr = RemoteExport(proc, base, exportName);
    if (!fnAddr) return 0xFFFFFFFF;
    HANDLE th = CreateRemoteThread(proc, nullptr, 0, (LPTHREAD_START_ROUTINE)fnAddr, nullptr, 0, nullptr);
    if (!th) return 0xFFFFFFFF;
    DWORD code = 0xFFFFFFFF;
    if (WaitForSingleObject(th, 5000) == WAIT_OBJECT_0) GetExitCodeThread(th, &code);
    CloseHandle(th);
    return code;
}

int wmain(int argc, wchar_t** argv) {
    std::vector<Remote> targets;
    if (!FindInjected(targets)) { wprintf(L"no explorer.exe has FolderSizeHook.dll loaded\n"); return 1; }
    bool reload = (argc > 1 && wcscmp(argv[1], L"--reload") == 0);
    DWORD wantPid = (!reload && argc > 1) ? (DWORD)_wtoi(argv[1]) : 0;
    for (auto& t : targets) {
        if (wantPid && t.pid != wantPid) continue;
        if (reload) {
            DWORD r = RemoteCall0(t.proc, "FolderSizeHook_ReloadConfig");
            if (r == 0xFFFFFFFF) wprintf(L"pid %lu: reload call failed (older DLL without FolderSizeHook_ReloadConfig?)\n", t.pid);
            else wprintf(L"pid %lu: reloaded FolderSizeHook.ini -> FolderUnit=%ls FileUnit=%ls\n", t.pid, (r & 1) ? L"auto" : L"kb", (r & 2) ? L"auto" : L"kb");
            continue;
        }
        DWORD64 fnAddr = RemoteExport(t.proc, t.remoteDll, kExport);
        if (!fnAddr) { wprintf(L"pid %lu: export %hs not found in remote image\n", t.pid, kExport); continue; }
        LPTHREAD_START_ROUTINE fn = (LPTHREAD_START_ROUTINE)fnAddr;
        LONG64* remote = (LONG64*)VirtualAllocEx(t.proc, nullptr, 19 * sizeof(LONG64), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remote) { wprintf(L"pid %lu: VirtualAllocEx failed %lu\n", t.pid, GetLastError()); continue; }
        HANDLE th = CreateRemoteThread(t.proc, nullptr, 0, fn, remote, 0, nullptr);
        if (!th) { wprintf(L"pid %lu: CreateRemoteThread failed %lu\n", t.pid, GetLastError()); VirtualFreeEx(t.proc, remote, 0, MEM_RELEASE); continue; }
        DWORD wr = WaitForSingleObject(th, 5000); CloseHandle(th);
        LONG64 v[19] = {};
        SIZE_T rd = 0;
        ReadProcessMemory(t.proc, remote, v, sizeof(v), &rd);
        VirtualFreeEx(t.proc, remote, 0, MEM_RELEASE);
        if (wr != WAIT_OBJECT_0) { wprintf(L"pid %lu: remote thread did not finish (%lu)\n", t.pid, GetLastError()); continue; }
        if (rd != sizeof(v)) { wprintf(L"pid %lu: read back failed\n", t.pid); continue; }
        wprintf(L"pid %lu\n", t.pid);
        wprintf(L"  Item_GetValue(Size)     : %lld\n", v[11]);
        wprintf(L"  _GetItemProperty        : %lld calls, %lld re-extracted\n", v[9], v[10]);
        wprintf(L"  _GetSize (folder) calls : %lld\n", v[0]);
        wprintf(L"  cache hits / misses    : %lld / %lld\n", v[1], v[2]);
        wprintf(L"  BuildChildPath         : %lld calls, %lld us total, %.1f us avg\n", v[3], v[4], v[3] ? (double)v[4] / v[3] : 0.0);
        wprintf(L"  Everything pipe        : %lld queries, %lld us total, %.1f us avg, %lld errors\n", v[5], v[6], v[5] ? (double)v[6] / v[5] : 0.0, v[7]);
        wprintf(L"  not indexed (skipped)  : %lld\n", v[8]);
        wprintf(L"  Item_GetValue(Size) ret : UI8=%lld BSTR=%lld other=%lld  accessMode mask=0x%llX\n", v[12], v[13], v[14], v[15]);
        wprintf(L"  PSFormatForDisplayAlloc : %lld calls, folders %lld + files %lld reformatted\n", v[16], v[17], v[18]);
    }
    for (auto& t : targets) CloseHandle(t.proc);
    return 0;
}
