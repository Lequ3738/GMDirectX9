// tests/recovery_test.cpp —— 设备丢失恢复核心独立测试(无 GameMaker、不打任何补丁)
//
// 层1 假设备决策表: 手搓 vtable 冒充 IDirect3DDevice9, 脚本化 TestCooperativeLevel/
//     Release 行为, 断言 ResetDevice 的重建语义(成功粘滞 / 健康快速路径 / 失败冷却 /
//     先建新后放旧 / 卸载恢复)。
// 层2 真 D3D9Ex 集成: 真窗口+真设备走生产安装路径(gmdx9_recovery_on_device_created),
//     验证经钩子的 Reset 语义、强制重建出新设备可渲染、切显示模式不丢设备。
//
// 运行输出 PASS/FAIL 清单, 进程退出码 = 失败数。

#ifndef GMDX9_RECOVERY_TEST // 工程里已定义, 防宏重定义警告
#define GMDX9_RECOVERY_TEST
#endif
#include "../source/d3d9_recovery.h"
#include "../source/managed_compat.h"
#include "../source/surface_depth.h"
#include "d3dx9.h"
#include <stdio.h>
#include <string.h>

// patch_support.cpp 的 reset 回调注册口(extern "C" dllexport; 测试直接链接声明)
extern "C" int __cdecl gmdx9_register_reset_callback(void (*pre)(void), void (*post)(bool));

// inject.cpp 的设备 vtable 钩子组安装在测试构建里为桩(recreate 路径引用; 假设备
// 不走真实 vtable 钩子组, 真 D3D9Ex 部分也不依赖设备钩子 —— 只验恢复核心语义)。
bool gmdx9_install_render_hooks(IDirect3DDevice9*) { return true; }

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, name)                                                    \
    do                                                                       \
    {                                                                        \
        if (cond)                                                            \
        {                                                                    \
            printf("  [PASS] %s\n", name);                                   \
            ++g_pass;                                                        \
        }                                                                    \
        else                                                                 \
        {                                                                    \
            printf("  [FAIL] %s  (%s:%d)\n", name, __FILE__, __LINE__);      \
            ++g_fail;                                                        \
        }                                                                    \
    } while (0)

// ---------------- 假设备: 手搓 vtable(仅实现被调用的槽位) ----------------
// 槽位布局按 D3D9 官方: [2]=Release, [3]=TestCooperativeLevel, [16]=Reset
static void* g_fake_vtbl[18];
static void* g_fake_obj[1] = {(void*)g_fake_vtbl};
static IDirect3DDevice9* FakeDev(void) { return (IDirect3DDevice9*)g_fake_obj; }

static int g_tcl_calls = 0, g_rst_calls = 0, g_rel_calls = 0;
static HRESULT g_tcl_val = S_OK, g_rst_val = S_OK;

// 注意: 经 vtable 调用的 COM 方法会压入 this(x86 stdcall 由被调方清栈),
// 桩必须声明匹配的 this 形参, 否则每调用一次 ESP 漂移 4 字节 → 栈失衡崩溃。
static HRESULT __stdcall fake_tcl(IDirect3DDevice9*) { ++g_tcl_calls; return g_tcl_val; }
static ULONG __stdcall fake_release(IDirect3DDevice9*) { ++g_rel_calls; return 1; }
static HRESULT WINAPI fake_reset(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*)
{
    ++g_rst_calls;
    return g_rst_val; // 重建语义下真 Reset 永不被调, 此计数恒应为 0
}

static void reset_counters(void)
{
    g_tcl_calls = g_rst_calls = g_rel_calls = 0;
    g_tcl_val = S_OK;
    g_rst_val = S_OK;
}

static void arm_fake(void) // 装好假设备三件套
{
    for (auto& s : g_fake_vtbl) s = nullptr;
    g_fake_vtbl[2] = (void*)&fake_release;
    g_fake_vtbl[3] = (void*)&fake_tcl;
    g_fake_vtbl[16] = (void*)&fake_reset;
}

static HWND MakeWindow(const char* name)
{
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.lpszClassName = name;
    RegisterClassA(&wc);
    return CreateWindowExA(0, name, "recovery_test", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 320, 240, nullptr, nullptr,
        GetModuleHandleA(nullptr), nullptr);
}

