#pragma once
#include "main.h"

// 表面深度缓冲：优先硬件深度纹理（INTZ/DF24/DF16，可直接采样），
// 其次可锁深度面（D32F/D16_LOCKABLE，CPU 读回），最后 D24S8 只做深度测试。
// 深度资源与 runner 表面表、设备生命周期归本模块；GML 导出和 shader 采样纹理归 GMGraphic。

enum gmdx9_depth_kind
{
    GMDX9_DEPTH_NONE = 0,
    GMDX9_DEPTH_TEXTURE = 1,   // 硬件深度纹理，可直接绑采样器
    GMDX9_DEPTH_LOCKABLE = 2,  // 可锁深度面，CPU 读回
    GMDX9_DEPTH_ONLY = 3,      // 仅深度测试，不可读回
};

struct gmdx9_surface_depth_info
{
    UINT width;
    UINT height;
    DWORD format;
    DWORD kind;
    BOOL readable;
    BOOL sampleable;
};

struct gmdx9_surface_depth_api_v1
{
    DWORD size;
    DWORD version;
    bool (__cdecl* enable)(int surface_id);
    bool (__cdecl* disable)(int surface_id);
    bool (__cdecl* get_enabled)(int surface_id);
    bool (__cdecl* query)(int surface_id, gmdx9_surface_depth_info* out);
    bool (__cdecl* clear)(float z);
    bool (__cdecl* read)(int surface_id, void* dst, UINT dst_pitch, const RECT* rect);
    void* (__cdecl* get_texture)(int surface_id);
    DWORD (__cdecl* generation)();
};

extern "C" __declspec(dllexport) const gmdx9_surface_depth_api_v1* __cdecl gmdx9_surface_depth_api();

// 设备创建或整设备重建成功后调用；重建时释放旧设备上的深度资源。
void gmdx9_surface_depth_on_device_created(IDirect3DDevice9* dev, IDirect3D9* d3d9, UINT adapter);
void gmdx9_surface_depth_on_render_target(IDirect3DDevice9* dev, IDirect3DSurface9* surface);
void gmdx9_surface_depth_on_depth_set(IDirect3DDevice9* dev, IDirect3DSurface9* surface, HRESULT hr);
void gmdx9_surface_depth_adjust_clear(IDirect3DDevice9* dev, DWORD* flags, float* z);
void gmdx9_surface_depth_on_surface_free(int surface_id);
void gmdx9_surface_depth_install_runner_hooks();

#ifdef GMDX9_RECOVERY_TEST
bool gmdx9_surface_depth_test_enable(int surface_id, IDirect3DSurface9* rt, UINT width, UINT height);
void gmdx9_surface_depth_test_force_lockable(bool force);
void gmdx9_surface_depth_test_shutdown();
#endif
