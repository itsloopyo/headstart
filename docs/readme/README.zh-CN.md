# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart 给 PC 游戏加上头部追踪（也叫头瞄、头追）。目前有 73 款游戏支持 [3D](../3d.md) 和 [VR](../vr.md)，很快就会覆盖列表中的所有游戏。**VR 不支持体感操作。** 转头就能环顾四周，移动和瞄准仍用键鼠或手柄。

<p align="center"><b>下载 HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="下载 Windows 版 HeadStart"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="下载 Ubuntu, Mint (.deb) 版 HeadStart"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="下载 Fedora (.rpm) 版 HeadStart"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="下载 Linux (.tar.gz) 版 HeadStart"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="带头部追踪的 Portal 2"></p>

打开“3D 显示器”或“VR 头显”，就能看到支持该模式的游戏。玩 3D 时，在设置里选择显示器类型。玩 VR 时，把头显软件设为 OpenXR 运行时。进入游戏内部后，头显会追踪头部动作，不需要摄像头。

在普通显示器上用头部追踪，只需要一个摄像头。在 HeadStart 里从 [138 款支持的游戏](../../README.md#supported-games)中选一款，启动，然后转头看看四周。HeadStart 不会改动任何游戏文件。例外是 Euro Truck Simulator 2 和 American Truck Simulator：你启动游戏时，HeadStart 会在游戏文件夹里放入一个小插件，并修改游戏操作设置文件里的头部追踪行，让它们使用这个插件。你关闭游戏后，它会把两者都还原。如果你已经有头部追踪器，只要兼容 [OpenTrack](https://github.com/opentrack/opentrack)，就能配合 HeadStart 使用。

支持 Windows，也[支持 Linux](../../README.md#linux)（通过 Proton 运行的游戏）。

## 快速上手

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="HeadStart 的“游戏”页"></p>

1. [下载 HeadStart](https://headstart.decoupled.cam/download/windows)（[Linux](../../README.md#linux)），安装并打开。
2. 在**追踪器**页选择**摄像头**，点“启动”。看到绿框框住你的头，就说明它能看到你了。用的是别的设备？让它把数据发到该页显示的地址和端口。
3. 看着屏幕，头保持不动一两秒，摄像头就会以此为中心。之后随时可以按 Delete 重新回中。
4. 在**游戏**页点击一款游戏即可启动。

你也可以照常启动游戏。打开窗口左上角的**自动头部追踪**，让 HeadStart 留在托盘里，切换到支持的游戏时，它就会开启头部追踪。

没有摄像头？[Headcam](https://headcam.app) 是我做的免费应用，能把手机或平板变成头部追踪器。

## 按键

| 按键 | 作用 |
|---|---|
| End 或 Ctrl+Shift+Y | 开关头部追踪 |
| Delete 或 Ctrl+Shift+R | 摄像头回中 |
| Home 或 Ctrl+Shift+V | 在 VR 和普通画面之间切换（第一次开启 VR 之后） |
| ScrollLock 或 Ctrl+Shift+B | 开关第一人称 |
| Insert 或 Ctrl+Shift+U | 切换瞄准模式 |
| PageUp 或 Ctrl+Shift+G | 转头和探身都用、只用转头、只用探身 |
| PageDown 或 Ctrl+Shift+H | 绕世界竖直轴或镜头自身的竖直轴转动 |

所有按键都能在 HeadStart 里改，除了回中键和 VR 键，其他按键也可以只为某一款游戏改。如果你用手机或其他追踪器，请在它自己的应用里回中。

## 反作弊与多人游戏

**在线游玩之前，请务必阅读。**

- **Easy Anti-Cheat 和 BattlEye：** HeadStart 绝不会与它们同时运行。有些游戏可以不带反作弊启动，HeadStart 会替你这样启动。
- **在线游玩可能会被封号的游戏：** HeadStart 会先警告你。这些游戏只能离线玩，或在私人服务器上玩。
- **PunkBuster：** 开启头部追踪之前，你会看到警告。注入了头部追踪时，不要加入在线服务器。
- **Euro Truck Simulator 2 和 American Truck Simulator：** TruckersMP 可能封禁使用修改游戏的工具的玩家。HeadStart 的插件在游戏里时，绝对不要在 TruckersMP 上玩。
- **PvP：** 当 HeadStart 能判断出你正在 PvP 对局中时，会尝试关闭自己，但并不是每款游戏都能判断出来，而且它不会移除已注入的模组。

完整规则见 [docs/anti-cheat.md](../../docs/anti-cheat.md)（英文）。

本节译文尚未经母语者核对，请以下面的英文为准。
This section has not yet been checked by a native speaker. The English:

> **Please read this before you play online.**
>
> - **Easy Anti-Cheat and BattlEye:** HeadStart never runs alongside them. Some games can be started
>   without their anti-cheat, and HeadStart does that for you.
> - **Games that might ban you online:** HeadStart warns you first. Only play those offline or on
>   private servers.
> - **PunkBuster:** You get a warning before head tracking turns on. Don't join online servers with
>   head tracking injected.
> - **Euro Truck Simulator 2 and American Truck Simulator:** TruckersMP can ban players who use tools
>   that change the game. Never play on TruckersMP with HeadStart's plugin in the game.
> - **PvP:** HeadStart tries to turn itself off when it can tell you're in a PvP match, but it
>   can't tell in every game, and it does not remove the injected mod.

支持的游戏列表和其他内容，见[英文 README](../../README.md)。
