# Guitar — AI URL解析・関連処理の修正レビュー記録

対象: `soramimi/Guitar` / `codex`（確認時 HEAD: `8e550fb5531a1b834d9d5805ecffbf0a59cb4361`）

## 目的と現状

本書は開発者およびローカル環境の Codex が、今回の修正をレビューし、ビルド・回帰試験を行うための引き継ぎ資料である。修正コードはリモートに反映済みだが、コンパイル、実接続、Sanitizer、回帰テストの実行は未実施。以下の「修正」は実装意図を示し、検証済みを意味しない。

- ベース: `v1.5` → `fix/ai-url-parsing` → `codex`。
- 比較: https://github.com/soramimi/Guitar/compare/v1.5...codex
- `master`、`v1.5`、`src/common/toi.h` は変更しない方針。
- ローカル AI（llama.cpp、Ollama、LM Studio）および既存設定との互換性を維持する。
- 本書のチェック項目を実行し、結果を記録する。未確認の項目を成功扱いしない。

## コミット履歴

| SHA | 内容 | 対応項目 |
|---|---|---|
| `c2fc7ff` | Fix AI endpoint and model URI parsing | 初期修正 |
| `b7224e6` | Add AI URL parsing regression tests | 初期テスト |
| `8e9ef34` | Fix endpoint override state and IPv6 host rewriting | AI-01,02 |
| `38a4b2d` | Reject invalid AI endpoints before request construction | AI-03 |
| `02755e0` | Build AI endpoint paths and queries using QUrl | AI-04,08,09 |
| `02deb27` | Reset endpoint suffix when replacing complete chat URL | AI-05 |
| `2da72f3` | Correct Merge Gateway model provider detection | AI-06 |
| `a53e6d2` | Preserve local model defaults and model URI on configuration round trips | AI-07 |
| `7bcf3aa` | Bound HTML entity parsing and preserve byte encoding compatibility | HTML-01〜03 |
| `e730684` | Validate HTTP and SOCKS proxy endpoints | NET-01 |
| `e482f3e` | Support NO_PROXY ports, IPv6 and CIDR matching | NET-02 |
| `8e550fb` | Extend AI regression coverage for endpoint state and URL construction | TEST-01（部分対応） |

変更ファイル: `src/ai/GenerativeAI.cpp`, `src/ai/AiHttp.h`, `src/common/htmlencode.h`, `tests/guitar-ai-url-test.cpp`。

## 1. AI URL・モデル URI

### 初期修正: parse_host_port / parse_authority / Model::parse_model

従来は `toi<int>()` の consumed / overflowed を確認せず、`8080abc` を受理していた。また最初のコロンをポート区切りとみなすため IPv6 を扱えなかった。ローカルモデル URI ではプレフィックス除去後に再度 `://` を探索していた。

修正: `QUrl::StrictMode` を用い、HTTP/HTTPS の既定ポート 80/443 を補完。authority の userinfo、空ポート、範囲外ポートを拒否する。モデル識別子は authority と分離し、コロンやスラッシュを保持する。ホスト省略時は localhost とプロバイダ既定ポートを使う。`_generic_host_and_port()` は QUrl で再構築する。

| 入力 | 期待結果 |
|---|---|
| `http://localhost:8080/v1/` | localhost, 8080 |
| `https://example.com?x=1` | example.com, 443 |
| `http://[::1]:8080/` | ::1, 8080 |
| `http://[2001:db8::1]/` | 2001:db8::1, 80 |
| `http://localhost:65535` | 受理 |
| `http://localhost:8080abc` / `:0` / `:-1` / `:65536` / `:99999999999999999999` / `:` | 拒否 |
| `http://::1:8080` | 拒否 |
| `http://user@localhost:8080` | 拒否 |
| `ollama:///gemma4:latest` | localhost, 11434, gemma4:latest |
| `lmstudio:///vendor/model` | localhost, 1234, vendor/model |
| `llamacpp://localhost:8080/` | localhost, 8080, 空モデル名 |
| `ollama://[::1]:11435/gemma4:latest` | ::1, 11435, gemma4:latest |
| `openrouter:vendor/model:free` | モデル名 vendor/model:free |

