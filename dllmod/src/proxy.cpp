// version.dll proxy: the game loads this file instead of the system
// version.dll. Every export forwards to the real one in System32, which is
// loaded the first time any of them is called (never inside DllMain).
//
// The forwarders take eight pointer-sized arguments and pass them all on.
// On x64 that is safe for every version.dll export: none takes more than
// eight arguments or any floating-point ones, and extra arguments are just
// ignored by the real function.
#include <windows.h>

namespace {

HMODULE real_version() {
    static HMODULE mod = [] {
        wchar_t path[MAX_PATH];
        UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (n == 0 || n > MAX_PATH - 16) return HMODULE(nullptr);
        lstrcatW(path, L"\\version.dll");
        return LoadLibraryW(path);
    }();
    return mod;
}

using Fwd = INT_PTR(WINAPI*)(void*, void*, void*, void*, void*, void*, void*, void*);

Fwd resolve(const char* name) {
    HMODULE m = real_version();
    return m ? reinterpret_cast<Fwd>(GetProcAddress(m, name)) : nullptr;
}

}  // namespace

#define QS_FORWARD(name)                                                                          \
    extern "C" INT_PTR WINAPI Proxy_##name(void* a, void* b, void* c, void* d, void* e, void* f,   \
                                           void* g, void* h) {                                     \
        static Fwd fn = resolve(#name);                                                           \
        if (!fn) {                                                                                \
            SetLastError(ERROR_PROC_NOT_FOUND);                                                   \
            return 0;                                                                             \
        }                                                                                         \
        return fn(a, b, c, d, e, f, g, h);                                                        \
    }

QS_FORWARD(GetFileVersionInfoA)
QS_FORWARD(GetFileVersionInfoByHandle)
QS_FORWARD(GetFileVersionInfoExA)
QS_FORWARD(GetFileVersionInfoExW)
QS_FORWARD(GetFileVersionInfoSizeA)
QS_FORWARD(GetFileVersionInfoSizeExA)
QS_FORWARD(GetFileVersionInfoSizeExW)
QS_FORWARD(GetFileVersionInfoSizeW)
QS_FORWARD(GetFileVersionInfoW)
QS_FORWARD(VerFindFileA)
QS_FORWARD(VerFindFileW)
QS_FORWARD(VerInstallFileA)
QS_FORWARD(VerInstallFileW)
QS_FORWARD(VerLanguageNameA)
QS_FORWARD(VerLanguageNameW)
QS_FORWARD(VerQueryValueA)
QS_FORWARD(VerQueryValueW)
