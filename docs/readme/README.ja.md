# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStartはPCゲームにヘッドトラッキングを追加します。現在は72本が[3D](../3d.md)と[VR](../vr.md)に対応しており、近日中に全タイトルに対応する予定です。**VRのモーション操作には対応していません。** 頭を動かして周囲を見回し、移動や照準にはいつもどおりマウスとキーボードかゲームパッドを使います。

<p align="center"><b>HeadStartをダウンロード</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Windows版HeadStartをダウンロード"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Ubuntu, Mint (.deb)版HeadStartをダウンロード"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Fedora (.rpm)版HeadStartをダウンロード"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Linux (.tar.gz)版HeadStartをダウンロード"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="ヘッドトラッキングを使ったPortal 2"></p>

「3Dディスプレイ」または「VRヘッドセット」をオンにすると、そのモードに対応するゲームが表示されます。3Dでは設定でディスプレイの種類を選んでください。VRではヘッドセットのソフトをOpenXRランタイムに設定してください。ゲーム内ではヘッドセットが頭の動きを追うので、Webカメラは不要です。

モニターでのヘッドトラッキングにはWebカメラだけで十分です。HeadStartで[対応ゲーム138本](../../README.md#supported-games)から選んで起動し、見回してみてください。ゲームのファイルは一切変更しません。例外はEuro Truck Simulator 2とAmerican Truck Simulatorです。ゲームを起動すると、HeadStartがゲームのフォルダーに小さなプラグインを入れ、操作設定ファイルのヘッドトラッキングの行をそのプラグインを使うように変更します。ゲームを閉じたあと、どちらも元に戻します。すでにヘッドトラッカーをお持ちなら、[OpenTrack](https://github.com/opentrack/opentrack)対応のトラッカーが使えます。

Windowsで動作します。Protonで遊ぶゲームなら、[Linuxでも](../../README.md#linux)使えます。

## はじめに

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="HeadStartのゲームページ"></p>

1. [HeadStartをダウンロード](https://headstart.decoupled.cam/download/windows)（[Linux](../../README.md#linux)）し、インストールして開きます。
2. **トラッカー**ページで**Webカメラ**を選び、「開始」を押します。頭のまわりに緑の枠が出れば、認識されています。Webカメラ以外を使う場合は、このページに表示されたアドレスとポートに送信してください。
3. 画面を見て、1～2秒ほど頭を動かさずにいると、Webカメラの正面が決まります。Deleteキーを押せば、いつでも決め直せます。
4. **ゲーム**ページでゲームをクリックすると起動します。

いつもの方法でゲームを起動してもかまいません。ウィンドウ左上の**自動ヘッドトラッキング**をオンにして、HeadStartをタスクトレイに置いておけば、対応ゲームに切り替えたときにヘッドトラッキングがオンになります。

Webカメラがない場合は、スマホやタブレットがヘッドトラッカーになる作者の無料アプリ、[Headcam](https://headcam.app)をどうぞ。

## キー操作

| キー | 動作 |
|---|---|
| EndまたはCtrl+Shift+Y | ヘッドトラッキングのオン・オフ |
| DeleteまたはCtrl+Shift+R | Webカメラの正面をリセット |
| HomeまたはCtrl+Shift+V | VRと通常の画面の切り替え（VRを一度オンにした後） |
| ScrollLockまたはCtrl+Shift+B | 一人称視点のオン・オフ |
| InsertまたはCtrl+Shift+U | エイムモードの切り替え |
| PageUpまたはCtrl+Shift+G | 回転と位置、回転のみ、位置のみの切り替え |
| PageDownまたはCtrl+Shift+H | 左右に回す軸を、ワールドの垂直軸とカメラの垂直軸で切り替え |

キーはすべてHeadStartで変更できます。正面リセットとVRのキー以外は、1本のゲームだけで変えることもできます。スマホや他のトラッカーを使う場合、正面のリセットはそのアプリで行ってください。

## アンチチートとマルチプレイ

**オンラインでプレイする前に、必ずお読みください。**

- **Easy Anti-CheatとBattlEye：** HeadStartがこれらと同時に動作することは決してありません。アンチチートなしで起動できるゲームもあり、その場合はHeadStartがアンチチートなしで起動します。
- **オンラインでBANされる可能性のあるゲーム：** HeadStartが事前に警告します。これらのゲームは、オフラインかプライベートサーバーでのみプレイしてください。
- **PunkBuster：** ヘッドトラッキングがオンになる前に警告が表示されます。ヘッドトラッキングがゲームの中に読み込まれた状態で、オンラインサーバーに参加しないでください。
- **Euro Truck Simulator 2 と American Truck Simulator：** TruckersMPは、ゲームを変更するツールを使うプレイヤーをBANすることがあります。HeadStartのプラグインがゲームに入っている状態で、絶対にTruckersMPをプレイしないでください。
- **PvP：** PvPの試合中だと判別できたとき、HeadStartは自動でオフになるよう試みます。ただし、すべてのゲームで判別できるわけではなく、ゲームの中に読み込まれたMODが取り除かれるわけでもありません。

詳しいルールは[docs/anti-cheat.md](../../docs/anti-cheat.md)（英語）にあります。

この翻訳は、まだネイティブスピーカーの確認を受けていません。英語の原文は次のとおりです。
*This translation has not been checked by a native speaker yet. The English text:*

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

ゲームの一覧とその他の情報は、[英語版README](../../README.md)をご覧ください。
