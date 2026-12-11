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
