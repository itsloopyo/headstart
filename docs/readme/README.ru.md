# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart добавляет трекинг головы в игры на ПК. Пока [3D](../3d.md) и [VR](../vr.md) доступны в 72 играх, а скоро будут доступны во всех играх из списка. **В VR нет управления жестами или контроллерами движения.** Осматривайтесь, поворачивая голову. Для передвижения и прицеливания используйте мышь и клавиатуру или геймпад, как обычно.

<p align="center"><b>Скачать HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Скачать HeadStart для Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Скачать HeadStart для Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Скачать HeadStart для Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Скачать HeadStart для Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 с трекингом головы"></p>

Включите «3D-экран» или «VR-шлем», чтобы увидеть игры с поддержкой этого режима. Для 3D выберите тип экрана в настройках. Для VR задайте ПО шлема как среду выполнения OpenXR. Внутри игры шлем сам отслеживает движения головы, веб-камера не нужна.

Для трекинга головы у монитора достаточно веб-камеры. Выберите в HeadStart одну из
[138 поддерживаемых игр](../../README.md#supported-games), запустите её и осматривайтесь. Файлы игр
HeadStart не меняет.
Исключения - Euro Truck Simulator 2 и American Truck Simulator: когда вы запускаете игру,
HeadStart кладёт в папку игры небольшой плагин и меняет строки трекинга головы в её файлах
управления, чтобы они его использовали. После закрытия игры он отменяет и то и другое.
Если у вас уже есть трекер головы, подойдёт любой, совместимый с
[OpenTrack](https://github.com/opentrack/opentrack).

Работает на Windows, а также [на Linux](../../README.md#linux) с играми, которые запускаются через
Proton.

## С чего начать

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="Страница «Игры» в HeadStart"></p>

1. [Скачайте HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), установите и откройте.
2. На странице **Трекер** выберите **Веб-камера** и нажмите «Старт». Зелёная рамка вокруг головы
   значит, что камера вас видит. Другой трекер? Укажите в нём адрес и порт с этой страницы.
3. Посмотрите на экран и секунду-две не двигайте головой. Так задаётся центр для веб-камеры. Задать
   его заново можно в любой момент клавишей Delete.
4. На странице **Игры** нажмите на игру, чтобы запустить её.

Можно запускать игры и как обычно. Включите **Автотрекинг головы** слева вверху окна, оставьте HeadStart в
трее, и он сам включит трекинг головы, когда вы переключитесь на поддерживаемую игру.

Нет веб-камеры? [Headcam](https://headcam.app) - моё бесплатное приложение, которое превращает
телефон или планшет в трекер головы.

## Клавиши

| Клавиши | Что делают |
|---|---|
| End или Ctrl+Shift+Y | Включить или выключить трекинг головы |
| Delete или Ctrl+Shift+R | Центрировать веб-камеру |
| Home или Ctrl+Shift+V | Переключить между VR и обычным экраном, после первого включения VR |
| ScrollLock или Ctrl+Shift+B | Включить или выключить вид от первого лица |
| Insert или Ctrl+Shift+U | Сменить режим прицеливания |
| PageUp или Ctrl+Shift+G | Поворот и перемещение, только поворот или только перемещение |
| PageDown или Ctrl+Shift+H | Поворот вокруг вертикали мира или оси самой камеры |

Все клавиши можно поменять в HeadStart, а все, кроме клавиш центровки и VR, ещё и только для одной игры.
Если у вас телефон или другой трекер, центрируйте его в его собственном приложении.

## Античит и мультиплеер

**Пожалуйста, прочитайте это, прежде чем играть по сети.**

- **Easy Anti-Cheat и BattlEye:** HeadStart никогда не работает одновременно с ними. Некоторые игры
  можно запустить без античита, и HeadStart делает это за вас.
- **Игры, где вас могут забанить в онлайне:** HeadStart сначала предупредит вас. Играйте в них только
  офлайн или на приватных серверах.
- **PunkBuster:** перед включением трекинга головы вы увидите предупреждение. Не заходите на
  онлайн-серверы, если трекинг головы загружен в игру.
- **Euro Truck Simulator 2 и American Truck Simulator:** TruckersMP может забанить игроков, которые
  используют инструменты, изменяющие игру. Никогда не играйте на TruckersMP, пока плагин HeadStart
  находится в игре.
- **PvP:** HeadStart старается отключиться, когда может определить, что вы в PvP-матче, но определить
  это он может не в каждой игре, и загруженный в игру мод он при этом не убирает.

Полные правила (на английском): [docs/anti-cheat.md](../../docs/anti-cheat.md).

Этот перевод ещё не проверил носитель языка. Ниже английский оригинал.
(This translation has not yet been checked by a native speaker. The English original:)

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

Список игр и всё остальное - в [английском README](../../README.md).
