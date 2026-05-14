#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <climits>
#include <vector>

// Required for correct struct-return ABI when calling vkd3d COM methods
// that return aggregate types (e.g., GetCPUDescriptorHandleForHeapStart)
#define WIDL_EXPLICIT_AGGREGATE_RETURNS

#define INITGUID
#include <vkd3d_windows.h>
#include <vkd3d_d3d12.h>
#include <vkd3d_utils.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#define XR_USE_GRAPHICS_API_D3D12
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

// Compiled shader bytecode
#include "triangle_vs.h"
#include "triangle_ps.h"

#ifndef INFINITE
#define INFINITE (~0u)
#endif

// ============================================================================
// Logging
// ============================================================================

static bool g_verbose = false;

#define LOG(...) do { fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } while(0)
#define VERBOSE(...) do { if (g_verbose) { fprintf(stderr, "[DEBUG] "); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while(0)

static void check_hr(HRESULT hr, const char *msg) {
    if (FAILED(hr)) {
        fprintf(stderr, "FATAL: %s failed with HRESULT 0x%08x\n", msg, (unsigned)hr);
        exit(1);
    }
    VERBOSE("%s: OK", msg);
}

static bool xr_check(XrInstance instance, XrResult result, const char *msg) {
    if (XR_SUCCEEDED(result))
        return true;
    char buf[XR_MAX_RESULT_STRING_SIZE];
    xrResultToString(instance, result, buf);
    fprintf(stderr, "ERROR: %s: %s\n", msg, buf);
    return false;
}

// ============================================================================
// Math (column-major matrices for D3D)
// ============================================================================

struct Mat4 { float m[16]; };

static Mat4 mat4_projection_fov(XrFovf fov, float nearZ, float farZ) {
    Mat4 r = {};
    float l = tanf(fov.angleLeft), ri = tanf(fov.angleRight);
    float d = tanf(fov.angleDown), u = tanf(fov.angleUp);
    float w = ri - l;
    float h = u - d;

    r.m[0] = 2.0f / w;
    r.m[5] = 2.0f / h;
    r.m[8] = (ri + l) / w;
    r.m[9] = (u + d) / h;
    r.m[10] = -(farZ) / (farZ - nearZ);
    r.m[14] = -(farZ * nearZ) / (farZ - nearZ);
    r.m[11] = -1.0f;
    return r;
}

static Mat4 mat4_from_quat(XrQuaternionf q) {
    Mat4 r = {};
    float x2 = q.x*2, y2 = q.y*2, z2 = q.z*2;
    float xx = q.x*x2, yy = q.y*y2, zz = q.z*z2;
    float xy = q.x*y2, xz = q.x*z2, yz = q.y*z2;
    float wx = q.w*x2, wy = q.w*y2, wz = q.w*z2;

    r.m[0] = 1-yy-zz; r.m[1] = xy+wz;   r.m[2] = xz-wy;   r.m[3] = 0;
    r.m[4] = xy-wz;   r.m[5] = 1-xx-zz; r.m[6] = yz+wx;   r.m[7] = 0;
    r.m[8] = xz+wy;   r.m[9] = yz-wx;   r.m[10]= 1-xx-yy; r.m[11]= 0;
    r.m[12]= 0;       r.m[13]= 0;       r.m[14]= 0;       r.m[15]= 1;
    return r;
}

static Mat4 mat4_translation(float x, float y, float z) {
    Mat4 r = {};
    r.m[0]=1; r.m[5]=1; r.m[10]=1; r.m[15]=1;
    r.m[12]=x; r.m[13]=y; r.m[14]=z;
    return r;
}

static Mat4 mat4_mul(const Mat4 &a, const Mat4 &b) {
    Mat4 r = {};
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++)
            for (int k = 0; k < 4; k++)
                r.m[c*4+row] += a.m[k*4+row] * b.m[c*4+k];
    return r;
}