// 生产安装路径的便捷封装(假设备版): 参数齐全, 供 recreate 使用
static void install_via_production(HWND wnd, UINT adapter)
{
    arm_fake();
    g_tcl_val = S_OK;
    D3DPRESENT_PARAMETERS pp = {};
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;
    pp.Windowed = TRUE;
    pp.hDeviceWindow = wnd;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    gmdx9_recovery_on_device_created(FakeDev(), &pp, adapter, D3DDEVTYPE_HAL, wnd, 0x42);
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0); // 不缓冲: 崩溃也能看到已打印进度
    printf("=== GMDirectX9 设备丢失恢复核心 测试 ===\n");
    HWND wnd = MakeWindow("gm82rec_main");

    // ---------- 层 1: 决策表 ----------
    printf("-- 层1 ResetDevice 决策表 --\n");

    // T1 TCL 值不再门控: LOST 态同样走重建并成功(二次修正的语义)
    gmdx9_test_clear_state();
    reset_counters();
    install_via_production(wnd, 0);
    gmdx9_test_publish(FakeDev(), nullptr); // 模拟 runner 全局持有旧设备
    g_tcl_val = D3DERR_DEVICELOST;
    HRESULT hr = ResetDevice(FakeDev(), nullptr);
    CHECK(hr == D3D_OK, "T1 LOST 态同样重建成功(TCL 不门控)");
    CHECK(g_rel_calls == 1, "T1b 旧设备已释放");
    IDirect3DDevice9* pub0 = gmdx9_test_published_dev();
    CHECK(pub0 != nullptr && pub0 != FakeDev(), "T1c 已发布新建设备");
    if (pub0) pub0->Release();

    // T2 NOTRESET(设备丢失后桌面恢复的典型态): 走整设备重建
    gmdx9_test_clear_state();          // 清冷却时间戳
    reset_counters();                  // 清 T1 的释放计数
    install_via_production(wnd, 0);    // 重装钩子(clear_state 清了 real_reset)
    gmdx9_test_publish(FakeDev(), nullptr); // 模拟 runner 全局持有旧设备
    g_tcl_val = D3DERR_DEVICENOTRESET;
    hr = ResetDevice(FakeDev(), nullptr);
    CHECK(hr == D3D_OK, "T2 NOTRESET→重建成功返回 D3D_OK");
    CHECK(g_rel_calls == 1, "T2b 旧设备已释放(建新之后)");
    IDirect3DDevice9* pub = gmdx9_test_published_dev();
    CHECK(pub != nullptr && pub != FakeDev(), "T2c 已发布新建设备(D3D9Ex)");
    if (pub)
    {
        void** pvt = *(void***)pub;
        CHECK(pvt[16] == (void*)&ResetDevice, "T2d 新设备已重装 Reset 钩子");
    }

    // T3 真 Reset 永不被调(重建语义核心断言)
    CHECK(g_rst_calls == 0, "T3 全程真 Reset 零调用");

    // T4 健康设备快速路径: TCL==S_OK 时 Reset 语义已满足, 直接 D3D_OK 不重建
    // (整设备重建会连带全部表面消亡; 背靠背第二次 Reset 打成 DEVICELOST
    // 会让 runner 放弃渲染 —— 成功粘滞 T4x 单独覆盖, 此处验 TCL 分支)
    gmdx9_test_clear_state();
    reset_counters();
    install_via_production(wnd, 0);
    gmdx9_test_publish(pub, nullptr); // runner 全局指向 T2 的新设备(真设备, 健康)
    hr = ResetDevice(pub, nullptr);
    CHECK(hr == D3D_OK, "T4 健康设备(TCL S_OK)快速路径返回 D3D_OK");
    CHECK(gmdx9_test_published_dev() == pub, "T4b 未重建: 发布设备不变");
    CHECK(g_rel_calls == 0, "T4c 未释放任何设备");

    // T4x 成功粘滞: 重建成功后冷却窗内的第二次 Reset 直接 D3D_OK(不重复重建)
    // —— display_set_size 流程背靠背两次 Reset, 第二次绝不能被打成 DEVICELOST
    gmdx9_test_clear_state();
    reset_counters();
    install_via_production(wnd, 0);
    gmdx9_test_publish(FakeDev(), nullptr);
    g_tcl_val = D3DERR_DEVICENOTRESET; // 假设备 TCL 恒非 OK → 强制走重建分支
    hr = ResetDevice(FakeDev(), nullptr);
    CHECK(hr == D3D_OK, "T4x-a 首次 Reset 重建成功");
    int rel_after_first = g_rel_calls;
    hr = ResetDevice(FakeDev(), nullptr); // 立刻第二次(粘滞窗内)
    CHECK(hr == D3D_OK, "T4x-b 冷却窗内第二次 Reset 返回 D3D_OK(成功粘滞)");
    CHECK(g_rel_calls == rel_after_first, "T4x-c 未再次重建(零额外释放)");
    IDirect3DDevice9* pubS = gmdx9_test_published_dev();
    if (pubS) pubS->Release();

    // T5 钩子未安装: no-op 不崩
    gmdx9_test_clear_state();
    gmdx9_test_null_real_reset();
    reset_counters();
    g_tcl_val = D3DERR_DEVICENOTRESET;
    hr = ResetDevice(FakeDev(), nullptr);
    CHECK(hr == S_OK && g_rel_calls == 0, "T5 未安装钩子时安全 no-op");

    // T6 创建窗口已失效: 保护性拒绝
    gmdx9_test_clear_state();
    reset_counters();
    install_via_production(nullptr, 0); // hDeviceWindow=null → IsWindow 失败
    g_tcl_val = S_OK;
    hr = ResetDevice(FakeDev(), nullptr);
    CHECK(hr == D3DERR_DEVICELOST && g_rel_calls == 0, "T6 无效窗口保护性拒绝");

    // T7 重建失败(无效适配器): 旧设备必须原样保留(先建新后放旧的核心保证)
    gmdx9_test_clear_state();
    reset_counters();
    install_via_production(wnd, 0xF0F0); // 无效适配器 → CreateDevice 必失败
    gmdx9_test_publish(FakeDev(), nullptr);
    g_tcl_val = D3DERR_DEVICENOTRESET;
    hr = ResetDevice(FakeDev(), nullptr);
    CHECK(hr == D3DERR_DEVICELOST, "T7a 重建失败按丢失上报");
    CHECK(g_rel_calls == 0, "T7b 失败时旧设备零释放(runner 指针不悬空)");

    // T7x 失败冷却: 重建失败后 2s 内经 ResetDevice 重试仍被拦(节流 UAC 期反复创建)
    hr = ResetDevice(FakeDev(), nullptr);
    CHECK(hr == D3DERR_DEVICELOST, "T7x 失败冷却期内重试仍按丢失上报");
    CHECK(g_rel_calls == 0, "T7y 冷却重试不碰旧设备");

    // T8 重建冷却: 直呼重建入口同样被拦
    hr = gmdx9_test_force_recreate();
    CHECK(hr == E_FAIL, "T8 重建冷却期内拒绝重复重建");

    // T9 卸载恢复: vt[16] 还原为 real_reset, 且幂等
    gmdx9_test_clear_state();
    reset_counters();
    install_via_production(wnd, 0);
    gmdx9_test_publish(FakeDev(), nullptr);
    {
        void** pvt = *(void***)FakeDev();
        gm80_restore_reset_hook();
        CHECK(pvt[16] != (void*)&ResetDevice, "T9a 卸载后 vt[16] 不再指向包装");
        gm80_restore_reset_hook(); // 幂等, 不崩
        CHECK(true, "T9b 幂等调用安全");
    }

    // ---------- 层 1b: 设备 Reset 前后回调时序 ----------
    printf("-- 层1b Reset 前后回调 --\n");
    {
        // 具名函数保证重复注册传的是同一对指针(lambda 每个都是新函数, 测不了去重)
        static int pre_calls = 0, post_calls = 0;
        static int post_true_calls = 0;
        struct Cbs
        {
            static void pre(void) { ++pre_calls; }
            static void post(bool recreated) { ++post_calls; if (recreated) ++post_true_calls; }
            static void pre_dup(void) { ++pre_calls; }             // 不同指针(去重测试的第二对)
            static void post_dup(bool) { ++post_calls; }
        };
        reset_counters();
        gmdx9_test_clear_state();
        install_via_production(wnd, 0);
        int rc0 = gmdx9_register_reset_callback(&Cbs::pre, &Cbs::post);
        CHECK(rc0 == 0, "T10a reset 回调注册成功");

        // T10 重建成功: pre 先于 post, post 携带 recreated=true(整设备重建语义)
        pre_calls = post_calls = post_true_calls = 0;
        g_tcl_val = D3DERR_DEVICENOTRESET;
        hr = ResetDevice(FakeDev(), nullptr);
        CHECK(hr == D3D_OK && pre_calls == 1 && post_calls == 1, "T10b 重建成功: pre/post 各一次");
        CHECK(post_true_calls == 1, "T10c 重建的 post 收到 recreated=true");
        IDirect3DDevice9* pub3 = gmdx9_test_published_dev();
        if (pub3) pub3->Release();

        // T11 重建失败: pre 触发但不 post(资源保持已释放态等重试)
        gmdx9_test_clear_state();
        reset_counters();
        install_via_production(wnd, 0xF0F0);
        gmdx9_test_publish(FakeDev(), nullptr);
        g_tcl_val = D3DERR_DEVICENOTRESET;
        hr = ResetDevice(FakeDev(), nullptr);
        CHECK(hr == D3DERR_DEVICELOST && pre_calls == 2 && post_calls == 1,
            "T11 失败重建: 只 pre 不 post");

        // T12 LOST 态不再早退: pre/post 照常触发(与 T1 同语义)
        gmdx9_test_clear_state(); // 清冷却时间戳 + 换回有效适配器
        install_via_production(wnd, 0);
        gmdx9_test_publish(FakeDev(), nullptr);
        g_tcl_val = D3DERR_DEVICELOST;
        hr = ResetDevice(FakeDev(), nullptr);
        CHECK(hr == D3D_OK && pre_calls == 3 && post_calls == 2,
            "T12 LOST 态照常重建: pre/post 各加一");
        IDirect3DDevice9* pub5 = gmdx9_test_published_dev();
        if (pub5) pub5->Release();

        // T13 重复注册去重: 同一对回调二次注册不产生双触发
        rc0 = gmdx9_register_reset_callback(&Cbs::pre, &Cbs::post);
        CHECK(rc0 == 0, "T13a 同一对回调二次注册返回 0");
        gmdx9_test_clear_state();
        reset_counters();
        install_via_production(wnd, 0);
        gmdx9_test_publish(FakeDev(), nullptr);
        g_tcl_val = D3DERR_DEVICENOTRESET;
        hr = ResetDevice(FakeDev(), nullptr);
        CHECK(hr == D3D_OK && pre_calls == 4 && post_calls == 3, "T13b 去重后仍单次触发");
        IDirect3DDevice9* pub4 = gmdx9_test_published_dev();
        if (pub4) pub4->Release();
    }
    // ---------- 层 2: 真 D3D9Ex 集成 ----------
    printf("-- 层2 真 D3D9Ex 集成 --\n");
    gmdx9_test_clear_state();
    IDirect3D9Ex* d3d_ex = nullptr;
    HRESULT cr0 = Direct3DCreate9Ex(D3D_SDK_VERSION, &d3d_ex);
    CHECK(SUCCEEDED(cr0) && d3d_ex != nullptr, "R0 Direct3DCreate9Ex 可用");
    IDirect3D9* d3d = (IDirect3D9*)d3d_ex;
    if (d3d)
    {
        D3DPRESENT_PARAMETERS pp = {};
        pp.BackBufferWidth = 640;
        pp.BackBufferHeight = 480;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.SwapEffect = D3DSWAPEFFECT_COPY;
        pp.Windowed = TRUE;
        pp.hDeviceWindow = wnd;
        pp.EnableAutoDepthStencil = TRUE;
        pp.AutoDepthStencilFormat = D3DFMT_D24S8;
        pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        IDirect3DDevice9* dev = nullptr;
        HRESULT cr = gmdx9_create_device(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd,
            D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, &dev);
        CHECK(cr == D3D_OK && dev, "R1 D3D9Ex 设备创建");
        if (dev)
        {
            {
                IDirect3DDevice9Ex* dev_ex = nullptr;
                HRESULT q = dev->QueryInterface(__uuidof(IDirect3DDevice9Ex), (void**)&dev_ex);
                CHECK(SUCCEEDED(q) && dev_ex != nullptr, "R1b 设备是 IDirect3DDevice9Ex");
                if (dev_ex) dev_ex->Release();
            }
            void** vt = *(void***)dev;
            void* orig16 = vt[16];
            void* slot14 = vt[14]; // D3D9 = GetSwapChain(旧 bug 误存的对象)
            gmdx9_recovery_on_device_created(dev, &pp,
                D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd,
                D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE);
            CHECK(vt[16] == (void*)&ResetDevice, "R2 钩子已安装到 vt[16]");
            CHECK(slot14 != orig16, "R3 vt[14]≠vt[16](旧 bug 取错对象的反证)");

            typedef HRESULT(WINAPI* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF204080, 1.0f, 0);

            // R4 经钩子的 Reset(健康真设备): TCL 快速路径 D3D_OK, 不换设备
            D3DPRESENT_PARAMETERS junk = {}; // 钩子无视它, 用创建时的干净参数
            HRESULT rr = ((Reset_t)vt[16])(dev, &junk);
            CHECK(rr == D3D_OK, "R4 健康真设备经钩子 Reset 返回 D3D_OK(快速路径)");
            CHECK(gmdx9_test_published_dev() == nullptr,
                "R4b 快速路径不重建: 发布状态不变");

            // R4c 强制整设备重建(真设备环境): 发布全新健康设备
            HRESULT rf = gmdx9_test_force_recreate();
            CHECK(rf == D3D_OK, "R4c 强制整设备重建成功");
            IDirect3DDevice9* dev2 = gmdx9_test_published_dev();
            CHECK(dev2 != nullptr && dev2 != dev, "R4d 发布的是新建设备");
            if (dev2)
            {
                CHECK(dev2->TestCooperativeLevel() == S_OK, "R4e 新设备状态健康");
                CHECK(SUCCEEDED(dev2->Present(nullptr, nullptr, nullptr, nullptr)),
                    "R5 新设备可渲染");
            }

            // R6 D3D9Ex: 同适配器再建独占全屏设备不应夺走窗口设备
            HWND wnd2 = MakeWindow("gm82rec_fs");
            D3DPRESENT_PARAMETERS pp2 = {};
            pp2.BackBufferWidth = 640;
            pp2.BackBufferHeight = 480;
            pp2.BackBufferFormat = D3DFMT_X8R8G8B8;
            pp2.SwapEffect = D3DSWAPEFFECT_FLIP;
            pp2.Windowed = FALSE;
            pp2.hDeviceWindow = wnd2;
            IDirect3DDevice9* devfs = nullptr;
            HRESULT cr2 = gmdx9_create_device(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd2,
                D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp2, &devfs);
            bool saw_lost = false;
            if (cr2 == D3D_OK && devfs && dev2)
            {
                for (int i = 0; i < 20; ++i)
                {
                    if (dev2->TestCooperativeLevel() != S_OK) { saw_lost = true; break; }
                    Sleep(50);
                }
            }
            CHECK(!dev2 || cr2 != D3D_OK || !saw_lost, "R6 Ex 设备不被第二全屏设备夺走");
            if (devfs) devfs->Release();

            // R7 卸载恢复(真设备): 发布→restore→vt[16] 还原为真 Reset
            gmdx9_test_publish(dev, d3d);
            gm80_restore_reset_hook();
            CHECK(vt[16] == orig16, "R7 卸载后 vt[16] 恢复为原始真 Reset");
            gmdx9_test_clear_state();

            // R8 GetVertexShader 引用语义(决定 inject.cpp SetVertexShader 钩子的 Release 纪律):
            // 基线 c0 = 创建引用(1) + AddRef 返回; Set 不应加引用; Get 每次调用加一引用
            // 则 c1 == c0 + 1。(调用方须按"Get 带 AddRef"成对 Release, 否则泄漏引用。)
            {
                const char* vs_hlsl =
                    "float4 main(float4 p : POSITION) : POSITION { return p; }";
                ID3DXBuffer* code = nullptr;
                HRESULT hc = D3DXCompileShader(vs_hlsl, (UINT)strlen(vs_hlsl),
                    nullptr, nullptr, "main", "vs_1_1", 0, &code, nullptr, nullptr);
                CHECK(hc == D3D_OK && code, "R8a 最小 vs_1_1 编译成功");
                if (code)
                {
                    IDirect3DVertexShader9* vs = nullptr;
                    HRESULT hv = dev->CreateVertexShader((const DWORD*)code->GetBufferPointer(), &vs);
                    code->Release();
                    CHECK(hv == D3D_OK && vs, "R8b CreateVertexShader 成功");
                    if (vs)
                    {
                        ULONG c0 = vs->AddRef(); vs->Release();   // ≈1(创建)+1
                        dev->SetVertexShader(vs);
                        ULONG cS = vs->AddRef(); vs->Release();
                        CHECK(cS == c0, "R8c SetVertexShader 不加引用");
                        IDirect3DVertexShader9* got = nullptr;
                        HRESULT hg = dev->GetVertexShader(&got);
                        ULONG c1 = vs->AddRef(); vs->Release();
                        CHECK(hg == D3D_OK && got == vs, "R8d GetVertexShader 返回绑定对象");
                        bool get_addrefs = (c1 == c0 + 1);
                        CHECK(get_addrefs, "R8e GetVertexShader 每次 Get 加一引用");
                        // 归零清理: 解绑 + 创建引用 + (若 Get 加引用)Get 引用
                        dev->SetVertexShader(nullptr);
                        vs->Release();
                        if (get_addrefs && got) got->Release();
                    }
                }
            }

            // R9 D3D9Ex: 桌面模式切换不使窗口设备丢失
            {
                HWND wndA = MakeWindow("gm82rec_r9a");
                D3DPRESENT_PARAMETERS ppA = {};
                ppA.BackBufferWidth = 640;
                ppA.BackBufferHeight = 480;
                ppA.BackBufferFormat = D3DFMT_X8R8G8B8;
                ppA.SwapEffect = D3DSWAPEFFECT_COPY;
                ppA.Windowed = TRUE;
                ppA.hDeviceWindow = wndA;
                ppA.EnableAutoDepthStencil = TRUE;
                ppA.AutoDepthStencilFormat = D3DFMT_D24S8;
                ppA.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
                IDirect3DDevice9* devA = nullptr;
                HRESULT crA = gmdx9_create_device(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wndA,
                    D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &ppA, &devA);
                CHECK(crA == D3D_OK && devA, "R9a Ex 窗口设备 A 创建");
                bool a_lost = false;
                DEVMODEA dmOrig = {};
                dmOrig.dmSize = sizeof(dmOrig);
                bool haveMode = EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dmOrig) != 0;
                if (devA && haveMode)
                {
                    DEVMODEA dmShrink = dmOrig;
                    dmShrink.dmPelsWidth = 1280;
                    dmShrink.dmPelsHeight = 720;
                    LONG ch1 = ChangeDisplaySettingsA(&dmShrink, 0);
                    for (int i = 0; i < 20 && !a_lost; ++i)
                    {
                        if (devA->TestCooperativeLevel() != S_OK) a_lost = true;
                        else Sleep(50);
                    }
                    ChangeDisplaySettingsA(&dmOrig, 0); // 立刻恢复原模式(含刷新率)
                    printf("  [INFO] R9a 切模式 ch=0x%08lX, A丢失=%d\n",
                        (unsigned long)ch1, (int)a_lost);
                }
                CHECK(devA && !a_lost && devA->TestCooperativeLevel() == S_OK,
                    "R9b Ex 设备切显示模式后仍健康");
                if (devA) devA->Release();
                DestroyWindow(wndA);
            }

            // R10 设备方法帧内重建: Ex 设备在方法帧内创建新 Ex 设备同样可行
            {
                HWND wndR = MakeWindow("gm82rec_r10");
                D3DPRESENT_PARAMETERS ppR = {};
                ppR.BackBufferWidth = 640;
                ppR.BackBufferHeight = 480;
                ppR.BackBufferFormat = D3DFMT_X8R8G8B8;
                ppR.SwapEffect = D3DSWAPEFFECT_COPY;
                ppR.Windowed = TRUE;
                ppR.hDeviceWindow = wndR;
                ppR.EnableAutoDepthStencil = TRUE;
                ppR.AutoDepthStencilFormat = D3DFMT_D24S8;
                ppR.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
                IDirect3DDevice9* devR = nullptr;
                HRESULT crR = gmdx9_create_device(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wndR,
                    D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &ppR, &devR);
                CHECK(crR == D3D_OK && devR, "R10a 设备 R 创建");
                if (devR)
                {
                    static D3DPRESENT_PARAMETERS r10pp;
                    static HWND r10wnd;
                    static HRESULT r10hr = E_FAIL;
                    r10pp = {};
                    r10pp.BackBufferWidth = 640;
                    r10pp.BackBufferHeight = 480;
                    r10pp.BackBufferFormat = D3DFMT_X8R8G8B8;
                    r10pp.SwapEffect = D3DSWAPEFFECT_COPY;
                    r10pp.Windowed = TRUE;
                    r10pp.hDeviceWindow = wndR;
                    r10pp.EnableAutoDepthStencil = TRUE;
                    r10pp.AutoDepthStencilFormat = D3DFMT_D24S8;
                    r10pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
                    r10wnd = wndR;
                    r10hr = E_FAIL;
                    struct R10Probe
                    {
                        static HRESULT WINAPI reset_probe(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*)
                        {
                            IDirect3D9Ex* f = nullptr;
                            if (SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, &f)) && f)
                            {
                                IDirect3DDevice9* nd = nullptr;
                                r10hr = gmdx9_create_device((IDirect3D9*)f, D3DADAPTER_DEFAULT,
                                    D3DDEVTYPE_HAL, r10wnd,
                                    D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                    &r10pp, &nd);
                                if (nd) nd->Release();
                                f->Release();
                            }
                            return D3DERR_DEVICELOST;
                        }
                    };
                    void** vtR = *(void***)devR;
                    void* origReset = vtR[16];
                    DWORD oldp10 = 0;
                    if (VirtualProtect(&vtR[16], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldp10))
                    {
                        vtR[16] = (void*)&R10Probe::reset_probe;
                        VirtualProtect(&vtR[16], sizeof(void*), oldp10, &oldp10);
                    }
                    typedef HRESULT(WINAPI* Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
                    ((Reset_t)vtR[16])(devR, &ppR);
                    if (VirtualProtect(&vtR[16], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldp10))
                    {
                        vtR[16] = origReset;
                        VirtualProtect(&vtR[16], sizeof(void*), oldp10, &oldp10);
                    }
                    printf("  [INFO] R10b 方法帧内 CreateDeviceEx hr=0x%08lX\n",
                        (unsigned long)r10hr);
                    CHECK(r10hr == D3D_OK, "R10b Ex 设备可在设备方法帧内重建");
                    devR->Release();
                }
                DestroyWindow(wndR);
            }

            if (devfs) devfs->Release();
            dev->Release();
        }
        d3d->Release();
    }

    // ---------- 层 3: MANAGED 兼容层 ----------
    printf("-- 层3 MANAGED 兼容层 --\n");
    {
        IDirect3D9Ex* ex3 = nullptr;
        IDirect3DDevice9* dev3 = nullptr;
        if (SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, &ex3)) && ex3)
        {
            D3DPRESENT_PARAMETERS pp3 = {};
            pp3.BackBufferWidth = 640;
            pp3.BackBufferHeight = 480;
            pp3.BackBufferFormat = D3DFMT_X8R8G8B8;
            pp3.SwapEffect = D3DSWAPEFFECT_COPY;
            pp3.Windowed = TRUE;
            pp3.hDeviceWindow = wnd;
            pp3.EnableAutoDepthStencil = TRUE;
            pp3.AutoDepthStencilFormat = D3DFMT_D24S8;
            pp3.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
            gmdx9_create_device((IDirect3D9*)ex3, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd,
                D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp3, &dev3);
        }
        CHECK(dev3 != nullptr, "M0 测试设备创建");
        if (dev3)
        {
            CHECK(gmdx9_managed_install_hooks(dev3), "M1 MANAGED 钩子安装");

            IDirect3DTexture9* tex = nullptr;
            HRESULT hr = dev3->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8,
                D3DPOOL_MANAGED, &tex, nullptr);
            D3DSURFACE_DESC td = {};
            if (SUCCEEDED(hr) && tex) tex->GetLevelDesc(0, &td);
            CHECK(SUCCEEDED(hr) && tex && td.Pool == D3DPOOL_DEFAULT &&
                (td.Usage & D3DUSAGE_DYNAMIC),
                "M2 MANAGED 纹理映射为 DEFAULT+DYNAMIC");

            DWORD pixels[8 * 8];
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x)
                    pixels[y * 8 + x] = 0xFF000000u | ((DWORD)y << 16) | ((DWORD)x << 8) | (DWORD)(x + y);
            IDirect3DSurface9* surf = nullptr;
            HRESULT hload = E_FAIL;
            bool readok = false;
            if (tex && SUCCEEDED(tex->GetSurfaceLevel(0, &surf)) && surf)
            {
                RECT r = { 0, 0, 8, 8 };
                hload = D3DXLoadSurfaceFromMemory(surf, nullptr, &r, pixels, D3DFMT_A8R8G8B8,
                    8 * 4, nullptr, &r, D3DX_FILTER_NONE, 0);
                D3DLOCKED_RECT lr = {};
                if (SUCCEEDED(hload) && SUCCEEDED(surf->LockRect(&lr, nullptr, 0)))
                {
                    readok = true;
                    for (int y = 0; y < 8 && readok; ++y)
                    {
                        const DWORD* row = (const DWORD*)((const BYTE*)lr.pBits + y * lr.Pitch);
                        for (int x = 0; x < 8; ++x)
                            if (row[x] != pixels[y * 8 + x]) { readok = false; break; }
                    }
                    surf->UnlockRect();
                }
                surf->Release();
            }
            CHECK(SUCCEEDED(hload), "M3a D3DXLoadSurfaceFromMemory 写入动态纹理表面成功");
            CHECK(readok, "M3b 动态纹理回读像素一致");
            if (tex) tex->Release();

            IDirect3DVertexBuffer9* vb = nullptr;
            hr = dev3->CreateVertexBuffer(64, 0, 0, D3DPOOL_MANAGED, &vb, nullptr);
            D3DVERTEXBUFFER_DESC vd = {};
            if (SUCCEEDED(hr) && vb) vb->GetDesc(&vd);
            bool vblock = false;
            if (vb)
            {
                void* p = nullptr;
                if (SUCCEEDED(vb->Lock(0, 64, &p, D3DLOCK_DISCARD)))
                {
                    memset(p, 0x5A, 64);
                    vblock = SUCCEEDED(vb->Unlock());
                }
            }
            CHECK(SUCCEEDED(hr) && vb && vd.Pool == D3DPOOL_DEFAULT &&
                (vd.Usage & D3DUSAGE_DYNAMIC) && vblock,
                "M4 MANAGED VB 映射为 DEFAULT+DYNAMIC 且可锁写");
            if (vb) vb->Release();

            IDirect3DIndexBuffer9* ib = nullptr;
            hr = dev3->CreateIndexBuffer(32, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr);
            D3DINDEXBUFFER_DESC idd = {};
            if (SUCCEEDED(hr) && ib) ib->GetDesc(&idd);
            bool iblock = false;
            if (ib)
            {
                void* p = nullptr;
                if (SUCCEEDED(ib->Lock(0, 32, &p, 0)))
                {
                    memset(p, 0, 32);
                    iblock = SUCCEEDED(ib->Unlock());
                }
            }
            CHECK(SUCCEEDED(hr) && ib && idd.Pool == D3DPOOL_DEFAULT &&
                (idd.Usage & D3DUSAGE_DYNAMIC) && iblock,
                "M5 MANAGED IB 映射为 DEFAULT+DYNAMIC 且可锁写");
            if (ib) ib->Release();

            UINT w = 8, h = 8, levels = 1;
            DWORD usage = 0;
            D3DFORMAT fmt = D3DFMT_A8R8G8B8;
            HRESULT hchk = D3DXCheckTextureRequirements(dev3, &w, &h, &levels, usage, &fmt,
                D3DPOOL_DEFAULT);
            IDirect3DTexture9* dtex = nullptr;
            HRESULT hcr = SUCCEEDED(hchk)
                ? D3DXCreateTexture(dev3, w, h, levels, D3DUSAGE_DYNAMIC, fmt,
                    D3DPOOL_DEFAULT, &dtex)
                : hchk;
            CHECK(SUCCEEDED(hchk) && SUCCEEDED(hcr) && dtex != nullptr,
                "M6 D3DXCheckTextureRequirements/D3DXCreateTexture 动态纹理路径可用");
            if (dtex) dtex->Release();

            IDirect3DTexture9* rt = nullptr;
            HRESULT hrt = dev3->CreateTexture(8, 8, 1, D3DUSAGE_RENDERTARGET,
                D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rt, nullptr);
            CHECK(SUCCEEDED(hrt) && rt != nullptr, "M7 RENDERTARGET 纹理原样透传");
            if (rt) rt->Release();

            gmdx9_managed_restore_hooks(dev3);
            IDirect3DTexture9* bad = nullptr;
            HRESULT hbad = dev3->CreateTexture(8, 8, 1, 0, D3DFMT_A8R8G8B8,
                D3DPOOL_MANAGED, &bad, nullptr);
            CHECK(FAILED(hbad) && bad == nullptr, "M8 恢复后 MANAGED 创建失败(钩子生效来源)");
            if (bad) bad->Release();

            dev3->Release();
        }
        if (ex3) ex3->Release();
    }

    // ---------- 层 4: 表面深度缓冲 ----------
    printf("-- 层4 表面深度缓冲 --\n");
    {
        IDirect3D9Ex* ex4 = nullptr;
        IDirect3DDevice9* dev4 = nullptr;
        if (SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, &ex4)) && ex4)
        {
            D3DPRESENT_PARAMETERS pp4 = {};
            pp4.BackBufferWidth = 64;
            pp4.BackBufferHeight = 64;
            pp4.BackBufferFormat = D3DFMT_A8R8G8B8;
            pp4.SwapEffect = D3DSWAPEFFECT_COPY;
            pp4.Windowed = TRUE;
            pp4.hDeviceWindow = wnd;
            pp4.EnableAutoDepthStencil = TRUE;
            pp4.AutoDepthStencilFormat = D3DFMT_D24S8;
            pp4.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
            gmdx9_create_device((IDirect3D9*)ex4, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd,
                D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp4, &dev4);
        }
        CHECK(dev4 != nullptr, "D0 深度测试设备创建");
        if (dev4)
        {
            const gmdx9_surface_depth_api_v1* sd = gmdx9_surface_depth_api();
            CHECK(sd && sd->size == sizeof(*sd) && sd->version == 1, "D1 深度 API 导出");

            gmdx9_surface_depth_on_device_created(dev4, (IDirect3D9*)ex4, D3DADAPTER_DEFAULT);

            IDirect3DTexture9* rtTex = nullptr;
            IDirect3DSurface9* rt = nullptr;
            HRESULT hrt = dev4->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET,
                D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rtTex, nullptr);
            if (SUCCEEDED(hrt) && rtTex) rtTex->GetSurfaceLevel(0, &rt);
            CHECK(rt != nullptr, "D2 表面 RT 创建");

            if (rt)
            {
                CHECK(gmdx9_surface_depth_test_enable(0, rt, 64, 64), "D3 表面启用深度");
                CHECK(sd->get_enabled(0), "D3b get_enabled 为真");

                gmdx9_surface_depth_info info = {};
                bool q = sd->query(0, &info);
                printf("  [INFO] D4 深度格式 kind=%lu fmt=%lu w=%u h=%u\n",
                    (unsigned long)info.kind, (unsigned long)info.format,
                    (unsigned)info.width, (unsigned)info.height);
                CHECK(q && info.width == 64 && info.height == 64, "D4 query 尺寸");
                if (info.kind == GMDX9_DEPTH_TEXTURE)
                {
                    CHECK(info.sampleable && sd->get_texture(0) != nullptr,
                        "D5 硬件深度纹理可采样");
                }
                else
                {
                    CHECK(info.kind == GMDX9_DEPTH_LOCKABLE && info.readable,
                        "D5 无硬件格式时回退可锁深度面");
                }

                dev4->SetRenderTarget(0, rt);
                gmdx9_surface_depth_on_render_target(dev4, rt);
                DWORD flags = D3DCLEAR_TARGET;
                float z = 0.0f;
                gmdx9_surface_depth_adjust_clear(dev4, &flags, &z);
                CHECK(flags == (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER) && z == 1.0f,
                    "D6 带深度表面 draw_clear 自动补清 Z 且 z=1");

                // 强制可锁路径，验证读回值
                sd->disable(0);
                gmdx9_surface_depth_test_force_lockable(true);
                CHECK(gmdx9_surface_depth_test_enable(0, rt, 64, 64), "D7 强制可锁路径启用");
                gmdx9_surface_depth_info li = {};
                sd->query(0, &li);
                CHECK(li.kind == GMDX9_DEPTH_LOCKABLE && li.readable && !li.sampleable,
                    "D7b 可锁深度面标记");
                gmdx9_surface_depth_on_render_target(dev4, rt);
                HRESULT hclr = dev4->Clear(0, nullptr, D3DCLEAR_ZBUFFER, 0, 0.25f, 0);
                float buf[64 * 64] = {};
                bool rok = SUCCEEDED(hclr) && sd->read(0, buf, 64 * 4, nullptr);
                bool allok = rok;
                for (int i = 0; i < 64 * 64 && allok; ++i)
                    if (buf[i] < 0.24f || buf[i] > 0.26f) allok = false;
                CHECK(allok, "D8 可锁深度面 LockRect 读回 0.25");
                gmdx9_surface_depth_test_force_lockable(false);

                sd->disable(0);
                CHECK(!sd->get_enabled(0), "D9 disable 后 get_enabled 为假");

                IDirect3DSurface9* bb = nullptr;
                dev4->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
                if (bb)
                {
                    dev4->SetRenderTarget(0, bb);
                    gmdx9_surface_depth_on_render_target(dev4, bb);
                    IDirect3DSurface9* curds = nullptr;
                    HRESULT hgds = dev4->GetDepthStencilSurface(&curds);
                    CHECK(SUCCEEDED(hgds) && curds != nullptr, "D10 回主屏恢复自动深度面");
                    if (curds) curds->Release();
                    DWORD f2 = D3DCLEAR_TARGET;
                    float z2 = 0.0f;
                    gmdx9_surface_depth_adjust_clear(dev4, &f2, &z2);
                    CHECK(f2 == D3DCLEAR_TARGET, "D11 主屏 draw_clear 不自动补清 Z");
                    bb->Release();
                }

                CHECK(gmdx9_surface_depth_test_enable(1, rt, 64, 64), "D12 表面 1 启用深度");
                gmdx9_surface_depth_on_surface_free(1);
                CHECK(!sd->get_enabled(1), "D13 surface_free 清理深度表");

                DWORD g0 = sd->generation();
                gmdx9_surface_depth_on_device_created(dev4, (IDirect3D9*)ex4, D3DADAPTER_DEFAULT);
                CHECK(sd->generation() == g0 + 1, "D14 设备重建 generation 递增");
            }
            if (rt) rt->Release();
            if (rtTex) rtTex->Release();
            gmdx9_surface_depth_test_shutdown();
            dev4->Release();
        }
        if (ex4) ex4->Release();
    }
    DestroyWindow(wnd);

    printf("=== 结果: %d 通过, %d 失败 ===\n", g_pass, g_fail);
    return g_fail;
}