追加確認: `+80`、空白、非ASCII数字、埋め込みNUL、IPv6 zone ID、IDN、パーセントエンコード、スキーム大文字、ホスト省略とモデル名のみの旧形式。QUrl の実際の受理条件を確認する。

### AI-01〜09: 詳細とレビュー観点

| ID | 対象・修正意図 | 確認事項 |
|---|---|---|
| AI-01 | `EndPoint::url_chat()` の host/port 書き換えを QUrl 化 | IPv4/IPv6、既定ポート、ポート省略時の従来動作との差 |
| AI-02 | `Model::set_endpoint_url({})` で URI を再解析 | URI 由来の接続先復元、編集済みモデル名の保持 |
| AI-03 | `make_request()` で不正接続先を拒否 | 空 Request が通信前に停止され、UI に理由が伝わるか |
| AI-04 | `append_url_path()` でパスを連結 | 既存クエリ、フラグメント、エスケープ済みパスの保持 |
| AI-05 | `set_chat_endpoint_url()` で suffix_ を初期化 | 完全 URL とベース URL の契約、Ollama/LM Studio のサフィックス |
| AI-06 | `Model::from_name()` の merge を Requesty から Merge に変更 | provider_id、認証情報、実際の接続先 |
| AI-07 | `model_uri` を JSON に追加、旧 model を維持、ローカル既定値補完 | 旧設定読込、新設定往復、UI 編集後の整合性 |
| AI-08 | `host_matches()` で Google/Cloudflare をホスト判定 | 明示ポート、類似ドメイン、パス内の偽一致、Cloudflare プレースホルダ |
| AI-09 | `QUrlQuery` で cursor/key を追加 | 既存クエリ、重複キー、特殊文字、Google のページング仕様 |

### 優先レビュー: 現コードに残る具体的な懸念

以下は `codex` の GenerativeAI.cpp を再取得して確認した静的レビュー所見。修正済みとみなさず、最優先で検証すること。

- [ ] **モデル名の巻き戻り**: `set_endpoint_url({})` が `parse_model(model_uri_.string)` を呼ぶため、`SelectAiModelDialog.cpp` で直接編集された `model_name_` を古い URI の値で上書きし得る。URI由来の接続先と明示上書きを分離する設計はまだ実現していない。`parse_model()` と `set_endpoint_url()` の呼び出し順も検証する。
- [ ] **Cloudflare の回帰**: `{{ACCOUNT}}` を含む URL は StrictMode で無効となる可能性がある。`host_matches()`、`make_request()` の検証より前にプレースホルダを安全に処理する必要があるか確認。APIキーをログに出さない。
- [ ] **サフィックス分離が未完全**: `set_chat_endpoint_url()` は URL 全体の末尾で `/chat/completions` 等を判定している。クエリ・フラグメント付き完全 URL では分離に失敗し得る。Google の `/models/` も URL 全体を検索している。QUrl の path に対して処理することを検討。
- [ ] **空 Request の伝播**: `return {}` は型付きエラーではない。全呼び出し側で通信を停止するか確認。UI エラー表示は未実装。
- [ ] **クエリのエンコード**: `add_url_query()` は `url_encode()` を経由して QUrlQuery に渡す。`%`, `+`, `&`, `=`, `#`, 空白、UTF-8 の往復で二重エンコードや意味変化がないか確認。
- [ ] **URL 構築の失敗**: `append_url_path()` は setPath 後の isValid を再確認していない。空の suffix、エンコード済みスラッシュ、空パスも確認。
- [ ] **既存ローカル API**: suffix_.clear() により、ベース URL を指定したときに `api/generate` や `v1/completions` が失われないか確認。
- [ ] **設定の二重管理**: `model_uri` と `model` が不一致の場合、読み込み後に endpoint を空にするとモデル名が巻き戻る可能性。旧設定・新設定・旧版での再保存を検証。

## 2. HTML エンコード・デコード

対象: `src/common/htmlencode.h`。既存の UTF-8 バイト単位の数値参照仕様を維持する方針であり、標準 HTML の Unicode コードポイントデコーダへの変更ではない。

