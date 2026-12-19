# ePass Next（Allwinner D1s）

R0.5 新板可由 FEL 从 RAM 启动交互式出厂 QC。工位使用 srgnboot 的 QC 构建初始化 DDR2，读取 SRAM 回执后抽检内存，并按 SID 保存外设测试结果。参见 [工位包和运行说明](factory-qc/README.md)。
工位只提供三芯片 RAM 自检。板端同屏显示 C3 被动扫描到的 BLE 广播和 C3 相对 D1s 的频偏（ppm）。正值表示 C3 更快。频偏以“已测”单独记录，供新板比对。板端操作区在屏幕右侧上半部，滑条上、中、下分别对应异常、跳过、通过。自检页长按上段可进入退出确认，工位也可用 `python3 qc.py --exit` 结束当前自检并读取报告。

在已配置 `epass_next_defconfig` 的构建树运行 `make epass-factory-qc`，得到 `output/images/epass-srgncity-qc.zip`。也可在 menuconfig 的 Filesystem images 中启用 `BR2_TARGET_EPASS_FACTORY_QC`，以后普通构建会附带工位包。独立输出树使用同一个 `O=目录`，ZIP 位于该目录的 `images/`。若需比较已安装的发布固件，请在构建时指定 `EPASS_QC_REFERENCE_DIR=/绝对路径/发布镜像目录`，提供 opensbi.itb、boot.itb 和 rootfs.ubi；同时提供 release-manifest.json 时会校对发布清单。

开发机加载对应输出树的 `host/environment-setup` 后，运行 `epntool qc` 即可用该 ZIP 从 FEL 启动自检。`epntool qc --auto` 等参数与包内 `python3 qc.py` 相同，报告默认保存在调用目录的 `qc-reports/`。

快速上手与主程序「设置 → 日期和时间」支持手动设置和连接时自动校时。C3 提供保时，D1s 启动时由 `epnbmc time-sync` 导入有效时间。主菜单左上角只在打开菜单时显示 `HH:MM`，没有有效时间时显示 `--:--`。功能需要同时更新 BMC、Linux 启动镜像和 rootfs。

