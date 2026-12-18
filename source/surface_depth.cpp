#include "surface_depth.h"
#include <vector>
#include <cstring>

namespace
{
    struct Entry
    {
        int id = -1;
        IDirect3DSurface9* rt = nullptr;
        IDirect3DSurface9* depth = nullptr;
        IDirect3DTexture9* depth_tex = nullptr;
        UINT width = 0;
        UINT height = 0;
        DWORD format = 0;
        DWORD kind = GMDX9_DEPTH_NONE;
    };

    IDirect3DDevice9* g_dev = nullptr;
    IDirect3DSurface9* g_backbuffer = nullptr;
    IDirect3DSurface9* g_auto_depth = nullptr;
    IDirect3DSurface9* g_current_depth = nullptr;
    IDirect3DSurface9* g_current_rt = nullptr;
    DWORD g_generation = 0;
    std::vector<Entry> g_entries;
    std::vector<D3DFORMAT> g_hw_formats;
#ifdef GMDX9_RECOVERY_TEST
    bool g_force_lockable = false;
#endif

    Entry* find_entry_by_id(int id)
    {
        for (auto& e : g_entries)
            if (e.id == id) return &e;
        return nullptr;
    }

    Entry* find_entry_by_rt(IDirect3DSurface9* rt)
    {
        if (!rt) return nullptr;
        for (auto& e : g_entries)
            if (e.rt == rt) return &e;
        return nullptr;
    }

    void release_entry(Entry& e)
    {
        if (e.depth_tex) { e.depth_tex->Release(); e.depth_tex = nullptr; }
        if (e.depth) { e.depth->Release(); e.depth = nullptr; }
        if (e.rt) { e.rt->Release(); e.rt = nullptr; }
    }

    void erase_entry(Entry* e)
    {
        if (!e) return;
        if (g_current_rt == e->rt)
        {
            if (g_current_depth == e->depth) g_current_depth = nullptr;
            g_current_rt = nullptr;
        }
        release_entry(*e);
        for (size_t i = 0; i < g_entries.size(); ++i)
        {
            if (&g_entries[i] == e)
            {
                g_entries.erase(g_entries.begin() + i);
                break;
            }
        }
    }

    void clear_all_state()
    {
        for (auto& e : g_entries)
            release_entry(e);
        g_entries.clear();
        if (g_auto_depth) { g_auto_depth->Release(); g_auto_depth = nullptr; }
        if (g_backbuffer) { g_backbuffer->Release(); g_backbuffer = nullptr; }
        g_current_depth = nullptr;
        g_current_rt = nullptr;
        g_dev = nullptr;
    }

    bool create_depth(Entry& e, const D3DSURFACE_DESC& rtd)
    {
        if (!g_dev) return false;

#ifndef GMDX9_RECOVERY_TEST
        for (D3DFORMAT fmt : g_hw_formats)
        {
            IDirect3DTexture9* tex = nullptr;
            if (SUCCEEDED(g_dev->CreateTexture(e.width, e.height, 1,
                    D3DUSAGE_DEPTHSTENCIL, fmt, D3DPOOL_DEFAULT, &tex, nullptr)) && tex)
            {
                IDirect3DSurface9* surf = nullptr;
                if (SUCCEEDED(tex->GetSurfaceLevel(0, &surf)) && surf)
                {
                    e.depth_tex = tex;
                    e.depth = surf;
                    e.format = (DWORD)fmt;
                    e.kind = GMDX9_DEPTH_TEXTURE;
                    return true;
                }
                tex->Release();
            }
        }
#else
        if (!g_force_lockable)
        {
            for (D3DFORMAT fmt : g_hw_formats)
            {
                IDirect3DTexture9* tex = nullptr;
                if (SUCCEEDED(g_dev->CreateTexture(e.width, e.height, 1,
                        D3DUSAGE_DEPTHSTENCIL, fmt, D3DPOOL_DEFAULT, &tex, nullptr)) && tex)
                {
                    IDirect3DSurface9* surf = nullptr;
                    if (SUCCEEDED(tex->GetSurfaceLevel(0, &surf)) && surf)
                    {
                        e.depth_tex = tex;
                        e.depth = surf;
                        e.format = (DWORD)fmt;
                        e.kind = GMDX9_DEPTH_TEXTURE;
                        return true;
                    }
                    tex->Release();
                }
            }
        }
#endif

        const D3DFORMAT lockable[] = { D3DFMT_D32F_LOCKABLE, D3DFMT_D16_LOCKABLE };
        for (D3DFORMAT fmt : lockable)
        {
            IDirect3DSurface9* surf = nullptr;
            if (SUCCEEDED(g_dev->CreateDepthStencilSurface(e.width, e.height, fmt,
                    rtd.MultiSampleType, rtd.MultiSampleQuality, FALSE, &surf, nullptr)) && surf)
            {
                e.depth = surf;
                e.format = (DWORD)fmt;
                e.kind = GMDX9_DEPTH_LOCKABLE;
                return true;
            }
        }

        IDirect3DSurface9* surf = nullptr;
        if (SUCCEEDED(g_dev->CreateDepthStencilSurface(e.width, e.height, D3DFMT_D24S8,
                rtd.MultiSampleType, rtd.MultiSampleQuality, FALSE, &surf, nullptr)) && surf)
        {
            e.depth = surf;
            e.format = (DWORD)D3DFMT_D24S8;
            e.kind = GMDX9_DEPTH_ONLY;
            return true;
        }
        return false;
    }

