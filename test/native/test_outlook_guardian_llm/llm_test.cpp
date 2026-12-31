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

// --- Plain speech ---------------------------------------------------------

// As received from a real server
const char* const kShoal =
    "shoal under the vessel: charted -0.5 m (±0.25 m) + 1.89 m water level "
    "(signalk-tide) − draft 1.9 m − wave 0 m − margin 0.3 m → μ = −0.81 m, "
    "σ = 0.27 m, P = > 99 %";

void test_plain(void) {
  assert_text("shoal under the vessel, probability over 99%",
              llm_plain(kShoal));
  // What comes before the calculation is kept, colons and all
  assert_text("Warning: shoal in 30 s, 190 m ahead, probability 24%",
              llm_plain("Warning: shoal in 30 s, 190 m ahead: charted 2 m - "
                        "draft 1.9 m → μ = 0.1 m, σ = 2 m, P = 24 %"));
  // And so is what comes after it
  assert_text("shoal ahead, probability under 5%. Turn to port",
              llm_plain("shoal ahead: 4 m − 1 m → μ=3 m, P = <5%. Turn to "
                        "port"));
  assert_text("shoal ahead, seen by sonar",
              llm_plain("shoal ahead: 4 m − 1 m → μ = 3 m, seen by sonar"));
}

void test_plain_leaves_the_others_alone(void) {
  const char* const messages[] = {
      "",
      "Low oil pressure",
      "Depth below keel 1.8 m is less than 2.5 m",
      "Wind shift: 10 kn → 25 kn",
      "Battery: 12.8 V - 11.4 V → check the charger",
      "4 m − 1 m → μ = 3 m",
      "Tank 1 → Tank 2: pump running",
      "Result: 4 m − 1 m → P = high",
      "→",
      "a: 1 + 1 → μ",
      "a: 1 + 1 → μ = ",
  };
  for (const char* message : messages) {
    assert_text(message, llm_plain(message));
  }
}

void test_shoal(void) {
  const std::string plain = llm_plain(kShoal);
  TEST_ASSERT_TRUE(has(llm_prompt(plain, "it-IT"),
                       "\"shoal\" is \"secca\""));
  TEST_ASSERT_TRUE(accepts(plain.c_str(),
                           "Bassofondo sotto la barca, probabilità superiore "
                           "al 99%.",
                           "it-IT"));
  // It does not say what is wrong
  TEST_ASSERT_FALSE(accepts(plain.c_str(),
                            "Presenza di fondale, probabilità superiore al "
                            "99%.",
                            "it-IT"));
}

// The model never sees the probability: it is added to the answer.
void test_probability(void) {
  const std::string plain = llm_plain(kShoal);
  TEST_ASSERT_FALSE(has(llm_prompt(plain, "it-IT"), "99"));
  assert_text("Bassofondo. Probabilità superiore al 99%.",
              llm_complete(plain, "Bassofondo.", "it-IT"));
  assert_text("Untiefe. Wahrscheinlichkeit 24%.",
              llm_complete("shoal, probability 24%", "Untiefe", "de-DE"));
  assert_text("Shoal! Probability under 5%.",
              llm_complete("shoal, probability under 5%", "Shoal!", "en-GB"));
  TEST_ASSERT_TRUE(accepts(
      plain.c_str(),
      llm_complete(plain, "Bassofondo sotto la barca.", "it-IT").c_str(),
      "it-IT"));
  // Nothing to add
  assert_text("", llm_complete(plain, "", "it-IT"));
  assert_text("Olio.", llm_complete("Low oil", "Olio.", "it-IT"));
  assert_text("Bene.", llm_complete("a, probability high", "Bene.", "it-IT"));
}

