/**
 * @file outlook_guardian_logic_test.cpp
 * @brief Host unit tests for the pure logic of the Outlook Guardian firmware
 *        (examples/outlook_guardian_logic.h).
 *
 * Runs on the `native` env (no Arduino):
 *   pio test -e native -f native/test_outlook_guardian
 */

#include <unity.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../../../examples/outlook_guardian_logic.h"

using namespace outlook_guardian;

void setUp(void) {}
void tearDown(void) {}

// --- Signal K -------------------------------------------------------------

void test_signalk_states(void) {
  TEST_ASSERT_TRUE(signalk_state_severity("alert") == Severity::kAlert);
  TEST_ASSERT_TRUE(signalk_state_severity("warn") == Severity::kWarn);
  TEST_ASSERT_TRUE(signalk_state_severity("warning") == Severity::kWarn);
  TEST_ASSERT_TRUE(signalk_state_severity("alarm") == Severity::kAlarm);
  TEST_ASSERT_TRUE(signalk_state_severity("emergency") ==
                   Severity::kEmergency);
  TEST_ASSERT_TRUE(signalk_state_severity("normal") == Severity::kNone);
  TEST_ASSERT_TRUE(signalk_state_severity("nominal") == Severity::kNone);
  TEST_ASSERT_TRUE(signalk_state_severity("") == Severity::kNone);
  TEST_ASSERT_TRUE(signalk_state_severity("ALARM") == Severity::kNone);
}

void test_each_severity_has_its_color(void) {
  const Severity severities[] = {Severity::kNone, Severity::kAlert,
                                 Severity::kWarn, Severity::kAlarm,
                                 Severity::kEmergency};
  for (const Severity a : severities) {
    for (const Severity b : severities) {
      TEST_ASSERT_EQUAL(a == b, severity_color(a) == severity_color(b));
    }
  }
  TEST_ASSERT_EQUAL_HEX32(0, severity_color(Severity::kNone));
}

void test_severity_is_ordered(void) {
  TEST_ASSERT_TRUE(Severity::kNone < Severity::kAlert);
  TEST_ASSERT_TRUE(Severity::kAlert < Severity::kWarn);
  TEST_ASSERT_TRUE(Severity::kWarn < Severity::kAlarm);
  TEST_ASSERT_TRUE(Severity::kAlarm < Severity::kEmergency);
}

void test_glob_exact(void) {
  TEST_ASSERT_TRUE(glob_match("notifications.mob", "notifications.mob"));
  TEST_ASSERT_FALSE(glob_match("notifications.mob", "notifications.mob.x"));
  TEST_ASSERT_FALSE(glob_match("notifications.mob", "notifications.mo"));
}

void test_glob_wildcards(void) {
  TEST_ASSERT_TRUE(glob_match("notifications.*", "notifications.mob"));
  TEST_ASSERT_TRUE(glob_match("notifications.*", "notifications.a.b.c"));
  TEST_ASSERT_TRUE(glob_match("notifications.*", "notifications."));
  TEST_ASSERT_TRUE(glob_match("notifications.propulsion.*.temperature",
                              "notifications.propulsion.port.temperature"));
  TEST_ASSERT_FALSE(glob_match("notifications.propulsion.*.temperature",
                               "notifications.propulsion.port.oilPressure"));
  TEST_ASSERT_TRUE(glob_match("*", ""));
  TEST_ASSERT_TRUE(glob_match("**", "abc"));
  TEST_ASSERT_FALSE(glob_match("", "abc"));
}

void test_glob_backtracking(void) {
  // The first candidate for the `*` is wrong: the matcher must retry.
  TEST_ASSERT_TRUE(glob_match("a*ab", "aaab"));
  TEST_ASSERT_TRUE(glob_match("*.temp", "a.temp.b.temp"));
  TEST_ASSERT_FALSE(glob_match("*.temp", "a.temp.b"));
}

// --- NMEA 2000 ------------------------------------------------------------

