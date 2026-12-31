# HeadStart

<!-- languages -->
[English](../../README.md) | [简体中文](README.zh-CN.md) | [Русский](README.ru.md) | [Українська](README.uk.md) | [Español](README.es.md) | [Português (Brasil)](README.pt-BR.md) | [Deutsch](README.de.md) | [Français](README.fr.md) | [日本語](README.ja.md) | [Polski](README.pl.md) | [한국어](README.ko.md) | [Türkçe](README.tr.md) | [繁體中文](README.zh-TW.md) | [ไทย](README.th.md) | [Italiano](README.it.md) | [Čeština](README.cs.md)
<!-- /languages -->

HeadStart เพิ่ม Head Tracking ให้เกม PC ตอนนี้มี 72 เกมที่รองรับ [3D](../3d.md) และ [VR](../vr.md) และเร็ว ๆ นี้จะรองรับครบทุกเกมในรายการ **VR ไม่รองรับการควบคุมด้วยท่าทาง** หันหัวเพื่อมองรอบๆ แล้วใช้เมาส์กับคีย์บอร์ดหรือจอยเพื่อเคลื่อนที่และเล็งตามปกติ

<p align="center"><b>ดาวน์โหลด HeadStart</b></p>

<p align="center">
<a href="https://headstart.decoupled.cam/download/windows"><img src="../../assets/download-windows.svg" height="36" alt="ดาวน์โหลด HeadStart สำหรับ Windows"></a>
<a href="../../README.md#linux"><img src="../../assets/download-linux.svg" height="36" alt="Linux"></a><a href="https://headstart.decoupled.cam/download/deb"><img src="../../assets/download-deb.svg" height="36" alt="ดาวน์โหลด HeadStart สำหรับ Ubuntu, Mint (.deb)"></a><a href="https://headstart.decoupled.cam/download/rpm"><img src="../../assets/download-rpm.svg" height="36" alt="ดาวน์โหลด HeadStart สำหรับ Fedora (.rpm)"></a><a href="https://headstart.decoupled.cam/download/tar"><img src="../../assets/download-tar.svg" height="36" alt="ดาวน์โหลด HeadStart สำหรับ Linux (.tar.gz)"></a>
</p>

<p align="center"><img src="https://raw.githubusercontent.com/itsloopyo/itsloopyo/main/assets/readme-clip.gif" width="600" alt="Portal 2 กับ Head Tracking"></p>

เปิด **จอ 3D** หรือ **แว่น VR** เพื่อดูเกมที่รองรับโหมดนั้น ถ้าเล่นแบบ 3D ให้เลือกประเภทจอในการตั้งค่า ถ้าเล่นแบบ VR ให้ตั้งซอฟต์แวร์ของแว่นเป็นรันไทม์ OpenXR เมื่ออยู่ในเกม แว่นจะติดตามการขยับหัวได้โดยไม่ต้องใช้เว็บแคม