// Land has no depth, so the mean is minus infinity.
void test_plain_land(void) {
  assert_text("shoal ahead in 27 s, land, probability over 99%",
              llm_plain("shoal ahead in 27 s: land + 1.48 m water level "
                        "(signalk-tide) − draft 1.9 m − wave 0 m − margin 0.3 "
                        "m → μ = −∞ m, σ = 0.27 m, P = > 99 %"));
}

void test_plain_shallow(void) {
  assert_text("Shallow water, depth 7 m, 100 m to the south",
              llm_plain("SHALLOW S 100 m -7 m"));
  assert_text("Shallow water, depth 2.5 m, 0.3 NM to the north-northeast",
              llm_plain("SHALLOW NNE 0.3NM \u22122.5m"));
  assert_text("Shallow water, depth 7 m, 100 m away",
              llm_plain("Shallow 100 m -7 m"));
  for (const char* message :
       {"Shallow water", "SHALLOW ", "SHALLOW S", "SHALLOW S 100 m",
        "SHALLOW S 100 m 7 m", "SHALLOW X 100 m -7 m", "SHALLOW S 100 m - m",
        "SHALLOW S 100 kn -7 m", "SHALLOW S 100 m -7 m now"}) {
    assert_text(message, llm_plain(message));
  }
}

void test_plain_mmsi(void) {
  assert_text("Collision risk: an unnamed vessel, CPA 0.02 NM in 5 min",
              llm_plain("Collision risk: MMSI 244013506, CPA 0.02 NM in 5 "
                        "min"));
  assert_text("MMSI 12", llm_plain("MMSI 12"));
  assert_text("MMSI ", llm_plain("MMSI "));
}

// --- Fixed sentences ------------------------------------------------------

std::string phrase(const char* notification, const char* language) {
  return llm_phrase(llm_plain(notification), language);
}

void test_phrase_shallow(void) {
  const char* const notification = "SHALLOW S 100 m -7 m";
  assert_text("Bassi fondali, 7 metri di profondità, verso sud a 100 metri.",
              phrase(notification, "it-IT"));
  assert_text("Shallow water, 7 meters deep, 100 meters to the south.",
              phrase(notification, "en-US"));
  assert_text("Flaches Wasser, 7 Meter tief, 100 Meter in Richtung Süden.",
              phrase(notification, "de-DE"));
  assert_text("Aguas poco profundas, 7 metros de profundidad, a 100 metros "
              "hacia el sur.",
              phrase(notification, "es-ES"));
  assert_text("Eaux peu profondes, 7 mètres de profondeur, à 100 mètres vers "
              "le sud.",
              phrase(notification, "fr-FR"));
  assert_text("Eaux peu profondes, 2,5 mètres de profondeur, à 1 mille "
              "nautique vers l'ouest-nord-ouest.",
              phrase("SHALLOW WNW 1 NM -2.5 m", "fr-FR"));
}

void test_phrase_shoal(void) {
  assert_text("Secca sotto la barca. Probabilità superiore al 99 per cento.",
              phrase(kShoal, "it-IT"));
  assert_text("Shoal ahead in 90 seconds. Probability 24 percent.",
              llm_phrase("shoal ahead in 90 s, probability 24%", "en-US"));
  assert_text("Possibile secca a prua tra 93 secondi.",
              llm_phrase("shoal risk ahead in 93 s", "it-IT"));
  assert_text("Terra a prua tra 27 secondi.",
              llm_phrase("shoal ahead in 27 s, land", "it-IT"));
}

