// Header-derived cross-check material only. Not built or executed by author.
#include <wsl/winadapter.h>
#include <directx/d3d12.h>
#include <directx/dxcore.h>
#include <dlfcn.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <type_traits>
#include <initializer_list>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <vector>

static_assert(sizeof(void*) == 8 && sizeof(GUID) == 16);
static_assert(sizeof(D3D12_COMMAND_QUEUE_DESC) == 16);
static_assert(sizeof(D3D12_HEAP_PROPERTIES) == 20);
static_assert(sizeof(D3D12_RESOURCE_DESC) == 56);
static_assert(offsetof(D3D12_RESOURCE_DESC, Alignment) == 8);
static_assert(offsetof(D3D12_RESOURCE_DESC, Width) == 16);
static_assert(offsetof(D3D12_RESOURCE_DESC, SampleDesc) == 36);
static_assert(sizeof(D3D12_RESOURCE_TRANSITION_BARRIER) == 24);
static_assert(sizeof(D3D12_RESOURCE_BARRIER) == 32);
static_assert(D3D_FEATURE_LEVEL_11_0 == 0xb000 && D3D_FEATURE_LEVEL_1_0_CORE == 0x1000);

static void stage(char const* text) { std::printf("{\"Stage\":\"%s\"}\n", text); std::fflush(stdout); }
static void result(char const* name, HRESULT hr) {
    std::printf("{\"Operation\":\"%s\",\"Hresult\":\"0x%08x\"}\n", name,
        static_cast<unsigned>(static_cast<std::uint32_t>(hr))); std::fflush(stdout);
}
template<class T> static void release_interface(T*& object) {
    if (!object) return;
    stage("release.before"); object->Release(); object = nullptr; stage("release.after");
}
static void adapter_property(IDXCoreAdapter* adapter, DXCoreAdapterProperty property, char const* name) {
    stage("adapter.diagnostic-property.before");
    if (!adapter->IsPropertySupported(property)) {
        std::printf("{\"AdapterProperty\":\"%s\",\"Supported\":false}\n", name);
        std::fflush(stdout); return;
    }
    size_t size = 0;
    auto hr = adapter->GetPropertySize(property, &size);
    result(name, hr);
    if (FAILED(hr) || !size || size > 4096) { stage("adapter.diagnostic-property.size-unavailable"); return; }
    std::vector<unsigned char> bytes(size);
    hr = adapter->GetProperty(property, bytes.size(), bytes.data());
    result(name, hr);
    if (FAILED(hr)) return;
    // Hex preserves exact UTF-8 and binary property bytes without unescaped JSON.
    std::printf("{\"AdapterProperty\":\"%s\",\"Bytes\":%zu,\"Hex\":\"", name, bytes.size());
    for (auto byte : bytes) std::printf("%02x", static_cast<unsigned>(byte));
    std::printf("\"}\n"); std::fflush(stdout);
    stage("adapter.diagnostic-property.after");
}
int main(int argc, char** argv) {
    if (argc != 3 || (std::strcmp(argv[2], "device") && std::strcmp(argv[2], "copy"))) { stage("error.mode-device-or-copy-required"); return 2; }
    if (argc != 3 || (std::strcmp(argv[1], "11_0") && std::strcmp(argv[1], "1_0_CORE"))) {
        stage("error.feature-argument-required"); return 2;
    }
    auto level = !std::strcmp(argv[1], "11_0") ? D3D_FEATURE_LEVEL_11_0 : D3D_FEATURE_LEVEL_1_0_CORE;
    std::printf("{\"CompilerAbi\":{\"HRESULT\":%zu,\"ULONG\":%zu,\"bool\":%zu}}\n",
        sizeof(HRESULT), sizeof(ULONG), sizeof(bool)); std::fflush(stdout);
    stage("load.dxcore");
    void* dxcore = dlopen("/usr/lib/wsl/lib/libdxcore.so", RTLD_NOW|RTLD_LOCAL);
    stage("load.dxcore.after");
    if (!dxcore) { stage("error.load.dxcore"); return 1; }
    using CreateFactoryFunction = HRESULT (STDAPICALLTYPE *)(REFIID, void**);
    auto createFactory = reinterpret_cast<CreateFactoryFunction>(dlsym(dxcore, "DXCoreCreateAdapterFactory"));
    if (!createFactory) { stage("error.symbol.dxcore"); return 1; }
    stage("factory.create");
    IDXCoreAdapterFactory* factory = nullptr;
    HRESULT hr = createFactory(IID_IDXCoreAdapterFactory, reinterpret_cast<void**>(&factory));
    result("factory.create", hr);
    if (FAILED(hr) || !factory) return 1;
    IDXCoreAdapter* selected = nullptr;
    for (GUID const* filter : {&DXCORE_ADAPTER_ATTRIBUTE_D3D12_GRAPHICS, &DXCORE_ADAPTER_ATTRIBUTE_D3D12_CORE_COMPUTE}) {
        IDXCoreAdapterList* list = nullptr;
        stage("list.create");
        hr = factory->CreateAdapterList(1, filter, IID_IDXCoreAdapterList, reinterpret_cast<void**>(&list));
        result("list.create", hr);
        if (FAILED(hr) || !list) continue;
        stage("list.count.before"); auto count = list->GetAdapterCount(); stage("list.count.after");
        if (count > 16) { release_interface(list); release_interface(factory); stage("error.adapter-bound"); return 1; }
        for (uint32_t index = 0; index < count; ++index) {
            IDXCoreAdapter* adapter = nullptr;
            stage("list.adapter.before");
            hr = list->GetAdapter(index, IID_IDXCoreAdapter, reinterpret_cast<void**>(&adapter));
            result("list.adapter.after", hr);
            if (FAILED(hr) || !adapter) continue;
            DXCoreHardwareID hardware{}; bool isHardware = false;
            stage("adapter.valid.before"); bool usable = adapter->IsValid(); stage("adapter.valid.after");
            stage("adapter.hardware-property-supported.before"); bool hasId = adapter->IsPropertySupported(DXCoreAdapterProperty::HardwareID); stage("adapter.hardware-property-supported.after");
            if (usable && hasId) {
                stage("adapter.hardware-property.before"); hr = adapter->GetProperty(DXCoreAdapterProperty::HardwareID, sizeof(hardware), &hardware); result("adapter.hardware-property.after", hr); usable = SUCCEEDED(hr);
            } else usable = false;
            stage("adapter.ishardware-supported.before"); bool hasHardware = adapter->IsPropertySupported(DXCoreAdapterProperty::IsHardware); stage("adapter.ishardware-supported.after");
            if (usable && hasHardware) {
                stage("adapter.ishardware.before"); hr = adapter->GetProperty(DXCoreAdapterProperty::IsHardware, sizeof(isHardware), &isHardware); result("adapter.ishardware.after", hr); usable = SUCCEEDED(hr);
            } else usable = false;
            if (usable && isHardware && hardware.vendorID == 0x8086) { selected = adapter; break; }
            release_interface(adapter);
        }
        release_interface(list);
        if (selected) break;
    }
    release_interface(factory);
    if (!selected) { stage("error.no-intel-hardware"); return 1; }
    adapter_property(selected, DXCoreAdapterProperty::DriverVersion, "DriverVersion");
    adapter_property(selected, DXCoreAdapterProperty::DriverDescription, "DriverDescription");
    adapter_property(selected, DXCoreAdapterProperty::KmdModelVersion, "KmdModelVersion");
    adapter_property(selected, DXCoreAdapterProperty::InstanceLuid, "InstanceLuid");
    stage("load.d3d12");
    void* d3d12 = dlopen("/usr/lib/wsl/lib/libd3d12.so", RTLD_NOW|RTLD_LOCAL);
    stage("load.d3d12.after");
    if (!d3d12) { release_interface(selected); stage("error.load.d3d12"); return 1; }
    using CreateDeviceFunction = HRESULT (STDAPICALLTYPE *)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
    auto createDevice = reinterpret_cast<CreateDeviceFunction>(dlsym(d3d12, "D3D12CreateDevice"));
    if (!createDevice) { release_interface(selected); stage("error.symbol.d3d12"); return 1; }
    stage("device.preflight.before");
    hr = createDevice(selected, level, IID_ID3D12Device, nullptr);
    result("device.preflight.after", hr);
    stage(level == D3D_FEATURE_LEVEL_11_0 ? "device.actual.11_0.before" : "device.actual.1_0_CORE.before");
    ID3D12Device* device = nullptr;
    hr = createDevice(selected, level, IID_ID3D12Device, reinterpret_cast<void**>(&device));
    result("device.actual.after", hr);
    if (FAILED(hr) || !device) {
        stage("result.device-failed-before-cleanup");
        release_interface(selected); return 1;
    }
    if (!std::strcmp(argv[2], "device")) {
        stage("result.device-created-no-workload");
        release_interface(device); release_interface(selected); return 0;
    }
    int status = 1;

    ID3D12CommandQueue* queue = nullptr;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* commands = nullptr;
    ID3D12Resource *upload = nullptr, *gpu = nullptr, *readback = nullptr;
    ID3D12Fence* fence = nullptr;
    bool submitted = false, completed = false;
    auto call = [&](char const* label, auto action) {
        stage(label); HRESULT value = action(); result(label, value); return SUCCEEDED(value);
    };
    bool success = [&]() {
        D3D12_COMMAND_QUEUE_DESC queueDesc{}; queueDesc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
        if (!call("queue.create", [&]{return device->CreateCommandQueue(&queueDesc, IID_ID3D12CommandQueue, reinterpret_cast<void**>(&queue));}) || !queue) return false;
        if (!call("allocator.create", [&]{return device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_ID3D12CommandAllocator, reinterpret_cast<void**>(&allocator));}) || !allocator) return false;
        if (!call("commands.create", [&]{return device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, allocator, nullptr, IID_ID3D12GraphicsCommandList, reinterpret_cast<void**>(&commands));}) || !commands) return false;
        D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = 256; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
        desc.SampleDesc.Count = 1; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        auto buffer = [&](D3D12_HEAP_TYPE heapType, D3D12_RESOURCE_STATES state, ID3D12Resource** target, char const* label) {
            D3D12_HEAP_PROPERTIES heap{}; heap.Type = heapType; heap.CreationNodeMask = 1; heap.VisibleNodeMask = 1;
            return call(label, [&]{return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_ID3D12Resource, reinterpret_cast<void**>(target));}) && *target;
        };
        if (!buffer(D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, &upload, "buffer.upload.create")) return false;
        if (!buffer(D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, &gpu, "buffer.default.create")) return false;
        if (!buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, &readback, "buffer.readback.create")) return false;
        unsigned char expected[256]; for (unsigned i = 0; i < 256; ++i) expected[i] = static_cast<unsigned char>((i * 73 + 41) ^ (i >> 1));
        void* mapped = nullptr; D3D12_RANGE none{0,0};
        if (!call("upload.map", [&]{return upload->Map(0, &none, &mapped);}) || !mapped) return false;
        std::memcpy(mapped, expected, sizeof(expected)); D3D12_RANGE written{0,256};
        stage("upload.unmap.before"); upload->Unmap(0, &written); stage("upload.unmap.after");
        if (!call("fence.create", [&]{return device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, reinterpret_cast<void**>(&fence));}) || !fence) return false;
        stage("copy.upload-default.before"); commands->CopyBufferRegion(gpu, 0, upload, 0, 256); stage("copy.upload-default.after");
        D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = gpu; barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST; barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        stage("barrier.before"); commands->ResourceBarrier(1, &barrier); stage("barrier.after");
        stage("copy.default-readback.before"); commands->CopyBufferRegion(readback, 0, gpu, 0, 256); stage("copy.default-readback.after");
        if (!call("commands.close", [&]{return commands->Close();})) return false;
        ID3D12CommandList* lists[] = {commands}; submitted = true;
        stage("queue.execute.before"); queue->ExecuteCommandLists(1, lists); stage("queue.execute.after");
        if (!call("queue.signal", [&]{return queue->Signal(fence, 1);})) return false;
        timespec start{}; if (clock_gettime(CLOCK_MONOTONIC, &start)) return false;
        for (unsigned poll = 0; poll < 240; ++poll) {
            stage("fence.completed-value.before"); auto value = fence->GetCompletedValue(); stage("fence.completed-value.after");
            if (value == UINT64_MAX) { stage("error.device-removed"); return false; }
            if (value >= 1) { completed = true; break; }
            timespec now{}; if (clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec - start.tv_sec >= 12) break;
            timespec pause{0,50000000}; nanosleep(&pause, nullptr);
        }
        if (!completed) { stage("error.fence-timeout"); return false; }
        D3D12_RANGE readable{0,256}; mapped = nullptr;
        if (!call("readback.map", [&]{return readback->Map(0, &readable, &mapped);}) || !mapped) return false;
        bool matched = std::memcmp(mapped, expected, 256) == 0;
        stage("readback.unmap.before"); readback->Unmap(0, &none); stage("readback.unmap.after");
        return matched;
    }();
    std::printf("{\"ResultBeforeCleanup\":true,\"DeviceCreated\":true,\"QueueSubmitted\":%s,\"FenceCompleted\":%s,\"Copy256BytesMatched\":%s,\"Scope\":\"D3D12 COPY only; not VAAPI/QSV/Photos\"}\n", submitted?"true":"false", completed?"true":"false", success?"true":"false");
    std::fflush(stdout);
    status = success ? 0 : 1;
    if (submitted && !completed) { stage("inflight.process-exit-without-premature-release"); _exit(status); }
    release_interface(fence); release_interface(readback); release_interface(gpu); release_interface(upload);
    release_interface(commands); release_interface(allocator); release_interface(queue);
    stage("device.release.before"); release_interface(device); stage("device.release.after");
    stage("adapter.release.before"); release_interface(selected); stage("adapter.release.after");
    return status;
}
