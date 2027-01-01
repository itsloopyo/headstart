# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart, PC oyunlarına kafa takibi ekler. Şu anda 72 oyun [3D](../3d.md) ve [VR](../vr.md) destekliyor. Yakında listedeki tüm oyunlar bu iki modu destekleyecek. **VR modunda hareketle kontrol yok.** Kafanı çevirerek etrafa bak. Hareket etmek ve nişan almak için her zamanki gibi fare ve klavye veya gamepad kullan.

<p align="center"><b>HeadStart'ı indir</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="HeadStart'ı indir: Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="HeadStart'ı indir: Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="HeadStart'ı indir: Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="HeadStart'ı indir: Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Kafa takibiyle Portal 2"></p>

Hangi oyunların desteklendiğini görmek için **3D ekran** veya **VR başlığı** seçeneğini aç. 3D için ayarlardan ekran türünü seç. VR için başlığın yazılımını OpenXR çalışma zamanı olarak ayarla. Oyunun içindeyken başlık kafanı takip eder, webcam gerekmez.

Monitörde kafa takibi için bir webcam yeterli. HeadStart'ta [desteklenen 138 oyundan](../../README.md#supported-games)
birini seç, başlat ve etrafa bak. HeadStart hiçbir oyun dosyasını değiştirmez.
Euro Truck Simulator 2 ve American Truck Simulator bunun dışındadır: oyunu başlattığında HeadStart
oyunun klasörüne küçük bir eklenti koyar ve kontrol dosyalarındaki kafa takibi satırlarını onu
kullanacak şekilde değiştirir. Oyunu kapattıktan sonra ikisini de geri alır.
Zaten bir kafa takip
cihazın mı var? [OpenTrack](https://github.com/opentrack/opentrack) uyumluysa onu da
kullanabilirsin.

Windows'ta çalışır. Proton ile oynadığın oyunlarda [Linux'ta](../../README.md#linux) da çalışır.

## Başlarken

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="HeadStart'ın Oyunlar sayfası"></p>

1. [HeadStart'ı indir](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)), kur ve aç.
2. **Tracker** sayfasında **Webcam**'i seç ve **Başlat**'a bas. Kafanın etrafındaki yeşil kutu, seni
   gördüğü anlamına gelir. Başka bir şey mi kullanıyorsun? Onu o sayfada yazan adrese ve porta yönlendir.
3. Ekrana bak ve kafanı bir iki saniye sabit tut. Bu, webcam'in merkezini ayarlar. İstediğin zaman
   Delete tuşuna basıp yeniden ayarlayabilirsin.
4. **Oyunlar** sayfasında bir oyuna tıklayıp başlat.

Oyunları her zamanki gibi de başlatabilirsin. Pencerenin sol üstünden **Otomatik kafa takibi**'ni aç ve
HeadStart'ı tepside bırak; desteklenen bir oyuna geçtiğinde kafa takibini açar.

Webcam'in yok mu? [Headcam](https://headcam.app), telefonunu veya tabletini kafa takip cihazına çeviren ücretsiz uygulamam.

## Tuşlar

| Tuşlar | Ne yapar |
|---|---|
| End veya Ctrl+Shift+Y | Kafa takibini açar veya kapatır |
| Delete veya Ctrl+Shift+R | Webcam takibini ortalar |
| Home veya Ctrl+Shift+V | VR ile normal görüntü arasında geçer, VR'yi bir kez açtıktan sonra |
| ScrollLock veya Ctrl+Shift+B | Birinci şahsı açar veya kapatır |
| Insert veya Ctrl+Shift+U | Nişan modunu değiştirir |
| PageUp veya Ctrl+Shift+G | Dönüş ve eğilme, yalnızca dönüş veya yalnızca eğilme |
| PageDown veya Ctrl+Shift+H | Dünyanın dikey ekseninde veya kameranınkinde dönüş |

Hepsini HeadStart'ta değiştirebilirsin, ortala ve VR tuşları dışındakileri tek bir oyun için de. Telefon
veya başka bir tracker kullanıyorsan onu kendi uygulamasından ortala.

## Hile koruması ve çok oyunculu modlar

**Online oynamadan önce lütfen bunu oku.**

- **Easy Anti-Cheat ve BattlEye:** HeadStart asla onlarla birlikte çalışmaz. Bazı oyunlar hile
  koruması olmadan başlatılabilir ve HeadStart bunu senin için yapar.
- **Seni online'da banlayabilecek oyunlar:** HeadStart önce seni uyarır. Bu oyunları yalnızca çevrimdışı
  modda veya özel sunucularda oyna.
- **PunkBuster:** Kafa takibi açılmadan önce bir uyarı görürsün. Kafa takibi oyuna yüklenmişken
  online sunuculara girme.
- **Euro Truck Simulator 2 ve American Truck Simulator:** TruckersMP, oyunu değiştiren araçlar
  kullanan oyuncuları banlayabilir. HeadStart eklentisi oyundayken asla TruckersMP'de oynama.
- **PvP:** HeadStart, senin PvP maçında olduğunu anlayabildiğinde kafa takibini kapatmaya çalışır ama
  bunu her oyunda anlayamaz ve oyuna yüklenmiş modu kaldırmaz.

Kuralların tamamı (İngilizce): [docs/anti-cheat.md](../../docs/anti-cheat.md).

*Bu çeviri henüz anadili Türkçe olan biri tarafından kontrol edilmedi. / This translation has not yet
been checked by a native speaker.*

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

Oyun listesi ve diğer her şey [İngilizce README'de](../../README.md).
