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

  // Desktop nagamochi history prepends prior committed turns delimited by
  // NUL ('\0') bytes before the active query. Separate history turns so their
  // U+EE00 readings never concatenate into the current query's reading, while
  // forwarding committed surface text as recent tone/style context.
  std::string_view active_prompt = prompt;
  while (!active_prompt.empty() && active_prompt.back() == '\0') {
    active_prompt.remove_suffix(1);
  }
  if (const size_t last_nul = active_prompt.rfind('\0');
      last_nul != std::string_view::npos) {
    const std::string_view history_part = active_prompt.substr(0, last_nul);
    active_prompt = active_prompt.substr(last_nul + 1);

    size_t pos = 0;
    while (pos < history_part.size()) {
      const size_t next_nul = history_part.find('\0', pos);
      const std::string_view turn =
          next_nul == std::string_view::npos
              ? history_part.substr(pos)
              : history_part.substr(pos, next_nul - pos);
      if (!turn.empty()) {
        std::string_view surface = turn;
        if (const size_t out_pos = turn.rfind(kZenzOutputBegin);
            out_pos != std::string_view::npos) {
          surface = turn.substr(out_pos + kZenzOutputBegin.size());
        }
        if (!surface.empty()) {
          parsed.recent_history.append(surface);
        }
      }
      if (next_nul == std::string_view::npos) break;
      pos = next_nul + 1;
    }
  }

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
  while (i < active_prompt.size()) {
    bool matched = false;
    for (const Marker& marker : kMarkers) {
      if (active_prompt.substr(i, marker.token.size()) == marker.token) {
        parsed.has_zenz_markers = true;
        current = marker.field;
        i += marker.token.size();
        matched = true;
        break;
      }
    }
    if (matched) continue;

    const char ch = active_prompt[i++];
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
    parsed.reading_katakana = std::string(active_prompt);
  }
  return parsed;
}