void test_n2k_severity(void) {
  TEST_ASSERT_TRUE(n2k_alert_severity(kN2kAlertTypeEmergency) ==
                   Severity::kEmergency);
  TEST_ASSERT_TRUE(n2k_alert_severity(kN2kAlertTypeAlarm) == Severity::kAlarm);
  TEST_ASSERT_TRUE(n2k_alert_severity(kN2kAlertTypeWarning) ==
                   Severity::kWarn);
  TEST_ASSERT_TRUE(n2k_alert_severity(kN2kAlertTypeCaution) ==
                   Severity::kAlert);
  TEST_ASSERT_TRUE(n2k_alert_severity(15) == Severity::kAlert);
}

void test_n2k_states(void) {
  TEST_ASSERT_FALSE(n2k_alert_state_raised(kN2kAlertStateDisabled));
  TEST_ASSERT_FALSE(n2k_alert_state_raised(kN2kAlertStateNormal));
  TEST_ASSERT_TRUE(n2k_alert_state_raised(kN2kAlertStateActive));
  TEST_ASSERT_TRUE(n2k_alert_state_raised(kN2kAlertStateSilenced));
  TEST_ASSERT_TRUE(n2k_alert_state_raised(kN2kAlertStateAcknowledged));
  TEST_ASSERT_TRUE(n2k_alert_state_raised(kN2kAlertStateAwaitingAcknowledge));
}

void test_n2k_key_identity(void) {
  const std::string key =
      n2k_alert_key(3, 4, 12, 0x1122334455667788ULL, 0, 1, 2);
  TEST_ASSERT_EQUAL_STRING("n2k:3/4/12/1122334455667788/0/1/2", key.c_str());
  // Any field of the identity makes another alert.
  TEST_ASSERT_TRUE(key != n2k_alert_key(3, 4, 13, 0x1122334455667788ULL, 0, 1,
                                        2));
  TEST_ASSERT_TRUE(key != n2k_alert_key(3, 4, 12, 0x1122334455667789ULL, 0, 1,
                                        2));
  TEST_ASSERT_TRUE(key != n2k_alert_key(3, 4, 12, 0x1122334455667788ULL, 0, 1,
                                        3));
}

void test_n2k_key_max_length_fits(void) {
  const std::string key =
      n2k_alert_key(255, 255, 65535, UINT64_MAX, 255, 255, 255);
  TEST_ASSERT_EQUAL_STRING("n2k:255/255/65535/ffffffffffffffff/255/255/255",
                           key.c_str());
}

// --- Display --------------------------------------------------------------

void test_cp437_ascii_and_controls(void) {
  TEST_ASSERT_EQUAL_STRING("Low oil", utf8_to_cp437("Low oil").c_str());
  TEST_ASSERT_EQUAL_STRING("a b c ", utf8_to_cp437("a\tb\nc\x7f").c_str());
}

void test_cp437_accents(void) {
  // é is U+00E9, CP437 0x82; À has no CP437 glyph and loses its accent.
  TEST_ASSERT_EQUAL_STRING("\x82", utf8_to_cp437("\xc3\xa9").c_str());
  TEST_ASSERT_EQUAL_STRING("A", utf8_to_cp437("\xc3\x80").c_str());
  TEST_ASSERT_EQUAL_STRING("\xf8", utf8_to_cp437("\xc2\xb0").c_str());
}

void test_cp437_unknown(void) {
  // A three-byte character (the euro sign) becomes one '?'.
  TEST_ASSERT_EQUAL_STRING("1?", utf8_to_cp437("1\xe2\x82\xac").c_str());
  // A truncated sequence at the end does not read past the string.
  TEST_ASSERT_EQUAL_STRING("x?", utf8_to_cp437("x\xc3").c_str());
}

void test_wrap_breaks_at_spaces(void) {
  const auto lines = wrap_lines("Engine coolant temperature is high", 21, 4);
  TEST_ASSERT_EQUAL(2, lines.size());
  TEST_ASSERT_EQUAL_STRING("Engine coolant", lines[0].c_str());
  TEST_ASSERT_EQUAL_STRING("temperature is high", lines[1].c_str());
}

void test_wrap_cuts_long_words(void) {
  const auto lines = wrap_lines("abcdefghij", 4, 4);
  TEST_ASSERT_EQUAL(3, lines.size());
  TEST_ASSERT_EQUAL_STRING("abcd", lines[0].c_str());
  TEST_ASSERT_EQUAL_STRING("ij", lines[2].c_str());
}

