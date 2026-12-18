# Mozkey (Custom Fork)

[koyasi777/mozkey](https://github.com/koyasi777/mozkey)（[google/mozc](https://github.com/google/mozc) ベース）のカスタムフォークです。本体の機能や基本的な使い方は元リポジトリを参照してください。実装詳細・上流同期メモは [docs/FORK_CHANGES.md](docs/FORK_CHANGES.md) にまとめています。

## 元リポジトリからの変更点

- **手動 AI 全文補正（`Ctrl+F10`）**: 確定前テキストを文脈ごと AI 補正（脱字・誤字・ローマ字打ち損じの修復、自然な表記補正）。通常ライブ変換は既定のローカル Zenz（`llama-server`）を維持し、`Ctrl+F10` のみ OpenAI 互換 API を使用。
- **手動英語化（`Ctrl+F9`）**: 確定前の日本語テキストを英語表記または英文へ変換・翻訳。`Ctrl+F10` / `Ctrl+F9` は全キーマッププリセットに既定登録済み。
- **OpenAI 互換 API バックエンド（オプトイン）**: 設定ファイルにより通常ライブ変換も 2 段階（`primary` / `fallback`）の OpenAI 互換 API へ切替可能。コア Mozc のオフライン方針は維持し、`mozc_zenz_scorer` のみ通信を許可。
- **プライバシー保護ガード**: リモート送信前に二重ガードを実施。通常変換は半角英数字・記号・半角カタカナを 1 文字でも含むと送信ブロック。手動（`Ctrl+F10` / `Ctrl+F9`）も数字・大文字・記号・3 文字以上連続英字はブロックし、日本語文中のローマ字打ち損じ（小文字 1〜2 文字連続、計 4 文字まで）のみ許可。
- **macOS 単語登録ダイアログ修正**: `NSWorkspaceOpenConfiguration` で必要最小限の環境変数を引き継ぎ、選択文字列が単語欄へ反映されない問題を解消。
- **macOS 再ビルドスクリプト**: `./tools/rebuild_macos_pkg.zsh [--test] [--install]` でテスト・`Mozc.pkg` ビルド・起動を一括実行。

## API 設定（手動補正・英語化を使う場合）

- **対応形式**: OpenAI 互換 Chat Completions API（`POST /v1/chat/completions`, `Authorization: Bearer <API_KEY>`）。`127.0.0.1` 等のローカルサーバはキー不要。
- **既定の `manual` 設定**: `https://api.sarashina.ai/v1/chat/completions` / モデル `sarashina3.2-mini-thinking` / タイムアウト `12000 ms`。
- **API キーの解決順**:
  1. macOS キーチェーン（`mozkey-zenz-primary` / fallback 用 `mozkey-zenz-fallback`）
     ```zsh
     security add-generic-password -U -s "mozkey-zenz-primary" -a "$USER" -w "<YOUR_API_KEY>"
     ```
  2. 環境変数（`MOZKEY_SARASHINA_API_KEY` / `MOZKEY_FALLBACK_API_KEY`）
  3. 共有キーファイル（任意）: `~/.voiceime/api_keys.json`（キー名 `"sarashina"` / `"openai"`）
- **設定ファイル（任意）**: `~/.config/mozkey/zenz_backend.json`（Windows: `%APPDATA%\Mozc\zenz_backend.json`、`MOZKEY_ZENZ_BACKEND_CONFIG` で上書き可）
  ```json
  {
    "mode": "llama_server",
    "manual": {
      "enabled": true,
      "endpoint": "https://api.sarashina.ai/v1/chat/completions",
      "model": "sarashina3.2-mini-thinking",
      "timeout_msec": 12000,
      "api_key_env": "MOZKEY_SARASHINA_API_KEY",
      "max_tokens": 2048
    }
  }
  ```
  通常ライブ変換もリモートにする場合は `"mode": "openai"` とし、`primary` / `fallback` の `enabled` を `true` にします。

## ライセンス

BSD-3-Clause（[LICENSE](LICENSE) / [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）。
