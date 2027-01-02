# Third-Party Licenses

S.A.K. Utility incorporates the following third-party software. Each
component is used under the terms of its respective license, reproduced
below.

---

## Qt 6.11

**License:** LGPL v3 (GNU Lesser General Public License, version 3)
**Version:** 6.11.3 (msvc2022_64)
**Website:** https://www.qt.io/
**Modules used:** Core, Widgets, Concurrent, Network, Xml (Gui linked transitively via Widgets; Svg icon-engine plugin loaded at runtime)

The Qt Toolkit is Copyright (C) The Qt Company Ltd and other
contributors.

Qt is used under the terms of the GNU Lesser General Public License
version 3 as published by the Free Software Foundation. A copy of the
LGPL v3 is available at https://www.gnu.org/licenses/lgpl-3.0.html.

You may obtain the complete corresponding Qt source code from
https://code.qt.io/ or https://download.qt.io/official_releases/qt/6.11/6.11.3/.

---

## Qt WebEngine (Chromium)

**License:** LGPL v3 (Qt WebEngine and Qt WebChannel, as the rest of Qt here); Chromium's own code
under its BSD 3-Clause license; each third-party component inside Chromium under its own license
**Version:** Qt WebEngine 6.11.3, Chromium 140.0.7339.264 (as `qWebEngineChromiumVersion()` reports
it in `test_web_engine_loadable`); S.A.K. builds the web host against Qt WebEngine 6.11.3
(docs/WEB_HOST_PLAN.md section 6)
**Website:** https://www.qt.io/ and https://www.chromium.org/
**Modules used:** WebEngineCore, WebEngineWidgets, WebChannel (with QtWebEngineProcess.exe, its
resources and the en-US locale), only in the web host's glue, `sak_web_host.dll`
**Used for:** the pages S.A.K. shows inside the app: the AI chat, the workflow canvas and the email
preview (docs/WEB_HOST_PLAN.md)

Qt WebEngine and Qt WebChannel are Copyright (C) The Qt Company Ltd and are used under the terms of
the GNU Lesser General Public License version 3, as the Qt section above says. Qt WebEngine is built
on Chromium, Copyright The Chromium Authors, licensed under a BSD-style license:
https://chromium.googlesource.com/chromium/src/+/HEAD/LICENSE.

Chromium carries many third-party components (among them Blink, V8, Skia, ICU, libjpeg-turbo,
libpng, zlib, FreeType, HarfBuzz and BoringSSL), each under its own license. Qt's binary packages
ship none of their notices, so S.A.K. generates them from Qt's qtwebengine source package for the
same release, qtwebengine-everywhere-src-6.11.3.tar.xz from download.qt.io (SHA-256
4f4701b4976d90571e67557f2c12cbfee8c64ecc8295430236921cae2f9f43ca, checked against the checksums Qt
publishes beside it): `third_party/qtwebengine/CHROMIUM_NOTICES.txt` names Chromium and every
shipped component that package carries, with each license text, as the package's README.chromium
files and license files give them (`scripts/generate_chromium_notices.py` records the provenance
and the procedure). Every package that carries Qt WebEngine ships that file at its root as
`CHROMIUM_NOTICES.txt`, and the stager refuses one without it (docs/WEB_HOST_PLAN.md, W3).
Proprietary codecs are not built in; no QtWebEngine file is in a package until W3 stages the runtime.

You may obtain the complete corresponding Qt WebEngine and Chromium source code from
https://code.qt.io/cgit/qt/qtwebengine.git/ (with its `src/3rdparty` submodule) or
https://download.qt.io/official_releases/qt/.

---

## Files Community Icons

**License:** MIT
**Website:** https://github.com/files-community/Files
**Source commit:** `8ea6d30`
**Used for:** File Management Explorer command, layout, pane, and Files-inspired UI icons
**Bundled at:** `resources/icons/files/*.svg`, with provenance in `resources/icons/files/manifest.json`

The bundled SVGs were converted from generic MIT-licensed ThemedIcon XAML path
data in `src/Files.App.Controls/ThemedIcon/Styles/*.xaml`. Files app identity
art, Store assets, cloud-drive, Git, FTP, and third-party integration assets are
not bundled.

```
MIT License

Copyright (c) 2018 - present Files Community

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
```

---

## qrcodegen

**License:** MIT
**Version:** upstream commit `8329a7108fc22be3e1eec0a9f9318978579e3621` (2024-09-01, after v1.8.0)
**Website:** https://www.nayuki.io/page/qr-code-generator-library
**Source:** https://github.com/nayuki/QR-Code-generator
**Used for:** QR code generation for the WiFi Manager panel
**Bundled at:** `src/third_party/qrcodegen/qrcodegen.cpp`, `src/third_party/qrcodegen/qrcodegen.hpp`
**Local changes:** formatting only (braces, digit separators, comments removed), a cast where a
`uint8_t` is built, and in `applyMask` and `getPenaltyScore` a logical `&&` in place of `&` on two
bools and five products widened to `long` before they are multiplied. Same QR codes as upstream.

```
Copyright (c) Project Nayuki. (MIT License)
https://www.nayuki.io/page/qr-code-generator-library

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:
- The above copyright notice and this permission notice shall be included in
  all copies or substantial portions of the Software.
- The Software is provided "as is", without warranty of any kind, express or
  implied, including but not limited to the warranties of merchantability,
  fitness for a particular purpose and noninfringement. In no event shall the
  authors or copyright holders be liable for any claim, damages or other
  liability, whether in an action of contract, tort or otherwise, arising from,
  out of or in connection with the Software or the use or other dealings in
  the Software.
```

