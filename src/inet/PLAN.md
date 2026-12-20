# WebClient と AiHttp の改良計画

## 実装チェックリスト

同じ優先度では上から順に進める。各項目は対応する回帰テストが通った時点で完了とする。

### P0　通信の待ち時間を制限し、キャンセルで終了できるようにする

- [x] 01　両クライアントで使えるローカル試験環境と、ハング時に子プロセスを回収する仕組みを用意する。
- [x] 02　WebClient のエラー伝搬を修正し、ソケットと TLS の所有権を整理する。
- [x] 03　リクエストごとの期限・キャンセルトークンと、ノンブロッキング I/O の共通待機処理を導入する。
- [x] 04　DNS 名前解決と IPv4・IPv6 の接続競合で、遅い処理に待たされないようにする。
- [x] 05　HTTP、既存の CONNECT、TLS、HTTPS の送受信と切断に期限とキャンセルを適用する。
- [x] 06　AiHttp は QCoreApplication 未生成時にエラーを返す。
- [x] 07　AiApiBridge から両クライアントへ同じタイムアウトとキャンセルを渡し、失敗理由を AiResult に反映する。

### P1　Guitar と extra/chat で WebClient を代替利用できるようにする

- [x] 08　モデル一覧取得と接続テストを GUI スレッドから分離し、操作中のキャンセルと画面終了を検証する。
- [x] 09　プロキシ選択と除外判定を共通化し、IPv6・明示ポートを含む接続先を正しく扱う。
- [x] 10　HTTP プロキシ、HTTPS 宛ての CONNECT、Basic プロキシ認証を整備する。
- [x] 11　不完全な応答を検出し、AI 通信の本文上限を両クライアントで統一する。

### P2　対応環境と接続再利用の範囲を広げる

- [x] 12　SOCKS5 の認証、名前解決、IPv4・IPv6 接続に対応する。
- [x] 13　Keep-Alive の再利用条件と切断後の処理を検証する。

## 目標と範囲

本番の AI 通信には [AiHttp](../ai/AiHttp.h) を使う。[WebClient](webclient.h) は Qt に依存しない
ソケット＋OpenSSL の汎用クライアントとして維持し、通信障害の切り分けと代替手段に使う。
[AiApiBridge](../ai/AiApiBridge.cpp) の `USE_AI_HTTP` を 1 または 0 にしてビルドし、
同じ設定と模擬サーバーで成功・失敗・中断の結果を比較できるようにする。

- AiHttp の対象はチャットとモデル一覧取得。汎用 Cookie 管理、multipart 生成、全 HTTP メソッド対応は対象外。
- WebClient は [AbstractInetClient](inetclient.h) と既存の同期 GET・POST を維持する。
  GitHub API やアバター取得などの利用箇所に、AI 専用のサイズ制限や設定を一律に適用しない。
- HTTP/2 の自前実装は対象外。gzip 自動展開、プロキシ自体への TLS 接続、AiHttp の
  `Retry-After` 取得は利用要件が具体化した段階で検討する。

## P0 の実装と検証

- [通信試験の手順](../../tests/Inet/README.md) に従って両クライアントを検証する。
  Linux では名前解決と TCP 接続の遅延をリンク時に模擬し、外部ホストに依存せず再現する。
- AI 以外の既存の GET・POST は従来どおり時間制限を指定しない。
  新しいオーバーロードは `RequestOption` の `timeout_ms`、`connect_timeout_ms`、
  `cancelled`、`max_response_size` を受け取る。数値の 0 は個別の制限なしを表す。
- WebClient 選択時、Qt メインスレッドからの呼び出しでは通信を別スレッドで処理し、
  呼び出し元のイベントループでキャンセルを受け付ける。既存のワーカーからは直接実行する。
  モデル設定画面の通信は P1 で専用のワーカーに移した。

### 01–02　試験環境と失敗時の後始末

最初に正常な GET・POST、HTTP 4xx・5xx の本文取得、TLS 証明書検証を固定する。
WebClient は呼び出し元のイベントループを回さないため、模擬サーバーは別スレッドか別プロセスで動かす。
無応答などの試験は子プロセスに隔離し、親側の独立した期限で強制終了と回収を行う。

[webclient.cpp](webclient.cpp) の `getpost()` で `http_getpost()` と `https_getpost()` の失敗を伝搬する。
送信失敗、正常な EOF、受信エラーを区別し、失敗時は不完全な本文と再利用できない接続を破棄する。
接続候補のソケットと SSL オブジェクトは RAII で管理し、成功時のみ所有権を移す。
異常終了時に TLS の終了通知を無期限に待たない。

