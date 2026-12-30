/**
 * @file llm_test.cpp
 * @brief Host unit tests for the translation of the Outlook Guardian alarms
 *        with a language model (examples/outlook_guardian_llm.h).
 *
 * Runs on the `native` env (no Arduino):
 *   pio test -e native -f native/test_outlook_guardian_llm
 */

#include <unity.h>

#include <string>

#include "../../../examples/outlook_guardian_llm.h"

using namespace outlook_guardian;

void setUp(void) {}
void tearDown(void) {}

namespace {

void assert_text(const char* expected, const std::string& actual) {
  TEST_ASSERT_EQUAL_STRING(expected, actual.c_str());
}

bool accepts(const char* notification, const char* answer,
             const char* language) {
  std::string reason;
  return llm_accepts(notification, answer, language, reason);
}

bool has(const std::string& text, const char* part) {
  return text.find(part) != std::string::npos;
}

}  // namespace

// --- Request --------------------------------------------------------------

void test_chat_url(void) {
  const char* const expected = "http://10.0.0.2:11434/v1/chat/completions";
  assert_text(expected, llm_chat_url("http://10.0.0.2:11434"));
  assert_text(expected, llm_chat_url(" http://10.0.0.2:11434/ "));
  assert_text(expected, llm_chat_url("http://10.0.0.2:11434/v1"));
  assert_text(expected, llm_chat_url("http://10.0.0.2:11434/v1/"));
  assert_text(expected, llm_chat_url(expected));
  assert_text("https://openrouter.ai/api/v1/chat/completions",
              llm_chat_url("https://openrouter.ai/api/v1"));
}

void test_chat_url_invalid(void) {
  assert_text("", llm_chat_url(""));
  assert_text("", llm_chat_url("10.0.0.2:11434"));
  assert_text("", llm_chat_url("ftp://host"));
  assert_text("", llm_chat_url("http://"));
  assert_text("", llm_chat_url("http://my host"));
}

void test_expand(void) {
  assert_text("engine starboard high temperature 104 degrees Celsius",
              llm_expand("ENG STBD HI TEMP 104C"));
  assert_text("Alarm. man overboard.", llm_expand("Alarm. mob."));
  assert_text("0.2 nautical miles", llm_expand("0.2nm"));
  assert_text("0.2 nautical miles", llm_expand("0.2 nm"));
  // Words that only look like abbreviations
  assert_text("press Hi, mobile, engage, C", llm_expand("press Hi, mobile, "
                                                        "engage, C"));
  assert_text("température", llm_expand("température"));
  // Greek letters, and the micro sign that looks like one of them
  assert_text("mean = -1.02 m, standard deviation=2 m",
              llm_expand("μ = -1.02 m, σ=2 m"));
  assert_text("mean = 3", llm_expand("\u00b5 = 3"));
  assert_text("5 μm", llm_expand("5 μm"));
}

// The model repeats a symbol it is given, and the answer is then rejected.
void test_greek_symbols(void) {
  const char* const notification =
      "Grounding in 30 s, margin 0.3 m, μ = -1.02 m, σ = 2 m, P = 24%";
  const std::string prompt = llm_prompt(notification, "it-IT");
  TEST_ASSERT_FALSE(has(prompt, "μ"));
  TEST_ASSERT_FALSE(has(prompt, "σ"));
  TEST_ASSERT_TRUE(accepts(
      notification,
      "Rischio di incaglio tra 30 secondi, margine di 0.3 metri, media di "
      "-1.02 metri, deviazione standard di 2 metri, probabilità del 24%.",
      "it-IT"));
}

void test_prompt(void) {
  const std::string prompt = llm_prompt("MOB port side", "it-IT");
  TEST_ASSERT_TRUE(has(prompt, "in Italian"));
  TEST_ASSERT_TRUE(has(prompt, "\"man overboard\" is \"uomo a mare\""));
  TEST_ASSERT_TRUE(has(prompt, "\"port\" is \"sinistra\""));
  TEST_ASSERT_FALSE(has(prompt, "starboard"));
  TEST_ASSERT_TRUE(has(prompt, "Notification: man overboard port side"));
  const std::string plain = llm_prompt("Low oil pressure", "de-DE");
  TEST_ASSERT_FALSE(has(plain, "terms"));
  TEST_ASSERT_FALSE(has(plain, "numbers ("));
  TEST_ASSERT_TRUE(has(llm_prompt("Depth 1.8 m, limit 2.5 m", "de-DE"),
                       "numbers (1.8, 2.5)"));
}