void test_wrap_limits_lines(void) {
  const auto lines = wrap_lines("one two three four five six", 5, 2);
  TEST_ASSERT_EQUAL(2, lines.size());
  TEST_ASSERT_EQUAL_STRING("one", lines[0].c_str());
  TEST_ASSERT_EQUAL_STRING("two", lines[1].c_str());
}

void test_wrap_edge_cases(void) {
  TEST_ASSERT_EQUAL(0, wrap_lines("", 21, 4).size());
  TEST_ASSERT_EQUAL(0, wrap_lines("     ", 21, 4).size());
  TEST_ASSERT_EQUAL(0, wrap_lines("text", 0, 4).size());
  const auto exact = wrap_lines("abcd efgh", 4, 4);
  TEST_ASSERT_EQUAL(2, exact.size());
  TEST_ASSERT_EQUAL_STRING("abcd", exact[0].c_str());
  TEST_ASSERT_EQUAL_STRING("efgh", exact[1].c_str());
}

// --- Speech scheduling ----------------------------------------------------

void test_more_severe_first(void) {
  const SpeechCandidate alarm{Severity::kAlarm, true, 0};
  const SpeechCandidate warn{Severity::kWarn, false, 0};
  TEST_ASSERT_TRUE(speaks_before(alarm, warn, 1000));
  TEST_ASSERT_FALSE(speaks_before(warn, alarm, 1000));
}

void test_new_before_repeated(void) {
  const SpeechCandidate fresh{Severity::kWarn, false, 0};
  const SpeechCandidate repeat{Severity::kWarn, true, 100};
  TEST_ASSERT_TRUE(speaks_before(fresh, repeat, 1000));
  TEST_ASSERT_FALSE(speaks_before(repeat, fresh, 1000));
  TEST_ASSERT_FALSE(speaks_before(fresh, fresh, 1000));
}

void test_longest_waiting_first_across_wrap(void) {
  // `older` was spoken just before millis() wrapped, `newer` just after.
  const SpeechCandidate older{Severity::kAlarm, true, UINT32_MAX - 500};
  const SpeechCandidate newer{Severity::kAlarm, true, 200};
  TEST_ASSERT_TRUE(speaks_before(older, newer, 1000));
  TEST_ASSERT_FALSE(speaks_before(newer, older, 1000));
}

void test_speech_due(void) {
  TEST_ASSERT_TRUE(speech_due(false, 0, 30000, 5));
  TEST_ASSERT_FALSE(speech_due(true, 1000, 30000, 31000));
  TEST_ASSERT_TRUE(speech_due(true, 1000, 30000, 31001));
  // Zero interval: once only.
  TEST_ASSERT_FALSE(speech_due(true, 0, 0, UINT32_MAX));
  // Across the wrap of millis().
  TEST_ASSERT_TRUE(speech_due(true, UINT32_MAX - 10000, 15000, 10000));
  TEST_ASSERT_FALSE(speech_due(true, UINT32_MAX - 10000, 30000, 10000));
}

void test_capitalize(void) {
  TEST_ASSERT_EQUAL_STRING("Alarm", capitalize("alarm").c_str());
  TEST_ASSERT_EQUAL_STRING("Alarm", capitalize("Alarm").c_str());
  TEST_ASSERT_EQUAL_STRING("", capitalize("").c_str());
  TEST_ASSERT_EQUAL_STRING("\xc3\xa9t\xc3\xa9",
                           capitalize("\xc3\xa9t\xc3\xa9").c_str());
}

// --- Messages from Signal K -------------------------------------------------

void test_device_id(void) {
  const uint8_t mac[6] = {0x3c, 0x84, 0x27, 0x0a, 0xb2, 0xc3};
  TEST_ASSERT_EQUAL_STRING("og0ab2c3", device_id(mac).c_str());
}

void test_split_speech_short(void) {
  TEST_ASSERT_EQUAL(0, split_speech("", 20).size());
  TEST_ASSERT_EQUAL(0, split_speech(" \n\t ", 20).size());
  const auto pieces = split_speech("  One.\n Two.  ", 20);
  TEST_ASSERT_EQUAL(1, pieces.size());
  TEST_ASSERT_EQUAL_STRING("One. Two.", pieces[0].c_str());
  TEST_ASSERT_EQUAL(1, split_speech("12345678901234567890", 20).size());
}

