#include "managed_compat.h"

// D3D9Ex 设备不接受 D3DPOOL_MANAGED。当前调用方均为单 mip、无额外 usage 的纹理与
// 静态顶点/索引缓冲，改 DEFAULT+DYNAMIC 后可锁写、可采样、可绑定，语义等价。
static HRESULT(WINAPI* real_create_texture)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD,
    D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*) = nullptr;
static HRESULT(WINAPI* real_create_vertex_buffer)(IDirect3DDevice9*, UINT, DWORD, DWORD,
    D3DPOOL, IDirect3DVertexBuffer9**, HANDLE*) = nullptr;
static HRESULT(WINAPI* real_create_index_buffer)(IDirect3DDevice9*, UINT, DWORD,
    D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer9**, HANDLE*) = nullptr;

static HRESULT WINAPI CreateTexture_hook(IDirect3DDevice9* dev, UINT Width, UINT Height,
    UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool,
    IDirect3DTexture9** ppTexture, HANDLE* pSharedHandle)
{
    if (Pool == D3DPOOL_MANAGED && Levels == 1 && Usage == 0 && !pSharedHandle)
    {
        Usage = D3DUSAGE_DYNAMIC;
        Pool = D3DPOOL_DEFAULT;
    }
    return real_create_texture(dev, Width, Height, Levels, Usage, Format, Pool,
        ppTexture, pSharedHandle);
}

static HRESULT WINAPI CreateVertexBuffer_hook(IDirect3DDevice9* dev, UINT Length, DWORD Usage,
    DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer9** ppVertexBuffer, HANDLE* pSharedHandle)
{
    if (Pool == D3DPOOL_MANAGED && !pSharedHandle)
    {
        Usage |= D3DUSAGE_DYNAMIC;
        Pool = D3DPOOL_DEFAULT;
    }
    return real_create_vertex_buffer(dev, Length, Usage, FVF, Pool, ppVertexBuffer,
        pSharedHandle);
}

static HRESULT WINAPI CreateIndexBuffer_hook(IDirect3DDevice9* dev, UINT Length, DWORD Usage,
    D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer9** ppIndexBuffer, HANDLE* pSharedHandle)
{
    if (Pool == D3DPOOL_MANAGED && !pSharedHandle)
    {
        Usage |= D3DUSAGE_DYNAMIC;
        Pool = D3DPOOL_DEFAULT;
    }
    return real_create_index_buffer(dev, Length, Usage, Format, Pool, ppIndexBuffer,
        pSharedHandle);
}

struct ManagedHook
{
    int slot;
    void* wrap;
    void** real;
};

static ManagedHook g_managed_hooks[] = {
    { 23, (void*)&CreateTexture_hook,      (void**)&real_create_texture },
    { 26, (void*)&CreateVertexBuffer_hook, (void**)&real_create_vertex_buffer },
    { 27, (void*)&CreateIndexBuffer_hook,  (void**)&real_create_index_buffer },
};

bool gmdx9_managed_install_hooks(IDirect3DDevice9* dev)
{
    __try
    {
        void** vt = *(void***)dev;
        for (int i = 0; i < (int)(sizeof(g_managed_hooks) / sizeof(g_managed_hooks[0])); i++)
        {
            if (*g_managed_hooks[i].real == nullptr)
                *g_managed_hooks[i].real = vt[g_managed_hooks[i].slot];
            DWORD oldp;
            if (VirtualProtect(&vt[g_managed_hooks[i].slot], sizeof(void*),
                    PAGE_EXECUTE_READWRITE, &oldp))
            {
                vt[g_managed_hooks[i].slot] = g_managed_hooks[i].wrap;
                VirtualProtect(&vt[g_managed_hooks[i].slot], sizeof(void*), oldp, &oldp);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    return true;
}

void gmdx9_managed_restore_hooks(IDirect3DDevice9* dev)
{
    __try
    {
        void** vt = *(void***)dev;
        for (int i = 0; i < (int)(sizeof(g_managed_hooks) / sizeof(g_managed_hooks[0])); i++)
        {
            if (*g_managed_hooks[i].real == nullptr) continue;
            if (vt[g_managed_hooks[i].slot] != g_managed_hooks[i].wrap) continue;
            DWORD oldp;
            if (VirtualProtect(&vt[g_managed_hooks[i].slot], sizeof(void*),
                    PAGE_EXECUTE_READWRITE, &oldp))
            {
                vt[g_managed_hooks[i].slot] = *g_managed_hooks[i].real;
                VirtualProtect(&vt[g_managed_hooks[i].slot], sizeof(void*), oldp, &oldp);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}
