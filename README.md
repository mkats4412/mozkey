# Mozkey (Custom Fork)

このリポジトリは **[koyasi777/mozkey](https://github.com/koyasi777/mozkey)**（[google/mozc](https://github.com/google/mozc) ベース）の個人フォークです。

Mozkey 本体の機能・インストール方法・仕様の詳細については、元リポジトリの README を参照してください：
- 元プロジェクト: https://github.com/koyasi777/mozkey

---

## 元リポジトリからの変更点

### 1. Zenz バックエンドの OpenAI 互換 API（2 段階構成）対応

`mozc_zenz_scorer` について、従来のローカル `llama-server` 構成に加え、OpenAI 互換 Chat Completions API を利用する 2 段階構成を追加しました（既定モード: `openai`）。

1. **第一候補（`primary`・既定 ON）**
   - エンドポイント: `https://api.sarashina.ai/v1/chat/completions`
   - モデル: `sarashina3-nano`
   - タイムアウト: `1500 ms`
   - `sarashina.ai` 宛ては `max_completion_tokens` で送信
   - API キー取得先: macOS キーチェーン（service: `mozkey-zenz-primary`）または環境変数 `MOZKEY_SARASHINA_API_KEY`
2. **補助候補（`fallback`・既定 ON）**
   - `primary` が未設定・失敗・タイムアウトした場合に自動フォールバック
   - エンドポイント: `https://api.openai.com/v1/chat/completions`
   - モデル: `gpt-5-luna`
   - タイムアウト: `1800 ms`
   - API キー取得先: macOS キーチェーン（service: `mozkey-zenz-fallback`）または環境変数 `MOZKEY_FALLBACK_API_KEY`

#### 設定ファイルと環境変数による上書き

設定ファイルでエンドポイント・モデル・タイムアウト・モードを上書きできます。

- **macOS / Linux:** `~/.config/mozkey/zenz_backend.json`（`XDG_CONFIG_HOME` 設定時は `$XDG_CONFIG_HOME/mozkey/zenz_backend.json`）
- **Windows:** `%APPDATA%\Mozc\zenz_backend.json`
- **パス上書き:** 環境変数 `MOZKEY_ZENZ_BACKEND_CONFIG`

`"mode": "llama_server"` を指定すると、従来のローカル `llama-server` 方式へ切り替えられます。

環境変数での上書きにも対応しています：
- `MOZKEY_ZENZ_PRIMARY_ENABLED`（`1` / `0` / `true` / `false`）
- `MOZKEY_ZENZ_PRIMARY_URL` / `MOZKEY_ZENZ_PRIMARY_MODEL`
- `MOZKEY_ZENZ_FALLBACK_URL` / `MOZKEY_ZENZ_FALLBACK_MODEL`

#### リモート送信前の入力フィルタリング

リモート推論（`primary` / `fallback`）の送信前に多層防御ゲートを追加し、半角／ASCII 文字を含む読み（パスワードやクレジットカード番号など）は外部 API へ送信せずブロックします（内部プレースホルダを除く全角日本語の読みのみ送信対象）。

---

### 2. 変換状態インジケータのラベル・フォールバック表示の変更

Windows / macOS の変換状態インジケータおよび設定画面プレビューで、プライマリとフォールバックを区別して表示するように変更しました。

| 状態 | 通常表示 | 記号表示 | 既定色（変更箇所） |
| --- | --- | --- | --- |
| 処理中 | `Sara…` | `…` | — |
| 適用済み（`primary`） | `Sara` | `S` | — |
| 適用済み（`fallback`） | `GPT` | `G` | `#B85627`（オレンジ） |

あわせて macOS の `ConversionStatusWindow` でテキストサイズに応じた幅・高さの調整と再描画処理を改善しています。

---

### 3. オフライン方針・ファイアウォール設定の調整

コア Mozc バイナリ（`MozcConverter` / `MozcRenderer` / `Mozc.app` 等）のオフライン方針・統計無効化は維持しつつ、`mozc_zenz_scorer` のみユーザー設定の OpenAI 互換 HTTPS エンドポイントと通信できるよう以下を調整しました。

- セキュリティドキュメントの更新（`docs/security/invariants.md`, `docs/security/macos_offline_audit.md`, `docs/security/offline_guarantee.md`）
- Windows インストーラのアウトバウンド遮断ルールから `mozc_zenz_scorer.exe` を除外（`src/win32/custom_action/custom_action.cc`）
- オフライン静的検査スクリプトに OpenAI HTTP クライアントファイルの狭い例外を追加（`tools/check_macos_offline_source.py`）

---

### 4. macOS ローカル再ビルドスクリプトと辞書設定

- **再ビルドスクリプトの追加（`tools/rebuild_macos_pkg.zsh`）**
  ソースから macOS 用パッケージ（`Mozc.pkg`）を再ビルド・テスト・起動できます。
  ```zsh
  ./tools/rebuild_macos_pkg.zsh --test --install
  ```
  ※ `ERROR: Failed to initialize sandbox: getconf failed` が出た場合は、`cd src && bazelisk shutdown && cd ..` で古い Bazel サーバーを再起動してから再実行してください。
  ※ macOS 版のアンインストールは `/Applications/Mozc/UninstallMozc.app` から実行します（上書きアップグレード時は事前のアンインストール不要）。
- **ローカルビルド向け辞書設定の調整（`src/data/dictionary_oss/BUILD.bazel`）**
  ローカル環境でそのままビルドできるよう、辞書ターゲットの参照を `//data/dictionary_koyasi:mozcdic_ut_sample` に変更しています。

---

## ライセンス

元プロジェクトと同様に BSD-3-Clause ライセンスです。詳細は [LICENSE](LICENSE) および [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を参照してください。