void test_with_state(void) {
  const std::string pump = "Pompa di sentina in funzione.";
  assert_text("Avviso: pompa di sentina in funzione.",
              llm_with_state(Severity::kAlert, pump, "it-IT"));
  assert_text("Attenzione: pompa di sentina in funzione.",
              llm_with_state(Severity::kWarn, pump, "it-IT"));
  assert_text("Allarme: pompa di sentina in funzione.",
              llm_with_state(Severity::kAlarm, pump, "it-IT"));
  assert_text("Emergenza: pompa di sentina in funzione.",
              llm_with_state(Severity::kEmergency, pump, "it-IT"));
  assert_text("Warning: bilge pump running.",
              llm_with_state(Severity::kWarn, "Bilge pump running.", "en-GB"));
  assert_text("Achtung: Untiefe voraus.",
              llm_with_state(Severity::kWarn, "Untiefe voraus.", "de-DE"));
  assert_text("Atención: bajo fondo.",
              llm_with_state(Severity::kWarn, "Bajo fondo.", "es-ES"));
  assert_text("Urgence : homme à la mer.",
              llm_with_state(Severity::kEmergency, "Homme à la mer.", "fr-FR"));
  assert_text("Allarme: GPS perso.",
              llm_with_state(Severity::kAlarm, "GPS perso.", "it-IT"));

  // Never twice, and never another one
  assert_text("Allarme: secca a prua.",
              llm_with_state(Severity::kAlarm, "Avviso: secca a prua.",
                             "it-IT"));
  assert_text("Attenzione: low oil pressure",
              llm_with_state(Severity::kWarn, "WARNING! Low oil pressure",
                             "it-IT"));
  assert_text("Emergenza: propulsion port.",
              llm_with_state(Severity::kEmergency,
                             "Allarme di emergenza. propulsion port.", "it-IT"));
  assert_text("Warning: alarm system off",
              llm_with_state(Severity::kWarn, "Alarm system off", "en-US"));
  assert_text("Alarm: alarm.",
              llm_with_state(Severity::kAlarm, "Alarm.", "en-US"));
  assert_text("", llm_with_state(Severity::kAlarm, "", "en-US"));
}

void test_phrase_common(void) {
  const char* const passed = "Next Point perpendicular has been passed.";
  assert_text("Superato il traverso del prossimo punto di rotta.",
              phrase(passed, "it-IT"));
  assert_text("The next waypoint has been passed abeam.",
              phrase(passed, "en-US"));
  assert_text("Pompa di sentina in funzione.",
              phrase("Bilge pump running", "it-IT"));
  assert_text("", phrase("Bilge pump running for 20 min", "it-IT"));

  const char* const volts = "House bank below 12.4 V";
  assert_text("Batteria servizi sotto 12,4 volt.", phrase(volts, "it-IT"));
  assert_text("House battery below 12.4 volts.", phrase(volts, "en-GB"));
  assert_text("Bordnetzbatterie unter 12,4 Volt.", phrase(volts, "de-DE"));
  assert_text("Batería de servicio por debajo de 12,4 voltios.",
              phrase(volts, "es-ES"));
  assert_text("Batterie de service en dessous de 12,4 volts.",
              phrase(volts, "fr-FR"));
  const char* const percent = "House battery below 50 %";
  assert_text("Batteria servizi sotto il 50 per cento.",
              phrase(percent, "it-IT"));
  assert_text("House battery below 50 percent.", phrase(percent, "en-US"));
  assert_text("Batería de servicio por debajo del 50 por ciento.",
              phrase(percent, "es-ES"));
  assert_text("Batteria servizi sotto l'80 per cento.",
              phrase("House battery below 80%", "it-IT"));
  assert_text("", phrase("House battery below 12.4", "it-IT"));
  assert_text("", phrase("House battery below 5 A", "it-IT"));
  assert_text("", phrase("House battery below normal", "it-IT"));
}

void test_phrase_collision(void) {
  assert_text("Rischio di collisione con ANKIE: distanza minima di passaggio "
              "0,06 miglia nautiche tra 2 minuti.",
              phrase("Collision risk: ANKIE, CPA 0.06 NM in 2 min", "it-IT"));
  assert_text("Rischio di collisione con una nave senza nome: distanza minima "
              "di passaggio 0,02 miglia nautiche tra meno di un minuto.",
              phrase("Collision risk: MMSI 244009421, CPA 0.02 NM in 0 min",
                     "it-IT"));
}

