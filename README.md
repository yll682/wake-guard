# wake-guard

极简、零依赖的 Windows 后台守护程序（约 22 KB）：无窗口、无托盘、无任务栏图标，休眠时 CPU 占用 0%、内存约 1–2 MB。

通过订阅 `ntfy.sh`（或自建 ntfy 服务）接收远程指令，**仅启动本地 `wake_guard.ini` 中 `[apps]` 白名单预设的程序**，未登记的指令一律忽略。

## 快速使用

1. 将 `wake_guard.exe` 与 `wake_guard.ini` 放在同一目录下。
2. 编辑 `wake_guard.ini`：
   - 修改 `[config]` 下的 `topic` 为你自己的随机主题名。
   - 在 `[apps]` 下配置允许远程启动的程序（格式：`指令名=程序完整路径`；`uu=` 留空会自动探测 UU 远程）。
3. 按 `Win + R` 输入 `shell:startup` 回车，将 `wake_guard.exe` 的快捷方式放入启动目录实现开机自启。
4. 在手机或任意设备上向 `https://ntfy.sh/<你的topic>` 发送对应指令名（如 `uu`）即可触发启动。

## 编译

Linux 下使用 `mingw-w64` 交叉编译：

```sh
x86_64-w64-mingw32-gcc -O2 -s -municode -mwindows wake_guard.c -o wake_guard.exe -lwinhttp -lshell32 -ladvapi32
```