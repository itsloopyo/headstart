# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart aggiunge l’head tracking ai giochi per PC. Per ora 72 giochi supportano il [3D](../3d.md) e la [VR](../vr.md). Presto li supporteranno tutti. **La VR non supporta i comandi di movimento.** Guardati intorno girando la testa. Per muoverti e mirare usa come sempre mouse e tastiera o gamepad.

<p align="center"><b>Scarica HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Scarica HeadStart per Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Scarica HeadStart per Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Scarica HeadStart per Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Scarica HeadStart per Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 con l'head tracking"></p>

Attiva **Schermo 3D** o **Visore VR** per vedere i giochi compatibili con quella modalità. Per il 3D scegli il tipo di schermo nelle impostazioni. Per la VR imposta il software del visore come runtime OpenXR. Quando sei dentro il gioco, il visore rileva i movimenti della testa senza webcam.

Per l'head tracking sul monitor basta una webcam. Scegli uno dei [138 giochi supportati](../../README.md#supported-games) in
HeadStart, avvialo e guardati intorno. HeadStart non modifica nessun file dei giochi.
Le eccezioni sono Euro Truck Simulator 2 e American Truck Simulator: quando ne avvii uno, HeadStart
mette un piccolo plugin nella cartella del gioco e modifica le righe dell'head tracking nei suoi
file dei comandi perché lo usino. Dopo che hai chiuso il gioco, annulla entrambe le cose.
Hai già un head
tracker? Puoi usare quello, purché sia compatibile con
[OpenTrack](https://github.com/opentrack/opentrack).

Gira su Windows e, per i giochi che usi con Proton, anche [su Linux](../../README.md#linux).

## Per iniziare

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="La pagina Giochi di HeadStart"></p>

1. [Scarica HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), installalo e aprilo.
2. Nella pagina **Tracker**, scegli **Webcam** e premi Avvia. Un riquadro verde attorno alla testa
   vuol dire che ti vede. Usi qualcos'altro? Fallo inviare all'indirizzo e alla porta indicati in
   quella pagina.
3. Guarda lo schermo e tieni ferma la testa per un secondo o due. Così imposti il centro della
   webcam. Premi Delete (Canc) per reimpostarlo quando vuoi.
4. Nella pagina **Giochi**, fai clic su un gioco per avviarlo.

Puoi anche avviare i giochi come fai di solito. Accendi **Head tracking automatico** in alto a sinistra
nella finestra, lascia HeadStart nell'area di notifica, e l'head tracking si attiva quando passi a un
gioco supportato.

Non hai una webcam? [Headcam](https://headcam.app) è la mia app gratuita che trasforma il telefono o il tablet in
un head tracker.

## Tasti

| Tasti | Cosa fanno |
|---|---|
| End (Fine) o Ctrl+Shift+Y | Attiva o disattiva l'head tracking |
| Delete (Canc) o Ctrl+Shift+R | Ricentra la webcam |
| Home o Ctrl+Shift+V | Passa dalla VR allo schermo normale e viceversa, dopo aver attivato la VR una volta |
| ScrollLock (Bloc Scorr) o Ctrl+Shift+B | Attiva o disattiva la prima persona |
| Insert (Ins) o Ctrl+Shift+U | Cambia la modalità di mira |
| PageUp (Pag su) o Ctrl+Shift+G | Girarsi e sporgersi, solo girarsi o solo sporgersi |
| PageDown (Pag giù) o Ctrl+Shift+H | Ruota attorno all'asse verticale del mondo o a quello della telecamera |

Puoi cambiarli tutti in HeadStart e, tranne quelli per ricentrare e per la VR, anche per un solo gioco.
Se usi il telefono o un altro tracker, ricentra dalla sua app.

## Anti-cheat e multigiocatore

**Leggi questa parte prima di giocare online.**

- **Easy Anti-Cheat e BattlEye:** HeadStart non gira mai insieme a loro. Alcuni giochi si possono
  avviare senza il loro anti-cheat, e HeadStart lo fa per te.
- **Giochi che potrebbero bannarti online:** HeadStart prima ti avvisa. Giocaci solo offline o su
  server privati.
- **PunkBuster:** ricevi un avviso prima che l'head tracking si attivi. Non entrare in server online
  con l'head tracking iniettato.
- **Euro Truck Simulator 2 e American Truck Simulator:** TruckersMP può bannare chi usa strumenti
  che modificano il gioco. Non giocare mai su TruckersMP con il plugin di HeadStart nel gioco.
- **PvP:** HeadStart cerca di disattivarsi quando riesce a capire che sei in una partita PvP, ma non
  ci riesce in tutti i giochi, e non rimuove la mod iniettata.

Le regole complete sono in [docs/anti-cheat.md](../../docs/anti-cheat.md) (in inglese).

Questa traduzione non è ancora stata controllata da un madrelingua. Ecco il testo inglese.
*This translation has not yet been checked by a native speaker. The English text:*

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

L'elenco dei giochi e tutto il resto sono nel [README in inglese](../../README.md).