void test_request(void) {
  JsonDocument request;
  TEST_ASSERT_FALSE(deserializeJson(
      request, llm_request("m", "{\"temperature\":0,\"stream\":true}",
                           "say \"hi\"\n")));
  assert_text("m", request["model"].as<std::string>());
  TEST_ASSERT_EQUAL(0, request["temperature"].as<int>());
  TEST_ASSERT_FALSE(request["stream"].as<bool>());
  assert_text("say \"hi\"\n",
              request["messages"][0]["content"].as<std::string>());
  TEST_ASSERT_FALSE(llm_request("m", " ", "p").empty());
  assert_text("", llm_request("m", "{temperature", "p"));
  assert_text("", llm_request("m", "[1]", "p"));
}

// --- Answer ---------------------------------------------------------------

void test_parse_response(void) {
  std::string sentence;
  std::string error;
  TEST_ASSERT_TRUE(llm_parse_response(
      R"({"id":"x","choices":[{"message":{"role":"assistant",)"
      R"("content":"\"Bassa pressione dell'olio.\"\n"}}]})",
      sentence, error));
  assert_text("Bassa pressione dell'olio.", sentence);
  TEST_ASSERT_TRUE(llm_parse_response(
      R"({"choices":[{"message":{"content":[{"type":"text","text":"A"},)"
      R"({"type":"text","text":" b."}]}}]})",
      sentence, error));
  assert_text("A b.", sentence);
}

void test_parse_failures(void) {
  std::string sentence;
  std::string error;
  TEST_ASSERT_FALSE(llm_parse_response("<html>", sentence, error));
  TEST_ASSERT_FALSE(llm_parse_response("{}", sentence, error));
  assert_text("the answer is empty", error);
  TEST_ASSERT_FALSE(llm_parse_response(
      R"({"error":{"message":"model 'x' not found"}})", sentence, error));
  assert_text("model 'x' not found", error);
  TEST_ASSERT_FALSE(
      llm_parse_response(R"({"error":"no such model"})", sentence, error));
  assert_text("no such model", error);
  TEST_ASSERT_FALSE(llm_parse_response(
      R"({"choices":[{"message":{"content":null}}]})", sentence, error));
}

void test_clean(void) {
  assert_text("Feuer.", llm_clean("<think>Fire is\nFeuer</think>\n\nFeuer."));
  assert_text("", llm_clean("<think>\nThe user asks"));
  assert_text("Feuer im Schiff.", llm_clean("**Feuer**\n im  Schiff."));
  assert_text("Au feu", llm_clean("« Au feu »"));
  assert_text("L'ancora ara", llm_clean("L'ancora ara"));
}

// --- Checks ---------------------------------------------------------------

void test_numbers(void) {
  TEST_ASSERT_TRUE(llm_numbers("1,013.25 hPa") == llm_numbers("1.013,25 hPa"));
  TEST_ASSERT_TRUE(llm_numbers("2.5 m") == llm_numbers("2,50 metri."));
  TEST_ASSERT_TRUE(llm_numbers("12.0V") == llm_numbers("12 volt"));
  TEST_ASSERT_FALSE(llm_numbers("3.2") == llm_numbers("32"));
  TEST_ASSERT_FALSE(llm_numbers("100") == llm_numbers("10"));
}

// Mistakes made by translategemma:4b while this was written
void test_rejects_wrong_answers(void) {
  TEST_ASSERT_FALSE(accepts("Depth below keel 1.8 m is less than 2.5 m",
                            "La profondità sotto la chiglia è inferiore a 2,5 "
                            "metri.",
                            "it-IT"));
  TEST_ASSERT_FALSE(accepts("ENG STBD HI TEMP 104C",
                            "Motore di sinistra, temperatura elevata, 104 "
                            "gradi Celsius.",
                            "it-IT"));
  TEST_ASSERT_FALSE(accepts("Man overboard", "Allarme: Persone a bordo.",
                            "it-IT"));
  TEST_ASSERT_FALSE(accepts("Allarme. propulsion port coolant temperature.",
                            "Kühlwasser-Temperatur auf Steuerbordseite beträgt "
                            "15 Grad Celsius.",
                            "de-DE"));
  TEST_ASSERT_FALSE(accepts("Pressione olio bassa",
                            "Pressione olio al livello di 1.", "it-IT"));
}

