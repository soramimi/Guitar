# 端末高速化 実装計画

| チェック | 優先順位 | 作業 | 完了条件 |
|---|---|---|---|
| ☑ | 0 | 現状のボトルネックを計測 | 端末解析、全履歴の文字列化、行追加、レイアウト、描画、PTY受信を計測済み |
| ☑ | 1 | ベンチマークと比較用テストを整備 | 同じ入力と条件で変更前後を比較できる |
| ☑ | 2 | 端末画面を差分反映 | 1行の追加や書き換えで全履歴を走査せず、差分適用後の画面が全量反映と一致する |
| ☑ | 3 | スクロールバックに上限を導入 | 古い履歴を削除しても座標と索引が整合し、10万行を出力しても上限到達後のメモリ使用量が頭打ちになる |
| ☑ | 4 | 出力と画面反映をまとめる | 大量出力中もGUIが応答し、入力エコー・端末返信・最終出力が順序どおり届く |
| ◐ | 5 | Guitar本体と各PTYバックエンドを検証 | Guitar本体への適用とLinuxでの検証は完了。Windows ConPTY Direct／Workerの実機確認が残る |
| ☑ | 6 | 追加のスレッド分離を判断 | Linuxで計測し、端末解析と差分生成はGUIスレッドで継続する方針を決定 |

