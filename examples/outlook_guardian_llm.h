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

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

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

// What to say of a notification that shows how it was worked out. In
//   shoal ahead: charted 2 m + 1 m tide − draft 1.9 m → μ = 1.1 m, σ = 0.3 m,
//   P = 24 %
// nobody can follow the sum by ear, so only "shoal ahead, probability 24%" is
// spoken. The display and the web application show all of it. Any other text
// is returned unchanged, and so is whatever follows the statistics.
inline std::string llm_plain(const std::string& text) {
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
  if (!probability.empty()) {
    plain += ", probability " + probability;
  }
  return llm_trim(plain + rest);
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

// Expand the abbreviations and symbols common in alarm texts. Small models
// guess them, and guess wrong: "STBD" became the port side.
inline std::string llm_expand(const std::string& text) {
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
      {"C", "degrees Celsius", Abbreviation::kUnit},
      {"V", "volts", Abbreviation::kUnit},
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
    if (!llm_is_letter(text[i])) {
      expanded += text[i++];
      continue;
    }
    size_t end = i;
    while (end < text.size() && llm_is_letter(text[end])) {
      end++;
    }
    const std::string word = text.substr(i, end - i);
    const std::string lower = llm_lower(word);
    const bool attached = i > 0 && llm_is_digit(text[i - 1]);
    const bool after_number =
        attached || (i > 1 && text[i - 1] == ' ' && llm_is_digit(text[i - 2]));
    std::string replacement = word;
    for (const Abbreviation& entry : kAbbreviations) {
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
  static const std::vector<LlmTerm> kGlossary = {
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
  return kGlossary;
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
  for (const LlmTerm& term : llm_glossary()) {
    if (llm_contains(lower, term.source)) {
      const std::string source = term.source;
      terms += std::string(terms.empty() ? "" : ", ") + "\"" +
               source.substr(0, source.find('|')) + "\" is \"" +
               term.words[column] + "\"";
    }
  }
  if (!terms.empty()) {
    prompt += "- Use these terms: " + terms + ".\n";
  }
  return prompt + "Reply with the " + name +
         " sentence only, without explanations, quotes or formatting.\n\n"
         "Notification: " +
         text;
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
// is the original. `done` tells whether the model is done with the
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
