# Anland Mali / MTK 兼容补丁

基线：anland `f8d33980b142768da6f45d5994c54c805610e345`。

本补丁提取 HuskWD / Linuxhub 已验证链路中的宿主 gralloc 修复和 Mali 启动环境。它包含 consumer 兼容修改，需要重新编译、部署 Android consumer；仅更新 Linux producer 不会修复取错 fd 的旧 APK。

## 来源与差异

| 来源 | 固定提交 | 本次使用部分 |
| --- | --- | --- |
| HuskWD | `e79fb5dd09fbed59ffa6df9dd62c2190f7d4a4f2` | `host/wd/present.rs` 的 `pixel_fd()`；CHANGELOG 和 evidence 378 / 379 |
| Linuxhub | `056b4359a73adc3fd8ee6205dd01c5c2123d9d3b` | `app/src/main/cpp/wd/wd_bridge.c` 的 `pick_pixel_fd()`、收集/呈现 fd 匹配；`gbm_alloc.c` 交叉核对 |
| Linuxhub | 同上 | `GpuRuntimeEnvironment.kt`、`HuskRuntime.kt::writeGpuEnv()` 的 Zink / PanVK 环境 |

HuskWD 的 `src/protocol` 与本基线逐文件比较共 55 个文件，51 个完全一致。其余差异是 `display_producer.c` 的完成通知携带槽位、GNOME 音频诊断、触摸/手势、Mutter 46 后端与诊断/帧时序适配。它们没有作为 Mali 必需修改搬入。

fd 选择代码来自 GPL-3.0 的 Anland 派生组件；保留来源，随 Anland 使用 GPL-3.0。未复制 Linuxhub 应用框架或二进制资产。

## Consumer 修复

MTK（天玑 / Dimensity gralloc4）的 `native_handle_t` 常含多个 fd：`data[0]` 可能是 `anon_inode:gralloc_extra`（甚至本身也是 4–64 KiB 的小 `/dmabuf` 元数据），真正的像素 dma-buf 在另一槽位。旧代码直接取 `data[0]` 会把元数据交给 Linux 端，导致 `KBASE_IOCTL_MEM_IMPORT failed` 或尺寸校验失败。

新 helper（`gralloc_dmabuf.h`）兼顾 **Qualcomm 零开销** 与 **MTK 精准选槽**：
- **单 fd 极速直通（高通骁龙）**：`handle->numFds == 1` 直接返回 `data[0]`，**零 procfs `readlink` 调用**；
- **多 fd 尺寸 + 链接联合甄别（天玑 MTK）**：对所有有效 fd 结合 `/proc/self/fd/N` 与 `fstat().st_size`，在满足 `>= stride * height * 4` 的 dma-buf 中选最大缓冲（跳过小体积 `gralloc_extra` 元数据 dmabuf），procfs 受限时按尺寸回退，再回退到 `data[1]` / `data[0]`；
- **120 FPS 热路径槽位缓存**：`collect_dmabufs()` 探测并缓存一致的 `pixel_fd_slot`，每帧呈现 `find_dmabuf_index()` 仅做一次 `fstat()`（约 0.2 µs，零 `snprintf`/`readlink`），同时通过 `(st_dev, st_ino)` 免疫 BLASTBufferQueue 包装指针复用与 fd 数值复用。

保留当前格式、stride 校验、HDR / SDR 区分、modifier、fence 与队列提交逻辑。没有搬入 Linuxhub 固定上报 `format=1` 的 RGBX 处理，避免覆盖本项目的 10-bit HDR 格式。没有新增 AFBC 或多平面支持；已有单平面线性布局前提仍适用。

## Linux 端前提

需要能在目标 Linux 环境使用的 **PanVK / mali-kbase** 驱动、对应 ICD、Zink 和 Vulkan loader，以及必要的设备权限和 EGL / dma-buf 导入能力。仅设置环境变量不提供这些驱动。

Linuxhub 随包部署的是以下定制资产，记录其来源便于核对，补丁不包含它们：

| 资产 | SHA-256 |
| --- | --- |
| `libvulkan_panfrost_husk.so` | `5e06324783ec7947d48782441fd1cac23953c90bd0b31663f98f08b22344c1c3` |
| `husk_panvk_guest.json` | `25f6ccd9662ada7072b43d87aaa45dcf9413519918a30d55679b60042afd0eae` |

其 manifest 指向 `/usr/lib/aarch64-linux-gnu/libvulkan_panfrost_husk.so`。这是 Husk guest 的参考资产；必须验证它与原生 chroot 的 ABI、kbase ioctl、分配器及依赖是否兼容，不能凭文件名认定可直接使用。发行版通常提供的 Panfrost / Panthor DRM 驱动也不等于 Android 厂商 kbase 支持。