---

## Context7 MCP

**License:** MIT for the published Context7 MCP source
**Website:** https://github.com/upstash/context7
**Used for:** Remote library/API documentation lookup through MCP
**Bundled at:** No local code is bundled; SAK stores only the remote endpoint
configuration in `resources/ai/providers/providers.json`.

Context7's public MCP endpoint is configured as `https://mcp.context7.com/mcp`.
SAK uses this endpoint for unauthenticated public documentation lookup and does
not bundle or read a Context7 API key.

---

## WinAppMigrator

**License:** MIT
**Website:** https://github.com/RandyNorthrup/WinAppMigrator
**Used for:** Advanced Uninstall's install-record and shared-item logic, re-implemented in C++
from WinAppMigrator's Rust (not a code drop)
**Ported into:** `include/sak/leftover_cleanup_guard.h` (the shared folder and registry key lists),
`src/core/leftover_shared_item_guard.cpp` (Windows Installer component records of other products),
`src/core/install_record_parsers.cpp` (the Inno Setup log reader and install roots),
`src/core/install_footprint.cpp` (the per-account Windows Installer, Burn and App Paths reading),
`src/core/windows_integration_scan.cpp` (what ties a program into Windows, and the .lnk reader),
and the matching tests.

```
MIT License

Copyright (c) 2026 Randy Northrup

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
```

---

## Microsoft Learn MCP

**License/Terms:** Microsoft Learn Terms of Use
**Website:** https://learn.microsoft.com/en-us/training/support/mcp
**Used for:** Remote Microsoft documentation lookup through MCP
**Bundled at:** No local code is bundled; SAK stores only the remote endpoint
configuration in `resources/ai/providers/providers.json`.

Microsoft Learn MCP is a public Streamable HTTP MCP endpoint at
`https://learn.microsoft.com/api/mcp`; Microsoft states no authentication is
required and there is no charge to use it.

---

## Partition filesystem tools

**License:** GPL-2.0-only for the approved e2fsprogs bundle; APSL-2.0; GPL-3.0-or-later for `newfs_hfs` and `fsck_hfs`
**Version:** e2fsprogs 1.47.4; hfsprogs 540.1.linux3-6+sak-msys
**Website:** https://www.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/ and https://packages.debian.org/source/sid/hfsprogs
**Used for:** Manifest-gated ext2/ext3/ext4 read-only checks plus approved
format, repair, and resize command shapes; manifest-gated HFS+/HFSX format,
read-only check, and repair command shapes in Partition Manager
**Bundled at:** `tools/filesystem/`

Current release state: `tools/filesystem/manifest.json` approves `e2fsck` for
`check-read-only` and `repair`, `mke2fs` for `format`, and `resize2fs` for
`resize` on ext2/ext3/ext4. It also approves `newfs_hfs` for `format` and
`fsck_hfs` for `check-read-only` and `repair` on HFS+/HFSX. The bundled
e2fsprogs executables are built from the upstream e2fsprogs 1.47.4 source
archive with the local MinGW patch stored beside them:

- `tools/filesystem/e2fsprogs/e2fsck.exe`
- `tools/filesystem/e2fsprogs/mke2fs.exe`
- `tools/filesystem/e2fsprogs/resize2fs.exe`
- `tools/filesystem/e2fsprogs/e2fsprogs-1.47.4.tar.xz`
- `tools/filesystem/e2fsprogs/e2fsprogs-1.47.4-sak-mingw.patch`
- `tools/filesystem/e2fsprogs/NOTICE`
- `tools/filesystem/e2fsprogs/BUILD-NOTES.md`
- `tools/filesystem/hfsprogs/newfs_hfs.exe`
- `tools/filesystem/hfsprogs/fsck_hfs.exe`
- `tools/filesystem/hfsprogs/msys-2.0.dll`
- `tools/filesystem/hfsprogs/hfsprogs_540.1.linux3.orig.tar.gz`
- `tools/filesystem/hfsprogs/hfsprogs_540.1.linux3-6.debian.tar.xz`
- `tools/filesystem/hfsprogs/hfsprogs-540.1.linux3-sak-msys.patch`
- `tools/filesystem/hfsprogs/NOTICE`
- `tools/filesystem/hfsprogs/BUILD-NOTES.md`
- `tools/filesystem/hfsprogs/CYGWIN_LICENSE`
- `tools/filesystem/hfsprogs/CYGWIN_COPYING`

As required by GPLv2, the complete source archive, local patch, upstream notice,
and build notes are bundled with the e2fsprogs executables. The hfsprogs bundle
ships the Debian source package, Debian patch archive, local Windows portability
patch, and runtime DLL license texts; the patch's public-domain SHA-1 header
replaces OpenSSL, so `newfs_hfs` has no crypto runtime dependency. User-visible
ext format, repair, resize, Linux swap format, and HFS+/HFSX format/repair
workflows route through the same
Partition Manager queue/apply, safety, manifest/hash, and confirmation model.
XFS and Btrfs writes, and any additional non-native write path that would need a
THIRD-PARTY tool, remain blocked until that tool has source, license, upstream
URL, source SHA-256, binary SHA-256, supported-operation metadata, safety
coverage, and certification evidence.

HFS+ attribute value writes and APFS write/repair/format/resize are NOT in that
set and are not blocked: they ship through S.A.K.'s own original writers
(`sak_hfs_writer_cli`, `sak_apfs_writer_cli`), so they carry no third-party
license obligation, and they are gated by certification rather than by tool
provenance -- Apple `fsck_hfs`/`fsck_apfs` plus macOS-kernel mounts across the
H1-H8 and A1-A8 milestones. `partition_file_system_registry.cpp` lists inline
and fork-backed HFS+ attribute replacement, and bounded fork-attribute growth,
in `available_actions`. (Corrected 2026-08-30: this paragraph listed all of them
as blocked, which had not been true since those milestones landed.)

