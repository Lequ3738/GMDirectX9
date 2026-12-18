// DepthFormatProbe —— 探测本机 D3D9Ex 设备对深度缓冲/深度纹理格式的支持。
// 对每个候选格式打印 CheckDeviceFormat(表面/纹理)、CheckDepthStencilMatch、
// QUERY_FILTER，并对可建深度纹理的格式实际建纹理、绑深度面、清深度、作为纹理
// 采样到颜色 RT 再读回，验证"深度写入 -> shader 采样"整条链路。
#include <windows.h>
#include <d3d9.h>
#include <d3dx9.h>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "d3dx9.lib")

static const char* hrstr(HRESULT hr)
{
    switch (hr)
    {
        case D3D_OK: return "S_OK";
        case D3DERR_INVALIDCALL: return "INVALIDCALL";
        case D3DERR_NOTAVAILABLE: return "NOTAVAILABLE";
        case D3DERR_UNSUPPORTEDCOLOROPERATION: return "UNSUPPORTED";
        default: return "FAIL";
    }
}

struct Vertex
{
    float x, y, z, rhw;
    float u, v;
};

static IDirect3DPixelShader9* make_depth_shader(IDirect3DDevice9* dev)
{
    static const char* psSrc =
        "sampler2D sDepth;\n"
        "float4 main(float2 uv : TEXCOORD0) : COLOR\n"
        "{\n"
        "    float d = tex2D(sDepth, uv).r;\n"
        "    return float4(d, d, d, 1);\n"
        "}\n";
    ID3DXBuffer* code = nullptr;
    ID3DXBuffer* err = nullptr;
    HRESULT hr = D3DXCompileShader(psSrc, (UINT)strlen(psSrc), nullptr, nullptr,
        "main", "ps_2_0", 0, &code, &err, nullptr);
    if (FAILED(hr) || !code)
    {
        printf("  [shader] compile failed: %s %s\n", hrstr(hr),
            err ? (const char*)err->GetBufferPointer() : "");
        if (err) err->Release();
        return nullptr;
    }
    IDirect3DPixelShader9* ps = nullptr;
    hr = dev->CreatePixelShader((const DWORD*)code->GetBufferPointer(), &ps);
    code->Release();
    if (err) err->Release();
    if (FAILED(hr)) { printf("  [shader] create failed: %s\n", hrstr(hr)); return nullptr; }
    return ps;
}

// 深度面清 0.25 -> 作为纹理采样 -> 输出到颜色 RT -> 读回中心像素。
static void try_sample(IDirect3DDevice9* dev, IDirect3DPixelShader9* ps, const char* name, D3DFORMAT fmt)
{
    const UINT S = 64;
    IDirect3DTexture9* depthTex = nullptr;
    IDirect3DSurface9* depthSurf = nullptr;
    IDirect3DSurface9* rt = nullptr;
    IDirect3DSurface9* sys = nullptr;
    IDirect3DSurface9* bb = nullptr;
    dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    D3DVIEWPORT9 vp = { 0, 0, S, S, 0.0f, 1.0f };
    Vertex verts[4] = {
        { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f },
        { (float)S, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f },
        { 0.0f, (float)S, 0.0f, 1.0f, 0.0f, 1.0f },
        { (float)S, (float)S, 0.0f, 1.0f, 1.0f, 1.0f },
    };

    HRESULT hr = dev->CreateTexture(S, S, 1, D3DUSAGE_DEPTHSTENCIL, fmt, D3DPOOL_DEFAULT, &depthTex, nullptr);
    if (FAILED(hr)) { printf("  [sample] CreateTexture failed: %s\n", hrstr(hr)); return; }

    hr = depthTex->GetSurfaceLevel(0, &depthSurf);
    if (FAILED(hr)) { printf("  [sample] GetSurfaceLevel failed: %s\n", hrstr(hr)); goto done; }

    hr = dev->CreateRenderTarget(S, S, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr);
    if (FAILED(hr)) { printf("  [sample] CreateRenderTarget failed: %s\n", hrstr(hr)); goto done; }

    hr = dev->CreateOffscreenPlainSurface(S, S, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr);
    if (FAILED(hr)) { printf("  [sample] CreateOffscreenPlainSurface failed: %s\n", hrstr(hr)); goto done; }

    if (!ps) { printf("  [sample] no shader\n"); goto done; }

    dev->BeginScene();
    dev->SetRenderTarget(0, rt);
    hr = dev->SetDepthStencilSurface(depthSurf);
    if (FAILED(hr)) { dev->EndScene(); printf("  [sample] SetDepthStencilSurface failed: %s\n", hrstr(hr)); goto done; }

    dev->SetViewport(&vp);
    hr = dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFFFF00FF, 0.25f, 0);
    if (FAILED(hr)) { dev->EndScene(); printf("  [sample] Clear failed: %s\n", hrstr(hr)); goto done; }

    // 解绑深度面后才能把同一纹理绑到采样器
    dev->SetDepthStencilSurface(nullptr);
    dev->SetPixelShader(ps);
    dev->SetTexture(0, depthTex);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);

    hr = dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex));
    dev->EndScene();

    if (FAILED(hr)) { printf("  [sample] DrawPrimitiveUP failed: %s\n", hrstr(hr)); goto done; }

    hr = dev->GetRenderTargetData(rt, sys);
    if (FAILED(hr)) { printf("  [sample] GetRenderTargetData failed: %s\n", hrstr(hr)); goto done; }

    {
        D3DLOCKED_RECT lr = {};
        hr = sys->LockRect(&lr, nullptr, D3DLOCK_READONLY);
        if (FAILED(hr)) { printf("  [sample] LockRect failed: %s\n", hrstr(hr)); goto done; }
        const DWORD px = *(const DWORD*)((const BYTE*)lr.pBits + (S / 2) * lr.Pitch + (S / 2) * 4);
        sys->UnlockRect();
        const unsigned r = (px >> 16) & 0xFF, g = (px >> 8) & 0xFF, b = px & 0xFF, a = (px >> 24) & 0xFF;
        printf("  [sample] pixel=%08lX r=%u g=%u b=%u a=%u (clear z=0.25 期望 r~64)\n",
            (unsigned long)px, r, g, b, a);
    }

