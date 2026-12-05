// Smoke test for the built version.dll, run in CI on Windows (no game needed):
//   1. load it the way the game would and check a forwarded export works;
//   2. wait for its start-up (car list, keyboard hook, render hooks);
//   3. if D3D12 is available, present a few frames on our own swap chain and
//      check the overlay initialised and drew its "loaded" toast, and that a
//      frame can be copied out for "jump to car".
// Usage: smoke_test <folder holding version.dll and quicksearch\cars.json>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

static std::string read_log(const std::wstring& dir) {
    std::ifstream f(std::filesystem::path(dir + L"\\quicksearch\\quicksearch.log"));
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static bool wait_for(const std::wstring& dir, const char* text, int ms) {
    for (int t = 0; t < ms; t += 100) {
        if (read_log(dir).find(text) != std::string::npos) return true;
        Sleep(100);
    }
    return false;
}

static int fail(const std::wstring& dir, const char* why) {
    printf("FAIL: %s\n---- log ----\n%s\n", why, read_log(dir).c_str());
    return 1;
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) {
        printf("usage: smoke_test <dir>\n");
        return 2;
    }
    std::wstring dir = argv[1];
    DeleteFileW((dir + L"\\quicksearch\\quicksearch.log").c_str());
    SetEnvironmentVariableW(L"FH6QS_ANY_PROCESS", L"1");   // act as if this were the game
    SetEnvironmentVariableW(L"FH6QS_SELF_TEST", L"1");     // and grab a frame for "jump to car"

    HMODULE m = LoadLibraryW((dir + L"\\version.dll").c_str());
    if (!m) return fail(dir, "LoadLibrary(version.dll) failed");
    using SizeFn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    auto size_fn = reinterpret_cast<SizeFn>(reinterpret_cast<void*>(GetProcAddress(m, "GetFileVersionInfoSizeW")));
    if (!size_fn) return fail(dir, "GetFileVersionInfoSizeW not exported");
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    DWORD handle = 0;
    DWORD n = size_fn((std::wstring(sys) + L"\\kernel32.dll").c_str(), &handle);
    printf("forwarded GetFileVersionInfoSizeW(kernel32) = %lu\n", n);
    if (n == 0) return fail(dir, "forwarded export returned 0");

    if (!wait_for(dir, " cars\n", 10000)) return fail(dir, "car list not loaded");
    if (!wait_for(dir, "keyboard hook on", 5000)) return fail(dir, "keyboard hook not installed");
    if (!wait_for(dir, "Win32 key hooks on", 5000)) return fail(dir, "Win32 key hooks not installed");
    if (!wait_for(dir, "keyboard reads hooked", 5000)) return fail(dir, "DirectInput keyboard hooks not installed");
    if (read_log(dir).find("(in-game) " QS_VERSION_BASE "+") == std::string::npos) return fail(dir, "build id missing from the start line");
    bool hooks = wait_for(dir, "render hooks on", 15000);
    if (!hooks) {
        if (read_log(dir).find("render hooks failed") != std::string::npos) {
            printf("NOTE: no D3D12 on this machine; render part skipped\n%s\n", read_log(dir).c_str());
            return 0;
        }
        return fail(dir, "render hooks neither on nor failed");
    }

    // Our own little D3D12 "game".
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"QsSmoke";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"smoke", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 1280, 720,
                                nullptr, nullptr, wc.hInstance, nullptr);
    ID3D12Device* dev = nullptr;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) {
        printf("NOTE: D3D12 device unavailable; render part skipped\n");
        return 0;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue* q = nullptr;
    dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q));
    IDXGIFactory2* factory = nullptr;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = 1280;
    sd.Height = 720;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1* sc = nullptr;
    if (FAILED(factory->CreateSwapChainForHwnd(q, hwnd, &sd, nullptr, nullptr, &sc)))
        return fail(dir, "test swap chain creation failed");
    for (int i = 0; i < 60; ++i) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        sc->Present(1, 0);
    }
    if (!wait_for(dir, "overlay ready", 3000)) return fail(dir, "overlay never initialised on Present");
    // Jump to car copies the game's frame out of the back buffer.
    // (Captures happen inside Present, so keep presenting while waiting.)
    auto present_until = [&](const char* text, int frames) {
        for (int i = 0; i < frames; ++i) {
            if (read_log(dir).find(text) != std::string::npos) return true;
            sc->Present(1, 0);
            Sleep(10);
        }
        return read_log(dir).find(text) != std::string::npos;
    };
    if (!present_until("self-test capture: ok 1280x720", 300)) return fail(dir, "frame capture failed");
    // OCR may be missing on a server image; only report it.
    present_until("self-test ocr", 300);
    // Resizing must not crash or leak a back buffer reference (ResizeBuffers fails if we hold one).
    HRESULT hr = sc->ResizeBuffers(0, 1600, 900, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) return fail(dir, "ResizeBuffers failed with the overlay active");
    for (int i = 0; i < 30; ++i) sc->Present(1, 0);
    std::string log = read_log(dir);
    printf("---- log ----\n%s\nPASS\n", log.c_str());
    sc->Release();
    factory->Release();
    q->Release();
    dev->Release();
    DestroyWindow(hwnd);
    return 0;
}
