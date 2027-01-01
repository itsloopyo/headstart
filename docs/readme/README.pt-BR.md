# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

O HeadStart adiciona head tracking aos jogos de PC. Por enquanto, 73 jogos têm suporte a [3D](../3d.md) e [VR](../vr.md). Em breve, todos os jogos da lista terão esse suporte. **O modo VR não tem controles de movimento.** Vire a cabeça para olhar ao redor e use o mouse e o teclado ou o controle para se mover e mirar como de costume.

<p align="center"><b>Baixar o HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Baixar o HeadStart para Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Baixar o HeadStart para Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Baixar o HeadStart para Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Baixar o HeadStart para Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 com head tracking"></p>

Ative **Tela 3D** ou **Headset de VR** para ver os jogos compatíveis com o modo. Para jogar em 3D, escolha o tipo de tela nas configurações. Para VR, defina o software do headset como runtime do OpenXR. Dentro do jogo, o headset acompanha os movimentos da cabeça sem precisar de webcam.

Para usar o head tracking no monitor, basta uma webcam. Escolha um dos [138 jogos compatíveis](../../README.md#supported-games)
no HeadStart, abra e olhe em volta. O HeadStart não altera nenhum arquivo do jogo.
As exceções são Euro Truck Simulator 2 e American Truck Simulator: quando você inicia um deles, o
HeadStart coloca um pequeno plugin na pasta do jogo e altera as linhas de head tracking nos arquivos
de controles dele para que usem o plugin. Depois que você fecha o jogo, ele desfaz as duas coisas.
Já tem um head
tracker? Pode usar ele mesmo, desde que seja compatível com
[OpenTrack](https://github.com/opentrack/opentrack).

Ele roda no Windows e [no Linux](../../README.md#linux), para jogos que você joga pelo Proton.

## Primeiros passos

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="A página Jogos do HeadStart"></p>

1. [Baixe o HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), instale e abra.
2. Na página **Tracker**, escolha **Webcam** e aperte Iniciar. Um quadro verde em volta da sua cabeça
   quer dizer que a webcam está vendo você. Usa outra coisa? Aponte para o endereço e a porta mostrados
   nessa página.
3. Olhe para a tela e fique com a cabeça parada por um ou dois segundos. Isso define o centro da
   webcam. Aperte Delete para definir de novo quando quiser.
4. Na página **Jogos**, clique em um jogo para abrir.

Você também pode abrir os jogos do jeito de sempre. Ative o **Head tracking automático** no canto superior
esquerdo da janela, deixe o HeadStart na bandeja e ele ativa o head tracking quando você muda para um
jogo compatível.

Não tem webcam? O [Headcam](https://headcam.app) é meu app gratuito que transforma o celular ou tablet em um
head tracker.

## Teclas

| Teclas | O que faz |
|---|---|
| End ou Ctrl+Shift+Y | Ativa ou desativa o head tracking |
| Delete ou Ctrl+Shift+R | Recentraliza a webcam |
| Home ou Ctrl+Shift+V | Alterna entre a VR e a tela normal, depois que você ativa a VR uma vez |
| ScrollLock ou Ctrl+Shift+B | Ativa ou desativa a primeira pessoa |
| Insert ou Ctrl+Shift+U | Muda o modo de mira |
| PageUp ou Ctrl+Shift+G | Virar e inclinar, só virar ou só inclinar |
| PageDown ou Ctrl+Shift+H | Gira no eixo vertical do mundo ou no da própria câmera |

Dá para mudar todas no HeadStart e, menos as de recentralizar e de VR, também só para um jogo. Se você
usa o celular ou outro tracker, recentralize no app dele.

## Anti-cheat e multiplayer

**Leia isto antes de jogar online.**

- **Easy Anti-Cheat e BattlEye:** o HeadStart nunca roda junto com eles. Alguns jogos podem ser abertos
  sem o anti-cheat, e o HeadStart faz isso por você.
- **Jogos que podem banir você online:** o HeadStart avisa antes. Jogue esses somente offline ou em
  servidores privados.
- **PunkBuster:** você recebe um aviso antes de o head tracking ser ativado. Não entre em servidores
  online com o head tracking injetado.
- **Euro Truck Simulator 2 e American Truck Simulator:** O TruckersMP pode banir jogadores que usam
  ferramentas que modificam o jogo. Nunca jogue no TruckersMP com o plugin do HeadStart no jogo.
- **PvP:** o HeadStart tenta se desativar quando consegue perceber que você está em uma partida PvP,
  mas não consegue perceber em todos os jogos, e isso não remove o mod injetado.

As regras completas estão em [docs/anti-cheat.md](../../docs/anti-cheat.md) (em inglês).

*Esta tradução ainda não foi conferida por um falante nativo. / This translation has not yet been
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

A lista de jogos e todo o resto estão no [README em inglês](../../README.md).
