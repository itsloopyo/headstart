# HeadStart

[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)

HeadStart는 PC 게임에 헤드 트래킹을 추가합니다. 현재 73개 게임에서 [3D](../3d.md)와 [VR](../vr.md)을 지원하며, 곧 목록의 모든 게임에서 지원할 예정입니다. **VR 모션 컨트롤은 지원하지 않습니다.** 고개를 돌려 주변을 둘러보고 이동과 조준은 평소처럼 마우스와 키보드 또는 게임패드로 하세요.

<p align="center"><b>HeadStart 다운로드</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="Windows용 HeadStart 다운로드"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="Ubuntu, Mint (.deb)용 HeadStart 다운로드"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="Fedora (.rpm)용 HeadStart 다운로드"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="Linux (.tar.gz)용 HeadStart 다운로드"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="헤드 트래킹을 켠 Portal 2"></p>

**3D 디스플레이** 또는 **VR 헤드셋** 옵션을 켜면 해당 모드를 지원하는 게임이 표시됩니다. 3D는 설정에서 디스플레이 유형을 선택하세요. VR은 헤드셋 소프트웨어를 OpenXR 런타임으로 설정하세요. 게임 안에서는 헤드셋이 머리 움직임을 추적하므로 웹캠이 필요 없습니다.

모니터에서 헤드 트래킹을 쓰려면 웹캠만 있으면 됩니다. HeadStart에서 [지원 게임 138개](../../README.md#supported-games) 중 하나를 골라 시작하고
둘러보세요. HeadStart는 게임 파일을 전혀 변경하지 않습니다. Euro Truck Simulator 2와 American Truck Simulator는 예외입니다. 게임을 시작하면 HeadStart가 게임 폴더에 작은 플러그인을 넣고 게임의 조작 설정 파일에 있는 헤드 트래킹 줄이 그 플러그인을 쓰도록 바꿉니다. 게임을 닫은 뒤에는 둘 다 원래대로 되돌립니다. 이미 헤드 트래커가 있다면
[OpenTrack](https://github.com/opentrack/opentrack) 호환 트래커는 무엇이든 쓸 수 있습니다.

Windows에서 작동하며, Proton으로 플레이하는 게임이라면 [Linux에서도](../../README.md#linux) 쓸 수 있습니다.

## 시작하기

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="HeadStart의 게임 페이지"></p>

1. [HeadStart를 다운로드](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux))해 설치하고 실행하세요.
2. **트래커** 페이지에서 **웹캠**을 고르고 ‘시작’을 누르세요. 머리 주위에 초록색 상자가 보이면 인식된 것입니다.
   다른 트래커를 쓰나요? 그 페이지에 나온 주소와 포트로 보내도록 설정하세요.
3. 화면을 보고 1~2초 동안 머리를 움직이지 마세요. 그러면 웹캠의 중심이 잡힙니다.
   언제든 Delete 키를 누르면 다시 잡을 수 있습니다.
4. **게임** 페이지에서 게임을 클릭해 시작하세요.

평소처럼 게임을 시작해도 됩니다. 창 왼쪽 위의 **자동 헤드 트래킹**을 켜고 HeadStart를 트레이에 두면, 지원 게임으로
전환할 때 헤드 트래킹이 켜집니다.

웹캠이 없나요? [Headcam](https://headcam.app)은 휴대폰이나 태블릿을 헤드 트래커로 바꿔 주는, 제가 만든 무료 앱입니다.

## 단축키

| 키 | 기능 |
|---|---|
| End 또는 Ctrl+Shift+Y | 헤드 트래킹 켜기/끄기 |
| Delete 또는 Ctrl+Shift+R | 웹캠 중심 재설정 |
| Home 또는 Ctrl+Shift+V | VR과 일반 화면 전환(VR을 한 번 켠 뒤부터) |
| ScrollLock 또는 Ctrl+Shift+B | 1인칭 켜기/끄기 |
| Insert 또는 Ctrl+Shift+U | 조준 방식 전환 |
| PageUp 또는 Ctrl+Shift+G | 회전과 이동, 회전만, 이동만 전환 |
| PageDown 또는 Ctrl+Shift+H | 좌우 회전의 기준을 월드의 수직축 또는 카메라의 수직축으로 전환 |

모든 키는 HeadStart에서 바꿀 수 있으며, 중심 재설정 키와 VR 키를 뺀 나머지는 게임 하나에만 적용할 수도
있습니다. 휴대폰이나 다른 트래커를 쓴다면 그 앱에서 중심을 재설정하세요.

## 안티치트와 멀티플레이

**온라인으로 플레이하기 전에 꼭 읽어 주세요.**

- **Easy Anti-Cheat와 BattlEye:** HeadStart는 절대 이들과 함께 실행되지 않습니다. 일부 게임은 안티치트 없이
  시작할 수 있으며, HeadStart가 그렇게 시작해 줍니다.
- **온라인에서 밴당할 수 있는 게임:** HeadStart가 먼저 경고합니다. 이런 게임은 오프라인이나 비공개 서버에서만
  플레이하세요.
- **PunkBuster:** 헤드 트래킹이 켜지기 전에 경고가 나옵니다. 헤드 트래킹이 게임에 로드된 상태로 온라인 서버에
  접속하지 마세요.
- **Euro Truck Simulator 2 및 American Truck Simulator:** TruckersMP는 게임을 변경하는 도구를 쓰는 플레이어를 차단할 수 있습니다. HeadStart 플러그인이 게임에 들어 있는 상태로 절대 TruckersMP에서 플레이하지 마세요.
- **PvP:** HeadStart는 PvP 매치 중이라는 것을 알 수 있으면 작동을 멈추려고 시도합니다. 하지만 모든 게임에서 알 수 있는
  것은 아니며, 멈추더라도 게임에 로드된 모드가 제거되지는 않습니다.

전체 규칙은 [docs/anti-cheat.md](../../docs/anti-cheat.md)(영어)에 있습니다.

이 번역은 아직 원어민의 검수를 받지 않았습니다. 영어 원문은 다음과 같습니다.
(This translation has not been checked by a native speaker yet. The English is below.)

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

지원 게임 목록과 나머지 내용은 [영어 README](../../README.md)에 있습니다.
