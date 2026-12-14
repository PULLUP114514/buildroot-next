# ePass 烧录

R0.5 通过 ESP 应用内嵌的 `srgnboot` 启动 Linux。USB 刷机使用
`output/images/srgnboot.bin` 初始化 DDR 并进入 DFU。无线维护由 BMC 内的同一份首级接收系统镜像。首次切换协议先单独升级 BMC 并重启。

- `epntool flash` 默认更新 D1s 的 opensbi、boot、rootfs，并把发布包中的
  `boot-logo.c8.gz` 写入 ESP 的 `boot_logo` 分区，替换设备当前的开机图。
  `--no-logo` 可保留自定义图，`--only logo` 只更新开机图。
  `--only boot rootfs` 只选择这两个 DFU 分区。平台为 `srgncity`，面板由设备树确定。
- 仅写 NAND 时 DFU 完成后直接启动系统。同时更新 ESP 或 Logo 时，DFU 直接切换到预装的外设桥。预检会显示实际选用的路径。
- USB DFU 默认允许高速（`--dfu-speed hs`）。若枚举不稳定或传输中断，
  用 `epntool flash --dfu-speed fs` 限制为全速（12 Mbps），其他刷写选项照常组合。
- `epntool ota-ble` 和 `epntool ota-wifi --ap` 默认更新 boot、rootfs。
- 首次切换到 srgncity 使用 `epntool flash --via usb --bmc --no-bmc-bl --only boot rootfs --model "ArkEPassNext R0.5"`（已有分区表和引导）。此后可单独用 `epntool model set "ArkEPassNext R0.6"` 修改型号，普通 OTA 保留 NVS。
  CH32 固件由 BMC 携带，srgnboot 在启动时按版本检查并更新。
- 空白 ESP 的首次安装使用 `output/images/esp/flash_args.json` 中的完整布局。
  rootfs 内容变更时更换可写层，持久数据和已安装的 .eppk 软件 保留在 data 分区。
- `epntool flash --factory --dry-run` 预检三芯片出厂重置。移除 `--dry-run` 后，
  D1s NAND 执行 scrub 并重装系统，ESP NOR 和 CH32 主 Flash 全片擦除后重写。
  工位可用 `--bridge-bin /路径/bridge-srgncity.bin` 选用发布页提供的独立桥镜像。
  如果 OpenOCD 无法连接 CH32，或识别后报调试模块版本错误，先确认使用了修正 SWIO 时序的桥镜像。

命令在 Buildroot 根目录执行。更多选项见 [epntool 使用说明](package/epntool/README.md)
和 [底层维护工具](flasher/README.md)。
