[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![Zenn](https://img.shields.io/badge/Zenn-kurouna-blue)](https://zenn.dev/kurouna)
[![X](https://img.shields.io/badge/X-elecxzy-black)](https://x.com/elecxzy)

[日本語](README.md) | **English**

# shunti-emacs-standalone

A build kit for using the conversion engine of [shunti IME](https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next)
(shuntelligence Open) as a `C-\` input method in GNU Emacs on Windows. It builds
`shunti_emacs_helper.exe`, which has the engine inside, with MSVC.

`shunti_emacs_helper.exe` speaks the same S-expression protocol as Mozc's `mozc_emacs_helper`, so
on the Emacs side you use Mozc's official `mozc.el` as it is. Point it at this helper instead of
[mozc-emacs-standalone](https://github.com/kurouna/mozc-emacs-standalone)'s and you are done.

- No IME to install and no conversion server
- A dictionary and a conversion model (S9 by default) pick candidates that fit the context; candidates
  (predictions) show up while you type
- It learns the candidates you pick and remembers them across restarts
- The Emacs side is Mozc's official `mozc.el` (the same in the GUI and in `-nw`)

This repository holds only the build script, patches and our own sources. The engine, dictionary
and model are downloaded from their publisher at build time and checked against the SHA-256 in
`upstream.json`. Prebuilt zips are on [Releases](https://github.com/kurouna/shunti-emacs-standalone/releases).

## How it works

```
Mozc:    Emacs ─(S-expr)─ mozc_emacs_helper.exe   (Mozc's engine and dictionary inside)
shunti:  Emacs ─(S-expr)─ shunti_emacs_helper.exe (shunti's engine; dictionary and model next to the exe)
```

The helper runs shunti IME's own input logic (the `Composer` in `desktop/core`) and turns what it
shows into Mozc's reply shape (`preedit`, `candidate-window`, `result` and so on).

## Download

Extract `shunti-emacs-standalone-<version>-win-x64.zip` from
[Releases](https://github.com/kurouna/shunti-emacs-standalone/releases). Keep the exe, the dictionary
and the model in the same folder.

| File | Contents |
|:---|:---|
| `shunti_emacs_helper.exe` | The helper |
| `kkc_lex_clean.bin` / `kkc_variants_clean.tsv` | Dictionary and spelling-variant table |
| `shuntelligence-open-S9.bin` | Conversion model |
| `LICENSES\` | License texts |

`mozc.el` is not included. Use [Mozc's](https://github.com/google/mozc/blob/master/src/unix/emacs/mozc.el)
or the one in the mozc-emacs-standalone zip.

## Requirements

- Windows 10 / 11 (x64)
- To build: Visual Studio 2022 or Build Tools for Visual Studio 2022 ("Desktop development with C++"),
  Git (`git apply` applies the patches), PowerShell and a network connection (about 75 MB is downloaded)

AVX2 is used when the CPU has it and skipped when it does not (chosen at run time).

## Build

```powershell
.\build.ps1
```

`dist\` gets the exe, the dictionary, the model and `LICENSES\`. Downloads stay in the work directory
(`%TEMP%\shunti-build` by default); files whose hash matches are not downloaded again.

```powershell
# Another work directory, output directory or model
.\build.ps1 -WorkDir D:\work\shunti -OutDir D:\emacs\shunti -Model XS6
```

`-Model` is `S9` (default), `M5`, `XS6` or `PureXS2`. All four are pinned by SHA-256 in `upstream.json`.

## Use from Emacs

Give the folder of `mozc.el` and the path of `shunti_emacs_helper.exe` (`~/.emacs.d/shunti/` here).

```elisp
(add-to-list 'load-path (expand-file-name "mozc" user-emacs-directory))
(require 'mozc)
(setq mozc-helper-program-name
      (expand-file-name "shunti/shunti_emacs_helper.exe" user-emacs-directory))
(setq default-input-method "japanese-mozc")
```

`C-\` then turns it on and off.

| Key | Does |
|:---|:---|
| Space | Convert, next candidate |
| Enter | Commit |
| → / ← | Move between segments (converting) |
| 1–9 | Pick a candidate (converting) |
| Tab | Pick a candidate (prediction) while typing |
| F6–F10 | Hiragana, katakana, half-width katakana, full-width alphanumeric, half-width alphanumeric |
| Esc / `C-g` | Back to the reading while converting; cancel on the reading |

- Learning and the user dictionary are saved in `%APPDATA%\shunti-emacs-standalone\` (`learned.json`,
  `userdict.json`, `style.json`). Delete them to forget what was learned. To keep them elsewhere, pass
  an absolute path in `--profile_dir`; the directory is created if missing

  ```elisp
  (setq mozc-helper-program-args
        (list "--suppress_stderr"
              (concat "--profile_dir=" (expand-file-name "shunti/profile" user-emacs-directory))))
  ```

- shunti IME freezes the front of a long reading and converts only the last few characters again. It
  picks that count from how long the first conversion took; pass `--keep=N` to set it yourself

### Settings (settings.json)

The helper reads `settings.json` in `--profile_dir` (by default
`%APPDATA%\shunti-emacs-standalone\settings.json`). Without the file, or with an empty one, it uses the defaults. Keys and
values are those of shunti IME's `settings.json`; the helper reads only the keys below (the greeting's
`settings` lists them). A key that is missing or has a value of another type keeps its default, and a
number out of range is brought into it.

```json
{ "space_fullwidth": false, "punct": 1 }
```

| Key | Default | Meaning |
|:---|:---|:---|
| `space_fullwidth` | `true` | A Space typed with nothing composing is full-width (Shift gives the other). `false`: always half-width |
| `punct` | `0` | Punctuation: 0 = 、。 1 = ，． 2 = 、． 3 = ，。 |
| `digits_fullwidth` | `false` | Type digits full-width |
| `numpad` | `0` | Numeric keypad: 0 = always half-width, 1 = as digits, 2 = always full-width |
| `half_symbols` | `""` | Symbols typed half-width (e.g. `"!?()"`) |
| `live` | `true` | Show candidates while typing |
| `live_display` | `false` | Live conversion: show the conversion before Space |
| `live_commit` | `true` | Fix the front of a long input as it grows |
| `punct_commit` | `false` | Commit when a punctuation mark is typed |
| `caps_alpha` | `false` | Keep letters after a capital that starts a word |
| `latin_auto` | `true` | Turn English words typed in romaji into letters by context |
| `typo_fix` | `true` | Correct romaji typos |
| `typo_level` | `1` | Strength of the correction: 0 mild, 1 normal, 2 strong |
| `page_size` | `9` | Candidates per page (5–9) |

- No restart is needed: the file is read again at the next key typed with nothing composing (a
  composition in progress keeps its settings until the next one starts)
- Deleting the file restores the defaults. A file that is not valid JSON leaves the last settings in
  place and is not touched
- The helper never writes the file. A writer that writes a temp file and renames it over the old one
  is never read half-written

### Check

This converts and commits "kanji" with the helper alone; the last line should carry `(result ...)`.
A temp directory goes in `--profile_dir` so nothing is learned.

```powershell
$p = Join-Path $env:TEMP "shunti-check"; "(0 CreateSession)`n(1 SendKey 1 107)`n(2 SendKey 1 97)`n(3 SendKey 1 110)`n(4 SendKey 1 106)`n(5 SendKey 1 105)`n(6 SendKey 1 space)`n(7 SendKey 1 enter)" | .\dist\shunti_emacs_helper.exe --suppress_stderr "--profile_dir=$p"
```

The protocol tests (Python 3):

```powershell
py -I tests\test_protocol.py
```

Whether `mozc.el` can use the helper is checked by running an unmodified `mozc.el` in Emacs' batch mode
(needs Emacs). It tries the greeting, conversion, commit, cancel, turning `mozc-mode` off and on and `settings.json`, with
both candidate styles (overlay and echo-area).

```powershell
.\tests\run-mozc-el-compat.ps1 -Helper dist\shunti_emacs_helper.exe
```

It downloads Mozc's own `mozc.el` at the commit mozc-emacs-standalone builds and checks its SHA-256
(`-MozcEl` takes another copy). The helper runs on a temporary profile, and the test also checks that the
default profile (`%APPDATA%\shunti-emacs-standalone`) is untouched.

## Compatibility with mozc.el

Working from Emacs' stock `mozc.el` comes first. Anything added to the helper keeps to these rules:

- Existing commands (`CreateSession`, `DeleteSession`, `SendKey` and the `SendCommand`s already there)
  keep how they are accepted, their replies and their output fields. The greeting and the output only
  gain fields; nothing is removed or changes meaning
- New features act only when a front end sends them (`mozc.el` never sends `SendCommand`)
- The greeting stays one well-formed S-expression on one line (`mozc.el` `read`s it and uses only
  `mozc-emacs-helper`, `version` and `config`)
- No release ships without passing the compatibility test above

## Differences from the Mozc build, and limits

- **`mozc-user-dict.el` and `mozc-config.el` do not work**: both read and write Mozc's files. Settings go in `settings.json` (see "Settings" above)
- **Extra command**: besides `convert-reverse` (reconvert) and `undo` (take a commit back), as in the
  Mozc build, `SendCommand` accepts `set-context "TEXT"` (the text before the cursor, a hint for the
  next conversion). `mozc.el` uses none of them, but an editor can (the greeting's `send-command`
  lists them). Reconversion works on text this helper committed recently and on kana.
  `set-context` applies to the next `SendKey` only, when that key starts a reading. The text goes into
  the learning records (`--profile_dir`) like committed text
- **Several helpers on one `--profile_dir` at once**: each helper writes the learning files whole, so
  they can overwrite each other. Conversion works in every Emacs
- **Dictionary**: the system dictionary is the publisher's. Only the user dictionary (`userdict.json`) can be added to

## Contents

| Path | Contents |
|:---|:---|
| `build.ps1` | Download, hash check, patches, MSVC build, staging into `dist\` |
| `upstream.json` | Upstream commit and release, and the SHA-256 of every downloaded file |
| `patches/` | Patches to `desktop/core` (adds each segment's reading to what is shown while converting) |
| `src/main.cc` | The helper (S-expression protocol, sessions, Mozc reply shape) |
| `src/sexp.cc` | S-expression tokenizer and string quoting (ported from Mozc) |
| `tests/` | Protocol tests, mozc.el compatibility test |

## Updating upstream

Change the commit, release name and every file's SHA-256 and size in `upstream.json`, then run
`.\build.ps1` and the tests. Redo `patches/` if they no longer apply.

## License

This software is released under the [MIT License](./LICENSE). `src/sexp.cc` and `src/sexp.h` are derived from Mozc; the Mozc copyright notice is in [LICENSE.mozc](./LICENSE.mozc).

The repository does not contain the engine, dictionary or model. Both the release zip and your own
build contain the following. The license texts are in `LICENSES\`, which `build.ps1` also writes into
`-OutDir`; keep them with the files when you pass them on.

| Contained | License |
|:---|:---|
| shuntelligence Open engine, shunti IME `desktop/core` | MIT (Copyright (c) 2026 shuntilettuce) |
| Conversion model (`shuntelligence-open-*.bin`) | MIT (Copyright (c) 2026 shuntilettuce) |
| Clean dictionary (`kkc_lex_clean.bin`, `kkc_variants_clean.tsv`) | MIT for the publisher's own part; the parts from Mozc are BSD 3-Clause, the IPAdic license and public domain (`LICENSES\shuntelligence-open-v2.txt`) |
| `src/sexp.cc`, `src/sexp.h` (derived from Mozc) | BSD 3-Clause (`LICENSES\mozc.txt`) |
| MSVC runtime (statically linked) | Redistributable under the Visual Studio license |

## Acknowledgements

This project is built on the following software. We express our utmost respect and gratitude to
its creators and contributors:

- **[shunti IME / shuntelligence Open](https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next)**
  - Copyright (c) 2026 shuntilettuce
  - Licensed under the MIT License
- **[Mozc](https://github.com/google/mozc)**
  - Copyright 2010-2021, Google Inc.
  - Licensed under the BSD 3-Clause License

This project is not affiliated with the author of shunti IME or with Google.

---

<p align="center">Copyright © 2026 elecxzy project</p>
