# aria2 S.A.K. Build Notes

`tools/uup/aria2c.exe` downloads UUP sets and Linux ISOs (`src/core/uup_iso_builder.cpp`,
`src/core/image_download_transfer.cpp`). It is aria2 1.37.0, the latest aria2 release, built by
S.A.K. Utility from the sources in this folder, because the official Windows build
(`aria2-1.37.0-win-64bit-build1.zip`, 2023-11-15) embeds libraries that have since had security
releases, and because S.A.K. needs only a small part of aria2: downloads over HTTP and HTTPS. Every
file here and `aria2c.exe` itself are pinned by SHA-256 in `scripts/bundle_uup_tools.ps1`.

## What is in aria2c.exe

| Component | Version | License | Source tarball here |
|---|---|---|---|
| aria2 | 1.37.0 | GPL-2.0-or-later | `aria2-1.37.0.tar.xz` |
| zlib | 1.4 | zlib | `zlib-1.4.tar.xz` |
| c-ares | 1.34.9 | MIT | `c-ares-1.34.9.tar.gz` |
| MinGW-w64 CRT startup code and winpthreads | 14.0.0.r569.g34eeafb7d | MinGW-w64 runtime licenses (ZPL, MIT, BSD-style) | MSYS2 UCRT64 toolchain |
| libgcc, libstdc++ | GCC 16.2.0 | GPL-3.0 with the GCC Runtime Library Exception | MSYS2 UCRT64 toolchain |

Each library is its latest release on 2027-01-01. Everything is linked statically, so `aria2c.exe`
needs no DLL beside it: it imports only Windows system DLLs and the UCRT API sets that ship with
Windows 10 and 11. `NOTICE` holds every license text.

Left out since 2027-01-01, because nothing in S.A.K. uses it and each part reads data a stranger may
have written: BitTorrent, Metalink (and with it Expat), XML-RPC (Expat), WebSocket RPC (wslay), SFTP
(libssh2) and reading a browser's cookie database (SQLite). aria2 1.37.0 has one open advisory,
CVE-2026-71832 in its BitTorrent code, which is therefore not in this file. What can still be reached
from the network is aria2's HTTP code, zlib and c-ares. No release newer than aria2 1.37.0 exists.

A build without BitTorrent and Metalink does not know the options `--follow-torrent` and
`--follow-metalink`: passing either ends aria2c with exit code 28. S.A.K. passes neither, and passes
`--no-conf=true` everywhere, so that an `aria2.conf` in the user's profile cannot add options (an
`aria2.conf` can name programs to start, and S.A.K. may run elevated). Unit tests run this file with
each caller's own options (`test_image_download_pipeline`, `test_uup_iso_builder`).

