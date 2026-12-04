// Drawing inside the game's own frame: hook the DXGI swap chain's Present and
// draw Dear ImGui into the back buffer just before it is shown. This is how
// in-game overlays such as FH6's NFS dashboards mod work, and it keeps the
// search visible in exclusive fullscreen.
//
// Only graphics API calls are hooked (DXGI / D3D12 functions outside the game's
// own code). Nothing in the game's memory is read or written.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx12.h"

#include "app.hpp"

namespace qs {
namespace {

// vtable slots (from the COM interface declarations, in order).
constexpr int kFactoryCreateSwapChain = 10;        // IDXGIFactory::CreateSwapChain
constexpr int kFactoryCreateSwapChainForHwnd = 15; // IDXGIFactory2::CreateSwapChainForHwnd
constexpr int kSwapChainPresent = 8;               // IDXGISwapChain::Present
constexpr int kSwapChainResizeBuffers = 13;        // IDXGISwapChain::ResizeBuffers
constexpr int kSwapChainPresent1 = 22;             // IDXGISwapChain1::Present1
constexpr int kSwapChainResizeBuffers1 = 39;       // IDXGISwapChain3::ResizeBuffers1
constexpr int kQueueExecuteCommandLists = 10;      // ID3D12CommandQueue::ExecuteCommandLists

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT,
                                                     const UINT*, IUnknown* const*);
using ExecuteCommandListsFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateSwapChainForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                             const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*,
                                                             IDXGISwapChain1**);

PresentFn o_present = nullptr;
Present1Fn o_present1 = nullptr;
ResizeBuffersFn o_resize = nullptr;
ResizeBuffers1Fn o_resize1 = nullptr;
ExecuteCommandListsFn o_execute = nullptr;
CreateSwapChainFn o_create = nullptr;
CreateSwapChainForHwndFn o_create_hwnd = nullptr;

// Which command queue presents to which swap chain, from swap chain creation.
std::mutex g_queue_mu;
std::unordered_map<IDXGISwapChain*, ID3D12CommandQueue*> g_queue_for;
// Fallback when the swap chain was created before our hooks: the last direct queue seen.
std::atomic<ID3D12CommandQueue*> g_last_direct_queue{nullptr};

template <class T>
void release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

void** vtable(void* com) { return *reinterpret_cast<void***>(com); }

void forget_swap_chain(IDXGISwapChain* sc);

void remember_queue(IUnknown* device, IDXGISwapChain* sc) {
    if (!device || !sc) return;
    forget_swap_chain(sc);   // a new swap chain may reuse a dead one's address
    ID3D12CommandQueue* q = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&q)))) {
        std::lock_guard<std::mutex> lock(g_queue_mu);
        auto& slot = g_queue_for[sc];
        if (slot) slot->Release();
        slot = q;   // keeps the reference
        log("swap chain %p created on queue %p", static_cast<void*>(sc), static_cast<void*>(q));
    }
}

ID3D12CommandQueue* queue_for(IDXGISwapChain* sc) {
    {
        std::lock_guard<std::mutex> lock(g_queue_mu);
        auto it = g_queue_for.find(sc);
        if (it != g_queue_for.end()) return it->second;
    }
    return g_last_direct_queue.load();
}

// ---------------------------------------------------------------- renderer

struct Renderer {
    IDXGISwapChain* sc = nullptr;   // not ref-counted: the game owns it
    IDXGISwapChain3* sc3 = nullptr; // not ref-counted either (released right after QI)
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12DescriptorHeap* rtv_heap = nullptr;
    ID3D12DescriptorHeap* srv_heap = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE fence_event = nullptr;
    UINT64 fence_value = 0;
    struct Frame {
        ID3D12CommandAllocator* alloc = nullptr;
        UINT64 fence_value = 0;
    };
    std::vector<Frame> frames;
    UINT rtv_step = 0;
    UINT width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool imgui_dx12 = false;
    bool ready = false;
    bool failed = false;            // gave up on this swap chain
    Fonts fonts;
    std::chrono::steady_clock::time_point last_present;
    std::chrono::steady_clock::time_point last_frame;

    void wait_gpu() {
        if (!fence || !queue) return;
        ++fence_value;
        if (SUCCEEDED(queue->Signal(fence, fence_value)) && fence->GetCompletedValue() < fence_value) {
            fence->SetEventOnCompletion(fence_value, fence_event);
            WaitForSingleObject(fence_event, 2000);
        }
    }

    void teardown() {
        if (ready) wait_gpu();
        if (imgui_dx12) {
            ImGui_ImplDX12_Shutdown();
            imgui_dx12 = false;
        }
        for (auto& f : frames) release(f.alloc);
        frames.clear();
        release(list);
        release(rtv_heap);
        release(srv_heap);
        release(fence);
        if (fence_event) {
            CloseHandle(fence_event);
            fence_event = nullptr;
        }
        release(device);
        queue = nullptr;   // owned by g_queue_for / the game
        sc = nullptr;
        sc3 = nullptr;
        ready = false;
    }

