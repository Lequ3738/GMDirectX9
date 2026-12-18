#include "d3d9_recovery.h"
#include "main.h"
#include "state_shadow.h"
#include "surface_depth.h"
#include <stdint.h>
#include <string.h>

static D3DPRESENT_PARAMETERS
    g_pp9; // 设备创建时的 pp9 副本(与 CreateDevice 完全一致 → 重建复用同一配置)
static HRESULT(WINAPI* real_reset)(
    IDirect3DDevice9*, D3DPRESENT_PARAMETERS*) = nullptr; // 原始 D3D9 Reset(vt[16], 覆盖前保存;
                                                          // 仅作卸载还原用, 永不调用 —— 见 ResetDevice)
static UINT g_adapter = 0;
static D3DDEVTYPE g_devtype = D3DDEVTYPE_HAL;
static HWND g_focuswin = nullptr;
static DWORD g_bf = 0;
static ULONGLONG g_last_fail = 0; // 上次重建失败时刻: 失败冷却锚点(UAC 安全桌面期创建必败, 节流)
static ULONGLONG g_last_ok = 0;   // 上次重建成功时刻: 成功粘滞窗口锚点
static const ULONGLONG RECREATE_COOLDOWN_MS = 2000;
// 注: 不保存旧 IDirect3D9 复用 —— 适配器状态也可能损坏, 重建时连同 D3D 对象一起新建。

#ifdef GMDX9_RECOVERY_TEST
// ---- 测试构建: 桩存储替代 runner 全局(测试进程内 0x58d388 无映射) ----
static IDirect3DDevice9* t_pub_dev = nullptr;
static IDirect3D9* t_pub_d3d9 = nullptr;
static IDirect3DDevice9* recovery_get_runner_device(void) { return t_pub_dev; }
static IDirect3D9* recovery_get_runner_d3d9(void) { return t_pub_d3d9; }
static void recovery_publish_runner_device(IDirect3DDevice9* dev, IDirect3D9* d3d9)
{
    t_pub_dev = dev;
    t_pub_d3d9 = d3d9;
}
#else
// ---- 生产构建: 直接读写 runner 全局 ----
// GM8.0 runner 的接口对象是 0x58d384 (IDA 符号 Direct3D8_device, CreateDevice 前
// mov eax,[0x58d384] 取接口); 0x58d388 是设备指针, 0x58d38C/0x58d390 是 width/height。
static const uintptr_t kRunnerDeviceAddr = 0x58d388;
static const uintptr_t kRunnerD3d9Addr = 0x58d384;

static IDirect3DDevice9* recovery_get_runner_device(void)
{
    return *(IDirect3DDevice9**)kRunnerDeviceAddr;
}
static IDirect3D9* recovery_get_runner_d3d9(void)
{
    return *(IDirect3D9**)kRunnerD3d9Addr;
}
static void recovery_publish_runner_device(IDirect3DDevice9* dev, IDirect3D9* d3d9)
{
    // runner + GMGraphic 都从 0x58d388 取设备; 接口对象全局(0x58d384)一并更新
    *(IDirect3DDevice9**)kRunnerDeviceAddr = dev;
    *(IDirect3D9**)kRunnerD3d9Addr = d3d9;
}
#endif

HRESULT gmdx9_create_device(IDirect3D9* d3d9, UINT adapter, D3DDEVTYPE devtype,
    HWND focuswin, DWORD behaviorflags, D3DPRESENT_PARAMETERS* pp,
    IDirect3DDevice9** out_dev)
{
    if (!d3d9 || !pp || !out_dev)
        return D3DERR_INVALIDCALL;
    *out_dev = nullptr;
    IDirect3D9Ex* ex = nullptr;
    if (SUCCEEDED(d3d9->QueryInterface(__uuidof(IDirect3D9Ex), (void**)&ex)) && ex)
    {
        IDirect3DDevice9Ex* dev_ex = nullptr;
        HRESULT hr = ex->CreateDeviceEx(adapter, devtype, focuswin, behaviorflags,
            pp, nullptr, &dev_ex);
        ex->Release();
        if (SUCCEEDED(hr) && dev_ex)
        {
            *out_dev = (IDirect3DDevice9*)dev_ex;
            return hr;
        }
        return hr;
    }
    return d3d9->CreateDevice(adapter, devtype, focuswin, behaviorflags, pp, out_dev);
}

