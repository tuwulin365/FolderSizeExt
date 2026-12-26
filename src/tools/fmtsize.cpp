// Console tool: compare the shell's / property system's size formatters on the same byte counts, to
// find which one produces Explorer's Details-view "Size" text ("583 KB" for 596020 bytes,
// "3,667,788 KB" for 3755814723 - integer KB with the locale's thousands separator).
// Usage: fmtsize.exe <bytes> [...]
#include <windows.h>
#include <propkey.h>
#include <propvarutil.h>
#include <propsys.h>
#include <shlwapi.h>
#include <stdio.h>
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    wprintf(L"%20s  %-16s %-16s %s\n", L"bytes", L"KBSize", L"PSFormat", L"PSFormat(ALWAYSKB)");
    for (int i = 1; i < argc; i++) {
        unsigned long long v = _wcstoui64(argv[i], nullptr, 10);
        wchar_t a[64] = L"", b[64] = L"", c[64] = L"";
        StrFormatKBSizeW((LONGLONG)v, a, 64);
        PROPVARIANT pv; PropVariantInit(&pv); pv.vt = VT_UI8; pv.uhVal.QuadPart = v;
        PSFormatForDisplay(PKEY_Size, pv, PDFF_DEFAULT, b, 64);
        PSFormatForDisplay(PKEY_Size, pv, PDFF_ALWAYSKB, c, 64);
        wprintf(L"%20llu  %-16s %-16s %s\n", v, a, b, c);
        PropVariantClear(&pv);
    }
    CoUninitialize();
    return 0;
}
