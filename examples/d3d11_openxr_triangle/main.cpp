#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>

#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wsi/native_sdl3.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

// Compiled shader bytecode
#include "triangle_vs.h"
#include "triangle_ps.h"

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

// Constant buffer data (must match shader cbuffer layout)
struct alignas(16) CBuffer {
    Mat4 mvp;
    float time;
    float _pad[3];
};

// ============================================================================
// Globals
// ============================================================================

static ID3D11Device *g_device = nullptr;
static ID3D11DeviceContext *g_ctx = nullptr;

static ID3D11VertexShader *g_vs = nullptr;
static ID3D11PixelShader *g_ps = nullptr;
static ID3D11InputLayout *g_inputLayout = nullptr;
static ID3D11Buffer *g_vertexBuffer = nullptr;
static ID3D11Buffer *g_constantBuffer = nullptr;
static ID3D11RasterizerState *g_rasterState = nullptr;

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
    std::vector<XrSwapchainImageD3D11KHR> images;
    std::vector<ID3D11RenderTargetView*> rtvs;
};
static std::vector<SwapchainData> g_swapchains;
static std::vector<XrCompositionLayerProjectionView> g_projViews;

// ============================================================================
// Setup
// ============================================================================

static void ensure_wsi_env() {
    const char *current = getenv("DXVK_WSI_DRIVER");
    if (!current) {
        setenv("DXVK_WSI_DRIVER", "SDL3", 0);
        VERBOSE("Set DXVK_WSI_DRIVER=SDL3");
    } else {
        VERBOSE("DXVK_WSI_DRIVER=%s", current);
    }
}

static void init_d3d11() {
    D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
    check_hr(D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        0, &featureLevel, 1,
        D3D11_SDK_VERSION, &g_device, nullptr, &g_ctx
    ), "D3D11CreateDevice");
}