不同 producer 对 DRM / GBM 有各自要求。特别是现有 KDE / Niri / Hyprland 等入口或后端仍可能要求真实 render node。`/dev/mali0` 不是 DRM render node，不应把它冒充 `/dev/dri/renderD128`，也不要创建假节点。本补丁不实现 DRM-less GPU backend 或新的远程 GBM 分配协议。参考 GNOME 46 的成功不能作为本项目所有桌面版本已能在 Mali 上运行的证明。

## 显式启动

新增独立的 `producers/common/startup/mali.sh` 入口，严格隔离在 `ANLAND_GPU_FAMILY=mali-kbase` 下，**不触碰任何默认高通骁龙（Adreno / KGSL）路径**。未显式传入 `--icd` / `ANLAND_MALI_ICD` 时，会自动探测标准安装的 `/usr/share/vulkan/icd.d/panfrost_kbase_icd.aarch64.json`。

在仓库中可这样使用：

```bash
bash producers/common/startup/mali.sh \
    -- bash producers/gnome/Debian13_v5/startup.sh /run/display.sock
```

或显式指定自定义 ICD 路径并运行驱动探针：

```bash
bash producers/common/startup/mali.sh \
    --icd /usr/share/vulkan/icd.d/panfrost_kbase_icd.aarch64.json \
    -- vulkaninfo --summary
```

默认路径启用现代 Valhall PanVK 1.4 + Zink（OpenGL 4.6 / GLES 3.2）全硬件加速（自动设置 `PANVK_KBASE_DEVICE=/dev/mali0`、`PAN_KMOD_RESTRICT_TO_BACKENDS=kbase`、`PANVK_KBASE_WSI_NATIVE=1`、`MESA_LOADER_DRIVER_OVERRIDE=zink`、`GALLIUM_DRIVER=zink`，不再强行设置 `GSK_RENDERER=cairo` 退回 CPU 渲染）。如使用旧版 Bifrost/Husk 驱动，可追加 `--legacy-workarounds` 开启旧兼容环境变量。

现有 GNOME、KDE 和 Arch Niri 启动脚本在该家族下保留 Mali 环境；其他启动模式保留原 Adreno 设置。Mango、Hyprland、通用 Niri、Denial、Gamescope 的当前入口本来就继承驱动选择，未统一改写。原来的 socket、设备和会话检查继续执行，入口不自动停止任何桌面进程。

Arch GNOME 的 `ANLAND_IMPORT_SESSION_ENV=1` 仍是显式选项，并包含新增 Vulkan / PanVK 变量。若复用既有 systemd-user / D-Bus 激活环境，需另外确认其旧 KGSL / 软件渲染设置；清理启动进程的环境不会清空已存在的 user manager 环境。

## 验证方式与适用范围

无 GPU 的 helper 回归测试：

```bash
bash consumers/anland_v5/android_consumer/app/src/test/native/run_gralloc_dmabuf_test.sh
```

测试使用模拟 handle/readlink 与真实 memfd inode，覆盖 Qualcomm 单 fd、MTK metadata/pixel fd、procfs 不可读、异常 fd、同 allocation 的 fd 别名、包装复用及 fd 数字复用；它不测试 GPU 导入。

## 真机验收实据（MediaTek Dimensity 9400 / Mali-G925-Immortalis MC12）

已通过 GitHub Actions CI（`Build APK and Daemon` Run `46990968338`）编译 `anland-v5.apk` 与 `anland-daemon`，并在 **OnePlus PLC110（MT6991 / 天玑 9400+ / Mali-G925-Immortalis MC12，Linux 6.6.89-android15，Debian 13 arm64 chroot，PanVK 1.4 on kbase + Zink OpenGL 4.6 / GLES 3.2）** 完成端到端零拷贝显示验证：

- **Android Consumer（MTK gralloc4）**：`numFds=3`，全部 5 个 `1272×2800`（`stride=1280`、`14,336,000` 字节、`HAL_PIXEL_FORMAT_RGBA_8888`）缓冲区均精准跳过 `gralloc_extra` 并命中 **`cached pixel_fd_slot=1`**（12 ms 完成采集，热路径零 `readlink`）；
- **Linux Producer（`libdisplay_producer` + `EGL_PLATFORM_SURFACELESS_MESA` + `mali.sh`）**：全部 5 个 MTK dma-buf 零拷贝导入 PanVK/Zink `EGLImageKHR` + FBO，每帧导出 `EGL_ANDROID_native_fence_sync`（`449/449`），GPU 像素读回精确匹配；
- **Android 呈现帧率与时延**：`SurfaceView[com.anland.consumer]` 与 `FramebufferSurface` 稳锁 **122.1–122.3 FPS**，`Anland pacing` 实测 `queue_fps=122`、`queued=611`、**`queue_fail=0`**、`completion_to_queue_us avg=493 µs`。
- **Qualcomm / Adreno 隔离保证**：单 fd handle（`numFds == 1`）走零 procfs 调用直通路径；所有默认高通启动脚本仅在显式设置 `ANLAND_GPU_FAMILY=mali-kbase` 时跳过 KGSL 导出，对骁龙设备零行为变更。