    bool enable_rt(int id, IDirect3DSurface9* rt, UINT width, UINT height)
    {
        if (!g_dev || !rt || id < 0) return false;
        if (Entry* old = find_entry_by_id(id))
        {
            if (old->rt == rt) return true;
            erase_entry(old);
        }

        D3DSURFACE_DESC rtd = {};
        if (FAILED(rt->GetDesc(&rtd))) return false;
        if (rtd.Width == 0 || rtd.Height == 0) return false;
        width = rtd.Width;
        height = rtd.Height;

        Entry e;
        e.id = id;
        e.width = width;
        e.height = height;
        rt->AddRef();
        e.rt = rt;
        if (!create_depth(e, rtd))
        {
            release_entry(e);
            return false;
        }
        g_entries.push_back(e);
        Entry* stored = &g_entries.back();
        if (g_current_rt == stored->rt)
        {
            if (SUCCEEDED(g_dev->SetDepthStencilSurface(stored->depth)))
                g_current_depth = stored->depth;
        }
        return true;
    }

    bool disable_id(int id)
    {
        Entry* e = find_entry_by_id(id);
        if (!e) return false;
        if (g_current_rt == e->rt && g_current_depth == e->depth && g_dev)
        {
            if (SUCCEEDED(g_dev->SetDepthStencilSurface(nullptr)))
                g_current_depth = nullptr;
        }
        erase_entry(e);
        return true;
    }

#ifndef GMDX9_RECOVERY_TEST
    // 从 runner 表面表解析表面 id：记录 16 字节 {纹理索引, 宽, 高, 存在}，
    // 纹理记录 24 字节，首字段是 IDirect3DTexture9*，存在字节在 +0x14。
    bool resolve_surface(int id, IDirect3DTexture9** out_tex)
    {
        if (id < 0) return false;
        DWORD count = *(const DWORD*)0x58D378;
        if ((DWORD)id >= count) return false;
        BYTE* arr = *(BYTE**)0x6C7240;
        if (!arr) return false;
        BYTE* rec = arr + (size_t)id * 16;
        if (rec[0x0C] == 0) return false;
        int tex_idx = *(const int*)rec;
        if (tex_idx < 0) return false;
        DWORD tex_count = *(const DWORD*)0x58D3D0;
        if ((DWORD)tex_idx >= tex_count) return false;
        BYTE* tex_arr = *(BYTE**)0x6C7320;
        if (!tex_arr) return false;
        BYTE* trec = tex_arr + (size_t)tex_idx * 24;
        if (trec[0x14] == 0) return false;
        IDirect3DTexture9* tex = *(IDirect3DTexture9**)trec;
        if (!tex) return false;
        *out_tex = tex;
        return true;
    }
#endif

    bool api_enable(int surface_id)
    {
#ifdef GMDX9_RECOVERY_TEST
        (void)surface_id;
        return false;
#else
        if (find_entry_by_id(surface_id)) return true;
        IDirect3DTexture9* tex = nullptr;
        if (!resolve_surface(surface_id, &tex)) return false;
        IDirect3DSurface9* rt = nullptr;
        if (FAILED(tex->GetSurfaceLevel(0, &rt)) || !rt) return false;
        D3DSURFACE_DESC d = {};
        bool ok = SUCCEEDED(rt->GetDesc(&d)) && enable_rt(surface_id, rt, d.Width, d.Height);
        rt->Release();
        return ok;
#endif
    }

    bool api_disable(int surface_id) { return disable_id(surface_id); }

