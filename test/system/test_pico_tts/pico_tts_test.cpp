/**
 * @file pico_tts_test.cpp
 * @brief Tests for texts longer than the buffers of the PicoTTS engine.
 *
 * The engine takes in the text through a 260-byte buffer. The task of
 * esp-picotts used to wait forever for room in that buffer instead of
 * synthesizing what was in it, until the task watchdog restarted the device.
 *
 * An error of the engine used to go unnoticed, which left the device without
 * a voice. The PICOTTS_FAULT_INJECTION build flag allows causing one.
 *
 * The tests need no amplifier: they count the samples.
 */

#include <Arduino.h>

#include "unity.h"

#if CONFIG_IDF_TARGET_ESP32S3 && defined(PICOTTS_FAULT_INJECTION)

#include <picotts.h>

#include <atomic>
#include <string>

#include "sensesp/system/pico_tts.h"
#include "sensesp_minimal_app_builder.h"

using namespace sensesp;

extern "C" volatile bool picotts_inject_failure;

static const std::string kSentence = "Bilge water is high in the engine room. ";
static const std::string kWords = "water in the engine room and ";

static std::atomic<uint32_t> samples{0};
static std::atomic<bool> idle{false};

static void on_samples(int16_t* data, unsigned count) {
  samples += count;
  // Let the other tasks run, as writing to the amplifier does.
  vTaskDelay(1);
}

static void on_idle() {
  if (samples > 0) {
    idle = true;
  }
}

static std::string repeat(const std::string& text, int times) {
  std::string result;
  for (int i = 0; i < times; i++) {
    result += text;
  }
  return result;
}

// Speak the text and return the number of samples, or 0 if it never ended.
static uint32_t speak(const std::string& text) {
  samples = 0;
  idle = false;
  picotts_add(text.c_str(), text.size() + 1);
  const uint32_t start = millis();
  // The speech takes about as long as it would through an amplifier.
  while (!idle && millis() - start < 60000) {
    delay(10);
  }
  return idle ? samples.load() : 0;
}

// The sentence is spoken `times` times over: nothing is lost on the way.
static void check_repeated(const std::string& text, int times) {
  const uint32_t once = speak(text);
  TEST_ASSERT_GREATER_THAN_UINT32(0, once);
  const uint32_t all = speak(repeat(text, times));
  printf("%u bytes: %u samples, once: %u\n",
         static_cast<unsigned>(text.size() * times),
         static_cast<unsigned>(all), static_cast<unsigned>(once));
  TEST_ASSERT_GREATER_THAN_UINT32(once * times * 7 / 10, all);
}

void test_short_text() { check_repeated(kSentence, 2); }

void test_text_longer_than_the_buffers() { check_repeated(kSentence, 9); }

void test_long_text_without_sentence_ends() { check_repeated(kWords, 10); }

void test_short_text_after_long_ones() { check_repeated(kSentence, 2); }

static std::atomic<bool> failed{false};

void test_error_is_reported() {
  picotts_set_error_notify([]() { failed = true; });
  picotts_inject_failure = true;
  // More than the input queue holds: it must not block here.
  const std::string text = repeat(kSentence, 9);
  picotts_add(text.c_str(), text.size() + 1);
  delay(500);
  TEST_ASSERT_TRUE(failed);
  picotts_shutdown();
  TEST_ASSERT_TRUE(picotts_init(2, on_samples, 0));
  TEST_ASSERT_GREATER_THAN_UINT32(0, speak(kSentence));
  picotts_shutdown();
}

// Gives access to what the application cannot see. The amplifier is not
// started, so nothing is heard.
class TestTTS : public PicoTTS {
 public:
  TestTTS() : TestTTS(std::make_shared<MAX98357A>(5, 4, 6)) {}
  TestTTS(std::shared_ptr<MAX98357A> amplifier) : PicoTTS(amplifier, "en-US") {}

  // Whether the text was spoken, rather than skipped.
  bool speaks(const char* text) {
    got_samples_ = false;
    say(text);
    const uint32_t start = millis();
    while (is_speaking() && millis() - start < 20000) {
      event_loop()->tick();
      delay(1);
    }
    return !is_speaking() && got_samples_;
  }
};

void test_recovers_from_an_error() {
  TestTTS tts;
  TEST_ASSERT_TRUE(tts.begin());
  TEST_ASSERT_TRUE(tts.speaks("One."));
  picotts_inject_failure = true;
  TEST_ASSERT_FALSE(tts.speaks("Two."));
  TEST_ASSERT_TRUE(tts.speaks("Three."));
}

void test_recovers_from_a_text_without_sound() {
  TestTTS tts;
  TEST_ASSERT_TRUE(tts.begin());
  TEST_ASSERT_FALSE(tts.speaks(" "));
  TEST_ASSERT_TRUE(tts.speaks("One."));
}

void test_failures_are_counted() {
  auto amplifier = std::make_shared<MAX98357A>(5, 4, 6);
  TestTTS tts(amplifier);
  TEST_ASSERT_TRUE(tts.begin());
  // Not started: the output takes no samples.
  tts.speaks("One.");
  TEST_ASSERT_EQUAL_UINT32(1, tts.failures());
  TEST_ASSERT_FALSE(tts.is_failing());
  picotts_inject_failure = true;
  tts.speaks("Two.");
  TEST_ASSERT_EQUAL_UINT32(2, tts.failures());
  TEST_ASSERT_TRUE(tts.is_failing());
  TEST_ASSERT_TRUE(amplifier->begin());
  tts.speaks("Three.");
  TEST_ASSERT_EQUAL_UINT32(2, tts.failures());
  TEST_ASSERT_FALSE(tts.is_failing());
}

void setup() {
  delay(2000);
  // PicoTTS runs on the event loop of the application.
  SensESPMinimalAppBuilder builder;
  auto app = builder.get_app();
  UNITY_BEGIN();
  picotts_set_idle_notify(on_idle);
  if (!picotts_init(2, on_samples, 0)) {
    TEST_MESSAGE("PicoTTS did not start");
  }
  RUN_TEST(test_short_text);
  RUN_TEST(test_text_longer_than_the_buffers);
  RUN_TEST(test_long_text_without_sentence_ends);
  RUN_TEST(test_short_text_after_long_ones);
  RUN_TEST(test_error_is_reported);
  RUN_TEST(test_recovers_from_an_error);
  RUN_TEST(test_recovers_from_a_text_without_sound);
  RUN_TEST(test_failures_are_counted);
  UNITY_END();
}

#else

void setup() {
  // The voices are built in on the ESP32-S3 only.
  UNITY_BEGIN();
  UNITY_END();
}

#endif

void loop() {}