static Mat4 mat4_invert_rigid(const Mat4 &src) {
    Mat4 r = {};
    r.m[0]=src.m[0]; r.m[1]=src.m[4]; r.m[2]=src.m[8];  r.m[3]=0;
    r.m[4]=src.m[1]; r.m[5]=src.m[5]; r.m[6]=src.m[9];  r.m[7]=0;
    r.m[8]=src.m[2]; r.m[9]=src.m[6]; r.m[10]=src.m[10]; r.m[11]=0;
    r.m[12]=-(src.m[0]*src.m[12]+src.m[1]*src.m[13]+src.m[2]*src.m[14]);
    r.m[13]=-(src.m[4]*src.m[12]+src.m[5]*src.m[13]+src.m[6]*src.m[14]);
    r.m[14]=-(src.m[8]*src.m[12]+src.m[9]*src.m[13]+src.m[10]*src.m[14]);
    r.m[15]=1;
    return r;
}

static Mat4 mat4_view(const XrPosef &pose) {
    Mat4 rot = mat4_from_quat(pose.orientation);
    Mat4 trans = mat4_translation(pose.position.x, pose.position.y, pose.position.z);
    Mat4 world = mat4_mul(trans, rot);
    return mat4_invert_rigid(world);
}

// Constant buffer data (must match shader cbuffer layout, 256-byte aligned for D3D12)
struct alignas(256) CBuffer {
    Mat4 mvp;
    float time;
    float _pad[3];
};

// ============================================================================
// Globals
// ============================================================================

static ID3D12Device *g_device = nullptr;
static ID3D12CommandQueue *g_cmdQueue = nullptr;
static ID3D12CommandAllocator *g_cmdAlloc = nullptr;
static ID3D12GraphicsCommandList *g_cmdList = nullptr;
static ID3D12Fence *g_fence = nullptr;
static UINT64 g_fenceValue = 0;
static HANDLE g_fenceEvent = nullptr;

static ID3D12RootSignature *g_rootSig = nullptr;
static ID3D12PipelineState *g_pso = nullptr;
static ID3D12Resource *g_vertexBuffer = nullptr;
static D3D12_VERTEX_BUFFER_VIEW g_vbView = {};

// Constant buffer (upload heap, persistently mapped)
static ID3D12Resource *g_cbUpload = nullptr;
static void *g_cbMapped = nullptr;

// RTV descriptor heap for swapchain images
static ID3D12DescriptorHeap *g_rtvHeap = nullptr;
static UINT g_rtvDescriptorSize = 0;
static UINT g_totalRTVs = 0;

// OpenXR
static XrInstance g_xrInstance = XR_NULL_HANDLE;
static XrSession g_xrSession = XR_NULL_HANDLE;
static XrSpace g_xrSpace = XR_NULL_HANDLE;
static XrSystemId g_xrSystemId = XR_NULL_SYSTEM_ID;

static uint32_t g_viewCount = 0;
static std::vector<XrViewConfigurationView> g_viewConfigs;
static std::vector<XrView> g_views;

struct SwapchainData {
    XrSwapchain swapchain;
    uint32_t width, height;
    std::vector<XrSwapchainImageD3D12KHR> images;
    uint32_t rtvBaseIndex; // index into RTV heap
};
static std::vector<SwapchainData> g_swapchains;
static std::vector<XrCompositionLayerProjectionView> g_projViews;

// ============================================================================
// D3D12 Helpers
// ============================================================================

static void wait_for_gpu() {
    g_fenceValue++;
    g_cmdQueue->Signal(g_fence, g_fenceValue);
    if (g_fence->GetCompletedValue() < g_fenceValue) {
        g_fence->SetEventOnCompletion(g_fenceValue, g_fenceEvent);
        vkd3d_wait_event(g_fenceEvent, INFINITE);
    }
}

// ============================================================================
// Setup
// ============================================================================