ถ้าใช้ Head Tracking บนจอปกติ มีแค่เว็บแคมก็พอ เลือกหนึ่งใน [138 เกมที่รองรับ](../../README.md#supported-games) ใน HeadStart
เปิดเกม แล้วหันมองได้เลย HeadStart ไม่แก้ไฟล์เกมใดๆ ยกเว้น Euro Truck Simulator 2 และ American Truck Simulator ซึ่งเมื่อคุณเริ่มเกม HeadStart จะใส่ปลั๊กอินเล็กๆ ไว้ในโฟลเดอร์เกมและแก้บรรทัด Head Tracking ในไฟล์การควบคุมของเกมให้ใช้ปลั๊กอินนั้น แล้วคืนทั้งสองอย่างกลับเป็นเหมือนเดิมหลังจากคุณปิดเกม ถ้ามีแทร็กเกอร์อยู่แล้วก็ใช้ตัวนั้นแทนได้ ขอแค่รองรับ
[OpenTrack](https://github.com/opentrack/opentrack)

ใช้ได้บน Windows และ[บน Linux](../../README.md#linux) สำหรับเกมที่เล่นผ่าน Proton

## เริ่มต้นใช้งาน

<p align="center"><img src="../../assets/games-page.jpg" width="800" alt="หน้าเกมของ HeadStart"></p>

1. [ดาวน์โหลด HeadStart](https://headstart.decoupled.cam/download/windows) ([Linux](../../README.md#linux)) ติดตั้งแล้วเปิดขึ้นมา
2. ในหน้า **แทร็กเกอร์** เลือก **เว็บแคม** แล้วกด “เริ่ม” ถ้าเห็นกรอบสีเขียวรอบหัวแปลว่ากล้องมองเห็นคุณแล้ว
   ถ้าใช้อย่างอื่น ให้ตั้งให้ส่งมาที่ที่อยู่และพอร์ตที่แสดงในหน้านั้น
3. มองจอแล้วอยู่นิ่งๆ สักหนึ่งหรือสองวินาที เพื่อตั้งจุดกึ่งกลางของเว็บแคม กด Delete เพื่อตั้งใหม่ได้ทุกเมื่อ
4. ในหน้า **เกม** คลิกเกมเพื่อเปิด

จะเปิดเกมแบบที่เคยเปิดก็ได้ เปิด **Auto Head Tracking** ที่มุมซ้ายบนของหน้าต่าง ปล่อย HeadStart ไว้ในถาดระบบ
แล้วมันจะเปิด Head Tracking ให้เองเมื่อคุณสลับไปที่เกมที่รองรับ

ไม่มีเว็บแคม? [Headcam](https://headcam.app) คือแอปฟรีของเราที่เปลี่ยนมือถือหรือแท็บเล็ตให้เป็นแทร็กเกอร์

## ปุ่ม

| ปุ่ม | ทำอะไร |
|---|---|
| End หรือ Ctrl+Shift+Y | เปิดปิด Head Tracking |
| Delete หรือ Ctrl+Shift+R | ตั้งกึ่งกลางเว็บแคม ใหม่ |
| Home หรือ Ctrl+Shift+V | สลับระหว่าง VR กับภาพปกติ หลังจากเปิด VR ครั้งแรกแล้ว |
| ScrollLock หรือ Ctrl+Shift+B | เปิดปิดมุมมองบุคคลที่หนึ่ง |
| Insert หรือ Ctrl+Shift+U | เปลี่ยนโหมดเล็ง |
| PageUp หรือ Ctrl+Shift+G | หันและขยับ, หันอย่างเดียว หรือขยับอย่างเดียว |
| PageDown หรือ Ctrl+Shift+H | หันรอบแกนตั้งของโลก หรือแกนตั้งของกล้องเอง |

เปลี่ยนได้ทุกปุ่มใน HeadStart และทุกปุ่มยกเว้นปุ่มตั้งกึ่งกลางใหม่กับปุ่ม VR จะเปลี่ยนแค่เกมเดียวก็ได้ ถ้าใช้มือถือหรือแทร็กเกอร์อื่น ให้ตั้งกึ่งกลางใหม่ในแอปของมันเอง

## ระบบกันโกงและมัลติเพลเยอร์

**อ่านส่วนนี้ก่อนเล่นออนไลน์**

- **Easy Anti-Cheat และ BattlEye:** HeadStart จะไม่ทำงานร่วมกับสองตัวนี้เด็ดขาด บางเกมเปิดโดยไม่มีระบบกันโกงได้ และ HeadStart จะเปิดแบบนั้นให้คุณ
- **เกมที่อาจแบนคุณเมื่อเล่นออนไลน์:** HeadStart จะเตือนคุณก่อน ให้เล่นเกมเหล่านี้แบบออฟไลน์หรือในเซิร์ฟเวอร์ส่วนตัวเท่านั้น
- **PunkBuster:** คุณจะเห็นคำเตือนก่อนที่ Head Tracking จะเปิด ห้ามเข้าเซิร์ฟเวอร์ออนไลน์ขณะที่มี Head Tracking โหลดอยู่ในเกม
- **Euro Truck Simulator 2 และ American Truck Simulator:** TruckersMP แบนผู้เล่นที่ใช้เครื่องมือที่เปลี่ยนแปลงเกมได้ ห้ามเล่นบน TruckersMP ขณะที่ปลั๊กอินของ HeadStart อยู่ในเกมโดยเด็ดขาด
- **PvP:** HeadStart จะพยายามปิดตัวเองเมื่อรู้ว่าคุณอยู่ในแมตช์ PvP แต่ไม่ใช่ทุกเกมที่ HeadStart จะรู้ได้ และไม่ได้เอาม็อดที่โหลดเข้าไปแล้วออกจากเกม

กฎทั้งหมดอยู่ใน [docs/anti-cheat.md](../../docs/anti-cheat.md) (ภาษาอังกฤษ)

ข้อความส่วนนี้ยังไม่ได้ตรวจโดยเจ้าของภาษา ต้นฉบับภาษาอังกฤษอยู่ด้านล่าง / Not yet checked by a native speaker. The English:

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

ดูรายชื่อเกมและข้อมูลอื่นทั้งหมดได้ใน [README ภาษาอังกฤษ](../../README.md)
