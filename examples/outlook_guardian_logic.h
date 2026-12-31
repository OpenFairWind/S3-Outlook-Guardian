#ifndef OUTLOOK_GUARDIAN_LOGIC_H_
#define OUTLOOK_GUARDIAN_LOGIC_H_

// Pure functions of the Outlook Guardian firmware (outlook_guardian.cpp).
//
// Nothing here depends on Arduino, ESP-IDF or SensESP, so the header is unit
// tested on the host: pio test -e native -f native/test_outlook_guardian

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace outlook_guardian {

// Severity of an alarm, in increasing order: comparisons are meaningful.
enum class Severity { kNone, kAlert, kWarn, kAlarm, kEmergency };

///////////////////////////////////////////////////////////////////////////////
// Signal K

// The severity of a Signal K notification `state`. kNone for "normal",
// "nominal", an empty string (null value) or anything unknown: all of these
// clear the alarm.
inline Severity signalk_state_severity(const std::string& state) {
  if (state == "alert") {
    return Severity::kAlert;
  }
  if (state == "warn" || state == "warning") {
    return Severity::kWarn;
  }
  if (state == "alarm") {
    return Severity::kAlarm;
  }
  if (state == "emergency") {
    return Severity::kEmergency;
  }
  return Severity::kNone;
}

// The color of the LED for a severity, as 0xRRGGBB. Each has its own: once an
// alarm is acknowledged, the LED no longer blinks and only the color is left.
inline uint32_t severity_color(Severity severity) {
  switch (severity) {
    case Severity::kAlert:
      return 0x0000ff;  // Blue
    case Severity::kWarn:
      return 0xffa000;  // Yellow
    case Severity::kAlarm:
      return 0xff0000;  // Red
    case Severity::kEmergency:
      return 0xff00ff;  // Magenta
    default:
      return 0x000000;
  }
}

// Whether to speak a notification that asks for no sound, if the user wants to
// hear those as well. Not one that has been silenced: `silenced` if the server
// says so, `had_sound` if it asked for sound before, and so somebody has taken
// that away, on this device or on another one.
inline bool speaks_without_sound(bool enabled, bool silenced, bool had_sound) {
  return enabled && !silenced && !had_sound;
}

// How long the connection to the server may be down before that is announced:
// a server that restarts, or a WiFi network that drops out for a moment, is no
// news. Much longer after a start, when the server may be starting as well.
constexpr uint32_t kLinkLossDelayMs = 10000;
constexpr uint32_t kLinkLossStartDelayMs = 120000;

// Whether to announce that the server is not connected. `connected_before`
// tells whether it has been since the start, and `expected` whether the device
// has ever been set up to use one. If alarms were raised on it, they are lost
// from sight, and that is announced at once.
inline bool link_loss_due(bool connected_before, bool expected,
                          bool alarms_lost, uint32_t disconnected_ms) {
  if (!connected_before) {
    return expected && disconnected_ms >= kLinkLossStartDelayMs;
  }
  return alarms_lost || disconnected_ms >= kLinkLossDelayMs;
}

// Whether a press of a button is an answer to this alarm. Not if the device
// has yet to speak it: whoever pressed the button does not know of it. One that
// is not to be spoken, or cannot be, is only seen on the LED and the display.
inline bool button_answers(bool heard, bool audible, bool audio_works) {
  return heard || !audible || !audio_works;
}

// How long after an alarm has cleared it can still be spoken, and is listed.
// Later than that it would be taken for a new one.
constexpr uint32_t kClearedAlarmMs = 30000;

// Whether to still speak an alarm that has just cleared: one that was so brief
// that it cleared while it waited for its translation or its turn. Not if
// somebody has answered it, or if it was not to sound.
inline bool speaks_after_clearing(bool spoken, bool pending, bool audible) {
  return !spoken && pending && audible;
}

inline bool cleared_alarm_expired(uint32_t cleared_at_ms, uint32_t now_ms) {
  return now_ms - cleared_at_ms > kClearedAlarmMs;
}

// What to do about a mute that has taken the sound from a notification on the
// server, and so has to give it back.
enum class SavedMuteAction { kWait, kRestore, kForget };

// How long after connecting a notification that has not come is taken as
// cleared, how long the server has to answer, and how often to try: the source
// may have withdrawn the sound itself meanwhile, and has the last word.
constexpr uint32_t kSavedMuteAbsentMs = 60000;
constexpr uint32_t kSavedMuteRetryMs = 5000;
constexpr int kSavedMuteAttempts = 3;

// `raised` tells whether the notification is there, `snoozed` whether its mute
// time still runs, which it does not after a restart, and `settled` whether it
// has its sound back or was acknowledged. Not to be called while the server is
// not connected.
inline SavedMuteAction saved_mute_action(bool raised, bool snoozed,
                                         bool settled, int attempts,
                                         uint32_t since_attempt_ms,
                                         uint32_t connected_ms) {
  if (!raised) {
    return connected_ms >= kSavedMuteAbsentMs ? SavedMuteAction::kForget
                                              : SavedMuteAction::kWait;
  }
  if (snoozed) {
    return SavedMuteAction::kWait;
  }
  if (settled) {
    return SavedMuteAction::kForget;
  }
  if (attempts > 0 && since_attempt_ms < kSavedMuteRetryMs) {
    return SavedMuteAction::kWait;
  }
  return attempts < kSavedMuteAttempts ? SavedMuteAction::kRestore
                                       : SavedMuteAction::kForget;
}

// The path of a notification in words, to announce one that has no message:
// "notifications.propulsion.port.oilPressure" is "propulsion port oil
// pressure".
inline std::string notification_words(const std::string& path) {
  const std::string prefix = "notifications.";
  std::string words;
  for (size_t i = path.rfind(prefix, 0) == 0 ? prefix.size() : 0;
       i < path.size(); i++) {
    const char c = path[i];
    if (c == '.' || c == '-' || c == '_') {
      words += ' ';
    } else if (c >= 'A' && c <= 'Z') {
      // A new word, unless it continues an abbreviation such as "GNSS".
      const char last = i > 0 ? path[i - 1] : '.';
      if (last >= 'a' && last <= 'z') {
        words += ' ';
        const bool abbreviation =
            i + 1 < path.size() && path[i + 1] >= 'A' && path[i + 1] <= 'Z';
        words += abbreviation ? c : static_cast<char>(c - 'A' + 'a');
      } else {
        words += c;
      }
    } else {
      words += c;
    }
  }
  return words;
}

// The identifier of a device on Signal K, unique without any configuration:
// "og" and the last three bytes of the MAC address of its WiFi interface.
inline std::string device_id(const uint8_t mac[6]) {
  char id[9];
  snprintf(id, sizeof(id), "og%02x%02x%02x", mac[3], mac[4], mac[5]);
  return id;
}

// Whether the text matches the pattern, in which `*` stands for any run of
// characters, including none. Linear-time greedy matching with a single
// backtracking point, which is exact for patterns with `*` only.
inline bool glob_match(const char* pattern, const char* text) {
  const char* star = nullptr;
  const char* retry = nullptr;
  while (*text != '\0') {
    if (*pattern == '*') {
      star = pattern++;
      retry = text;
    } else if (*pattern == *text) {
      pattern++;
      text++;
    } else if (star != nullptr) {
      pattern = star + 1;
      text = ++retry;
    } else {
      return false;
    }
  }
  while (*pattern == '*') {
    pattern++;
  }
  return *pattern == '\0';
}

// How long a muted alarm keeps quiet, in seconds
constexpr uint32_t kDefaultMuteTime = 300;
constexpr uint32_t kMaxMuteTime = 24 * 3600;

struct MuteLimit {
  // A Signal K path, which may contain `*` wildcards
  std::string pattern;
  uint32_t seconds;
};

// Parse a list such as "notifications.mob = 60, navigation.* = 600", separated
// by commas, semicolons or line breaks. "notifications." is added to the paths
// that lack it. Returns false, and leaves `limits` alone, if any entry is not
// valid: a limit must not be dropped unnoticed.
inline bool parse_mute_limits(const std::string& text,
                              std::vector<MuteLimit>* limits) {
  const auto trim = [](const std::string& part) {
    const size_t first = part.find_first_not_of(" \t\r");
    return first == std::string::npos
               ? std::string()
               : part.substr(first, part.find_last_not_of(" \t\r") - first + 1);
  };
  const std::string prefix = "notifications.";
  std::vector<MuteLimit> parsed;
  for (size_t start = 0; start <= text.size();) {
    const size_t end = std::min(text.find_first_of(",;\n", start), text.size());
    const std::string entry = trim(text.substr(start, end - start));
    start = end + 1;
    if (entry.empty()) {
      continue;
    }
    const size_t equals = entry.find('=');
    if (equals == std::string::npos) {
      return false;
    }
    std::string pattern = trim(entry.substr(0, equals));
    const std::string number = trim(entry.substr(equals + 1));
    if (pattern.empty() ||
        pattern.find_first_of(" \t") != std::string::npos || number.empty() ||
        number.size() > 5 ||
        number.find_first_not_of("0123456789") != std::string::npos) {
      return false;
    }
    uint32_t seconds = 0;
    for (const char digit : number) {
      seconds = seconds * 10 + (digit - '0');
    }
    if (seconds < 1 || seconds > kMaxMuteTime) {
      return false;
    }
    if (pattern.rfind(prefix, 0) != 0) {
      pattern = prefix + pattern;
    }
    parsed.push_back({pattern, seconds});
  }
  *limits = std::move(parsed);
  return true;
}

// The limit of the first entry that matches the path, or else the default.
inline uint32_t mute_time(const std::vector<MuteLimit>& limits,
                          const std::string& path, uint32_t default_seconds) {
  for (const MuteLimit& limit : limits) {
    if (glob_match(limit.pattern.c_str(), path.c_str())) {
      return limit.seconds;
    }
  }
  return default_seconds;
}

///////////////////////////////////////////////////////////////////////////////
// NMEA 2000 alerts (PGN 126983 Alert, PGN 126985 Alert Text)

// Alert Type field
constexpr uint8_t kN2kAlertTypeEmergency = 1;
constexpr uint8_t kN2kAlertTypeAlarm = 2;
constexpr uint8_t kN2kAlertTypeWarning = 5;
constexpr uint8_t kN2kAlertTypeCaution = 8;
// Alert Category field
constexpr uint8_t kN2kAlertCategoryNavigational = 0;
constexpr uint8_t kN2kAlertCategoryTechnical = 1;
// Alert State field of PGN 126983
constexpr uint8_t kN2kAlertStateDisabled = 0;
constexpr uint8_t kN2kAlertStateNormal = 1;
constexpr uint8_t kN2kAlertStateActive = 2;
constexpr uint8_t kN2kAlertStateSilenced = 3;
constexpr uint8_t kN2kAlertStateAcknowledged = 4;
constexpr uint8_t kN2kAlertStateAwaitingAcknowledge = 5;

inline Severity n2k_alert_severity(uint8_t type) {
  switch (type) {
    case kN2kAlertTypeEmergency:
      return Severity::kEmergency;
    case kN2kAlertTypeAlarm:
      return Severity::kAlarm;
    case kN2kAlertTypeWarning:
      return Severity::kWarn;
    default:
      return Severity::kAlert;
  }
}

// Whether an alert in this state is raised. Disabled and Normal clear it.
inline bool n2k_alert_state_raised(uint8_t state) {
  return state != kN2kAlertStateDisabled && state != kN2kAlertStateNormal;
}

// The key that identifies an alert across its PGN 126983 and 126985
// messages. The alert type and category are deliberately left out: they are
// attributes of the alert, not part of its identity, and an alert escalated
// from warning to alarm must stay the same alarm rather than leave a stale
// copy of itself behind.
inline std::string n2k_alert_key(uint8_t system, uint8_t subsystem,
                                 uint16_t id, uint64_t source_name,
                                 uint8_t instance, uint8_t source_index,
                                 uint8_t occurrence) {
  char key[64];
  snprintf(key, sizeof(key), "n2k:%u/%u/%u/%016llx/%u/%u/%u", system,
           subsystem, id, static_cast<unsigned long long>(source_name),
           instance, source_index, occurrence);
  return key;
}

///////////////////////////////////////////////////////////////////////////////
// Display

// Convert UTF-8 to code page 437, the character set of the display font.
// Control characters become spaces. Latin-1 letters the font lacks lose
// their accent, and any other non-ASCII character becomes '?'.
inline std::string utf8_to_cp437(const std::string& text) {
  // Latin-1 code points from U+00A0 on, in pairs with their replacement.
  static const uint8_t kLatin1[][2] = {
      {0xa1, 0xad}, {0xb0, 0xf8}, {0xbf, 0xa8}, {0xc0, 'A'},  {0xc1, 'A'},
      {0xc2, 'A'},  {0xc4, 0x8e}, {0xc7, 0x80}, {0xc8, 'E'},  {0xc9, 0x90},
      {0xca, 'E'},  {0xcb, 'E'},  {0xcc, 'I'},  {0xcd, 'I'},  {0xce, 'I'},
      {0xcf, 'I'},  {0xd1, 0xa5}, {0xd2, 'O'},  {0xd3, 'O'},  {0xd4, 'O'},
      {0xd6, 0x99}, {0xd9, 'U'},  {0xda, 'U'},  {0xdb, 'U'},  {0xdc, 0x9a},
      {0xdf, 0xe1}, {0xe0, 0x85}, {0xe1, 0xa0}, {0xe2, 0x83}, {0xe4, 0x84},
      {0xe7, 0x87}, {0xe8, 0x8a}, {0xe9, 0x82}, {0xea, 0x88}, {0xeb, 0x89},
      {0xec, 0x8d}, {0xed, 0xa1}, {0xee, 0x8c}, {0xef, 0x8b}, {0xf1, 0xa4},
      {0xf2, 0x95}, {0xf3, 0xa2}, {0xf4, 0x93}, {0xf6, 0x94}, {0xf9, 0x97},
      {0xfa, 0xa3}, {0xfb, 0x96}, {0xfc, 0x81},
  };
  std::string converted;
  converted.reserve(text.size());
  for (size_t i = 0; i < text.size(); i++) {
    const uint8_t byte = static_cast<uint8_t>(text[i]);
    if (byte < 0x80) {
      converted += static_cast<char>(byte < ' ' || byte == 0x7f ? ' ' : byte);
      continue;
    }
    if ((byte & 0xc0) == 0x80) {
      continue;  // Continuation byte of a character already handled
    }
    char replacement = '?';
    if ((byte == 0xc2 || byte == 0xc3) && i + 1 < text.size()) {
      const uint8_t code = static_cast<uint8_t>(
          ((byte & 0x03) << 6) | (static_cast<uint8_t>(text[i + 1]) & 0x3f));
      for (const auto& pair : kLatin1) {
        if (pair[0] == code) {
          replacement = static_cast<char>(pair[1]);
        }
      }
    }
    converted += replacement;
  }
  return converted;
}

// Split the text into at most `max_lines` lines of at most `columns`
// characters, breaking at spaces. A word longer than a line is cut.
inline std::vector<std::string> wrap_lines(const std::string& text,
                                           size_t columns, size_t max_lines) {
  std::vector<std::string> lines;
  if (columns == 0) {
    return lines;
  }
  size_t start = 0;
  while (lines.size() < max_lines && start < text.size()) {
    while (start < text.size() && text[start] == ' ') {
      start++;
    }
    if (start >= text.size()) {
      break;
    }
    size_t end = start + columns;
    if (end >= text.size()) {
      end = text.size();
    } else if (text[end] != ' ') {
      // Break at the last space, unless the word fills the whole line.
      const size_t space = text.rfind(' ', end);
      if (space != std::string::npos && space > start) {
        end = space;
      }
    }
    lines.push_back(text.substr(start, end - start));
    start = end;
  }
  return lines;
}

///////////////////////////////////////////////////////////////////////////////
// Scheduling of the spoken announcements

// What the scheduler needs to know about an alarm that is due to be spoken.
struct SpeechCandidate {
  Severity severity;
  bool spoken;           // Spoken at least once since it was raised/changed
  uint32_t spoken_at_ms;  // When it was last spoken, if `spoken`
};

// Whether `a` is to be spoken before `b`: the more severe first; among
// equals, one never spoken first, then the one that has waited the longest.
// The ages are computed with unsigned arithmetic and so survive the 49.7-day
// wrap of millis().
inline bool speaks_before(const SpeechCandidate& a, const SpeechCandidate& b,
                          uint32_t now_ms) {
  if (a.severity != b.severity) {
    return a.severity > b.severity;
  }
  if (a.spoken != b.spoken) {
    return !a.spoken;
  }
  if (!a.spoken) {
    return false;  // Both new: keep the first
  }
  return now_ms - a.spoken_at_ms > now_ms - b.spoken_at_ms;
}

// Whether an alarm is due to be spoken: it never was, or it was more than
// the repeat interval ago. A zero interval speaks each alarm once.
inline bool speech_due(bool spoken, uint32_t spoken_at_ms,
                       uint32_t repeat_interval_ms, uint32_t now_ms) {
  return !spoken ||
         (repeat_interval_ms > 0 && now_ms - spoken_at_ms > repeat_interval_ms);
}

// How soon to try again to speak an alarm that was lost to a failure of the
// audio output, even if the alarms are spoken only once.
constexpr uint32_t kFailedSpeechRetryMs = 10000;

// The repeat interval of an alarm that has been spoken. `heard` is false if
// the speech has failed.
inline uint32_t speech_interval(bool heard, uint32_t repeat_interval_ms) {
  if (heard) {
    return repeat_interval_ms;
  }
  return repeat_interval_ms == 0
             ? kFailedSpeechRetryMs
             : std::min(repeat_interval_ms, kFailedSpeechRetryMs);
}

// How often to speak the self-test while the audio output fails, to notice
// that it works again.
constexpr uint32_t kFailedSelfTestIntervalMs = 60000;

// Whether to speak the self-test: at the set interval, 0 for never, or sooner
// while the audio output fails.
inline bool self_test_due(bool failing, uint32_t interval_ms,
                          uint32_t since_ms) {
  return failing ? since_ms >= kFailedSelfTestIntervalMs
                 : interval_ms > 0 && since_ms >= interval_ms;
}

// Whether to go on with the next piece of an alarm that is spoken in several,
// rather than drop the rest. `due` is false once the alarm has been answered,
// has changed or is no longer to sound; `next` is the severity of the alarm
// that would be spoken instead, kNone if there is none.
inline bool continues_alarm(bool due, Severity current, Severity next) {
  return due && next <= current;
}

// Join the items with commas into pages of at most `max_bytes` bytes, in order.
// An item that is longer than that gets a page of its own. There is always at
// least one page, which is empty if there are no items.
inline std::vector<std::string> join_pages(
    const std::vector<std::string>& items, size_t max_bytes) {
  std::vector<std::string> pages(1);
  for (const std::string& item : items) {
    if (!pages.back().empty() &&
        pages.back().size() + 1 + item.size() > max_bytes) {
      pages.emplace_back();
    }
    if (!pages.back().empty()) {
      pages.back() += ',';
    }
    pages.back() += item;
  }
  return pages;
}

// Split a text into the pieces it is spoken in, of at most `max_bytes` bytes
// each, so that an alarm raised in the middle waits for one piece at most.
// Breaks after the last sentence that fits, else at the last space, else
// between two UTF-8 characters. White space and control characters are
// collapsed into single spaces.
inline std::vector<std::string> split_speech(const std::string& text,
                                             size_t max_bytes) {
  std::string clean;
  for (const char c : text) {
    const uint8_t byte = static_cast<uint8_t>(c);
    if (byte > ' ' && byte != 0x7f) {
      clean += c;
    } else if (!clean.empty() && clean.back() != ' ') {
      clean += ' ';
    }
  }
  if (!clean.empty() && clean.back() == ' ') {
    clean.pop_back();
  }
  std::vector<std::string> pieces;
  if (max_bytes < 4) {
    return pieces;  // Not even room for one character
  }
  size_t start = 0;
  while (clean.size() - start > max_bytes) {
    size_t sentence_end = 0;
    size_t word_end = 0;
    for (size_t i = start + 1; i <= start + max_bytes; i++) {
      if (clean[i] == ' ') {
        word_end = i;
        const char last = clean[i - 1];
        if (last == '.' || last == '!' || last == '?' || last == ';') {
          sentence_end = i;
        }
      }
    }
    size_t end = sentence_end > 0 ? sentence_end : word_end;
    if (end == 0) {
      end = start + max_bytes;
      while ((static_cast<uint8_t>(clean[end]) & 0xc0) == 0x80 &&
             end > start + 1) {
        end--;
      }
    }
    pieces.push_back(clean.substr(start, end - start));
    start = clean[end] == ' ' ? end + 1 : end;
  }
  if (start < clean.size()) {
    pieces.push_back(clean.substr(start));
  }
  return pieces;
}

// Upper-case the first character of a sentence, if it is an ASCII letter.
inline std::string capitalize(std::string text) {
  if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') {
    text[0] = static_cast<char>(text[0] - 'a' + 'A');
  }
  return text;
}

}  // namespace outlook_guardian

#endif  // OUTLOOK_GUARDIAN_LOGIC_H_
