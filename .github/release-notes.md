A prebuilt `shunti_emacs_helper.exe` for using the shunti IME conversion engine (shuntelligence Open) as a `C-\` input method in GNU Emacs on Windows (x64), through Mozc's official `mozc.el`. No IME to install and no conversion server.

Windows (x64) の GNU Emacs で、shunti IME の変換エンジン（shuntelligence Open）を Mozc 公式の `mozc.el` から `C-\` の入力メソッドとして使うための、`shunti_emacs_helper.exe` のビルド済み版です。IME のインストールも変換サーバーも要りません。

### Contents / 中身

`{ZIP_NAME}`

| File | Contents |
|:---|:---|
| `shunti_emacs_helper.exe` | The helper / helper |
| `kkc_lex_clean.bin` / `kkc_variants_clean.tsv` | Dictionary and spelling-variant table / 辞書・表記ゆれの表 |
| `shuntelligence-open-S9.bin` | Conversion model / 変換モデル |
| `LICENSES\` | License texts / ライセンス文 |
| `README.md` / `README.en.md` | Setup and usage (Japanese / English) / 設定と使い方（日本語 / 英語） |

Extract it, keep the files together, and set up Emacs as in the README ("Use from Emacs" / 「Emacs で使う」). `mozc.el` is not included: use Mozc's.

展開してファイルを同じフォルダに置き、README の「Emacs で使う」のとおりに設定してください。`mozc.el` は含まないので、Mozc のものを使ってください。

### Built from / ビルド元

Built by GitHub Actions. / GitHub Actions でビルドしています。

| | |
|:---|:---|
| This repository | `{VERSION}` |
| shunti IME `desktop/core` | [`{UPSTREAM_SHORT}`](https://github.com/{UPSTREAM}/commit/{UPSTREAM_COMMIT}) |
| Engine, dictionary, model | [`{RELEASE}`](https://github.com/{UPSTREAM}/releases/tag/{RELEASE}) |
| Compiler | MSVC (Visual Studio 2022) |

### Licenses / ライセンス

The engine, `desktop/core` and the model are MIT (Copyright (c) 2026 shuntilettuce). The dictionary is MIT for the publisher's own part, and BSD 3-Clause, the IPAdic license and public domain for the parts from Mozc. The helper's S-expression code is derived from Mozc (BSD 3-Clause). Their license texts are in `LICENSES\`; keep them with the files when you pass them on. This project is not affiliated with the author of shunti IME or with Google.

エンジン・`desktop/core`・モデルは MIT、辞書は独自の部分が MIT、Mozc 由来の部分が BSD 3-Clause・IPAdic ライセンス・パブリックドメインです。helper の S 式の処理は Mozc を元にしています（BSD 3-Clause）。ライセンス文は `LICENSES\` にあるので、人に渡すときは一緒に渡してください。このプロジェクトは shunti IME の作者・Google とは関係のない、個人によるものです。

SHA-256 (`{ZIP_NAME}`): `{ZIP_SHA256}`