void gmdx9_recovery_on_device_created(IDirect3DDevice9* dev,
    const D3DPRESENT_PARAMETERS* pp9,
    UINT adapter, D3DDEVTYPE devtype, HWND focuswin, DWORD behaviorflags)
{
    g_pp9 = *pp9;
    g_adapter = adapter;
    g_devtype = devtype;
    g_focuswin = focuswin;
    g_bf = behaviorflags;
    __try
    {
        void** vt = *(void***)dev;
        DWORD oldp;
        if (!real_reset)
        {
            // 必须在覆盖前从 vt[16] 取真 Reset: D3D8 布局的 vt[14] 是 GetSwapChain,
            // 取错槽会让 Reset 钩子从未生效(一切失败都落到整设备重建)。
            real_reset = (HRESULT(WINAPI*)(IDirect3DDevice9*,
                D3DPRESENT_PARAMETERS*))vt[16];
            if (VirtualProtect(&vt[16], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldp))
            {
                vt[16] = (void*)&ResetDevice; // runner 的 Reset 调用点已补丁改指 [eax+40h]
                VirtualProtect(&vt[16], sizeof(void*), oldp, &oldp);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static HRESULT gmdx9_recreate_device(void); // 定义在文件后部; ResetDevice 兜底调用

// ============ ResetDevice: 健康设备 no-op, 设备不可用时整设备重建 ============
// 不调用真 Reset: 纯 D3D8 用法下 d3d9 内部状态块未初始化, 真 Reset 会进断言路径
// 并硬崩溃(调用侧不可修)。D3D9Ex 设备在焦点/显示模式切换时不丢设备, 健康路径
// 直接返回 D3D_OK; 只有 GPU 挂起/驱动停止时 TCL 非 OK, 走整设备重建。

HRESULT WINAPI ResetDevice(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pParams)
{
    (void)pParams; // runner 的 pp 是 D3D8 布局(缺 MultiSampleQuality, 字段错位)不可直读;
                   // GM8 不做中途改分辨率, 重建统一用创建时的 g_pp9。
    if (!real_reset)
        return S_OK; // 钩子未安装: 维持 no-op
    if (!IsWindow(g_pp9.hDeviceWindow))
        return D3DERR_DEVICELOST; // 创建时窗口已失效 → 无法安全重建, 等下帧

    ULONGLONG now = GetTickCount64();

    // 成功粘滞: runner 的 display_set_size 流程会背靠背调 Reset 两次(相隔 <2s)。
    // 第一次重建成功后, 第二次若因冷却回报 DEVICELOST, runner 会判定模式切换失败
    // 并持续重试。设备刚重建成功时 Reset 语义已满足 → 直接 D3D_OK。
    if (g_last_ok && now - g_last_ok < RECREATE_COOLDOWN_MS)
    {
        return D3D_OK;
    }

    // 健康快速路径: TCL==OK 说明设备当前可用, 无需重建(整设备重建会连带全部表面
    // 消亡)。非 OK 说明 GPU 挂起/驱动停止, 走整设备重建。
    if (dev && dev != (IDirect3DDevice9*)-1)
    {
        __try
        {
            if (dev->TestCooperativeLevel() == D3D_OK)
            {
                return D3D_OK;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    HRESULT hr = gmdx9_recreate_device();
    return SUCCEEDED(hr) ? D3D_OK : D3DERR_DEVICELOST;
}

void gm80_restore_reset_hook(void)
{
    __try
    {
        IDirect3DDevice9* dev = recovery_get_runner_device();
        if (!dev || !real_reset) return;
        void** vt = *(void***)dev;
        if (!vt) return;
        DWORD oldp;
        if (vt[16] != (void*)&ResetDevice) return; // 钩子已被别处改过 → 不碰
        if (VirtualProtect(&vt[16], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldp))
        {
            vt[16] = (void*)real_reset;
            VirtualProtect(&vt[16], sizeof(void*), oldp, &oldp);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        // 设备已释放/不可读 → 忽略(进程/游戏正在结束)
    }
}

// ============ 设备重建 ============
static void gmdx9_install_device_hooks(IDirect3DDevice9* dev)
{
    __try
    {
        void** vt = *(void***)dev;
        DWORD oldp;
        if (real_reset)
        {
            if (VirtualProtect(&vt[16], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldp))
            {
                vt[16] = (void*)&ResetDevice; // runner 调用点已改指 [eax+40h]
                VirtualProtect(&vt[16], sizeof(void*), oldp, &oldp);
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    // 重建设备同样要装白像素/状态/flush 钩子组与 MANAGED 兼容钩子。
    gmdx9_install_render_hooks(dev);
}

// 设备重建: CreateDevice 在短期工作线程执行, 主线程阻塞等结果; 发布/钩子/放旧等
// 状态变更仍留在主线程(不与 GMGraphic 的主线程假设竞争)。进程内 d3d9 全局状态
// 可能被毒化, 兜底把 d3d9.dll 复制成别名再 LoadLibrary —— 独立模块 = 独立全局状态。

typedef HRESULT(WINAPI* Direct3DCreate9Ex_t)(UINT, IDirect3D9Ex**);

static IDirect3D9* rec_create_d3d9_ex(Direct3DCreate9Ex_t create_ex)
{
    if (!create_ex)
        return nullptr;
    IDirect3D9Ex* ex = nullptr;
    if (FAILED(create_ex(D3D_SDK_VERSION, &ex)) || !ex)
        return nullptr;
    return (IDirect3D9*)ex;
}

// d3d9 别名副本加载(惰性, 一次): 独立全局状态绕开被毒化的原 d3d9 实例
static HMODULE g_d3d9_fallback = nullptr;
static Direct3DCreate9Ex_t g_d3d9_fallback_create = nullptr;

static bool rec_ensure_d3d9_fallback(void)
{
    if (g_d3d9_fallback_create)
        return true;
    __try
    {
        char exe[MAX_PATH];
        if (!GetModuleFileNameA(nullptr, exe, MAX_PATH))
            return false;
        char* end = exe + strlen(exe);
        while (end > exe && end[-1] != '\\' && end[-1] != '/')
            --end;
        *end = 0;
        char dst[MAX_PATH];
        snprintf(dst, sizeof(dst), "%sd3d9_gmdx9_fallback.dll", exe);
        char src[MAX_PATH];
        UINT n = GetSystemDirectoryA(src, MAX_PATH);
        if (!n || n + 16 >= MAX_PATH)
            return false;
        strcat_s(src, "\\d3d9.dll");
        if (!CopyFileA(src, dst, FALSE) && GetLastError() != ERROR_FILE_EXISTS &&
            GetLastError() != ERROR_ALREADY_EXISTS)
            return false;
        HMODULE mod = LoadLibraryA(dst);
        if (!mod)
            return false;
        g_d3d9_fallback = mod;
        g_d3d9_fallback_create =
            (Direct3DCreate9Ex_t)GetProcAddress(mod, "Direct3DCreate9Ex");
        return g_d3d9_fallback_create != nullptr;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

struct RecreateJob
{
    HRESULT hr;
    IDirect3D9* d3d9;
    IDirect3DDevice9* dev;
};

static DWORD WINAPI recreate_worker(LPVOID param)
{
    RecreateJob* job = (RecreateJob*)param;
    job->hr = E_FAIL;
    job->d3d9 = nullptr;
    job->dev = nullptr;
    __try
    {
        HMODULE d3d9dll = GetModuleHandleA("d3d9.dll");
        Direct3DCreate9Ex_t create_ex =
            (Direct3DCreate9Ex_t)GetProcAddress(d3d9dll, "Direct3DCreate9Ex");
        IDirect3D9* nd3d9 = rec_create_d3d9_ex(create_ex);
        if (!nd3d9)
            return 0;
        IDirect3DDevice9* nd = nullptr;
        job->hr = gmdx9_create_device(nd3d9, g_adapter, g_devtype, g_focuswin,
            g_bf, &g_pp9, &nd);
        if (SUCCEEDED(job->hr))
        {
            job->d3d9 = nd3d9;
            job->dev = nd;
            return 0;
        }
        nd3d9->Release();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        // 原实例中毒: Direct3DCreate9Ex/CreateDeviceEx 崩溃 → 落到别名副本兜底
        job->hr = E_FAIL;
        job->d3d9 = nullptr;
        job->dev = nullptr;
    }
    // 别名副本兜底: 独立全局状态, 不受原实例毒化影响
    if (rec_ensure_d3d9_fallback())
    {
        __try
        {
            IDirect3D9* nd3d9 = rec_create_d3d9_ex(g_d3d9_fallback_create);
            if (nd3d9)
            {
                IDirect3DDevice9* nd = nullptr;
                job->hr = gmdx9_create_device(nd3d9, g_adapter, g_devtype, g_focuswin,
                    g_bf, &g_pp9, &nd);
                if (SUCCEEDED(job->hr))
                {
                    job->d3d9 = nd3d9;
                    job->dev = nd;
                }
                else
                {
                    nd3d9->Release();
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            job->hr = E_FAIL;
            job->d3d9 = nullptr;
            job->dev = nullptr;
        }
    }
    return 0;
}

static HRESULT gmdx9_recreate_device(void)
{
    ULONGLONG now = GetTickCount64();
    if (g_last_fail && now - g_last_fail < RECREATE_COOLDOWN_MS)
        return E_FAIL; // 失败冷却: 只节流失败重试, 成功走粘滞不经此路
    __try
    {
        // 先建新后放旧: 旧设备先 Release 再创建的话, 一旦创建失败 runner 全局
        // (0x58d388)就悬空, 后续每帧 TCL/Reset 打在野指针上返回垃圾值 → 连发 AV
        // 的重试风暴。D3D9 窗口模式允许同适配器多设备短暂并存。
        gmdx9_fire_reset_pre(); // 幂等: 注册方释放 DEFAULT 资源、丢弃依赖它们的挂起状态
        IDirect3DDevice9* old = recovery_get_runner_device();
        IDirect3D9* old_d3d9 = recovery_get_runner_d3d9();

        // 创建本体在工作线程执行(见上); 失败时自动走别名副本兜底。
        RecreateJob job;
        HANDLE th = CreateThread(nullptr, 0, recreate_worker, &job, 0, nullptr);
        if (!th)
        {
            g_last_fail = now;
            return E_FAIL;
        }
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
        if (FAILED(job.hr) || !job.dev || !job.d3d9)
        {
            g_last_fail = now;
            return job.hr; // 旧设备原样保留: runner 持有有效指针, 拿到失败码继续轮询
        }
        recovery_publish_runner_device(job.dev, job.d3d9);
        gmdx9_install_device_hooks(job.dev);
        gmdx9_surface_depth_on_device_created(job.dev, job.d3d9, g_adapter);
        // post 回调与成功锚点先于旧对象释放: 旧对象可能来自已中毒的 d3d9 模块,
        // Release 自身可能 AV; 异常穿透外层 __except 会跳过 fire_reset_post,
        // 让注册方(GMGraphic)攥着已死资源运行。关键状态全部落定后再释放。
        // 旧设备上的一切资源随旧设备消亡, 由 post(recreated=true) 通知注册方重建。
        gmdx9_fire_reset_post(true);
        g_last_ok = now;
        g_last_fail = 0;
        if (old && old != (IDirect3DDevice9*)-1 && old != job.dev)
        {
            __try { old->Release(); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        if (old_d3d9 && old_d3d9 != job.d3d9)
        {
            __try { old_d3d9->Release(); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        return S_OK;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_last_fail = GetTickCount64();
        return E_FAIL;
    }
}

#ifdef GMDX9_RECOVERY_TEST
// ---- 测试专用注入点实现 ----
void gmdx9_test_clear_state(void)
{
    real_reset = nullptr;
    memset(&g_pp9, 0, sizeof(g_pp9));
    g_adapter = 0;
    g_devtype = D3DDEVTYPE_HAL;
    g_focuswin = nullptr;
    g_bf = 0;
    g_last_fail = 0;
    g_last_ok = 0;
    t_pub_dev = nullptr;
    t_pub_d3d9 = nullptr;
}

void gmdx9_test_null_real_reset(void)
{
    real_reset = nullptr;
}

void gmdx9_test_publish(IDirect3DDevice9* dev, IDirect3D9* d3d9)
{
    recovery_publish_runner_device(dev, d3d9);
}

IDirect3DDevice9* gmdx9_test_published_dev(void)
{
    return t_pub_dev;
}

HRESULT gmdx9_test_force_recreate(void)
{
    return gmdx9_recreate_device();
}
#endif
