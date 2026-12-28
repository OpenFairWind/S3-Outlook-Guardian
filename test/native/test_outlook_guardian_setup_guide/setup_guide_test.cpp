/**
 * @file setup_guide_test.cpp
 * @brief Host unit tests for the voice-guided setup of the Outlook Guardian
 *        firmware (examples/outlook_guardian_setup_guide.h).
 *
 * Runs on the `native` env (no Arduino):
 *   pio test -e native -f native/test_outlook_guardian_setup_guide
 */

#include <unity.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../../../examples/outlook_guardian_setup_guide.h"

using namespace outlook_guardian;

void setUp(void) {}
void tearDown(void) {}

namespace {

// Runs a guide against a simulated clock, 100 ms at a time as the firmware
// does, and records what it speaks.
struct Simulation {
  SetupGuide guide;
  SetupFacts facts;
  uint32_t now = 1000;
  std::vector<SetupPrompt> spoken;

  void run(uint32_t ms) {
    for (uint32_t elapsed = 0; elapsed < ms; elapsed += 100) {
      now += 100;
      SetupPrompt prompt;
      if (guide.update(facts, now, prompt)) {
        spoken.push_back(prompt);
      }
    }
  }
  void expect(size_t count, SetupStep step, SetupProblem problem) {
    TEST_ASSERT_EQUAL_UINT(count, spoken.size());
    TEST_ASSERT_EQUAL_INT(static_cast<int>(step),
                          static_cast<int>(spoken.back().step));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(problem),
                          static_cast<int>(spoken.back().problem));
  }
};

std::string joined(const std::vector<std::string>& sentences) {
  std::string all;
  for (const std::string& sentence : sentences) {
    all += sentence + "\n";
  }
  return all;
}

bool contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

const SetupStep kAllSteps[] = {
    SetupStep::kJoinDevice,    SetupStep::kEnterWifi,
    SetupStep::kRestart,       SetupStep::kJoiningWifi,
    SetupStep::kWaitAccessPoint, SetupStep::kFindServer,
    SetupStep::kApproveAccess, SetupStep::kDone};
const SetupProblem kAllProblems[] = {
    SetupProblem::kNone,           SetupProblem::kWifiPassword,
    SetupProblem::kWifiNotFound,   SetupProblem::kWifiFailed,
    SetupProblem::kServerNotFound, SetupProblem::kServerUnreachable};

}  // namespace

void test_wifi_problem_reasons(void) {
  const auto check = [](SetupProblem expected, uint32_t failures,
                        uint8_t reason) {
    TEST_ASSERT_EQUAL_INT(static_cast<int>(expected),
                          static_cast<int>(wifi_problem(failures, reason)));
  };
  check(SetupProblem::kNone, 0, 15);
  check(SetupProblem::kNone, 2, 15);
  check(SetupProblem::kWifiPassword, 3, 15);
  check(SetupProblem::kWifiPassword, 3, 202);
  check(SetupProblem::kWifiNotFound, 3, 201);
  check(SetupProblem::kWifiFailed, 3, 211);
  TEST_ASSERT_TRUE(is_wifi_failure(15));
  TEST_ASSERT_TRUE(is_wifi_failure(201));
  TEST_ASSERT_FALSE(is_wifi_failure(8));
  TEST_ASSERT_FALSE(is_wifi_failure(36));
}

// A new device, all the way to the end, with the restart in the middle.
void test_complete_setup(void) {
  Simulation first;
  first.facts.access_point_active = true;
  first.run(3000);
  first.expect(1, SetupStep::kJoinDevice, SetupProblem::kNone);
  TEST_ASSERT_TRUE(first.spoken[0].introduction);
  first.facts.access_point_joined = true;
  first.run(3000);
  first.expect(2, SetupStep::kEnterWifi, SetupProblem::kNone);
  TEST_ASSERT_FALSE(first.spoken[1].introduction);
  first.facts.wifi_configured = true;
  first.facts.settings_changed = true;
  first.run(3000);
  first.expect(3, SetupStep::kRestart, SetupProblem::kNone);

  Simulation second;
  second.facts.wifi_configured = true;
  second.facts.access_point_active = true;
  second.run(3000);
  second.expect(1, SetupStep::kJoiningWifi, SetupProblem::kNone);
  TEST_ASSERT_FALSE(second.spoken[0].introduction);
  second.facts.wifi_connected = true;
  second.run(3000);
  second.expect(2, SetupStep::kFindServer, SetupProblem::kNone);
  second.facts.server_found = true;
  second.facts.access_pending = true;
  second.run(3000);
  second.expect(3, SetupStep::kApproveAccess, SetupProblem::kNone);
  TEST_ASSERT_FALSE(second.guide.finished());
  second.facts.access_pending = false;
  second.facts.server_connected = true;
  second.run(3000);
  second.expect(4, SetupStep::kDone, SetupProblem::kNone);
  TEST_ASSERT_TRUE(second.guide.finished());
  second.run(600000);
  TEST_ASSERT_EQUAL_UINT(4, second.spoken.size());
}

