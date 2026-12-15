#include "ProbeModel.h"
#include <windows.h>
#include <d3d12.h>
#include <bcrypt.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
using Microsoft::WRL::ComPtr;

static void Stage(char const* stage, HRESULT hr)
{
    std::printf("{\"stage\":\"%s\",\"hr\":\"%08lx\"}\n",stage,static_cast<unsigned long>(hr));
    std::fflush(stdout);
}
#define CHECK(label, expr) do { Stage(label ".begin", S_OK); HRESULT hr_=(expr); \
    Stage(label ".end", hr_); if(FAILED(hr_)) return 1; } while(false)

int main(int argc, char** argv)
{
    Probe::Identity id{};
    if(argc!=3 || !Probe::Parse(argv[2],id) ||
       (std::strcmp(argv[1],"prepare") && std::strcmp(argv[1],"workload")))
    {
        std::fputs("usage: IntelD3D12Probe prepare|workload HHHHHHHH:LLLLLLLL\n",stderr);
        return 2;
    }
    LUID luid{};
    luid.LowPart=id.lo;
    static_assert(sizeof(luid.HighPart)==sizeof(id.hi));
    std::memcpy(&luid.HighPart,&id.hi,sizeof(id.hi));
    ComPtr<IDXGIFactory4> factory;
    CHECK("factory",CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    ComPtr<IDXGIAdapter1> adapter;
    CHECK("select-exact-adapter",factory->EnumAdapterByLuid(luid,IID_PPV_ARGS(&adapter)));
    DXGI_ADAPTER_DESC1 desc{};
    CHECK("adapter-description",adapter->GetDesc1(&desc));
    if(desc.VendorId!=0x8086 || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ||
       desc.AdapterLuid.HighPart!=luid.HighPart || desc.AdapterLuid.LowPart!=luid.LowPart)
    { Stage("adapter.identity-rejected",E_FAIL); return 1; }
    std::printf("{\"adapterLuid\":\"%08lx:%08lx\",\"vendor\":\"8086\"}\n",
                static_cast<unsigned long>(id.hi),static_cast<unsigned long>(id.lo));
    Stage("capability.begin",S_OK);
    auto cap=D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,__uuidof(ID3D12Device),nullptr);
    Stage("capability.end",cap);
    if(cap!=S_FALSE) return 1;
    if(!std::strcmp(argv[1],"prepare")) return 0;
    ComPtr<ID3D12Device> device;
    CHECK("device",D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)));
    auto actual=device->GetAdapterLuid();
    if(actual.HighPart!=luid.HighPart || actual.LowPart!=luid.LowPart)
    { Stage("device.identity-rejected",E_FAIL); return 1; }

    std::uint32_t nonce=0;
    if(BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&nonce),
                       static_cast<ULONG>(sizeof(nonce)),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
    { Stage("workload.nonce-failed",E_FAIL); return 1; }
    std::printf("{\"nonce\":\"%08lx\"}\n",static_cast<unsigned long>(nonce));
    constexpr char shader[]="RWStructuredBuffer<uint> Out : register(u0);"
        "cbuffer Input : register(b0) { uint Nonce; };"
        "[numthreads(64,1,1)] void main(uint3 i:SV_DispatchThreadID)"
        "{Out[i.x]=((i.x+37u)*1664525u)^Nonce;}";
    ComPtr<ID3DBlob> cs, signature;
    CHECK("compile-shader",D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,
          "main","cs_5_1",D3DCOMPILE_ENABLE_STRICTNESS,0,&cs,nullptr));
    D3D12_ROOT_PARAMETER root[2]{};
    root[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
    root[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
    root[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    root[1].Constants.Num32BitValues=1;
    root[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rs{2,root,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_NONE};
    CHECK("serialize-root",D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&signature,nullptr));
    ComPtr<ID3D12RootSignature> sig;
    CHECK("root",device->CreateRootSignature(0,signature->GetBufferPointer(),
          signature->GetBufferSize(),IID_PPV_ARGS(&sig)));
    D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
    p.pRootSignature=sig.Get(); p.CS={cs->GetBufferPointer(),cs->GetBufferSize()};
    ComPtr<ID3D12PipelineState> pipeline;
    CHECK("compute-pipeline",device->CreateComputePipelineState(&p,IID_PPV_ARGS(&pipeline)));

    constexpr UINT64 bytes=Probe::Count*sizeof(std::uint32_t);
    D3D12_RESOURCE_DESC b{};
    b.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; b.Width=bytes; b.Height=1;
    b.DepthOrArraySize=1; b.MipLevels=1; b.SampleDesc.Count=1;
    b.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR; b.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_HEAP_PROPERTIES h{};
    h.Type=D3D12_HEAP_TYPE_DEFAULT; h.CreationNodeMask=1; h.VisibleNodeMask=1;
    ComPtr<ID3D12Resource> output, readback;
    CHECK("uav",device->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&b,
          D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&output)));
    h.Type=D3D12_HEAP_TYPE_READBACK; b.Flags=D3D12_RESOURCE_FLAG_NONE;
    CHECK("readback-buffer",device->CreateCommittedResource(&h,D3D12_HEAP_FLAG_NONE,&b,
          D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)));
    D3D12_COMMAND_QUEUE_DESC q{}; q.Type=D3D12_COMMAND_LIST_TYPE_COMPUTE;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    CHECK("queue",device->CreateCommandQueue(&q,IID_PPV_ARGS(&queue)));
    CHECK("allocator",device->CreateCommandAllocator(q.Type,IID_PPV_ARGS(&alloc)));
    CHECK("list",device->CreateCommandList(0,q.Type,alloc.Get(),pipeline.Get(),IID_PPV_ARGS(&list)));
    CHECK("fence",device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)));
    list->SetComputeRootSignature(sig.Get());
    list->SetComputeRootUnorderedAccessView(0, output->GetGPUVirtualAddress());
    list->SetComputeRoot32BitConstant(1,nonce,0);
    list->Dispatch(1,1,1);
    D3D12_RESOURCE_BARRIER t{};
    t.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    t.Transition={output.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                  D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1,&t);
    list->CopyBufferRegion(readback.Get(),0,output.Get(),0,bytes);
    CHECK("close",list->Close());
    ID3D12CommandList* lists[]={list.Get()};
    Stage("submit.begin",S_OK);
    queue->ExecuteCommandLists(1,lists);
    Stage("submit.end",S_OK);
    CHECK("signal",queue->Signal(fence.Get(),1));
    Stage("fence-wait.begin",S_OK);
    auto deadline=GetTickCount64()+5000;
    for (;;)
    {
        auto value=fence->GetCompletedValue();
        if(value==UINT64_MAX) { Stage("fence.device-removed",device->GetDeviceRemovedReason()); return 1; }
        if(value==1) break;
        if(GetTickCount64()>=deadline)
        { Stage("fence.timeout",HRESULT_FROM_WIN32(ERROR_TIMEOUT)); return 1; }
        Sleep(10);
    }
    Stage("fence-wait.end",S_OK);
    D3D12_RANGE readRange{0,static_cast<SIZE_T>(bytes)}, written{0,0};
    void* mapping=nullptr;
    CHECK("map-readback",readback->Map(0,&readRange,&mapping));
    auto verified=Probe::Verified(static_cast<std::uint32_t const*>(mapping),nonce);
    readback->Unmap(0,&written);
    CHECK("device-final",device->GetDeviceRemovedReason());
    Stage(verified?"workload.readback-verified":"workload.readback-mismatch",verified?S_OK:E_FAIL);
    return verified?0:1;
}
