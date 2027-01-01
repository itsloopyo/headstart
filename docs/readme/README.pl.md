# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart dodaje śledzenie ruchów głowy do gier na PC. Na razie 73 gry obsługują [3D](../3d.md) i [VR](../vr.md). Wkrótce obsłużą je wszystkie gry z listy. **W VR nie ma sterowania ruchowego.** Rozglądasz się głową, a do poruszania się i celowania używasz jak zwykle myszy i klawiatury lub pada.

<p align="center"><b>Pobierz HeadStarta</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Pobierz HeadStarta: Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Pobierz HeadStarta: Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Pobierz HeadStarta: Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Pobierz HeadStarta: Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 ze śledzeniem głowy"></p>

Włącz opcję **Ekran 3D** lub **Gogle VR**, żeby zobaczyć gry obsługujące dany tryb. Do gry w 3D wybierz typ ekranu w ustawieniach. Do VR ustaw oprogramowanie gogli jako środowisko uruchomieniowe OpenXR. W grze gogle śledzą ruchy głowy bez kamerki.

Do śledzenia głowy przy monitorze wystarczy kamerka. Wybierz w HeadStarcie jedną ze [138 obsługiwanych gier](../../README.md#supported-games),
uruchom ją i rozejrzyj się. HeadStart nie zmienia żadnych plików gier.
Wyjątkami są Euro Truck Simulator 2 i American Truck Simulator: gdy uruchomisz grę, HeadStart
umieszcza w folderze gry małą wtyczkę i zmienia wiersze śledzenia głowy w jej plikach sterowania
tak, by z niej korzystały. Po zamknięciu gry cofa jedno i drugie.
Masz już tracker? Możesz
z niego korzystać, jeśli jest zgodny z [OpenTrack](https://github.com/opentrack/opentrack).

Działa na Windows, a [na Linuksie](../../README.md#linux) z grami uruchamianymi przez Protona.

## Pierwsze kroki

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="Strona Gry w HeadStarcie"></p>

1. [Pobierz HeadStarta](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), zainstaluj go i otwórz.
2. Na stronie **Tracker** wybierz **Kamerka** i naciśnij Start. Zielona ramka wokół głowy oznacza, że
   kamerka cię widzi. Używasz czegoś innego? Ustaw w nim adres i port podane na tej stronie.
3. Spójrz na ekran i przez sekundę lub dwie nie ruszaj głową. To ustala środek kamerki. Klawiszem
   Delete możesz go w każdej chwili ustawić od nowa.
4. Na stronie **Gry** kliknij grę, żeby ją uruchomić.

Możesz też uruchamiać gry tak jak zwykle. Włącz **Autośledzenie głowy** w lewym górnym rogu okna, zostaw
HeadStarta w zasobniku, a on włączy śledzenie głowy, gdy przełączysz się do obsługiwanej gry.

Nie masz kamerki? [Headcam](https://headcam.app) to moja darmowa aplikacja, która zmienia telefon lub tablet
w tracker głowy.

## Klawisze

| Klawisze | Co robią |
|---|---|
| End lub Ctrl+Shift+Y | Włączają i wyłączają śledzenie głowy |
| Delete lub Ctrl+Shift+R | Centrują kamerkę |
| Home lub Ctrl+Shift+V | Przełączają między VR a zwykłym obrazem, gdy choć raz włączysz VR |
| ScrollLock lub Ctrl+Shift+B | Włączają i wyłączają widok z pierwszej osoby |
| Insert lub Ctrl+Shift+U | Zmieniają tryb celowania |
| PageUp lub Ctrl+Shift+G | Obrót i wychylanie, tylko obrót albo tylko wychylanie |
| PageDown lub Ctrl+Shift+H | Obrót wokół pionowej osi świata albo osi kamery |

Wszystkie możesz zmienić w HeadStarcie, a oprócz klawiszy centrowania i VR także tylko dla jednej gry.
Jeśli używasz telefonu lub innego trackera, wycentruj go w jego własnej aplikacji.

## Anti-cheat i multiplayer

**Przeczytaj to, zanim zagrasz online.**

- **Easy Anti-Cheat i BattlEye:** HeadStart nigdy nie działa razem z nimi. Niektóre gry można
  uruchomić bez anti-cheata i HeadStart robi to za ciebie.
- **Gry, które mogą cię zbanować online:** HeadStart najpierw cię ostrzega. W takie gry graj wyłącznie
  offline lub na prywatnych serwerach.
- **PunkBuster:** zanim śledzenie głowy się włączy, zobaczysz ostrzeżenie. Nie wchodź na serwery
  online ze wstrzykniętym śledzeniem głowy.
- **Euro Truck Simulator 2 i American Truck Simulator:** TruckersMP może banować graczy, którzy
  używają narzędzi zmieniających grę. Nigdy nie graj na TruckersMP, gdy wtyczka HeadStarta jest w
  grze.
- **PvP:** HeadStart próbuje się wyłączyć, gdy wykryje, że jesteś w meczu PvP, ale nie w każdej grze
  potrafi to wykryć i nie usuwa wstrzykniętego moda.

Pełne zasady są (po angielsku) w [docs/anti-cheat.md](../../docs/anti-cheat.md).

*Tego tłumaczenia nie sprawdziła jeszcze osoba, dla której polski jest językiem ojczystym. / This translation has
not yet been checked by a native speaker.*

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

Lista gier i cała reszta są w [angielskim README](../../README.md).