// The access point is off: it is opened after a while, and the user is not
// told twice that the password is wrong.
void test_wrong_password(void) {
  Simulation sim;
  sim.facts.wifi_configured = true;
  sim.run(3000);
  sim.expect(1, SetupStep::kJoiningWifi, SetupProblem::kNone);
  sim.facts.wifi_problem = SetupProblem::kWifiPassword;
  sim.run(3000);
  sim.expect(2, SetupStep::kWaitAccessPoint, SetupProblem::kWifiPassword);
  sim.facts.access_point_active = true;
  sim.run(3000);
  sim.expect(3, SetupStep::kJoinDevice, SetupProblem::kNone);
  sim.facts.access_point_joined = true;
  sim.run(3000);
  sim.expect(4, SetupStep::kEnterWifi, SetupProblem::kNone);
  sim.facts.settings_changed = true;
  sim.run(3000);
  sim.expect(5, SetupStep::kRestart, SetupProblem::kNone);
}

// With the access point always on there is no waiting for it.
void test_wrong_password_with_access_point(void) {
  Simulation sim;
  sim.facts.wifi_configured = true;
  sim.facts.access_point_active = true;
  sim.facts.wifi_problem = SetupProblem::kWifiPassword;
  sim.run(3000);
  sim.expect(1, SetupStep::kJoinDevice, SetupProblem::kWifiPassword);
  TEST_ASSERT_FALSE(sim.spoken[0].introduction);
}

void test_server_problems(void) {
  Simulation sim;
  sim.facts.wifi_connected = true;
  sim.run(SetupGuide::kServerTimeoutMs - 1000);
  sim.expect(1, SetupStep::kFindServer, SetupProblem::kNone);
  sim.run(5000);
  sim.expect(2, SetupStep::kFindServer, SetupProblem::kServerNotFound);
  sim.facts.server_found = true;
  sim.run(3000);
  sim.expect(3, SetupStep::kFindServer, SetupProblem::kServerUnreachable);
}

// A device that is set up already has nothing to say.
void test_silent_when_set_up(void) {
  Simulation sim;
  sim.facts.wifi_configured = true;
  sim.facts.wifi_connected = true;
  sim.facts.server_connected = true;
  sim.run(10000);
  TEST_ASSERT_EQUAL_UINT(0, sim.spoken.size());
  TEST_ASSERT_TRUE(sim.guide.finished());
}

void test_short_steps_are_not_spoken(void) {
  Simulation sim;
  sim.facts.wifi_configured = true;
  sim.run(1000);
  sim.facts.wifi_connected = true;
  sim.run(3000);
  sim.expect(1, SetupStep::kFindServer, SetupProblem::kNone);
}

void test_phone_leaving_for_a_moment(void) {
  Simulation sim;
  sim.facts.access_point_active = true;
  sim.facts.access_point_joined = true;
  sim.run(3000);
  sim.expect(1, SetupStep::kEnterWifi, SetupProblem::kNone);
  sim.facts.access_point_joined = false;
  sim.run(10000);
  sim.facts.access_point_joined = true;
  sim.run(5000);
  TEST_ASSERT_EQUAL_UINT(1, sim.spoken.size());
  sim.facts.access_point_joined = false;
  sim.run(SetupGuide::kSettleBackMs + 1000);
  sim.expect(2, SetupStep::kJoinDevice, SetupProblem::kNone);
  TEST_ASSERT_FALSE(sim.spoken[1].introduction);
}

// Approved, but the connection takes a while.
void test_slow_connection_after_approval(void) {
  Simulation sim;
  sim.facts.wifi_connected = true;
  sim.facts.server_found = true;
  sim.facts.access_pending = true;
  sim.run(3000);
  sim.expect(1, SetupStep::kApproveAccess, SetupProblem::kNone);
  sim.facts.access_pending = false;
  sim.run(10000);
  TEST_ASSERT_EQUAL_UINT(1, sim.spoken.size());
  sim.facts.server_connected = true;
  sim.run(3000);
  sim.expect(2, SetupStep::kDone, SetupProblem::kNone);
}

void test_repeats_and_then_rests(void) {
  Simulation sim;
  sim.now = UINT32_MAX - 90000;  // Across the wrap of millis()
  sim.facts.access_point_active = true;
  sim.run(3000);
  TEST_ASSERT_EQUAL_UINT(1, sim.spoken.size());
  sim.run(SetupGuide::kRepeatMs - 3000);
  TEST_ASSERT_EQUAL_UINT(1, sim.spoken.size());
  sim.run(4000);
  TEST_ASSERT_EQUAL_UINT(2, sim.spoken.size());
  TEST_ASSERT_FALSE(sim.spoken[1].introduction);
  sim.run(SetupGuide::kRepeatMs * 20);
  TEST_ASSERT_EQUAL_UINT(1 + SetupGuide::kMaxRepeats, sim.spoken.size());
  // The button still works, and starts the repeats over.
  sim.guide.repeat();
  sim.run(100);
  TEST_ASSERT_EQUAL_UINT(2 + SetupGuide::kMaxRepeats, sim.spoken.size());
  sim.run(SetupGuide::kRepeatMs + 1000);
  TEST_ASSERT_EQUAL_UINT(3 + SetupGuide::kMaxRepeats, sim.spoken.size());
}