done:
    if (bb) dev->SetRenderTarget(0, bb);
    dev->SetDepthStencilSurface(nullptr);
    dev->SetTexture(0, nullptr);
    dev->SetPixelShader(nullptr);
    if (depthSurf) depthSurf->Release();
    if (depthTex) depthTex->Release();
    if (rt) rt->Release();
    if (sys) sys->Release();
    if (bb) bb->Release();
}

static void try_lock(IDirect3DDevice9* dev, const char* name, D3DFORMAT fmt)
{
    const UINT S = 64;
    IDirect3DSurface9* ds = nullptr;
    HRESULT hr = dev->CreateDepthStencilSurface(S, S, fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &ds, nullptr);
    if (FAILED(hr)) { printf("  [lock] CreateDepthStencilSurface failed: %s\n", hrstr(hr)); return; }

    dev->BeginScene();
    hr = dev->SetDepthStencilSurface(ds);
    if (SUCCEEDED(hr))
        hr = dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.25f, 0);
    dev->EndScene();
    dev->SetDepthStencilSurface(nullptr);
    if (FAILED(hr)) { printf("  [lock] clear failed: %s\n", hrstr(hr)); ds->Release(); return; }

    D3DLOCKED_RECT lr = {};
    hr = ds->LockRect(&lr, nullptr, D3DLOCK_READONLY);
    if (FAILED(hr))
    {
        printf("  [lock] LockRect failed: %s\n", hrstr(hr));
        ds->Release();
        return;
    }
    const BYTE* p = (const BYTE*)lr.pBits + (S / 2) * lr.Pitch + (S / 2) * (fmt == D3DFMT_D16_LOCKABLE ? 2 : 4);
    if (fmt == D3DFMT_D32F_LOCKABLE)
    {
        float f = *(const float*)p;
        printf("  [lock] LockRect ok pitch=%ld float=%.6f\n", (long)lr.Pitch, f);
    }
    else if (fmt == D3DFMT_D16_LOCKABLE)
    {
        unsigned short v = *(const unsigned short*)p;
        printf("  [lock] LockRect ok pitch=%ld u16=%u (%.6f)\n", (long)lr.Pitch, (unsigned)v, v / 65535.0);
    }
    else
    {
        unsigned long v = *(const unsigned long*)p;
        printf("  [lock] LockRect ok pitch=%ld raw=%08lX\n", (long)lr.Pitch, v);
    }
    ds->UnlockRect();
    ds->Release();
}

