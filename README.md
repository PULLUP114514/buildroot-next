# ePass Next（Allwinner D1s）

本仓库为 srgncity 平台构建 Linux、设备树、根文件系统和固件包，提供主机工具与工位自检入口。设备启动、跨仓库开发和部署流程统一维护在 [ePass Next 开发手册](https://github.com/rhodesepass/next-doc)。

## 快速构建

在 x86_64 Linux 主机上按[构建工作区](https://github.com/rhodesepass/next-doc/blob/main/workspace.md)准备依赖和源码访问权限。在本仓库根目录首次构建时运行

```sh
make epass_next_defconfig
make -j8
```

[产品配置](configs/epass_next_defconfig)默认使用包配方锁定的源码。开发时可用 `local.mk` 指向工作副本。镜像和发布清单位于 `output/images/`，主机工具位于 `output/host/`。

## 常用入口

- [启动链与镜像布局](https://github.com/rhodesepass/next-doc/blob/main/boot-and-images.md) · [刷写与回读](https://github.com/rhodesepass/next-doc/blob/main/flashing.md)
- [内核移植与驱动](https://github.com/rhodesepass/next-doc/blob/main/linux.md) · [板级文件](board/rhodesisland/epass-next/)
- [BMC 固件包](package/epass-bmc-firmware/README.md) · [epntool](package/epntool/README.md) · [工位自检](factory-qc/README.md)
