# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart 為 PC 遊戲加入頭部追蹤功能。目前有 72 款遊戲支援 [3D](../3d.md) 和 [VR](../vr.md)，很快就會支援清單中的所有遊戲。**VR 不支援體感操作。** 轉頭就能環顧四周，移動和瞄準照常用滑鼠和鍵盤或手把。

<p align="center"><b>下載 HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="下載 Windows 版 HeadStart"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="下載 Ubuntu, Mint (.deb) 版 HeadStart"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="下載 Fedora (.rpm) 版 HeadStart"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="下載 Linux (.tar.gz) 版 HeadStart"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 開啟頭部追蹤的畫面"></p>

開啟「3D 顯示器」或「VR 頭戴裝置」，就能看到支援該模式的遊戲。玩 3D 時，請在設定中選擇顯示器類型。玩 VR 時，請將頭戴裝置的軟體設為 OpenXR 執行階段。進入遊戲世界後，頭戴裝置會追蹤頭部動作，不需要視訊鏡頭。

在一般螢幕上使用頭部追蹤，只需要一個視訊鏡頭。在 HeadStart 挑一款[支援的遊戲（共 138 款）](../../README.md#supported-games)，啟動它，然後轉頭看看四周。HeadStart 不會更改任何遊戲檔案。例外是 Euro Truck Simulator 2 和 American Truck Simulator：你啟動遊戲時，HeadStart 會在遊戲資料夾裡放入一個小外掛程式，並修改遊戲操作設定檔裡的頭部追蹤行，讓它們使用這個外掛程式。你關閉遊戲後，它會把兩者都還原。已經有頭部追蹤器了嗎？只要相容 [OpenTrack](https://github.com/opentrack/opentrack)，就能直接拿來用。

HeadStart 支援 Windows。用 Proton 玩的遊戲，[在 Linux 上](../../README.md#linux)也能用。

## 開始使用

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="HeadStart 的「遊戲」頁面"></p>

1. [下載 HeadStart](https://headstart.decoupled.cam/download/windows)（[Linux](../../README.md#linux)），安裝並開啟。
2. 在**追蹤器**頁面選**視訊鏡頭**，按「啟動」。看到綠框圍住你的頭，就代表它看得到你。用別的追蹤器嗎？讓它傳送到那個頁面顯示的位址和連接埠。
3. 看著螢幕，頭保持一兩秒不動，視訊鏡頭的中心點就設好了。隨時可以按 Delete 重新設定。
4. 在**遊戲**頁面點一款遊戲，就能啟動。

你也可以照平常的方式啟動遊戲。開啟視窗左上角的**自動頭部追蹤**，讓 HeadStart 留在系統匣，當你切換到支援的遊戲時，它就會開啟頭部追蹤。

沒有視訊鏡頭？[Headcam](https://headcam.app) 是我做的免費 App，能把手機或平板變成頭部追蹤器。

## 按鍵

| 按鍵 | 功能 |
|---|---|
| End 或 Ctrl+Shift+Y | 開關頭部追蹤 |
| Delete 或 Ctrl+Shift+R | 重新置中視訊鏡頭 |
| Home 或 Ctrl+Shift+V | 在 VR 和一般畫面之間切換（第一次開啟 VR 之後） |
| ScrollLock 或 Ctrl+Shift+B | 開關第一人稱 |
| Insert 或 Ctrl+Shift+U | 切換瞄準模式 |
| PageUp 或 Ctrl+Shift+G | 轉頭加傾身、只轉頭，或只傾身 |
| PageDown 或 Ctrl+Shift+H | 繞世界的垂直軸，或繞鏡頭自己的垂直軸轉動 |

所有按鍵都能在 HeadStart 裡更改，除了重新置中鍵和 VR 鍵，其他按鍵也可以只為某一款遊戲更改。如果你用手機或其他追蹤器，請在它自己的 App 裡重新置中。

## 反作弊與多人遊戲

**上線玩之前，請先讀完這段。**

- **Easy Anti-Cheat 和 BattlEye：** HeadStart 絕不會和它們同時執行。有些遊戲可以在不執行反作弊的情況下啟動，HeadStart 會幫你這麼做。
- **上線可能會被停權 (ban) 的遊戲：** HeadStart 會先警告你。這些遊戲只能離線玩，或在私人伺服器玩。
- **PunkBuster：** 開啟頭部追蹤前，你會看到警告。注入頭部追蹤後，不要加入線上伺服器。
- **Euro Truck Simulator 2 和 American Truck Simulator：** TruckersMP 可能封鎖使用會更動遊戲的工具的玩家。HeadStart 的外掛程式在遊戲裡時，絕對不要在 TruckersMP 上玩。
- **PvP：** HeadStart 如果能判斷你在 PvP 對戰中，會試著關閉自己，但不是每款遊戲都判斷得出來，而且它不會移除已注入的模組。

完整規則在 [docs/anti-cheat.md](../../docs/anti-cheat.md)（英文）。

這段翻譯還沒有經過母語人士檢查。
This translation has not yet been checked by a native speaker.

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

遊戲清單和其他內容請看[英文版 README](../../README.md)。