### 03–05　期限とキャンセル

[WebClient::RequestOption](webclient.h) に全体タイムアウト、任意の接続タイムアウト、
キャンセルトークン、本文上限を追加する。既存の呼び出し用にオプションなしの API を残す。
リクエストごとの状態は共有の WebContext から分離する。

| 項目 | 方針 |
|---|---|
| 全体期限 | `std::chrono::steady_clock` で開始時に一度だけ算出する。受信のたびに延長しない |
| AI 設定 | [AiTransport.h](../ai/AiTransport.h) の既定 120 秒、指定範囲 1〜86,400 秒を使う。モデル一覧はページごとに適用する |
| 接続期限 | DNS、TCP、プロキシ交渉、TLS 確立を含む。設定時は全体期限との早い方を使う。30 秒を候補とし、AI 経路では当初は全体期限のみを使う |
| キャンセル | 開始前、各段階の移行時、送受信の反復中、待機の前後で確認する。待機を区切る場合は 25 ms を目安とする |
| 受信待ち | 長時間の推論を許容するため、当初は全体期限以外のアイドル制限を設けない |

- Linux は `poll()`、Windows は `WSAPoll()` を使用する。割り込み後も残り時間を再計算する。
  接続可能の通知後は `SO_ERROR` を確認する。部分送信と再試行に対応する。
- [InetResolver](inetresolver.cpp) の同期 `getaddrinfo()` と、現在の `inet_connect()` が両スレッドを
  `join()` する処理を分けて見直す。片方が成功したら他方の接続候補を閉じ、遅い名前解決の完了を待たない。
- DNS は IPv4 と IPv6 の結果を独立して受け取る。数値アドレスは直接接続する。
  OS の同期名前解決は中断後も戻るまで動作するため、入力と結果は専用ワーカーが所有し、呼び出し元の参照を保持しない。
  同時実行は全体で最大 16 件とし、2 件分の空きがなければキューに積まず `ResolveFailed` を返す。
- `SSL_connect()`、`SSL_read()`、`SSL_write()` の結果を `SSL_get_error()` で判定し、
  `WANT_READ` と `WANT_WRITE` が要求する方向に待機する。証明書検証とホスト名検証は維持する。

### 06–07　AI 通信との接続

AiHttp は Qt の通信オブジェクトを作る前に初期化状態を確認する。extra/chat の
`QCoreApplication` 生成は維持する。WebClient では [InetClient::Error](inetclient.h) に失敗理由と
発生段階を保持し、AiApiBridge で [TransportError](../ai/AiTransport.h) と利用者向けメッセージに変換する。
Qt や生成 AI 固有の型を WebClient に持ち込まない。

**P0 の完了条件**　両クライアントで、無応答と少量ずつ続く応答が全体期限で終了する。
接続前・接続中・通信中のキャンセルをタイムアウトと区別でき、中断後の次のリクエストが成功する。
AiHttp は Qt 未初期化でもハングしない。DNS 遅延、TLS 交渉停止、送信先が読み取らない場合も試験する。

## P1 の実装と検証

### 08　GUI からの利用

[SelectAiModelDialog](../SelectAiModelDialog.cpp) のモデル一覧取得と接続テストはワーカーで実行する。
進捗ダイアログからキャンセルでき、画面終了時には通信を中止してワーカーの終了を待つ。
モデル、エンドポイント、認証情報、タイムアウトは開始時に確定する。閉じた画面に結果を返さず、
失敗やキャンセルで入力中のモデル ID とエンドポイントを消さない。

### 09–10　プロキシ

[AiProxy.h](../ai/AiProxy.h) で [platform.cpp](../platform.cpp) と [QtProxy.h](QtProxy.h) を使い、
接続先ごとに経路を決定する。WebClient の WebContext には認証情報を分離した WebProxy を渡す。
SOCKS5 の指定時は HTTP 用の転送ヘッダーを付けず、トンネルを通して接続先と直接通信する。

- Guitar の自動・手動・無効設定、extra/chat の環境変数、Windows 自動設定の優先順を AiHttp と揃える。
  `HTTP_PROXY`、`HTTPS_PROXY`、`NO_PROXY` と小文字表記を扱う。無効なプロキシ設定で黙って直接接続しない。