TLS goes through Windows (aria2's WinTLS backend: Schannel and the Windows certificate store),
exactly as in the official build: aria2 is configured without OpenSSL and GnuTLS. Message digests use
aria2's internal implementation, also as in the official build. NLS is off.

## Source provenance

All tarballs were downloaded from the projects' own release pages, zlib's on 2027-01-01 and the others
on 2026-10-31:

| Tarball | SHA-256 | Checked against |
|---|---|---|
| `aria2-1.37.0.tar.xz` | `60A420AD7085EB616CB6E2BDF0A7206D68FF3D37FB5A956DC44242EB2F79B66B` | aria2 publishes neither a hash nor a signature for 1.37.0. The SHA-256 matches MSYS2's `mingw-w64-aria2` PKGBUILD and the SHA-512 matches Arch Linux's `aria2` PKGBUILD. |
| `zlib-1.4.tar.xz` | `4F11C512053D7BAB8D9E9B89BDE3575ADD3E4C50A383B42EF6CB837035FC5A7C` | Good signature by Mark Adler, `5ED46A6721D365587791E2AA783FCD8E58BCAFBA`; matches GitHub's release digest and MSYS2's `mingw-w64-zlib` PKGBUILD |
| `c-ares-1.34.9.tar.gz` | `9364B70A12EB59A06830FB488D9357F90100DFF0D98B23EA3593A183D43E6F2F` | Good signature by Brad House, primary key `DA7D64E4C82C6294CB73A20E22E3D13B5411B7CA`; matches GitHub's release digest |

The signing-key fingerprints were taken from MSYS2's PKGBUILDs for the same packages
(`validpgpkeys`), not from the signatures themselves.

## Rebuilding

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build_aria2.ps1 [-Install]
```

`scripts/build_aria2.ps1` verifies every tarball (and any `aria2-*-sak-*.patch`; there is none)
against its pinned SHA-256, checks that the MSYS2 UCRT64 toolchain matches the pinned package
versions, runs `build_aria2.sh` (this folder) in that environment at BelowNormal priority with
two make jobs, refuses an `aria2c.exe` that imports anything but Windows system DLLs, and prints
its SHA-256 and `aria2c --version`. `-Install` copies it to `tools/uup/aria2c.exe`.

The build environment is the repo's MSYS2 at `tools/filesystem/_build/msys64` (gitignored; the
same one the e2fsprogs and hfsprogs bundles use) with:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf make
```

Toolchain used: `mingw-w64-ucrt-x86_64-gcc` 16.2.0-6, `-binutils` 2.47-4, `-crt`, `-headers`
and `-winpthreads` 14.0.0.r569.g34eeafb7d-1, `-pkgconf` 1~3.0.10-1. Elsewhere, MSYS2's repository
(`https://repo.msys2.org/mingw/ucrt64/`) still has these versions: `pacman -U` takes their package
files, together with `-libgcc`, `-libstdc++`, `-cc-libs`, `-libatomic`, `-libgomp` and `-libquadmath`
16.2.0-6 and `-libwinpthread` 14.0.0.r569.g34eeafb7d-1, which a plain `pacman -S` would take newer.
The recipe of 2026-10-31 run that way on a GitHub runner gave that day's pinned file, byte for byte.
The UCRT64 environment was
chosen over MINGW64: UCRT ships with Windows 10 and 11, and MSYS2 builds its own aria2 package
only for UCRT64 and the clang environments.

`build_aria2.sh` builds each library as a static library into a private prefix with
`-O2 -g0 -ffile-prefix-map=<work>=.`, links with `-Wl,--no-insert-timestamp`, and sets
`SOURCE_DATE_EPOCH=1798761600` (2027-01-01T00:00:00Z), which is the build date
`aria2c --version` prints:

- zlib: `./configure --static`
- c-ares: `./configure --disable-shared --enable-static --disable-tests`
- aria2: `./configure --disable-nls --disable-bittorrent --disable-metalink --disable-websocket --with-wintls --without-gnutls --without-openssl --without-libnettle --without-libgcrypt --without-libgmp --with-libcares --with-libz --without-libexpat --without-libxml2 --without-sqlite3 --without-libssh2 --disable-libaria2 ARIA2_STATIC=yes`, then `make -C src aria2c.exe` and `strip`

`PKG_CONFIG_LIBDIR` points only at the private prefix, so the zlib and GMP that the UCRT64
compiler itself depends on cannot be picked up.

`NOTICE` was assembled from the license files inside the tarballs above (aria2's `COPYING`,
zlib's `LICENSE`, c-ares' `LICENSE.md`) and from the toolchain packages'
`/ucrt64/share/licenses/{crt,winpthreads,libgcc}` files, each copied verbatim.

## Result (2027-01-01)

`aria2c.exe`: SHA-256 `0ABB19F36C09B7AC44621810D45B8583F6559520EFBA2A440100EADF99784822`,
3,019,776 bytes (the build with everything in it was 5,497,856). Two clean runs of
`scripts/build_aria2.ps1` in different work directories on a GitHub `windows-2022` runner produced the
same bytes. `aria2c --version`:

```
aria2 version 1.37.0
Enabled Features: Async DNS, GZip, HTTPS, Message Digest
Hash Algorithms: sha-1, sha-224, sha-256, sha-384, sha-512, md5, adler32
Libraries: zlib/1.4 c-ares/1.34.9
Compiler: mingw-w64 15.0.0 (alpha) / gcc 16.2.0
  built by  x86_64-w64-mingw32
  on        Jan  1 2027 00:00:00
```

(aria2 prints no TLS library on Windows; WinTLS is in use.)

Imports (`objdump -p`): `ADVAPI32`, `CRYPT32`, `IPHLPAPI`, `KERNEL32`, `Secur32`, `SHELL32`, `WS2_32`,
`WSOCK32` and the `api-ms-win-crt-*` UCRT API sets. Nothing else ships beside it.

Proof run against this file on the same runner, with the option lists read from the two callers'
source and no CA file anywhere:

- The image download's options, with many connections and with one: `c-ares-1.34.9.tar.gz` over HTTPS
  from GitHub (redirected to its object store), exit 0, SHA-256 as published.
- The UUP download's options, with an input list of three files and their checksums: exit 0, all three
  SHA-256 as published. The same list with a wrong checksum: exit 32.
- `expired.badssl.com`, `wrong.host.badssl.com`, `self-signed.badssl.com` and
  `untrusted-root.badssl.com` were each refused (exit 1).
- `--follow-torrent`, `--follow-metalink` and `--bt-metadata-only` are unknown options (exit 28), and a
  `magnet:` or `sftp://` address fails (exit 1).
