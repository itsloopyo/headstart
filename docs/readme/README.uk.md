# HeadStart

[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)

HeadStart додає трекінг голови в ігри на ПК. Поки що [3D](../3d.md) і [VR](../vr.md) доступні в 72 іграх, а незабаром будуть доступні в усіх іграх зі списку. **У VR немає керування рухами рук.** Роззирайтеся, повертаючи голову. Для пересування та прицілювання користуйтеся мишею й клавіатурою або геймпадом, як завжди.

<p align="center"><b>Завантажити HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Завантажити HeadStart для Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Завантажити HeadStart для Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Завантажити HeadStart для Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Завантажити HeadStart для Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 із трекінгом голови"></p>

Увімкніть «3D-екран» або «VR-шолом», щоб побачити ігри, які підтримують цей режим. Для 3D виберіть тип екрана в налаштуваннях. Для VR встановіть програму шолома як середовище виконання OpenXR. Усередині гри шолом відстежує рухи голови без вебкамери.

Для трекінгу голови перед монітором достатньо вебкамери. Виберіть у HeadStart одну зі
[138 підтримуваних ігор](../../README.md#supported-games), запустіть її та роззирайтеся. HeadStart не
змінює файлів гри.
Винятки - Euro Truck Simulator 2 та American Truck Simulator: коли ви запускаєте гру, HeadStart
кладе в теку гри невеликий плагін і змінює рядки трекінгу голови в її файлах керування, щоб вони
його використовували. Після закриття гри він скасовує і те, і те.
Уже маєте трекер голови? Можна користуватися ним, якщо він сумісний з
[OpenTrack](https://github.com/opentrack/opentrack).

Працює на Windows, а також [на Linux](../../README.md#linux) для ігор, які ви запускаєте через Proton.

## З чого почати

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="Сторінка «Ігри» в HeadStart"></p>

1. [Завантажте HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), встановіть і відкрийте.
2. На сторінці **Трекер** виберіть **Вебкамера** й натисніть «Запустити». Зелена рамка навколо голови
   означає, що вебкамера вас бачить. Маєте щось інше? Надсилайте дані на адресу й порт, указані на цій
   сторінці.
3. Дивіться на екран і секунду-дві не рухайте головою. Так вебкамера визначить центр. Щоб задати його
   знову, будь-коли натисніть Delete.
4. На сторінці **Ігри** клацніть гру, щоб її запустити.

Можна запускати ігри й так, як ви звикли. Увімкніть **Автотрекінг голови** вгорі ліворуч у вікні, лишіть
HeadStart у треї, і він увімкне трекінг голови, коли ви перемкнетеся на підтримувану гру.

Немає вебкамери? [Headcam](https://headcam.app) - мій безплатний застосунок, який перетворює телефон або планшет
на трекер голови.

## Клавіші

| Клавіші | Що роблять |
|---|---|
| End або Ctrl+Shift+Y | Увімкнути або вимкнути трекінг голови |
| Delete або Ctrl+Shift+R | Центрувати вебкамеру |
| Home або Ctrl+Shift+V | Перемкнути між VR і звичайним екраном, після першого ввімкнення VR |
| ScrollLock або Ctrl+Shift+B | Увімкнути або вимкнути вигляд від першої особи |
| Insert або Ctrl+Shift+U | Змінити режим прицілювання |
| PageUp або Ctrl+Shift+G | Поворот і нахил, лише поворот або лише нахил |
| PageDown або Ctrl+Shift+H | Повертати навколо вертикальної осі світу або самої камери |

Усі клавіші можна змінити в HeadStart, а всі, крім клавіш центрування та VR, ще й лише для однієї гри.
Якщо у вас телефон чи інший трекер, центруйте його у власній програмі.

## Античит і мультиплеєр

**Будь ласка, прочитайте це, перш ніж грати онлайн.**

- **Easy Anti-Cheat і BattlEye:** HeadStart ніколи не працює разом із ними. Деякі ігри можна запустити
  без їхнього античита, і HeadStart робить це за вас.
- **Ігри, де можуть забанити онлайн:** HeadStart спершу попередить. Грайте в них лише офлайн або на
  приватних серверах.
- **PunkBuster:** Перш ніж увімкнеться трекінг голови, ви побачите попередження. Не заходьте на
  онлайн-сервери, коли в гру завантажено трекінг голови.
- **Euro Truck Simulator 2 та American Truck Simulator:** TruckersMP може забанити гравців, які
  користуються інструментами, що змінюють гру. Ніколи не грайте на TruckersMP, поки плагін HeadStart
  перебуває в грі.
- **PvP:** HeadStart намагається вимкнутися, коли може визначити, що ви в PvP-матчі, але
  визначити це він може не в кожній грі, і вже завантажений у гру мод він не прибирає.

Повні правила: [docs/anti-cheat.md](../../docs/anti-cheat.md) (англійською).

Цей переклад ще не перевірив носій мови. / This translation has not yet been checked by a native speaker.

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

Список ігор і все інше дивіться в [англійському README](../../README.md).