- localhost とループバックは直接接続とする。除外条件はドメイン境界、ポート、IPv4・IPv6、CIDR、`*` を試験する。
- [InetClient::URL](inetclient.cpp) の IPv6 リテラル解析を確認する。HTTP の Host と CONNECT の宛先には
  接続先サーバーのホストとポートを使い、プロキシのアドレスと混同しない。
- CONNECT は 64 KiB を上限にヘッダー終端まで分割受信し、
  ステータス行の 2xx、407、その他の失敗を区別する。交渉にも P0 の期限とキャンセルを適用する。
- `Proxy-Authorization` はプロキシへの要求に限定し、トンネル内の要求に混ぜない。
  CONNECT に AI の認証情報を含めない。資格情報付きのリダイレクトは自動追従しない。
  認証情報、クエリ付き URL、プロンプト、差分、未加工のプロキシ応答を診断に出さない。

### 11　応答の完全性と上限

AI 通信の本文上限は [AiTransport.h](../ai/AiTransport.h) の 4 MiB を共通で使う。
WebClient は Content-Length、chunked、切断まで読む応答のいずれでも、本文を追加する前に上限を検査する。
チャンクは受信時に復号し、サイズ行や区切り、トレーラーの終端に不備があれば本文を破棄する。

AiHttp は QNetworkReply が報告する通信エラーと、残っている Content-Length を検査する。
Qt が復号時にエラーを報告しない場合、元のチャンクの区切りは検査できない。
今回の Linux 環境では、不正なサイズ行、データ直後の不正な改行、最後の空行の欠落が該当した。
[ローカル試験](../../tests/Inet/transport_test.py) ではこれらを WebClient で検証し、
本文の途中切断とゼロチャンクの欠落は両クライアントで検証する。

**P1 の完了条件**　Guitar と extra/chat の両ビルドで直接接続、HTTP プロキシ、CONNECT、
認証成功・失敗、除外設定の結果が一致する。GUI で問い合わせ中にキャンセル・終了できる。
4 MiB ちょうどの本文は受理し、1 バイト超過と途中切断は不完全な本文を返さず失敗する。

## P2 の実装と検証

- **12　SOCKS5**　認証なしとユーザー名・パスワード認証、IPv4・IPv6・ドメイン名指定、
  プロキシ側の名前解決に対応した。WebClient は設定された認証方式だけを提示し、
  方式選択、認証、接続要求、応答アドレスの受信に同じ期限とキャンセルを適用する。
  AiHttp では数値アドレスに限って Qt のプロキシ経由の名前解決を無効化する。
- **13　Keep-Alive**　WebClient が保持する接続は 1 本とする。接続先、HTTP バージョン、
  プロキシと認証情報、要求に追加したヘッダー、クエリ、TLS の検証設定と信頼する証明書が一致し、
  応答が完了した場合に限って再利用する。HTTP/1.1 同士では既定で接続を維持し、HTTP/1.0 では
  明示的な Keep-Alive 応答を必要とする。どちらも Connection の close 指定を優先する。
  切断、応答未完了、中断、上限超過時は接続を破棄する。再利用の直前に切断を検査し、
  送信開始後の失敗時には POST を自動再送しない。

AiApiBridge では従来どおりリクエストごとにクライアントを作成し、WebClient の接続再利用を無効にする。
接続再利用の試験では同じ WebClient インスタンスに連続して要求を渡す。

**P2 の完了条件**　SOCKS5 の各方式で正常系と失敗系が通り、連続要求で接続の再利用と破棄を確認できる。

## 検証方法

- [git_execution_tests.cpp](../../tests/GitExecution/git_execution_tests.cpp) の通信試験、
  [ai_models_tests.cpp](../../tests/GitExecution/ai_models_tests.cpp) のモデル一覧試験、
  [ai_proxy_tests.cpp](../../tests/GitExecution/ai_proxy_tests.cpp) のプロキシ試験を拡張する。
  [tls_test.py](../../tests/GitExecution/tls_test.py) で未信頼証明書の拒否も確認する。
- ループバックサーバー、一時設定、合成認証情報を使う。DNS 遅延は試験用の名前解決処理で再現する。
  送信先ごとにヘッダーを検査し、ログとエラーメッセージへの機密情報の混入も確認する。
- [開発手順](../../AGENTS.md) に従い、切り替えごとに Guitar を先に再ビルドし、同じ構成の
  GitExecutionTest と extra/chat を検証する。Linux の offscreen 試験と Windows の実機試験は別に記録する。