std::string BuildChatCompletionsRequestJson(std::string_view model,
                                            std::string_view zenz_prompt,
                                            int max_tokens,
                                            bool use_max_completion_tokens,
                                            bool manual_correction,
                                            bool translate_to_english) {
  const ParsedZenzPrompt parsed = ParseZenzPrompt(zenz_prompt);

  constexpr std::string_view kLiveSystemPrompt =
      "あなたは日本語IMEのライブ文脈変換エンジンです。"
      "与えられた「読み(カタカナ)」と前後の文脈から、最も自然な日本語の変換結果のみを出力してください。"
      "誤字・脱字修復: そのままでは意味が通らない明らかな入力ミス（長音「ー」・促音「ッ」・撥音「ン」・拗音・送り仮名・助詞の抜け、濁点・半濁点の誤り、1〜2文字の打ち間違いや文字の入れ替わり）に限り、元の読みと音が近い自然な表記へ最小限で修復してよい。"
      "厳禁: そのまま意味が通る単語を類義語や別語へ言い換えること、カタカナ語・外来語を和語や漢語へ訳すこと（例: リクエスト数 → 依頼数 は禁止）、元の読みと音が大きく異なる別の動詞・名詞へ勝手に差し替えること（例: スルンデナクテ → 読んでなくて は禁止）。"
      "重要: 入力の読みが示す文体（口語・タメ口・くだけた話し言葉・常体・ですます調・敬語）と語尾は絶対に維持すること。"
      "口語として自然に通じる表現（例: 〜だよね、〜してる、〜かも、〜じゃん、〜ちゃう、〜なんだ）を勝手に丁寧語・ですます調・書き言葉へ書き換えないこと。"
      "補助動詞や口語表現（〜てみる、〜ちゃう、〜ください、〜ありがとう、〜こと、〜とき等）を不自然に漢字化せず、自然なひらがな・カタカナ表記にすること。"
      "制約: 変換後の文字列だけを1行で出力すること。"
      "挨拶、解説、Markdown記号、引用符、改行、前後の文脈の繰り返しは絶対に含めないこと。";

  constexpr std::string_view kManualCorrectionSystemPrompt =
      "あなたは日本語IMEの確定前センテンス補正エンジンです。"
      "与えられた「読み(カタカナ)」と前後の文脈から、まずそのまま変換したときに日本語として自然に意味が通るかを確認してください。"
      "そのままでは意味が通らない・不自然な箇所がある場合は、入力時の脱字（長音「ー」・促音「ッ」・撥音「ン」・拗音・送り仮名などの抜け）、濁点・半濁点の誤り、誤字・打ち間違い・文字の入れ替わり、ローマ字の打ち損じによる余分な英字の混入、助詞や活用の明らかな破綻を文脈から推測し、本来の意図に沿った最も自然な日本語の文全体のみを出力してください。"
      "（例: ココデリサチシマス → ここでリサーチします / ファイrンチューニング → ファインチューニング / アリガトゴザイマス → ありがとうございます）"
      "厳禁: そのまま意味が通る単語を類義語や別語へ言い換えること、カタカナ語・外来語を和語や漢語へ訳すこと（例: リクエスト数 → 依頼数 は禁止）、元の読みと音が大きく異なる別の動詞・名詞へ勝手に差し替えること。"
      "元の文の意味・意図・文体（口語・タメ口・常体・ですます調・敬語）や語尾は絶対に書き換えず、口語として自然に通じる表現を勝手に丁寧語や書き言葉に直さないこと。"
      "そのまま意味が自然に通る部分は無理に言い換えず自然な変換結果にしてください。"
      "制約: 補正後の文字列だけを1行で出力すること。"
      "挨拶、解説、Markdown記号、引用符、改行、前後の文脈の繰り返しは絶対に含めないこと。";

  constexpr std::string_view kTranslateToEnglishSystemPrompt =
      "あなたは日本語IMEの確定前テキスト英語化エンジンです。"
      "与えられた「入力」と前後の文脈から、自然な英語に変換・翻訳した結果のみを出力してください。"
      "単語や固有名詞・製品名・サービス名（例: ジェミニ → Gemini / ギットハブ → GitHub / 東京 → Tokyo）はその最も一般的な英語表記のみを出力してください。"
      "文やフレーズ（例: あすは登山に行きます → I am going mountain climbing tomorrow.）は自然で正確な英語の文に翻訳してください。"
      "元の意味や意図を変えたり、余計な補足や説明を付け足したりしないでください。"
      "制約: 英語化後の文字列だけを1行で出力すること。"
      "挨拶、解説、Markdown記号、引用符、改行、前後の文脈の繰り返しは絶対に含めないこと。";

  const std::string_view system_prompt =
      translate_to_english
          ? kTranslateToEnglishSystemPrompt
          : (manual_correction ? kManualCorrectionSystemPrompt
                               : kLiveSystemPrompt);

  std::string user_prompt;
  if (!parsed.recent_history.empty()) {
    user_prompt += "直前の文脈: ";
    user_prompt += parsed.recent_history;
    user_prompt += "\n";
  }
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
  user_prompt += translate_to_english ? "入力: " : "読み: ";
  user_prompt += parsed.reading_katakana;

  const int clamped_tokens = std::clamp(max_tokens, 4, 4096);

  std::string body = "{";
  if (!model.empty()) {
    body += "\"model\":\"" + JsonEscapeUtf8(model) + "\",";
  }
  body += "\"messages\":[";
  body += "{\"role\":\"system\",\"content\":\"" +
          JsonEscapeUtf8(system_prompt) + "\"},";
  body += "{\"role\":\"user\",\"content\":\"" +
          JsonEscapeUtf8(user_prompt) + "\"}";
  body += "],";
  body += "\"temperature\":0,";
  if (use_max_completion_tokens &&
      model.find("thinking") != std::string_view::npos) {
    body += "\"reasoning_effort\":\"low\",";
  }
  body += use_max_completion_tokens ? "\"max_completion_tokens\":"
                                    : "\"max_tokens\":";
  body += std::to_string(clamped_tokens) + ",";
  body += "\"stream\":false";
  body += "}";
  return body;
}

std::string CleanChatCompletionText(std::string_view text,
                                    uint32_t max_output_chars) {
  // Strip <think>...</think> reasoning blocks emitted by thinking models.
  std::string stripped;
  {
    constexpr std::string_view kThinkOpen = "<think>";
    constexpr std::string_view kThinkClose = "</think>";
    size_t cursor = 0;
    while (cursor < text.size()) {
      const size_t open_pos = text.find(kThinkOpen, cursor);
      if (open_pos == std::string_view::npos) {
        stripped.append(text.substr(cursor));
        break;
      }
      stripped.append(text.substr(cursor, open_pos - cursor));
      const size_t close_pos =
          text.find(kThinkClose, open_pos + kThinkOpen.size());
      if (close_pos == std::string_view::npos) {
        // Unclosed <think> block: discard trailing reasoning text.
        break;
      }
      cursor = close_pos + kThinkClose.size();
    }
  }
  std::string_view s = TrimAsciiWhitespace(stripped);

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