static void init_d3d12() {
    check_hr(D3D12CreateDevice(
        nullptr, D3D_FEATURE_LEVEL_11_0,
        IID_ID3D12Device, (void**)&g_device
    ), "D3D12CreateDevice");

    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    check_hr(g_device->CreateCommandQueue(
        &queueDesc, IID_ID3D12CommandQueue, (void**)&g_cmdQueue
    ), "CreateCommandQueue");

    check_hr(g_device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT,
        IID_ID3D12CommandAllocator, (void**)&g_cmdAlloc
    ), "CreateCommandAllocator");

    check_hr(g_device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_cmdAlloc, nullptr,
        IID_ID3D12GraphicsCommandList, (void**)&g_cmdList
    ), "CreateCommandList");
    // Command list starts open — close it, we'll reset per frame
    g_cmdList->Close();

    check_hr(g_device->CreateFence(
        0, D3D12_FENCE_FLAG_NONE,
        IID_ID3D12Fence, (void**)&g_fence
    ), "CreateFence");

    g_fenceEvent = vkd3d_create_event();
}

static void init_pipeline() {
    // Root signature: single CBV at b0
    D3D12_ROOT_PARAMETER rootParam = {};
    rootParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    rootParam.Descriptor.ShaderRegister = 0;
    rootParam.Descriptor.RegisterSpace = 0;
    rootParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
    rsDesc.NumParameters = 1;
    rsDesc.pParameters = &rootParam;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ID3DBlob *sigBlob = nullptr, *errBlob = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(
        &rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
    if (FAILED(hr)) {
        if (errBlob) {
            fprintf(stderr, "Root sig error: %s\n", (char*)errBlob->GetBufferPointer());
            errBlob->Release();
        }
        exit(1);
    }
    check_hr(g_device->CreateRootSignature(
        0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
        IID_ID3D12RootSignature, (void**)&g_rootSig
    ), "CreateRootSignature");
    sigBlob->Release();

    // Input layout
    D3D12_INPUT_ELEMENT_DESC inputLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12,
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    };

    // PSO
    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
    psoDesc.pRootSignature = g_rootSig;
    psoDesc.VS.pShaderBytecode = triangle_vs_dxbc;
    psoDesc.VS.BytecodeLength = triangle_vs_dxbc_len;
    psoDesc.PS.pShaderBytecode = triangle_ps_dxbc;
    psoDesc.PS.BytecodeLength = triangle_ps_dxbc_len;
    psoDesc.InputLayout.pInputElementDescs = inputLayout;
    psoDesc.InputLayout.NumElements = 2;
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    psoDesc.SampleDesc.Count = 1;
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    psoDesc.RasterizerState.DepthClipEnable = TRUE;
    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    check_hr(g_device->CreateGraphicsPipelineState(
        &psoDesc, IID_ID3D12PipelineState, (void**)&g_pso
    ), "CreateGraphicsPipelineState");

    // Vertex buffer (upload heap — simple for a triangle)
    float s = 2.5f;
    float vertices[] = {
         0.0f,  s,    0.0f,   1.0f, 0.0f, 0.0f,
        -s,    -s,    0.0f,   0.0f, 1.0f, 0.0f,
         s,    -s,    0.0f,   0.0f, 0.0f, 1.0f,
    };

    D3D12_HEAP_PROPERTIES uploadHeap = {};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC bufDesc = {};
    bufDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bufDesc.Width = sizeof(vertices);
    bufDesc.Height = 1;
    bufDesc.DepthOrArraySize = 1;
    bufDesc.MipLevels = 1;
    bufDesc.SampleDesc.Count = 1;
    bufDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    check_hr(g_device->CreateCommittedResource(
        &uploadHeap, D3D12_HEAP_FLAG_NONE, &bufDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_ID3D12Resource, (void**)&g_vertexBuffer
    ), "CreateCommittedResource (VB)");

    void *vbData = nullptr;
    D3D12_RANGE readRange = {0, 0};
    g_vertexBuffer->Map(0, &readRange, &vbData);
    memcpy(vbData, vertices, sizeof(vertices));
    g_vertexBuffer->Unmap(0, nullptr);

    g_vbView.BufferLocation = g_vertexBuffer->GetGPUVirtualAddress();
    g_vbView.SizeInBytes = sizeof(vertices);
    g_vbView.StrideInBytes = 6 * sizeof(float);

    // Constant buffer (upload heap, persistently mapped)
    D3D12_RESOURCE_DESC cbDesc = bufDesc;
    cbDesc.Width = sizeof(CBuffer);

    check_hr(g_device->CreateCommittedResource(
        &uploadHeap, D3D12_HEAP_FLAG_NONE, &cbDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
        IID_ID3D12Resource, (void**)&g_cbUpload
    ), "CreateCommittedResource (CB)");

    g_cbUpload->Map(0, &readRange, &g_cbMapped);
}