void test_phrase_engine(void) {
  const char* const notification = "ENG STBD HI TEMP 104C";
  assert_text("Alta temperatura motore di dritta: 104 gradi Celsius.",
              phrase(notification, "it-IT"));
  assert_text("High temperature of the starboard engine: 104 degrees Celsius.",
              phrase(notification, "en-US"));
  assert_text("Hohe Temperatur im Steuerbordmotor: 104 Grad Celsius.",
              phrase(notification, "de-DE"));
  assert_text("Temperatura alta del motor de estribor: 104 grados Celsius.",
              phrase(notification, "es-ES"));
  assert_text("Température élevée du moteur tribord : 104 degrés Celsius.",
              phrase(notification, "fr-FR"));
  assert_text("Bassa pressione olio motore di sinistra.",
              phrase("Low oil pressure port engine", "it-IT"));
  assert_text("Alta temperatura motore: 98,5 gradi Celsius.",
              phrase("Engine high temp: 98.5 °C", "it-IT"));
  for (const char* message :
       {"ENG STBD TEMP 104C", "ENG HI TEMP 104V", "ENG HI TEMP 104",
        "ENG HI LO TEMP", "ENG HI TEMP HI", "ENG 2 HI TEMP 104C",
        "ENG STBD HI TEMP 104C limit 95C", "ENG STBD coolant HI TEMP",
        "HI TEMP 104C", "ENG STBD PORT HI TEMP"}) {
    assert_text("", phrase(message, "it-IT"));
  }
}

// Anything it does not know in full is left to the language model.
void test_phrase_none(void) {
  for (const char* message :
       {"", "Low oil pressure", "shoal ahead", "shoal ahead in a while",
        "shoal ahead in 30 s, turn to port", "Collision risk",
        "Collision risk: X, CPA 1 NM in 2 min, turn", "Shallow water",
        "Collision risk: , CPA 1 NM in 2 min"}) {
    assert_text("", phrase(message, "it-IT"));
  }
}

// --- Voice ----------------------------------------------------------------