static void init_pipeline() {
    check_hr(g_device->CreateVertexShader(
        triangle_vs_dxbc, triangle_vs_dxbc_len, nullptr, &g_vs), "CreateVertexShader");

    check_hr(g_device->CreatePixelShader(
        triangle_ps_dxbc, triangle_ps_dxbc_len, nullptr, &g_ps), "CreatePixelShader");

    D3D11_INPUT_ELEMENT_DESC layoutDesc[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    check_hr(g_device->CreateInputLayout(
        layoutDesc, 2, triangle_vs_dxbc, triangle_vs_dxbc_len, &g_inputLayout), "CreateInputLayout");

    // Triangle: 5x5 meters in XY plane, facing +Z
    float s = 2.5f;
    float vertices[] = {
         0.0f,  s,    0.0f,   1.0f, 0.0f, 0.0f,
        -s,    -s,    0.0f,   0.0f, 1.0f, 0.0f,
         s,    -s,    0.0f,   0.0f, 0.0f, 1.0f,
    };

    D3D11_BUFFER_DESC vbd = {};
    vbd.ByteWidth = sizeof(vertices);
    vbd.Usage = D3D11_USAGE_DEFAULT;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA vsd = {};
    vsd.pSysMem = vertices;
    check_hr(g_device->CreateBuffer(&vbd, &vsd, &g_vertexBuffer), "CreateBuffer (vertex)");

    D3D11_BUFFER_DESC cbd = {};
    cbd.ByteWidth = sizeof(CBuffer);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    check_hr(g_device->CreateBuffer(&cbd, nullptr, &g_constantBuffer), "CreateBuffer (constant)");

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.FrontCounterClockwise = FALSE;
    rd.DepthClipEnable = TRUE;
    check_hr(g_device->CreateRasterizerState(&rd, &g_rasterState), "CreateRasterizerState");
}

static bool init_openxr() {
    XrInstanceCreateInfo ici = {XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy(ici.applicationInfo.applicationName, "DXVK OpenXR Sample");
    ici.applicationInfo.applicationVersion = 1;
    ici.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);

    const char *extensions[] = {XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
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

    // Get view configuration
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

    // Must call xrGetD3D11GraphicsRequirementsKHR before xrCreateSession
    PFN_xrGetD3D11GraphicsRequirementsKHR pfnGetReqs = nullptr;
    xrGetInstanceProcAddr(g_xrInstance, "xrGetD3D11GraphicsRequirementsKHR",
                          (PFN_xrVoidFunction*)&pfnGetReqs);
    XrGraphicsRequirementsD3D11KHR reqs = {XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    r = pfnGetReqs(g_xrInstance, g_xrSystemId, &reqs);
    if (!xr_check(g_xrInstance, r, "xrGetD3D11GraphicsRequirementsKHR"))
        return false;
    VERBOSE("D3D11 requirements: minFeatureLevel=%d", reqs.minFeatureLevel);

    // Create session with D3D11 graphics binding
    XrGraphicsBindingD3D11KHR binding = {XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};
    binding.device = g_device;

    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = g_xrSystemId;

    r = xrCreateSession(g_xrInstance, &sci, &g_xrSession);
    if (!xr_check(g_xrInstance, r, "xrCreateSession"))
        return false;
    LOG("OpenXR session created!");

    // Reference space (LOCAL = seated origin)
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

    // Pick DXGI_FORMAT_R8G8B8A8_UNORM_SRGB (29) if available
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
        sc.images.resize(imgCount, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        xrEnumerateSwapchainImages(sc.swapchain, imgCount, &imgCount,
                                   (XrSwapchainImageBaseHeader*)sc.images.data());

        VERBOSE("Swapchain %u: %ux%u, %u images", i, sc.width, sc.height, imgCount);

        // Create render target views for each image
        sc.rtvs.resize(imgCount);
        for (uint32_t j = 0; j < imgCount; j++) {
            HRESULT hr = g_device->CreateRenderTargetView(
                sc.images[j].texture, nullptr, &sc.rtvs[j]);
            if (FAILED(hr)) {
                LOG("CreateRenderTargetView failed: swapchain %u img %u hr=0x%08x",
                    i, j, (unsigned)hr);
                return false;
            }
        }

        g_projViews[i].subImage.swapchain = sc.swapchain;
        g_projViews[i].subImage.imageRect.offset = {0, 0};
        g_projViews[i].subImage.imageRect.extent = {(int32_t)sc.width, (int32_t)sc.height};
        g_projViews[i].subImage.imageArrayIndex = 0;
    }

    LOG("Swapchains created: %u views, %ux%u", g_viewCount,
        g_swapchains[0].width, g_swapchains[0].height);
    return true;
}

static void render_eye(uint32_t eye, uint32_t imageIndex, const Mat4 &vp, float time) {
    auto &sc = g_swapchains[eye];
    ID3D11RenderTargetView *rtv = sc.rtvs[imageIndex];

    // Model: triangle at (0, 1, -3) facing +Z
    Mat4 model = mat4_translation(0.0f, 1.0f, -3.0f);
    Mat4 mvp = mat4_mul(vp, model);

    // Update constant buffer
    CBuffer cb;
    cb.mvp = mvp;
    cb.time = time;

    D3D11_MAPPED_SUBRESOURCE mapped;
    g_ctx->Map(g_constantBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    memcpy(mapped.pData, &cb, sizeof(cb));
    g_ctx->Unmap(g_constantBuffer, 0);

    float clearColor[] = {0.0f, 0.0f, 0.05f, 1.0f};
    g_ctx->ClearRenderTargetView(rtv, clearColor);
    g_ctx->OMSetRenderTargets(1, &rtv, nullptr);

    D3D11_VIEWPORT viewport = {0, 0, (float)sc.width, (float)sc.height, 0, 1};
    g_ctx->RSSetViewports(1, &viewport);
    g_ctx->RSSetState(g_rasterState);

    g_ctx->IASetInputLayout(g_inputLayout);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT stride = 6 * sizeof(float), offset = 0;
    g_ctx->IASetVertexBuffers(0, 1, &g_vertexBuffer, &stride, &offset);

    g_ctx->VSSetShader(g_vs, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &g_constantBuffer);
    g_ctx->PSSetShader(g_ps, nullptr, 0);
    g_ctx->PSSetConstantBuffers(0, 1, &g_constantBuffer);

    g_ctx->Draw(3, 0);
    g_ctx->Flush();
}

// ============================================================================
// Main
// ============================================================================

int main(int argc, char *argv[]) {
    const char *debug_env = getenv("DXVK_OPENXR_SAMPLE_DEBUG");
    g_verbose = debug_env && (strcmp(debug_env, "1") == 0 || strcmp(debug_env, "true") == 0);

    ensure_wsi_env();

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    LOG("Initializing D3D11 via DXVK...");
    init_d3d11();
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
                Mat4 vp = mat4_mul(proj, view);

                render_eye(i, imgIdx, vp, time);

                XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(sc.swapchain, &ri);

                g_projViews[i].pose = g_views[i].pose;
                g_projViews[i].fov = g_views[i].fov;
            }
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

    for (auto &sc : g_swapchains) {
        for (auto rtv : sc.rtvs) if (rtv) rtv->Release();
        if (sc.swapchain) xrDestroySwapchain(sc.swapchain);
    }
    if (g_xrSpace) xrDestroySpace(g_xrSpace);
    if (g_xrSession) xrDestroySession(g_xrSession);
    if (g_xrInstance) xrDestroyInstance(g_xrInstance);

    g_rasterState->Release();
    g_constantBuffer->Release();
    g_vertexBuffer->Release();
    g_inputLayout->Release();
    g_ps->Release();
    g_vs->Release();
    g_ctx->Release();
    g_device->Release();

    SDL_Quit();
    return 0;
}
