#ifndef OUTLOOK_GUARDIAN_LLM_H_
#define OUTLOOK_GUARDIAN_LLM_H_

// Pure logic of the translation of the alarms with a large language model:
// the request to any server with an OpenAI-compatible chat completions API
// (Ollama, LM Studio, llama.cpp, vLLM, OpenAI, OpenRouter, ...), and the
// checks on its answer.
//
// A language model makes mistakes, and small ones make many: a wrong depth or
// the wrong side of the boat is worse than a sentence in a foreign language.
// llm_accepts() therefore compares the answer with the notification, and the
// original is spoken if a number, a side or a safety term does not match.
//
// Nothing here depends on Arduino, ESP-IDF or SensESP, so the header is unit
// tested on the host: pio test -e native -f native/test_outlook_guardian_llm

#include <ArduinoJson.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "outlook_guardian_logic.h"

namespace outlook_guardian {

///////////////////////////////////////////////////////////////////////////////
// Text helpers

inline std::string llm_trim(const std::string& text) {
  const char* const blanks = " \t\r\n";
  const size_t start = text.find_first_not_of(blanks);
  if (start == std::string::npos) {
    return "";
  }
  return text.substr(start, text.find_last_not_of(blanks) - start + 1);
}

// With plain spaces instead of those that keep a number and its unit together.
inline std::string llm_plain_spaces(std::string text) {
  for (const char* space : {"\u00a0", "\u202f", "\u2009"}) {
    const std::string wide = space;
    for (size_t at = text.find(wide); at != std::string::npos;
         at = text.find(wide, at + 1)) {
      text.replace(at, wide.size(), " ");
    }
  }
  return text;
}

inline std::string llm_lower(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return text;
}

// ASCII letters and the bytes of the characters that are not ASCII.
inline bool llm_is_letter(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (static_cast<uint8_t>(c) & 0x80) != 0;
}

inline bool llm_is_digit(char c) { return c >= '0' && c <= '9'; }

// Whether the text contains one of the phrases, which are separated by `|`,
// as whole words. A phrase that ends with `*` may also be the beginning of a
// longer word. Both are to be in lower case.
inline bool llm_contains(const std::string& text, const std::string& phrases) {
  size_t start = 0;
  while (start < phrases.size()) {
    size_t end = phrases.find('|', start);
    if (end == std::string::npos) {
      end = phrases.size();
    }
    std::string phrase = phrases.substr(start, end - start);
    const bool beginning = !phrase.empty() && phrase.back() == '*';
    if (beginning) {
      phrase.pop_back();
    }
    start = end + 1;
    for (size_t at = text.find(phrase); at != std::string::npos;
         at = text.find(phrase, at + 1)) {
      const size_t after = at + phrase.size();
      if ((at == 0 || !llm_is_letter(text[at - 1])) &&
          (beginning || after == text.size() ||
           !llm_is_letter(text[after]))) {
        return true;
      }
    }
  }
  return false;
}

// The numbers in a text, in a form that does not depend on the language:
// "1.013,25" and "1,013.25" are both "1013.25".
inline std::set<std::string> llm_numbers(const std::string& text) {
  std::set<std::string> numbers;
  size_t i = 0;
  while (i < text.size()) {
    if (!llm_is_digit(text[i])) {
      i++;
      continue;
    }
    std::string number;
    std::vector<size_t> separators;  // Positions in `number`
    bool mixed = false;
    while (i < text.size() &&
           (llm_is_digit(text[i]) ||
            ((text[i] == '.' || text[i] == ',') && i + 1 < text.size() &&
             llm_is_digit(text[i + 1])))) {
      if (!llm_is_digit(text[i])) {
        mixed = mixed || (!separators.empty() &&
                          number[separators.front()] != text[i]);
        separators.push_back(number.size());
      }
      number += text[i++];
    }
    // One separator, or the last of two kinds, is the decimal point. The
    // others group the thousands.
    const size_t point = separators.size() == 1 || mixed ? separators.back()
                                                         : std::string::npos;
    std::string whole;
    std::string fraction;
    for (size_t j = 0; j < number.size(); j++) {
      if (llm_is_digit(number[j])) {
        (point != std::string::npos && j > point ? fraction : whole) +=
            number[j];
      }
    }
    // "3.0" is "3", but three zeros may be thousands.
    if (fraction.size() < 3) {
      while (!fraction.empty() && fraction.back() == '0') {
        fraction.pop_back();
      }
    }
    numbers.insert(fraction.empty() ? whole : whole + "." + fraction);
  }
  return numbers;
}

///////////////////////////////////////////////////////////////////////////////
// Plain speech

// Take a statistic, such as "σ = 0.27 m" or "P = > 99 %", off the start of
// `text`. Returns false, and leaves the text alone, if there is none.
// `probability` is set if it was one: "over 99%".
inline bool llm_take_statistic(std::string& text, std::string& probability) {
  size_t at = text.find_first_not_of(' ');
  if (at == std::string::npos) {
    return false;
  }
  const auto skip = [&](const char* token) {
    const std::string wanted = token;
    if (text.compare(at, wanted.size(), wanted) != 0) {
      return false;
    }
    at += wanted.size();
    return true;
  };
  const auto skip_blanks = [&]() {
    while (skip(" ")) {
    }
  };
  const bool is_probability = skip("P");
  if (!is_probability && !skip("\u03bc") && !skip("\u00b5") &&
      !skip("\u03c3")) {
    return false;
  }
  skip_blanks();
  if (!skip("=")) {
    return false;
  }
  skip_blanks();
  const bool over = skip(">") || skip("\u2265");
  const bool under = !over && (skip("<") || skip("\u2264"));
  skip_blanks();
  if (!skip("-") && !skip("\u2212")) {
    skip("+");
  }
  skip_blanks();
  const size_t number = at;
  skip("\u221e");  // Land has no depth: the mean is minus infinity
  while (at < text.size() &&
         (llm_is_digit(text[at]) ||
          ((text[at] == '.' || text[at] == ',') && at > number &&
           at + 1 < text.size() && llm_is_digit(text[at + 1])))) {
    at++;
  }
  if (at == number) {
    return false;
  }
  const std::string value = text.substr(number, at - number);
  const size_t after_number = at;
  skip_blanks();
  const bool percent = skip("%");
  if (is_probability && !percent) {
    return false;
  }
  if (!percent) {
    // The unit, if there is one
    size_t end = at;
    while (end < text.size() && llm_is_letter(text[end])) {
      end++;
    }
    at = llm_contains("m|cm|km|ft|nm|kn", text.substr(at, end - at)) &&
                 end > at
             ? end
             : after_number;
  }
  if (is_probability) {
    probability = (over ? "over " : under ? "under " : "") + value + "%";
  }
  text.erase(0, at);
  return true;
}

// The words of a direction of the compass, such as "SSW", or nullptr. `column`
// is an LlmLanguage; English by default.
inline const char* llm_compass_words(const std::string& letters,
                                     size_t column = 0) {
  static const char* const kDirections[][6] = {
      {"N", "north", "nord", "Norden",
       "norte", "nord"},
      {"NNE", "north-northeast", "nord-nord-est", "Nordnordosten",
       "nornoreste", "nord-nord-est"},
      {"NE", "northeast", "nord-est", "Nordosten",
       "noreste", "nord-est"},
      {"ENE", "east-northeast", "est-nord-est", "Ostnordosten",
       "estenoreste", "est-nord-est"},
      {"E", "east", "est", "Osten",
       "este", "est"},
      {"ESE", "east-southeast", "est-sud-est", "Ostsüdosten",
       "estesureste", "est-sud-est"},
      {"SE", "southeast", "sud-est", "Südosten",
       "sureste", "sud-est"},
      {"SSE", "south-southeast", "sud-sud-est", "Südsüdosten",
       "sursureste", "sud-sud-est"},
      {"S", "south", "sud", "Süden",
       "sur", "sud"},
      {"SSW", "south-southwest", "sud-sud-ovest", "Südsüdwesten",
       "sursuroeste", "sud-sud-ouest"},
      {"SW", "southwest", "sud-ovest", "Südwesten",
       "suroeste", "sud-ouest"},
      {"WSW", "west-southwest", "ovest-sud-ovest", "Westsüdwesten",
       "oestesuroeste", "ouest-sud-ouest"},
      {"W", "west", "ovest", "Westen",
       "oeste", "ouest"},
      {"WNW", "west-northwest", "ovest-nord-ovest", "Westnordwesten",
       "oestenoroeste", "ouest-nord-ouest"},
      {"NW", "northwest", "nord-ovest", "Nordwesten",
       "noroeste", "nord-ouest"},
      {"NNW", "north-northwest", "nord-nord-ovest", "Nordnordwesten",
       "nornoroeste", "nord-nord-ouest"},
  };
  for (const auto& direction : kDirections) {
    if (letters == direction[0]) {
      return direction[column + 1];
    }
  }
  return nullptr;
}

// Put a telegraphic "SHALLOW S 100 m -7 m" into words: "Shallow water, depth
// 7 m, 100 m to the south". The first number is the distance, the negative one
// the height of the bottom. Any other text is returned unchanged.
inline std::string llm_plain_shallow(const std::string& text) {
  const size_t start = llm_lower(text).rfind("shallow ");
  if (start == std::string::npos ||
      (start > 0 && llm_is_letter(text[start - 1]))) {
    return text;
  }
  std::vector<std::string> words;
  for (size_t at = start; at < text.size();) {
    size_t end = text.find(' ', at);
    if (end == std::string::npos) {
      end = text.size();
    }
    if (end > at) {
      std::string word = text.substr(at, end - at);
      // "100m" is "100 m"
      size_t digits = word.find_last_of("0123456789");
      if (digits != std::string::npos && digits + 1 < word.size() &&
          llm_is_letter(word[digits + 1])) {
        words.push_back(word.substr(0, digits + 1));
        word = word.substr(digits + 1);
      }
      words.push_back(word);
    }
    at = end + 1;
  }
  size_t i = 1;
  const char* direction =
      i < words.size() ? llm_compass_words(words[i]) : nullptr;
  i += direction != nullptr ? 1 : 0;
  if (words.size() != i + 4) {
    return text;
  }
  const auto is_number = [](const std::string& word) {
    return !word.empty() && llm_is_digit(word[0]) &&
           word.find_first_not_of("0123456789.,") == std::string::npos;
  };
  const auto is_length = [](const std::string& word) {
    return word == "m" || word == "ft" || word == "km" || word == "nm" ||
           word == "NM";
  };
  std::string depth = words[i + 2];
  const std::string minus = "\u2212";
  const size_t sign = depth[0] == '-'                 ? 1
                      : depth.rfind(minus, 0) == 0 ? minus.size()
                                                   : 0;
  depth.erase(0, sign);
  if (sign == 0 || !is_number(words[i]) || !is_length(words[i + 1]) ||
      !is_number(depth) || !is_length(words[i + 3])) {
    return text;
  }
  return text.substr(0, start) + "Shallow water, depth " + depth + " " +
         words[i + 3] + ", " + words[i] + " " + words[i + 1] +
         (direction != nullptr ? std::string(" to the ") + direction
                               : std::string(" away"));
}

// Nine digits are of no use to the ear.
inline std::string llm_plain_mmsi(std::string text) {
  const std::string mmsi = "MMSI ";
  for (size_t at = text.find(mmsi); at != std::string::npos;
       at = text.find(mmsi, at + 1)) {
    size_t end = at + mmsi.size();
    while (end < text.size() && llm_is_digit(text[end])) {
      end++;
    }
    if (end - at - mmsi.size() == 9 &&
        (at == 0 || !llm_is_letter(text[at - 1]))) {
      text.replace(at, end - at, "an unnamed vessel");
    }
  }
  return text;
}

// What to say of a notification that shows how it was worked out. In
//   shoal ahead: charted 2 m + 1 m tide − draft 1.9 m → μ = 1.1 m, σ = 0.3 m,
//   P = 24 %
// nobody can follow the sum by ear, so only "shoal ahead, probability 24%" is
// spoken. The display and the web application show all of it. Any other text
// is returned unchanged, and so is whatever follows the statistics.
inline std::string llm_plain_sum(const std::string& text) {
  const std::string arrow = "\u2192";
  const size_t result = text.find(arrow);
  if (result == std::string::npos) {
    return text;
  }
  // The sum starts after the last colon before the result.
  const size_t colon = text.rfind(": ", result);
  if (colon == std::string::npos || llm_trim(text.substr(0, colon)).empty()) {
    return text;
  }
  const std::string sum = text.substr(colon + 2, result - colon - 2);
  if (llm_numbers(sum).empty() || (sum.find(" + ") == std::string::npos &&
                                   sum.find(" - ") == std::string::npos &&
                                   sum.find(" \u2212 ") == std::string::npos)) {
    return text;
  }
  std::string rest = text.substr(result + arrow.size());
  std::string probability;
  if (!llm_take_statistic(rest, probability)) {
    return text;
  }
  while (!rest.empty() && (rest[0] == ',' || rest[0] == ';')) {
    std::string next = rest.substr(1);
    if (!llm_take_statistic(next, probability)) {
      break;
    }
    rest = next;
  }
  std::string plain = llm_trim(text.substr(0, colon));
  if (sum.rfind("land ", 0) == 0) {
    plain += ", land";
  }
  if (!probability.empty()) {
    plain += ", probability " + probability;
  }
  return llm_trim(plain + rest);
}

// What to say of a notification, as opposed to what to show of it.
inline std::string llm_plain(const std::string& text) {
  return llm_plain_mmsi(
      llm_plain_shallow(llm_plain_sum(llm_plain_spaces(text))));
}

///////////////////////////////////////////////////////////////////////////////
// Request

// The address of the chat completions of the server. `base` is what the user
// has entered: "http://192.168.1.10:11434", ".../v1" or the full address.
// Empty if it is not an HTTP address.
inline std::string llm_chat_url(const std::string& base) {
  std::string url = llm_trim(base);
  const std::string lower = llm_lower(url);
  const size_t host = lower.rfind("http://", 0) == 0    ? 7
                      : lower.rfind("https://", 0) == 0 ? 8
                                                        : 0;
  while (url.size() > host && url.back() == '/') {
    url.pop_back();
  }
  if (host == 0 || url.size() == host ||
      url.find_first_of(" \t\r\n") != std::string::npos) {
    return "";
  }
  const std::string path = "/chat/completions";
  if (url.size() > path.size() &&
      url.compare(url.size() - path.size(), path.size(), path) == 0) {
    return url;
  }
  if (url.find('/', host) == std::string::npos) {
    url += "/v1";
  }
  return url + path;
}

// Whether a number and a unit of length follow at `at`, as in "S 100 m".
inline bool llm_distance_follows(const std::string& text, size_t at) {
  if (at >= text.size() || text[at] != ' ') {
    return false;
  }
  const size_t number = at + 1;
  size_t end = number;
  while (end < text.size() && (llm_is_digit(text[end]) || text[end] == '.' ||
                               text[end] == ',')) {
    end++;
  }
  if (end == number) {
    return false;
  }
  end += end < text.size() && text[end] == ' ' ? 1 : 0;
  size_t unit = end;
  while (unit < text.size() && llm_is_letter(text[unit])) {
    unit++;
  }
  return unit > end && llm_contains("m|km|ft|nm|NM", text.substr(end, unit - end));
}

// Expand the abbreviations and symbols common in alarm texts. Small models
// guess them, and guess wrong: "STBD" became the port side. `units` tells
// whether to expand those as well: llm_speakable() has them in every language.
inline std::string llm_expand(const std::string& text, bool units = true) {
  struct Abbreviation {
    const char* shorthand;
    const char* words;
    // Any: whatever its case. Exact: only as written here, because it is a
    // word otherwise. Unit: as written here, right after a number.
    enum { kAny, kExact, kUnit } match;
  };
  static const Abbreviation kAbbreviations[] = {
      {"stbd", "starboard", Abbreviation::kAny},
      {"mob", "man overboard", Abbreviation::kAny},
      {"batt", "battery", Abbreviation::kAny},
      {"temp", "temperature", Abbreviation::kAny},
      {"cpa", "closest point of approach", Abbreviation::kAny},
      {"tcpa", "time to closest point of approach", Abbreviation::kAny},
      {"sog", "speed over ground", Abbreviation::kAny},
      {"cog", "course over ground", Abbreviation::kAny},
      {"xte", "cross track error", Abbreviation::kAny},
      {"dtw", "distance to waypoint", Abbreviation::kAny},
      {"ttg", "time to go", Abbreviation::kAny},
      {"ukc", "under-keel clearance", Abbreviation::kAny},
      {"aws", "apparent wind speed", Abbreviation::kAny},
      {"tws", "true wind speed", Abbreviation::kAny},
      {"DPT", "depth", Abbreviation::kExact},
      {"BRG", "bearing", Abbreviation::kExact},
      {"HDG", "heading", Abbreviation::kExact},
      {"WPT", "waypoint", Abbreviation::kExact},
      {"SOC", "state of charge", Abbreviation::kExact},
      {"FWD", "forward", Abbreviation::kExact},
      {"VOLT", "voltage", Abbreviation::kExact},
      {"LVL", "level", Abbreviation::kExact},
      {"ENG", "engine", Abbreviation::kExact},
      {"GEN", "generator", Abbreviation::kExact},
      {"PRESS", "pressure", Abbreviation::kExact},
      {"HI", "high", Abbreviation::kExact},
      {"LO", "low", Abbreviation::kExact},
      // Statistics of a forecast. The voices cannot read Greek letters, and
      // llm_is_latin() rejects an answer that repeats them.
      {"\u03bc", "mean", Abbreviation::kExact},
      {"\u00b5", "mean", Abbreviation::kExact},  // The micro sign
      {"\u03c3", "standard deviation", Abbreviation::kExact},
      {"m", "meters", Abbreviation::kUnit},
      {"km", "kilometers", Abbreviation::kUnit},
      {"cm", "centimeters", Abbreviation::kUnit},
      {"ft", "feet", Abbreviation::kUnit},
      {"C", "degrees Celsius", Abbreviation::kUnit},
      {"F", "degrees Fahrenheit", Abbreviation::kUnit},
      {"V", "volts", Abbreviation::kUnit},
      {"A", "amperes", Abbreviation::kUnit},
      {"Ah", "ampere hours", Abbreviation::kUnit},
      {"h", "hours", Abbreviation::kUnit},
      {"L", "liters", Abbreviation::kUnit},
      {"rpm", "revolutions per minute", Abbreviation::kUnit},
      {"RPM", "revolutions per minute", Abbreviation::kUnit},
      {"hPa", "hectopascals", Abbreviation::kUnit},
      {"mbar", "millibars", Abbreviation::kUnit},
      {"nm", "nautical miles", Abbreviation::kUnit},
      {"NM", "nautical miles", Abbreviation::kUnit},
      {"s", "seconds", Abbreviation::kUnit},
      {"min", "minutes", Abbreviation::kUnit},
      {"kn", "knots", Abbreviation::kUnit},
      {"kts", "knots", Abbreviation::kUnit},
  };
  std::string expanded;
  size_t i = 0;
  while (i < text.size()) {
    // The degree sign is not a letter, but a byte of it looks like one.
    const std::string degree = "\u00b0";
    if (text.compare(i, degree.size(), degree) == 0) {
      if (!units) {
        expanded += degree;
        i += degree.size();
        continue;
      }
      const char scale =
          i + degree.size() < text.size() ? text[i + degree.size()] : ' ';
      const bool known = scale == 'C' || scale == 'F';
      if (!expanded.empty() && expanded.back() != ' ') {
        expanded += ' ';
      }
      expanded += scale == 'C'   ? "degrees Celsius"
                  : scale == 'F' ? "degrees Fahrenheit"
                                 : "degrees";
      i += degree.size() + (known ? 1 : 0);
      continue;
    }
    if (!llm_is_letter(text[i])) {
      expanded += text[i++];
      continue;
    }
    size_t end = i;
    while (end < text.size() && llm_is_letter(text[end]) &&
           text.compare(end, degree.size(), degree) != 0) {
      end++;
    }
    const std::string word = text.substr(i, end - i);
    const std::string lower = llm_lower(word);
    const bool attached = i > 0 && llm_is_digit(text[i - 1]);
    const bool after_number =
        attached || (i > 1 && text[i - 1] == ' ' && llm_is_digit(text[i - 2]));
    std::string replacement = word;
    // A single letter may be anything, unless it tells where something is.
    const char* direction = llm_compass_words(word);
    if (direction != nullptr && !after_number &&
        (word.size() > 1 || llm_distance_follows(text, end))) {
      replacement = direction;
    }
    for (const Abbreviation& entry : kAbbreviations) {
      if (entry.match == Abbreviation::kUnit && !units) {
        continue;
      }
      if (entry.match == Abbreviation::kAny     ? lower == entry.shorthand
          : entry.match == Abbreviation::kExact ? word == entry.shorthand
                                                : after_number &&
                                                      word == entry.shorthand) {
        replacement = entry.words;
        if (attached) {
          replacement = " " + replacement;
        }
        break;
      }
    }
    expanded += replacement;
    i = end;
  }
  return expanded;
}

// The languages, in the order of the columns of the glossary.
enum class LlmLanguage { kEnglish, kItalian, kGerman, kSpanish, kFrench };

inline LlmLanguage llm_language(const std::string& code) {
  const std::string prefix = code.substr(0, 2);
  return prefix == "it"   ? LlmLanguage::kItalian
         : prefix == "de" ? LlmLanguage::kGerman
         : prefix == "es" ? LlmLanguage::kSpanish
         : prefix == "fr" ? LlmLanguage::kFrench
                          : LlmLanguage::kEnglish;
}

inline const char* llm_language_name(const std::string& code) {
  static const char* const kNames[] = {"English", "Italian", "German",
                                       "Spanish", "French"};
  return code == "en-GB"
             ? "British English"
             : kNames[static_cast<size_t>(llm_language(code))];
}

// Terms of the sea that small models get wrong. The model is told the
// translation of those that occur in a notification.
struct LlmTerm {
  // In the notification, in lower case, separated by `|`
  const char* source;
  // How to say it, by LlmLanguage
  const char* words[5];
  // For a safety term, the beginnings or fragments of words of which one must
  // be in the answer, in lower case, by LlmLanguage. nullptr for the others.
  const char* required[5];
};

inline const std::vector<LlmTerm>& llm_glossary() {
  static const LlmTerm kGlossary[] = {  // See llm_units()
      {"man overboard|person overboard|crew overboard",
       {"man overboard", "uomo a mare", "Mann über Bord", "hombre al agua",
        "homme à la mer"},
       {"overboard", "a mare|in mare", "über bord", "al agua", "à la mer"}},
      {"abandon ship",
       {"abandon ship", "abbandonare la nave", "Schiff verlassen",
        "abandonar el barco", "abandonner le navire"},
       {"abandon", "abbandon", "verlassen", "abandon", "abandon"}},
      {"fire",
       {"fire", "incendio", "Feuer", "incendio", "incendie"},
       {"fire", "incendio|fuoco", "feuer|brand", "incendio|fuego",
        "incendie|feu"}},
      // A test raised with the Signal K plugin must not pass for a real alarm.
      {"test",
       {"test", "test", "Test", "prueba", "test"},
       {"test", "test|prova", "test|probe", "test|prueba", "test|essai"}},
      {"collision",
       {"collision", "collisione", "Kollision", "colisión", "collision"},
       {"collision", "collision", "kollision", "colisi", "collision"}},
      {"anchor",
       {"anchor", "ancora", "Anker", "ancla", "ancre"},
       {"anchor", "ancora", "anker", "ancla", "ancre"}},
      {"anchor drag|anchor dragging|dragging anchor|anchor is dragging",
       {"the anchor is dragging", "l'ancora sta arando", "der Anker slippt",
        "el ancla está garreando", "l'ancre dérape"},
       {}},
      // Told nothing, translategemma makes it "presenza di fondale", which only
      // says that there is a bottom.
      {"shoal|shoals",
       {"shoal", "secca", "Untiefe", "bajo fondo", "haut-fond"},
       {"shoal|shallow", "bassofond|bassi fond|basso fond|secca|secche",
        "untief|flach", "bajo|bajío", "haut-fond|hauts-fonds|hauts fonds|"
        "haut fond"}},
      // Next to a distance, a time becomes one too: "30 metri".
      {"seconds",
       {"seconds", "secondi", "Sekunden", "segundos", "secondes"},
       {"second", "second", "sekunde", "segundo", "seconde"}},
      {"minutes",
       {"minutes", "minuti", "Minuten", "minutos", "minutes"},
       {"minute", "minut", "minute", "minuto", "minute"}},
      {"bilge", {"bilge", "sentina", "Bilge", "sentina", "cale"}, {}},
      {"bilge pump",
       {"bilge pump", "pompa di sentina", "Bilgepumpe", "bomba de achique",
        "pompe de cale"},
       {}},
      {"shallow water|shallow",
       {"shallow water", "bassi fondali", "flaches Wasser",
        "aguas poco profundas", "eaux peu profondes"},
       {"shallow|shoal", "bassi fond|basso fond|bassofond|secca|poco profond",
        "flach|untief", "poco profund|bajo fondo|baja profundidad",
        "peu profond|haut-fond|hauts-fonds"}},
      {"land",
       {"land", "terra", "Land", "tierra", "terre"},
       {"land", "terra", "land", "tierra", "terre"}},
      {"depth", {"depth", "profondità", "Tiefe", "profundidad", "profondeur"},
       {}},
      {"collision risk",
       {"collision risk", "rischio di collisione", "Kollisionsgefahr",
        "riesgo de colisión", "risque de collision"},
       {}},
      {"closest point of approach",
       {"closest approach", "distanza minima di passaggio",
        "geringster Passierabstand", "distancia mínima de paso",
        "distance minimale de passage"},
       {}},
      {"unnamed vessel",
       {"unnamed vessel", "nave senza nome", "Schiff ohne Namen",
        "barco sin nombre", "navire sans nom"},
       {}},
      // With a value, small models take it for a reading and leave out "high".
      {"high temperature",
       {"high temperature", "alta temperatura", "hohe Temperatur",
        "temperatura alta", "température élevée"},
       {}},
      {"low temperature",
       {"low temperature", "bassa temperatura", "niedrige Temperatur",
        "temperatura baja", "température basse"},
       {}},
      {"high pressure",
       {"high pressure", "alta pressione", "hoher Druck", "presión alta",
        "pression élevée"},
       {}},
      {"low pressure",
       {"low pressure", "bassa pressione", "niedriger Druck", "presión baja",
        "pression basse"},
       {}},
      {"freezer",
       {"freezer", "congelatore", "Gefrierschrank", "congelador",
        "congélateur"},
       {}},
      {"fridge|refrigerator",
       {"fridge", "frigorifero", "Kühlschrank", "frigorífico",
        "réfrigérateur"},
       {}},
      {"grounding",
       {"grounding", "incaglio", "Grundberührung", "varada", "échouement"},
       {}},
      {"keel", {"keel", "chiglia", "Kiel", "quilla", "quille"}, {}},
      {"engine room",
       {"engine room", "sala macchine", "Maschinenraum", "sala de máquinas",
        "salle des machines"},
       {}},
      {"house bank|house battery",
       {"house battery bank", "batterie di servizio", "Servicebatterie",
        "baterías de servicio", "batteries de service"},
       {}},
      {"starboard",
       {"starboard", "dritta", "Steuerbord", "estribor", "tribord"},
       {}},
      {"port", {"port", "sinistra", "Backbord", "babor", "bâbord"}, {}},
  };
  static const std::vector<LlmTerm> glossary(std::begin(kGlossary),
                                             std::end(kGlossary));
  return glossary;
}

// The units, for llm_same_units() and llm_speakable()
struct LlmUnit {
  // After a number, in lower case, in any of the languages
  const char* words;
  // As written, right after a number; separated by `|`
  const char* symbols;
  // How to say one of it and several, by LlmLanguage
  const char* one[5];
  const char* many[5];
};

inline const std::vector<LlmUnit>& llm_units() {
  // An array, which stays in the flash memory: the elements of a list would
  // first go on the stack.
  static const LlmUnit kUnits[] = {
      {"meter*|metre*|metri|metro|metros|mètre*",
       "m",
       {"meter", "metro", "Meter", "metro", "mètre"},
       {"meters", "metri", "Meter", "metros", "mètres"}},
      {"kilomet*|chilomet*|kilóm*|kilomèt*",
       "km",
       {"kilometer", "chilometro", "Kilometer", "kilómetro", "kilomètre"},
       {"kilometers", "chilometri", "Kilometer", "kilómetros", "kilomètres"}},
      {"centim*|zentim*|centím*",
       "cm",
       {"centimeter", "centimetro", "Zentimeter", "centímetro", "centimètre"},
       {"centimeters", "centimetri", "Zentimeter", "centímetros",
        "centimètres"}},
      {"feet|foot|piedi|piede|fuß|pie|pies|pied|pieds",
       "ft",
       {"foot", "piede", "Fuß", "pie", "pied"},
       {"feet", "piedi", "Fuß", "pies", "pieds"}},
      {"nautical*|miglia|miglio|seemeile*|milla*|mille*|mile|miles",
       "NM|nm",
       {"nautical mile", "miglio nautico", "Seemeile", "milla náutica",
        "mille nautique"},
       {"nautical miles", "miglia nautiche", "Seemeilen", "millas náuticas",
        "milles nautiques"}},
      {"knot*|nodi|nodo|knoten|nudo*|nœud*|noeud*",
       "kn|kts|kt",
       {"knot", "nodo", "Knoten", "nudo", "nœud"},
       {"knots", "nodi", "Knoten", "nudos", "nœuds"}},
      {"second*|sekunde*|segundo*",
       "s|sec",
       {"second", "secondo", "Sekunde", "segundo", "seconde"},
       {"seconds", "secondi", "Sekunden", "segundos", "secondes"}},
      {"minut*",
       "min",
       {"minute", "minuto", "Minute", "minuto", "minute"},
       {"minutes", "minuti", "Minuten", "minutos", "minutes"}},
      {"hour*|ora|ore|stunde*|hora*|heure*",
       "h",
       {"hour", "ora", "Stunde", "hora", "heure"},
       {"hours", "ore", "Stunden", "horas", "heures"}},
      {"degrees celsius|degree celsius|gradi celsius|grado celsius|"
       "grad celsius|grados celsius|degrés celsius|degré celsius|gradi|grado|"
       "grad|degree*|grados|degré*",
       "\u00b0C|\u00b0 C|C",
       {"degree Celsius", "grado Celsius", "Grad Celsius", "grado Celsius",
        "degré Celsius"},
       {"degrees Celsius", "gradi Celsius", "Grad Celsius", "grados Celsius",
        "degrés Celsius"}},
      {"",
       "\u00b0",
       {"degree", "grado", "Grad", "grado", "degré"},
       {"degrees", "gradi", "Grad", "grados", "degrés"}},
      {"percent|per cent|per cento|percento|prozent|por ciento|pour cent",
       "%",
       {"percent", "per cento", "Prozent", "por ciento", "pour cent"},
       {"percent", "per cento", "Prozent", "por ciento", "pour cent"}},
      {"volt|volts|voltios|voltio",
       "V",
       {"volt", "volt", "Volt", "voltio", "volt"},
       {"volts", "volt", "Volt", "voltios", "volts"}},
      {"amp*",
       "A",
       {"ampere", "ampere", "Ampere", "amperio", "ampère"},
       {"amperes", "ampere", "Ampere", "amperios", "ampères"}},
      {"liter*|litre*|litri|litro*",
       "L|l",
       {"liter", "litro", "Liter", "litro", "litre"},
       {"liters", "litri", "Liter", "litros", "litres"}},
      {"revolution*|giri|umdrehung*|revoluciones|tours",
       "rpm|RPM",
       {"revolution per minute", "giro al minuto", "Umdrehung pro Minute",
        "revolución por minuto", "tour par minute"},
       {"revolutions per minute", "giri al minuto", "Umdrehungen pro Minute",
        "revoluciones por minuto", "tours par minute"}},
      {"hectopascal*|ettopascal|hektopascal|hectopascales",
       "hPa",
       {"hectopascal", "ettopascal", "Hektopascal", "hectopascal",
        "hectopascal"},
       {"hectopascals", "ettopascal", "Hektopascal", "hectopascales",
        "hectopascals"}},
  };
  static const std::vector<LlmUnit> units(std::begin(kUnits),
                                          std::end(kUnits));
  return units;
}

// The length of the longest of the `phrases` that `text` has at `at`, as a
// whole word; 0 if none. A phrase that ends with `*` may be the beginning of
// a longer word, all of which counts.
inline size_t llm_phrase_at(const std::string& text, size_t at,
                            const std::string& phrases) {
  size_t longest = 0;
  for (size_t start = 0; start < phrases.size();) {
    size_t end = phrases.find('|', start);
    if (end == std::string::npos) {
      end = phrases.size();
    }
    std::string phrase = phrases.substr(start, end - start);
    start = end + 1;
    const bool beginning = phrase.back() == '*';
    if (beginning) {
      phrase.pop_back();
    }
    if (text.compare(at, phrase.size(), phrase) != 0) {
      continue;
    }
    size_t after = at + phrase.size();
    while (beginning && after < text.size() && llm_is_letter(text[after])) {
      after++;
    }
    const bool symbol = !llm_is_letter(phrase.back());
    if ((symbol || after == text.size() || !llm_is_letter(text[after])) &&
        after - at > longest) {
      longest = after - at;
    }
  }
  return longest;
}

// A number in a text, and the unit that follows it
struct LlmQuantity {
  std::string value;  // As from llm_numbers()
  size_t start;
  size_t end;       // Of the number
  size_t unit_end;  // `end` if there is no known unit
  int unit;         // Index in llm_units(), or -1
  bool negative;
  size_t sign_start;  // `start` if not negative
};

inline std::vector<LlmQuantity> llm_quantities(const std::string& text) {
  std::vector<LlmQuantity> quantities;
  const std::string lower = llm_lower(text);
  for (size_t i = 0; i < text.size();) {
    if (!llm_is_digit(text[i])) {
      i++;
      continue;
    }
    LlmQuantity quantity;
    quantity.start = i;
    while (i < text.size() &&
           (llm_is_digit(text[i]) ||
            ((text[i] == '.' || text[i] == ',') && i + 1 < text.size() &&
             llm_is_digit(text[i + 1])))) {
      i++;
    }
    quantity.end = i;
    quantity.value =
        *llm_numbers(text.substr(quantity.start, i - quantity.start)).begin();
    size_t at = i;
    while (at < text.size() && text[at] == ' ') {
      at++;
    }
    quantity.unit = -1;
    quantity.unit_end = i;
    const std::vector<LlmUnit>& units = llm_units();
    for (size_t unit = 0; unit < units.size(); unit++) {
      const size_t length =
          std::max(llm_phrase_at(text, at, units[unit].symbols),
                   units[unit].words[0] == '\0'
                       ? 0
                       : llm_phrase_at(lower, at, units[unit].words));
      if (length > 0 && at + length > quantity.unit_end) {
        quantity.unit = static_cast<int>(unit);
        quantity.unit_end = at + length;
      }
    }
    // A minus sign, unless it is a dash as in "10-12"
    const std::string minus = "\u2212";
    size_t sign = quantity.start;
    if (sign > 0 && text[sign - 1] == '-') {
      sign -= 1;
    } else if (sign >= minus.size() &&
               text.compare(sign - minus.size(), minus.size(), minus) == 0) {
      sign -= minus.size();
    }
    quantity.negative =
        sign < quantity.start &&
        (sign == 0 || (!llm_is_digit(text[sign - 1]) &&
                       !llm_is_letter(text[sign - 1])));
    quantity.sign_start = quantity.negative ? sign : quantity.start;
    quantities.push_back(quantity);
  }
  return quantities;
}

// The directions of the compass in a text, in any of the languages: "SE" for
// "southeast", "sud-est" and "südöstlich". Those that may be another word go
// to `doubtful`: "est" is French for "is", and "sur" for "on".
inline void llm_directions(const std::string& text,
                           std::set<std::string>& certain,
                           std::set<std::string>& doubtful) {
  static const char* const kParts[][2] = {
      {"north", "N"}, {"norte", "N"}, {"nord", "N"},  {"nor", "N"},
      {"south", "S"}, {"süd", "S"},   {"sud", "S"},   {"sur", "S"},
      {"east", "E"},  {"este", "E"},  {"est", "E"},   {"ost", "E"},
      {"öst", "E"},   {"west", "W"},  {"oeste", "W"}, {"ovest", "W"},
      {"ouest", "W"},
  };
  std::string letters;
  std::string whole;
  const auto finish = [&]() {
    if (!letters.empty()) {
      (llm_contains("est|este|sur|nor|ost", whole) ? doubtful : certain)
          .insert(letters);
    }
    letters.clear();
    whole.clear();
  };
  for (size_t i = 0; i < text.size();) {
    if (!llm_is_letter(text[i])) {
      if (text[i] != '-') {
        finish();
      }
      i++;
      continue;
    }
    size_t end = i;
    while (end < text.size() && llm_is_letter(text[end])) {
      end++;
    }
    const std::string word = text.substr(i, end - i);
    std::string found;
    size_t at = 0;
    for (bool more = true; more && at < word.size();) {
      more = false;
      size_t longest = 0;
      const char* letter = "";
      for (const auto& part : kParts) {
        const std::string name = part[0];
        // "noreste" is "nor" and "este", not "norte"
        if (name.size() > longest && word.compare(at, name.size(), name) == 0) {
          longest = name.size();
          letter = part[1];
        }
      }
      if (longest > 0) {
        found += letter;
        at += longest;
        more = true;
      }
    }
    const std::string ending = word.substr(at);
    if (found.empty() || (!ending.empty() && ending != "en" &&
                          ending != "lich" && ending != "ern" &&
                          ending != "wärts" && ending != "ward")) {
      finish();
    } else {
      letters += found;
      whole += word;
    }
    i = end;
  }
  finish();
}

// The limits in a text: the numbers right after a word such as "below", with
// `-` before them, or "above", with `+`.
inline std::set<std::string> llm_limits(const std::string& text) {
  const char* const above =
      "above|over|exceeds|higher than|greater than|more than|sopra|"
      "superior*|oltre|supera|più di|über|höher als|mehr als|encima|más de|"
      "supérieur*|au-dessus|plus de|dépasse";
  const char* const below =
      "below|under|lower than|less than|sotto|inferior*|meno di|unter|"
      "niedriger als|weniger als|geringer als|debajo|menos de|inférieur*|"
      "au-dessous|en dessous|moins de";
  // What may come in between
  const char* const fillers =
      "the|limit|of|a|al|ai|agli|allo|alla|i|il|lo|gli|la|le|di|dei|del|limite|"
      "dem|den|der|von|grenzwert|el|los|las|de|du|des|à|au|aux|minus|meno|"
      "menos|moins";
  std::set<std::string> limits;
  const std::vector<LlmQuantity> quantities = llm_quantities(text);
  for (size_t at = 0; at < text.size(); at++) {
    if (at > 0 && llm_is_letter(text[at - 1])) {
      continue;
    }
    const size_t up = llm_phrase_at(text, at, above);
    const size_t down = llm_phrase_at(text, at, below);
    if (up == 0 && down == 0) {
      continue;
    }
    size_t next = at + std::max(up, down);
    for (;;) {
      while (next < text.size() && text[next] == ' ') {
        next++;
      }
      const size_t filler =
          next < text.size() ? llm_phrase_at(text, next, fillers) : 0;
      if (filler == 0) {
        break;
      }
      next += filler;
    }
    for (const LlmQuantity& quantity : quantities) {
      if (quantity.sign_start == next) {
        limits.insert((up > down ? "+" : "-") + quantity.value);
      }
    }
  }
  return limits;
}

// Take the probability that llm_plain() has written out of the text. Small
// models leave it out, or make "over 99%" just 99%, so they do not get to see
// it. Returns it as a sentence in the language, or an empty string.
inline std::string llm_take_probability(std::string& text,
                                        const std::string& language) {
  // By LlmLanguage: exactly, over, under
  static const char* const kWords[][3] = {
      {"Probability ", "Probability over ", "Probability under "},
      {"Probabilità del ", "Probabilità superiore al ",
       "Probabilità inferiore al "},
      {"Wahrscheinlichkeit ", "Wahrscheinlichkeit über ",
       "Wahrscheinlichkeit unter "},
      {"Probabilidad del ", "Probabilidad superior al ",
       "Probabilidad inferior al "},
      {"Probabilité de ", "Probabilité supérieure à ",
       "Probabilité inférieure à "},
  };
  const std::string intro = ", probability ";
  const size_t start = text.find(intro);
  if (start == std::string::npos) {
    return "";
  }
  size_t at = start + intro.size();
  size_t form = 0;
  if (text.compare(at, 5, "over ") == 0) {
    form = 1;
    at += 5;
  } else if (text.compare(at, 6, "under ") == 0) {
    form = 2;
    at += 6;
  }
  const size_t end = text.find_first_not_of("0123456789.,", at);
  if (end == at || end == std::string::npos || text[end] != '%') {
    return "";
  }
  const std::string value = text.substr(at, end + 1 - at);
  text.erase(start, end + 1 - start);
  return kWords[static_cast<size_t>(llm_language(language))][form] + value +
         ".";
}

// The answer of the model, with the probability that it was not shown.
inline std::string llm_complete(std::string notification, std::string answer,
                                const std::string& language) {
  const std::string probability = llm_take_probability(notification, language);
  if (probability.empty() || answer.empty()) {
    return answer;
  }
  const char last = answer.back();
  return answer + (last == '.' || last == '!' ? " " : ". ") + probability;
}

// What to ask the model. A single user message: some models, such as Gemma,
// have no system message.
inline std::string llm_prompt(const std::string& notification,
                              const std::string& language) {
  const std::string name = llm_language_name(language);
  const size_t column = static_cast<size_t>(llm_language(language));
  std::string shown = notification;
  llm_take_probability(shown, language);
  const std::string text = llm_expand(shown);
  const std::string lower = llm_lower(text);
  std::string prompt =
      "You are the voice of the alarm system of a boat. Rewrite the "
      "notification below in " +
      name +
      " as one short, clear and natural sentence, easy to understand when it "
      "is heard once.\n"
      "- If it is not in " +
      name +
      ", translate it.\n"
      "- Keep every fact and every number, with the numbers in digits.\n"
      "- Do not add causes, advice or anything the notification does not "
      "say.\n";
  // Told only to keep the numbers, small models drop one of two, or take the
  // measured value for the limit.
  const std::set<std::string> values = llm_numbers(text);
  if (values.size() > 1) {
    std::string numbers;
    for (const std::string& number : values) {
      numbers += (numbers.empty() ? "" : ", ") + number;
    }
    prompt += "- Say all the numbers (" + numbers +
              ") and what each one is: a measured value is not its limit.\n";
  }
  std::string terms;
  const auto add_term = [&](const std::string& source, const char* words) {
    terms += std::string(terms.empty() ? "" : ", ") + "\"" + source +
             "\" is \"" + words + "\"";
  };
  for (const LlmTerm& term : llm_glossary()) {
    const std::string sources = term.source;
    for (size_t start = 0; start < sources.size();) {
      size_t end = sources.find('|', start);
      if (end == std::string::npos) {
        end = sources.size();
      }
      const std::string source = sources.substr(start, end - start);
      start = end + 1;
      if (llm_contains(lower, source)) {
        add_term(source, term.words[column]);
        break;
      }
    }
  }
  std::set<std::string> directions, doubtful;
  llm_directions(lower, directions, doubtful);
  for (const std::string& direction : directions) {
    const char* words = llm_compass_words(direction, column);
    if (words != nullptr) {
      add_term(llm_compass_words(direction), words);
    }
  }
  const std::set<std::string> limits = llm_limits(lower);
  static const char* const kAbove[] = {"above", "sopra i", "über", "por encima de",
                                       "au-dessus de"};
  static const char* const kBelow[] = {"below", "sotto i", "unter", "por debajo de",
                                       "en dessous de"};
  static const char* const kMinus[] = {"minus ", "meno ", "minus ", "menos ",
                                       "moins "};
  std::set<std::string> negative;
  for (const LlmQuantity& quantity : llm_quantities(lower)) {
    if (quantity.negative) {
      negative.insert(quantity.value);
    }
  }
  std::string limit_rule;
  for (const std::string& limit : limits) {
    limit_rule += (limit_rule.empty() ? "" : " and ") + std::string("\"") +
                  (limit[0] == '+' ? kAbove : kBelow)[column] + "\" " +
                  (negative.count(limit.substr(1)) > 0 ? kMinus[column] : "") +
                  limit.substr(1);
  }
  if (!limit_rule.empty()) {
    prompt += "- Say that the value is " + limit_rule + ".\n";
  }
  if (!terms.empty()) {
    prompt += "- Use these terms: " + terms + ".\n";
  }
  return prompt + "Reply with the " + name +
         " sentence only, without explanations, quotes or formatting.\n\n"
         "Notification: " +
         text;
}

// What to ask after an answer that llm_accepts() has rejected.
inline std::string llm_retry_prompt(const std::string& notification,
                                    const std::string& language,
                                    const std::string& answer,
                                    const std::string& reason) {
  return llm_prompt(notification, language) + "\n\nThis answer is wrong: \"" +
         answer.substr(0, 300) + "\" (" + reason +
         "). Write a correct one, with everything the notification says.";
}

// The body of the request. `parameters` is a JSON object with the parameters
// to add, such as {"temperature":0}, or empty. Returns an empty string if it
// is anything else.
inline std::string llm_request(const std::string& model,
                               const std::string& parameters,
                               const std::string& prompt) {
  JsonDocument request;
  if (!llm_trim(parameters).empty() &&
      (deserializeJson(request, parameters) || !request.is<JsonObject>())) {
    return "";
  }
  request["model"] = model;
  request["stream"] = false;
  request.remove("messages");
  JsonObject message = request["messages"].add<JsonObject>();
  message["role"] = "user";
  message["content"] = prompt;
  std::string body;
  serializeJson(request, body);
  return body;
}

///////////////////////////////////////////////////////////////////////////////
// Answer

// The bare sentence in the text the model has written: without its reasoning,
// line breaks, emphasis and the quotes around it.
inline std::string llm_clean(std::string text) {
  const std::string reasoning_end = "</think>";
  const size_t reasoning = text.rfind(reasoning_end);
  if (reasoning != std::string::npos) {
    text = text.substr(reasoning + reasoning_end.size());
  } else if (text.find("<think>") != std::string::npos) {
    return "";  // Cut off before the answer
  }
  text = llm_plain_spaces(text);
  std::string clean;
  for (const char c : text) {
    if (c == '*' || c == '`') {
      continue;
    }
    const bool blank = static_cast<uint8_t>(c) <= ' ';
    if (!blank) {
      clean += c;
    } else if (!clean.empty() && clean.back() != ' ') {
      clean += ' ';
    }
  }
  clean = llm_trim(clean);
  static const char* const kQuotes[][2] = {
      {"\"", "\""}, {"'", "'"}, {"“", "”"}, {"„", "“"}, {"«", "»"}};
  for (const auto& quotes : kQuotes) {
    const std::string open = quotes[0];
    const std::string close = quotes[1];
    if (clean.size() > open.size() + close.size() &&
        clean.compare(0, open.size(), open) == 0 &&
        clean.compare(clean.size() - close.size(), close.size(), close) == 0) {
      return llm_trim(clean.substr(
          open.size(), clean.size() - open.size() - close.size()));
    }
  }
  return clean;
}

// Take the sentence out of the response of the server. Returns false, with
// the reason in `error`, if there is none.
inline bool llm_parse_response(const std::string& body, std::string& sentence,
                               std::string& error) {
  JsonDocument filter;
  filter["choices"][0]["message"]["content"] = true;
  filter["error"] = true;
  JsonDocument response;
  if (deserializeJson(response, body,
                      DeserializationOption::Filter(filter))) {
    error = "the answer is not valid JSON";
    return false;
  }
  const JsonVariantConst failure = response["error"];
  if (!failure.isNull()) {
    const char* message = failure["message"] | (failure | "");
    error = message[0] != '\0' ? std::string(message).substr(0, 160)
                               : "the server reported an error";
    return false;
  }
  const JsonVariantConst content = response["choices"][0]["message"]["content"];
  std::string text;
  if (content.is<JsonArrayConst>()) {
    // Some servers send the answer in parts.
    for (const JsonVariantConst part : content.as<JsonArrayConst>()) {
      text += part["text"] | "";
    }
  } else {
    text = content | "";
  }
  sentence = llm_clean(text);
  if (sentence.empty()) {
    error = "the answer is empty";
    return false;
  }
  return true;
}

// Whether the voices can read the characters: Latin letters, and punctuation.
// Models trained on many languages sometimes slip into another alphabet.
inline bool llm_is_latin(const std::string& text) {
  for (const char c : text) {
    const uint8_t byte = static_cast<uint8_t>(c);
    // The first byte of a UTF-8 character beyond U+024F, other than the
    // punctuation and symbols from U+2000 on
    if (byte > 0xc9 && byte != 0xe2) {
      return false;
    }
  }
  return true;
}

// Whether a side of the boat named in either text is named in both. `words`
// are the words for it; `vague` those that may also mean something else, as
// "left" in "5 minutes left", and are only good to match one of the former.
inline bool llm_same_side(const std::string& source, const std::string& answer,
                          const char* words, const char* vague) {
  const bool in_source = llm_contains(source, words);
  const bool in_answer = llm_contains(answer, words);
  return (!in_source || in_answer || llm_contains(answer, vague)) &&
         (!in_answer || in_source || llm_contains(source, vague));
}

// Whether no number has got another unit, and no unit is missing. Speakers
// leave out the first of two: "1.8 of 2.5 meters".
inline bool llm_same_units(const std::string& source,
                           const std::string& answer) {
  const std::vector<LlmQuantity> wanted = llm_quantities(source);
  const std::vector<LlmQuantity> given = llm_quantities(answer);
  for (const LlmQuantity& quantity : given) {
    bool known = quantity.unit < 0;
    bool other = false;
    for (const LlmQuantity& candidate : wanted) {
      if (candidate.value == quantity.value && candidate.unit >= 0) {
        known = known || candidate.unit == quantity.unit;
        other = true;
      }
    }
    if (other && !known) {
      return false;
    }
  }
  for (const LlmQuantity& quantity : wanted) {
    bool found = quantity.unit < 0;
    for (const LlmQuantity& candidate : given) {
      found = found || candidate.unit == quantity.unit;
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

// Whether both texts have a number below zero, or neither has.
inline bool llm_same_sign(const std::string& source,
                          const std::string& answer) {
  const auto negative = [](const std::string& text) {
    for (const LlmQuantity& quantity : llm_quantities(text)) {
      if (quantity.negative) {
        return true;
      }
    }
    return llm_contains(text,
                        "minus|meno|menos|moins|negative|sotto zero|"
                        "sotto lo zero|below zero|unter null|bajo cero|"
                        "en dessous de zéro");
  };
  bool has_sign = false;
  for (const LlmQuantity& quantity : llm_quantities(source)) {
    has_sign = has_sign || quantity.negative;
  }
  bool gives_sign = false;
  for (const LlmQuantity& quantity : llm_quantities(answer)) {
    gives_sign = gives_sign || quantity.negative;
  }
  return has_sign ? negative(answer) : !gives_sign;
}

inline bool llm_same_directions(const std::string& source,
                                const std::string& answer) {
  std::set<std::string> wanted, maybe_wanted, given, maybe_given;
  llm_directions(source, wanted, maybe_wanted);
  llm_directions(answer, given, maybe_given);
  for (const std::string& direction : wanted) {
    if (given.count(direction) == 0 && maybe_given.count(direction) == 0) {
      return false;
    }
  }
  for (const std::string& direction : given) {
    if (wanted.count(direction) == 0 && maybe_wanted.count(direction) == 0) {
      return false;
    }
  }
  return true;
}

// The number that a text gives as the depth; empty if there is none. Of
// several, it is the one closest to the word in the same part of the sentence.
inline std::string llm_depth(const std::string& text) {
  const std::vector<LlmQuantity> quantities = llm_quantities(text);
  for (size_t at = 0; at < text.size(); at++) {
    if (at > 0 && llm_is_letter(text[at - 1])) {
      continue;
    }
    const size_t length = llm_phrase_at(
        text, at,
        "depth|deep|profond*|tiefe|tief|wassertiefe|profund*");
    if (length == 0) {
      continue;
    }
    std::string nearest;
    size_t distance = std::string::npos;
    for (const LlmQuantity& quantity : quantities) {
      const size_t from = std::min(at + length, quantity.unit_end);
      const size_t to = std::max(at, quantity.start);
      size_t gap = 0;
      if (to > from) {
        gap = to - from;
        const std::string between = text.substr(from, gap);
        gap += between.find_first_of(",.;:") != std::string::npos ? 1000 : 0;
      }
      if (gap < distance) {
        distance = gap;
        nearest = quantity.value;
      }
    }
    return nearest;
  }
  return "";
}

// Whether the answer does not turn "above" into "below" or the reverse. Only
// if the notification is clear about it.
inline bool llm_same_trend(const std::string& source,
                           const std::string& answer) {
  const char* const up =
      "above|over|exceed*|high|higher|greater|more than|sopra|superior*|oltre|"
      "supera*|superato|alta|alto|alte|alti|elevat*|über|hoch|hohe*|höher*|"
      "überschr*|übersteigt|encima|elevad*|haut|haute|élevé*|supérieur*|"
      "dépass*|au-dessus|dessus|overheat*|surriscald*|überhitz*|"
      "sobrecalent*|sobrecalient*|surchauff*|plus de|más de|più di|mehr als";
  const char* const down =
      "below|under|low|lower|less|sotto|inferior*|bassa|basso|basse|bassi|"
      "scesa|sceso|unter|unterhalb|unterschr*|niedrig*|gering*|debajo|baja|"
      "bajo|bas|inférieur*|faible*|sous|dessous|au-dessous|scaric*|leer|entladen|"
      "descargad*|déchargé*|moins de|menos de|"
      "meno di|weniger als";
  // "Low", but not "below": "insufficient, 2 bar" does not tell that the 2 bar
  // are the limit.
  const char* const lacking =
      "insufficient*|insuffisant*|insuficiente*|unzureichend*";
  const bool source_up = llm_contains(source, up);
  const bool source_low =
      llm_contains(source, down) || llm_contains(source, lacking);
  const bool answer_up = llm_contains(answer, up);
  const bool answer_down = llm_contains(answer, down);
  const bool answer_low = answer_down || llm_contains(answer, lacking);
  // Nor may a reading become the limit: "1.8 m is less than 2.5 m" is not
  // "below 1.8 m".
  const std::set<std::string> limits = llm_limits(source);
  for (const std::string& limit : llm_limits(answer)) {
    if (!limits.empty() && limits.count(limit) == 0) {
      return false;
    }
  }
  // Without the word, a limit becomes a reading: "Freezer at -5 degrees".
  for (const std::string& limit : limits) {
    if (!(limit[0] == '+' ? answer_up : answer_down)) {
      return false;
    }
  }
  // "High temperature" is an alarm, "temperature" is not.
  if ((llm_contains(source, "high") && !answer_up) ||
      (llm_contains(source, "low") && !answer_low)) {
    return false;
  }
  return !(source_up && !source_low && answer_low && !answer_up) &&
         !(source_low && !source_up && answer_up && !answer_low);
}

// What to give to the voice: a translation or, with `original`, a notification
// as received. Nothing is left to be guessed from a letter or a symbol, which
// a voice may read out, misread or skip: "-5 °C" becomes "meno 5 gradi
// Celsius". A decimal point becomes the comma of the language.
inline std::string llm_speakable(std::string text, const std::string& language,
                                 bool original) {
  static const char* const kMinus[] = {"minus", "meno", "minus", "menos",
                                       "moins"};
  static const char* const kOver[] = {"over", "più di", "über", "más de",
                                      "plus de"};
  static const char* const kUnder[] = {"under", "meno di", "unter", "menos de",
                                       "moins de"};
  const size_t column = static_cast<size_t>(llm_language(language));
  if (original) {
    text = llm_expand(text, false);
  }
  std::string spoken;
  size_t done = 0;
  for (const LlmQuantity& quantity : llm_quantities(text)) {
    std::string before = text.substr(done, quantity.sign_start - done);
    const std::string trimmed = llm_trim(before);
    if (!trimmed.empty() && (trimmed.back() == '>' || trimmed.back() == '<')) {
      const bool over = trimmed.back() == '>';
      before = before.substr(0, before.rfind(trimmed.back())) +
               (over ? kOver : kUnder)[column] + " ";
    }
    spoken += before;
    if (quantity.negative) {
      spoken += std::string(kMinus[column]) + " ";
    }
    std::string number =
        text.substr(quantity.start, quantity.end - quantity.start);
    const size_t point = number.find('.');
    if (column != static_cast<size_t>(LlmLanguage::kEnglish) &&
        point != std::string::npos && number.find_first_of(".,") == point &&
        number.find_last_of(".,") == point) {
      number[point] = ',';
    }
    spoken += number;
    const std::string unit = llm_trim(
        text.substr(quantity.end, quantity.unit_end - quantity.end));
    if (quantity.unit >= 0) {
      const LlmUnit& entry = llm_units()[quantity.unit];
      spoken += " ";
      spoken += quantity.value == "1" ? entry.one[column]
                : llm_phrase_at(unit, 0, entry.symbols) == unit.size()
                    ? entry.many[column]
                    : unit.c_str();
    }
    done = quantity.unit_end;
  }
  return spoken + text.substr(done);
}

// Whether the answer of the model can be spoken instead of the notification.
// Otherwise `reason` tells what is wrong with it.
inline bool llm_accepts(const std::string& notification,
                        const std::string& answer, const std::string& language,
                        std::string& reason) {
  const std::string expanded = llm_expand(notification);
  const std::string source = llm_lower(expanded);
  const std::string spoken = llm_lower(answer);
  if (spoken.empty()) {
    reason = "empty";
    return false;
  }
  if (spoken.size() > 3 * source.size() + 120) {
    reason = "too long";
    return false;
  }
  if (!llm_is_latin(spoken)) {
    reason = "not in the Latin alphabet";
    return false;
  }
  if (llm_numbers(source) != llm_numbers(spoken)) {
    reason = "the numbers differ";
    return false;
  }
  if (!llm_same_side(source, spoken,
                     "starboard|dritta|destra|destro|tribordo|"
                     "steuerbord*|estribor|tribord",
                     "right|rechts|derecha|derecho|droite|droit|destri|"
                     "destre") ||
      !llm_same_side(source, spoken,
                     "port|sinistra|sinistro|babordo|backbord*|"
                     "babor|bâbord|babord",
                     "left|links|izquierda|izquierdo|gauche|sinistri|"
                     "sinistre")) {
    reason = "the side of the boat differs";
    return false;
  }
  if (!llm_same_units(expanded, answer)) {
    reason = "the units differ";
    return false;
  }
  if (!llm_same_sign(source, spoken)) {
    reason = "the minus sign differs";
    return false;
  }
  if (!llm_same_directions(source, spoken)) {
    reason = "the direction differs";
    return false;
  }
  const std::string depth = llm_depth(source);
  const std::string spoken_depth = llm_depth(spoken);
  if (!depth.empty() && !spoken_depth.empty() && depth != spoken_depth) {
    reason = "the depth differs";
    return false;
  }
  if (!llm_same_trend(source, spoken)) {
    reason = "above or below differs";
    return false;
  }
  if (llm_contains(spoken, "cpa|tcpa|stbd|mob|batt|sog|cog|xte|dtw|ukc")) {
    reason = "it has an abbreviation";
    return false;
  }
  const size_t column = static_cast<size_t>(llm_language(language));
  for (const LlmTerm& term : llm_glossary()) {
    if (term.required[column] == nullptr ||
        !llm_contains(source, term.source)) {
      continue;
    }
    bool found = false;
    const std::string fragments = term.required[column];
    for (size_t start = 0; start < fragments.size();) {
      size_t end = fragments.find('|', start);
      if (end == std::string::npos) {
        end = fragments.size();
      }
      found = found || spoken.find(fragments.substr(start, end - start)) !=
                           std::string::npos;
      start = end + 1;
    }
    if (!found) {
      reason = std::string("\"") + term.words[0] + "\" is missing";
      return false;
    }
  }
  return true;
}

///////////////////////////////////////////////////////////////////////////////
// Fixed sentences

// Fill in the `{}` of a template, one after the other.
inline std::string llm_fill(std::string text,
                            const std::vector<std::string>& values) {
  size_t at = 0;
  for (const std::string& value : values) {
    at = text.find("{}", at);
    if (at == std::string::npos) {
      break;
    }
    text.replace(at, 2, value);
    at += value.size();
  }
  return text;
}

// Whether `text` is made of the `parts` with something between each two of
// them, which goes to `values`. The last part is the end of the text.
inline bool llm_matches(const std::string& text,
                        const std::vector<std::string>& parts,
                        std::vector<std::string>& values) {
  values.clear();
  if (text.compare(0, parts[0].size(), parts[0]) != 0) {
    return false;
  }
  size_t at = parts[0].size();
  for (size_t i = 1; i < parts.size(); i++) {
    const size_t next = parts[i].empty() ? text.size() : text.find(parts[i], at);
    if (next == std::string::npos || next == at) {
      return false;
    }
    values.push_back(text.substr(at, next - at));
    at = next + parts[i].size();
  }
  return at == text.size();
}

// "ENG STBD HI TEMP 104C" and the like: the engine, too high or too low a
// temperature or pressure and, optionally, the side and the value, in any
// order. An empty string if there is anything else in it.
inline std::string llm_phrase_engine(const std::string& plain, size_t column) {
  std::string text = llm_lower(llm_expand(plain, false));
  std::string value;
  const std::vector<LlmQuantity> quantities = llm_quantities(plain);
  if (quantities.size() > 1) {
    return "";
  }
  if (!quantities.empty()) {
    // At the end, with its unit
    const LlmQuantity& quantity = quantities[0];
    if (quantity.unit < 0 || quantity.unit_end != plain.size()) {
      return "";
    }
    value = plain.substr(quantity.sign_start);
    text = llm_lower(llm_expand(plain.substr(0, quantity.sign_start), false));
  }
  const std::string celsius = "\u00b0C|\u00b0 C|C";
  bool engine = false, oil = false, temperature = false, pressure = false;
  bool high = false, low = false, port = false, starboard = false;
  for (size_t at = 0; at < text.size();) {
    if (text[at] == ' ' || text[at] == ':' || text[at] == ',') {
      at++;
      continue;
    }
    const size_t end = std::min(text.find_first_of(" :,", at), text.size());
    const std::string word = text.substr(at, end - at);
    at = end;
    bool* const seen = word == "engine"        ? &engine
                       : word == "oil"         ? &oil
                       : word == "temperature" ? &temperature
                       : word == "pressure"    ? &pressure
                       : word == "high"        ? &high
                       : word == "low"         ? &low
                       : word == "port"        ? &port
                       : word == "starboard"   ? &starboard
                                               : nullptr;
    if (seen == nullptr || *seen) {
      return "";
    }
    *seen = true;
  }
  if (!engine || temperature == pressure || high == low || (port && starboard) ||
      (temperature && !value.empty() &&
       celsius != llm_units()[quantities[0].unit].symbols)) {
    return "";
  }
  // The measured value: temperature, oil temperature, pressure, oil pressure;
  // each of them high and low
  static const char* const kWords[][4][2] = {
      {{"High temperature", "Low temperature"},
       {"High oil temperature", "Low oil temperature"},
       {"High pressure", "Low pressure"},
       {"High oil pressure", "Low oil pressure"}},
      {{"Alta temperatura", "Bassa temperatura"},
       {"Alta temperatura olio", "Bassa temperatura olio"},
       {"Alta pressione", "Bassa pressione"},
       {"Alta pressione olio", "Bassa pressione olio"}},
      {{"Hohe Temperatur", "Niedrige Temperatur"},
       {"Hohe Öltemperatur", "Niedrige Öltemperatur"},
       {"Hoher Druck", "Niedriger Druck"},
       {"Hoher Öldruck", "Niedriger Öldruck"}},
      {{"Temperatura alta", "Temperatura baja"},
       {"Temperatura de aceite alta", "Temperatura de aceite baja"},
       {"Presión alta", "Presión baja"},
       {"Presión de aceite alta", "Presión de aceite baja"}},
      {{"Température élevée", "Température basse"},
       {"Température d'huile élevée", "Température d'huile basse"},
       {"Pression élevée", "Pression basse"},
       {"Pression d'huile élevée", "Pression d'huile basse"}}};
  // The engine; the one to starboard and the one to port
  static const char* const kEngine[][3] = {
      {" of the engine", " of the starboard engine", " of the port engine"},
      {" motore", " motore di dritta", " motore di sinistra"},
      {" im Motor", " im Steuerbordmotor", " im Backbordmotor"},
      {" del motor", " del motor de estribor", " del motor de babor"},
      {" du moteur", " du moteur tribord", " du moteur bâbord"}};
  return std::string(kWords[column][(pressure ? 2 : 0) + (oil ? 1 : 0)]
                           [low ? 1 : 0]) +
         kEngine[column][starboard ? 1 : port ? 2 : 0] +
         (value.empty() ? ""
          : column == static_cast<size_t>(LlmLanguage::kFrench)
              ? " : " + value
              : ": " + value) +
         ".";
}

// The most dangerous of the notifications with a known form, in proven words:
// at once, and also if the language model cannot be reached. `plain` is what
// llm_plain() returns. An empty string if there is no sentence for it.
inline std::string llm_phrase(std::string plain, const std::string& language) {
  const size_t column = static_cast<size_t>(llm_language(language));
  const std::string probability = llm_take_probability(plain, language);
  const std::string lower = llm_lower(plain);
  const auto say = [&](const std::string& sentence) {
    return llm_speakable(
        sentence + (probability.empty() ? "" : " " + probability), language,
        false);
  };
  // One number and its unit, and nothing else
  const auto is_quantity = [](const std::string& text) {
    const std::vector<LlmQuantity> quantities = llm_quantities(text);
    return quantities.size() == 1 && quantities[0].start == 0 &&
           quantities[0].unit >= 0 && quantities[0].unit_end == text.size();
  };
  std::vector<std::string> values;

  if (llm_matches(plain, {"Shallow water, depth ", ", ", " to the ", ""},
                  values) &&
      is_quantity(values[0]) && is_quantity(values[1])) {
    static const char* const kWords[] = {
        "Shallow water, {} deep, {} to the {}.",
        "Bassi fondali, {} di profondità, verso {} a {}.",
        "Flaches Wasser, {} tief, {} in Richtung {}.",
        "Aguas poco profundas, {} de profundidad, a {} hacia el {}.",
        "Eaux peu profondes, {} de profondeur, à {} vers le {}."};
    std::set<std::string> directions, doubtful;
    llm_directions(values[2], directions, doubtful);
    if (directions.size() != 1) {
      return "";
    }
    std::string direction = llm_compass_words(*directions.begin(), column);
    if (column == static_cast<size_t>(LlmLanguage::kFrench) &&
        (direction[0] == 'e' || direction[0] == 'o')) {
      // "vers l'est"
      std::string words = llm_fill(kWords[column], {values[0], values[1]});
      const std::string article = "le {}";
      words.replace(words.find(article), article.size(), "l'" + direction);
      return say(words);
    }
    return say(column == static_cast<size_t>(LlmLanguage::kItalian)
                   ? llm_fill(kWords[column], {values[0], direction, values[1]})
                   : llm_fill(kWords[column],
                              {values[0], values[1], direction}));
  }

  const std::string engine = llm_phrase_engine(plain, column);
  if (!engine.empty()) {
    return say(engine);
  }

  if (lower == "shoal under the vessel") {
    static const char* const kWords[] = {
        "Shoal under the vessel.", "Secca sotto la barca.",
        "Untiefe unter dem Schiff.", "Bajo fondo debajo del barco.",
        "Haut-fond sous le bateau."};
    return say(kWords[column]);
  }

  const bool land = llm_matches(lower, {"shoal ahead in ", ", land"}, values);
  const bool shoal =
      !land && llm_matches(lower, {"shoal ahead in ", ""}, values);
  if (land || shoal || llm_matches(lower, {"shoal risk ahead in ", ""}, values)) {
    static const char* const kWords[][3] = {
        {"Land ahead in {}.", "Shoal ahead in {}.",
         "Possible shoal ahead in {}."},
        {"Terra a prua tra {}.", "Secca a prua tra {}.",
         "Possibile secca a prua tra {}."},
        {"Land voraus in {}.", "Untiefe voraus in {}.",
         "Mögliche Untiefe voraus in {}."},
        {"Tierra por la proa en {}.", "Bajo fondo por la proa en {}.",
         "Posible bajo fondo por la proa en {}."},
        {"Terre devant dans {}.", "Haut-fond devant dans {}.",
         "Haut-fond possible devant dans {}."}};
    return is_quantity(values[0])
               ? say(llm_fill(kWords[column][land ? 0 : shoal ? 1 : 2], values))
               : "";
  }

  std::string bare = lower;
  while (!bare.empty() && (bare.back() == '.' || bare.back() == ' ')) {
    bare.pop_back();
  }
  if (bare == "next point perpendicular has been passed") {
    static const char* const kWords[] = {
        "The next waypoint has been passed abeam.",
        "Superato il traverso del prossimo punto di rotta.",
        "Der nächste Wegpunkt wurde querab passiert.",
        "Se ha pasado el través del siguiente punto de ruta.",
        "Le travers du prochain point de route est dépassé."};
    return say(kWords[column]);
  }
  if (bare == "bilge pump running" || bare == "bilge pump on") {
    static const char* const kWords[] = {
        "Bilge pump running.", "Pompa di sentina in funzione.",
        "Die Bilgepumpe läuft.", "Bomba de achique en marcha.",
        "Pompe de cale en marche."};
    return say(kWords[column]);
  }
  if (llm_matches(bare, {"house bank below ", ""}, values) ||
      llm_matches(bare, {"house battery below ", ""}, values)) {
    // As received: the case of a unit matters
    const std::string value =
        plain.substr(bare.size() - values[0].size(), values[0].size());
    const bool percent = value.back() == '%';
    const std::string number =
        percent ? llm_trim(value.substr(0, value.size() - 1)) : "";
    if (percent ? number.empty() || number.find_first_not_of(
                                        "0123456789.") != std::string::npos
                : !is_quantity(value) || value.back() != 'V') {
      return "";
    }
    static const char* const kWords[][2] = {
        {"House battery below {}.", "House battery below {}."},
        {"Batteria servizi sotto {}.", "Batteria servizi sotto il {}."},
        {"Bordnetzbatterie unter {}.", "Bordnetzbatterie unter {}."},
        {"Batería de servicio por debajo de {}.",
         "Batería de servicio por debajo del {}."},
        {"Batterie de service en dessous de {}.",
         "Batterie de service en dessous de {}."}};
    std::string words = llm_fill(kWords[column][percent ? 1 : 0], {value});
    const bool vowel = number == "8" || number == "11" ||
                       (number.size() == 2 && number[0] == '8');
    if (percent && vowel &&
        column == static_cast<size_t>(LlmLanguage::kItalian)) {
      words.replace(words.find("il "), 3, "l'");  // "sotto l'80 per cento"
    }
    return say(words);
  }

  if (llm_matches(plain, {"Collision risk: ", ", CPA ", " in ", ""}, values) &&
      is_quantity(values[1]) && is_quantity(values[2])) {
    static const char* const kWords[] = {
        "Collision risk with {}: closest approach {} in {}.",
        "Rischio di collisione con {}: distanza minima di passaggio {} tra {}.",
        "Kollisionsgefahr mit {}: geringster Abstand {} in {}.",
        "Riesgo de colisión con {}: distancia mínima {} en {}.",
        "Risque de collision avec {} : distance minimale {} dans {}."};
    static const char* const kUnnamed[] = {
        "an unnamed vessel", "una nave senza nome", "einem Schiff ohne Namen",
        "un barco sin nombre", "un navire sans nom"};
    static const char* const kNow[] = {
        "less than a minute", "meno di un minuto", "weniger als einer Minute",
        "menos de un minuto", "moins d'une minute"};
    if (values[0] == "an unnamed vessel") {
      values[0] = kUnnamed[column];
    }
    if (values[2] == "0 min") {
      values[2] = kNow[column];
    }
    return say(llm_fill(kWords[column], values));
  }
  return "";
}

///////////////////////////////////////////////////////////////////////////////
// State

// Put the state of a notification in front of what is spoken of it, as in
// "Warning: bilge pump running." A state the sentence starts with already gives
// way to it: it may be another one, or in another language.
inline std::string llm_with_state(Severity severity, std::string sentence,
                                  const std::string& language) {
  if (severity == Severity::kNone || llm_trim(sentence).empty()) {
    return sentence;
  }
  // Alert, warning, alarm, emergency
  static const char* const kStates[][4] = {
      {"Alert", "Warning", "Alarm", "Emergency"},
      {"Avviso", "Attenzione", "Allarme", "Emergenza"},
      {"Hinweis", "Achtung", "Alarm", "Notfall"},
      {"Aviso", "Atención", "Alarma", "Emergencia"},
      {"Avis", "Attention", "Alarme", "Urgence"}};
  static const char* const kOthers[] = {
      "emergency alarm", "caution", "notice", "allarme di emergenza",
      "avvertimento", "avvertenza", "notfallalarm", "warnung", "meldung",
      "vorsicht", "alarma de emergencia", "advertencia", "alerta",
      "alarme d'urgence", "avertissement", "alerte"};
  sentence = llm_trim(sentence);
  const std::string lower = llm_lower(sentence);
  const auto strip = [&](const std::string& state) {
    if (lower.compare(0, state.size(), state) != 0) {
      return false;
    }
    size_t at = lower.find_first_not_of(' ', state.size());
    if (at == std::string::npos || std::strchr(":.!", lower[at]) == nullptr) {
      return false;  // A part of the sentence, as in "Alarm system off"
    }
    at = lower.find_first_not_of(" :.!", at);
    if (at == std::string::npos) {
      return false;  // There is nothing else
    }
    sentence = sentence.substr(at);
    return true;
  };
  bool stripped = false;
  for (const auto& states : kStates) {
    for (const char* state : states) {
      stripped = stripped || strip(llm_lower(state));
    }
  }
  for (const char* state : kOthers) {
    stripped = stripped || strip(state);
  }

  const LlmLanguage spoken = llm_language(language);
  // Not a noun in German, nor an abbreviation or a name in capitals
  if (spoken != LlmLanguage::kGerman && sentence.size() > 1 &&
      sentence[0] >= 'A' && sentence[0] <= 'Z' &&
      (sentence[1] == ' ' || (sentence[1] >= 'a' && sentence[1] <= 'z'))) {
    sentence[0] += 'a' - 'A';
  }
  return std::string(kStates[static_cast<size_t>(spoken)]
                            [static_cast<size_t>(severity) - 1]) +
         (spoken == LlmLanguage::kFrench ? " : " : ": ") + sentence;
}

///////////////////////////////////////////////////////////////////////////////
// Scheduling

// Whether to hold back an alarm that has not been spoken yet, to speak its
// translation when it comes. Never for longer than `max_wait_ms` since the
// alarm was raised, however often it changes meanwhile.
inline bool llm_holds_back(bool available, bool translated, bool spoken,
                           uint32_t raised_at_ms, uint32_t max_wait_ms,
                           uint32_t now_ms) {
  return available && !translated && !spoken &&
         now_ms - raised_at_ms < max_wait_ms;
}

// Whether to send a request with no alarm in it, only to keep a local server
// from unloading the model. After a failed one the next is due as soon as
// requests are allowed again, to notice that the server is back.
inline bool llm_wakes_model(bool enabled, bool failed,
                            uint32_t requested_at_ms, uint32_t interval_ms,
                            uint32_t now_ms) {
  return enabled && (failed || now_ms - requested_at_ms >= interval_ms);
}

///////////////////////////////////////////////////////////////////////////////
// Report

// What the language model had to do with a text that is about to be spoken, as
// published for the web application. Anything but "translated" means that it
// is the original, but for "phrase", a sentence of llm_phrase(), which the
// caller knows about. `done` tells whether the model is done with the
// notification, `accepted` whether its answer could be spoken, and `failed`
// whether the server cannot be reached or reports errors.
inline const char* llm_outcome(bool configured, bool too_long, bool done,
                               bool accepted, bool failed) {
  return !configured ? "off"
         : done      ? (accepted ? "translated" : "rejected")
         : too_long  ? "too long"
         : failed    ? "failed"
                     : "late";
}

}  // namespace outlook_guardian

#endif  // OUTLOOK_GUARDIAN_LLM_H_
