# .exe 测试语料静态构建与验证日志（非 OS 运行证据）

- 状态：`STATIC_VERIFICATION_PASS`
- OS 内运行状态：**NOT_RUN_IN_OS_AWAITING_WINE_WOW64_BASELINE**（未在 OS 内运行）
- 宿主机是否执行了测试 EXE：**False**（未执行）
- 产物数量：19（全部两遍独立编译 SHA-256 一致）

| 产物 | 位数 | PE 类型 | 子系统 | ImageBase | 重定位已剥离 | DLL 数 | 导入符号数 | SHA-256 |
|---|---:|---|---:|---:|---|---:|---:|---|
| `win32_console_file_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 1 | 29 | `e91c1215c1ef70ba76ca08b1ca487fdeb17d9e51f7cb45cad9237754d3e82d1e` |
| `win32_console_file_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 1 | 29 | `a092f1ba05ead399b4d4e2390b594a282a576affe59c7f006cfbe269aaafceb3` |
| `win32_console_file_fixed32` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | True | 1 | 29 | `9afbc8647912593ef605a4212ea3f3c79dec1666a65bab622ce5f051554c7fea` |
| `win32_sync_thread_tls_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 1 | 27 | `0b8f3e427ffe19126a245825d40294906a9a0271ef85432cef43fd3c0fb8155d` |
| `win32_sync_thread_tls_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 1 | 27 | `5f925bcc2d80931e44ae6631e144f0e26f8475a1ed19d5cbcb415fdbdf046d6d` |
| `win32_registry_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 2 | 11 | `b9eae7b4a07bb9d9f55d2ea486bc083c4e36361dab8b783aa7590baf0bcdf082` |
| `win32_registry_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 2 | 11 | `32d0dcc6503d5854fca5441d583d94858ee9fcad7cdeb62838019c241c031371` |
| `win32_com_ole_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 2 | 8 | `5edba8fb8c00b2b7caad990322774973536ad79b463c1edcbff4e7449edf7480` |
| `win32_com_ole_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 2 | 8 | `e98c8c6cb2f33699ca5ba4a8beb9745f2d92667cbfc197f13624361401948858` |
| `win32_shell_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 3 | 13 | `1cf78856f143332cf002d369b76f25bd76174b66fb55fd2a7e3cac9c324f4c53` |
| `win32_shell_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 3 | 13 | `42e2c159770a46b06afb7770c400b5c4bf1ec7be1f5775d1ab3b21e537ee84ff` |
| `win32_gui_dialog_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 2 | 29 | `9c346b6a283cb12fb7c02dfc046f8c99284bfd5bc53bc7f2d0c4fe2540073b92` |
| `win32_gui_dialog_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 2 | 29 | `91e8a6c4ef72f008106b25e242c961d134bb59aca02a197f255863901f499515` |
| `win32_gui_dialog_gui_x86` | 32 | `0x014c`/`0x010b` | 2 | `0x400000` | False | 2 | 29 | `01dc4b2c1d992b79dc85e1fa5b2d368ded750f0f08e1114c4f6b9730122579bd` |
| `win32_gui_dialog_gui_x64` | 64 | `0x8664`/`0x020b` | 2 | `0x400000` | False | 2 | 29 | `660d8270d5ee2451566ac25da790fcc55ab4e199092fe1537d480a7eddac43aa` |
| `win32_installer_primitives_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 1 | 19 | `49e54ca1a682fa02577da0f59360760a95149bad14791a2f07699124f79391bc` |
| `win32_installer_primitives_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 1 | 19 | `23a845a87fba57f25ba6aa39edf1c21b744284fd95b801ebe056d59ac80b3d53` |
| `win32_service_scm_x86` | 32 | `0x014c`/`0x010b` | 3 | `0x400000` | False | 2 | 9 | `613e9eee52e7c8d0406bbdf59af496e47745cbd0a3fde32959097014d0bea0ba` |
| `win32_service_scm_x64` | 64 | `0x8664`/`0x020b` | 3 | `0x400000` | False | 2 | 9 | `c89cbfc566be435158066fdc5c387da6b6a51b68f89ef01df0cc76b01d428361` |