void test_split_speech_at_sentences(void) {
  const auto pieces = split_speech("One. Two! Three four five", 12);
  TEST_ASSERT_EQUAL(3, pieces.size());
  TEST_ASSERT_EQUAL_STRING("One. Two!", pieces[0].c_str());
  TEST_ASSERT_EQUAL_STRING("Three four", pieces[1].c_str());
  TEST_ASSERT_EQUAL_STRING("five", pieces[2].c_str());
  // A decimal point does not end a sentence.
  TEST_ASSERT_EQUAL_STRING("Depth is 3.5",
                           split_speech("Depth is 3.5 metres", 14)[0].c_str());
}

void test_split_speech_keeps_characters_whole(void) {
  // Five two-byte characters, cut in pieces of at most five bytes.
  const auto pieces =
      split_speech("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9", 5);
  TEST_ASSERT_EQUAL(3, pieces.size());
  TEST_ASSERT_EQUAL_STRING("\xc3\xa9\xc3\xa9", pieces[0].c_str());
  TEST_ASSERT_EQUAL_STRING("\xc3\xa9", pieces[2].c_str());
}

void test_notification_words(void) {
  TEST_ASSERT_EQUAL_STRING(
      "propulsion port oil pressure",
      notification_words("notifications.propulsion.port.oilPressure").c_str());
  TEST_ASSERT_EQUAL_STRING("mob", notification_words("mob").c_str());
  TEST_ASSERT_EQUAL_STRING(
      "navigation GNSS lost",
      notification_words("notifications.navigation.GNSS.lost").c_str());
  TEST_ASSERT_EQUAL_STRING(
      "tank 1 level", notification_words("notifications.tank-1_level").c_str());
  TEST_ASSERT_EQUAL_STRING("", notification_words("notifications.").c_str());
}

void test_mute_limits(void) {
  std::vector<MuteLimit> limits;
  TEST_ASSERT_TRUE(parse_mute_limits(
      " notifications.mob=60 , navigation.anchor = 30;\n navigation.* = 600,",
      &limits));
  TEST_ASSERT_EQUAL(3, limits.size());
  const auto time = [&limits](const char* path) {
    return mute_time(limits, path, kDefaultMuteTime);
  };
  TEST_ASSERT_EQUAL(60, time("notifications.mob"));
  // The first match counts.
  TEST_ASSERT_EQUAL(30, time("notifications.navigation.anchor"));
  TEST_ASSERT_EQUAL(600, time("notifications.navigation.gnss.lost"));
  TEST_ASSERT_EQUAL(300, time("notifications.bilge"));
  TEST_ASSERT_EQUAL(300, time("n2k:3/4/12/0/0/1/2"));
  TEST_ASSERT_TRUE(parse_mute_limits("* = 86400", &limits));
  TEST_ASSERT_EQUAL(86400, time("notifications.bilge"));
  TEST_ASSERT_TRUE(parse_mute_limits("", &limits));
  TEST_ASSERT_EQUAL(0, limits.size());
}

void test_mute_limits_not_valid(void) {
  std::vector<MuteLimit> limits = {{"notifications.*", 10}};
  for (const char* text :
       {"mob", "mob =", "= 60", "=", "mob = 0", "mob = 86401", "mob = -1",
        "mob = 1.5", "mob = 60 s", "mob = 4294967297", "a b = 60",
        "mob = 60 bilge = 30", "bilge = 30, mob"}) {
    TEST_ASSERT_FALSE_MESSAGE(parse_mute_limits(text, &limits), text);
  }
  TEST_ASSERT_EQUAL(1, limits.size());
}

