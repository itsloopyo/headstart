# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart bringt Headtracking in PC-Spiele. Aktuell unterstützen 73 Spiele [3D](../3d.md) und [VR](../vr.md), bald sollen es alle sein. **VR hat keine Bewegungssteuerung.** Du schaust dich mit dem Kopf um. Für Bewegung und Zielen nutzt du wie gewohnt Maus und Tastatur oder ein Gamepad.

<p align="center"><b>HeadStart herunterladen</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="HeadStart für Windows herunterladen"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="HeadStart für Ubuntu, Mint (.deb) herunterladen"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="HeadStart für Fedora (.rpm) herunterladen"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="HeadStart für Linux (.tar.gz) herunterladen"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 mit Headtracking"></p>

Schalte „3D-Display“ oder „VR-Headset“ ein, um die passenden Spiele zu sehen. Wähle für 3D den Anzeigetyp in den Einstellungen. Lege für VR die Headset-Software als OpenXR-Laufzeit fest. Im Spiel übernimmt das Headset das Headtracking. Du brauchst dafür keine Webcam.

Für Headtracking am Monitor reicht eine Webcam. Such dir in HeadStart eins der
[138 unterstützten Spiele](../../README.md#supported-games) aus, starte es und schau dich um.
HeadStart ändert keine Spieldateien.
Ausnahmen sind Euro Truck Simulator 2 und American Truck Simulator: Wenn du eines davon startest,
legt HeadStart ein kleines Plugin in den Spielordner und stellt die Headtracking-Zeilen in den
Steuerungsdateien des Spiels darauf ein. Nachdem du das Spiel geschlossen hast, macht es beides
wieder rückgängig.
Du hast schon einen Headtracker? Dann nimm einfach den,
solange er mit [OpenTrack](https://github.com/opentrack/opentrack) kompatibel ist.

Es läuft unter Windows und, für Spiele, die du über Proton spielst,
[auch unter Linux](../../README.md#linux).

## Erste Schritte

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="Die Seite „Spiele“ in HeadStart"></p>

1. [Lade HeadStart herunter](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), installiere
   und öffne es.
2. Wähle auf der Seite **Tracker** die **Webcam** und drücke auf **Starten**. Ein grüner Rahmen um
   deinen Kopf heißt, dass sie dich sieht. Du nutzt etwas anderes? Dann lass es an die Adresse und
   den Port senden, die auf der Seite stehen.
3. Schau auf den Bildschirm und halte den Kopf ein, zwei Sekunden still. Das legt die Mitte für die
   Webcam fest. Mit Delete (Entf) kannst du sie jederzeit neu festlegen.
4. Klicke auf der Seite **Spiele** auf ein Spiel, um es zu starten.

Du kannst Spiele auch wie gewohnt starten. Schalte oben links im Fenster **Auto-Headtracking** ein und
lass HeadStart im Tray laufen. Es schaltet Headtracking ein, sobald du zu einem unterstützten Spiel
wechselst.

Keine Webcam? [Headcam](https://headcam.app) ist meine kostenlose App, die dein Handy oder Tablet zum
Headtracker macht.

## Tasten

| Tasten | Was sie machen |
|---|---|
| End oder Ctrl+Shift+Y | Headtracking ein- oder ausschalten |
| Delete oder Ctrl+Shift+R | Webcam neu zentrieren |
| Home oder Ctrl+Shift+V | Zwischen VR und normalem Bild wechseln, sobald du VR einmal eingeschaltet hast |
| ScrollLock oder Ctrl+Shift+B | Egoperspektive ein- oder ausschalten |
| Insert oder Ctrl+Shift+U | Zielmodus wechseln |
| PageUp oder Ctrl+Shift+G | Drehen und lehnen, nur drehen oder nur lehnen |
| PageDown oder Ctrl+Shift+H | Um die Hochachse der Welt oder die der Kamera drehen |

Auf deutschen Tastaturen heißen sie so: End = Ende, Delete = Entf, Home = Pos1,
ScrollLock = Rollen, Insert = Einfg, PageUp = Bild auf, PageDown = Bild ab, Ctrl = Strg, Shift = Umschalt.

Du kannst alle in HeadStart ändern und, bis auf die Tasten zum Neuzentrieren und für VR, auch nur für
ein Spiel. Wenn du ein Handy oder einen anderen Tracker nutzt, zentriere in dessen eigener App neu.

## Anti-Cheat und Multiplayer

**Bitte lies das, bevor du online spielst.**

- **Easy Anti-Cheat und BattlEye:** HeadStart läuft nie zusammen mit ihnen. Manche Spiele lassen
  sich ohne ihr Anti-Cheat starten, und HeadStart macht das für dich.
- **Spiele, die dich online bannen könnten:** HeadStart warnt dich vorher. Spiele sie nur offline
  oder auf privaten Servern.
- **PunkBuster:** Du bekommst eine Warnung, bevor Headtracking eingeschaltet wird. Geh nicht auf
  Online-Server, wenn Headtracking injiziert ist.
- **Euro Truck Simulator 2 und American Truck Simulator:** TruckersMP kann Spieler sperren, die
  Tools benutzen, die das Spiel verändern. Spiel niemals auf TruckersMP, während das Plugin von
  HeadStart im Spiel ist.
- **PvP:** HeadStart versucht sich auszuschalten, wenn es erkennt, dass du in einem PvP-Match bist.
  Es erkennt das aber nicht in jedem Spiel, und die injizierte Mod wird dabei nicht entfernt.

Die vollständigen Regeln stehen (auf Englisch) in [docs/anti-cheat.md](../../docs/anti-cheat.md).

*Diese Übersetzung wurde noch nicht von einem Muttersprachler geprüft. / This translation has not
yet been checked by a native speaker.*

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

Die Spieleliste und alles Weitere findest du im [englischen README](../../README.md).
