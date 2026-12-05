// Drawing inside the game's own frame: hook the DXGI swap chain's Present and
// draw Dear ImGui into the back buffer just before it is shown. This is how
// in-game overlays such as FH6's NFS dashboards mod work, and it keeps the
// search visible in exclusive fullscreen.
//
// Only graphics API calls are hooked (DXGI / D3D12 functions outside the game's
// own code). Nothing in the game's memory is read or written. For "jump to
// car" the finished picture is copied out of the back buffer (like a
// screenshot) just before the overlay draws on it.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_dx12.h"

#include "app.hpp"
#include "screen_view.hpp"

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

// ---------------------------------------------------------------- frame capture

float half_to_float(std::uint16_t h) {
    std::uint32_t sign = (h & 0x8000u) << 16, exp = (h >> 10) & 0x1F, man = h & 0x3FFu, bits;
    if (exp == 0) {
        if (man == 0) {
            bits = sign;
        } else {   // subnormal
            int e = -1;
            do {
                ++e;
                man <<= 1;
            } while (!(man & 0x400u));
            bits = sign | (static_cast<std::uint32_t>(127 - 15 - e) << 23) | ((man & 0x3FFu) << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (man << 13);
    } else {
        bits = sign | ((exp + 127 - 15) << 23) | (man << 13);
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// Back buffer rows -> BGRA8. Covers the formats games present in, SDR and HDR.
bool to_bgra(const std::uint8_t* src, UINT pitch, int w, int h, DXGI_FORMAT fmt, qs::Frame& out) {
    out.w = w;
    out.h = h;
    out.bgra.resize(static_cast<size_t>(w) * h * 4);
    std::uint8_t* d = out.bgra.data();
    switch (fmt) {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
            for (int y = 0; y < h; ++y) {
                std::memcpy(d + static_cast<size_t>(y) * w * 4, src + static_cast<size_t>(y) * pitch,
                            static_cast<size_t>(w) * 4);
                for (int x = 0; x < w; ++x) d[(static_cast<size_t>(y) * w + x) * 4 + 3] = 255;
            }
            return true;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            for (int y = 0; y < h; ++y) {
                const std::uint8_t* s = src + static_cast<size_t>(y) * pitch;
                for (int x = 0; x < w; ++x, s += 4, d += 4) {
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    d[3] = 255;
                }
            }
            return true;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            // HDR10 is PQ-encoded here; the top 8 bits keep text readable, which is all OCR needs.
            for (int y = 0; y < h; ++y) {
                const std::uint8_t* row = src + static_cast<size_t>(y) * pitch;
                for (int x = 0; x < w; ++x, d += 4) {
                    std::uint32_t v;
                    std::memcpy(&v, row + x * 4, 4);
                    d[2] = static_cast<std::uint8_t>((v & 0x3FF) >> 2);
                    d[1] = static_cast<std::uint8_t>(((v >> 10) & 0x3FF) >> 2);
                    d[0] = static_cast<std::uint8_t>(((v >> 20) & 0x3FF) >> 2);
                    d[3] = 255;
                }
            }
            return true;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: {
            // scRGB (linear, 1.0 = SDR white): clamp and gamma-encode through a table.
            static std::uint8_t lut[4096];
            static bool lut_ready = false;
            if (!lut_ready) {
                for (int i = 0; i < 4096; ++i)
                    lut[i] = static_cast<std::uint8_t>(std::lround(255.0 * std::pow(i / 4095.0, 1 / 2.2)));
                lut_ready = true;
            }
            auto enc = [](std::uint16_t hv) {
                float f = half_to_float(hv);
                if (!(f > 0)) return lut[0];
                if (f >= 1) return lut[4095];
                return lut[static_cast<int>(f * 4095)];
            };
            for (int y = 0; y < h; ++y) {
                const std::uint8_t* row = src + static_cast<size_t>(y) * pitch;
                for (int x = 0; x < w; ++x, d += 4) {
                    std::uint16_t c[4];
                    std::memcpy(c, row + x * 8, 8);
                    d[2] = enc(c[0]);
                    d[1] = enc(c[1]);
                    d[0] = enc(c[2]);
                    d[3] = 255;
                }
            }
            return true;
        }
        default:
            qs::log("capture: back buffer format %d not supported", static_cast<int>(fmt));
            return false;
    }
}

std::mutex g_cap_mu;
std::condition_variable g_cap_cv;
std::atomic<bool> g_cap_want{false};
bool g_cap_done = false;
bool g_cap_ok = false;
qs::Frame g_cap_frame;

void finish_capture(bool ok) {
    std::lock_guard<std::mutex> lock(g_cap_mu);
    if (!g_cap_want.load()) return;   // the caller gave up waiting
    g_cap_ok = ok;
    g_cap_done = true;
    g_cap_want = false;
    g_cap_cv.notify_all();
}

// ---------------------------------------------------------------- renderer

bool g_in_draw = false;   // app_draw is running (on the render thread, g_render_mu held)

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
    ID3D12CommandAllocator* cap_alloc = nullptr;   // frame capture for "jump to car"
    // Pictures drawn by the overlay (thumbnails, the blurred background). SRV
    // heap slot 0 is ImGui's font; slots 1.. hold these, reused least recently used first.
    static constexpr UINT kSrvSlots = 64;
    struct Tex {
        std::shared_ptr<const view::Image> img;   // keeps the pixels' address unique while cached
        ID3D12Resource* res = nullptr;
        UINT64 used = 0;
    };
    std::vector<Tex> texs;
    ID3D12CommandAllocator* up_alloc = nullptr;
    UINT srv_step = 0;
    UINT64 frame_no = 0;
    int uploads_left = 0;
    ID3D12Resource* readback = nullptr;
    UINT64 readback_size = 0;
    HWND hwnd = nullptr;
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
        release(cap_alloc);
        release(up_alloc);
        for (auto& t : texs) {
            release(t.res);
            t.img.reset();
        }
        texs.clear();
        release(readback);
        readback_size = 0;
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
        hwnd = desc.OutputWindow;
        if (width == 0 || height == 0) {
            RECT r{};
            GetClientRect(desc.OutputWindow, &r);
            width = static_cast<UINT>(r.right - r.left);
            height = static_cast<UINT>(r.bottom - r.top);
        }
        D3D12_DESCRIPTOR_HEAP_DESC rtv{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, count, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        D3D12_DESCRIPTOR_HEAP_DESC srv{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kSrvSlots,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        if (FAILED(device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&rtv_heap))) ||
            FAILED(device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&srv_heap))))
            return false;
        rtv_step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        srv_step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        texs.assign(kSrvSlots, Tex{});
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

    // Copy the current back buffer (the game's finished frame) to `out` as BGRA8.
    bool capture(qs::Frame& out) {
        if (!cap_alloc && FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                                IID_PPV_ARGS(&cap_alloc))))
            return false;
        UINT idx = sc3->GetCurrentBackBufferIndex();
        ID3D12Resource* back = nullptr;
        if (FAILED(sc3->GetBuffer(idx, IID_PPV_ARGS(&back)))) return false;
        D3D12_RESOURCE_DESC rd = back->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT64 total = 0;
        device->GetCopyableFootprints(&rd, 0, 1, 0, &fp, nullptr, nullptr, &total);
        if (!readback || readback_size < total) {
            release(readback);
            D3D12_HEAP_PROPERTIES hp{};
            hp.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC bd{};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bd.Width = total;
            bd.Height = 1;
            bd.DepthOrArraySize = 1;
            bd.MipLevels = 1;
            bd.SampleDesc.Count = 1;
            bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                       nullptr, IID_PPV_ARGS(&readback)))) {
                back->Release();
                return false;
            }
            readback_size = total;
        }
        cap_alloc->Reset();
        list->Reset(cap_alloc, nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = back;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = readback;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = fp;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = back;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(1, &b);
        list->Close();
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        back->Release();
        wait_gpu();
        if (fence->GetCompletedValue() < fence_value) return false;
        void* p = nullptr;
        D3D12_RANGE r{0, static_cast<SIZE_T>(total)};
        if (FAILED(readback->Map(0, &r, &p))) return false;
        bool ok = to_bgra(static_cast<const std::uint8_t*>(p) + fp.Offset, fp.Footprint.RowPitch,
                          static_cast<int>(rd.Width), static_cast<int>(rd.Height), rd.Format, out);
        D3D12_RANGE none{0, 0};
        readback->Unmap(0, &none);
        out.hwnd = hwnd;
        return ok;
    }

    // A GPU copy of `img` for ImGui::Image-style drawing; 0 = not available
    // (yet). Uploads are synchronous but small, and capped per frame.
    ImTextureID texture(const std::shared_ptr<const view::Image>& img) {
        if (!img || img->w <= 0 || img->h <= 0 || texs.size() < kSrvSlots) return 0;
        D3D12_GPU_DESCRIPTOR_HANDLE gpu0 = srv_heap->GetGPUDescriptorHandleForHeapStart();
        UINT victim = 0;
        for (UINT i = 1; i < kSrvSlots; ++i) {
            if (texs[i].img == img) {
                texs[i].used = frame_no;
                return static_cast<ImTextureID>(gpu0.ptr + static_cast<UINT64>(i) * srv_step);
            }
            if (!victim || texs[i].used < texs[victim].used) victim = i;
        }
        if (uploads_left <= 0 || texs[victim].used == frame_no) return 0;
        --uploads_left;
        if (!up_alloc && FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&up_alloc))))
            return 0;
        wait_gpu();   // earlier frames may still sample the slot we are about to reuse
        Tex& t = texs[victim];
        release(t.res);
        t.img.reset();

        D3D12_HEAP_PROPERTIES def{};
        def.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC td{};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = static_cast<UINT64>(img->w);
        td.Height = static_cast<UINT>(img->h);
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        // scRGB (FP16) back buffers are linear: let the sampler undo the sRGB curve our copy was saved with.
        bool linear = format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_R16G16B16A16_TYPELESS;
        td.Format = linear ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        if (FAILED(device->CreateCommittedResource(&def, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST,
                                                   nullptr, IID_PPV_ARGS(&t.res))))
            return 0;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
        UINT64 total = 0;
        device->GetCopyableFootprints(&td, 0, 1, 0, &fp, nullptr, nullptr, &total);
        D3D12_HEAP_PROPERTIES up{};
        up.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd{};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = total;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ID3D12Resource* upload = nullptr;
        if (FAILED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                   nullptr, IID_PPV_ARGS(&upload)))) {
            release(t.res);
            return 0;
        }
        void* p = nullptr;
        D3D12_RANGE none{0, 0};
        if (FAILED(upload->Map(0, &none, &p))) {
            release(upload);
            release(t.res);
            return 0;
        }
        for (int y = 0; y < img->h; ++y)
            std::memcpy(static_cast<std::uint8_t*>(p) + fp.Offset + static_cast<size_t>(y) * fp.Footprint.RowPitch,
                        img->bgra.data() + static_cast<size_t>(y) * img->w * 4, static_cast<size_t>(img->w) * 4);
        upload->Unmap(0, nullptr);
        up_alloc->Reset();
        list->Reset(up_alloc, nullptr);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = t.res;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = upload;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = fp;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = t.res;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        list->ResourceBarrier(1, &b);
        list->Close();
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        wait_gpu();
        release(upload);
        if (fence->GetCompletedValue() < fence_value) {   // GPU hung or too slow: don't hand out a half-written texture
            release(t.res);
            return 0;
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = td.Format;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = srv_heap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += static_cast<SIZE_T>(victim) * srv_step;
        device->CreateShaderResourceView(t.res, &sd, cpu);
        t.img = img;
        t.used = frame_no;
        return static_cast<ImTextureID>(gpu0.ptr + static_cast<UINT64>(victim) * srv_step);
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
        ++frame_no;
        uploads_left = 4;
        g_in_draw = true;
        app_draw(ImGui::GetForegroundDrawList(), io.DisplaySize.x, io.DisplaySize.y, fonts);
        g_in_draw = false;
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
    bool draw = app_wants_draw();
    bool capture = g_cap_want.load();
    if (!draw && !capture) {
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
    if (!g_r.ready) return;
    if (capture) {   // before the overlay draws, so the picture is the game's alone
        qs::Frame f;
        bool ok = g_r.capture(f);
        {
            std::lock_guard<std::mutex> lock(g_cap_mu);
            g_cap_frame = std::move(f);
        }
        finish_capture(ok);
    }
    if (draw) g_r.draw();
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

std::uint64_t overlay_texture(const std::shared_ptr<const view::Image>& img) {
    // Only from app_draw, which runs inside on_present with g_render_mu held.
    return g_in_draw && g_r.ready ? g_r.texture(img) : 0;
}

bool capture_frame(Frame& out, int timeout_ms) {
    static std::mutex one_at_a_time;   // the screen reader and the jump may both ask
    std::lock_guard<std::mutex> caller(one_at_a_time);
    std::unique_lock<std::mutex> lock(g_cap_mu);
    g_cap_done = false;
    g_cap_want = true;
    if (!g_cap_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [] { return g_cap_done; })) {
        g_cap_want = false;
        return false;
    }
    out = std::move(g_cap_frame);
    g_cap_frame = Frame{};
    return g_cap_ok;
}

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
