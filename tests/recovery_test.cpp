// tests/recovery_test.cpp —— 设备丢失恢复核心独立测试(无 GameMaker、不打任何补丁)
//
// 层1 假设备决策表: 手搓 vtable 冒充 IDirect3DDevice9, 脚本化 TestCooperativeLevel/
//     Release 行为, 断言 ResetDevice 的重建语义(成功粘滞 / 健康快速路径 / 失败冷却 /
//     先建新后放旧 / 卸载恢复)。
// 层2 真 D3D9 集成: 真窗口+真设备走生产安装路径(gmdx9_recovery_on_device_created),
//     验证经钩子的 Reset 语义、强制重建出新设备可渲染、强制丢设备后自愈。
//
// 运行输出 PASS/FAIL 清单, 进程退出码 = 失败数。

#ifndef GMDX9_RECOVERY_TEST // 工程里已定义, 防宏重定义警告
#define GMDX9_RECOVERY_TEST
#endif
#include "../source/d3d9_recovery.h"
#include "d3dx9.h"
#include <stdio.h>
#include <string.h>

// patch_support.cpp 的 reset 回调注册口(extern "C" dllexport; 测试直接链接声明)
extern "C" int __cdecl gmdx9_register_reset_callback(void (*pre)(void), void (*post)(bool));