void test_speakable(void) {
  assert_text("Congelatore sopra meno 5 gradi Celsius",
              llm_speakable("Congelatore sopra -5 °C", "it-IT", false));
  assert_text("12,4 volt, 1 metro, 30 per cento, 25 gradi",
              llm_speakable("12.4 V, 1 m, 30 %, 25°", "it-IT", false));
  assert_text("starboard engine 104 degrees Celsius, over 2.5 meters",
              llm_speakable("STBD ENG 104C, > 2.5m", "en-US", true));
  // What needs nothing is left alone, as are dashes
  for (const char* text : {"", "Uomo a mare.", "Uscita 10-12", "°", "a ° b",
                           "Motore 2 spento", "1.013,25 ettopascal"}) {
    assert_text(text, llm_speakable(text, "it-IT", true));
  }
}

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
  assert_text("in 30 seconds, 190 meters ahead, 0.02 nautical miles, 5 minutes",
              llm_expand("in 30 s, 190 m ahead, 0.02 NM, 5 min"));
  // Words that only look like abbreviations
  assert_text("press Hi, mobile, engage, C", llm_expand("press Hi, mobile, "
                                                        "engage, C"));
  assert_text("température", llm_expand("température"));
  // Greek letters, and the micro sign that looks like one of them
  assert_text("mean = -1.02 meters, standard deviation=2 meters",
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
  TEST_ASSERT_TRUE(has(llm_prompt("Freezer above -5 °C", "it-IT"),
                       "\"sopra i\" meno 5"));
  TEST_ASSERT_TRUE(has(llm_prompt("Wind from SSW", "it-IT"),
                       "\"south-southwest\" is \"sud-sud-ovest\""));
  const std::string retry =
      llm_retry_prompt("Low oil", "it-IT", "Olio 3", "the numbers differ");
  TEST_ASSERT_TRUE(has(retry, "\"Olio 3\" (the numbers differ)"));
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
  TEST_ASSERT_FALSE(accepts("Shoal in 30 s, 190 m ahead",
                            "Bassofondo a 30 metri, 190 metri avanti.",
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

// More of them, and what a small slip could do
void test_rejects_dangerous_answers(void) {
  const char* const shallow = "Shallow water, depth 7 m, 100 m to the south";
  TEST_ASSERT_TRUE(accepts(shallow, "Bassi fondali, 7 metri di profondità, "
                           "verso sud a 100 metri.", "it-IT"));
  TEST_ASSERT_TRUE(accepts(shallow, "Flaches Wasser, 7 Meter Tiefe, 100 Meter "
                           "südlich.", "de-DE"));
  TEST_ASSERT_FALSE(accepts(shallow, "Bassi fondali, 7 metri di profondità, "
                            "verso nord a 100 metri.", "it-IT"));
  TEST_ASSERT_FALSE(accepts(shallow, "Bassi fondali, 7 metri di profondità, a "
                            "100 metri.", "it-IT"));
  TEST_ASSERT_FALSE(accepts(shallow, "Bassi fondali, 100 metri di profondità, "
                            "verso sud a 7 metri.", "it-IT"));
  TEST_ASSERT_FALSE(accepts("0.3 NM to the north-northeast",
                            "0,3 miglia nautiche a nord-est.", "it-IT"));
  TEST_ASSERT_FALSE(accepts("Freezer above -5 °C", "Gefrierschrank unter minus "
                            "5 Grad Celsius.", "de-DE"));
  TEST_ASSERT_FALSE(accepts("Freezer above -5 °C", "Congelatore sopra i 5 "
                            "gradi Celsius.", "it-IT"));
  TEST_ASSERT_FALSE(accepts("Freezer above -5 °C", "Congelatore a meno 5 gradi "
                            "Celsius.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Freezer above -5 °C", "Congelatore sopra i meno 5 "
                           "gradi Celsius.", "it-IT"));
  const char* const depth = "Depth below keel 1.8 m is less than 2.5 m";
  TEST_ASSERT_FALSE(accepts(depth, "La profondità sotto la chiglia è inferiore "
                            "a 1,8 metri e a 2,5 metri.", "it-IT"));
  TEST_ASSERT_TRUE(accepts(depth, "La profondità sotto la chiglia è di 1,8 "
                           "metri, inferiore a 2,5 metri.", "it-IT"));
  TEST_ASSERT_FALSE(accepts("Wind 38 kn", "Vento 38 metri.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Freezer above -5 °C", "Le congélateur est à plus "
                           "de moins 5 degrés Celsius.", "fr-FR"));
  TEST_ASSERT_TRUE(accepts("0.16 NM", llm_clean("0,16\u202fmilles\u00a0"
                                                "nautiques").c_str(),
                           "fr-FR"));
  TEST_ASSERT_FALSE(accepts("ENG STBD HI TEMP 104C", "Temperatura motore a "
                            "dritta: 104 gradi Celsius.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Low battery", "Batteria scarica.", "it-IT"));
  // "est" is French for "is"
  TEST_ASSERT_TRUE(accepts("Bilge pump running", "La pompe de cale est en "
                           "marche.", "fr-FR"));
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
  TEST_ASSERT_TRUE(accepts("Shoal in 30 s, 190 m ahead",
                           "Bassofondo tra 30 secondi, 190 metri avanti.",
                           "it-IT"));
  TEST_ASSERT_TRUE(accepts("5 minutes left", "Restano 5 minuti.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Fire in the engine room",
                           "Feuer im Maschinenraum.", "de-DE"));
}

// "Insufficient" is "low", but neither "high" nor a limit.
void test_insufficient_is_low(void) {
  TEST_ASSERT_TRUE(accepts("Low oil pressure",
                           "Pressione dell'olio insufficiente.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Low oil pressure",
                           "Pression d'huile insuffisante.", "fr-FR"));
  TEST_ASSERT_TRUE(accepts("Low oil pressure",
                           "Presión de aceite insuficiente.", "es-ES"));
  TEST_ASSERT_TRUE(accepts("Low oil pressure", "Unzureichender Öldruck.",
                           "de-DE"));
  TEST_ASSERT_FALSE(accepts("High oil pressure",
                            "Pressione dell'olio insufficiente.", "it-IT"));
  TEST_ASSERT_FALSE(accepts("Pressione olio insufficiente",
                            "High oil pressure.", "en-US"));
  TEST_ASSERT_FALSE(accepts("Oil pressure below 2 bar",
                            "Pressione dell'olio insufficiente, 2 bar.",
                            "it-IT"));
  TEST_ASSERT_TRUE(accepts("Oil pressure below 2 bar",
                           "Pressione dell'olio insufficiente, sotto i 2 bar.",
                           "it-IT"));
}

// The tests of the Signal K plugin start with "Test: ", which must be heard.
void test_a_test_stays_a_test(void) {
  for (const char* message :
       {"Test: Shallow water, depth 1.8 m, 200 m to the NW",
        "Test: shoal ahead in 90 s", "Test: Shoal under the vessel",
        "Test: ENG STBD HI TEMP 104C", "Test: bilge pump running",
        "Test: House battery below 11.8 V",
        "Test: Collision risk: X, CPA 1 NM in 2 min"}) {
    assert_text("", phrase(message, "it-IT"));
  }
  TEST_ASSERT_FALSE(accepts("Test: Bilge water level high",
                            "Livello dell'acqua in sentina alto.", "it-IT"));
  TEST_ASSERT_TRUE(accepts("Test: Bilge water level high",
                           "Test: livello dell'acqua in sentina alto.",
                           "it-IT"));
  TEST_ASSERT_TRUE(accepts("Test: Bilge water level high",
                           "Prueba: nivel alto de agua en la sentina.",
                           "es-ES"));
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

void test_wakes_model(void) {
  TEST_ASSERT_TRUE(llm_wakes_model(true, false, 1000, 5000, 6000));
  TEST_ASSERT_FALSE(llm_wakes_model(true, false, 1000, 5000, 5999));
  TEST_ASSERT_TRUE(llm_wakes_model(true, true, 1000, 5000, 1001));
  TEST_ASSERT_FALSE(llm_wakes_model(false, false, 1000, 5000, 9000));
  TEST_ASSERT_FALSE(llm_wakes_model(false, true, 1000, 5000, 9000));
  // Across the wrap of millis()
  TEST_ASSERT_FALSE(llm_wakes_model(true, false, 0xffffff00u, 5000, 100));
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
  RUN_TEST(test_plain);
  RUN_TEST(test_plain_leaves_the_others_alone);
  RUN_TEST(test_shoal);
  RUN_TEST(test_plain_land);
  RUN_TEST(test_plain_shallow);
  RUN_TEST(test_plain_mmsi);
  RUN_TEST(test_phrase_shallow);
  RUN_TEST(test_phrase_shoal);
  RUN_TEST(test_with_state);
  RUN_TEST(test_phrase_common);
  RUN_TEST(test_phrase_collision);
  RUN_TEST(test_phrase_engine);
  RUN_TEST(test_phrase_none);
  RUN_TEST(test_speakable);
  RUN_TEST(test_rejects_dangerous_answers);
  RUN_TEST(test_probability);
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
  RUN_TEST(test_insufficient_is_low);
  RUN_TEST(test_a_test_stays_a_test);
  RUN_TEST(test_rejects_ramblings);
  RUN_TEST(test_holds_back);
  RUN_TEST(test_wakes_model);
  RUN_TEST(test_outcome);
  return UNITY_END();
}
