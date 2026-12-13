#include "zenz_scorer/openai_prompt_adapter.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

namespace mozc {
namespace zenz_scorer {
namespace {

constexpr std::string_view kZenzReadingBegin = "\xEE\xB8\x80";       // U+EE00
constexpr std::string_view kZenzOutputBegin = "\xEE\xB8\x81";        // U+EE01
constexpr std::string_view kZenzContextBegin = "\xEE\xB8\x82";       // U+EE02
constexpr std::string_view kZenzProfileBegin = "\xEE\xB8\x83";       // U+EE03
constexpr std::string_view kZenzTopicBegin = "\xEE\xB8\x84";         // U+EE04
constexpr std::string_view kZenzStyleBegin = "\xEE\xB8\x85";         // U+EE05
constexpr std::string_view kZenzSettingsBegin = "\xEE\xB8\x86";      // U+EE06
constexpr std::string_view kZenzRightContextBegin = "\xEE\xB8\x87";  // U+EE07

std::string JsonEscapeUtf8(std::string_view input) {
  std::string output;
  output.reserve(input.size() + 32);
  for (const unsigned char c : input) {
    switch (c) {
      case '\\':
        output += "\\\\";
        break;
      case '"':
        output += "\\\"";
        break;
      case '\b':
        output += "\\b";
        break;
      case '\f':
        output += "\\f";
        break;
      case '\n':
        output += "\\n";
        break;
      case '\r':
        output += "\\r";
        break;
      case '\t':
        output += "\\t";
        break;
      default:
        if (c < 0x20) {
          char buffer[8] = {};
          std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
          output += buffer;
        } else {
          output.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  return output;
}

void SkipWhitespace(std::string_view json, size_t* pos) {
  while (*pos < json.size() &&
         std::isspace(static_cast<unsigned char>(json[*pos]))) {
    ++(*pos);
  }
}

int HexValue(char c) {
  if ('0' <= c && c <= '9') return c - '0';
  if ('a' <= c && c <= 'f') return c - 'a' + 10;
  if ('A' <= c && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool AppendUtf8(uint32_t codepoint, std::string* output) {
  if (codepoint > 0x10FFFF ||
      (0xD800 <= codepoint && codepoint <= 0xDFFF)) {
    return false;
  }
  if (codepoint <= 0x7F) {
    output->push_back(static_cast<char>(codepoint));
  } else if (codepoint <= 0x7FF) {
    output->push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
    output->push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
  } else if (codepoint <= 0xFFFF) {
    output->push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
    output->push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
    output->push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
  } else {
    output->push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
    output->push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
    output->push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
    output->push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
  }
  return true;
}

bool ParseJsonString(std::string_view json, size_t* pos, std::string* out) {
  out->clear();
  SkipWhitespace(json, pos);
  if (*pos >= json.size() || json[*pos] != '"') return false;
  ++(*pos);

  while (*pos < json.size()) {
    const char c = json[(*pos)++];
    if (c == '"') return true;
    if (c != '\\') {
      if (static_cast<unsigned char>(c) < 0x20) return false;
      out->push_back(c);
      continue;
    }
    if (*pos >= json.size()) return false;
    const char esc = json[(*pos)++];
    switch (esc) {
      case '"':
      case '\\':
      case '/':
        out->push_back(esc);
        break;
      case 'b':
        out->push_back('\b');
        break;
      case 'f':
        out->push_back('\f');
        break;
      case 'n':
        out->push_back('\n');
        break;
      case 'r':
        out->push_back('\r');
        break;
      case 't':
        out->push_back('\t');
        break;
      case 'u': {
        if (*pos + 4 > json.size()) return false;
        uint32_t cp = 0;
        for (int i = 0; i < 4; ++i) {
          const int d = HexValue(json[(*pos)++]);
          if (d < 0) return false;
          cp = (cp << 4) | static_cast<uint32_t>(d);
        }
        if (0xD800 <= cp && cp <= 0xDBFF) {
          if (*pos + 6 > json.size() || json[*pos] != '\\' ||
              json[*pos + 1] != 'u') {
            return false;
          }
          *pos += 2;
          uint32_t low = 0;
          for (int i = 0; i < 4; ++i) {
            const int d = HexValue(json[(*pos)++]);
            if (d < 0) return false;
            low = (low << 4) | static_cast<uint32_t>(d);
          }
          if (low < 0xDC00 || low > 0xDFFF) return false;
          cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        }
        if (!AppendUtf8(cp, out)) return false;
        break;
      }
      default:
        return false;
    }
  }
  return false;
}

bool SkipJsonValue(std::string_view json, size_t* pos);

bool SkipJsonContainer(std::string_view json, size_t* pos, char open_ch,
                       char close_ch) {
  if (*pos >= json.size() || json[*pos] != open_ch) return false;
  ++(*pos);
  SkipWhitespace(json, pos);
  if (*pos < json.size() && json[*pos] == close_ch) {
    ++(*pos);
    return true;
  }
  while (*pos < json.size()) {
    if (open_ch == '{') {
      std::string dummy_key;
      if (!ParseJsonString(json, pos, &dummy_key)) return false;
      SkipWhitespace(json, pos);
      if (*pos >= json.size() || json[*pos] != ':') return false;
      ++(*pos);
    }
    if (!SkipJsonValue(json, pos)) return false;
    SkipWhitespace(json, pos);
    if (*pos >= json.size()) return false;
    if (json[*pos] == close_ch) {
      ++(*pos);
      return true;
    }
    if (json[*pos] != ',') return false;
    ++(*pos);
  }
  return false;
}

bool SkipJsonValue(std::string_view json, size_t* pos) {
  SkipWhitespace(json, pos);
  if (*pos >= json.size()) return false;
  const char c = json[*pos];
  if (c == '"') {
    std::string dummy;
    return ParseJsonString(json, pos, &dummy);
  }
  if (c == '{') return SkipJsonContainer(json, pos, '{', '}');
  if (c == '[') return SkipJsonContainer(json, pos, '[', ']');
  if (json.substr(*pos, 4) == "true") {
    *pos += 4;
    return true;
  }
  if (json.substr(*pos, 5) == "false") {
    *pos += 5;
    return true;
  }
  if (json.substr(*pos, 4) == "null") {
    *pos += 4;
    return true;
  }
  if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
    while (*pos < json.size()) {
      const char nc = json[*pos];
      if (std::isdigit(static_cast<unsigned char>(nc)) || nc == '-' ||
          nc == '+' || nc == '.' || nc == 'e' || nc == 'E') {
        ++(*pos);
      } else {
        break;
      }
    }
    return true;
  }
  return false;
}

bool FindObjectField(std::string_view json, size_t* pos,
                     std::string_view target_key) {
  SkipWhitespace(json, pos);
  if (*pos >= json.size() || json[*pos] != '{') return false;
  ++(*pos);
  SkipWhitespace(json, pos);
  if (*pos < json.size() && json[*pos] == '}') return false;

  while (*pos < json.size()) {
    std::string key;
    if (!ParseJsonString(json, pos, &key)) return false;
    SkipWhitespace(json, pos);
    if (*pos >= json.size() || json[*pos] != ':') return false;
    ++(*pos);
    if (key == target_key) {
      return true;
    }
    if (!SkipJsonValue(json, pos)) return false;
    SkipWhitespace(json, pos);
    if (*pos >= json.size()) return false;
    if (json[*pos] == '}') return false;
    if (json[*pos] != ',') return false;
    ++(*pos);
  }
  return false;
}

std::string_view TrimAsciiWhitespace(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
    s.remove_prefix(1);
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.remove_suffix(1);
  }
  return s;
}

std::string TruncateUtf8ByChars(std::string_view input, uint32_t max_chars) {
  if (max_chars == 0) {
    return std::string(input);
  }
  uint32_t chars = 0;
  size_t index = 0;
  while (index < input.size()) {
    const unsigned char c = static_cast<unsigned char>(input[index]);
    if ((c & 0xC0) != 0x80) {
      if (chars >= max_chars) {
        break;
      }
      ++chars;
    }
    ++index;
  }
  return std::string(input.substr(0, index));
}

}  // namespace

ParsedZenzPrompt ParseZenzPrompt(std::string_view prompt) {
  ParsedZenzPrompt parsed;

  enum class Field {
    kNone,
    kLeftContext,
    kRightContext,
    kProfile,
    kTopic,
    kStyle,
    kSettings,
    kReading,
    kOutput,
  };

  struct Marker {
    std::string_view token;
    Field field;
  };
  constexpr Marker kMarkers[] = {
      {kZenzReadingBegin, Field::kReading},
      {kZenzOutputBegin, Field::kOutput},
      {kZenzContextBegin, Field::kLeftContext},
      {kZenzProfileBegin, Field::kProfile},
      {kZenzTopicBegin, Field::kTopic},
      {kZenzStyleBegin, Field::kStyle},
      {kZenzSettingsBegin, Field::kSettings},
      {kZenzRightContextBegin, Field::kRightContext},
  };

  Field current = Field::kNone;
  size_t i = 0;
  while (i < prompt.size()) {
    bool matched = false;
    for (const Marker& marker : kMarkers) {
      if (prompt.substr(i, marker.token.size()) == marker.token) {
        parsed.has_zenz_markers = true;
        current = marker.field;
        i += marker.token.size();
        matched = true;
        break;
      }
    }
    if (matched) continue;

    const char ch = prompt[i++];
    switch (current) {
      case Field::kLeftContext:
        parsed.left_context.push_back(ch);
        break;
      case Field::kRightContext:
        parsed.right_context.push_back(ch);
        break;
      case Field::kProfile:
        parsed.profile.push_back(ch);
        break;
      case Field::kTopic:
        parsed.topic.push_back(ch);
        break;
      case Field::kStyle:
        parsed.style.push_back(ch);
        break;
      case Field::kSettings:
        parsed.settings.push_back(ch);
        break;
      case Field::kReading:
        parsed.reading_katakana.push_back(ch);
        break;
      case Field::kNone:
      case Field::kOutput:
        break;
    }
  }

  if (!parsed.has_zenz_markers) {
    parsed.reading_katakana = std::string(prompt);
  }
  return parsed;
}

std::string BuildChatCompletionsRequestJson(std::string_view model,
                                            std::string_view zenz_prompt,
                                            int max_tokens,
                                            bool use_max_completion_tokens) {
  const ParsedZenzPrompt parsed = ParseZenzPrompt(zenz_prompt);

  constexpr std::string_view kSystemPrompt =
      "あなたは日本語IMEのライブ文脈変換エンジンです。"
      "与えられた「読み(カタカナ)」と前後の文脈から、最も自然な日本語の変換結果のみを出力してください。"
      "制約: 変換後の文字列だけを1行で出力すること。"
      "挨拶、解説、Markdown記号、引用符、改行、前後の文脈の繰り返しは絶対に含めないこと。";

  std::string user_prompt;
  if (!parsed.left_context.empty()) {
    user_prompt += "前の文脈: ";
    user_prompt += parsed.left_context;
    user_prompt += "\n";
  }
  if (!parsed.right_context.empty()) {
    user_prompt += "後の文脈: ";
    user_prompt += parsed.right_context;
    user_prompt += "\n";
  }
  if (!parsed.topic.empty()) {
    user_prompt += "話題: ";
    user_prompt += parsed.topic;
    user_prompt += "\n";
  }
  if (!parsed.style.empty()) {
    user_prompt += "文体: ";
    user_prompt += parsed.style;
    user_prompt += "\n";
  }
  user_prompt += "読み: ";
  user_prompt += parsed.reading_katakana;

  const int clamped_tokens = std::clamp(max_tokens, 4, 256);

  std::string body = "{";
  if (!model.empty()) {
    body += "\"model\":\"" + JsonEscapeUtf8(model) + "\",";
  }
  body += "\"messages\":[";
  body += "{\"role\":\"system\",\"content\":\"" +
          JsonEscapeUtf8(kSystemPrompt) + "\"},";
  body += "{\"role\":\"user\",\"content\":\"" +
          JsonEscapeUtf8(user_prompt) + "\"}";
  body += "],";
  body += "\"temperature\":0,";
  body += use_max_completion_tokens ? "\"max_completion_tokens\":"
                                    : "\"max_tokens\":";
  body += std::to_string(clamped_tokens) + ",";
  body += "\"stream\":false";
  body += "}";
  return body;
}

std::string CleanChatCompletionText(std::string_view text,
                                    uint32_t max_output_chars) {
  std::string_view s = TrimAsciiWhitespace(text);

  // Strip surrounding markdown code fences if present (e.g. ```\n...\n```).
  if (s.size() >= 6 && s.substr(0, 3) == "```" &&
      s.substr(s.size() - 3) == "```") {
    s.remove_prefix(3);
    s.remove_suffix(3);
    const size_t nl = s.find('\n');
    if (nl != std::string_view::npos && nl < 16) {
      s.remove_prefix(nl + 1);
    }
    s = TrimAsciiWhitespace(s);
  }

  // Keep only the first non-empty line to prevent explanations on later lines.
  const size_t newline_pos = s.find_first_of("\r\n");
  if (newline_pos != std::string_view::npos) {
    s = TrimAsciiWhitespace(s.substr(0, newline_pos));
  }

  // Strip matching outer ASCII quotes if the model wrapped the answer.
  if (s.size() >= 2 &&
      ((s.front() == '"' && s.back() == '"') ||
       (s.front() == '\'' && s.back() == '\'') ||
       (s.front() == '`' && s.back() == '`'))) {
    s.remove_prefix(1);
    s.remove_suffix(1);
    s = TrimAsciiWhitespace(s);
  }

  return TruncateUtf8ByChars(s, max_output_chars);
}

bool ExtractChatCompletionsContent(std::string_view response_json,
                                   uint32_t max_output_chars,
                                   std::string* out_text) {
  if (out_text == nullptr) return false;
  out_text->clear();

  size_t pos = 0;
  if (!FindObjectField(response_json, &pos, "choices")) {
    return false;
  }
  SkipWhitespace(response_json, &pos);
  if (pos >= response_json.size() || response_json[pos] != '[') {
    return false;
  }
  ++pos;
  SkipWhitespace(response_json, &pos);
  if (pos >= response_json.size() || response_json[pos] == ']') {
    return false;
  }

  // First element of choices: choices[0]
  if (!FindObjectField(response_json, &pos, "message")) {
    return false;
  }
  if (!FindObjectField(response_json, &pos, "content")) {
    return false;
  }

  std::string raw_content;
  if (!ParseJsonString(response_json, &pos, &raw_content)) {
    return false;
  }

  *out_text = CleanChatCompletionText(raw_content, max_output_chars);
  return !out_text->empty();
}

}  // namespace zenz_scorer
}  // namespace mozc