void test_accepts_good_answers(void) {
  TEST_ASSERT_TRUE(accepts("Low oil pressure",
                           "Pressione dell'olio troppo bassa.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("ENG STBD HI TEMP 104C",
                           "Temperatura alta del motore di dritta, 104 gradi.",
                           "it-IT"));
  TEST_ASSERT_TRUE(accepts("Alarm. mob.", "Uomo a mare!", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Alarm. propulsion port oil pressure.",
                           "Alarme : pression d'huile du moteur bâbord.",
                           "fr-FR"));
  TEST_ASSERT_TRUE(accepts("Pressione olio motore sinistro",
                           "Port engine oil pressure.", "en-US"));
  TEST_ASSERT_TRUE(accepts("Alarm. propulsion port oil pressure.",
                           "Alarm: Öldruck im Backbordmotor.", "de-DE"));
  TEST_ASSERT_TRUE(accepts("Temperature 40°C – high",
                           "Température élevée – 40 °C, à l’arrière.",
                           "fr-FR"));
  TEST_ASSERT_TRUE(accepts("5 minutes left", "Restano 5 minuti.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Fire in the engine room",
                           "Feuer im Maschinenraum.", "de-DE"));
}

void test_rejects_ramblings(void) {
  TEST_ASSERT_FALSE(accepts("Low oil", "", "it-IT"));
  TEST_ASSERT_FALSE(
      accepts("Pressione olio bassa", "Pressione olio bassa通知", "it-IT"));
  TEST_ASSERT_FALSE(accepts("Low oil", "Мало масла", "it-IT"));
  TEST_ASSERT_FALSE(
      accepts("Low oil", std::string(300, 'a').c_str(), "it-IT"));
}

// --- Scheduling -----------------------------------------------------------

void test_holds_back(void) {
  TEST_ASSERT_TRUE(llm_holds_back(true, false, false, 1000, 5000, 5999));
  TEST_ASSERT_FALSE(llm_holds_back(true, false, false, 1000, 5000, 6000));
  TEST_ASSERT_FALSE(llm_holds_back(true, false, false, 1000, 0, 1000));
  TEST_ASSERT_FALSE(llm_holds_back(false, false, false, 1000, 5000, 1000));
  TEST_ASSERT_FALSE(llm_holds_back(true, true, false, 1000, 5000, 1000));
  TEST_ASSERT_FALSE(llm_holds_back(true, false, true, 1000, 5000, 1000));
  // Across the wrap of millis()
  TEST_ASSERT_TRUE(llm_holds_back(true, false, false, 0xffffff00u, 5000, 100));
}

void test_outcome(void) {
  TEST_ASSERT_EQUAL_STRING("off",
                           llm_outcome(false, false, false, false, false));
  TEST_ASSERT_EQUAL_STRING("translated",
                           llm_outcome(true, false, true, true, false));
  // The answer is there, whatever has become of the server since
  TEST_ASSERT_EQUAL_STRING("translated",
                           llm_outcome(true, false, true, true, true));
  TEST_ASSERT_EQUAL_STRING("rejected",
                           llm_outcome(true, false, true, false, false));
  TEST_ASSERT_EQUAL_STRING("too long",
                           llm_outcome(true, true, false, false, false));
  TEST_ASSERT_EQUAL_STRING("failed",
                           llm_outcome(true, false, false, false, true));
  TEST_ASSERT_EQUAL_STRING("late",
                           llm_outcome(true, false, false, false, false));
}

int main(int argc, char** argv) {
  UNITY_BEGIN();
  RUN_TEST(test_chat_url);
  RUN_TEST(test_chat_url_invalid);
  RUN_TEST(test_expand);
  RUN_TEST(test_greek_symbols);
  RUN_TEST(test_prompt);
  RUN_TEST(test_request);
  RUN_TEST(test_parse_response);
  RUN_TEST(test_parse_failures);
  RUN_TEST(test_clean);
  RUN_TEST(test_numbers);
  RUN_TEST(test_rejects_wrong_answers);
  RUN_TEST(test_accepts_good_answers);
  RUN_TEST(test_rejects_ramblings);
  RUN_TEST(test_holds_back);
  RUN_TEST(test_outcome);
  return UNITY_END();
}
