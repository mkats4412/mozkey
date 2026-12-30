#include "zenz_scorer/openai_prompt_adapter.h"

#include <string>

#include "testing/gunit.h"

namespace mozc {
namespace zenz_scorer {
namespace {

TEST(OpenAiPromptAdapterTest, ParsesZenzControlMarkers) {
  const std::string prompt =
      "\xEE\xB8\x82今日は\xEE\xB8\x87です。\xEE\xB8\x80イイテンキ\xEE\xB8\x81";
  const ParsedZenzPrompt parsed = ParseZenzPrompt(prompt);
  EXPECT_TRUE(parsed.has_zenz_markers);
  EXPECT_EQ(parsed.left_context, "今日は");
  EXPECT_EQ(parsed.right_context, "です。");
  EXPECT_EQ(parsed.reading_katakana, "イイテンキ");
}

TEST(OpenAiPromptAdapterTest, BuildsValidChatCompletionsJson) {
  const std::string prompt =
      "\xEE\xB8\x82会議の\xEE\xB8\x80シリョウ\xEE\xB8\x81";
  const std::string body =
      BuildChatCompletionsRequestJson("gpt-5-luna", prompt, 64);
  EXPECT_NE(body.find("\"model\":\"gpt-5-luna\""), std::string::npos);
  EXPECT_NE(body.find("\"role\":\"system\""), std::string::npos);
  EXPECT_NE(body.find("\"role\":\"user\""), std::string::npos);
  EXPECT_NE(body.find("会議の"), std::string::npos);
  EXPECT_NE(body.find("シリョウ"), std::string::npos);
  EXPECT_NE(body.find("\"stream\":false"), std::string::npos);

  const std::string sarashina_body =
      BuildChatCompletionsRequestJson("sarashina3-nano", prompt, 64, true);
  EXPECT_NE(sarashina_body.find("\"model\":\"sarashina3-nano\""),
            std::string::npos);
  EXPECT_NE(sarashina_body.find("\"max_completion_tokens\":64"),
            std::string::npos);
  EXPECT_EQ(sarashina_body.find("\"max_tokens\":"), std::string::npos);
}

TEST(OpenAiPromptAdapterTest, ExtractsChoicesZeroMessageContent) {
  constexpr const char* kResponse = R"({
    "id": "chatcmpl-123",
    "object": "chat.completion",
    "choices": [
      {
        "index": 0,
        "message": {
          "role": "assistant",
          "content": "  \"良い天気\"\n補足説明  "
        },
        "finish_reason": "stop"
      }
    ]
  })";
  std::string out;
  ASSERT_TRUE(ExtractChatCompletionsContent(kResponse, 64, &out));
  EXPECT_EQ(out, "良い天気");
}

TEST(OpenAiPromptAdapterTest, StripsCodeFenceFromContent) {
  constexpr const char* kResponse = R"({
    "choices": [
      {
        "message": {
          "role": "assistant",
          "content": "```\n資料\n```"
        }
      }
    ]
  })";
  std::string out;
  ASSERT_TRUE(ExtractChatCompletionsContent(kResponse, 64, &out));
  EXPECT_EQ(out, "資料");
}

TEST(OpenAiPromptAdapterTest, StripsThinkBlockAndAllowsLargeMaxTokens) {
  const std::string prompt =
      "\xEE\xB8\x80" "キョウハイイテンキデス" "\xEE\xB8\x81";
  const std::string body = BuildChatCompletionsRequestJson(
      "sarashina3.2-mini-thinking", prompt, 1024, true);
  EXPECT_NE(body.find("\"max_completion_tokens\":1024"), std::string::npos);

  constexpr const char* kResponse = R"({
    "choices": [
      {
        "message": {
          "role": "assistant",
          "content": "<think>\n文脈を確認します。\n変換候補を検討。\n</think>\n今日はいい天気です"
        }
      }
    ]
  })";
  std::string out;
  ASSERT_TRUE(ExtractChatCompletionsContent(kResponse, 64, &out));
  EXPECT_EQ(out, "今日はいい天気です");
}