// A repeated step says again what the problem is.
void test_repeat_includes_problem(void) {
  Simulation sim;
  sim.facts.wifi_configured = true;
  sim.facts.wifi_problem = SetupProblem::kWifiNotFound;
  sim.run(3000);
  sim.facts.access_point_active = true;
  sim.run(3000);
  sim.expect(2, SetupStep::kJoinDevice, SetupProblem::kNone);
  sim.guide.repeat();
  sim.run(100);
  sim.expect(3, SetupStep::kJoinDevice, SetupProblem::kWifiNotFound);
}

void test_pause_starts_after_speaking(void) {
  Simulation sim;
  sim.facts.access_point_active = true;
  sim.run(3000);
  for (int i = 0; i < 400; i++) {  // Speaks for 40 seconds
    sim.run(100);
    sim.guide.speaking(sim.now);
  }
  sim.run(SetupGuide::kRepeatMs - 1000);
  TEST_ASSERT_EQUAL_UINT(1, sim.spoken.size());
  sim.run(2000);
  TEST_ASSERT_EQUAL_UINT(2, sim.spoken.size());
}

void test_language_choice(void) {
  TEST_ASSERT_EQUAL_STRING("en", setup_texts_for("en-US").language);
  TEST_ASSERT_EQUAL_STRING("en", setup_texts_for("en-GB").language);
  TEST_ASSERT_EQUAL_STRING("it", setup_texts_for("it-IT").language);
  // English is the default.
  TEST_ASSERT_EQUAL_STRING("en", setup_texts_for("pt-PT").language);
  TEST_ASSERT_EQUAL_STRING("en", setup_texts_for("").language);
}

void test_names_and_password(void) {
  const SetupTexts& texts = setup_texts_for("en-US");
  SetupPrompt prompt;
  prompt.step = SetupStep::kJoinDevice;
  SetupNames names{"outlook-guardian", "outlook-guardian",
                   SetupNames::Password::kDefault};
  std::string all = joined(setup_sentences(prompt, texts, names));
  TEST_ASSERT_TRUE(contains(all, "named: outlook, hyphen, guardian."));
  TEST_ASSERT_TRUE(contains(all, "this is fine"));
  names.password = SetupNames::Password::kOwn;
  all = joined(setup_sentences(prompt, texts, names));
  TEST_ASSERT_FALSE(contains(all, "this is fine"));
  // A name may contain what has a meaning in the texts.
  names.access_point = "a|b{ap}{host}";
  const std::vector<std::string> sentences =
      setup_sentences(prompt, texts, names);
  TEST_ASSERT_EQUAL_UINT(5, sentences.size());
}

// Every prompt has something to say in every language, with nothing left to
// fill in and no markup.
void test_all_sentences(void) {
  const SetupNames names{"boat", "boat", SetupNames::Password::kDefault};
  for (const SetupTexts& texts : setup_texts()) {
    for (const SetupStep step : kAllSteps) {
      for (const SetupProblem problem : kAllProblems) {
        SetupPrompt prompt;
        prompt.step = step;
        prompt.problem = problem;
        prompt.introduction = true;
        const auto sentences = setup_sentences(prompt, texts, names);
        const auto english =
            setup_sentences(prompt, setup_texts().front(), names);
        TEST_ASSERT_TRUE(sentences.size() >= 1);
        TEST_ASSERT_TRUE(english.size() >= 1);
        for (const std::string& sentence : sentences) {
          TEST_ASSERT_TRUE_MESSAGE(sentence.size() > 5, sentence.c_str());
          // An alarm waits for one sentence at most: keep them short.
          TEST_ASSERT_TRUE_MESSAGE(sentence.size() <= 170, sentence.c_str());
          TEST_ASSERT_TRUE_MESSAGE(
              sentence.find_first_of("{}|<>") == std::string::npos,
              sentence.c_str());
          const char last = sentence.back();
          TEST_ASSERT_TRUE_MESSAGE(last == '.', sentence.c_str());
        }
      }
    }
    TEST_ASSERT_TRUE(std::string(texts.stopped).size() > 5);
  }
  TEST_ASSERT_EQUAL_UINT(5, setup_texts().size());
}

int main(int argc, char** argv) {
  UNITY_BEGIN();
  RUN_TEST(test_wifi_problem_reasons);
  RUN_TEST(test_complete_setup);
  RUN_TEST(test_wrong_password);
  RUN_TEST(test_wrong_password_with_access_point);
  RUN_TEST(test_server_problems);
  RUN_TEST(test_silent_when_set_up);
  RUN_TEST(test_short_steps_are_not_spoken);
  RUN_TEST(test_phone_leaving_for_a_moment);
  RUN_TEST(test_slow_connection_after_approval);
  RUN_TEST(test_repeats_and_then_rests);
  RUN_TEST(test_repeat_includes_problem);
  RUN_TEST(test_pause_starts_after_speaking);
  RUN_TEST(test_language_choice);
  RUN_TEST(test_names_and_password);
  RUN_TEST(test_all_sentences);
  return UNITY_END();
}
