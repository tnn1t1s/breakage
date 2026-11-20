# Breakage licensing

Breakage is free software under the **Mozilla Public License 2.0** (`MPL-2.0`, full text in `LICENSE`), file by file. If you change one of its files and share the result, share that file's source under the MPL. It is built on [fm1-base](https://github.com/charlesvestal/fm1-base) and [felucca-bsp](https://github.com/hugelton/felucca-bsp) (`base/`, a git submodule), both MPL-2.0.

## Where the code comes from

| What | Origin | Licence |
| --- | --- | --- |
| The platform: `base/` (boot, USB, storage, screen, panel, host simulator, build and install tools) | [fm1-base](https://github.com/charlesvestal/fm1-base) and [felucca-bsp](https://github.com/hugelton/felucca-bsp), from [Felucca](https://github.com/hugelton/Felucca) by Leo Kuroshita (@kurogedelic), Hugelton Instruments, under MPL-2.0 with his permission ([felucca-bsp#4](https://github.com/hugelton/felucca-bsp/issues/4)) | MPL-2.0 (parts of `base/ble/` from JieLi's SDK: Apache-2.0) |
| `app/`, `shared/`, `tools/` | Breakage (originally developed within am-gold on fm1-base) | MPL-2.0 |

## Read from your SDK at build time, not in this tree

| What | Licence |
| --- | --- |
| `uboot.boot`, `cfg_tool.bin`, `eq_cfg_hw.bin`, placed in the package | Apache-2.0, from JieLi AC79 SDK |

## Third-party audio

Generated audio headers (`app/breaks.h`, `app/hits.h`) are excluded from git via `.gitignore` and generated locally from user-supplied audio with `app/make_breaks.py` and `app/make_hits.py`.

## Trademarks

"Felucca" and "Hugelton Instruments" are names of Hugelton Instruments. "M-VAVE" and "FM-1" are trademarks of their respective owners. Breakage is independent firmware and is not affiliated with, endorsed by, or supported by any of them.
