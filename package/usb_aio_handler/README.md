# ePass USB 文件传输

「管理 APP」模式下，`cp` 和 `sync-apps` 等带权限的上传会在最终改名前设置权限并同步。若目标文件系统拒绝设置权限，原文件保留。向不支持 Unix 权限的卡复制普通数据时，可在确认无需保留权限后用 `cp --no-perm` 重试。

使用 `tests/run.sh <已打补丁的 usb_aio_handler 源码目录>` 运行主机回归。交叉测试时设置 `CC`、`CFLAGS` 和 `RUNNER`。已有构建树增加补丁后，需要先执行 `make -j8 usb_aio_handler-dirclean`，再执行 `make -j8 usb_aio_handler` 重新解包构建。

每次上传在目标目录独占创建 `.epass-usb-*`，已有的 `.part` 文件会保留。第二个传输编号同时上传相同路径会收到 `upload target busy`，请等待前一任务完成或取消后再发起。相同编号重新开始仍会取消前一次传输。切勿在传输期间移动、替换或修改临时文件。

## USB 应用清单读取

管理器会将 `/run/epass-packages/catalog.json` 发布为指向 `live/catalog.json` 的固定链接。请同时更新应用管理器和板端 USB 服务。`FILE_STAT` 对此入口返回实际清单的长度和类型，主机可按原命令分段读取超过 8 MiB 的清单。其他链接仍报告链接本身的信息。分段期间如应用清单已刷新，请重新获取整份清单。

在本包目录执行以下回归。`USB_SOURCE` 指向已应用所有补丁的源码目录。用例在临时目录内生成略大于 8 MiB 的 JSON 文件，通过正式的 `FILE_STAT` 和 `FILE_GET` 请求处理函数读取，校验每帧 CRC 和所有字节，不占用 USB 端点。

```sh
tmp=$(mktemp -d /tmp/epass-usb-XXXXXXXX)
sh tests/build-usb-catalog.sh "$USB_SOURCE" "$tmp/usb-catalog"
(cd "$tmp" && ./usb-catalog)
```

交叉编译时在第二行设置目标编译器 `CC`，将 `usb-catalog` 复制到设备临时目录再执行最后一步。

## 文件 / MTP

通行证「设置 → 连接与设备 → USB 模式 → 文件 / MTP」会按本次挂载选择 `/etc/umtprd/umtprd_sd.conf` 或 `umtprd_nosd.conf`。不再复制或读取上次的 `umtprd.conf`。请在对应配置里维护存储入口。选中的文件缺失、读错或没有可用入口时，MTP 启动失败。

进入前先插好 SD 卡。无法核实卡的挂载时，只提供系统侧入口。换卡、重新挂载或补插卡后，等待挂载完成并重新进入「文件 / MTP」，在电脑上核对存储列表。会话中的数据盘操作绑定原挂载，未完成的写入可能在原卡留下部分内容。

上一次会话超过 6 秒仍未退出时，USB 管理服务会结束等待。在旧线程完成清理前，再次进入 MTP 会失败。请先等它退出，再重新选择。若持续失败，先停止文件传输，再重启通行证。

MTP 创建请求遇到同名文件时会返回拒绝访问。请先改名上传，核对成功再处理旧文件。若主机主动先删除旧文件，设备无法保留该副本。写入不足、同步或关闭失败会返回传输不完整。取消或失败后可能留有本次新建的空文件或不完整对象，请核对后移除再重传。部分对象编辑仍在原文件上执行。

在本包目录执行以下主机回归。`USB_SOURCE` 指向已应用所有补丁的源码目录。用例只操作新的临时目录，替换 USB 端点和挂载表输入，运行实际线程、配置解析和对象创建代码。

```sh
tmp=$(mktemp -d /tmp/epass-mtp-XXXXXXXX)
sh tests/build-mtp-session.sh "$USB_SOURCE" "$tmp"
(cd "$tmp" && sh run-mtp-session.sh)
```

交叉检查时，为第二行设置目标编译器 `CC`。将输出目录内容复制到设备另一处新建的 `/tmp/epass-mtp-XXXXXXXX` 目录，在设备该目录内运行 `sh run-mtp-session.sh`。每轮使用空目录。