    bool api_get_enabled(int surface_id)
    {
        Entry* e = find_entry_by_id(surface_id);
        return e && e->depth != nullptr;
    }

    bool api_query(int surface_id, gmdx9_surface_depth_info* out)
    {
        if (!out) return false;
        Entry* e = find_entry_by_id(surface_id);
        if (!e || !e->depth) return false;
        out->width = e->width;
        out->height = e->height;
        out->format = e->format;
        out->kind = e->kind;
        out->readable = (e->kind == GMDX9_DEPTH_LOCKABLE) ? TRUE : FALSE;
        out->sampleable = (e->kind == GMDX9_DEPTH_TEXTURE) ? TRUE : FALSE;
        return true;
    }

    bool api_clear(float z)
    {
        if (!g_dev || !g_current_depth) return false;
        return SUCCEEDED(g_dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, z, 0));
    }

    bool api_read(int surface_id, void* dst, UINT dst_pitch, const RECT* rect)
    {
        Entry* e = find_entry_by_id(surface_id);
        if (!e || !e->depth || e->kind != GMDX9_DEPTH_LOCKABLE || !dst) return false;

        RECT r = { 0, 0, (LONG)e->width, (LONG)e->height };
        if (rect)
        {
            r.left = rect->left < 0 ? 0 : rect->left;
            r.top = rect->top < 0 ? 0 : rect->top;
            r.right = rect->right > (LONG)e->width ? (LONG)e->width : rect->right;
            r.bottom = rect->bottom > (LONG)e->height ? (LONG)e->height : rect->bottom;
        }
        const UINT rw = (UINT)(r.right - r.left);
        const UINT rh = (UINT)(r.bottom - r.top);
        if (r.right <= r.left || r.bottom <= r.top) return false;
        if (dst_pitch < rw * 4) return false;

        D3DLOCKED_RECT lr = {};
        if (FAILED(e->depth->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return false;

        const BYTE* base = (const BYTE*)lr.pBits + (size_t)r.top * lr.Pitch;
        for (UINT y = 0; y < rh; ++y)
        {
            const BYTE* src = base + (size_t)y * lr.Pitch;
            float* out = (float*)((BYTE*)dst + (size_t)y * dst_pitch);
            if (e->format == (DWORD)D3DFMT_D32F_LOCKABLE)
            {
                const float* f = (const float*)(src + (size_t)r.left * 4);
                memcpy(out, f, (size_t)rw * 4);
            }
            else
            {
                const unsigned short* u = (const unsigned short*)(src + (size_t)r.left * 2);
                for (UINT x = 0; x < rw; ++x)
                    out[x] = (float)u[x] / 65535.0f;
            }
        }
        e->depth->UnlockRect();
        return true;
    }

    void* api_get_texture(int surface_id)
    {
        Entry* e = find_entry_by_id(surface_id);
        if (!e || e->kind != GMDX9_DEPTH_TEXTURE) return nullptr;
        return e->depth_tex;
    }

    DWORD api_generation() { return g_generation; }

    const gmdx9_surface_depth_api_v1 s_api = {
        sizeof(gmdx9_surface_depth_api_v1),
        1,
        &api_enable,
        &api_disable,
        &api_get_enabled,
        &api_query,
        &api_clear,
        &api_read,
        &api_get_texture,
        &api_generation,
    };
}

extern "C" const gmdx9_surface_depth_api_v1* __cdecl gmdx9_surface_depth_api()
{
    return &s_api;
}

void gmdx9_surface_depth_on_device_created(IDirect3DDevice9* dev, IDirect3D9* d3d9, UINT adapter)
{
    if (!dev) return;
    if (g_dev)
    {
        __try { clear_all_state(); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    g_dev = dev;
    g_generation++;
    g_hw_formats.clear();

    __try
    {
        IDirect3DSurface9* bb = nullptr;
        if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) && bb)
            g_backbuffer = bb;

        IDirect3DSurface9* ds = nullptr;
        if (SUCCEEDED(dev->GetDepthStencilSurface(&ds)) && ds)
            g_auto_depth = ds;
        else if (g_backbuffer)
        {
            D3DSURFACE_DESC bd = {};
            if (SUCCEEDED(g_backbuffer->GetDesc(&bd)))
            {
                IDirect3DSurface9* nd = nullptr;
                if (SUCCEEDED(dev->CreateDepthStencilSurface(bd.Width, bd.Height,
                        D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &nd, nullptr)) && nd)
                {
                    g_auto_depth = nd;
                    dev->SetDepthStencilSurface(nd);
                }
            }
        }
        g_current_depth = g_auto_depth;
        g_current_rt = g_backbuffer;

        if (d3d9)
        {
            D3DDISPLAYMODE mode = {};
            if (SUCCEEDED(d3d9->GetAdapterDisplayMode(adapter, &mode)))
            {
                const D3DFORMAT cands[3] = {
                    (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z'),
                    (D3DFORMAT)MAKEFOURCC('D', 'F', '2', '4'),
                    (D3DFORMAT)MAKEFOURCC('D', 'F', '1', '6'),
                };
                for (D3DFORMAT f : cands)
                {
                    if (SUCCEEDED(d3d9->CheckDeviceFormat(adapter, D3DDEVTYPE_HAL, mode.Format,
                            D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, f)) &&
                        SUCCEEDED(d3d9->CheckDepthStencilMatch(adapter, D3DDEVTYPE_HAL, mode.Format,
                            D3DFMT_A8R8G8B8, f)))
                        g_hw_formats.push_back(f);
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void gmdx9_surface_depth_on_render_target(IDirect3DDevice9* dev, IDirect3DSurface9* surface)
{
    if (!dev || dev != g_dev) return;
    Entry* e = find_entry_by_rt(surface);
    IDirect3DSurface9* want = e ? e->depth : (surface == g_backbuffer ? g_auto_depth : nullptr);
    g_current_rt = surface;
    if (want != g_current_depth)
    {
        if (SUCCEEDED(dev->SetDepthStencilSurface(want)))
            g_current_depth = want;
    }
}

void gmdx9_surface_depth_on_depth_set(IDirect3DDevice9* dev, IDirect3DSurface9* surface, HRESULT hr)
{
    if (!dev || dev != g_dev) return;
    if (SUCCEEDED(hr)) g_current_depth = surface;
}

void gmdx9_surface_depth_adjust_clear(IDirect3DDevice9* dev, DWORD* flags, float* z)
{
    if (!dev || dev != g_dev || !flags) return;
    if ((*flags & D3DCLEAR_TARGET) && !(*flags & D3DCLEAR_ZBUFFER))
    {
        Entry* e = find_entry_by_rt(g_current_rt);
        if (e && e->depth && g_current_depth == e->depth)
        {
            *flags |= D3DCLEAR_ZBUFFER;
            if (z) *z = 1.0f;
        }
    }
}

void gmdx9_surface_depth_on_surface_free(int surface_id)
{
    Entry* e = find_entry_by_id(surface_id);
    if (!e) return;
    erase_entry(e);
}

#ifndef GMDX9_RECOVERY_TEST
extern "C" void gmdx9_sd_free_notify(int surface_id)
{
    gmdx9_surface_depth_on_surface_free(surface_id);
}

__declspec(naked) static void surface_free_entry_hook()
{
    __asm
    {
        push ecx
        push edx
        push eax
        push eax
        call gmdx9_sd_free_notify
        add esp, 4
        pop eax
        pop edx
        pop ecx
        push ebx
        push esi
        mov ebx, eax
        mov eax, ebx
        push 4A0D5Ah
        ret
    }
}

void gmdx9_surface_depth_install_runner_hooks()
{
    HANDLE proc = GetCurrentProcess();
    const DWORD addr = 0x4A0D54;
    const unsigned char sig[6] = { 0x53, 0x56, 0x8B, 0xD8, 0x8B, 0xC3 };
    unsigned char cur[6];
    if (!ReadProcessMemory(proc, (const void*)addr, cur, 6, nullptr) ||
        memcmp(cur, sig, 6) != 0)
        return;
    unsigned char patch[6];
    patch[0] = 0xE9;
    int rel = (int)((const char*)&surface_free_entry_hook - (addr + 5));
    memcpy(patch + 1, &rel, 4);
    patch[5] = 0x90;
    WriteProcessMemory(proc, (void*)addr, patch, 6, nullptr);
    FlushInstructionCache(proc, (const void*)addr, 6);
}
#else
void gmdx9_surface_depth_install_runner_hooks() {}

bool gmdx9_surface_depth_test_enable(int surface_id, IDirect3DSurface9* rt, UINT width, UINT height)
{
    return enable_rt(surface_id, rt, width, height);
}

void gmdx9_surface_depth_test_force_lockable(bool force)
{
    g_force_lockable = force;
}

void gmdx9_surface_depth_test_shutdown()
{
    clear_all_state();
    g_hw_formats.clear();
}
#endif