TEST(OpenAiPromptAdapterTest, UsesTypoAndOmissionProofreadingPromptForManual) {
  const std::string prompt =
      "\xEE\xB8\x80" "キョウハイイテキデス" "\xEE\xB8\x81";

  const std::string live_body = BuildChatCompletionsRequestJson(
      "sarashina3-nano", prompt, 64, true, /*manual_correction=*/false);
  EXPECT_NE(live_body.find("ライブ文脈変換エンジン"), std::string::npos);
  EXPECT_NE(live_body.find("誤字・脱字修復"), std::string::npos);
  EXPECT_NE(live_body.find("リクエスト数 → 依頼数 は禁止"), std::string::npos);
  EXPECT_NE(live_body.find("スルンデナクテ → 読んでなくて は禁止"),
            std::string::npos);
  EXPECT_EQ(live_body.find("ローマ字の打ち損じ"), std::string::npos);
  EXPECT_EQ(live_body.find("\"reasoning_effort\""), std::string::npos);

  const std::string manual_body = BuildChatCompletionsRequestJson(
      "sarashina3.2-mini-thinking", prompt, 2048, true,
      /*manual_correction=*/true);
  EXPECT_NE(manual_body.find("確定前センテンス補正エンジン"),
            std::string::npos);
  EXPECT_NE(manual_body.find("\"reasoning_effort\":\"low\""),
            std::string::npos);
  EXPECT_NE(manual_body.find("\"max_completion_tokens\":2048"),
            std::string::npos);
  EXPECT_NE(manual_body.find("脱字"), std::string::npos);
  EXPECT_NE(manual_body.find("誤字"), std::string::npos);
  EXPECT_NE(manual_body.find("リクエスト数 → 依頼数 は禁止"),
            std::string::npos);

  const std::string translate_prompt =
      "\xEE\xB8\x80" "あすは登山に行きます" "\xEE\xB8\x81";
  const std::string translate_body = BuildChatCompletionsRequestJson(
      "sarashina3.2-mini-thinking", translate_prompt, 2048, true,
      /*manual_correction=*/true, /*translate_to_english=*/true);
  EXPECT_NE(translate_body.find("英語化エンジン"), std::string::npos);
  EXPECT_NE(translate_body.find("入力: あすは登山に行きます"),
            std::string::npos);
  EXPECT_EQ(translate_body.find("読み: "), std::string::npos);
  EXPECT_NE(translate_body.find("\"reasoning_effort\":\"low\""),
            std::string::npos);
  EXPECT_NE(manual_body.find("意味が通らない"), std::string::npos);
  EXPECT_NE(manual_body.find("長音"), std::string::npos);
  EXPECT_NE(manual_body.find("キョウハイイテキデス"), std::string::npos);
  EXPECT_NE(live_body.find("口語として自然に通じる表現"), std::string::npos);
  EXPECT_NE(manual_body.find("口語として自然に通じる表現"), std::string::npos);
}

TEST(OpenAiPromptAdapterTest, ParsesNagamochiHistoryDelimitedPrompt) {
  const std::string eos(1, '\0');
  const std::string prompt =
      "さっき話してた件" + eos +
      "\xEE\xB8\x80キョウト\xEE\xB8\x81京都" + eos +
      "\xEE\xB8\x82また\xEE\xB8\x87ね\xEE\xB8\x80アウヨネ\xEE\xB8\x81";
  const ParsedZenzPrompt parsed = ParseZenzPrompt(prompt);
  EXPECT_TRUE(parsed.has_zenz_markers);
  EXPECT_EQ(parsed.recent_history, "さっき話してた件京都");
  EXPECT_EQ(parsed.left_context, "また");
  EXPECT_EQ(parsed.right_context, "ね");
  EXPECT_EQ(parsed.reading_katakana, "アウヨネ");

  const std::string body = BuildChatCompletionsRequestJson(
      "sarashina3.2v-nano-thinking", prompt, 512, true);
  EXPECT_NE(body.find("\"model\":\"sarashina3.2v-nano-thinking\""),
            std::string::npos);
  EXPECT_NE(body.find("\"reasoning_effort\":\"low\""), std::string::npos);
  EXPECT_NE(body.find("\"max_completion_tokens\":512"), std::string::npos);
  EXPECT_NE(body.find("直前の文脈: さっき話してた件京都"), std::string::npos);
  EXPECT_NE(body.find("読み: アウヨネ"), std::string::npos);
}

}  // namespace
}  // namespace zenz_scorer
}  // namespace mozc