static bool init_openxr() {
    XrInstanceCreateInfo ici = {XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy(ici.applicationInfo.applicationName, "DXVK D3D12 OpenXR Sample");
    ici.applicationInfo.applicationVersion = 1;
    ici.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);

    const char *extensions[] = {XR_KHR_D3D12_ENABLE_EXTENSION_NAME};
    ici.enabledExtensionCount = 1;
    ici.enabledExtensionNames = extensions;

    XrResult r = xrCreateInstance(&ici, &g_xrInstance);
    if (!xr_check(g_xrInstance, r, "xrCreateInstance"))
        return false;

    XrSystemGetInfo sgi = {XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    r = xrGetSystem(g_xrInstance, &sgi, &g_xrSystemId);
    if (!xr_check(g_xrInstance, r, "xrGetSystem"))
        return false;
    VERBOSE("XR system ID: %lu", (unsigned long)g_xrSystemId);

    // View configuration
    r = xrEnumerateViewConfigurationViews(g_xrInstance, g_xrSystemId,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &g_viewCount, nullptr);
    if (!xr_check(g_xrInstance, r, "xrEnumerateViewConfigurationViews"))
        return false;

    g_viewConfigs.resize(g_viewCount, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    xrEnumerateViewConfigurationViews(g_xrInstance, g_xrSystemId,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, g_viewCount, &g_viewCount, g_viewConfigs.data());

    VERBOSE("Views: %u, size: %ux%u", g_viewCount,
            g_viewConfigs[0].recommendedImageRectWidth,
            g_viewConfigs[0].recommendedImageRectHeight);
    g_views.resize(g_viewCount, {XR_TYPE_VIEW});

    // Must call xrGetD3D12GraphicsRequirementsKHR before xrCreateSession
    PFN_xrGetD3D12GraphicsRequirementsKHR pfnGetReqs = nullptr;
    xrGetInstanceProcAddr(g_xrInstance, "xrGetD3D12GraphicsRequirementsKHR",
                          (PFN_xrVoidFunction*)&pfnGetReqs);
    XrGraphicsRequirementsD3D12KHR reqs = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
    r = pfnGetReqs(g_xrInstance, g_xrSystemId, &reqs);
    if (!xr_check(g_xrInstance, r, "xrGetD3D12GraphicsRequirementsKHR"))
        return false;
    VERBOSE("D3D12 requirements: minFeatureLevel=%d", reqs.minFeatureLevel);

    // Create session with D3D12 graphics binding
    XrGraphicsBindingD3D12KHR binding = {XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
    binding.device = g_device;
    binding.queue = g_cmdQueue;

    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = g_xrSystemId;

    r = xrCreateSession(g_xrInstance, &sci, &g_xrSession);
    if (!xr_check(g_xrInstance, r, "xrCreateSession"))
        return false;
    LOG("OpenXR session created!");

    // Reference space
    XrReferenceSpaceCreateInfo rsci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace = {{0,0,0,1}, {0,0,0}};
    r = xrCreateReferenceSpace(g_xrSession, &rsci, &g_xrSpace);
    if (!xr_check(g_xrInstance, r, "xrCreateReferenceSpace"))
        return false;

    return true;
}

static bool create_swapchains() {
    uint32_t fmtCount;
    xrEnumerateSwapchainFormats(g_xrSession, 0, &fmtCount, nullptr);
    std::vector<int64_t> formats(fmtCount);
    xrEnumerateSwapchainFormats(g_xrSession, fmtCount, &fmtCount, formats.data());

    int64_t chosenFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    bool found = false;
    for (auto fmt : formats) {
        VERBOSE("  Swapchain format: DXGI %ld", (long)fmt);
        if (fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) found = true;
    }
    if (!found) {
        chosenFormat = formats[0];
        LOG("Using fallback format %ld", (long)chosenFormat);
    }

    g_swapchains.resize(g_viewCount);
    g_projViews.resize(g_viewCount, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});

    // Count total images needed for RTV heap
    uint32_t totalImages = 0;

    for (uint32_t i = 0; i < g_viewCount; i++) {
        auto &sc = g_swapchains[i];
        sc.width = g_viewConfigs[i].recommendedImageRectWidth;
        sc.height = g_viewConfigs[i].recommendedImageRectHeight;

        XrSwapchainCreateInfo sci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sci.format = chosenFormat;
        sci.sampleCount = 1;
        sci.width = sc.width;
        sci.height = sc.height;
        sci.faceCount = 1;
        sci.arraySize = 1;
        sci.mipCount = 1;

        XrResult r = xrCreateSwapchain(g_xrSession, &sci, &sc.swapchain);
        if (!xr_check(g_xrInstance, r, "xrCreateSwapchain"))
            return false;

        uint32_t imgCount;
        xrEnumerateSwapchainImages(sc.swapchain, 0, &imgCount, nullptr);
        sc.images.resize(imgCount, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
        xrEnumerateSwapchainImages(sc.swapchain, imgCount, &imgCount,
                                   (XrSwapchainImageBaseHeader*)sc.images.data());

        VERBOSE("Swapchain %u: %ux%u, %u images", i, sc.width, sc.height, imgCount);

        sc.rtvBaseIndex = totalImages;
        totalImages += imgCount;

        g_projViews[i].subImage.swapchain = sc.swapchain;
        g_projViews[i].subImage.imageRect.offset = {0, 0};
        g_projViews[i].subImage.imageRect.extent = {(int32_t)sc.width, (int32_t)sc.height};
        g_projViews[i].subImage.imageArrayIndex = 0;
    }

    // Create RTV descriptor heap
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heapDesc.NumDescriptors = totalImages;
    check_hr(g_device->CreateDescriptorHeap(
        &heapDesc, IID_ID3D12DescriptorHeap, (void**)&g_rtvHeap
    ), "CreateDescriptorHeap (RTV)");

    g_rtvDescriptorSize = g_device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_totalRTVs = totalImages;

    // Create RTVs for all swapchain images
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < g_viewCount; i++) {
        auto &sc = g_swapchains[i];
        for (uint32_t j = 0; j < (uint32_t)sc.images.size(); j++) {
            D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
            rtvDesc.Format = (DXGI_FORMAT)chosenFormat;
            rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            g_device->CreateRenderTargetView(sc.images[j].texture, &rtvDesc, rtvHandle);
            rtvHandle.ptr += g_rtvDescriptorSize;
        }
    }

    LOG("Swapchains created: %u views, %ux%u, %u total RTVs", g_viewCount,
        g_swapchains[0].width, g_swapchains[0].height, totalImages);
    return true;
}

static D3D12_CPU_DESCRIPTOR_HANDLE get_rtv(uint32_t eye, uint32_t imageIndex) {
    D3D12_CPU_DESCRIPTOR_HANDLE handle = g_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += (g_swapchains[eye].rtvBaseIndex + imageIndex) * g_rtvDescriptorSize;
    return handle;
}

static void render_eye(uint32_t eye, uint32_t imageIndex, const Mat4 &vp, float time) {
    auto &sc = g_swapchains[eye];
    ID3D12Resource *rt = sc.images[imageIndex].texture;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = get_rtv(eye, imageIndex);

    // Update constant buffer
    Mat4 model = mat4_translation(0.0f, 1.0f, -3.0f);
    Mat4 mvp = mat4_mul(vp, model);
    CBuffer cb;
    cb.mvp = mvp;
    cb.time = time;
    memcpy(g_cbMapped, &cb, sizeof(cb));

    // Transition render target: COMMON → RENDER_TARGET
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = rt;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g_cmdList->ResourceBarrier(1, &barrier);

    // Clear + set render target
    float clearColor[] = {0.0f, 0.0f, 0.05f, 1.0f};
    g_cmdList->ClearRenderTargetView(rtv, clearColor, 0, nullptr);
    g_cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

    // Viewport + scissor
    D3D12_VIEWPORT viewport = {0, 0, (float)sc.width, (float)sc.height, 0, 1};
    D3D12_RECT scissor = {0, 0, (LONG)sc.width, (LONG)sc.height};
    g_cmdList->RSSetViewports(1, &viewport);
    g_cmdList->RSSetScissorRects(1, &scissor);

    // Draw
    g_cmdList->SetGraphicsRootSignature(g_rootSig);
    g_cmdList->SetPipelineState(g_pso);
    g_cmdList->SetGraphicsRootConstantBufferView(0, g_cbUpload->GetGPUVirtualAddress());
    g_cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_cmdList->IASetVertexBuffers(0, 1, &g_vbView);
    g_cmdList->DrawInstanced(3, 1, 0, 0);

    // Transition: RENDER_TARGET → COMMON (for OpenXR submission)
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
    g_cmdList->ResourceBarrier(1, &barrier);
}

// ============================================================================
// Main
// ============================================================================

int main(int argc, char *argv[]) {
    const char *debug_env = getenv("DXVK_OPENXR_SAMPLE_DEBUG");
    g_verbose = debug_env && (strcmp(debug_env, "1") == 0 || strcmp(debug_env, "true") == 0);

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    LOG("Initializing D3D12 via vkd3d...");
    init_d3d12();
    init_pipeline();

    LOG("Initializing OpenXR...");
    if (!init_openxr()) {
        LOG("OpenXR init failed. Is a runtime running?");
        return 1;
    }

    // Main loop
    bool quit = false;
    bool sessionRunning = false;
    bool framecycleActive = false;
    XrSessionState sessionState = XR_SESSION_STATE_UNKNOWN;
    int frameCount = 0;
    uint64_t startTicks = SDL_GetTicksNS();

    while (!quit) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT)
                quit = true;
        }

        // Poll OpenXR events
        XrEventDataBuffer event = {XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(g_xrInstance, &event) == XR_SUCCESS) {
            if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                auto *sse = (XrEventDataSessionStateChanged*)&event;
                sessionState = sse->state;
                VERBOSE("Session state -> %d", sessionState);

                switch (sessionState) {
                case XR_SESSION_STATE_READY:
                    if (!sessionRunning) {
                        XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO};
                        bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                        xr_check(g_xrInstance, xrBeginSession(g_xrSession, &bi), "xrBeginSession");
                        sessionRunning = true;
                        if (!create_swapchains()) return 1;
                    }
                    framecycleActive = true;
                    break;
                case XR_SESSION_STATE_SYNCHRONIZED:
                case XR_SESSION_STATE_VISIBLE:
                case XR_SESSION_STATE_FOCUSED:
                    framecycleActive = true;
                    break;
                case XR_SESSION_STATE_STOPPING:
                    if (sessionRunning) {
                        xr_check(g_xrInstance, xrEndSession(g_xrSession), "xrEndSession");
                        sessionRunning = false;
                    }
                    framecycleActive = false;
                    break;
                case XR_SESSION_STATE_EXITING:
                case XR_SESSION_STATE_LOSS_PENDING:
                    quit = true;
                    break;
                default:
                    framecycleActive = false;
                    break;
                }
            } else if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                quit = true;
            }
            event = {XR_TYPE_EVENT_DATA_BUFFER};
        }

        if (!framecycleActive) {
            SDL_Delay(10);
            continue;
        }

        // Frame cycle
        XrFrameState frameState = {XR_TYPE_FRAME_STATE};
        XrFrameWaitInfo fwi = {XR_TYPE_FRAME_WAIT_INFO};
        if (!xr_check(g_xrInstance, xrWaitFrame(g_xrSession, &fwi, &frameState), "xrWaitFrame"))
            break;

        XrFrameBeginInfo fbi = {XR_TYPE_FRAME_BEGIN_INFO};
        if (!xr_check(g_xrInstance, xrBeginFrame(g_xrSession, &fbi), "xrBeginFrame"))
            break;

        // Locate views
        XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
        vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        vli.displayTime = frameState.predictedDisplayTime;
        vli.space = g_xrSpace;

        XrViewState viewState = {XR_TYPE_VIEW_STATE};
        uint32_t viewCount = g_viewCount;
        xrLocateViews(g_xrSession, &vli, &viewState, viewCount, &viewCount, g_views.data());

        bool shouldRender = frameState.shouldRender &&
            (viewState.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT);

        if (shouldRender) {
            float time = (float)(SDL_GetTicksNS() - startTicks) / 1.0e9f;

            // Reset command allocator + command list for this frame
            g_cmdAlloc->Reset();
            g_cmdList->Reset(g_cmdAlloc, nullptr);

            for (uint32_t i = 0; i < g_viewCount; i++) {
                auto &sc = g_swapchains[i];

                XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                uint32_t imgIdx;
                xrAcquireSwapchainImage(sc.swapchain, &ai, &imgIdx);

                XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wi.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(sc.swapchain, &wi);

                Mat4 proj = mat4_projection_fov(g_views[i].fov, 0.1f, 100.0f);
                Mat4 view = mat4_view(g_views[i].pose);
                Mat4 vp_mat = mat4_mul(proj, view);

                render_eye(i, imgIdx, vp_mat, time);

                XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(sc.swapchain, &ri);

                g_projViews[i].pose = g_views[i].pose;
                g_projViews[i].fov = g_views[i].fov;
            }

            // Close and execute command list
            g_cmdList->Close();
            ID3D12CommandList *lists[] = {(ID3D12CommandList*)g_cmdList};
            g_cmdQueue->ExecuteCommandLists(1, lists);

            // Wait for GPU before ending frame
            wait_for_gpu();
        }

        // End frame
        XrCompositionLayerProjection layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        layer.space = g_xrSpace;
        layer.viewCount = g_viewCount;
        layer.views = g_projViews.data();

        const XrCompositionLayerBaseHeader *layers[] = {(XrCompositionLayerBaseHeader*)&layer};

        XrFrameEndInfo fei = {XR_TYPE_FRAME_END_INFO};
        fei.displayTime = frameState.predictedDisplayTime;
        fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        fei.layerCount = shouldRender ? 1 : 0;
        fei.layers = shouldRender ? layers : nullptr;

        xr_check(g_xrInstance, xrEndFrame(g_xrSession, &fei), "xrEndFrame");

        frameCount++;
        if (g_verbose && (frameCount % 300 == 0))
            VERBOSE("Frame %d", frameCount);
    }

    LOG("Exiting after %d frames.", frameCount);

    // Cleanup
    wait_for_gpu();

    for (auto &sc : g_swapchains) {
        if (sc.swapchain) xrDestroySwapchain(sc.swapchain);
    }
    if (g_xrSpace) xrDestroySpace(g_xrSpace);
    if (g_xrSession) xrDestroySession(g_xrSession);
    if (g_xrInstance) xrDestroyInstance(g_xrInstance);

    if (g_rtvHeap) g_rtvHeap->Release();
    if (g_cbUpload) { g_cbUpload->Unmap(0, nullptr); g_cbUpload->Release(); }
    if (g_vertexBuffer) g_vertexBuffer->Release();
    if (g_pso) g_pso->Release();
    if (g_rootSig) g_rootSig->Release();
    if (g_fence) g_fence->Release();
    if (g_fenceEvent) vkd3d_destroy_event(g_fenceEvent);
    if (g_cmdList) g_cmdList->Release();
    if (g_cmdAlloc) g_cmdAlloc->Release();
    if (g_cmdQueue) g_cmdQueue->Release();
    if (g_device) g_device->Release();

    SDL_Quit();
    return 0;
}