- HTML-01: `strchr` を範囲付き `std::find` に変更。不完全な参照の残りを保持し、空ベクタの `&vec[0]` を避ける。
- HTML-02: `atoi` を 0〜255 の厳密な十進数解析に置換。不正・未知の参照は原文保持。16進数・Unicode 数値参照は未対応。
- HTML-03: string_view の高速化経路に制御文字と utf8through=false の条件を追加。

検証: 非NUL終端のバッファ、部分 string_view、`&`、`&;`、`&unknown;`、`&#;`、`&#65;`、`&#65abc;`、`&#-1;`、`&#256;`、巨大整数、`&#x41;`、`&#12354;`、日本語、NULを含む文字列、制御文字。各オーバーロードの出力一致とバイト単位の encode/decode 往復を確認。ASan/UBSan を使用する。未知参照の原文保持が既存利用箇所に影響しないか確認する。

## 3. HTTP プロキシ

対象: `src/ai/AiHttp.h`。

- NET-01: StrictMode、ホスト・ポート検証、スキーム省略時の http 補完、HTTP/SOCKS5 の区別。既定ポートは HTTP 8080 / SOCKS5 1080。HTTPS プロキシ自体は未対応（HTTPS 宛先への HTTP CONNECT とは別）。
- NET-02: QHostAddress による loopback/CIDR 判定、ポート付き NO_PROXY、角括弧付き IPv6、大文字小文字を区別しないホスト比較。

検証: `proxy:8080`, `http://proxy:8080`, `socks5://proxy:1080`, 不正ポート、空ポート、認証情報、IPv6、HTTPS_PROXY と HTTP_PROXY の優先順位、アプリ設定による上書き。NO_PROXY は `*`, `.example.com`, `EXAMPLE.COM`, `localhost:11434`, `127.0.0.0/8`, `[::1]`, `[::1]:11434`, `fd00::/8` を確認。異なるポートや類似ドメインは除外しないこと。DNS解決後のCIDR判定は実装していない。ローカルAIへの意図しないプロキシ経由を確認する。Qt バージョンごとの API 互換性、明示空ポートの扱いも要確認。

## 4. ローカル検証手順（Codex 向け）

```sh
git fetch origin
git switch codex # 未作成なら git switch --track origin/codex
git status --short
git log --oneline origin/v1.5..HEAD
git diff --check origin/v1.5...HEAD
git diff origin/v1.5...HEAD -- src/ai/GenerativeAI.cpp src/ai/AiHttp.h src/common/htmlencode.h tests/guitar-ai-url-test.cpp
```

既存のローカル変更がある場合は上書きしない。ビルド手順はリポジトリの README / AGENTS.md（存在する場合）および既存ビルド定義を確認して従う。未確認のビルドコマンドを前提にしない。

- [ ] 既存のビルドシステムに `tests/guitar-ai-url-test.cpp` を組み込む。GenerativeAI.cpp の依存ライブラリを正しくリンクし、テストの main が本体に混入しないこと。
- [ ] Debug / Release でビルドし、既存20ケースと追加4ケースを実行。失敗時は入力・期待値・実測値を記録。
- [ ] 上記の追加回帰ケースを実装。HTML・プロキシの自動テストは未追加。
- [ ] 設定画面でプリセット選択、モデル名編集、URL編集、プロバイダ変更、保存・再起動を試験。
- [ ] llama.cpp (`/v1/chat/completions` 等)、Ollama (`/api/generate`)、LM Studio (`/v1/completions`) の既存動作を IPv4/IPv6 で確認。モデル一覧取得も確認。
- [ ] OpenAI、Anthropic、Google、Cloudflare、Merge の URL/認証生成をモックで確認。実APIキーをテストデータやログに含めない。
- [ ] 不正 URL がネットワーク通信に到達しないことを確認。UI で明示的なエラーを表示する残件を検討。
- [ ] HTML の ASan/UBSan 試験、プロキシのモック接続試験。
- [ ] 修正が必要なら項目ごとにコミットを分ける。既存コミットの書き換え、push、merge は別途指示がある場合のみ実施。

## 5. 検証記録（追記用）