// inject.cpp 的设备 vtable 钩子组安装在测试构建里为桩(recreate 路径引用; 假设备
// 不走真实 vtable 钩子组, 真 D3D9 部分也不依赖设备钩子 —— 只验恢复核心语义)。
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
    CHECK(pub != nullptr && pub != FakeDev(), "T2c 已发布新建设备(真 D3D9)");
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
    // ---------- 层 2: 真 D3D9 集成 ----------
    printf("-- 层2 真 D3D9 集成 --\n");
    gmdx9_test_clear_state();
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(d3d != nullptr, "R0 Direct3DCreate9 可用");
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
        HRESULT cr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd,
            D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp, &dev);
        CHECK(cr == D3D_OK && dev, "R1 真设备创建");
        if (dev)
        {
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
                CHECK(dev2->Present(nullptr, nullptr, nullptr, nullptr) == D3D_OK,
                    "R5 新设备可渲染");
            }

            // R6 强制丢设备: 同适配器再建独占全屏设备(经典手法; FSO 模拟环境可能不复现)
            HWND wnd2 = MakeWindow("gm82rec_fs");
            D3DPRESENT_PARAMETERS pp2 = {};
            pp2.BackBufferWidth = 640;
            pp2.BackBufferHeight = 480;
            pp2.BackBufferFormat = D3DFMT_X8R8G8B8;
            pp2.SwapEffect = D3DSWAPEFFECT_FLIP;
            pp2.Windowed = FALSE;
            pp2.hDeviceWindow = wnd2;
            IDirect3DDevice9* devfs = nullptr;
            HRESULT cr2 = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wnd2,
                D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &pp2, &devfs);
            bool saw_lost = false;
            if (cr2 == D3D_OK && devfs)
            {
                for (int i = 0; i < 60; ++i) // ≤3s 观察
                {
                    if (dev2->TestCooperativeLevel() != S_OK) { saw_lost = true; break; }
                    Sleep(50);
                }
            }
            if (!saw_lost)
            {
                printf("  [SKIP] R6 本机独占全屏未使窗口设备丢失(Win10+ FSO 模拟属预期)\n");
                if (dev2) dev2->Release(); // 无 R6 路径时回收 R4 的新设备
            }
            else
            {
                CHECK(dev2->TestCooperativeLevel() != S_OK,
                    "R6a 设备确实进入丢失/不可复位态");
                if (dev2->TestCooperativeLevel() == D3DERR_DEVICELOST)
                {
                    // LOST 态钩子直接尝试重建: FSO 争夺期成功(D3D_OK)与
                    // 按丢失上报(失败冷却/创建失败)均属正常, 自愈由 R6c 循环验证
                    HRESULT rl = ((Reset_t)(*(void***)dev2)[16])(dev2, &junk);
                    printf("  [INFO] R6b LOST 态钩子返回 0x%08lX\n", (unsigned long)rl);
                }
                else
                {
                    // NOTRESET 态钩子按设计直接重建
                    printf("  [SKIP] R6b 设备进入 NOTRESET, 钩子按设计直接重建\n");
                }
                if (devfs) { devfs->Release(); devfs = nullptr; } // 移除元凶
                // 桌面恢复后 TCL=NOTRESET → 钩子重建出自愈
                bool recovered = false;
                IDirect3DDevice9* healed = nullptr;
                for (int i = 0; i < 100; ++i) // ≤10s 等可重建并自愈
                {
                    Sleep(100);
                    HRESULT rh = ((Reset_t)(*(void***)dev2)[16])(dev2, &junk);
                    healed = gmdx9_test_published_dev();
                    if (rh == D3D_OK && healed && healed->TestCooperativeLevel() == S_OK)
                    {
                        recovered = true;
                        break;
                    }
                }
                CHECK(recovered, "R6c 经钩子自愈成功(重建出新健康设备)");
                if (recovered && healed)
                {
                    CHECK(healed->Present(nullptr, nullptr, nullptr, nullptr) == D3D_OK,
                        "R6d 自愈后渲染正常");
                }
                if (healed && healed != dev2) healed->Release();
            }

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

            // R9 D3D9 适配器占用规则实锤: 丢失设备不释放时 CreateDevice 是否被拒。
            // 生产 recreate 是"先建新后放旧", 若本用例证明"先建新"在旧设备丢失态下
            // 必败(DEVICELOST), 则生产顺序必须改为"发布替身→放旧→建新"。
            // 丢失机制与生产同源: ChangeDisplaySettings 切模式(非 FSO —— 本机 FSO
            // 翻转已被 R6 证实造不成丢失); 用完立刻恢复原模式(含刷新率)。
            {
                if (devfs) { devfs->Release(); devfs = nullptr; } // FSO 设备不再需要, 先清场

                // R9a 造一个丢失态设备: 切桌面模式逼丢窗口设备 A, 随即恢复桌面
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
                HRESULT crA = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wndA,
                    D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &ppA, &devA);
                CHECK(crA == D3D_OK && devA, "R9a 窗口设备 A 创建");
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
                    for (int i = 0; i < 60 && !a_lost; ++i)
                    {
                        if (devA->TestCooperativeLevel() != S_OK) a_lost = true;
                        else Sleep(50);
                    }
                    ChangeDisplaySettingsA(&dmOrig, 0); // 立刻恢复原模式(含刷新率)
                    printf("  [INFO] R9a 切模式 ch=0x%08lX, A丢失=%d\n",
                        (unsigned long)ch1, (int)a_lost);
                }
                CHECK(a_lost && devA && devA->TestCooperativeLevel() != S_OK,
                    "R9b 设备 A 处于丢失态且桌面模式已恢复");

                // R9c 丢失设备 A 存活时, 全新 IDirect3D9 上 CreateDevice —— 记录 hr
                // (生产 recreate 即此形态: Direct3DCreate9 全新对象 + 同 pp)
                HRESULT crWhileLost = E_FAIL;
                IDirect3DDevice9* devC = nullptr;
                if (devA && a_lost)
                {
                    IDirect3D9* d3dF = Direct3DCreate9(D3D_SDK_VERSION);
                    if (d3dF)
                    {
                        crWhileLost = d3dF->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
                            wndA, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                            &ppA, &devC);
                        d3dF->Release();
                    }
                }
                printf("  [INFO] R9c 丢失设备存活时 CreateDevice hr=0x%08lX dev=%p\n",
                    (unsigned long)crWhileLost, (void*)devC);
                if (devC) devC->Release();

                // R9d 对照: 释放丢失设备 A 后同参重建 —— 记录 hr
                HRESULT crAfterFree = E_FAIL;
                IDirect3DDevice9* devD = nullptr;
                if (devA)
                {
                    ULONG ra = devA->Release();
                    devA = nullptr;
                    printf("  [INFO] R9d 设备 A Release 后剩余引用=%lu\n", (unsigned long)ra);
                    IDirect3D9* d3dF = Direct3DCreate9(D3D_SDK_VERSION);
                    if (d3dF)
                    {
                        crAfterFree = d3dF->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
                            wndA, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                            &ppA, &devD);
                        d3dF->Release();
                    }
                }
                printf("  [INFO] R9d 释放后 CreateDevice hr=0x%08lX dev=%p\n",
                    (unsigned long)crAfterFree, (void*)devD);
                CHECK(crAfterFree == D3D_OK && devD, "R9e 释放丢失设备后重建成功");
                if (devD) devD->Release();
                DestroyWindow(wndA);
            }

            // R10 复现生产调用上下文: 生产 recreate 发生在"丢失设备 vt[16] Reset 方法
            // 的调用帧内"(runner 调 old->Reset → 钩子 → 里面 CreateDevice)。若 d3d9
            // 因重入/适配器锁拒绝该上下文的 CreateDevice, 即为 v3/v4 共同根因。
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
                HRESULT crR = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, wndR,
                    D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE, &ppR, &devR);
                CHECK(crR == D3D_OK && devR, "R10a 设备 R 创建");
                if (devR)
                {
                    // 活跃交换链: 渲染几帧(生产设备丢失前有大量 Present 历史)
                    for (int i = 0; i < 5; ++i)
                    {
                        devR->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF00FF00, 1.0f, 0);
                        devR->Present(nullptr, nullptr, nullptr, nullptr);
                        Sleep(30);
                    }
                    // 切模式制造丢失(桌面停在 1280x720 —— 与生产首次重建时一致)
                    bool r_lost = false;
                    DEVMODEA dmO2 = {};
                    dmO2.dmSize = sizeof(dmO2);
                    if (EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dmO2))
                    {
                        DEVMODEA dmS2 = dmO2;
                        dmS2.dmPelsWidth = 1280;
                        dmS2.dmPelsHeight = 720;
                        ChangeDisplaySettingsA(&dmS2, 0);
                        for (int i = 0; i < 60 && !r_lost; ++i)
                        {
                            if (devR->TestCooperativeLevel() != S_OK) r_lost = true;
                            else Sleep(50);
                        }
                    }
                    CHECK(r_lost, "R10b 设备 R 进入丢失态(桌面停在 1280x720)");

                    // vt[16] 挂"方法帧内 CreateDevice"探针(与生产 ResetDevice 同位置)
                    // 重建参数镜像生产: 1920x1080 窗口 pp(大于当前桌面) + 全新 IDirect3D9
                    static D3DPRESENT_PARAMETERS r10pp;
                    static HWND r10wnd;
                    static HRESULT r10hr = E_FAIL;
                    r10pp = {};
                    r10pp.BackBufferWidth = 1920;
                    r10pp.BackBufferHeight = 1080;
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
                            IDirect3D9* f = Direct3DCreate9(D3D_SDK_VERSION);
                            if (f)
                            {
                                IDirect3DDevice9* nd = nullptr;
                                r10hr = f->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
                                    r10wnd,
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
                    // 经 vtable 调用(与生产 runner 同路径): vt[16]=探针 → 探针帧内建新设备
                    ((Reset_t)vtR[16])(devR, &ppR);
                    if (VirtualProtect(&vtR[16], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldp10))
                    {
                        vtR[16] = origReset;
                        VirtualProtect(&vtR[16], sizeof(void*), oldp10, &oldp10);
                    }
                    printf("  [INFO] R10c 方法帧内 CreateDevice hr=0x%08lX\n",
                        (unsigned long)r10hr);

                    // 对照组: 中立帧(非设备方法内)同参 CreateDevice
                    HRESULT r10ctrl = E_FAIL;
                    {
                        IDirect3D9* f = Direct3DCreate9(D3D_SDK_VERSION);
                        if (f)
                        {
                            IDirect3DDevice9* nd = nullptr;
                            r10ctrl = f->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
                                wndR,
                                D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
                                &r10pp, &nd);
                            if (nd) nd->Release();
                            f->Release();
                        }
                    }
                    printf("  [INFO] R10d 中立帧同参 CreateDevice hr=0x%08lX\n",
                        (unsigned long)r10ctrl);
                    if (r10hr != D3D_OK && r10ctrl == D3D_OK)
                        printf("  [VERDICT] R10 重入上下文 = 根因实锤(中立帧可行, 方法帧内被拒)\n");
                    else if (r10hr == D3D_OK)
                        printf("  [VERDICT] R10 方法帧内也可行, 根因另寻\n");

                    ChangeDisplaySettingsA(&dmO2, 0); // 恢复桌面
                    devR->Release();
                }
                DestroyWindow(wndR);
            }

            if (devfs) devfs->Release();
            dev->Release();
        }
        d3d->Release();
    }
    DestroyWindow(wnd);

    printf("=== 结果: %d 通过, %d 失败 ===\n", g_pass, g_fail);
    return g_fail;
}
