#pragma once
#include "main.h"

// D3D9Ex 不接受 D3DPOOL_MANAGED: 在设备 vtable 槽 23/26/27 把 MANAGED 映射为
// DEFAULT+DYNAMIC。设备创建/重建后安装, DLL 卸载时恢复。
bool gmdx9_managed_install_hooks(IDirect3DDevice9* dev);
void gmdx9_managed_restore_hooks(IDirect3DDevice9* dev);
