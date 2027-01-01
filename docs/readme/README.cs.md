# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart přidává do her na PC head tracking. [3D](../3d.md) a [VR](../vr.md) teď podporuje 72 her, brzy je budou podporovat všechny. **VR nepodporuje pohybové ovládání.** Rozhlížíš se hlavou, pohybuješ se a míříš jako obvykle myší a klávesnicí nebo gamepadem.

<p align="center"><b>Stáhnout HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Stáhnout HeadStart pro Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Stáhnout HeadStart pro Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Stáhnout HeadStart pro Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Stáhnout HeadStart pro Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 s head trackingem"></p>

Zapni **3D displej** nebo **VR headset** a uvidíš, které hry daný režim podporují. Pro 3D vyber v nastavení typ displeje. Pro VR nastav software headsetu jako běhové prostředí OpenXR. Přímo ve hře sleduje pohyb hlavy headset, takže webkameru nepotřebuješ.

Na sledování hlavy u monitoru ti stačí webkamera. Vyber si v HeadStartu jednu ze [138 podporovaných her](../../README.md#supported-games),
spusť ji a rozhlížej se. HeadStart nemění žádné soubory her.
Výjimkou jsou Euro Truck Simulator 2 a American Truck Simulator: když hru spustíš, HeadStart vloží
do složky hry malý plugin a napojí na něj řádky head trackingu v jejích souborech s ovládáním. Po
zavření hry obojí zase vrátí zpět.
Už máš head tracker?
Můžeš použít ten, pokud je kompatibilní s [OpenTrackem](https://github.com/opentrack/opentrack).

Běží na Windows a [na Linuxu](../../README.md#linux) u her, které hraješ přes Proton.

## Jak začít

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="Stránka Hry v HeadStartu"></p>

1. [Stáhni si HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), nainstaluj ho a otevři.
2. Na stránce **Tracker** vyber **Webkamera** a stiskni Spustit. Zelený rámeček kolem hlavy znamená,
   že tě vidí. Používáš něco jiného? Nasměruj to na adresu a port uvedené na té stránce.
3. Podívej se na obrazovku a vteřinu nebo dvě nehýbej hlavou. Tím se nastaví střed webkamery. Znovu
   ho nastavíš kdykoli klávesou Delete.
4. Na stránce **Hry** klikni na hru a ta se spustí.

Hry můžeš spouštět i jako obvykle. Vlevo nahoře v okně zapni **Automatický head tracking**, nech
HeadStart v oznamovací oblasti a ten zapne head tracking, když se přepneš do podporované hry.

Nemáš webkameru? [Headcam](https://headcam.app) je moje bezplatná aplikace, která udělá head tracker z mobilu nebo tabletu.

## Klávesy

| Klávesy | Co dělají |
|---|---|
| End nebo Ctrl+Shift+Y | Zapnout nebo vypnout head tracking |
| Delete nebo Ctrl+Shift+R | Vycentrovat webkameru |
| Home nebo Ctrl+Shift+V | Přepnout mezi VR a běžným obrazem, jakmile jednou zapneš VR |
| ScrollLock nebo Ctrl+Shift+B | Zapnout nebo vypnout pohled z první osoby |
| Insert nebo Ctrl+Shift+U | Změnit režim míření |
| PageUp nebo Ctrl+Shift+G | Otáčení i vyklánění, jen otáčení, nebo jen vyklánění |
| PageDown nebo Ctrl+Shift+H | Otáčet kolem svislé osy světa, nebo vlastní osy kamery |

Všechny si můžeš v HeadStartu změnit, a kromě kláves pro vycentrování a VR i jen pro jednu hru. Pokud
používáš mobil nebo jiný tracker, centruj v jeho vlastní aplikaci.

## Anti-cheat a multiplayer

**Než začneš hrát online, přečti si tohle.**

- **Easy Anti-Cheat a BattlEye:** HeadStart nikdy neběží zároveň s nimi. Některé hry jde spustit bez
  jejich anti-cheatu a HeadStart to udělá za tebe.
- **Hry, které ti online můžou dát ban:** HeadStart tě nejdřív varuje. Hraj je jen offline nebo na
  soukromých serverech.
- **PunkBuster:** Než se head tracking zapne, dostaneš varování. S head trackingem načteným ve hře se
  nepřipojuj na online servery.
- **Euro Truck Simulator 2 a American Truck Simulator:** TruckersMP může dát ban hráčům, kteří
  používají nástroje měnící hru. Nikdy nehraj na TruckersMP, když je plugin HeadStartu ve hře.
- **PvP:** HeadStart se snaží vypnout, když pozná, že jsi v PvP zápase, ale nepozná to v každé hře
  a načtený mod ze hry neodstraní.

Úplná pravidla (anglicky) jsou v [docs/anti-cheat.md](../../docs/anti-cheat.md).

*Tento překlad zatím nezkontroloval rodilý mluvčí. / This translation has not yet been checked by a
native speaker.*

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

Seznam her a všechno ostatní najdeš v [anglickém README](../../README.md).