    bool init(IDXGISwapChain* chain) {
        teardown();
        sc = chain;
        failed = true;   // until everything below works
        queue = queue_for(chain);
        if (!queue) return false;   // try again next frame, once the game has used a queue
        if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&sc3)))) return false;
        sc3->Release();   // same object as chain; we don't keep our own reference
        if (FAILED(chain->GetDevice(IID_PPV_ARGS(&device)))) {
            log("swap chain is not D3D12; overlay off");
            return false;
        }
        DXGI_SWAP_CHAIN_DESC desc{};
        chain->GetDesc(&desc);
        width = desc.BufferDesc.Width;
        height = desc.BufferDesc.Height;
        format = desc.BufferDesc.Format;
        UINT count = desc.BufferCount;
        if (width == 0 || height == 0) {
            RECT r{};
            GetClientRect(desc.OutputWindow, &r);
            width = static_cast<UINT>(r.right - r.left);
            height = static_cast<UINT>(r.bottom - r.top);
        }
        D3D12_DESCRIPTOR_HEAP_DESC rtv{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, count, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        D3D12_DESCRIPTOR_HEAP_DESC srv{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        if (FAILED(device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&rtv_heap))) ||
            FAILED(device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&srv_heap))))
            return false;
        rtv_step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        frames.resize(count);
        for (auto& f : frames)
            if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.alloc))))
                return false;
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frames[0].alloc, nullptr,
                                             IID_PPV_ARGS(&list))))
            return false;
        list->Close();
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        if (!ImGui::GetCurrentContext()) {
            ImGui::CreateContext();
            ImGuiIO& io = ImGui::GetIO();
            io.IniFilename = nullptr;
            io.LogFilename = nullptr;
            io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        }
        fonts = build_fonts(static_cast<float>(height));
        ImGui_ImplDX12_InitInfo info;
        info.Device = device;
        info.CommandQueue = queue;
        info.NumFramesInFlight = static_cast<int>(count);
        info.RTVFormat = format;
        info.DSVFormat = DXGI_FORMAT_UNKNOWN;
        info.SrvDescriptorHeap = srv_heap;
        info.LegacySingleSrvCpuDescriptor = srv_heap->GetCPUDescriptorHandleForHeapStart();
        info.LegacySingleSrvGpuDescriptor = srv_heap->GetGPUDescriptorHandleForHeapStart();
        if (!ImGui_ImplDX12_Init(&info)) return false;
        imgui_dx12 = true;
        ready = true;
        failed = false;
        last_frame = std::chrono::steady_clock::now();
        log("overlay ready: %ux%u, %u buffers, format %d", width, height, count, static_cast<int>(format));
        return true;
    }

    void draw() {
        UINT idx = sc3->GetCurrentBackBufferIndex();
        if (idx >= frames.size()) return;
        Frame& fr = frames[idx];
        if (fence->GetCompletedValue() < fr.fence_value) {
            fence->SetEventOnCompletion(fr.fence_value, fence_event);
            WaitForSingleObject(fence_event, 1000);
            if (fence->GetCompletedValue() < fr.fence_value) return;   // GPU still busy: skip, never reuse a live allocator
        }
        ID3D12Resource* back = nullptr;
        if (FAILED(sc3->GetBuffer(idx, IID_PPV_ARGS(&back)))) return;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(idx) * rtv_step;
        device->CreateRenderTargetView(back, nullptr, rtv);

        auto now = std::chrono::steady_clock::now();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
        io.DeltaTime = std::max(1e-4f, std::chrono::duration<float>(now - last_frame).count());
        last_frame = now;
        ImGui_ImplDX12_NewFrame();
        ImGui::NewFrame();
        app_draw(ImGui::GetForegroundDrawList(), io.DisplaySize.x, io.DisplaySize.y, fonts);
        ImGui::Render();

        fr.alloc->Reset();
        list->Reset(fr.alloc, nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = back;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &b);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->SetDescriptorHeaps(1, &srv_heap);
        ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), list);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(1, &b);
        list->Close();
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence, ++fence_value);
        fr.fence_value = fence_value;
        back->Release();
    }
};

Renderer g_r;
std::mutex g_render_mu;   // Present and ResizeBuffers may come from different threads
std::atomic<bool> g_logged_first_present{false};

void forget_swap_chain(IDXGISwapChain* sc) {
    std::lock_guard<std::mutex> lock(g_render_mu);
    if (sc == g_r.sc) g_r.teardown();
}

void on_present(IDXGISwapChain* sc) {
    std::lock_guard<std::mutex> lock(g_render_mu);
    if (!g_logged_first_present.exchange(true)) log("first Present seen");
    auto now = std::chrono::steady_clock::now();
    app_tick();
    if (!app_wants_draw()) {
        if (sc == g_r.sc) g_r.last_present = now;
        return;
    }
    if (sc != g_r.sc) {
        // Several swap chains (e.g. frame generation): stay on ours unless it went quiet.
        if (g_r.sc && now - g_r.last_present < std::chrono::milliseconds(500)) return;
        if (!g_r.init(sc) && g_r.failed) {
            g_r.teardown();
            return;   // retried on a later frame
        }
    }
    g_r.last_present = now;
    if (g_r.ready) g_r.draw();
}