---

## Apple HFS+ case-folding table

**License:** APSL-2.0 (Apple Public Source License, version 2.0)
**Website:** https://opensource.apple.com/apsl/
**Source:** `CaseFolding.h` from Apple's open-source HFS implementation
(https://github.com/apple-oss-distributions/hfs, `lib_fsck_hfs/dfalib/CaseFolding.h`)
**Used for:** Reproducing the HFS+ catalog-key case-insensitive Unicode collation
(`FastUnicodeCompare`) bit-exactly, so a catalog S.A.K. rebuilds during an HFS+
file mutation sorts identically to what the macOS kernel and `fsck_hfs` require.
**Bundled at:** `include/sak/partition_hfs_case_folding.h`

The `gLowerCaseTable` lower-case mapping array (2816 `uint16_t` entries) is
transcribed verbatim from Apple's `CaseFolding.h`; the accompanying
`fastUnicodeCompare` function reimplements Apple's `FastUnicodeCompare` algorithm.
The array carries Apple's copyright and is used under the terms of the Apple
Public Source License, version 2.0. A copy of the APSL is available at
https://opensource.apple.com/apsl/. No other portion of Apple's source is
incorporated.

---

## aria2

**License:** GNU General Public License v2.0 or later (GPLv2+)
**Version:** 1.37.0, built by S.A.K. Utility from source
**Website:** https://aria2.github.io/
**Source:** https://github.com/aria2/aria2
**Used for:** Multi-connection download manager for UUP file and Linux ISO retrieval
**Bundled at:** `tools/uup/aria2c.exe`, with its sources, license texts and
build notes in `tools/uup/aria2/`

aria2 is free software; you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free
Software Foundation; either version 2 of the License, or (at your
option) any later version.

As required by GPLv2, the complete source code for aria2c.exe ships with it
in `tools/uup/aria2/`: the unmodified release tarballs of aria2, zlib and
c-ares, and `build_aria2.sh`, the script that compiles and links them
(`tools/uup/aria2/BUILD-NOTES.md` describes the build). The MinGW-w64 and
GCC runtime pieces come from the compiler toolchain under licenses that do
not ask for source. aria2 is also available at
https://github.com/aria2/aria2/releases.

`aria2c.exe` uses Windows' own TLS (Schannel) and certificate store; it
contains no OpenSSL or GnuTLS. BitTorrent, Metalink, SFTP, XML-RPC, WebSocket
and browser cookie support are not built in, so the libraries they need are not
either. It statically links these libraries, whose
license texts are reproduced in `tools/uup/aria2/NOTICE`:

| Library | Version | License |
|---|---|---|
| zlib | 1.4 | zlib License ((C) 1995-2026 Jean-loup Gailly and Mark Adler) |
| c-ares | 1.34.9 | MIT (Copyright (c) 1998 Massachusetts Institute of Technology, Copyright (c) 2007 - 2023 Daniel Stenberg with many contributors) |
| MinGW-w64 runtime and winpthreads | 14.0.0 | MinGW-w64 runtime licenses (ZPL 2.1, MIT, BSD-style, public domain) |
| libgcc, libstdc++ | GCC 16.2.0 | GPL-3.0 with the GCC Runtime Library Exception 3.1 |

---

## UUPMediaCreator

**License:** MIT
**Version:** upstream `main` at `885f2e3603d515918773c904e778f331bb239d1b`
(2026-04-10; the converter reports 3.1.9.2), plus the S.A.K. patch below
**Website:** https://github.com/OSTooling/UUPMediaCreator
**Used for:** Converting UUP update files into bootable Windows ISOs
**Bundled at:** `tools/uup/uupmc/UUPMediaConverter.exe`

This project bundles a **patched build** of UUPMediaCreator. The patch,
`tools/uup/uupmc/UUPMediaCreator-885f2e36-sak.patch`, ships beside the
executable and makes two changes: the converter always builds the base
edition without AppX slipstreaming (offline DISM AppX provisioning fails
when the host servicing stack does not match the target build, and that
failure failed the whole edition; the media then carries no provisioned
Store apps, as upstream's own non-elevated builds do), and `desktop-convert`
exits 1 when the conversion reported an error. The complete source is the
pinned upstream commit plus that patch; `scripts/build_uup_media_converter.ps1`
rebuilds the executable from them bit for bit, and
`tools/uup/uupmc/BUILD-NOTES.md` records the build and its pins.

The executable is a self-contained .NET 10 single-file bundle. Besides the
UUPMediaCreator assemblies and the .NET 10.0.16 runtime (MIT, Microsoft), it
contains these NuGet packages, each pinned by SHA-512 in the build script:
CommandLineParser 2.9.1 (MIT), ini-parser-new 2.6.2 (MIT),
JCRCI.LTRData.DiscUtils 1.0.31 (MIT), LTRData.Extensions 1.0.1 (MIT),
SharpZipLib 1.4.2 (MIT), Joveler.DynLoader 2.3.1 (MIT), Microsoft.Bcl.HashCode,
Microsoft.CSharp, Microsoft.Win32.Registry, System.Security.Principal.Windows
and System.Data.DataSetExtensions (MIT, Microsoft), and ManagedWimLib 2.6.0
(LGPL-3.0-or-later, Copyright (c) 2018-present Hajin Jang; source at
https://github.com/ied206/ManagedWimLib). Because the build script, the patch
and every pinned input are public, the bundle can be rebuilt with a modified
ManagedWimLib, which is what the LGPL asks of a combined work. UUPMediaCreator's
Cabinet project includes an LZX decoder derived from libmspack, which its
authors license under LGPL-2.1 or MS-PL at the user's choice.

The upstream MIT license applies to UUPMediaCreator:

```
Copyright (c) Gustave Monce and Contributors

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the "Software"),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
```

### Microsoft cdimage.exe

**Bundled at:** `tools/uup/uupmc/CDImage/cdimage.exe` (the converter runs
`CDImage\cdimage.exe` beside itself to write the ISO)

This is the copy the UUPMediaCreator repository carries at
`src/UnifiedUpdatePlatform.Media.Creator/CDImage/cdimage.exe` (byte-identical,
SHA-256 `A3B761293D213BE7FE6F01526CE4B3C18DCC8F95B92E24488011837377DF6582`).
It is not part of the Windows ADK (the ADK's ISO tool is `oscdimg.exe`). Its
version resource reads: Microsoft Corporation, "Microsoft CD/DVD Premastering
Utility", CDIMAGE 2.53m, "Copyright (C) Microsoft Corporation, 1993-2007",
comment "For Microsoft internal use only". It carries no Authenticode
signature, and no license from Microsoft accompanies it, so its redistribution
terms are unclear. It is the intellectual property of Microsoft Corporation.
Shipping it is a recorded owner decision and accepted risk (2026-10-31; see
`docs/RELEASE_READINESS.md`).

---

## wimlib / libwim

**License:** GNU Lesser General Public License v2.1 or later (the library;
dual-licensed with GPLv3+)
**Version:** 1.14.5 (wimlib's own Windows build)
**Website:** https://wimlib.net/
**Source:** https://github.com/ebiggers/wimlib
**Used for:** WIM image manipulation (bundled with UUPMediaConverter)
**Bundled at:** `tools/uup/uupmc/libwim-15.dll`, with its source tarball,
signature and license files in `tools/uup/uupmc/wimlib/`

```
wimlib (software) Copyright 2012-2026 Eric Biggers
```

libwim, the library portion of wimlib, may be redistributed and/or modified
under the terms of the GNU Lesser General Public License as published by the
Free Software Foundation; either version 2.1 of the License, or (at your
option) any later version (wimlib 1.14.5 relaxed this from LGPLv3+). The
Windows build does not link libntfs-3g, so the LGPL option applies. The
library includes libdivsufsort-lite (MIT). The license texts ship as
`tools/uup/uupmc/wimlib/COPYING*.txt`.

The complete source of the bundled library is
`tools/uup/uupmc/wimlib/wimlib-1.14.5.tar.gz` (also at
https://wimlib.net/downloads/index.html). The DLL is the one in wimlib's
`wimlib-1.14.5-windows-x86_64-bin.zip`, unmodified; `tools/uup/uupmc/BUILD-NOTES.md`
records its provenance and the proof that the converter works with it.

---

## lzfse / lzvn (Apple reference implementation)

**License:** BSD 3-Clause
**Website:** https://github.com/lzfse/lzfse
**Used for:** HFS+ decmpfs LZVN/LZFSE compressed-file codecs (vendored at `third_party/lzfse`)

```
Copyright (c) 2015-2016, Apple Inc. All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1.  Redistributions of source code must retain the above copyright notice, this
    list of conditions and the following disclaimer.

2.  Redistributions in binary form must reproduce the above copyright notice,
    this list of conditions and the following disclaimer in the documentation
    and/or other materials provided with the distribution.

3.  Neither the name of the copyright holder(s) nor the names of any
    contributors may be used to endorse or promote products derived from this
    software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

---

## Monocypher

**License:** CC0 1.0 or BSD 2-Clause, at the user's choice (the BSD terms are the ones S.A.K. follows)
**Version:** 4.0.3
**Website:** https://monocypher.org
**Used for:** Ed25519 checks of vendors' OpenPGP signatures in the Image Flasher's download
library (Arch Linux and Tails sign with EdDSA keys; Windows CNG has no Ed25519). Only
`crypto_ed25519_check` is called. Vendored at `third_party/monocypher` (`src/monocypher.c`,
`src/monocypher.h`, `src/optional/monocypher-ed25519.c`, `src/optional/monocypher-ed25519.h` and
`LICENCE.md`, byte-identical to the release).

Provenance: `https://monocypher.org/download/monocypher-4.0.3.tar.gz`, SHA-512
`40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965`,
matching the vendor's published `.sha512` and the GitHub release asset of the same name. SHA-256 of
the vendored files: `monocypher.c` 57eb914f...f64be, `monocypher.h` c494da71...7facd,
`monocypher-ed25519.c` 60fce357...4cc18, `monocypher-ed25519.h` abc4fad3...12380, `LICENCE.md`
5f8360e4...ca4b3.

```
Copyright (c) 2017-2023, Loup Vaillant
Copyright (c) 2017-2019, Michael Savage
Copyright (c) 2017-2023, Fabio Scotoni
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

---

## zlib

**License:** zlib License (permissive)
**Website:** https://www.zlib.net/
**Used for:** gzip compression/decompression

```
Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler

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
  3. This notice may not be removed or altered from any source distribution.

Jean-loup Gailly        Mark Adler
jloup@gzip.org          madler@alumni.caltech.edu
```

---

## bzip2

**License:** BSD-style (permissive)
**Website:** https://sourceware.org/bzip2/
**Used for:** bzip2 compression/decompression

```
Copyright (C) 1996-2010 Julian Seward <jseward@bzip.org>

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. The origin of this software must not be misrepresented; you must
   not claim that you wrote the original software. If you use this
   software in a product, an acknowledgment in the product
   documentation would be appreciated but is not required.

3. Altered source versions must be plainly marked as such, and must
   not be misrepresented as being the original software.

4. The name of the author may not be used to endorse or promote
   products derived from this software without specific prior written
   permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT,
INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

---

## XZ Utils (liblzma)

**License:** 0BSD / Public Domain
**Website:** https://tukaani.org/xz/
**Used for:** xz/LZMA compression/decompression

```
Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

---

## Chocolatey

**License:** Apache License 2.0
**Version:** 2.8.0
**Website:** https://chocolatey.org/
**Used for:** Embedded portable package manager for application migration
**Bundled at:** `tools/chocolatey/choco.exe`, `tools/chocolatey/bin/choco.exe`

The program files are the ones in the Chocolatey 2.8.0 package except two: `tools/chocolatey/tools/7z.exe` and
`tools/chocolatey/tools/7z.dll` are 7-Zip 26.07 from 7-Zip's own release, newer than the 26.06 in the package, which has
CVE-2026-163903. Do not put the package's copies back. `scripts/bundle_7zip.ps1` pins both files and a test holds them.
Their license text, `tools/chocolatey/tools/7zip.license.txt`, is the same in both releases.

```
Copyright (c) 2017 Chocolatey Software, Inc.
Copyright (c) 2011-2017 RealDimensions Software, LLC

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
```

**Programs that come with Chocolatey** (`tools/chocolatey/tools/`), each with its own license file beside it:

| File | What it does | License |
|---|---|---|
| `7z.exe`, `7z.dll` | Unpacks archives for package scripts | See [7-Zip](#7-zip) |
| `checksum.exe` 0.3.1.0 | Checks a downloaded file | Apache License 2.0 (`checksum.license.txt`). Copyright (c) 2017-2023 Chocolatey Software, Inc.; (c) 2011-2017 RealDimensions Software, LLC |
| `shimgen.exe` 2.0.0.0 | Makes the small starter programs in `bin` | **Not open source.** Its license (`shimgen.license.txt`) allows it to be distributed and used only with the official Chocolatey client, with that file beside it, which is how it is bundled here. Copyright (C) 2017 Chocolatey Software, Inc; (C) 2013-2017 RealDimensions Software, LLC |

---

## 7-Zip

**License:** GNU LGPL 2.1 or later. Parts of `7z.dll` also have the unRAR restriction, the BSD 3-Clause and the BSD
2-Clause license
**Version:** 26.07
**Website:** https://www.7-zip.org/
**Source:** https://github.com/ip7z/7zip
**Used for:** Unpacking archives in Chocolatey package scripts, and the files of an ISO
**Bundled at:** `tools/chocolatey/tools/7z.exe`, `tools/chocolatey/tools/7z.dll`

Both files are 7-Zip's own release, newer than the ones in the Chocolatey package, and run as a program of their own:
S.A.K. does not link to them. Nothing in them is changed; a file without a digital signature gets the project's when a
release is signed. Their license text is `tools/chocolatey/tools/7zip.license.txt` in every package.

```
7-Zip Copyright (C) 1999-2026 Igor Pavlov.

This library is free software; you can redistribute it and/or
modify it under the terms of the GNU Lesser General Public
License as published by the Free Software Foundation; either
version 2.1 of the License, or (at your option) any later version.

This library is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
Lesser General Public License for more details.
```

**unRAR license restriction** (for the code in `7z.dll` that unpacks RAR archives):

```
The decompression engine for RAR archives was developed using source
code of unRAR program.
All copyrights to original unRAR code are owned by Alexander Roshal.

The license for original unRAR code has the following restriction:

  The unRAR sources cannot be used to re-create the RAR compression algorithm,
  which is proprietary. Distribution of modified unRAR sources in separate form
  or as a part of other software is permitted, provided that it is clearly
  stated in the documentation and source comments that the code may
  not be used to develop a RAR (WinRAR) compatible archiver.
```

**BSD 3-Clause** (LZFSE and Zstandard unpacking in `7z.dll`):

```
Copyright (c) 2015-2016, Apple Inc. All rights reserved.
Copyright (c) Facebook, Inc. All rights reserved.
Copyright (c) 2023-2026 Igor Pavlov.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its contributors may
   be used to endorse or promote products derived from this software without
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
```

**BSD 2-Clause** (the XXH64 code):

```
Copyright (c) 2012-2021 Yann Collet.
Copyright (c) 2023-2026 Igor Pavlov.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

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
```

---

## Microsoft Visual C++ runtime

**License:** Microsoft Software License Terms for Visual Studio 2022. Not open source
**Version:** The one of the Visual Studio 2022 toolset that builds the release (see each file's properties)
**Terms:** https://visualstudio.microsoft.com/license-terms/
**List of the files that may be passed on:** https://learn.microsoft.com/en-us/visualstudio/releases/2022/redistribution
**Used for:** The C and C++ standard library of S.A.K., Qt and the other bundled libraries
**Bundled at:** beside `sak_utility.exe`: `msvcp140.dll`, `msvcp140_1.dll`, `msvcp140_2.dll`, `msvcp140_atomic_wait.dll`,
`vcruntime140.dll`, `vcruntime140_1.dll`

Copyright (c) Microsoft Corporation. All rights reserved.

These files are on Microsoft's list of distributable code ("Visual C++ Runtime Files", folder `VC\redist`): who has a
licensed copy of Visual Studio may distribute them unmodified with their program. They are copied unmodified. The
debug versions of these files may not be passed on and are not in any package.

---

## CMake

**License:** BSD 3-Clause
**Website:** https://cmake.org/
**Used for:** Build system (build-time only, not distributed)

---

## smartmontools

**License:** GNU General Public License v2.0 (GPLv2)
**Version:** 7.5
**Website:** https://www.smartmontools.org/
**Source:** https://github.com/smartmontools/smartmontools
**Used for:** S.M.A.R.T. disk health analysis in the Diagnostic & Benchmarking panel

smartctl.exe is bundled as a standalone executable in `tools/smartmontools/`.
The GPLv2 license notice is included in this third-party license inventory.

As required by GPLv2, the complete source code for smartmontools is available at:
https://github.com/smartmontools/smartmontools/releases

---

## iPerf3

**License:** BSD 3-Clause
**Version:** 3.22.2
**Website:** https://iperf.fr/
**Source:** https://github.com/esnet/iperf
**Used for:** LAN bandwidth testing in the Network Diagnostics panel
**Bundled at:** `tools/iperf3/iperf3.exe`, `tools/iperf3/cygwin1.dll`

`cygwin1.dll` 3.6.12 is the Cygwin runtime the executable links: LGPL-3.0-or-later
with the Cygwin linking exception (the same terms as `tools/filesystem/hfsprogs/`
`CYGWIN_LICENSE`; source at https://cygwin.com/git/newlib-cygwin.git).

```
Copyright (c) 2014-2024, The Regents of the University of California,
through Lawrence Berkeley National Laboratory (subject to receipt of
any required approvals from the U.S. Dept. of Energy). All rights
reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

(1) Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

(2) Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

(3) Neither the name of the University of California, Lawrence
Berkeley National Laboratory, U.S. Dept. of Energy nor the names of
its contributors may be used to endorse or promote products derived
from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

---

## vcpkg

**License:** MIT
**Website:** https://vcpkg.io/
**Used for:** C++ dependency management (build-time only, not distributed)

---

## models.dev catalog

**License:** MIT
**Website:** https://models.dev/
**Source:** https://github.com/anomalyco/models.dev (download https://models.dev/api.json)
**Used for:** AI Assistant model prices, windows, output limits and tool-calling facts, the
lowest-ranked source behind each vendor's own list and price page
**Bundled at:** `vendor/models-dev/snapshot.json` (a filtered copy, compiled into the executable),
with its provenance, download date and SHA-256 pins in `vendor/models-dev/VENDOR.json` and the
license in `vendor/models-dev/LICENSE`; refreshed by `scripts/sync_models_dev_snapshot.py`

```
MIT License

Copyright (c) 2025 models.dev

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
```

---

## Icons8

**License:** Icons8 Free License (attribution required)
**Website:** https://icons8.com/
**Style:** Windows 11 Filled (Fluent Systems Filled)
**Used for:** UI icons throughout the application - benchmark, duplicate finder, settings help, source, destination, orchestrator, network card, address book, attachment, calendar, search, opened folder, close window, export, radar, inbox, sent, drafts (edit-file), trash, spam, star, folder, clock

Free icons from Icons8 are used under their free license which requires
attribution. Attribution is provided in this file, the README, and the
About panel.

Icons8 License: https://icons8.com/license

---

## Chat UI bundle components

**License:** MIT (72 packages), ISC (1 package), BSD-3-Clause (1 package)
**Version:** the chat UI bundle 0.18.2-sak.5 (`sak-chat-ui-0.18.2-sak.5.zip`)
**Bundled at:** `resources/web/chat/main.js` and `resources/web/chat/main.css`, compiled into the
program under `qrc:/web/chat/`; the zip is pinned by SHA-256, with its provenance, in
`scripts/bundle_chat_ui.ps1`
**Used for:** the AI chat's page (the chat view, `src/gui/ai_chat/`)

The chat UI bundle compiles in the 74 packages below. The list and each license text come from
the bundle release's `THIRD_PARTY_NOTICES.txt` (SHA-256
`0e8124b1e34fe753f88f5595c2f2eb99798165581606a83ffb043b82bd1e0ec2`, pinned in the bundle script),
reproduced here as each package ships it: packages that ship the same license text are listed
together above it. The notices file itself is not a file the page loads, so it is not shipped
in `resources/web/`.

- `@ungap/structured-clone` (ISC): https://github.com/ungap/structured-clone

```text
ISC License

Copyright (c) 2021, Andrea Giammarchi, @WebReflection

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH
REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT,
INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
PERFORMANCE OF THIS SOFTWARE.
```

- `bail` (MIT): https://github.com/wooorm/bail
- `ccount` (MIT): https://github.com/wooorm/ccount
- `mdast-util-to-string` (MIT): https://github.com/syntax-tree/mdast-util-to-string
- `unist-util-position` (MIT): https://github.com/syntax-tree/unist-util-position
- `unist-util-visit` (MIT): https://github.com/syntax-tree/unist-util-visit

```text
(The MIT License)

Copyright (c) 2015 Titus Wormer <tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `comma-separated-tokens` (MIT): https://github.com/wooorm/comma-separated-tokens
- `hast-util-whitespace` (MIT): https://github.com/syntax-tree/hast-util-whitespace
- `mdast-util-to-hast` (MIT): https://github.com/syntax-tree/mdast-util-to-hast
- `space-separated-tokens` (MIT): https://github.com/wooorm/space-separated-tokens
- `unist-util-stringify-position` (MIT): https://github.com/syntax-tree/unist-util-stringify-position
- `unist-util-visit-parents` (MIT): https://github.com/syntax-tree/unist-util-visit-parents

```text
(The MIT License)

Copyright (c) 2016 Titus Wormer <tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `decode-named-character-reference` (MIT): https://github.com/wooorm/decode-named-character-reference
- `hast-util-to-jsx-runtime` (MIT): https://github.com/syntax-tree/hast-util-to-jsx-runtime
- `markdown-table` (MIT): https://github.com/wooorm/markdown-table
- `mdast-util-find-and-replace` (MIT): https://github.com/syntax-tree/mdast-util-find-and-replace
- `mdast-util-from-markdown` (MIT): https://github.com/syntax-tree/mdast-util-from-markdown
- `mdast-util-gfm` (MIT): https://github.com/syntax-tree/mdast-util-gfm
- `mdast-util-gfm-footnote` (MIT): https://github.com/syntax-tree/mdast-util-gfm-footnote
- `mdast-util-to-markdown` (MIT): https://github.com/syntax-tree/mdast-util-to-markdown
- `micromark` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark
- `micromark-core-commonmark` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-core-commonmark
- `micromark-extension-gfm-table` (MIT): https://github.com/micromark/micromark-extension-gfm-table
- `micromark-factory-destination` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-factory-destination
- `micromark-factory-label` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-factory-label
- `micromark-factory-space` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-factory-space
- `micromark-factory-title` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-factory-title
- `micromark-factory-whitespace` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-factory-whitespace
- `micromark-util-character` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-character
- `micromark-util-chunked` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-chunked
- `micromark-util-classify-character` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-classify-character
- `micromark-util-combine-extensions` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-combine-extensions
- `micromark-util-decode-numeric-character-reference` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-decode-numeric-character-reference
- `micromark-util-decode-string` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-decode-string
- `micromark-util-html-tag-name` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-html-tag-name
- `micromark-util-normalize-identifier` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-normalize-identifier
- `micromark-util-resolve-all` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-resolve-all
- `micromark-util-sanitize-uri` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-sanitize-uri
- `micromark-util-subtokenize` (MIT): https://github.com/micromark/micromark/tree/main/packages/micromark-util-subtokenize
- `remark-gfm` (MIT): https://github.com/remarkjs/remark-gfm
- `remark-rehype` (MIT): https://github.com/remarkjs/remark-rehype
- `vfile-message` (MIT): https://github.com/vfile/vfile-message

```text
(The MIT License)

Copyright (c) Titus Wormer <tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `escape-string-regexp` (MIT): https://github.com/sindresorhus/escape-string-regexp
- `is-plain-obj` (MIT): https://github.com/sindresorhus/is-plain-obj

```text
MIT License

Copyright (c) Sindre Sorhus <sindresorhus@gmail.com> (https://sindresorhus.com)

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `estree-util-is-identifier-name` (MIT): https://github.com/syntax-tree/estree-util-is-identifier-name
- `mdast-util-gfm-autolink-literal` (MIT): https://github.com/syntax-tree/mdast-util-gfm-autolink-literal
- `mdast-util-gfm-strikethrough` (MIT): https://github.com/syntax-tree/mdast-util-gfm-strikethrough
- `mdast-util-gfm-table` (MIT): https://github.com/syntax-tree/mdast-util-gfm-table
- `mdast-util-gfm-task-list-item` (MIT): https://github.com/syntax-tree/mdast-util-gfm-task-list-item
- `micromark-extension-gfm` (MIT): https://github.com/micromark/micromark-extension-gfm
- `micromark-extension-gfm-autolink-literal` (MIT): https://github.com/micromark/micromark-extension-gfm-autolink-literal
- `micromark-extension-gfm-strikethrough` (MIT): https://github.com/micromark/micromark-extension-gfm-strikethrough
- `micromark-extension-gfm-task-list-item` (MIT): https://github.com/micromark/micromark-extension-gfm-task-list-item

```text
(The MIT License)

Copyright (c) 2020 Titus Wormer <tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `extend` (MIT): https://github.com/justmoon/node-extend

```text
The MIT License (MIT)

Copyright (c) 2014 Stefan Thomas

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
```

- `highlight.js` (BSD-3-Clause): https://github.com/highlightjs/highlight.js

```text
BSD 3-Clause License

Copyright (c) 2006, Ivan Sagalaev.
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

* Neither the name of the copyright holder nor the names of its
  contributors may be used to endorse or promote products derived from
  this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

- `html-url-attributes` (MIT): https://github.com/rehypejs/rehype-minify/tree/main/packages/html-url-attributes

```text
(The MIT License)

Copyright (c) Titus Wormer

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

- `inline-style-parser` (MIT): https://github.com/remarkablemark/inline-style-parser

```text
(The MIT License)

Copyright (c) 2012 TJ Holowaychuk <tj@vision-media.ca>

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the 'Software'), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `longest-streak` (MIT): https://github.com/wooorm/longest-streak
- `trim-lines` (MIT): https://github.com/wooorm/trim-lines

```text
(The MIT License)

Copyright (c) 2015 Titus Wormer <mailto:tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `mdast-util-phrasing` (MIT): https://github.com/syntax-tree/mdast-util-phrasing

```text
(The MIT License)

Copyright (c) 2017 Titus Wormer <tituswormer@gmail.com>
Copyright (c) 2017 Victor Felder <victor@draft.li>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `micromark-extension-gfm-footnote` (MIT): https://github.com/micromark/micromark-extension-gfm-footnote

```text
(The MIT License)

Copyright (c) 2021 Titus Wormer <tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `property-information` (MIT): https://github.com/wooorm/property-information

```text
(The MIT License)

Copyright (c) Titus Wormer <mailto:tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `react` (MIT): https://github.com/react/react
- `react-dom` (MIT): https://github.com/react/react
- `scheduler` (MIT): https://github.com/react/react

```text
MIT License

Copyright (c) Meta Platforms, Inc. and affiliates.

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
```

- `react-markdown` (MIT): https://github.com/remarkjs/react-markdown

```text
The MIT License (MIT)

Copyright (c) Espen Hovlandsdal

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
```

- `remark-parse` (MIT): https://github.com/remarkjs/remark/tree/main/packages/remark-parse

```text
(The MIT License)

Copyright (c) 2014 Titus Wormer <tituswormer@gmail.com>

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

- `style-to-js` (MIT): https://github.com/remarkablemark/style-to-js

```text
The MIT License (MIT)

Copyright (c) 2020 Menglin "Mark" Xu <mark@remarkablemark.org>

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
```

- `style-to-object` (MIT): https://github.com/remarkablemark/style-to-object

```text
The MIT License (MIT)

Copyright (c) 2017 Menglin "Mark" Xu <mark@remarkablemark.org>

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
```

- `trough` (MIT): https://github.com/wooorm/trough

```text
(The MIT License)

Copyright (c) 2016 Titus Wormer <tituswormer@gmail.com>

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

- `unified` (MIT): https://github.com/unifiedjs/unified
- `vfile` (MIT): https://github.com/vfile/vfile

```text
(The MIT License)

Copyright (c) 2015 Titus Wormer <tituswormer@gmail.com>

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

- `unist-util-is` (MIT): https://github.com/syntax-tree/unist-util-is

```text
(The MIT license)

Copyright (c) 2015 Titus Wormer <tituswormer@gmail.com>

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
'Software'), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED 'AS IS', WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

- `zod` (MIT): https://github.com/colinhacks/zod

```text
MIT License

Copyright (c) 2025 Colin McDonnell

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
```

---

## Fira Mono (test fixture only)

**License:** SIL Open Font License 1.1 (no Reserved Font Name declared)
**Version:** 3.206, Fira Mono Medium, designed by Carrois Corporate and Edenspiekermann AG
**Source:** https://github.com/google/fonts/tree/main/ofl/firamono
**File:** `tests/fixtures/web_host/fonts/FiraMono-Medium.ttf` (SHA-256
`a5bc1a2db2f65946049de615ecc08603d788eb0c02b520f4ed95f05a5cc58532`), with its license beside it as
`FiraMono-OFL.txt`
**Used for:** the web host page tests only (a known font, so their pixels and layout do not depend
on the PC); never built into a program and never staged in a release.

```text
Copyright (c) 2012-2013, The Mozilla Corporation and Telefonica S.A.

This Font Software is licensed under the SIL Open Font License, Version 1.1.
This license is copied below, and is also available with a FAQ at:
http://scripts.sil.org/OFL


-----------------------------------------------------------
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007
-----------------------------------------------------------

PREAMBLE
The goals of the Open Font License (OFL) are to stimulate worldwide
development of collaborative font projects, to support the font creation
efforts of academic and linguistic communities, and to provide a free and
open framework in which fonts may be shared and improved in partnership
with others.

The OFL allows the licensed fonts to be used, studied, modified and
redistributed freely as long as they are not sold by themselves. The
fonts, including any derivative works, can be bundled, embedded,
redistributed and/or sold with any software provided that any reserved
names are not used by derivative works. The fonts and derivatives,
however, cannot be released under any other type of license. The
requirement for fonts to remain under this license does not apply
to any document created using the fonts or their derivatives.

DEFINITIONS
"Font Software" refers to the set of files released by the Copyright
Holder(s) under this license and clearly marked as such. This may
include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such after the
copyright statement(s).

"Original Version" refers to the collection of Font Software components as
distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative made by adding to, deleting,
or substituting -- in part or in whole -- any of the components of the
Original Version, by changing formats or by porting the Font Software to a
new environment.

"Author" refers to any designer, engineer, programmer, technical
writer or other person who contributed to the Font Software.

PERMISSION & CONDITIONS
Permission is hereby granted, free of charge, to any person obtaining
a copy of the Font Software, to use, study, copy, merge, embed, modify,
redistribute, and sell modified and unmodified copies of the Font
Software, subject to the following conditions:

1) Neither the Font Software nor any of its individual components,
in Original or Modified Versions, may be sold by itself.

2) Original or Modified Versions of the Font Software may be bundled,
redistributed and/or sold with any software, provided that each copy
contains the above copyright notice and this license. These can be
included either as stand-alone text files, human-readable headers or
in the appropriate machine-readable metadata fields within text or
binary files as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use the Reserved Font
Name(s) unless explicit written permission is granted by the corresponding
Copyright Holder. This restriction only applies to the primary font name as
presented to the users.

4) The name(s) of the Copyright Holder(s) or the Author(s) of the Font
Software shall not be used to promote, endorse or advertise any
Modified Version, except to acknowledge the contribution(s) of the
Copyright Holder(s) and the Author(s) or with their explicit written
permission.

5) The Font Software, modified or unmodified, in part or in whole,
must be distributed entirely under this license, and must not be
distributed under any other license. The requirement for fonts to
remain under this license does not apply to any document created
using the Font Software.

TERMINATION
This license becomes null and void if any of the above conditions are
not met.

DISCLAIMER
THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL THE
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.
```
