#pragma once
// ============ 设备丢失恢复核心 ============
// 机制对齐 GM8.0 runner 原生协议:
//   Present 失败 → runner INNER_display_set_size(释放全部表面+现构造参数)
//                → ResetDevice(本模块; 挂在 D3D9 设备 vtable 槽 16/0x40)。
// ResetDevice 不调用真 Reset —— D3D8 语义移植环境下 d3d9 真 Reset 内部必进
// 断言→错误区→寄存器改写→硬崩溃(调用侧不可修, 详见 .cpp ResetDevice 头注释),
// 一律整设备重建; 真 Reset 仅保存用于卸载还原。
// 返回语义三路: 成功粘滞(重建成功后 2s 内)→ D3D_OK;健康设备(TCL==OK)→ D3D_OK
//   不重建; 其余 → 冷却节流的整设备重建, 成功 D3D_OK / 失败按 DEVICELOST 上报。
//   背靠背第二次 Reset 绝不能报失败, 否则 runner 判定模式切换失败并放弃渲染。
// CreateDevice 本体在短期工作线程执行(主线程阻塞等结果): 主线程的重建在设备
//   丢失后会被 d3d9 永久拒绝, 干净线程状态可行; 状态变更(发布/钩子/放旧/回调)
//   仍全部留在主线程。
// 游戏进程内 d3d9 的全局状态会被渐进毒化(连 Direct3DCreate9 都 AV)→ 别名副本
//   d3d9_gmdx9_fallback.dll 兜底(独立模块 = 独立全局状态)。
// 重建成功路径: post 回调与成功锚点先于旧对象释放, 旧 Release 各自内嵌 SEH ——
//   毒化模块对象的 Release 可能 AV, 异常穿透外层 __except 会跳过 fire_reset_post,
//   注册方攥死资源运行。
// 与 runner 的耦合仅剩两处全局读写(0x58d388 设备 / 0x58d384 接口对象), 收敛于
// recovery_get/publish_runner_device —— 测试构建(GMDX9_RECOVERY_TEST)下替换为桩存储,
// 使本模块可脱离 GameMaker 单测(tests/recovery_test.cpp)。

#include <windows.h>
#include <d3d9.h>

// 真设备创建成功后由 inject.cpp 的 CreateDevice 包装调用:
// 保存干净 pp9 与创建参数(供整设备重建复用), 安装 Reset 钩子。
// 必须在覆盖前从 vt[16] 保存真 Reset —— D3D9 官方布局:
// vt[14]=GetSwapChain / vt[15]=GetNumberOfSwapChains /
// vt[16](0x40)=Reset / vt[17](0x44)=Present, 切勿按 D3D8 布局取槽。
void gmdx9_recovery_on_device_created(IDirect3DDevice9* dev,
    const D3DPRESENT_PARAMETERS* pp9,
    UINT adapter, D3DDEVTYPE devtype, HWND focuswin, DWORD behaviorflags);

// Reset vtable 槽包装(语义见上): 粘滞/健康快速路径 D3D_OK, 其余整设备重建;
// 同时是写入设备 vtable 的钩子目标地址。
HRESULT WINAPI ResetDevice(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pParams);

// DLL 卸载时恢复 vt[16] 为真 Reset(dllmain DLL_PROCESS_DETACH 调用)。
void gm80_restore_reset_hook(void);

#ifdef GMDX9_RECOVERY_TEST
// ---- 仅测试构建存在 ----
void       gmdx9_test_clear_state(void);      // 清空全部静态状态(含发布桩/冷却时间戳)
void       gmdx9_test_publish(IDirect3DDevice9* dev, IDirect3D9* d3d9);
void       gmdx9_test_null_real_reset(void);  // 模拟"钩子未安装"分支
IDirect3DDevice9* gmdx9_test_published_dev(void);
HRESULT    gmdx9_test_force_recreate(void);   // 直接触发重建路径(绕过 SEH)
#endif
