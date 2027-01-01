# Work by others

What Twisted Engine is built on or uses, whose it is, and its licence. A release also carries the full licence texts in `LICENSES\`, and
`LICENSES\SOURCES.txt` says where the exact source of every part is.

## The port and its engine

| What | By | Licence |
|---|---|---|
| [TMB_Recomp](https://github.com/TheBozos/TMB_Recomp): the PC port this repository is a fork of | The Bozos (boubou666, Arzaroth) and contributors | MIT ([LICENSE](LICENSE)) |
| [BozoEngine](https://github.com/TheBozos/BozoEngine): recompiler and runtime, fetched when building | The Bozos (boubou666, Arzaroth) | MIT |

## In this repository

| What | By | Licence |
|---|---|---|
| [Barlow](https://github.com/jpt/barlow), the launcher's text font (`launcher/fonts`) | The Barlow Project Authors | SIL Open Font License 1.1 ([text](launcher/fonts/Barlow-OFL.txt)) |
| [Special Elite](https://fonts.google.com/specimen/Special+Elite), the launcher's title font (`launcher/fonts`) | Astigmatic | Apache License 2.0 ([text](launcher/fonts/SpecialElite-LICENSE.txt)) |

## Built into the game or the launcher

These are fetched when building and are not in this repository.

| What | By | Licence |
|---|---|---|
| [SDL3](https://www.libsdl.org) | Sam Lantinga and contributors | zlib |
| [Dear ImGui](https://github.com/ocornut/imgui) | Omar Cornut and contributors | MIT |
| [FFmpeg](https://ffmpeg.org) (`libavcodec`, `libavutil`; only MPEG-2 video decoding) | the FFmpeg developers | LGPL 2.1 or later |
| ReShade parts in BozoEngine (`runtime/app/reshade`) | Patrick Mours | BSD 3-Clause |
| [wyrmyon](https://github.com/MarcDownHQ/wyrmyon), for The Bozos' own online play, which Twisted Engine does not use | MarcDownHQ | MIT |

## Tools that prepare the game on your PC

| What | By | Licence |
|---|---|---|
| [GCC](https://gcc.gnu.org), [binutils](https://www.gnu.org/software/binutils/), as packed by [MSYS2](https://www.msys2.org) | the GNU project | GPL 3 (GCC with its runtime library exception) |
| [mingw-w64](https://www.mingw-w64.org) headers, runtime and winpthreads | the mingw-w64 project | ZPL 2.1, LGPL 2.1, MIT, BSD 3-Clause |
| [CMake](https://cmake.org) | Kitware and contributors | BSD 3-Clause |
| [Ninja](https://ninja-build.org) | Evan Martin and contributors | Apache License 2.0 |
| [Python](https://www.python.org) | Python Software Foundation | PSF License 2.0 |
| [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN), [Real-ESRGAN-ncnn-vulkan](https://github.com/xinntao/Real-ESRGAN-ncnn-vulkan) | Xintao Wang and contributors | BSD 3-Clause, MIT |
| [ncnn](https://github.com/Tencent/ncnn) | Tencent and contributors | BSD 3-Clause |

The smaller libraries these tools load are listed one by one in a release's `LICENSES\SOURCES.txt`.

## Not covered by any of this

*Twisted Metal: Black* and *Twisted Metal: Black Online*, with their code, characters, art, music and data, belong to Sony Interactive Entertainment
and their other owners. None of their files are in this repository or in a release. Everybody builds from his own disc.

Something is missing or wrong? Please open an issue and it will be corrected.
