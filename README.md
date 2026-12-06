[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![Zenn](https://img.shields.io/badge/Zenn-kurouna-blue)](https://zenn.dev/kurouna)
[![X](https://img.shields.io/badge/X-elecxzy-black)](https://x.com/elecxzy)

**日本語** | [English](README.en.md)

# shunti-emacs-standalone

Windows の GNU Emacs で、[shunti IME](https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next)
の変換エンジン（shuntelligence Open）を `C-\` の入力メソッドとして使うためのビルドキットです。
変換エンジンを内蔵した `shunti_emacs_helper.exe` を MSVC でビルドします。

`shunti_emacs_helper.exe` は Mozc の `mozc_emacs_helper` と同じ S 式のやりとりをするので、
Emacs 側は Mozc 公式の `mozc.el` をそのまま使います。helper のパスを差し替えるだけで、
[mozc-emacs-standalone](https://github.com/kurouna/mozc-emacs-standalone) と入れ替えられます。

- IME のインストールも、変換サーバーも要りません
- 辞書と変換モデル（既定は S9）で、文脈に合った候補を選びます。打っている途中から候補（予測）も出ます
- 選んだ候補は学習し、次に起動したときも覚えています
- Emacs 側は Mozc 公式の `mozc.el` です（GUI でも `-nw` でも同じ）

このリポジトリにあるのはビルドスクリプト・パッチ・追加ソースだけで、変換エンジン・辞書・
モデルはビルド時に配布元から取得し、`upstream.json` の SHA-256 で確かめます。ビルド済みの zip は
[Releases](https://github.com/kurouna/shunti-emacs-standalone/releases) から入手できます。

## 仕組み

```
Mozc:    Emacs ─(S式)─ mozc_emacs_helper.exe  （Mozc のエンジン＋辞書を内蔵）
shunti:  Emacs ─(S式)─ shunti_emacs_helper.exe（shunti のエンジン、辞書とモデルは exe の隣のファイル）
```

helper は shunti IME の入力処理（`desktop/core` の `Composer`）をそのまま使い、その表示を Mozc の
返答の形（`preedit`・`candidate-window`・`result` など）に置き換えて返します。

## ダウンロード

[Releases](https://github.com/kurouna/shunti-emacs-standalone/releases) の
`shunti-emacs-standalone-<版>-win-x64.zip` を展開します。中身は次のとおりで、exe と辞書・モデルは
同じフォルダに置いてください。

| ファイル | 中身 |
|:---|:---|
| `shunti_emacs_helper.exe` | helper |
| `kkc_lex_clean.bin` / `kkc_variants_clean.tsv` | 辞書・表記ゆれの表 |
| `shuntelligence-open-S9.bin` | 変換モデル |
| `LICENSES\` | ライセンス文 |

`mozc.el` は含みません。[Mozc](https://github.com/google/mozc/blob/master/src/unix/emacs/mozc.el)
のもの、または mozc-emacs-standalone の zip に入っているものを使ってください。

## 必要なもの

- Windows 10 / 11（x64）
- ビルドするなら: Visual Studio 2022 か Build Tools for Visual Studio 2022（「C++ によるデスクトップ開発」）、
  Git（パッチを当てるのに `git apply` を使います）、PowerShell、ネット接続（約 75 MB を取得します）

AVX2 があればそれを使い、無ければ使わずに動きます（実行時に選びます）。

## ビルド

```powershell
.\build.ps1
```

`dist\` に exe・辞書・モデル・`LICENSES\` ができます。取得したファイルは作業ディレクトリ
（既定は `%TEMP%\shunti-build`）に残り、ハッシュが合うものは次から取得し直しません。

```powershell
# 作業ディレクトリ・出力先・モデルを変える場合
.\build.ps1 -WorkDir D:\work\shunti -OutDir D:\emacs\shunti -Model XS6
```

`-Model` は `S9`（既定）・`M5`・`XS6`・`PureXS2` です。どれも `upstream.json` で SHA-256 を固定しています。

## Emacs で使う

`mozc.el` を置いた場所と、`shunti_emacs_helper.exe` を置いた場所（例では `~/.emacs.d/shunti/`）を
指定します。

```elisp
(add-to-list 'load-path (expand-file-name "mozc" user-emacs-directory))
(require 'mozc)
(setq mozc-helper-program-name
      (expand-file-name "shunti/shunti_emacs_helper.exe" user-emacs-directory))
(setq default-input-method "japanese-mozc")
```

これで `C-\` で ON/OFF できます。

| キー | 働き |
|:---|:---|
| スペース | 変換・次の候補 |
| Enter | 確定 |
| → / ← | 文節を移る（変換中） |
| 1〜9 | 候補を選ぶ（変換中） |
| Tab | 打っている途中の候補（予測）を選ぶ |
| F6〜F10 | ひらがな・カタカナ・半角カタカナ・全角英数・半角英数 |
| Esc / `C-g` | 変換中は読みに戻る、読みのときは取り消し |

- 学習とユーザー辞書は `%APPDATA%\shunti-emacs-standalone\`（`learned.json`・`userdict.json`・
  `style.json`）に保存されます。消せば学習前に戻ります。別の場所に置くには `--profile_dir` に
  絶対パスを渡します。ディレクトリが無ければ作ります

  ```elisp
  (setq mozc-helper-program-args
        (list "--suppress_stderr"
              (concat "--profile_dir=" (expand-file-name "shunti/profile" user-emacs-directory))))
  ```

- shunti IME は、長い読みの前の方を固定していき、末尾の何文字かだけを変換し直します。その字数は
  最初の変換にかかった時間から決めます。決めた字数にしたいときは `--keep=N` を渡します

### 設定（settings.json）

`--profile_dir` の `settings.json` に書いた設定を使います（既定では
`%APPDATA%\shunti-emacs-standalone\settings.json`）。ファイルが無いか空なら既定のままです。キー名と値は
shunti IME の `settings.json` と同じで、helper は下の項目だけを読みます（挨拶の `settings` に一覧があります）。
書いていない項目・型の違う値は既定のまま、範囲の外の数は範囲に収めます。

```json
{ "space_fullwidth": false, "punct": 1 }
```

| キー | 既定 | 働き |
|:---|:---|:---|
| `space_fullwidth` | `true` | 打っていないときのスペースを全角にする（Shift で逆）。`false` で常に半角 |
| `punct` | `0` | 句読点：0 = 、。 1 = ，． 2 = 、． 3 = ，。 |
| `digits_fullwidth` | `false` | 数字を全角で入れる |
| `numpad` | `0` | テンキー：0 = いつも半角、1 = 数字の設定に合わせる、2 = いつも全角 |
| `half_symbols` | `""` | 半角で入れる記号（例 `"!?()"`） |
| `live` | `true` | 打っている間も候補を出す |
| `live_display` | `false` | ライブ変換：スペースを押す前から変換して見せる |
| `live_commit` | `true` | 長い入力の前の方を固定していく |
| `punct_commit` | `false` | 句読点を打ったら確定する |
| `caps_alpha` | `false` | 大文字で打ち始めたら英字のまま |
| `latin_auto` | `true` | ローマ字で打った英単語を文脈で英字にする |
| `typo_fix` | `true` | ローマ字の打ち間違いを直す |
| `typo_level` | `1` | 直しの強さ：0 控えめ・1 普通・2 強め |
| `page_size` | `9` | 候補の 1 ページの数（5〜9） |

- 変えたら helper を起動し直す必要はありません。何も打っていないときに次のキーを押すと読み直します
  （打っている途中の変換には、次に打ち始めるまで効きません）
- ファイルを消すと既定に戻ります。JSON として読めないファイルのときは、直前の設定のまま動き、
  ファイルには触りません
- helper がこのファイルを書き換えることはありません。書き換える側は、一時ファイルに書いてから
  置き換えると、書きかけを読まれません

### 動作確認

helper 単体で「かんじ」を変換・確定できるかを確かめられます。最後の行に `(result ...)` が出れば
OK です。学習が残らないよう、一時ディレクトリを `--profile_dir` に渡しています。

```powershell
$p = Join-Path $env:TEMP "shunti-check"; "(0 CreateSession)`n(1 SendKey 1 107)`n(2 SendKey 1 97)`n(3 SendKey 1 110)`n(4 SendKey 1 106)`n(5 SendKey 1 105)`n(6 SendKey 1 space)`n(7 SendKey 1 enter)" | .\dist\shunti_emacs_helper.exe --suppress_stderr "--profile_dir=$p"
```

プロトコルのテスト（Python 3）は次のとおりです。

```powershell
py -I tests\test_protocol.py
```

`mozc.el` から使えるかは、手を入れていない `mozc.el` を Emacs のバッチモードで動かすテストで確かめます
（Emacs が要ります）。挨拶・変換・確定・取り消し・`mozc-mode` の入れ直し・`settings.json` を、候補の表示の 2 つの型
（overlay と echo-area）で試します。

```powershell
.\tests\run-mozc-el-compat.ps1 -Helper dist\shunti_emacs_helper.exe
```

`mozc.el` は、mozc-emacs-standalone がビルドする Mozc と同じ版の公式のものを取得し、SHA-256 を確かめて
使います（`-MozcEl` で別のものを渡せます）。helper は一時ディレクトリの profile で動き、テストは既定の
profile（`%APPDATA%\shunti-emacs-standalone`）に触れていないことも確かめます。

## mozc.el との互換性

この helper は、Emacs の素の `mozc.el` から使えることを最優先にしています。helper に機能を足すときは
次を守ります。

- 既存のコマンド（`CreateSession`・`DeleteSession`・`SendKey`、既にある `SendCommand`）の受け付け方・
  返事・出力の項目を変えない。挨拶と出力は項目を足すだけで、削ったり意味を変えたりしない
- 新しい機能は、フロントエンドが自分から送ったときだけ動く（`mozc.el` は `SendCommand` を送らない）
- 挨拶は 1 行の正しい S 式のままにする（`mozc.el` は挨拶を `read` で読み、`mozc-emacs-helper`・
  `version`・`config` だけを使う）
- 上の互換テストが通らない版は出さない

## Mozc 版との違い・制限事項

- **`mozc-user-dict.el` と `mozc-config.el` は使えません**：どちらも Mozc のファイルを読み書きする
  ものです。設定は `settings.json`（上の「設定」）で変えます
- **追加のコマンド**：`SendCommand` は Mozc 版と同じ `convert-reverse`（再変換）と `undo`（確定の
  取り消し）に加えて、`set-context "文字列"`（カーソルの前の文を渡し、次の変換の手がかりにする）を
  受け付けます。`mozc.el` はどれも使いませんが、エディタ側から呼べます（挨拶の `send-command` に
  一覧があります）。再変換できるのは、この helper が最近確定した文字列と、かなの文字列です。
  `set-context` は直後の `SendKey` にだけ効き、そのキーで読みを打ち始めたときに使います。渡した文は、
  確定した文と同じく学習の記録（`--profile_dir`）に残ります
- **同じ `--profile_dir` を複数の helper で同時に使う場合**：学習は helper ごとにファイルへ丸ごと
  書くので、互いに上書きすることがあります。変換はどの Emacs でもできます
- **辞書**：システム辞書は配布元のものです。足せるのはユーザー辞書（`userdict.json`）だけです

## 中身

| パス | 中身 |
|:---|:---|
| `build.ps1` | 取得・ハッシュの確認・パッチ・MSVC でのビルド・`dist\` への配置 |
| `upstream.json` | 上流のコミット・リリースと、取得する全ファイルの SHA-256 |
| `patches/` | `desktop/core` へのパッチ（変換中の文節ごとの読みを表示に足す） |
| `src/main.cc` | helper 本体（S 式のやりとり・セッション・Mozc の返答の形への置き換え） |
| `src/sexp.cc` | S 式の字句解析と文字列のクォート（Mozc から移植） |
| `tests/` | プロトコルのテスト・mozc.el 互換テスト |

## 上流を新しい版に更新する

`upstream.json` のコミット・リリース名・各ファイルの SHA-256 とサイズを書き換え、`.\build.ps1` と
テストを通します。パッチが当たらなくなったら `patches/` を作り直します。

## License / ライセンス

This software is released under the [MIT License](./LICENSE). `src/sexp.cc` and `src/sexp.h` are derived from Mozc; the Mozc copyright notice is in [LICENSE.mozc](./LICENSE.mozc).  
本ソフトウェアは [MIT License](./LICENSE) のもとで公開されています。`src/sexp.cc` と `src/sexp.h` は Mozc を元にしており、Mozc の著作権表示は [LICENSE.mozc](./LICENSE.mozc) にあります。

リポジトリ自体には変換エンジン・辞書・モデルは含まれません。リリースの zip にも、自分で
ビルドしたものにも、次のものが含まれます。ライセンス文は `LICENSES\` にあり、`build.ps1` も
`-OutDir` の `LICENSES\` に書き出します。人に渡すときは一緒に渡してください。

| 含まれるもの | ライセンス |
|:---|:---|
| shuntelligence Open のエンジン・shunti IME の `desktop/core` | MIT（Copyright (c) 2026 shuntilettuce） |
| 変換モデル（`shuntelligence-open-*.bin`） | MIT（Copyright (c) 2026 shuntilettuce） |
| クリーン辞書（`kkc_lex_clean.bin`・`kkc_variants_clean.tsv`） | 独自の部分は MIT。Mozc 由来の部分は BSD 3-Clause・IPAdic ライセンス・パブリックドメイン（`LICENSES\shuntelligence-open-v2.txt`） |
| `src/sexp.cc`・`src/sexp.h`（Mozc を元にしたもの） | BSD 3-Clause（`LICENSES\mozc.txt`） |
| MSVC ランタイム（静的リンク） | Visual Studio のライセンスで再配布が認められているもの |

## Acknowledgements / 謝辞

This project is built on the following software. We express our utmost respect and gratitude to
its creators and contributors:

本プロジェクトは、以下のソフトウェアの上に成り立っています。これらを生み出した開発者および
コミュニティの皆様に、最大限の敬意と謝意を表します。

- **[shunti IME / shuntelligence Open](https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next)**
  - Copyright (c) 2026 shuntilettuce
  - Licensed under the MIT License
- **[Mozc](https://github.com/google/mozc)**
  - Copyright 2010-2021, Google Inc.
  - Licensed under the BSD 3-Clause License

このプロジェクトは shunti IME の作者・Google とは関係のない、個人によるものです。  
This project is not affiliated with the author of shunti IME or with Google.

---

<p align="center">Copyright © 2026 elecxzy project</p>