void test_join_pages(void) {
  auto pages = join_pages({}, 10);
  TEST_ASSERT_EQUAL(1, pages.size());
  TEST_ASSERT_EQUAL_STRING("", pages[0].c_str());
  // Exactly full, then one that is too long, then the rest
  pages = join_pages({"1234", "56789", "a", "0123456789ab", "b"}, 10);
  TEST_ASSERT_EQUAL(4, pages.size());
  TEST_ASSERT_EQUAL_STRING("1234,56789", pages[0].c_str());
  TEST_ASSERT_EQUAL_STRING("a", pages[1].c_str());
  TEST_ASSERT_EQUAL_STRING("0123456789ab", pages[2].c_str());
  TEST_ASSERT_EQUAL_STRING("b", pages[3].c_str());
}

void test_continues_alarm(void) {
  TEST_ASSERT_TRUE(continues_alarm(true, Severity::kAlarm, Severity::kNone));
  TEST_ASSERT_TRUE(continues_alarm(true, Severity::kAlarm, Severity::kWarn));
  // Another one just as severe waits for the end of this one.
  TEST_ASSERT_TRUE(continues_alarm(true, Severity::kAlarm, Severity::kAlarm));
  TEST_ASSERT_FALSE(
      continues_alarm(true, Severity::kAlarm, Severity::kEmergency));
  // Acknowledged, snoozed, changed or silenced meanwhile
  TEST_ASSERT_FALSE(continues_alarm(false, Severity::kAlarm, Severity::kNone));
}

void test_saved_mute(void) {
  using Action = SavedMuteAction;
  // The mute time runs: nothing to do, whatever the server says meanwhile
  TEST_ASSERT_TRUE(Action::kWait ==
                   saved_mute_action(true, true, false, 0, 0, 90000));
  TEST_ASSERT_TRUE(Action::kWait ==
                   saved_mute_action(true, true, true, 0, 0, 90000));
  // After a restart: silent, and no longer snoozed
  TEST_ASSERT_TRUE(Action::kRestore ==
                   saved_mute_action(true, false, false, 0, 0, 100));
  // Wait for the server, then try again, but not forever
  TEST_ASSERT_TRUE(Action::kWait ==
                   saved_mute_action(true, false, false, 1, 4999, 5000));
  TEST_ASSERT_TRUE(Action::kRestore ==
                   saved_mute_action(true, false, false, 1, 5000, 5000));
  TEST_ASSERT_TRUE(Action::kWait ==
                   saved_mute_action(true, false, false, 3, 4999, 20000));
  TEST_ASSERT_TRUE(Action::kForget ==
                   saved_mute_action(true, false, false, 3, 5000, 20000));
  // The sound is back, or somebody has acknowledged the alarm
  TEST_ASSERT_TRUE(Action::kForget ==
                   saved_mute_action(true, false, true, 1, 10, 200));
  // Not received yet, or cleared
  TEST_ASSERT_TRUE(Action::kWait ==
                   saved_mute_action(false, false, false, 0, 0, 59999));
  TEST_ASSERT_TRUE(Action::kForget ==
                   saved_mute_action(false, false, false, 0, 0, 60000));
}

void test_speaks_without_sound(void) {
  TEST_ASSERT_TRUE(speaks_without_sound(true, false, false));
  TEST_ASSERT_FALSE(speaks_without_sound(false, false, false));
  // Silenced by somebody
  TEST_ASSERT_FALSE(speaks_without_sound(true, true, false));
  TEST_ASSERT_FALSE(speaks_without_sound(true, false, true));
}

void test_link_loss(void) {
  // A short interruption is no news, unless alarms are lost from sight
  TEST_ASSERT_FALSE(link_loss_due(true, true, false, kLinkLossDelayMs - 1));
  TEST_ASSERT_TRUE(link_loss_due(true, true, false, kLinkLossDelayMs));
  TEST_ASSERT_TRUE(link_loss_due(true, true, true, 0));
  // After a start the server gets more time
  TEST_ASSERT_FALSE(
      link_loss_due(false, true, false, kLinkLossStartDelayMs - 1));
  TEST_ASSERT_TRUE(link_loss_due(false, true, false, kLinkLossStartDelayMs));
  // A device that has never used a server does not miss it
  TEST_ASSERT_FALSE(
      link_loss_due(false, false, false, 10 * kLinkLossStartDelayMs));
}

void test_button_answers(void) {
  TEST_ASSERT_TRUE(button_answers(true, true, true));
  // Nobody has heard it yet
  TEST_ASSERT_FALSE(button_answers(false, true, true));
  // It will not be heard: the LED and the display have to do
  TEST_ASSERT_TRUE(button_answers(false, false, true));
  TEST_ASSERT_TRUE(button_answers(false, true, false));
}

