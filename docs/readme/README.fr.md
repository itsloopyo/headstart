# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart ajoute le head tracking aux jeux PC. Pour le moment, 73 jeux prennent en charge la [3D](../3d.md) et la [VR](../vr.md). Ce sera bientôt le cas de tous les jeux de la liste. **La VR ne prend pas en charge les commandes par mouvements.** Regardez autour de vous en tournant la tête. Pour vous déplacer et viser, gardez le clavier et la souris ou la manette.

<p align="center"><b>Télécharger HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Télécharger HeadStart pour Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Télécharger HeadStart pour Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Télécharger HeadStart pour Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Télécharger HeadStart pour Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 avec le head tracking"></p>

Activez **Écran 3D** ou **Casque VR** pour voir les jeux compatibles avec ce mode. Pour la 3D, choisissez le type d’écran dans les paramètres. Pour la VR, définissez le logiciel du casque comme environnement d’exécution OpenXR. Dans le jeu, le casque suit les mouvements de votre tête sans webcam.

Pour le head tracking sur un écran classique, une webcam suffit. Choisissez l'un des [138 jeux pris en charge](../../README.md#supported-games)
dans HeadStart, lancez-le et regardez autour de vous. HeadStart ne modifie aucun fichier de jeu.
Les exceptions sont Euro Truck Simulator 2 et American Truck Simulator : quand vous lancez
l'un d'eux, HeadStart place un petit plugin dans le dossier du jeu et modifie les lignes de head tracking
de ses fichiers de commandes pour qu'elles l'utilisent. Il annule les deux une fois le jeu fermé.
Vous
avez déjà un tracker ? Vous pouvez l'utiliser à la place, s'il est compatible
[OpenTrack](https://github.com/opentrack/opentrack).

Il tourne sous Windows, et [sous Linux](../../README.md#linux) pour les jeux lancés avec Proton.

## Pour commencer

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="La page Jeux de HeadStart"></p>

1. [Téléchargez HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), installez-le et
   ouvrez-le.
2. Sur la page **Tracker**, choisissez **Webcam** et cliquez sur **Démarrer**. Un cadre vert autour de
   votre tête veut dire qu'elle vous voit. Vous utilisez autre chose ? Configurez-le pour qu'il envoie vers
   l'adresse et le port indiqués sur cette page.
3. Regardez l'écran et gardez la tête immobile une seconde ou deux. Ça règle le centre de la webcam.
   Appuyez sur Delete (Suppr) pour le régler à nouveau quand vous voulez.
4. Sur la page **Jeux**, cliquez sur un jeu pour le lancer.

Vous pouvez aussi lancer vos jeux comme d'habitude. Activez **Head tracking auto** en haut à gauche de la
fenêtre, laissez HeadStart dans la zone de notification, et il active le head tracking quand vous
passez sur un jeu pris en charge.

Pas de webcam ? [Headcam](https://headcam.app) est mon appli gratuite qui transforme votre téléphone ou votre tablette
en tracker.

## Touches

| Touches | Effet |
|---|---|
| End ou Ctrl+Shift+Y | Activer ou désactiver le head tracking |
| Delete ou Ctrl+Shift+R | Recentrer la webcam |
| Home ou Ctrl+Shift+V | Basculer entre la VR et l'affichage normal, une fois la VR activée une première fois |
| ScrollLock ou Ctrl+Shift+B | Activer ou désactiver la première personne |
| Insert ou Ctrl+Shift+U | Changer le mode de visée |
| PageUp ou Ctrl+Shift+G | Tourner et se pencher, seulement tourner ou seulement se pencher |
| PageDown ou Ctrl+Shift+H | Tourner autour de l'axe vertical du monde ou de celui de la caméra |

Sur un clavier français : End = Fin, Delete = Suppr, Home = Origine, ScrollLock = Arrêt défil, Insert = Inser,
PageUp = Page précédente, PageDown = Page suivante, Shift = Maj.

Vous pouvez toutes les changer dans HeadStart et, sauf les touches de recentrage et VR, aussi pour un
seul jeu. Si vous utilisez un téléphone ou un autre tracker, recentrez dans sa propre appli.

## Anti-triche et multijoueur

**Lisez ceci avant de jouer en ligne, s'il vous plaît.**

- **Easy Anti-Cheat et BattlEye :** HeadStart ne tourne jamais en même temps qu'eux. Certains jeux
  peuvent être lancés sans leur anti-triche, et HeadStart le fait pour vous.
- **Jeux qui pourraient vous bannir en ligne :** HeadStart vous avertit d'abord. Jouez-y uniquement
  hors ligne ou sur des serveurs privés.
- **PunkBuster :** un avertissement s'affiche avant l'activation du head tracking. Ne rejoignez aucun
  serveur en ligne avec le head tracking injecté.
- **Euro Truck Simulator 2 et American Truck Simulator :** TruckersMP peut bannir les joueurs qui
  utilisent des outils modifiant le jeu. Ne jouez jamais sur TruckersMP avec le plugin de HeadStart
  dans le jeu.
- **PvP :** HeadStart essaie de se désactiver quand il détecte que vous êtes dans un match PvP, mais
  il ne peut pas le détecter dans tous les jeux, et il ne retire pas le mod injecté.

Les règles complètes (en anglais) sont dans [docs/anti-cheat.md](../../docs/anti-cheat.md).

*Cette traduction n'a pas encore été vérifiée par une personne de langue maternelle française. / This
translation has not yet been checked by a native speaker.*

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

La liste des jeux et tout le reste se trouvent dans le [README en anglais](../../README.md).