HRESULT STDMETHODCALLTYPE hk_present(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (!(flags & DXGI_PRESENT_TEST)) on_present(sc);
    return o_present(sc, sync, flags);
}

HRESULT STDMETHODCALLTYPE hk_present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    if (!(flags & DXGI_PRESENT_TEST)) on_present(sc);
    return o_present1(sc, sync, flags, p);
}

void before_resize(IDXGISwapChain* sc) {
    std::lock_guard<std::mutex> lock(g_render_mu);
    if (sc == g_r.sc) g_r.teardown();   // rebuilt at the new size on the next frame we draw
}

HRESULT STDMETHODCALLTYPE hk_resize(IDXGISwapChain* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT flags) {
    before_resize(sc);
    return o_resize(sc, n, w, h, f, flags);
}

HRESULT STDMETHODCALLTYPE hk_resize1(IDXGISwapChain3* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT flags,
                                     const UINT* mask, IUnknown* const* queues) {
    before_resize(sc);
    return o_resize1(sc, n, w, h, f, flags, mask, queues);
}

void STDMETHODCALLTYPE hk_execute(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists) {
    if (!g_last_direct_queue.load(std::memory_order_relaxed)) {
        D3D12_COMMAND_QUEUE_DESC d = q->GetDesc();
        if (d.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) g_last_direct_queue = q;
    }
    o_execute(q, n, lists);
}

HRESULT STDMETHODCALLTYPE hk_create(IDXGIFactory* f, IUnknown* dev, DXGI_SWAP_CHAIN_DESC* d, IDXGISwapChain** out) {
    HRESULT hr = o_create(f, dev, d, out);
    if (SUCCEEDED(hr) && out) remember_queue(dev, *out);
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_create_hwnd(IDXGIFactory2* f, IUnknown* dev, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* d,
                                         const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fs, IDXGIOutput* o, IDXGISwapChain1** out) {
    HRESULT hr = o_create_hwnd(f, dev, hwnd, d, fs, o, out);
    if (SUCCEEDED(hr) && out) remember_queue(dev, *out);
    return hr;
}

bool hook(void* target, void* detour, void* original, const char* name) {
    MH_STATUS st = MH_CreateHook(target, detour, reinterpret_cast<LPVOID*>(original));
    if (st != MH_OK) {
        log("hook %s failed: %s", name, MH_StatusToString(st));
        return false;
    }
    return true;
}

// Build a throwaway device and swap chain on a hidden window, just to find the
// addresses of the functions to hook, then free them again.
bool find_and_hook() {
    HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    if (!d3d12 || !dxgi) return false;
    auto create_device = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(d3d12, "D3D12CreateDevice"));
    using CreateFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);
    auto create_factory = reinterpret_cast<CreateFactory1Fn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!create_device || !create_factory) return false;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FH6QuickSearchProbe";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
                                wc.hInstance, nullptr);
    bool ok = false;
    ID3D12Device* dev = nullptr;
    ID3D12CommandQueue* q = nullptr;
    IDXGIFactory2* factory = nullptr;
    IDXGISwapChain1* sc = nullptr;
    do {
        if (!hwnd) break;
        if (FAILED(create_device(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) break;
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&q)))) break;
        if (FAILED(create_factory(IID_PPV_ARGS(&factory)))) break;
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = 64;
        sd.Height = 64;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (FAILED(factory->CreateSwapChainForHwnd(q, hwnd, &sd, nullptr, nullptr, &sc))) break;

        void** fv = vtable(factory);
        void** sv = vtable(sc);
        void** qv = vtable(q);
        ok = hook(sv[kSwapChainPresent], reinterpret_cast<void*>(&hk_present), &o_present, "Present") &&
             hook(sv[kSwapChainResizeBuffers], reinterpret_cast<void*>(&hk_resize), &o_resize, "ResizeBuffers");
        if (!ok) break;
        hook(sv[kSwapChainPresent1], reinterpret_cast<void*>(&hk_present1), &o_present1, "Present1");
        hook(sv[kSwapChainResizeBuffers1], reinterpret_cast<void*>(&hk_resize1), &o_resize1, "ResizeBuffers1");
        hook(qv[kQueueExecuteCommandLists], reinterpret_cast<void*>(&hk_execute), &o_execute, "ExecuteCommandLists");
        hook(fv[kFactoryCreateSwapChain], reinterpret_cast<void*>(&hk_create), &o_create, "CreateSwapChain");
        hook(fv[kFactoryCreateSwapChainForHwnd], reinterpret_cast<void*>(&hk_create_hwnd), &o_create_hwnd,
             "CreateSwapChainForHwnd");
    } while (false);
    release(sc);
    release(factory);
    release(q);
    release(dev);
    if (hwnd) DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok;
}

}  // namespace

bool install_render_hooks() {
    MH_STATUS init = MH_Initialize();   // normally already done in main.cpp
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) {
        log("MinHook init failed");
        return false;
    }
    if (!find_and_hook()) return false;
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        log("enabling hooks failed");
        return false;
    }
    log("render hooks on");
    return true;
}

}  // namespace qs
