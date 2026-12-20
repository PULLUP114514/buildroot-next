# ePass USB 文件传输

「管理 APP」模式下，`cp` 和 `sync-apps` 等带权限的上传会在最终改名前设置权限并同步。若目标文件系统拒绝设置权限，原文件保留。向不支持 Unix 权限的卡复制普通数据时，可在确认无需保留权限后用 `cp --no-perm` 重试。

使用 `tests/run.sh <已打补丁的 usb_aio_handler 源码目录>` 运行主机回归。交叉测试时设置 `CC`、`CFLAGS` 和 `RUNNER`。已有构建树增加补丁后，需要先执行 `make -j8 usb_aio_handler-dirclean`，再执行 `make -j8 usb_aio_handler` 重新解包构建。

每次上传在目标目录独占创建 `.epass-usb-*`，已有的 `.part` 文件会保留。第二个传输编号同时上传相同路径会收到 `upload target busy`，请等待前一任务完成或取消后再发起。相同编号重新开始仍会取消前一次传输。切勿在传输期间移动、替换或修改临时文件。