| 項目 | 状態 | 実行環境・結果・修正コミット |
|---|---|---|
| ソース静的レビュー | 部分実施 | GitHub API による確認 |
| ビルド | 未実施 | |
| AI 回帰テスト | 未実施 | |
| HTML 回帰テスト / Sanitizer | 未実施 | |
| プロキシ回帰テスト | 未実施 | |
| 設定互換性 | 未実施 | |
| 実接続 | 未実施 | |

完了条件: ビルド成功、既存・追加テスト成功、既存設定とローカルAIの互換性確認、残存懸念の解消または明示的な仕様決定。コード反映済みという理由だけで完了扱いしない。

## 6. ローカルレビュー・検証結果（2026-12-11）

Linux、Qt 6.12.1、GCC 16.2.1 で `dev` の `0fea084e` を検証し、変更前の `v1.5`（`0e6f19e8`）と比較した。Cloudflare の既定接続、編集済みモデル名の保存、ローカル AI のベース URL 上書きに回帰を確認した。

### 再現した問題

| 優先度 | 再現条件と実測結果 | コード |
|---|---|---|
| 高 | **Cloudflare のチャットに接続できない。** 既定 URL と合成の `アカウントID:トークン` を渡すと、`{{ACCOUNT}}` が残る。`host_matches()` の厳格解析はプレースホルダーを含む URL を無効と判定するため、置換処理に入らず、通信層でも URL が拒否される。同じテンプレートを明示指定すると `make_request()` が空の結果を返す。変更前はどちらのチャット URL でもアカウント ID に置換された。 | [GenerativeAI.cpp](src/ai/GenerativeAI.cpp#L326)、[AiHttp.h](src/ai/AiHttp.h#L27) |
| 高 | **編集済みモデル名が元の名前に戻る。** 設定画面で `ollama://[::1]:11435/original` 由来のモデル名を `edited` に変更し、URL を空にして保存すると、画面上は `edited` のままだが、JSON と再表示には `original` が入る。`model_uri` に元の URI、`model` に `edited`、`endpoint_url` に空文字がすでに保存されている設定でも、再読み込み時に巻き戻った。 | [GenerativeAI.cpp](src/ai/GenerativeAI.cpp#L267)、[設定の読み込み](src/ai/GenerativeAI.cpp#L823)、[設定画面](src/SelectAiModelDialog.cpp#L340) |
| 高 | **ローカル AI のベース URL 上書きでチャット用パスが消える。** 変更前はベース URL に Ollama の `/api/generate`、LM Studio の `/v1/completions`、llama.cpp の `/v1/chat/completions` が補われた。現行版では `suffix_` を消去するため、IPv4／IPv6 のモックは `/` または `/v1` を受信し、404 を返した。Ollama と LM Studio の完全 URL を指定すると、変更前のサフィックス二重付加は解消する。 | [GenerativeAI.cpp](src/ai/GenerativeAI.cpp#L626)、[URL 上書き](src/ai/GenerativeAI.cpp#L693) |
| 中 | **チャットとモデル一覧で URL の分解が揃わない。** `/v1/chat/completions?tenant=abc#report` でチャットは成功するが、一覧は `/v1/chat/completions/models?tenant=abc` を要求し、404 になった。`?tail=/chat/completions` の値はチャットパスに移り、`tail` は空になる。Google の完全 URL では `tenant` が落ち、ベース URL に `key` があると設定されたキーを同名で追加する。 | [GenerativeAI.cpp](src/ai/GenerativeAI.cpp#L693)、[クエリの追加](src/ai/GenerativeAI.cpp#L316) |
| 中 | **IPv6 の `NO_PROXY` 判定が表記に依存する。** 同じローカルの IPv4 マップド IPv6 アドレスを角括弧とポート付きで指定すると、URL と同じ表記では直接接続し、完全展開表記ではプロキシを経由した。CIDR による指定は直接接続した。`http://127.0.0.1:/` は明示的な空ポートを既定値 8080 として受理した。 | [AiHttp.h](src/ai/AiHttp.h#L39) |
| 低 | **HTML の不完全な参照で後続の参照を取りこぼし、セミコロンがない入力を繰り返し走査する。** `A & B &lt;` はそのまま返り、後続の `&lt;` が復号されない。`&` だけの入力では残りの全体を各位置で検索するため、計算量は O(n²) になる。 | [htmlencode.h](src/common/htmlencode.h#L71) |

### 実行結果

| 検証 | 結果 |
|---|---|
| 差分・ビルド | `git diff --check v1.5...HEAD` と qmake の本体 Release ビルドに成功。GUI スモークテストで必須プラグインを含む本体の起動を確認。 |
| AI URL 単体テスト | `tests/guitar-ai-url-test.cpp` の24ケースが Debug・Release ともに成功。独立した実行ファイルとしてビルドした。リポジトリの qmake テストターゲットへの登録は未実施。 |
| Linux 統合・TLS・GUI | 本体の Release オブジェクトを再利用した `GitExecutionTest` は72件成功。ローカル TLS テストは両通信経路で信頼されていない証明書を拒否した。`fetch_ui_smoke.py` は fetch・チェックアウト・コミット後の表示更新まで成功。 |
| モデル設定 | 一時テストで設定ダイアログを操作し、URL を空にして保存する場合と既存の空 URL 設定を開く場合の2件で巻き戻りを確認。既存スイートのプリセット選択、プロバイダー切り替え、Custom 設定の保存・再表示は成功。 |
| AI リクエスト | IPv4／IPv6 のローカルモックで Ollama・LM Studio・llama.cpp の URI 由来の既定チャットパスと応答を確認。不正な URL ではモックへの通信が発生せず、呼び出し側には汎用エラー `-1` が返った。OpenAI・Anthropic・Merge の既定パスと合成認証ヘッダーを確認。Merge は `MERGE_API_KEY` と Merge Gateway を選択した。Google の合成キーとカーソルに含めた `%`、`+`、`&`、`=`、`#`、空白、日本語はフォーム形式のクエリとして復号後も一致した。 |
| HTML・サニタイザー | 非 NUL 終端バッファ、部分ビュー、不完全・不正な参照、オーバーロード間の一致、256種類すべてのバイトのエンコード・デコード往復に成功。ASan／UBSan の報告なし。実行環境の制約により LeakSanitizer は無効化した。 |
| プロキシ | ローカルモックで HTTP・SOCKS5 経由の応答、HTTPS の `CONNECT`、手動設定の優先、`NO_PROXY` のワイルドカード・CIDR・ポート一致、IPv4／IPv6 のループバック直接接続を確認。自動設定で大文字と小文字の変数を同時に与えると、`src/platform.cpp` の列挙順による選択が確認できた。 |

変更前から、Ollama と LM Studio のモデル一覧はどちらも `/models` を要求する。公式仕様のパスは Ollama が `/api/tags`、LM Studio が `/v1/models` で、仕様どおりのパスを待つローカルモックでは一覧取得が失敗した。llama.cpp は `/v1/models` で取得できた。 [Ollama の仕様](https://docs.ollama.com/api/tags)・[LM Studio の仕様](https://lmstudio.ai/docs/developer/openai-compat/models)

Gemini は以前から `nextPageToken` を読み取らず、モックがトークンを返しても1ページで終了した。公式仕様の次ページのパラメーターは `pageToken` で、現行の URL 生成では汎用の `cursor` を使う。 [Gemini の仕様](https://aistudio.google.com/api-reference/models/list-models)

検証は Linux 上のローカルモックと合成データで行った。Windows、本体全体の Debug ビルド、実サービスおよび実際のローカル AI サーバーへの接続は未検証。

## 7. P0 修正後の検証（2026-12-11）

[PLAN.md](PLAN.md) の P0 を実施した。既存の URL 回帰24ケースを `GitExecutionTest` に組み込み、設定の保存と再表示、Cloudflare のテンプレート検証、ローカル AI の HTTP リクエストを追加した。

- 修正前は対象の11テスト中7件が失敗した。修正後は Linux の本体 Release ビルドに成功し、統合テストは独立ビルド、本体オブジェクト再利用ビルドの両方で83件成功した。TLS テストでは、両通信経路が信頼されていない証明書を拒否した。GUI スモークテストも成功した。
- URL 上書きを解除すると、URI 由来のホストとポートが復元され、編集済みモデル名が保存後の再表示でも維持された。v1.5 の設定コードで再保存すると `model_uri` が落ちるが、編集済みモデル名と明示 URL は維持された。明示 URL が空の場合は、現行版で読み直すと Ollama の既定値 `localhost:11434` が使われた。
- Cloudflare は設定画面にテンプレートを表示し、チャット送信時に検証済みのアカウント ID を展開する。合成トークンを使い、既定 URL、明示ポート付きの保存済みテンプレート、展開済み URL、および不正なホスト・アカウントでの拒否を確認した。実サービスへの接続は未検証。
- Ollama、LM Studio、llama.cpp の既定・ベース・完全 URL を IPv4／IPv6 のローカルモックで計30回確認した。生成用パスは一度だけ付き、クエリも送信された。モデル名を省略した llama.cpp では、リクエストの JSON に `default` が入ることを確認した。

## 8. P1 修正後の検証（2026-12-11）

- チャットと一覧の URL をパス成分から組み立て、既存クエリ、エンコード済みパス、URL のフラグメントを維持した。ローカルモックは `GET /v1/models?tenant=abc` を受信し、フラグメントは送信されなかった。Gemini の合成キーと送信用 `pageToken` はそれぞれ1件で、復号した値も元の値と一致した。応答の `nextPageToken` を使った自動ページングは P2 に残る。
- 接続先の構築エラーを通信前に返し、モデル一覧・接続テスト・コミットメッセージ生成の各画面で理由を表示した。不正な入力に対するローカルモックの接続件数は0件だった。画面のエラーに合成キーや入力 URL は含まれず、設定画面には編集中のモデル名と URL が残った。
- `NO_PROXY` の IPv6 短縮・完全展開表記、CIDR、ホスト名の境界、ポート一致を検証した。HTTP 8080／SOCKS5 1080 の既定値、明示的な空ポートの拒否、宛先スキーム別の環境変数と手動設定の優先順位を確認した。IPv4／IPv6 のローカルプロキシで HTTP 認証と HTTPS の `CONNECT` を確認し、SOCKS5 経由の HTTP 応答も受信した。
- Linux／Qt 6.12.1 の本体 Release ビルドに成功した。本体オブジェクトを再利用した `GitExecutionTest` は96件成功した。TLS テストでは両経路が信頼されていない証明書を拒否し、GUI スモークテストも成功した。ネイティブ Windows と実サービスでの確認は P3 に残る。

## 9. P2 修正後の検証（2026-12-11）

- Ollama は `/api/tags` の `models`、LM Studio と llama.cpp は `/v1/models` の `data` からモデル ID を取得する。既定・ベース・完全チャット URL を使い、IPv4／IPv6 のモックで計24件の一覧要求を確認した。URL の接頭辞とクエリを維持し、LM Studio を含め、設定済みの合成トークンも送信された。 [Ollama](https://docs.ollama.com/api/tags) · [LM Studio](https://lmstudio.ai/docs/developer/openai-compat/models) · [LM Studio の認証](https://lmstudio.ai/docs/developer/core/authentication) · [llama.cpp](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md)
- Gemini は応答の `nextPageToken` を次の要求の `pageToken` として送る。端数・空の最終ページ、トークンの循環、途中の HTTP エラー・不正 JSON をモックで検証した。失敗や反復時は取得済みの途中結果を破棄する。設定画面で2ページ目の取得をキャンセルすると、通信が終了し、編集中のモデル名と URL は維持された。 [Gemini](https://aistudio.google.com/api-reference/models/list-models)
- HTML デコードはセミコロンまたは次の `&` までを一方向に走査し、不完全な参照の後にある有効な参照も復号する。Clang 23.1.5 の ASan／UBSan 付きテスト4件で、非 NUL 終端、部分ビュー、空入力、埋め込み NUL、全256バイトの往復、約1 MiB の不完全な入力を検証した。LeakSanitizer は実行環境の制約により無効化した。
- Linux／Qt 6.12.1 の本体 Release ビルドに成功し、本体オブジェクトを再利用した `GitExecutionTest` は106件成功した。TLS テストと GUI スモークテストも成功した。ネイティブ Windows と実際の AI サーバーでの検証は P3 に残る。
