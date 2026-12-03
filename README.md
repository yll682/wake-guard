# wake-guard

极简、零依赖的 Windows 后台守护程序：无窗口、无托盘、无任务栏图标，休眠时 CPU 占用 0%、内存约 1–2 MB。

通过订阅 `ntfy.sh`（或自建 ntfy 服务）接收远程指令，**仅启动本地 `wake_guard.ini` 中 `[apps]` 白名单预设的程序**，未登记的指令一律忽略。

## 快速使用

1. 将 `wake_guard.exe` 与 `wake_guard.ini` 放在同一目录下。
2. 编辑 `wake_guard.ini`：
   - 修改 `[config]` 下的 `topic` 为你自己的随机主题名。
   - 在 `[apps]` 下配置允许远程启动的程序（格式：`指令名=程序完整路径`）。
3. 双击 `wake_guard.exe` 打开配置界面。可在此修改 Topic、编辑白名单和设置开机自启；保存时会保留 INI 中已有的 `server` 和 `interval`。
4. 点击「打开手机唤醒页」生成 `wake.html`。页面会为每条填写了路径的白名单指令生成按钮，并向 INI 配置的 ntfy 服务器发送指令。自建服务的 `server` 请填写 HTTPS 主机名，不带协议、端口或路径。`wake.html` 含可用于触发指令的 Topic，请勿公开分享。

## 编译

Linux 下使用 `mingw-w64` 交叉编译：

```sh
x86_64-w64-mingw32-gcc -O2 -s -municode -mwindows wake_guard.c -o wake_guard.exe -lwinhttp -lshell32 -ladvapi32 -lcomdlg32 -lole32 -luuid
```