int main()
{
    HWND hwnd = CreateWindowA("STATIC", "depth_probe", WS_OVERLAPPEDWINDOW, 0, 0, 128, 128,
        nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);

    IDirect3D9Ex* d3d = nullptr;
    HRESULT hr = Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d);
    if (FAILED(hr) || !d3d) { printf("Direct3DCreate9Ex failed: %s\n", hrstr(hr)); return 1; }

    D3DADAPTER_IDENTIFIER9 id = {};
    d3d->GetAdapterIdentifier(D3DADAPTER_DEFAULT, 0, &id);
    printf("adapter: %s\ndriver: %s %lu.%lu.%lu.%lu\n", id.Description, id.Driver,
        (unsigned long)HIWORD(id.DriverVersion.HighPart), (unsigned long)LOWORD(id.DriverVersion.HighPart),
        (unsigned long)HIWORD(id.DriverVersion.LowPart), (unsigned long)LOWORD(id.DriverVersion.LowPart));
    printf("adapters: %u\n", (unsigned)d3d->GetAdapterCount());

    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferWidth = 64;
    pp.BackBufferHeight = 64;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    IDirect3DDevice9* dev = nullptr;
    hr = d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
        D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, nullptr, (IDirect3DDevice9Ex**)&dev);
    if (FAILED(hr))
    {
        hr = d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, nullptr, (IDirect3DDevice9Ex**)&dev);
        if (FAILED(hr)) { printf("CreateDeviceEx failed: %s\n", hrstr(hr)); d3d->Release(); return 1; }
        printf("device: SWVP\n");
    }
    else printf("device: HWVP\n");

    IDirect3DPixelShader9* ps = make_depth_shader(dev);

    D3DDISPLAYMODE mode = {};
    d3d->GetAdapterDisplayMode(D3DADAPTER_DEFAULT, &mode);
    printf("display mode: %ux%u fmt=%lu\n", (unsigned)mode.Width, (unsigned)mode.Height, (unsigned long)mode.Format);

    struct Fmt { const char* name; D3DFORMAT fmt; };
    const Fmt fmts[] = {
        { "INTZ",          (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z') },
        { "DF24",          (D3DFORMAT)MAKEFOURCC('D', 'F', '2', '4') },
        { "DF16",          (D3DFORMAT)MAKEFOURCC('D', 'F', '1', '6') },
        { "D32F_LOCKABLE", D3DFMT_D32F_LOCKABLE },
        { "D32_LOCKABLE",  D3DFMT_D32_LOCKABLE },
        { "D16_LOCKABLE",  D3DFMT_D16_LOCKABLE },
        { "D24S8",         D3DFMT_D24S8 },
        { "D24X8",         D3DFMT_D24X8 },
        { "D24FS8",        D3DFMT_D24FS8 },
        { "D16",           D3DFMT_D16 },
        { "D32",           D3DFMT_D32 },
    };

    for (const Fmt& f : fmts)
    {
        HRESULT surf = d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, mode.Format,
            D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_SURFACE, f.fmt);
        HRESULT tex = d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, mode.Format,
            D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, f.fmt);
        HRESULT match = d3d->CheckDepthStencilMatch(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
            mode.Format, D3DFMT_A8R8G8B8, f.fmt);
        HRESULT filter = d3d->CheckDeviceFormat(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, mode.Format,
            D3DUSAGE_QUERY_FILTER, D3DRTYPE_TEXTURE, f.fmt);

        IDirect3DSurface9* ds = nullptr;
        HRESULT cds = dev->CreateDepthStencilSurface(64, 64, f.fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &ds, nullptr);
        if (ds) ds->Release();
        IDirect3DTexture9* dt = nullptr;
        HRESULT ctex = dev->CreateTexture(64, 64, 1, D3DUSAGE_DEPTHSTENCIL, f.fmt, D3DPOOL_DEFAULT, &dt, nullptr);

        printf("%-15s checkSurf=%-8s checkTex=%-8s match=%-8s filter=%-8s createDS=%-8s createTex=%-8s\n",
            f.name, hrstr(surf), hrstr(tex), hrstr(match), hrstr(filter), hrstr(cds), hrstr(ctex));

        if (SUCCEEDED(ctex))
        {
            dt->Release();
            try_sample(dev, ps, f.name, f.fmt);
        }
        else if (dt) dt->Release();

        if (SUCCEEDED(cds) &&
            (f.fmt == D3DFMT_D32F_LOCKABLE || f.fmt == D3DFMT_D16_LOCKABLE || f.fmt == D3DFMT_D24S8))
            try_lock(dev, f.name, f.fmt);
    }

    if (ps) ps->Release();
    dev->Release();
    d3d->Release();
    DestroyWindow(hwnd);
    return 0;
}
