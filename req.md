这是一个在UEFI Shell环境下运行的五子棋游戏项目，使用UEFI GOP（Graphics Output Protocol）进行图形输出，目标是在UEFI Qemu测试运行
1. 使用emulator-uefi-shell-app进行app开发。edk2在上级目录已经下载，编译工具和QEMU已经安装，不要重复下载和安装
2. 支持鼠标和键盘，在qemu下进行验证。
4. app要自己的目录，组织形式可以参考上一级目录下面的advmemtest目录和guedit。后期我会在github上开源。
5. 功能要求：a. 可以和电脑PK。 b.电脑可以分级，从简单（婴儿图标）到专家（老头图标）。
6. x64的Shell app，在qemu的Shell下玩和测试
7. 双缓冲技术避免屏幕闪烁




