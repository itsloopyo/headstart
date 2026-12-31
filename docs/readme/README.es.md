# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart añade head tracking a juegos de PC. Por ahora, 72 juegos admiten [3D](../3d.md) y [VR](../vr.md). Pronto los admitirán todos. **La VR no admite controles de movimiento.** Mira a tu alrededor con la cabeza y usa el teclado y el mouse o el gamepad para moverte y apuntar como siempre.

<p align="center"><b>Descargar HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Descargar HeadStart para Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Descargar HeadStart para Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Descargar HeadStart para Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Descargar HeadStart para Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 con head tracking"></p>

Activa **Pantalla 3D** o **Visor de VR** para ver los juegos compatibles con ese modo. Para jugar en 3D, elige el tipo de pantalla en los ajustes. Para VR, configura el software del visor como entorno de ejecución de OpenXR. Dentro del juego, el visor sigue tu cabeza sin necesidad de webcam.

Para usar el head tracking en un monitor basta con una webcam. Elige en HeadStart uno de los
[138 juegos compatibles](../../README.md#supported-games), inícialo y mira a tu alrededor. HeadStart
no modifica ningún archivo de los juegos.
Las excepciones son Euro Truck Simulator 2 y American Truck Simulator: cuando inicias uno,
HeadStart pone un pequeño plugin en la carpeta del juego y cambia las líneas de head tracking de sus
archivos de controles para que lo usen. Después de que cierres el juego, deshace ambas cosas.
¿Ya tienes un head tracker? Puedes usarlo, siempre que
sea compatible con [OpenTrack](https://github.com/opentrack/opentrack).

Funciona en Windows, y [en Linux](../../README.md#linux) con los juegos que abres con Proton.

## Primeros pasos

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="La página “Juegos” de HeadStart"></p>

1. [Descarga HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), instálalo y ábrelo.
2. En la página **Tracker**, elige **Webcam** y presiona **Iniciar**. Un recuadro verde alrededor de
   tu cabeza significa que te ve. ¿Usas otra cosa? Haz que envíe a la dirección y el puerto que
   aparecen en esa página.
3. Mira la pantalla y no muevas la cabeza durante uno o dos segundos. Así se fija el centro de la
   webcam. Presiona Delete (Supr) para volver a fijarlo cuando quieras.
4. En la página **Juegos**, haz clic en un juego para iniciarlo.

También puedes iniciar los juegos como siempre. Activa **Head tracking automático** en la parte superior
izquierda de la ventana, deja HeadStart en la bandeja, y activará el head tracking cuando cambies a
un juego compatible.

¿No tienes webcam? [Headcam](https://headcam.app) es mi app gratuita que convierte tu teléfono o tableta en un
head tracker.

## Teclas

| Teclas | Qué hacen |
|---|---|
| End o Ctrl+Shift+Y | Activar o desactivar el head tracking |
| Delete o Ctrl+Shift+R | Recentrar la webcam |
| Home o Ctrl+Shift+V | Cambiar entre la VR y la pantalla normal, una vez que hayas activado la VR |
| ScrollLock o Ctrl+Shift+B | Activar o desactivar la primera persona |
| Insert o Ctrl+Shift+U | Cambiar el modo de apuntado |
| PageUp o Ctrl+Shift+G | Girar e inclinarte, solo girar o solo inclinarte |
| PageDown o Ctrl+Shift+H | Girar sobre el eje vertical del mundo o el de la cámara |

En un teclado en español: End = Fin, Delete = Supr, Home = Inicio, ScrollLock = Bloq Despl, Insert = Insert,
PageUp = Re Pág, PageDown = Av Pág, Shift = Mayús.

Puedes cambiarlas todas en HeadStart y, menos la de recentrar y la de VR, también para un solo juego. Si
usas un teléfono u otro tracker, recentra en su propia app.

## Anti-cheat y multijugador

**Lee esto antes de jugar online, por favor.**

- **Easy Anti-Cheat y BattlEye:** HeadStart nunca se ejecuta junto a ellos. Algunos juegos se pueden
  iniciar sin su anti-cheat, y HeadStart lo hace por ti.
- **Juegos que podrían banearte online:** HeadStart te advierte antes. Juégalos únicamente sin conexión o
  en servidores privados.
- **PunkBuster:** recibes una advertencia antes de que se active el head tracking. No entres en
  servidores online con el head tracking inyectado.
- **Euro Truck Simulator 2 y American Truck Simulator:** TruckersMP puede banear a los jugadores que
  usan herramientas que modifican el juego. Nunca juegues en TruckersMP con el plugin de HeadStart
  en el juego.
- **PvP:** HeadStart intenta desactivarse cuando puede detectar que estás en una partida PvP, pero
  no puede detectarlo en todos los juegos, y no quita el mod inyectado.

Las reglas completas están (en inglés) en [docs/anti-cheat.md](../../docs/anti-cheat.md).

*Esta traducción todavía no la ha revisado un hablante nativo. / This translation has not yet been
checked by a native speaker.*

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

La lista de juegos y todo lo demás está en el [README en inglés](../../README.md).
