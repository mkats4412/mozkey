# Fork / Local Modifications Log (Upstream Sync Reference)

このドキュメントは、上流（Mozc / Mozkey）をアップデート・マージする際に競合解消や再適用の判断をしやすくするため、本リポジトリ独自の修正箇所と意図をまとめたものです。

---

## 1. macOS 単語登録ダイアログへ選択文字列を引き継ぐ修正

### 背景
macOS の `IMKInputController`（`src/mac/mozc_imk_input_controller.mm` の `launchWordRegisterTool:`）は、選択中のテキストを取得して `setenv(mozc::kWordRegisterEnvironmentName, ...)` に格納したうえで `MacProcess::LaunchMozcTool("word_register_dialog")` を呼び出している。

しかし上流の `LaunchMozcToolInternal` は非推奨 API の `[[NSWorkspace sharedWorkspace] launchApplication:toolAppPath]` を使用しており、現在の macOS（LaunchServices 経由起動）では親プロセスの `setenv()` 環境変数が `WordRegisterDialog.app` に引き継がれず、単語欄が空で開いてしまう。

### 修正箇所
- **`src/base/mac/mac_process.mm`**
  - 関数: `LaunchMozcToolInternal(absl::string_view tool_name, absl::string_view error_type)`
  - 内容:
    - `#include <cstdlib>` を追加。
    - `@available(macOS 10.15, *)` 分岐を追加し、`NSWorkspaceOpenConfiguration` の `config.environment` に必要な環境変数だけを明示的に設定して `openApplicationAtURL:configuration:completionHandler:` で起動するように変更。
    - 最小権限（他ツールへの選択テキスト漏洩防止）のため、ツールごとに転送する環境変数を限定:
      - `word_register_dialog`: `mozc::kWordRegisterEnvironmentName`, `mozc::kWordRegisterEnvironmentReadingName`
      - `error_message_dialog`: `FLAGS_error_type`
      - 汎用ツール（`appName == nil`）: `FLAGS_mode`

### 上流 Mozc / Mozkey アップデート時の対応方針
1. `src/base/mac/mac_process.mm` の `LaunchMozcToolInternal` を確認する。
2. 上流側で `openApplicationAtURL:configuration:completionHandler:` 等に移行済み、かつ `kWordRegisterEnvironmentName` を引き継ぐ実装になっていれば、この独自パッチは不要（上流を採用）。
3. 上流側がまだ `launchApplication:` のまま（または環境変数を引き継いでいない）場合は、本修正を維持・再適用する。

---

## 2. Zenz 手動文脈補正 (`Ctrl+F10`) / 手動英語化 (`Ctrl+F9`)・OpenAI 互換バックエンド

### 修正箇所（概要）
- **ワイヤープロトコル / スコアラー**
  - `src/zenz/zenz_wire_protocol.h`: `kZenzWireKindManualRequest`, `kZenzWireKindTranslateToEnglishRequest`
  - `src/zenz_scorer/openai_prompt_adapter.{h,cc}`, `openai_backend.{h,cc}`, `openai_http_client*`, `zenz_backend_config.{h,cc}`, `posix_server.{h,cc}`, `posix_runtime.{h,cc}`, `main.cc`
- **セッション / バリデータ / キーマップ**
  - `src/session/session.{h,cc}`: `ForceZenzLiveCorrection`, `ForceZenzTranslateToEnglish`
  - `src/session/zenz_prompt_builder.{h,cc}`: `BuildRaw`
  - `src/session/zenz_output_validator.{h,cc}`: `allow_english_translation`
  - `src/session/zenz_adoption_policy.{h,cc}`, `zenz_orthography_policy.{h,cc}`
  - `src/session/keymap.{h,cc}`, `src/data/keymap/{kotoeri,ms-ime,atok,chromeos,mobile}.tsv`
  - `src/gui/config_dialog/{command_sequence_editor_dialog.cc,keymap_en.qtts,keymap_ja.qtts}`
- **セキュリティドキュメント / ビルド補助**
  - `docs/security/{invariants.md,offline_guarantee.md,macos_offline_audit.md}`
  - `tools/rebuild_macos_pkg.zsh`

### 上流アップデート時の対応方針
- `src/data/keymap/*.tsv` や `src/session/session.cc` は上流変更と競合しやすいため、`Ctrl F9` (`ForceZenzTranslateToEnglish`) と `Ctrl F10` (`ForceZenzLiveCorrectionWithoutFeedback`) の登録・分岐が消えていないか確認する。
- `tools/check_macos_offline_source.py` と `//zenz_scorer:all`, `//session:keymap_test`, `//session:zenz_output_validator_test` で回帰を確認する。