void test_failed_speech_is_repeated(void) {
  TEST_ASSERT_EQUAL_UINT32(30000, speech_interval(true, 30000));
  TEST_ASSERT_EQUAL_UINT32(0, speech_interval(true, 0));
  TEST_ASSERT_EQUAL_UINT32(kFailedSpeechRetryMs, speech_interval(false, 30000));
  TEST_ASSERT_EQUAL_UINT32(5000, speech_interval(false, 5000));
  // Also if the alarms are spoken only once
  TEST_ASSERT_EQUAL_UINT32(kFailedSpeechRetryMs, speech_interval(false, 0));
}

void test_self_test(void) {
  TEST_ASSERT_FALSE(self_test_due(false, 3600000, 3599999));
  TEST_ASSERT_TRUE(self_test_due(false, 3600000, 3600000));
  TEST_ASSERT_FALSE(self_test_due(false, 0, 0xffffffffu));
  TEST_ASSERT_FALSE(self_test_due(true, 0, kFailedSelfTestIntervalMs - 1));
  TEST_ASSERT_TRUE(self_test_due(true, 0, kFailedSelfTestIntervalMs));
}

void test_speaks_after_clearing(void) {
  TEST_ASSERT_TRUE(speaks_after_clearing(false, true, true));
  TEST_ASSERT_FALSE(speaks_after_clearing(true, true, true));
  // Acknowledged or muted, and without sound
  TEST_ASSERT_FALSE(speaks_after_clearing(false, false, true));
  TEST_ASSERT_FALSE(speaks_after_clearing(false, true, false));

  TEST_ASSERT_FALSE(cleared_alarm_expired(1000, 1000 + kClearedAlarmMs));
  TEST_ASSERT_TRUE(cleared_alarm_expired(1000, 1001 + kClearedAlarmMs));
  // Across the wrap of millis()
  TEST_ASSERT_FALSE(cleared_alarm_expired(0xffffff00u, 100));
}

int main(int argc, char** argv) {
  UNITY_BEGIN();
  RUN_TEST(test_signalk_states);
  RUN_TEST(test_each_severity_has_its_color);
  RUN_TEST(test_severity_is_ordered);
  RUN_TEST(test_glob_exact);
  RUN_TEST(test_glob_wildcards);
  RUN_TEST(test_glob_backtracking);
  RUN_TEST(test_mute_limits);
  RUN_TEST(test_mute_limits_not_valid);
  RUN_TEST(test_n2k_severity);
  RUN_TEST(test_n2k_states);
  RUN_TEST(test_n2k_key_identity);
  RUN_TEST(test_n2k_key_max_length_fits);
  RUN_TEST(test_cp437_ascii_and_controls);
  RUN_TEST(test_cp437_accents);
  RUN_TEST(test_cp437_unknown);
  RUN_TEST(test_wrap_breaks_at_spaces);
  RUN_TEST(test_wrap_cuts_long_words);
  RUN_TEST(test_wrap_limits_lines);
  RUN_TEST(test_wrap_edge_cases);
  RUN_TEST(test_more_severe_first);
  RUN_TEST(test_new_before_repeated);
  RUN_TEST(test_longest_waiting_first_across_wrap);
  RUN_TEST(test_speech_due);
  RUN_TEST(test_capitalize);
  RUN_TEST(test_device_id);
  RUN_TEST(test_notification_words);
  RUN_TEST(test_join_pages);
  RUN_TEST(test_continues_alarm);
  RUN_TEST(test_split_speech_short);
  RUN_TEST(test_split_speech_at_sentences);
  RUN_TEST(test_split_speech_keeps_characters_whole);
  RUN_TEST(test_saved_mute);
  RUN_TEST(test_speaks_without_sound);
  RUN_TEST(test_speaks_after_clearing);
  RUN_TEST(test_link_loss);
  RUN_TEST(test_button_answers);
  RUN_TEST(test_failed_speech_is_repeated);
  RUN_TEST(test_self_test);
  return UNITY_END();
}
