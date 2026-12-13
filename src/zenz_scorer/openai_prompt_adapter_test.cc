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

}  // namespace
}  // namespace zenz_scorer
}  // namespace mozc
