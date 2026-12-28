# Third-Party Notices

HeadStart bundles, statically links, ports from or credits the third-party work listed
below. Each remains the property of its authors and is used under its own licence.
Where a licence requires its copyright notice, conditions and disclaimer to accompany
a binary distribution, the full text is reproduced here or in a file named here, and
the HeadStart installer puts this file, `LICENSE`, `THIRD-PARTY-LICENSES.txt` and
`RUST-STANDARD-LIBRARY-COPYRIGHT.html` in the install folder beside `headstart.exe`.

HeadStart's own code and its game profiles are copyright itsloopyo, all rights
reserved; see `LICENSE`. Where a file of ours is ported from or follows a project below,
that project's part stays under its own licence, whose notice is kept here.

The source tree contains no game code, no game assets and no game data
files. Game, engine and store names may be trademarks of their owners, and are named
only to say what HeadStart works with. HeadStart is not affiliated with or endorsed by any
game's developer or publisher, any engine vendor, any store, or any of the third-party
projects credited below.

## What ships

| Component | Version | Licence | How it ships |
|-----------|---------|---------|--------------|
| cameraunlock-core | the commit the submodule pins (`356b65d18c818363094a80e08481794a1f0da907` when this was written) | MIT | Statically linked into every native backend DLL; `CameraUnlock.Core.dll` and `CameraUnlock.Core.Unity.dll` ship in `backend/unity/host/net35` and `backend/unity/host/net472`; `CameraUnlock.Core.dll` ships in `backend/unity/host/legacy`, whose `UniversalHeadTracking.Unity.dll` compiles in two of `CameraUnlock.Core.Unity`'s source files |
| headshot-runtime (the Headshot tracker) | the commit the submodule pins (`b7b70722d9161b77829ae8ec6028d0531fda213e`, v0.3.0, when this was written) | Headshot Runtime Licence, copyright itsloopyo; its text is below | Its `headshot`, `headshot-host` and `headshot-ort` crates are compiled into `headstart.exe` |
| MinHook, with the Hacker Disassembler Engine (hde32, hde64) it carries | v1.3.4 (`c3fcafdc10146beb5919319d0683e44e3c30d537`) with the one change recorded in `cameraunlock-core/vendor/minhook/LOCAL-CHANGES.md`, via cameraunlock-core | BSD-2-Clause | Statically linked into every native backend DLL except the Java and Kunos ones; the backends' discovery code also calls the disassembler directly |
| toml++ | v3.4.0 (`30172438cee64926dc41fdd9c11fb3ba5b2ba9de`) | MIT | Header vendored at `native/common/vendor/tomlplusplus/`, compiled into every native backend DLL |
| SCS SDK headers | 1.14 | MIT | Five headers vendored at `native/prism3d/scs-sdk/include/`, compiled into the Prism3D backend DLL and its Linux library |
| libc++ and libc++abi (LLVM) | 23.1.5 | Apache-2.0 WITH LLVM-exception | Linked into the Prism3D plugin for the games' own Linux versions, `UniversalHeadTracking.Prism3D.so`, in the Linux packages |
| Harmony (Lib.Harmony), with MonoMod and Mono.Cecil merged into it | 2.2.2 | MIT | `0Harmony.dll` ships in `backend/unity/host/net35`, `backend/unity/host/net472` and `backend/unity/host/legacy` |
| ONNX Runtime | 1.32.0 | MIT | `onnxruntime.dll`, built from the source of the commit the NuGet package `Microsoft.ML.OnnxRuntime` 1.32.0 names, with the C runtime and the libraries it builds with (listed in its ThirdPartyNotices) linked in, ships in the installer's `webcam` folder, with that source's `LICENSE` and `ThirdPartyNotices.txt` beside it as `onnxruntime-LICENSE.txt` and `onnxruntime-ThirdPartyNotices.txt`; the Linux packages carry `libonnxruntime.so` and the same two files |
| Headshot models | see below | Headshot Model Licence, copyright itsloopyo | `head-localizer.onnx`, `head-landmarks.onnx` and `pose-c5-int8conv.onnx` ship in the installer's `webcam/models/headshot` folder, from `headshot-runtime/models/headshot`, with the licence beside them as `LICENSE.txt` |
| GeoCalib pinhole weights, changed (ONNX, int8 weights), the webcam's camera tilt net | release v1.0 | CC BY 4.0, copyright 2024 ETH Zurich | `geocalib-pinhole-int8w.onnx` ships in the installer's `webcam/models/geocalib` folder, from `headshot-runtime/models/geocalib`, with its licence beside it as `LICENSE.txt`, which credits its authors and says what was changed |
| Rust crates and npm packages | as locked in `Cargo.lock` and `pnpm-lock.yaml` | each its own | Compiled into `headstart.exe` and `headstart-cli.exe`, or among the window's production dependencies; listed with their licence texts in `THIRD-PARTY-LICENSES.txt`, which `scripts/third-party-licenses.mjs` writes at build time |
| Rust standard library | the toolchain HeadStart is built with | MIT OR Apache-2.0 | Compiled into `headstart.exe` and `headstart-cli.exe`; its copyright file ships as `RUST-STANDARD-LIBRARY-COPYRIGHT.html`, copied from the toolchain |
| Microsoft WebView2 loader | 1.0.3800.47, via the `webview2-com-sys` crate | Microsoft's WebView2 SDK licence (BSD-style) | Statically linked into `headstart.exe`; its licence and notice are in `THIRD-PARTY-LICENSES.txt` under `webview2-com-sys` |
| OpenXR loader (Khronos' OpenXR-SDK), with the jsoncpp it carries | 1.1.58, via the `openxr-sys` crate | Apache-2.0; jsoncpp is MIT or public domain | Statically linked into `headstart.exe`; their licences are in `THIRD-PARTY-LICENSES.txt` under `openxr-sys` |
| AMD FidelityFX Super Resolution (FSR 1) | v1.0.2 (`a21ffb8f6c13233ba336352bdff293894c706575`) | MIT | `ffx_a.h` and `ffx_fsr1.h`, vendored unchanged at `crates/headstart-headset/src/vr/fsr1/`, are compiled into `headstart.exe` as text, and into a shader when VR starts |

## What is ported from or follows another project's source

Nothing in this table is linked or shipped as its authors built it. Code or layouts
of ours were written from it, and are compiled into the file named.

| Project | Version | Licence | What follows it |
|---------|---------|---------|-----------------|
| OpenTrack | n/a | ISC | The Accela filter in `headshot-runtime/crates/headshot/src/smoothing.rs` and in cameraunlock-core's `AccelaFilter` (C++ and C#), and the model-input preprocessing, ROI tracking and world-pose maths in `headshot-runtime/crates/headshot` (`tracker.rs`, `preprocess.rs`, `quat.rs`), are ports that came through headcam-android; the UDP pose datagram is OpenTrack's wire format |
| GeoCalib | commit `1dedb29` | Apache-2.0 | `headshot-runtime/crates/headshot/src/camera_tilt.rs` reproduces parts of GeoCalib's code: the frame's resizing and crop for the network, and the fit of roll, pitch and focal length to the network's fields. It is compiled into `headstart.exe` |
| REFramework | `d052e8fd3fd41d0a1a33394fcf6e6c19be39b1ee` (type database version 83) and `f00d6be` (versions 69, 70 and 71 and the per-version dispatch) | MIT | The RE Engine backend's type database layouts and object type numbers (`native/re/src/rt/`: `rt.h`, `tdb_layout.h`, `tdb_layouts.cpp`), and the ways cameraunlock-core's RE Engine layer, which that backend is built on, finds the script VM, the type database, managed object creation and via.Application's frame stages (`cameraunlock-core/cpp/src/re_engine/`: `tdb.cpp`, `scene.cpp`, `app_entries.cpp`, with their headers), all compiled into the RE Engine backend DLL; other files of that backend cite its source for how the engine behaves |
| ModernCamera | n/a | MIT | V Rising's first person camera in the Unity IL2CPP backend (`native/unity-il2cpp/src/vrising_camera.cpp`) is ported from its `Hooks/TopdownCameraSystem_Hook.cs` and `Behaviours/FirstPersonCameraBehaviour.cs` |
| RED4ext.SDK | as of its patch 2.5 support | MIT | The REDengine backend's reflection offsets, call stack layout and four address hashes follow its headers (`native/red/src/rtti.h`, `rtti.cpp`, `discover.cpp`, and offsets cited in `crosshair.cpp`, `game.cpp`, `game_cast.cpp` and `weapon.cpp`) |
| CommonLibSSE and CommonLibF4 | n/a | MIT | A few `NiAVObject` and `NiTObjectArray` member offsets in the Creation backend (`native/creation/src/creation_discovery.cpp`) were read from their headers |
| plugin-sdk | n/a | zlib | RenderWare structure layouts and function shapes in the RenderWare backend (`native/renderware/src/rw_types.h`, the video mode fields in `rw_video_modes.cpp`, the 2D vertex and primitive types in `rw_clip2d.h` and the 2D draw functions in `rw_widescreen.cpp`) follow the declarations it ships in `shared/RenderWare.h`, the ped state numbers in the GTA III and Vice City profiles are taken from its `game_III/CPed.h` and `game_vc/enums/ePedStates.h`, and the class, function and member names those two profiles use for the camera, the timer and peds (`CCamera`, `CCam`, `CTimer`, `CPed`) are named as its `game_III` and `game_vc` headers declare them |
| OpenVR SDK | v2.5.1 | BSD-3-Clause | `crates/headstart-headset/src/steamvr.rs`, compiled into `headstart.exe`: the numbers, structure layouts and function order it calls SteamVR's own client library by are written from `openvr.h`, `openvr_capi.h` and `src/ivrclientcore.h`, and the steps of loading that library follow `openvr_api_public.cpp`. SteamVR and OpenVR's library are not shipped with HeadStart |

## What was consulted

No code, header or file of these is in the repository. They are named because a fact
recorded in a profile or a comment was learnt from them.

- gta-reversed (https://github.com/gta-reversed/gta-reversed): ped state and camera
  mode names with their numbers, and the camera, world, task and ped function and
  member names in `native/renderware/profiles/gta-sa.toml`.
- Crytek's published CRYENGINE source: the names of the engine interfaces and their
  methods (`ISystem`, `IGameFramework`, `IActor` and the like) that `native/cry`'s
  comments and profiles use to say which virtual slot a value is read through. The
  slots themselves are found in each game's own code.
- rdr3-nativedb-data by alloc8or (https://github.com/alloc8or/rdr3-nativedb-data):
  the names and hashes of fourteen script natives in
  `native/rage/profiles/RDR2.toml`.
- OWML (https://github.com/ow-mods/owml) and Outer Wilds Mod Manager
  (https://github.com/ow-mods/ow-mod-man): where OWML looks for mods and how a mod is
  turned off, and where the mod manager keeps OWML and its settings, in
  `crates/headstart-core/src/oldmods/owml.rs`, which finds and removes our own Outer Wilds
  mod.
- ME3Tweaks' LE1-SDK, LE2-SDK and LE3-SDK: class and member names in the three Mass
  Effect Legendary Edition profiles.
- NewDark's documentation as System Shock 2 installs it (`doc/material-format.txt`,
  `doc/new_config_vars.txt`): the Dark Engine's world unit and the screen shape its FOV
  setting is given for, in `native/dark/src/dark_math.h`.
- The source of Red Eclipse, which the game ships under `src/`: file and line references and
  the engine's function and variable names in `native/pdb/profiles/redeclipse.toml`.
- PCGamingWiki: the history of Denuvo Anti-Cheat in DOOM Eternal, in
  `native/idtech/profiles/DOOMEternalx64vk.toml`.
- FXAA 3.11 by Timothy Lottes (NVIDIA): the algorithm, its default tuning numbers and
  the step sizes of quality preset 39 in `native/renderware/src/rw_fxaa_shader.cpp`.
  The shader itself is written here.
- The Source SDK 2013, the DOOM 3 and DOOM 3 BFG Edition source releases, the
  F.E.A.R. public tools SDK, the source of Red Eclipse and the Cube 2 engine it is
  built on, Arkane's GPL release of the Arx Fatalis 1.21 source, and Frictional
  Games' GPL releases of Penumbra: Overture and Amnesia: The Dark Descent with their
  HPL engines: read for how those engines
  behave and lay out the structures the backends reach in a running game. The
  backends hold our own declarations of the offsets and slots they use.

---

## cameraunlock-core

MIT License

Copyright (c) 2026 itsloopyo

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## headshot-runtime

https://github.com/itsloopyo/headshot-runtime

Headshot Runtime Licence, version 1.0

Copyright (c) 2026 itsloopyo

TL;DR

Free for anything, as long as you keep this notice, except clones, ports and
remakes of other people's games made without their permission. That is a
summary, not the licence. The terms below are the licence.

TERMS

"The software" is headshot-runtime's source code and documentation, every build
made from it, and every copy and changed version of either, in whole or in part,
including one translated or rewritten from it, by a person or by AI. It does not
include the Headshot models or the camera tilt net, which have their own
licences. Other people's work in it stays under its own licence, and nothing
here limits what that licence allows; itsloopyo's changes to that work are under
this licence. By using, copying, changing or distributing it you accept these terms. If you do
not accept them, you have no permission to do any of that.

1. Anyone who has a copy of the software may, free of charge, use, copy, modify,
   merge, publish, distribute and sell it, and let others do the same, as long
   as they keep to these terms. This licence is worldwide and perpetual and
   cannot be withdrawn. Your rights under it end only as clause 5 says.

2. You may not use the software in or with a copycat game or a mod for one, or
   distribute or offer such a game or mod, free or paid, whether it contains the
   software, downloads it or has its user fetch it. Playing a game does not break
   this clause, nor does making a tracker or tool that works with games in
   general and is not made or offered for copycat games. If you rely on
   permission, you must show enough to confirm it within 30 days of itsloopyo
   asking. You may black out confidential terms. Asking is not notice of a
   breach.

3. A "copycat game" is a game or a mod that is wholly or mainly either
   of these, made without permission from whoever owns the rights in
   the original game:

   - a port, remake, recompilation or other version of someone else's
     game, even if players must supply the original's files;

   - a clone: a game that takes so much of what makes one particular
     game or series recognisable, such as its design, look,
     characters, levels, story or name, that players would see it as
     a version or a copy of it.

   It is one whether or not the copying broke any law, whatever it is
   called, and however it was made, with AI or without. Permission
   from someone who copied the original does not count. Each game in a
   collection is judged on its own. These are not copycat games:

   - a game that shares a genre, ideas or mechanics with others, or
     was inspired by one, and has enough of its own that players
     would see it as a different game, not a copy with changed names,
     art or code;

   - a mod that changes or adds to the game it needs to run, unless
     it recreates a different game;

   - a parody that is a different game in its own right, not the
     original with jokes or changed names;

   - a version of a traditional game, such as chess, or of a game
     whose rights have run out;

   - a version allowed by a public licence, such as an open source
     licence, from whoever owned the original's rights when they gave
     it, made and distributed within its terms (combining it with the
     software does not by itself take it outside them);

   - a copy made only to learn from and not published.

4. The copyright notice above and this licence must go with every copy of the
   software and every substantial part of it, in the copy or in its
   documentation or third-party notices. You may put your own changes under your
   own terms, but the software in them stays under this licence, and nobody can
   be given it without clause 2. Everyone who receives the software is licensed
   directly by the copyright holder under this licence.

5. If you break these terms, your rights under this licence end automatically,
   and taking a new copy does not give you new rights. They are restored from
   then on if you stop the breach, and fix what can still be fixed, before the
   copyright holder sends you written notice of it, or within 30 days of the
   first such notice you are ever sent. The 30 days do not apply to a breach of
   clause 2: once you are sent notice of one, only the copyright holder's
   agreement in writing restores your rights. Written notice is an email to an
   address you publish for your software or, if you publish none, a message
   through the page it is published on.

   You do not break this licence because someone else misuses what you shared in
   keeping with it. Your rights ending does not affect anyone else who keeps to
   it.

6. Anything these terms do not allow needs the copyright holder's agreement in
   writing. Asking is not enough. Get in touch: itsloopyo at outlook.com

7. This licence is governed by Scots law. Nothing in it excludes or limits a
   liability or a right that the law does not allow to be excluded or limited.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## MinHook

MinHook - The Minimalistic API Hooking Library for x64/x86
Copyright (C) 2009-2017 Tsuda Kageyu.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

 1. Redistributions of source code must retain the above copyright
    notice, this list of conditions and the following disclaimer.
 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER
OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

================================================================================
Portions of this software are Copyright (c) 2008-2009, Vyacheslav Patkov.
================================================================================
Hacker Disassembler Engine 32 C
Copyright (c) 2008-2009, Vyacheslav Patkov.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

 1. Redistributions of source code must retain the above copyright
    notice, this list of conditions and the following disclaimer.
 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR
CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

-------------------------------------------------------------------------------
Hacker Disassembler Engine 64 C
Copyright (c) 2008-2009, Vyacheslav Patkov.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

 1. Redistributions of source code must retain the above copyright
    notice, this list of conditions and the following disclaimer.
 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR
CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

---

## toml++

MIT License

Copyright (c) Mark Gillard <mark.gillard@outlook.com.au>

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

toml++ includes a UTF-8 decoder based on Bjoern Hoehrmann's
(https://bjoern.hoehrmann.de/utf-8/decoder/dfa/), which is under the MIT licence:

Copyright (c) 2008-2009 Bjoern Hoehrmann <bjoern@hoehrmann.de>

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## SCS SDK

MIT License

Copyright (C) 2016 SCS Software

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## libc++ and libc++abi

From the LLVM project, https://github.com/llvm/llvm-project, as conda-forge builds them.

```
==============================================================================
The LLVM Project is under the Apache License v2.0 with LLVM Exceptions:
==============================================================================

                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

    TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

    1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

    2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

    3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

    4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

    5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

    6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

    7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

    8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

    9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

    END OF TERMS AND CONDITIONS

    APPENDIX: How to apply the Apache License to your work.

      To apply the Apache License to your work, attach the following
      boilerplate notice, with the fields enclosed by brackets "[]"
      replaced with your own identifying information. (Don't include
      the brackets!)  The text should be enclosed in the appropriate
      comment syntax for the file format. We also recommend that a
      file or class name and description of purpose be included on the
      same "printed page" as the copyright notice for easier
      identification within third-party archives.

    Copyright [yyyy] [name of copyright owner]

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.


---- LLVM Exceptions to the Apache 2.0 License ----

As an exception, if, as a result of your compiling your source code, portions
of this Software are embedded into an Object form of such source code, you
may redistribute such embedded portions in such Object form without complying
with the conditions of Sections 4(a), 4(b) and 4(d) of the License.

In addition, if you combine or link compiled forms of this Software with
software that is licensed under the GPLv2 ("Combined Software") and if a
court of competent jurisdiction determines that the patent provision (Section
3), the indemnity provision (Section 9) or other Section of the License
conflicts with the conditions of the GPLv2, you may retroactively and
prospectively choose to deem waived or otherwise exclude such Section(s) of
the License, but only in their entirety and only with respect to the Combined
Software.

==============================================================================
Software from third parties included in the LLVM Project:
==============================================================================
The LLVM Project contains third party software which is under different license
terms. All such code will be identified clearly using at least one of two
mechanisms:
1) It will be in a separate directory tree with its own `LICENSE.txt` or
   `LICENSE` file at the top containing the specific license and restrictions
   which apply to that software, or
2) It will contain specific license and restriction terms at the top of every
   file.

==============================================================================
Legacy LLVM License (https://llvm.org/docs/DeveloperPolicy.html#legacy):
==============================================================================

The libc++ library is dual licensed under both the University of Illinois
"BSD-Like" license and the MIT license.  As a user of this code you may choose
to use it under either license.  As a contributor, you agree to allow your code
to be used under both.

Full text of the relevant licenses is included below.

==============================================================================

University of Illinois/NCSA
Open Source License

Copyright (c) 2009-2019 by the contributors listed in CREDITS.TXT

All rights reserved.

Developed by:

    LLVM Team

    University of Illinois at Urbana-Champaign

    http://llvm.org

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal with
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

    * Redistributions of source code must retain the above copyright notice,
      this list of conditions and the following disclaimers.

    * Redistributions in binary form must reproduce the above copyright notice,
      this list of conditions and the following disclaimers in the
      documentation and/or other materials provided with the distribution.

    * Neither the names of the LLVM Team, University of Illinois at
      Urbana-Champaign, nor the names of its contributors may be used to
      endorse or promote products derived from this Software without specific
      prior written permission.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
CONTRIBUTORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS WITH THE
SOFTWARE.

==============================================================================

Copyright (c) 2009-2014 by the contributors listed in CREDITS.TXT

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## Harmony, MonoMod and Mono.Cecil

The Unity backend's managed host patches game methods with Harmony
(https://github.com/pardeike/Harmony). `0Harmony.dll` is the Lib.Harmony 2.2.2
package's own build, which has MonoMod (https://github.com/MonoMod/MonoMod) and
Mono.Cecil (https://github.com/jbevain/cecil) merged into it.

Harmony:

    MIT License

    Copyright (c) 2017 Andreas Pardeike

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all
    copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.

MonoMod:

    The MIT License (MIT)

    Copyright (c) 2015 - 2020 0x0ade

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all
    copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.

Mono.Cecil:

    Copyright (c) 2008 - 2015 Jb Evain
    Copyright (c) 2008 - 2011 Novell, Inc.

    Permission is hereby granted, free of charge, to any person obtaining
    a copy of this software and associated documentation files (the
    "Software"), to deal in the Software without restriction, including
    without limitation the rights to use, copy, modify, merge, publish,
    distribute, sublicense, and/or sell copies of the Software, and to
    permit persons to whom the Software is furnished to do so, subject to
    the following conditions:

    The above copyright notice and this permission notice shall be
    included in all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
    EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
    MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
    NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
    LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
    OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
    WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

---

## OpenTrack

HeadStart implements the OpenTrack UDP pose datagram layout so that OpenTrack
(https://github.com/opentrack/opentrack) and compatible trackers can drive it.

The webcam tracker in `headshot-runtime/crates/headshot` is a port of headcam-android's tracking
pipeline (headcam-android is itsloopyo's own phone tracker), and parts of that
pipeline are ports of, or closely reproduce, code from opentrack:

- `smoothing.rs`: the Accela filter, a port of opentrack's `filter-accela` by
  Stanislaw Halik. cameraunlock-core's `AccelaFilter` (C++ and C#) is the same
  filter, and is compiled into the backends.
- `tracker.rs`, `preprocess.rs` and `quat.rs`: model-input preprocessing, ROI
  tracking behaviour, `transform_to_world_pose` and `rotation_from_two_vectors`,
  derived from opentrack's `tracker-neuralnet` by Michael "DaWelter" Welter,
  including the 129x129 grayscale crop and the percentile brightness normalisation
  from `model_adapters.cpp`.

No opentrack model weights ship with HeadStart. opentrack's `filter-accela` and
`tracker-neuralnet` sources carry these notices, under the ISC licence:

    Copyright (c) 2012-2016 Stanislaw Halik
    Copyright (c) 2021 Michael Welter <michael@welter-4d.de>

    Permission to use, copy, modify, and/or distribute this software for any
    purpose with or without fee is hereby granted, provided that the above
    copyright notice and this permission notice appear in all copies.

opentrack's `OPENTRACK-LICENSING.txt` gives the warranty terms for its modules:

    Unless warranty terms are specified in particular licensing terms, the
    following warranty disclaimer terms apply:

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.

---

## REFramework

https://github.com/praydog/REFramework. REFramework itself is not linked. Structure
layouts and discovery methods adapted from its `shared/sdk` source are compiled into
the RE Engine backend DLL, as the table above lists.

MIT License

Copyright (c) 2019 praydog

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## ModernCamera

https://github.com/v-rising/ModernCamera

MIT License

Copyright (c) 2024 V Rising Modding

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## RED4ext.SDK

https://github.com/WopsS/RED4ext.SDK

MIT License

Copyright (c) 2020 - present Octavian Dima

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## CommonLibSSE and CommonLibF4

https://github.com/Ryan-rsm-McKenzie/CommonLibSSE and
https://github.com/Ryan-rsm-McKenzie/CommonLibF4

CommonLibSSE:

MIT License

Copyright (c) 2018 Ryan-rsm-McKenzie

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

CommonLibF4:

MIT License

Copyright (c) 2019 ryan-rsm-mckenzie

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## plugin-sdk

https://github.com/DK22Pac/plugin-sdk

Copyright (c) 2013-2014 Dmitry K. <>
Copyright (c) 2013-2014 fastman92 <>
Copyright (c) 2014 LINK/2012 <dma_2012@hotmail.com>

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

   1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.

   2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.

   3. This notice may not be removed or altered from any source
   distribution.

---

## AMD FidelityFX Super Resolution (FSR 1)

https://github.com/GPUOpen-Effects/FidelityFX-FSR

Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

---

## OpenVR SDK

https://github.com/ValveSoftware/openvr

Copyright (c) 2015, Valve Corporation
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
this list of conditions and the following disclaimer in the documentation and/or
other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors
may be used to endorse or promote products derived from this software without
specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

---

## Headshot models

Head tracking by Headshot: https://github.com/itsloopyo/headshot-runtime

`head-localizer.onnx`, `head-landmarks.onnx` and `pose-c5-int8conv.onnx`, which the
installer takes from `headshot-runtime/models/headshot`, are Headshot, itsloopyo's own models, under the Headshot Model Licence, not
HeadStart's own licence: `webcam/models/headshot/LICENSE.txt` in the installer, and
`headshot-runtime/models/headshot/LICENSE` in the repository. They keep the input size and tensor names
of opentrack's `tracker-neuralnet` models (a 129x129 crop, `logit_box`, `pos_size`), so
that the pipeline ported from it can run them; no opentrack model weights are among
them.

How the models were made, as headshot-runtime's THIRD-PARTY-NOTICES.md records it at its release
v0.3.0 (b7b7072):

itsloopyo trained all of them. pose-c5 started from random weights and was fine-tuned from
that start in several steps; its weights are the average of the last three epochs of the last
one. The localizer's and the landmark net's training code loads no pretrained backbone. None of
them holds pretrained image weights (ImageNet or the like), and other people's work went into
the training as follows.

- **Renders**: synthetic heads built on the ICT Face Model Light (copyright USC Institute for
  Creative Technologies, MIT), lit by and set against Poly Haven HDRIs (CC0). The landmark
  net's labels are the ICT mesh's own points; the localizer also took head-free views from the
  same HDRIs as negatives. Every net trained on renders.
- **Renders passed through Stable Diffusion XL** (image to image, for realism): RealVisXL V4.0
  and the SDXL ControlNets and VAE used with it, under the CreativeML Open RAIL++-M, Apache-2.0
  and MIT licences. pose-c5 trained on these pictures. It holds no part of those models.
- **Pictures of invented people made with Stable Diffusion XL** (from text alone, with
  RealVisXL V4.0 again), for pose-c5. It holds no part of that model.
- **Video of people from DVIDS**, the U.S. Department of War's media service
  (https://www.dvidshub.net), from videos whose pages mark them public domain, for pose-c5.
  The appearance of U.S. Department of War (DoW) visual information does not imply or
  constitute DoW endorsement.
- **Microsoft's VCD2 webcam clips** (Community Data License Agreement - Permissive 2.0), for
  pose-c5.
- **Video of people from Wikimedia Commons**, for pose-c5: clips that are CC0 or public domain,
  and the CC BY clips credited below. Frames were cropped and turned grey.
- **Labels for the video frames and the invented people**: rotation is the average of four
  pose nets itsloopyo trained on Meta's DINOv2 ViT-L/14 with registers (Apache-2.0). They
  learned from the renders and the owner's recordings. After pose-c5's first step on video, one
  of the four was trained further on the group's own labels for DVIDS and VCD2 frames.
  Position came from an itsloopyo net trained from random weights on the renders and the
  owner's recordings. None of these nets is in the models.
- **Google's MediaPipe** (Apache-2.0): its BlazeFace detector found and cropped the faces in the
  video frames and the invented people. The face model its Face Landmarker fits gave the head
  size for most of the video frames, with the scale set on the owner's recordings, and the
  factors the renders' head sizes are scaled by. No MediaPipe output is a
  rotation label pose-c5 learned from.
- **The owner's own recordings**, labelled with fiducial markers and with Apple's ARKit face
  tracking, for pose-c5 and the localizer; the int8 pose net was calibrated on frames from
  them. One more of the owner's recordings was labelled as the video frames are.

The Wikimedia Commons clips under CC BY:

| Clip | By | Licence |
|------|----|---------|
| [Whose Knowledge counts Recorded talk1](https://commons.wikimedia.org/wiki/File:Whose_Knowledge_counts_Recorded_talk1.webm) | Natty99gh | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) |
| [Albert 20180728 Nds](https://commons.wikimedia.org/wiki/File:Albert_20180728_Nds.webm) | Wikitongues | CC BY 4.0 |
| [Anna Speaking Kildin Sámi and Russian](https://commons.wikimedia.org/wiki/File:Anna_Speaking_Kildin_S%C3%A1mi_and_Russian.webm) | Wikitongues, Inc | CC BY 4.0 |
| [Naif speaking Maranao](https://commons.wikimedia.org/wiki/File:Naif_speaking_Maranao.webm) | Wikitongues, Inc | CC BY 4.0 |
| [Pádraig Phádraig Thomáis speaking Irish Gaelic (Mayo dialect)](https://commons.wikimedia.org/wiki/File:P%C3%A1draig_Ph%C3%A1draig_Thom%C3%A1is_speaking_Irish_Gaelic_%28Mayo_dialect%29.webm) | Wikitongues, Inc | CC BY 4.0 |
| [Pema speaking Kurtöp](https://commons.wikimedia.org/wiki/File:Pema_speaking_Kurt%C3%B6p.webm) | Wikitongues, Inc | CC BY 4.0 |
| [Umar speaking Central Kanuri](https://commons.wikimedia.org/wiki/File:Umar_speaking_Central_Kanuri.webm) | Wikitongues, Inc | CC BY 4.0 |
| [Davos 2015 - An Insight, an Idea with Mario Molina](https://commons.wikimedia.org/wiki/File:Davos_-_2015_-_An_Insight_an_Idea_with_Mario_Molina.webm) | World Economic Forum | [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/) |
| [I Became Famous in China - Facts about China - Shamian Island - China Vlogs](https://commons.wikimedia.org/wiki/File:I_Became_Famous_in_China_-_Facts_about_China_-_Shamian_Island_-_China_Vlogs.webm) | Ontari Prayanikudu | CC BY 3.0 |

The ICT Face Model Light's notice, which covers the renders above:

Copyright (c) 2020 USC Institute for Creative Technologies

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

---

## GeoCalib

The webcam tracker measures the camera's tilt with GeoCalib, by Alexander Veicht, Paul-Edouard
Sarlin, Philipp Lindenberger and Marc Pollefeys (https://github.com/cvg/GeoCalib), copyright
2024 ETH Zurich.

`geocalib-pinhole-int8w.onnx` is not a Headshot model and is not under the Headshot Model
Licence or HeadStart's own licence. It is a changed copy of GeoCalib's pinhole weights (release
v1.0) under the Creative Commons Attribution 4.0 International licence
(https://creativecommons.org/licenses/by/4.0/). Changed by itsloopyo: the network alone
converted to ONNX, and its larger weights stored as int8. Its licence, with the full CC BY 4.0
text and what was changed, is `webcam/models/geocalib/LICENSE.txt` in the installer and
`headshot-runtime/models/geocalib/LICENSE` in the repository.

GeoCalib's code licence, which covers the parts of
`headshot-runtime/crates/headshot/src/camera_tilt.rs` that reproduce GeoCalib's code (commit
1dedb29):

                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS

   Copyright 2024 ETH Zurich

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.

---

## ONNX Runtime

The webcam tracker runs its models on a CPU build of Microsoft's ONNX Runtime 1.32.0.
`headshot-runtime/tools/build_onnxruntime.py` builds `onnxruntime.dll` from the source of the
commit the NuGet package `Microsoft.ML.OnnxRuntime` 1.32.0 names, with the C runtime and the
libraries it builds with (listed in its ThirdPartyNotices) linked in. The DLL ships in the
installer with that source's licence and third-party notices beside it.

    MIT License

    Copyright (c) Microsoft Corporation

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all
    copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.
