# CH32 触控固件的 Buildroot 包

`epass_next_defconfig` 默认启用 `BR2_PACKAGE_CH32_TOUCH_FIRMWARE`。固件单独使用
WCH GCC12（MounRiver 工具链包 V2.4.0 中的 GCC12 v1.4），不使用 Linux/D1s
交叉编译器，也不读取本机 MounRiver 工程或 IDE 安装目录。当前预编译工具链
支持 Linux x86_64 主机。官方包下载、固定哈希和离线缓存说明见
`../wch-riscv-toolchain/README.md`。

## 构建和产物

```sh
make ch32-touch-firmware
# 正常 make 也会构建固件，并在 post-image 阶段发布整组镜像清单。
make -j8
```

`output/images/` 包含：

- `ch32-touch.bin`：供 BMC 内嵌和 srgnboot 生成摘要的原始触控镜像。
- `ch32-touch.elf`、`ch32-touch.map`：调试/定位产物。
- `ch32-touch.json`：固件版本、长度、SHA256、Git 引用与仓库地址、协议及工具链哈希。
- `release-manifest.json`：本次 Linux/U-Boot/触控镜像的统一清单。

发布清单中触控位于 `touch_firmware`，随 BMC 应用下发。R0.5 的 srgnboot 先检查版本，按需向 BMC 取镜像并写入。维护 FIT 和 boot 不携带触控更新。更新触控后在 Buildroot 根目录执行以下命令。

```sh
make ch32-touch-firmware-rebuild srgnboot-rebuild epass-bmc-firmware-rebuild
make
. output/host/environment-setup
epntool ota-ble --bmc --no-boot --no-rootfs --dry-run
```

确认升级范围后去掉 `--dry-run`。重启后用 `epntool package list` 核对目标与实际版本。

## 源码版本与兼容性

源码独立维护于 `git@github.com:rhodesepass/tp_fw.git`；本地工作区为顶层 `tp_fw/`，
可在其中独立编译、测试和调试。Buildroot 从远端 Git 下载包配方的
`CH32_TOUCH_FIRMWARE_VERSION` 指定的提交。
SSH 下载需要可访问仓库的 GitHub 凭据。

更新时先推送触控仓库，再更新包配方的版本并重新构建。镜像尾部保存
`User/touch_registers.h` 中的 `TOUCH_FIRMWARE_VERSION`，镜像元数据中的
`source_revision` 保存完整提交号。

构建仍会拒绝固件与 Linux 驱动触控协议定义不一致、空固件、超过 63488 字节和
非4字节对齐镜像。post-image 核对实际固件哈希、Git 引用/仓库和当前驱动协议。
工具链自身仍使用固定版本和哈希。

原 SDK 的 WCH 使用限制和无源码触摸库保留，授权来源见独立仓库 `LICENSES.md`。
包标记为不重新分发源码；不把闭源 `.a` 包装成开源实现。