`epntool sync-time` 默认通过 BLE 按设备自动校时开关提交电脑时间。`--usb` 切换到 USB，`--force` 直接校时并可附带指定日期时间。 [校时命令说明](package/epntool/README.md#日期和时间)

D1s 的 [epass-remote-disp 配方](package/epass-remote-disp/epass-remote-disp.mk) 从独立仓库获取副屏源码。USB 模式选单启动 `/usr/bin/epass-remote-disp --usb`，应用列表中的「无线副屏」启动 `--wifi` 模式，手机管理器通过 BLE 请求启动 `--wifi-managed` 模式。`/usr/share/epass-remote-disp/drivers.iso` 提供 Windows EXE、Linux 可执行文件和 README，目标板直接把它作为 USB 光盘导出。

文件管理器打开 MP3、WAV 或 FLAC 时会启动音乐播放器，自动列出同目录歌曲，通过 TinyALSA 输出音频，并显示歌词和专辑封面。

默认 `epntool flash` 会通过 USB 将本次发布的 BOE 开机图写入 ESP 的
`boot_logo` 分区。`--no-logo` 保留设备上的图，`--only logo` 单独更新开机图。

R0.5 可通过 `epntool logo set` 单独更换开机图。BMC 把压缩图和调色板存入
ESP Flash，在 D1s BootROM 读 SPI0 时与 srgnboot 合成一个 eGON。启动资产为
480×480 C8 方图，srgnboot 将它按原像素大小画在面板中央。DE2 直接扫描
720×1280 的 C8 索引，Linux 接管时保留当前画面和 CLUT，切到原生缓冲后回收
904 KiB 启动帧缓冲。srgnboot 默认绘制黑底
仿 BIOS 文字画面，上方显示机型、芯片型号、DDR、NAND、SID 和 srgnboot 版本。
交接前显示 FIT 大小和 OpenSBI 入口，屏幕中央显示有效的
自定义图。底部四段进度条依次显示 srgnboot 加载 FIT、OpenSBI 完成平台初始化、
Linux 进入核心初始化，以及内核成功装入 PID 1 的用户态程序。上传、查询及清除图片的命令见
[epntool 启动 Logo 说明](package/epntool/README.md)。

R0.5 的日常启动使用 BMC 应用内嵌的 `srgnboot` 首级。D1s 从 SPI0 取得它，
从物理 SPI1 NAND 加载平台设备树、OpenSBI 和 Linux 内核。独立 OpenSBI
使用独立的 1 MiB 分区，正常启动直接进入 Linux。USB DFU 和无线 OTA
由同一份 `srgnboot.bin` 执行，USB 由 FEL 注入，无线使用 BMC 内嵌副本。更新管理固件时指定
`--bmc`，首级随 ESP 应用更新。见 [刷写入口](FLASHING.md) 和
[srgnboot 构建与启动说明](../packages/srgnboot/README.md)。

按电源键开机时，R0.5 的开机图一亮就能松键。srgnboot 打开背光后通过 SPI0 通知
BMC。过早松键会取消开机，持续按满 5 秒仍进入救援。更新 BMC 应用即可部署。

R0.5 的内核内建 BOE 面板和 sun4i 显示驱动。首张 YUV 视频帧就绪后，
DE2 将原有开机图叠在视频上，在 18 次面板刷新内淡出。先启动的原生 UI
可以直接接管。S01app 在检查应用目录时挂载 SD。更新这条启动路径
需要配套的 boot 和 rootfs 镜像。
正常开机的 srgnboot 同时将视频引擎的 MBUS QoS 设为最高档 3。
可写 data 卷启用 UBIFS `bulk_read`，用于加快从 NAND 连续读取 MP4 码流。

正常启动时，srgnboot 与 BMC 在 SPI0 上确认切速后，Linux 启动信息和
ttyS3 登录终端使用 500000 baud。早期首级、FEL 和维护通道使用 115200。
更新此功能时还需安装包含对应 srgnboot 的 BMC 应用。板级内核的模块放在
`/lib/modules/7.3.9-epass1`。

## 关机充电

关机插线或接电待机时短按电源键，ESP32-C3 给 D1s 上电，只在本次启动的
bootinfo 末尾追加独立的一行 `charge=1`。`extracmd` 和 NVS 保持原值。
[srgnboot](../packages/srgnboot/) 在 DDR 就绪和维护检查之后直接显示充电动画，跳过 BIOS
和 Logo。充电期间无需读取物理 NAND 或启动 Linux。亮屏短按松手后重新计时
10 秒。超时或连续放电 2.5 秒后，首级灭屏，通过 SPI0 GET 取得本轮 epoch，
再发送独立的 `CHARGE_DONE`（op 9）。C3 在 300 ms 后切断 D1s 供电。
重复请求不会延后断电。整个过程不发送 APP READY，保留正常启动失败计数。

长按电源键 1.5 秒，充电动画消失后即可松手。首级关闭充电背光和 XRGB 扫描，
按普通开机流程重新初始化面板、显示开机画面并加载 FIT。切换时会短暂灭屏。
Linux 沿用设备树中的 `init=/preinit`，D1s 无需复位。充电期间的电量查询
携带 `CHRG` 心跳。首级报告开机画面状态后，C3 撤销充电倒计时，拒绝本轮迟到的
`CHARGE_DONE`，转入普通开机的 30 秒 READY 等待。主界面就绪后发送 READY。

充电逻辑和绘图源码分别位于 [charge.c](../packages/srgnboot/charge.c) 和
[animation.c](../packages/srgnboot/animation.c)。在 `local.mk` 中指定配套的
外部源码目录。跳过本地覆盖会使用包配方锁定的上游版本。

```make
SRGNBOOT_OVERRIDE_SRCDIR = $(abspath $(TOPDIR)/../packages/srgnboot)
EPASS_BMC_FIRMWARE_OVERRIDE_SRCDIR = $(abspath $(TOPDIR)/../packages/bmc_fw)
```

从 Buildroot 根目录执行 `make -j8 srgnboot-rebuild`，再按
[BMC 构建说明](package/epass-bmc-firmware/README.md) 执行
`make -j8 epass-bmc-firmware-rebuild`，将新首级嵌入 ESP 应用。

首级充电动画需配套包含 [Linux 补丁 0060](board/rhodesisland/epass-next/patches/linux/0060-drm-sun4i-defer-tcon-irq-until-vblank-init.patch)
的 `boot.itb`。驱动等所有显示控制器和 DRM 帧同步状态就绪后才启用 TCON
中断，避免长按开机时因中断过早到达而崩溃。若构建目录仍缓存旧版内核源码，
下次完整构建前先执行 `make linux-dirclean`，让 Buildroot 重新应用补丁。

已更新首级充电版 ESP 的设备只需更新 NAND 的 `boot` 分区。正常开机进入主界面后，
连接 USB 数据线，在 Buildroot 根目录先预检再刷写，保留 rootfs、启动图和用户数据。

```sh
output/host/bin/epntool flash --via usb --only boot --dry-run
output/host/bin/epntool flash --via usb --only boot
```

新 rootfs 已移除旧版 Linux 充电程序。若从 Linux 充电方案迁移，请在更新
rootfs 前先更新 ESP 和 `boot`。

## D1s 无线网络

主界面「设置 → 连接与设备 → 无线网络」提供 2.4 GHz 扫描、手动输入、试连保存和临时热点。STA 拿到 IP 后立即断开，设置页创建的热点在离开时释放。同组的飞行模式关闭 Wi-Fi、蓝牙和擦身通信，包括关机擦身。

板端应用通过 `pkg-config epnetwork` 使用 `epnetwork_acquire()` 和 `epnetwork_release()`，只释放自己开启的会话。联网后可用 `epnetwork_http_get()` 经 SPI 让 C3 发出单路 HTTP GET，最多返回 4096 B 正文。配网 UI 由主界面提供。需一起更新 BMC、主界面及链接公共库的应用。

手动启动无线副屏时选择已保存的 STA 或临时热点，退出时释放。手机启动的副屏使用手机管理的热点。等待页的 AP/STA 组合码通过 C3 的 `/v1/pair` 将一次性票据兑换为状态查询及投屏令牌。

## R0.5 运行态文件通道

Linux 通过 `/dev/epass-bmc-files` 与 C3 交换文件请求。小帧和控制使用 24 MHz，
大帧使用 32 MHz，单片最多 4032 字节载荷。D1s 仍负责 SPI0 时钟。两端按事务
编号和 CRC 校验文件结果，`epnfiles` 在每个逻辑写入完成 `fdatasync` 后回复。
从 Wi-Fi 读写时，客户端按 C3 的可用内存协商逻辑帧长。连续文件块之间，
`epnfiles` 先快速轮询，再用 1 ms 间隔等待无线数据。

## 内核体积与加固

kallsyms 留在内核里。initrd 和解压器、perf、RISC-V IOMMU、多余的 cpufreq
governor、未接设备树的 i2c-gpio / gpio regulator / power-reset / mailbox，
以及没有调用方的 RSA、AES、GCM 等算法已从 `linux.config` 去掉。zram 与
UBIFS 仍使用 LZO。重启走 OpenSBI 的 SBI reset。

内核不再插入栈 canary，也不再在函数入口把栈变量清零。用户态关闭
`-fstack-protector-strong`、PIE 和 full RELRO。musl 不启用 FORTIFY。
`BR2_TARGET_ROOTFS_CPIO` 已关，否则 Buildroot 会在配置内核时重新打开 initrd。
已经编进 `output/target` 的程序需要重编后这些标志才会消失。

## IOMMU 与 CMA

当前板级配置让 DE、Cedrus 与 G2D 通过 IOMMU 访问 DMA 缓冲，CMA 预留设为 0。
srgnboot 将启动画面的帧缓冲交给 Linux，并为它保留 IOMMU 恒等映射。
没有启动画面时，由 Linux 初始化显示。
快速上手的设备自检显示 CMA 和显示引擎的 IOMMU 状态。CMA 为 0 且显示引擎
未使用 IOMMU 地址转换时会告警。

补丁 0038 修正 32 位 IOVA 高地址区的缓存失效范围回绕，并在局部解除映射时保留其他缓冲仍在使用的二级页表。

## 播放器前景与菜单

D1s 速度档使用 128 行绘制缓冲、最多 256 KiB 的主菜单 C8 行缓存和 XTheadVector 加速。
主页、七个功能页以及 UI 与干员前景的交接均使用整层滑动和淡入淡出。
显示线程确认隐藏提交已生效后才开始重绘，共用一张 C8 扫描缓冲即可完成切换。

## R0.5 触控启动恢复

当前构建、FEL 桥和刷机入口使用 `srgncity`。BMC 同时携带 srgnboot 和 FR4 固件。首级在启动 Linux 前检查 CH32 的 I²C 版本，按需通过 SPI0 向 BMC 取固件，校验后写入并重读版本。查看 `epntool package list` 中的触控版本和更新结果。

## 系统维护和充电电量

主界面设置包含 FIDO、SD 格式化、恢复出厂、重启及系统与应用更新。免签系统包位于 `output/images/packages/`，七个可选应用位于 `output/images/apps/`，扩展名统一为 `.eppk`。用 `epntool package list` 查询实际运行版本。
`epass_drm_app` 充电时在右上角并排显示闪电和当前分档电池图标。

## USB 模式

主机通过 FunctionFS 枚举后，设备启用上次选择的 USB 模式，并显示切换选单。
已启用模式时，返回或等待 30 秒就会收起提示。设备设置中的「USB 模式」可随时打开选单，
拔线时也可先选好下次使用的模式。模式选择保存在 `/root/.epass/epass_usb_mode`。
当前 USB 模式和正在播放的干员分别用三角角标中的勾和播放符号标记。

D1s 拔线时 MUSB 可能持续报告 `configured`，直到重插时才向 FunctionFS 报告事件。
补丁 0035 为守护进程提供 USB 帧计数。帧计数停滞达到断线阈值后，设备回到等待枚举状态，
并在 FunctionFS 确认下一次主机枚举时恢复记忆模式、弹出选单。

## R0.5 板级接入

R0.5 使用 D1s、SPI1 NAND、SPI0 BMC、侧键 FPC 和三条数据通道的 MIPI DSI。

```sh
make
python3 flasher/flash.py
```

R0.5 的 ESP32-C3 首次烧录通过 `bash ../uopbridge/boot.sh`
加载 SRAM 串口桥。空白 ESP 使用 `output/images/esp/flash_args.json` 中的首次安装布局。

更换空白 ESP32-C3 后使用 `epntool flash --bmc --model "ArkEPassNext R0.5"`，由板载 USB 桥完成首刷。型号由 BMC NVS 保存，普通更新保留型号。

## 运行期无线文件通道

Linux 补丁 0027 增加 BMC SPI 文件请求/回复接口，`epass-tools` 安装 `epnfiles`，
`S98epnfiles` 随系统启动服务。配合本地新版 BMC 的 `/v1/files`，支持按路径读写、
stat、列目录、mkdir、删除、重命名和 truncate，暂未增加图形入口或路径策略。
Next 的 `epass-operators` 统一管理干员目录、缩略图、整包导出、安装、替换和删除。USB、Wi-Fi 通过固定管理消息协商暂存与校验，媒体文件按块传输。开机发布的 `/run/epass-operators/catalog.json` 包含完整播放配置，批传完成或连接失效时原子发布已成功条目，SD 插拔只重扫 SD。见[干员协议](package/epass-operators/README.md)。

## epntool 主机工具

`epass_next_defconfig` 启用 `host-epntool`；已有配置需在 Host utilities 中启用。
执行 `make host-epntool` 后 `source output/host/environment-setup` 即可使用 `epntool`。
`epntool` 发起 BLE 连接时沿用首次扫描得到的设备对象，并在 GATT 服务解析完成后释放扫描。
R0.5 用 `epntool flash` 统一处理刷机。主机先探测 FEL 和齿轮救援桥，
没有这两种 USB 状态时才通过 BLE 请求进入 FEL。`epntool rescue` 是同一命令的别名。
`flash` 默认写 opensbi、boot、rootfs。`ota-ble` 和 `ota-wifi` 默认更新
boot、rootfs。显式选择 `--bmc` 更新带 srgnboot 和触控的管理固件。USB 选择 BMC 时可用 `--no-bmc-bl` 保留 ESP bootloader。
只写 NAND 时，DFU 完成后由 srgnboot 通知 BMC 启动系统。混合更新在首次 FEL 时预装桥，DFU 完成后直接进入桥接模式。
外设回读完成后，`epntool flash` 会在等待 BMC 启动期间重发结束维护帧，
APP USB 枚举后使用 `epntool verify` 单独回读所选 NAND 镜像并检查 `boot_ready`。
烧录命令要求当前目录为 Buildroot 根目录，
使用 `output/images`，先执行 `--dry-run`；`monitor` 提供 APP/BMC 分屏，
`usb sid` 读取 D1s 和 C3 标识，其他 `usb` 命令转发给 usbaiohost，`uop` 进入 FEL 并注入桥接。
`sync-apps` 重建并 USB 上传当前 local.mk 用户态 OVERRIDE 包（srgnvdec、
epass_drm_app、epass_applications、epass-remote-disp、usb_aio_handler），不涉及 BMC/touch。
BLE 默认扫描后交互选择，也支持 `--mac`。完整用法、主机依赖及无 BLE
路径见 [epntool 说明](package/epntool/README.md)。

`wifi --via usb`、`ota-wifi --via usb` 和 `fel --via usb` 支持 APP→BMC SPI
控制，无需主机 BLE；需新版 BMC、Linux 补丁 0025 和设备端 `epnbmc`。
`verify` 只读比较 APP NAND 与镜像的 SHA-256，排除 BMC/touch/data。
设备操作加入进程互斥，USB/FEL/OTA 模式切换保守使用全局传输锁。

板端 `S99usbaio` 在主程序就绪后监护 `usb_aio_handler`。进程退出时记录状态码，等待两秒后重启，电脑端重新枚举后可发起新的 USB 命令。`S99usbaio stop` 会同时停止监护进程和服务。

## 当前构建与仓库关系

本仓库维护 D1s Linux 补丁、设备树、根文件系统、固件包和刷写工具。
BMC 和触控固件分别维护于 `rhodesepass/bmc_fw` 和 `rhodesepass/tp_fw`。
各组件由包配方锁定完整 Git 提交。应用和 USB 的 Next 分支是 `eprv`，主程序的 Next 分支是
`libsrgnvdec`。三者都从 F1C 的原始历史分出。更新配方前先推送组件并确认提交在对应分支上，
保留 F1C 的分支、标签和配方。已配置的开发树可用
`make BR2_PACKAGE_OVERRIDE_FILE= epass_applications epass_drm_app usb_aio_handler`
跳过 `local.mk` 验证锁定版本。

从 Buildroot 根目录执行 `make srgnboot`，正常首级生成在 `output/images/srgnboot.bin`，
供 BMC 嵌入和主机 FEL 初始化。执行 `make uopbridge`，USB 串口桥和齿轮救援镜像
生成在 `output/images/uopbridge/`。BMC 应用内嵌正常首级与齿轮救援镜像。
见 [BMC 固件包说明](package/epass-bmc-firmware/README.md)。

`host-wch-riscv-toolchain` 从触控固件所用的 WCH 工具链归档安装 GCC 和 WCH
OpenOCD。OpenOCD 和配套配置在 `output/host/opt/wch-riscv-toolchain/openocd/bin/`，
可通过 `uopbridge` 烧录触控固件并完整回读。烧录仅选择 ePass 桥的 USB
序列号与位置。同一桥也支持 MounRiver Studio 2 的 CH32V006 烧录。 [uopbridge 烧录说明](../uopbridge/README.md)

```sh
make epass_next_defconfig
make -j8
```

可用独立输出目录验证未覆盖源码的构建：

```sh
make O=/absolute/path/to/epass-next-build epass_next_defconfig
make O=/absolute/path/to/epass-next-build BR2_PACKAGE_OVERRIDE_FILE= -j8
```

产物位于 `output/images/`；USB 使用 `flasher/flash.py`，无线升级使用
`flasher/ota.py`，先加 `--dry-run` 核对更新范围。默认保留 BMC，使用 `--esp` 选择 BMC 更新；完整说明见 [FLASHING.md](FLASHING.md)。

先测试并推送组件源码，再更新 Buildroot 包配方中的提交号并构建。版本变更时，
Buildroot 会使用新提交对应的下载归档。发布清单记录固件的 Git 提交号，产物通过长度、
SHA256、工具链及协议检查核验。首次启用 BMC 深睡须一并升级配套 bootloader，
应用 OTA 无法更新 bootloader。用户应用需支持显式 READY，才能启用正常控电。

## 核心 / 系统

| IP | 手册 | Linux | 用户态 |
| -------------- | ------------------------------------------ | ---------------------------- | ------------------- |
| C906 | RV64GC，32KB I/D | `THEAD_C906`，xtheadvector | `-mtune=thead-c906` |
| BROM | SD / eMMC / SPI NOR / SPI NAND 启动，USB 强制升级 | — | xfel |
| DRAMC | 封装内 64MB DDR2，最高 533 MHz | `memory@40000000` | — |
| CCU | 8 PLL，门控/复位 | mainline `sun20i-d1-ccu` | — |
| PLIC | ≤256 源，32 级优先级 | `thead,c900-plic` | — |
| CLINT | M-mode 定时器 / IPI | Linux 不碰 | — |
| DMAC | 16 通道 | `sun6i-dma` | — |
| THS | CPU 热传感器 ±3°C | `sun8i-thermal` + cpufreq 降温 | — |
| 片内 LDOA/B | 1.8V IO / DRAM | — | — |
| RTC | 日时分秒、定时唤醒、掉电保持寄存器 | `rtc-sun6i` | — |
| Timer0/1 + AVS | 32-bit 递减；AVS 音视频同步 | 节点强制 `disabled` | — |
| HSTimer0/1 | 56-bit，跟 AHB 同步 | 未启用 | — |
| WDT | 系统复位 | `sunxi-wdt` | 无喂狗守护 |
| IOMMU | VE / CSI / DE / G2D / DI 地址转换，可独立 bypass | 补丁 0001/0009 有驱动，**不编译** | — |
| SID / eFuse | 2 Kbit | `nvmem-sunxi-sid` | — |

## 显示 / 视频

| IP | 手册 | Linux | 用户态 |
| --------- | ---------------------------------------------------------- | ------------------------------------------- | ----------------------------- |
| DE | 最大 2048²，主显两通道各 4 overlay，辅显一通道 | `sun4i-drm`：4 UI overlay + C8 + `drm_panic` | libdrm / LVGL |
| TCON LCD | RGB 1080p60 / LVDS 双链路 / i8080 / BT656 | `sun4i-tcon` | — |
| MIPI DSI | DSI v1.01，4 lane，RGB888/666/565 | `sun6i-mipi-dsi` + `phy-sun6i-mipi-dphy` | — |
| TCON TV | TV 时序 | 未启用 | — |
| TVE | 1 路 CVBS OUT，NTSC/PAL | 未启用 | — |
| DI | YUV420/422 去隔行，最大 2048×1280 | 未编 | — |
| G2D 旋转 | 翻转 / 0 / 90 / 180 / 270 | `sun8i-rotate` @ G2D+0x28000 | `/dev/video*` m2m，`rot-probe` |
| G2D mixer | BitBlit / StretchBlit / Porter-Duff | sun8i-rotate 共用 TOP、IRQ 和时钟 | V4L2 私有同步提交 |
| VE 解码 | H.265/H.264/H.263/MPEG-4/2/1/Xvid/Spark/VC-1/MJPEG，1080p60 | cedrus，跳过 VE SRAM，非 tiled NV12 | srgnvdec / cedrus-probe |
| VE 编码 | JPEG/MJPEG 1080p60 | cedrus 不管编码 | 无 |
| CSI | 8-bit RAW/YUV，BT656/BT601 | 未编 `sun6i-csi` | — |
| TVD | 2 路 CVBS IN，1 路解码 | 无 | — |

## 存储

| IP | 手册 | Linux | 用户态 |
| -------------- | -------------------------------------- | --------------------- | --- |
| SMHC0/1/2 | SD 3.0 / SDIO 3.0 / eMMC 5.0，三套控制器同一驱动 | `sunxi-mmc` | — |
| SPI0/1（SPI 模式） | 标准/双线/四线，Mode0–3 | `spi-sun6i`，单 burst 读 | — |
| SPI1 DBI | Type-C 3/4 线，RGB 屏 | 未做 | — |

## USB / 网络

| IP | 手册 | Linux | 用户态 |
| --------- | ----------------------------------- | -------------------------- | ------------------ |
| USB0 DRD | HS/FS/LS，EHCI/OHCI 主机或 11 端点 gadget | musb sunxi + 厂修 eFuse trim | configfs ACM / FFS |
| USB1 HOST | 独立 EHCI + OHCI | 主线有 EHCI/OHCI，本树没编 | 无 |
| EMAC | 10/100/1000，RGMII/RMII，MDIO | 未编 `sun8i-emac` | 无协议栈 |

## 音频

| IP | 手册 | Linux | 用户态 |
| --------------- | -------------------------------- | ---------------------------------------- | -------- |
| Audio Codec DAC | 双 DAC 16/20 bit，8–192 kHz，立体声 HP | `sun4i-codec` + `sun20i-d1-codec-analog` | tinyalsa |
| Audio Codec ADC | 五路 ADC，MIC / LINEIN / FMIN | 捕获路径随补丁带过来，标 incomplete | 未用 |
| I2S1 / I2S2 | I2S/PCM/TDM，最多 16 ch @ 48 kHz | 未启用 | — |
| DMIC | 最多 8 路 PDM，8–48 kHz | 未启用 | — |
| OWA | S/PDIF TX+RX，IEC-60958/61937 | 未启用 | — |

## 接口

| IP | 手册 | Linux | 用户态 |
| ------- | --------------------------------------- | ---------------------- | ---------- |
| UART0–5 | 6 路 16550；UART1/2/3 可 4 线 | `8250_dw`，`NR_UARTS=6` | getty |
| TWI0–3 | 4 路 I2C，100/400 kbit/s，主从 | `i2c-mv64xxx` | — |
| PWM0–7 | 8 路，互补对、死区、捕获 | 自写 `pwm-sun20i` | — |
| PIO | PB–PG，中断、复用 | `sun20i-d1-pinctrl` | — |
| GPADC | 1 通道 12-bit SAR，最高 1 MHz | 节点保持 disabled | — |
| TPADC | 4 线电阻屏 + 最多 4 路 Aux ADC | 未启用 | — |
| LEDC | 智能灯带，最多 1024 颗 | 未启用 | — |
| CIR RX | NEC 红外接收 | 未启用 | — |
| CIR TX | 任意波形 + 载波 | 未启用 | — |
| CE | AES/DES/TDES、SHA/MD5/HMAC、RSA、PRNG/TRNG | `CRYPTO_HW` 关掉 | 软件 AES/SHA |

## 移植摘要

### srgnboot

首级在 SRAM 初始化 DDR2，展开内置代码后按启动请求进入 Linux、关机充电、DFU 或无线 OTA。
正常启动保留一次加载首级与自定义 Logo 的机制。见 [srgnboot](../packages/srgnboot/README.md)。

### Linux 7.3.9

板级配置采用完整内核 config。64MB 连续内存用 FLATMEM 替代 SPARSEMEM（少约 17MB 页表账面）。DE、Cedrus 和 G2D 使用 IOMMU，CMA 预留为 0。

板级驱动包括 sun20i PWM、TCON TOP 探测时注册时钟、四个 UI overlay、C8 索引色、固件画面接管、Cedrus 非 tiled NV12、G2D 旋转、D1 音频 codec、USB PHY eFuse 校准和 SPI 单 burst。D1 的 DSI 模式使用上游的 mixer → TCON 路由。

Timer 节点必须关掉，tick 走 SBI。CLINT 节点必须在（给 OpenSBI，不是给 Linux）。

### rootfs（musl）

musl 补了 xtheadvector（RVV 0.7.1）字符串例程：拷贝用 e8/m4，搜索按 4 KiB 页做普通向量加载，并包含 strncmp。用户态用到的芯片能力：DRM/KMS、V4L2 m2m（cedrus / rotate）、ALSA（tinyalsa）、USB gadget configfs。

Buildroot 2026.05 上的 D1s 板级。T113-s3 板换芯，引脚兼容但不是 drop-in：封装内 DRAM 从 DDR3/1.35V 换成 DDR2/1.8V。

## 使用

```
make epass_next_defconfig
make
```

- 板级现状：[board/rhodesisland/epass-next/readme.txt](board/rhodesisland/epass-next/readme.txt)
