#ifndef MOZC_ZENZ_SCORER_OPENAI_PROMPT_ADAPTER_H_
#define MOZC_ZENZ_SCORER_OPENAI_PROMPT_ADAPTER_H_

#include <cstdint>
#include <string>
#include <string_view>

namespace mozc {
namespace zenz_scorer {

struct ParsedZenzPrompt {
  std::string recent_history;
  std::string left_context;
  std::string right_context;
  std::string reading_katakana;
  std::string profile;
  std::string topic;
  std::string style;
  std::string settings;
  bool has_zenz_markers = false;
};

// Parses a ZNZ1 prompt produced by mozc::session::ZenzPromptBuilder (delimited
// by U+EE00..U+EE07).  If no markers are present, |reading_katakana| receives
// the raw prompt.
ParsedZenzPrompt ParseZenzPrompt(std::string_view prompt);

// Builds an OpenAI Chat Completions (/v1/chat/completions) JSON request body
// instructing the model to output only the converted Japanese text.
// When |manual_correction| is true, uses a full-sentence proofreading prompt
// that fills omitted characters (脱字) and fixes obvious typos (誤字).
// When |translate_to_english| is true, uses an English conversion/translation
// prompt that turns pre-commit Japanese words or sentences into natural
// English.
std::string BuildChatCompletionsRequestJson(
    std::string_view model, std::string_view zenz_prompt, int max_tokens,
    bool use_max_completion_tokens = false, bool manual_correction = false,
    bool translate_to_english = false);

// Extracts choices[0].message.content from an OpenAI Chat Completions JSON
// response, trims surrounding whitespace/quotes/code-fences, and truncates to
// |max_output_chars| UTF-8 codepoints (0 disables truncation).
bool ExtractChatCompletionsContent(std::string_view response_json,
                                   uint32_t max_output_chars,
                                   std::string* out_text);

// Sanitizes a raw model text response (trims whitespace, newlines, outer
// markdown fences, and truncates to |max_output_chars| UTF-8 codepoints).
std::string CleanChatCompletionText(std::string_view text,
                                    uint32_t max_output_chars);

}  // namespace zenz_scorer
}  // namespace mozc

#endif  // MOZC_ZENZ_SCORER_OPENAI_PROMPT_ADAPTER_H_