この計画は [PLAN.mdのP4](PLAN.md#p4-ターミナル投影の差分更新とスクロールバック制限) の実装順と検証方法を具体化する。
通常画面と代替画面のテキスト、色、カーソル、履歴、スクロール操作を保ちながら、通常の出力反映時間を蓄積済みの履歴行数から切り離す。

## 計測済みの基準値

Linux、Qt 6.12、リリース相当、80列×25行、約60文字のログ。履歴を用意してから1行ずつ160回追加した。
追加時間は描画を除いた中央値と95パーセンタイル（p95）、文字列化と行処理は1回あたりの平均。
メモリ増加は履歴を投入する前後のプロセスの常駐メモリ（RSS）の差。

| 追加前の履歴 | 1行追加の中央値 | 1行追加のp95 | 全履歴の文字列化 | RSS増加 |
|---:|---:|---:|---:|---:|
| 1,000行 | 0.84 ms | 0.99 ms | 0.76 ms | 4.6 MiB |
| 5,000行 | 4.39 ms | 4.67 ms | 4.09 ms | 24.1 MiB |
| 10,000行 | 8.67 ms | 9.00 ms | 8.03 ms | 49.0 MiB |
| 20,000行 | 17.24 ms | 17.68 ms | 15.93 ms | 98.8 MiB |

- 5,000行時の末尾挿入と索引登録は平均0.39 µs、変更行のレイアウトと索引更新は平均1.68 µs。端末は `NoWrap` で、可視25行のオフスクリーン描画は履歴行数によらず約3 msだった。
- 履歴5,000行からの1,024行追加は、描画を除く合計で1行ずつなら4.52秒、32行ずつなら147 ms、128行ずつなら41 msだった。
- `TextEditorApp` のPTYで履歴5,000行から8,192行を受信した場合、受信のみで約23〜27 ms、画面反映込みで約325〜338 msだった。1 ms周期で監視したGUIタイマーの最大間隔は、画面反映込みで約76〜98 msだった。Guitar本体の結果は優先順位5に記載する。

## 優先順位1　ベンチマークと比較用テスト

- 同一入力、フォント、端末サイズ、履歴件数、ビルド設定で実行できる手順を用意する。端末パーサー、変更行の文字列化、Documentの行挿入・削除、レイアウト・索引、描画、PTY受信を分けて集計する。
- 各更新の中央値・p95・最大値に加え、連続出力の処理時間、GUIタイマーの間隔、入力からエコーが表示されるまでの時間、RSSの推移を記録する。強制描画とQtの通常の描画要求は別々に測る。
- 基本ケースは履歴0〜20,000行への単行追加、CRによる進捗表示、色属性の切り替え、UTF-8やCSIが分割された小さいチャンク、10万行の連続出力とする。差分更新のテストでは全量投影を参照結果として残す。

### 再計測の手順

Linuxで、このディレクトリから実行する。フォントは DejaVu Sans Mono を使用する。
第2引数は開始時の履歴行数、第3引数は処理件数、第4引数は1回あたりの件数で、省略時は1件。
優先順位2の計測を再現する場合は、`--unlimited-history` で履歴上限を解除する。

```sh
src="$PWD"
build=$(mktemp -d /tmp/terminal-benchmark.XXXXXX)
cd "$build"
qmake6 "$src/TextEditorCoreTest/TextEditorCoreTest.pro" CONFIG+=release CONFIG+=terminal_benchmark
make -j"$(nproc)"
export QT_QPA_PLATFORM=offscreen
for history in 0 1000 5000 10000 20000; do
	./TerminalBenchmark line "$history" 160 --unlimited-history
	./TerminalBenchmark progress "$history" 160 --unlimited-history
done
./TerminalBenchmark ansi 5000 1024 32
./TerminalBenchmark tiny 5000 16 4
./TerminalBenchmark clear 5000 5
./TerminalBenchmark line 5000 160 1 repaint
./TerminalBenchmark line 0 100000 256
./TerminalBenchmark line 0 100000 256 --unlimited-history
./TerminalBenchmark pty-raw 5000 8192
./TerminalBenchmark pty 5000 8192
./TerminalBenchmark echo 5000 1
```

`append` は描画を除いた出力反映時間。`row_insert_total_ms`、`row_remove_total_ms`、
`row_layout_and_index_ms` で行処理を確認できる。通常のQt描画と強制描画は、
それぞれ `event_loop_paint` と `forced_paint` に記録する。`pty-raw` と `pty` で受信と画面反映を比較できる。

## 優先順位2　変更行だけをDocumentに反映

1. `TerminalScreen` を端末画面の正本とし、画面消去、書き込み、スクロールで変化した行を記録する。変更セットには先頭削除件数、追加・変更された行、画面種別、カーソルと表示状態を含める。通常画面の履歴へ移った行は、その時点で確定した内容を扱う。
2. 追加・変更行だけを自己完結したANSI文字列へ変換する。カーソル移動・可視性の変更だけで済む場合は、本文の変換とレイアウトを省く。初回、画面切り替え、リサイズなどで全量の再構築が必要な場合は明示する。
3. `projectTerminalScreen()` から変更セットを一括適用する。行番号は先頭削除を反映した後の座標に統一し、`logical_lines`、`visual_lines`、`LineIndexMap` を同じ更新内で同期する。末尾が移動した場合は、文書内に残る旧最終行へ改行を付け、新しい最終行の末尾から改行を除く。キャッシュ失効、スクロールバー更新、再描画要求は反映単位でまとめる。
4. 全量投影と差分投影で、本文、ANSI属性、端末カーソル、履歴、索引が一致することを確認する。連続スクロール、行・画面消去、全角・結合文字、分割チャンク、代替画面切り替えとリサイズを含める。各反映で実際に直列化した行数も検査する。

**性能の判定**　単行追加やCR更新の直列化行数が変更行数に収まることを確認する。履歴上限を上げた計測設定で、1,000・5,000・10,000行の追加時間とCR更新のp95が履歴件数に比例して増えないことを再計測する。

関連実装は [TerminalScreen.cpp](TerminalScreen.cpp)、[AbstractTextEditorApplication.cpp](AbstractTextEditorApplication.cpp)、[TextEditorView.cpp](TextEditorView.cpp)。

### 実装後の比較

Linux、Qt 6.12、80列×25行で、差分導入前の実装（`de664313`）と差分導入後を同じハーネスで比較した。
出力反映時間のp95には描画を含めていない。

| 追加前の履歴 | 単行追加のp95（変更前 → 変更後） | CR更新のp95（変更前 → 変更後） |
|---:|---:|---:|
| 1,000行 | 0.999 ms → 0.015 ms | 0.662 ms → 0.005 ms |
| 5,000行 | 4.445 ms → 0.018 ms | 4.197 ms → 0.005 ms |
| 10,000行 | 9.338 ms → 0.014 ms | 8.876 ms → 0.007 ms |
| 20,000行 | 18.334 ms → 0.011 ms | 17.739 ms → 0.007 ms |

10万行の連続出力では、256行ごとの反映時間のp95は87.26 msから1.19 msに、
描画込みの総時間は19.36秒から1.50秒になった。履歴は全行を保持し、終了時のRSSは約536 MiBとなった。
以下の優先順位3で履歴上限を導入し、同じ条件でRSSを再計測した。

履歴5,000行からのPTY出力8,192行では、終了通知までの時間が337 msから62 msに、
GUIタイマーの最大間隔が89 msから21 msになった。同じ環境で入力から応答の描画までは約11 msだった。
Linuxの `TerminalScreenTest` 23件、`TextEditorCoreTest` 29件、`PtyProcessTest` 4件が通過した。

## 優先順位3　履歴の上限と先頭削除

- 上限の既定値は **5,000行または概算32 MiBの先に達した方**。`setTerminalScrollbackLimits()` で両方を変更でき、いずれかを0にすると履歴の保持を止める。概算値にセル領域、結合文字の動的領域、Documentの投影とキャッシュの見積もりを含める。
- 確定済みの古い行をdequeの先頭から削除する。出力で上限を超えた際は最大128行分の余裕を取り、Documentと `LineIndexMap` に対する先頭削除を反映ごとに一括で行う。
- 末尾への追従、残った履歴の閲覧位置と選択範囲、代替画面に入る前の通常画面の閲覧位置を削除行数で補正する。履歴の先頭が削除された場合、閲覧位置を残存履歴の先頭に合わせる。
- Linuxで10万行を256行ずつ反映した結果、1万行処理時点から10万行終了までRSSは **約68 MiB** で推移し、終了時の履歴は4,896行だった。反映時間はp95が1.11 ms、最大1.31 ms。履歴5,000行から1行ずつ追加した試験ではp95が0.016 ms、最大0.29 msだった。

## 優先順位4　連続出力の集約とGUIの応答性

- `PtyProcessController` は待機時に10 msごとにPTYを確認し、1ターンに最大32 KiBをまとめて1回通知する。読取りの予算は4 ms。まだ出力がある場合はイベントループに制御を返し、次のターンで続ける。
- 受信バイトは順序どおり即座に解析し、端末返信も同じセッションへ即座に送る。16 KiB以上のバッチは最初の反映から10 msを目安に描画をまとめ、少量の出力は受信したターンで再描画を要求する。履歴上限の対象は解析済みの行で、PTYの未読バイトは順序を維持して処理する。
- リサイズはセッションごとに最新の要求をまとめ、順番に適用する。終了通知はプロセス回収後に出力キューが空になり、最終出力の同期反映を終えてから発行する。
- Linuxで履歴5,000行からPTY出力8,192行を受けた試験では、反映回数は32回から16回に減った。GUIタイマー間隔のp95は約12 msから3〜6 msになり、終了通知までは変更前62 ms、変更後64〜71 msだった。10万行のPTY出力では6,300,000バイトを受信し、約0.48秒で完了した。GUIタイマー間隔のp95は4.9 msだった。

関連実装は [PtyProcessController.cpp](TextEditorApp/src/PtyProcessController.cpp)、[TextEditorView.cpp](TextEditorView.cpp)、[TextEditorAppのMainWindow.cpp](TextEditorApp/src/MainWindow.cpp)。
Linuxの `TerminalScreenTest` 25件、`TextEditorCoreTest` 33件、`PtyProcessTest` 4件、`LineIndexMap` 23件が通過した。

## 優先順位5　Guitar本体への適用と受入試験

- Guitar本体の10 msタイマーは、PTY出力を1ターン最大32 KiB、読取り予算4 msで集約する。イベントループへ制御を返し、端末ビューが連続出力の描画をまとめる。端末表示とプロンプト検出には受信バイト列を渡す。進捗はCR／LFで区切り、読取りをまたいで行を組み立てる。
- プロセス回収と最終出力の排出をイベントループ上で進める。キューが空になってから完了コールバックを実行し、`complete(request_id)` で次のGit要求を解放する。
- Linux POSIX PTYではGuitarを再ビルドし、`GitExecutionTest` 72件、`TerminalScreenTest` 25件、`TextEditorCoreTest` 35件、`PtyProcessTest` 4件、`LineIndexMap` 23件が通過した。入力エコー、端末返信、リサイズ、停止・再起動、Vim終了時とPTY終了時の通常画面復元を確認した。FileTypePluginとIncrementalSearchPluginはGuitar起動時にロードできた。

### Guitar本体の計測

Linux／Qt 6.12、オフスクリーン。実際のGuitarのウィンドウとPOSIX PTYから、テスト用のGitコマンドで8,192行と分割された進捗を出力した。変更前は `1a0dde74` のログ経路。各条件を3回実行した。

| 条件 | 指標 | 変更前 | 変更後 |
|---|---|---:|---:|
| 1要求 | 受信したバイト数 | 516,140 | 516,140 |
| 1要求 | ログ反映回数 | 506〜507回 | 18〜19回 |
| 1要求 | 最終出力を受信するまで | 1,402〜1,617 ms | 547〜580 ms |
| 1要求 | GUIタイマーの最大間隔 | 167〜180 ms | 164〜177 ms |
| 2要求を連続投入 | 受信したバイト数 | 15,406〜23,598 | 516,154 |

旧経路では先行要求の出力が残ったまま次のGit要求が始まり、ログの一部が欠落した。新経路は3回とも最終出力を含めて受信順どおり保持した。GUIタイマーの計測にはGit操作の開始処理と描画も含まれる。

2要求の計測は、リリースビルドの `_build-git-execution` で次のコマンドを実行すると再現できる。XMLに受信量、反映回数、最大バッチ、経過時間、GUIタイマーの最大間隔を記録する。1要求の比較は、2回目の起動を省き、先行要求の最終出力を待つ計測用ビルドで行った。

```sh
QT_QPA_PLATFORM=offscreen GUITAR_SHUTDOWN_CHILD=1 timeout 20s ./GitExecutionTest \
	--gtest_filter=GitExecution.GuitarPtyLogBatchesOutputAndFlushesBeforeTheNextRequest \
	--gtest_output=xml:/tmp/guitar-pty-log.xml
```

### Windowsの受入試験

Windows実機でConPTY DirectとWorkerをそれぞれ選び、出力順、入力エコー、リサイズ、最終出力、停止後の再起動を確認する。Workerでは対応する `conpty-worker.exe` を同じ出力先に置く。全画面TUIを実行し、代替画面でのスクロールバー無効化と終了時の通常画面復元も確認する。

関連実装は [Guitar本体のMainWindow.cpp](../MainWindow.cpp)。PTYの変更は [processのAGENTS.md](../process/AGENTS.md) に従う。

## 優先順位6　解析のスレッド分離は計測に基づいて判断

**端末解析と差分生成はGUIスレッドで継続する。** Linuxの連続出力では解析・差分生成のp95は全ケースで約3.4 ms以内だった。既存の読取り予算4 msを比較の目安とした。Guitar本体で今回観測した長い待ち時間は、push完了コールバック内のファイル一覧更新で発生した。

### 計測結果

Linux／Qt 6.12、オフスクリーン、リリースビルド。出力は1バッチ最大32 KiB。表は各試行のp95の範囲で、Document反映は行と索引の更新時間を示す。`TextEditorApp` の各ケースは3回、Guitar本体の1要求は5回実行した。

| ワークロード | 解析＋差分生成 | Document反映 | GUIタイマー間隔 |
|---|---:|---:|---:|
| TextEditorApp、履歴5,000行からPTY出力8,192行 | 2.21〜3.33 ms | 0.36〜0.37 ms | 4.95〜5.63 ms |
| TextEditorApp、PTY出力10万行 | 1.91〜2.28 ms | 0.35〜0.36 ms | 5.17〜5.23 ms |
| 直接反映、履歴5,000行からANSI色付き16,800行を420行ずつ | 1.58〜1.86 ms | 0.29〜0.30 ms | — |
| Guitar本体、PTY出力8,192行 | 2.37〜2.92 ms | 0.26〜0.45 ms | 4.28〜5.16 ms |

- 短い進捗行の上書きとUTF-8／CSIの1バイト分割では、解析・差分生成のp95は0.002 ms以内だった。TextEditorAppの8,192行試験では、解析・差分生成が一度だけ6.19 msに達した。
- TextEditorAppのPTY出力10万行は0.51〜0.54秒で完了し、完了時のプロセスRSSは約73 MiB。入力からエコーが描画されるまでのp95は、待機時30回で10.2 ms、20,000行を継続出力する計測用負荷の最中20回で13.9 msだった。負荷時の最大値は42.7 msだった。
- Guitar本体では、完了コールバックのファイル一覧更新が33.8〜47.3 ms、GUIタイマーの最大間隔が39.2〜54.9 ms。1バッチの解析・差分生成は最大3.06 msだった。優先順位5で記録した約0.17秒の最大間隔は、今回の計測では再現しなかった。

### 再計測と分離の判断

優先順位1の手順で `TerminalBenchmark` をビルドし、次のコマンドを実行する。`parse`、`serialize`、`screen_model`（両者の合計）、`document_rows` が各バッチのp50・p95・最大値を出力する。

```sh
export QT_QPA_PLATFORM=offscreen
./TerminalBenchmark pty 5000 8192
./TerminalBenchmark pty 0 100000
./TerminalBenchmark ansi 5000 16800 420
./TerminalBenchmark progress 5000 160
./TerminalBenchmark tiny 5000 64 4
```

対象環境で解析・差分生成が繰り返しGUIの処理時間を支配し、入力エコーや描画に影響する場合は分離を再検討する。分離する場合はセッションごとに単一のワーカーが端末モデルを所有し、出力・リサイズ・画面切り替えの順序を保つ。変更セットはセッションID付きでGUIへ渡し、端末返信と最終出力の処理順を維持する。導入前後はGUIタイマーの間隔、入力エコーのp95、処理速度、RSS、キューの滞留量を比較する。WindowsのConPTY Direct／Workerは優先順位5の実機確認で測る。
