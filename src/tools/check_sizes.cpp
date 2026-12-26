// Cross-check tool: ask Everything via the same pipe client the hook uses, so the numbers can be
// compared with what the Explorer details view shows. With no arguments it queries six well-known
// folders; otherwise each argument is a folder path.
#include <windows.h>
#include <stdio.h>
#include <string>
#include <vector>
#include "../hook/everything_pipe.h"

int wmain(int argc, wchar_t** argv) {
    std::vector<std::wstring> paths;
    for (int i = 1; i < argc; i++) paths.push_back(argv[i]);
    if (paths.empty()) {
        const wchar_t* def[] = { L"C:\\AMD", L"C:\\out", L"C:\\Program Files", L"C:\\Program Files (x86)", L"C:\\Windows", L"C:\\Users" };
        for (const wchar_t* p : def) paths.push_back(p);
    }
    if (!everything::IsRunning()) { wprintf(L"Everything is not running (pipe missing)\n"); return 2; }
    for (const auto& p : paths) {
        unsigned long long size = 0;
        everything::QueryResult r = everything::GetFolderSize(p, size);
        const wchar_t* rs = r == everything::QueryResult::ok ? L"ok" : r == everything::QueryResult::notRunning ? L"notRunning"
                          : r == everything::QueryResult::notFound ? L"notFound" : L"error";
        std::wstring detail;
        if (r != everything::QueryResult::ok && everything::LastError()) detail = L"  (code " + std::to_wstring(everything::LastError()) + L")";
        wprintf(L"%-26ls %-10ls size=%14llu  KB=%10llu  GB=%.2f%ls\n", p.c_str(), rs, size, size / 1024, size / 1073741824.0, detail.c_str());
    }
    return 0;
}
