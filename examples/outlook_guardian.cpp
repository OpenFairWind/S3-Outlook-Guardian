#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <N2kMsg.h>
#include <NMEA2000.h>
#include <NMEA2000_esp32.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_mac.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include <Wire.h>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "sensesp/sensors/digital_input.h"
#include "sensesp/signalk/signalk_listener.h"
#include "sensesp/signalk/signalk_output.h"
#include "sensesp/signalk/signalk_put_request.h"
#include "sensesp/signalk/signalk_put_request_listener.h"
#include "sensesp/system/lambda_consumer.h"
#include "sensesp/system/max98357a.h"
#include "sensesp/system/pico_tts.h"
#include "sensesp/system/resettable.h"
#include "sensesp/system/system_status_led.h"
#include "sensesp/transforms/debounce.h"
#include "sensesp/ui/config_item.h"
#include "sensesp/ui/status_page_item.h"
#include "sensesp_app.h"
#include "sensesp_app_builder.h"

// Pure, host-tested logic: glob matching, severity mapping, text layout and
// the speech scheduling rules.
#include "outlook_guardian_logic.h"
// Pure, host-tested logic of the translation with a language model.
#include "outlook_guardian_llm.h"
// Pure, host-tested logic and sentences of the voice-guided setup.
#include "outlook_guardian_setup_guide.h"

using namespace sensesp;
using outlook_guardian::Severity;

// Pin defaults match the ESP32-S3 board configuration in platformio.ini.
#ifndef MAX98357A_LRC_PIN
#define MAX98357A_LRC_PIN 4
#endif
#ifndef MAX98357A_BCLK_PIN
#define MAX98357A_BCLK_PIN 5
#endif
#ifndef MAX98357A_DIN_PIN
#define MAX98357A_DIN_PIN 6
#endif
#ifndef N2K_CAN_TX_PIN
#define N2K_CAN_TX_PIN 17
#endif
#ifndef N2K_CAN_RX_PIN
#define N2K_CAN_RX_PIN 18
#endif
// Push buttons, wired between the pin and ground.
#ifndef ACK_BUTTON_PIN
#define ACK_BUTTON_PIN 15
#endif
#ifndef SNOOZE_BUTTON_PIN
#define SNOOZE_BUTTON_PIN 16
#endif
#ifndef PIN_RGB_LED
#define PIN_RGB_LED 48
#endif
// SSD1306 128x64 OLED display on I2C
#ifndef OLED_SDA_PIN
#define OLED_SDA_PIN 8
#endif
#ifndef OLED_SCL_PIN
#define OLED_SCL_PIN 9
#endif
#ifndef OLED_I2C_ADDRESS
#define OLED_I2C_ADDRESS 0x3C
#endif
// Contrast of the display while no alarm is raised, 1 to 255. Not 0: some
// panels go completely dark there.
#ifndef OLED_DIM_CONTRAST
#define OLED_DIM_CONTRAST 0x20
#endif

// Signal K Outlook Guardian: speaks vessel alarms through a MAX98357A I2S
// amplifier using PicoTTS text-to-speech and shows them on the on-board RGB
// LED.
//
// - Signal K: subscribes to `notifications.*` and speaks the `message` of
//   every raised notification. The paths to subscribe to are set in the web
//   UI; the default is all of them.
// - NMEA 2000: listens to the Alert (PGN 126983) and Alert Text (PGN 126985)
//   messages through a CAN transceiver, composes a sentence out of the alert
//   type, category, description and location, and speaks it. This is a
//   fallback: NMEA 2000 is ignored while the Signal K server is connected.
//   The current board has no CAN transceiver, so this is not supported on it.
//   The alert types and categories to announce are set in the web UI.
// - It announces that the connection to the Signal K server is lost, as an
//   alarm of its own.
// - An alarm is repeated until it clears or is acknowledged or snoozed with
//   the two push buttons. For Signal K notifications the button press is
//   sent to the server as a PUT on the notification's `method`.
// - The LED color follows the most severe alarm: blue for alert/caution,
//   yellow for warning, red for alarm and emergency. It blinks until the
//   alarm is acknowledged or snoozed, and is off when there is no alarm.
//   It flashes red twice a second if the audio output does not work; the
//   alarms are then shown on the LED and the display, but not spoken. A
//   self-test spoken once a day, or with the acknowledge button, lets the crew
//   notice a broken speaker, which the device cannot detect.
// - An optional SSD1306 OLED display shows the IP address, the WiFi mode,
//   the state of the Signal K and NMEA 2000 streams and the latest
//   notification received. The firmware works the same without it.
// - The language, voice, volume, repeat interval, mute times and welcome
//   message are set in the web UI.
// - If a language model is set up in the web UI, the alarms are translated into
//   the language of the voice and reworded to be easier to understand before
//   they are spoken. Any server with an OpenAI-compatible API will do, on
//   board (Ollama, LM Studio, llama.cpp, ...) or on the internet. An alarm
//   never depends on it: the original is spoken if the translation is late,
//   fails, or does not match the original in its numbers, sides and safety
//   terms.
// - It publishes its status on Signal K and speaks the messages it receives
//   there, each with its own language, voice, speed and volume. The companion
//   plugin in signalk-plugin/ offers an API and a web application on top of
//   this. Any number of devices can share a server: each has its own paths,
//   named after its MAC address. An alarm goes before a message.
// - Until it has been set up, a spoken guide leads the user through the setup
//   step by step, from joining the device's own WiFi network to approving it
//   on the Signal K server. An alarm goes before the guide.

///////////////////////////////////////////////////////////////////////////////
// Configuration

// PicoTTS has a single speaker per language, so the voices are pitch
// variations of it.
struct Voice {
  const char* name;
  int pitch;
};
const Voice kVoices[] = {{"Standard", 100}, {"Deep", 80}, {"High", 120}};
constexpr int kMinSpeed = 50;
constexpr int kMaxSpeed = 200;

bool is_voice(const String& name) {
  for (const Voice& voice : kVoices) {
    if (name == voice.name) {
      return true;
    }
  }
  return false;
}
// All the languages PicoTTS supports.
const char* const kLanguages[] = {"en-US", "en-GB", "it-IT",
                                  "de-DE", "es-ES", "fr-FR"};

// The web server changes the settings in its own task while the event loop
// uses them: the mutex guards the strings, which are returned as copies.
class GuardianConfig : public FileSystemSaveable {
 public:
  GuardianConfig(const String& config_path) : FileSystemSaveable(config_path) {
    // Only the languages listed in `custom_picotts_languages` are built in.
    for (const char* language : kLanguages) {
      if (picotts_has_language(language)) {
        languages_.push_back(language);
      }
    }
    // English, or else the first one there is.
    if (!languages_.empty() && !picotts_has_language(language_.c_str())) {
      language_ = languages_.front();
    }
    load();
  }

  bool to_json(JsonObject& root) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    root["language"] = language_;
    root["voice"] = voice_;
    root["speed"] = speed_;
    root["volume"] = volume_;
    root["repeat_interval"] = repeat_interval_s_;
    root["mute_time"] = mute_time_s_;
    root["mute_limits"] = mute_limits_text_;
    root["speak_silent"] = speak_silent_;
    root["self_test"] = self_test_h_;
    root["welcome_enabled"] = welcome_enabled_;
    root["welcome_message"] = welcome_message_;
    root["setup_guide"] = setup_guide_enabled_;
    root["setup_done"] = setup_done_;
    return true;
  }

  bool from_json(const JsonObject& config) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    // Refuse the settings as a whole, so that the web interface shows an error.
    const String limits = config["mute_limits"] | mute_limits_text_;
    if (!outlook_guardian::parse_mute_limits(limits.c_str(), &mute_limits_)) {
      ESP_LOGE(__FILENAME__, "Mute time limits not valid: %s", limits.c_str());
      return false;
    }
    mute_limits_text_ = limits;
    const String language = config["language"] | language_;
    for (const String& available : languages_) {
      if (available == language) {
        language_ = language;
      }
    }
    voice_ = config["voice"] | voice_;
    speed_ = constrain(config["speed"] | speed_, kMinSpeed, kMaxSpeed);
    volume_ = constrain(config["volume"] | volume_, 0, 100);
    repeat_interval_s_ = max(config["repeat_interval"] | repeat_interval_s_, 0);
    if (config["mute_time"].is<int>()) {
      mute_time_s_ = config["mute_time"];
    } else if (config["snooze_time"].is<int>()) {
      // Saved by an earlier version, in minutes
      mute_time_s_ = constrain(config["snooze_time"].as<int>(), 1, 1440) * 60;
    }
    mute_time_s_ = constrain(
        mute_time_s_, 1, static_cast<int>(outlook_guardian::kMaxMuteTime));
    speak_silent_ = config["speak_silent"] | speak_silent_;
    self_test_h_ =
        constrain(config["self_test"] | self_test_h_, 0, kMaxSelfTestHours);
    welcome_enabled_ = config["welcome_enabled"] | welcome_enabled_;
    welcome_message_ = config["welcome_message"] | welcome_message_;
    welcome_message_.trim();
    setup_guide_enabled_ = config["setup_guide"] | setup_guide_enabled_;
    // Not in the web UI
    setup_done_ = config["setup_done"] | setup_done_;
    if (on_change_) {
      on_change_();
    }
    return true;
  }

  String language() const { return locked(language_); }
  const std::vector<String>& languages() const { return languages_; }
  String voice() const { return locked(voice_); }
  int speed() const { return speed_; }
  int volume_percent() const { return volume_; }
  float volume() const { return volume_ / 100.0f; }
  uint32_t repeat_interval_ms() const { return repeat_interval_s_ * 1000UL; }
  // How long the alarm with this key keeps quiet once it is muted
  uint32_t mute_time_s(const String& key) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return outlook_guardian::mute_time(mute_limits_, key.c_str(),
                                       mute_time_s_);
  }
  // Whether to speak the notifications that ask for no sound, too.
  bool speak_silent() const { return speak_silent_; }
  // 0 for no self-test
  uint32_t self_test_interval_ms() const { return self_test_h_ * 3600000UL; }
  bool welcome_enabled() const { return welcome_enabled_; }
  // Empty for the standard announcement in the configured language.
  String welcome_message() const { return locked(welcome_message_); }
  bool setup_guide_enabled() const { return setup_guide_enabled_; }
  // Whether the device has been set up completely, at least once.
  bool setup_done() const { return setup_done_; }
  void set_setup_done() {
    if (!setup_done_) {
      setup_done_ = true;
      save();
    }
  }

  // Wrap the text in the PicoTTS markup that selects the voice and speed.
  static String markup(String text, const String& voice_name, int speed) {
    // Anything that looks like a tag would be taken as markup.
    text.replace('<', ' ');
    text.replace('>', ' ');
    int pitch = 100;
    for (const Voice& voice : kVoices) {
      if (voice_name == voice.name) {
        pitch = voice.pitch;
      }
    }
    if (pitch != 100) {
      text = "<pitch level=\"" + String(pitch) + "\">" + text + "</pitch>";
    }
    if (speed != 100) {
      text = "<speed level=\"" + String(speed) + "\">" + text + "</speed>";
    }
    return text;
  }

  void on_change(std::function<void()> callback) { on_change_ = callback; }

 protected:
  String locked(const String& text) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return text;
  }

  mutable std::recursive_mutex mutex_;
  std::vector<String> languages_;
  String language_ = "en-US";
  String voice_ = kVoices[0].name;
  int speed_ = 100;
  int volume_ = 50;
  int repeat_interval_s_ = 30;
  int mute_time_s_ = outlook_guardian::kDefaultMuteTime;
  String mute_limits_text_;
  std::vector<outlook_guardian::MuteLimit> mute_limits_;
  bool speak_silent_ = false;
  static constexpr int kMaxSelfTestHours = 168;
  int self_test_h_ = 24;
  bool welcome_enabled_ = true;
  String welcome_message_;
  bool setup_guide_enabled_ = true;
  bool setup_done_ = false;
  std::function<void()> on_change_;
};

const String ConfigSchema(const GuardianConfig& obj) {
  const auto select = [](const String& title, const String& options) {
    return String(R"###({"title":")###") + title +
           R"###(","type":"array","format":"select","uniqueItems":true,)###"
           R"###("items":{"type":"string","enum":[)###" +
           options + "]}}";
  };
  String languages;
  for (const String& language : obj.languages()) {
    languages += (languages.length() > 0 ? ",\"" : "\"") + language + "\"";
  }
  String voices;
  for (const Voice& voice : kVoices) {
    voices += String(voices.length() > 0 ? ",\"" : "\"") + voice.name + "\"";
  }
  return String(R"###({"type":"object","properties":{"language":)###") +
         select("Language", languages) + R"###(,"voice":)###" +
         select("Voice", voices) +
         R"###(,"speed":{"title":"Speech speed (%, 50-200)","type":"integer"})###"
         R"###(,"volume":{"title":"Volume (%)","type":"integer"})###"
         R"###(,"repeat_interval":{"title":"Repeat an unacknowledged alarm every (s, 0 = speak once)","type":"integer"})###"
         R"###(,"mute_time":{"title":"Mute an alarm for (s)","type":"integer"})###"
         R"###(,"mute_limits":{"title":"Other mute times by Signal K path (path = seconds, comma separated, * = any)","type":"string"})###"
         R"###(,"speak_silent":{"title":"Speak the notifications sent without sound, too (not those acknowledged or muted)","type":"boolean"})###"
         R"###(,"self_test":{"title":"Speak a short self-test every (hours, 0 = never)","type":"integer"})###"
         R"###(,"welcome_enabled":{"title":"Speak a welcome message at startup","type":"boolean"})###"
         R"###(,"welcome_message":{"title":"Welcome message (empty = the standard announcement)","type":"string"})###"
         R"###(,"setup_guide":{"title":"Speak a step-by-step guide until the device is set up","type":"boolean"}}})###";
}

// Which notifications are announced, by source.
constexpr char kNotificationsPrefix[] = "notifications.";
constexpr size_t kMaxSignalKPaths = 16;

class SourcesConfig : public FileSystemSaveable {
 public:
  SourcesConfig(const String& config_path) : FileSystemSaveable(config_path) {
    load();
  }

  bool to_json(JsonObject& root) override {
    root["sk_paths"] = sk_paths_;
    root["n2k_emergency"] = n2k_emergency_;
    root["n2k_alarm"] = n2k_alarm_;
    root["n2k_warning"] = n2k_warning_;
    root["n2k_caution"] = n2k_caution_;
    root["n2k_navigational"] = n2k_navigational_;
    root["n2k_technical"] = n2k_technical_;
    return true;
  }

  bool from_json(const JsonObject& config) override {
    sk_paths_ = config["sk_paths"] | sk_paths_;
    sk_paths_.trim();
    n2k_emergency_ = config["n2k_emergency"] | n2k_emergency_;
    n2k_alarm_ = config["n2k_alarm"] | n2k_alarm_;
    n2k_warning_ = config["n2k_warning"] | n2k_warning_;
    n2k_caution_ = config["n2k_caution"] | n2k_caution_;
    n2k_navigational_ = config["n2k_navigational"] | n2k_navigational_;
    n2k_technical_ = config["n2k_technical"] | n2k_technical_;
    return true;
  }

  // The Signal K paths to subscribe to, which may contain `*` wildcards.
  // Paths are separated by commas or spaces, and "notifications." is added
  // to those that lack it. All the notifications if none is given.
  std::vector<String> signalk_paths() const {
    std::vector<String> paths;
    String list = sk_paths_;
    list.replace(',', ' ');
    list.replace(';', ' ');
    list.replace('\n', ' ');
    int start = 0;
    while (start < static_cast<int>(list.length()) &&
           paths.size() < kMaxSignalKPaths) {
      int end = list.indexOf(' ', start);
      if (end < 0) {
        end = list.length();
      }
      String path = list.substring(start, end);
      start = end + 1;
      if (path.length() == 0) {
        continue;
      }
      if (!path.startsWith(kNotificationsPrefix)) {
        path = kNotificationsPrefix + path;
      }
      bool known = false;
      for (const String& other : paths) {
        known = known || other == path;
      }
      if (!known) {
        paths.push_back(path);
      }
    }
    if (paths.empty()) {
      paths.push_back(String(kNotificationsPrefix) + "*");
    }
    return paths;
  }

  // Whether an NMEA 2000 alert of this type and category (PGN 126983) is to
  // be announced.
  bool n2k_alert_enabled(uint8_t type, uint8_t category) const {
    if ((category == outlook_guardian::kN2kAlertCategoryNavigational &&
         !n2k_navigational_) ||
        (category == outlook_guardian::kN2kAlertCategoryTechnical &&
         !n2k_technical_)) {
      return false;
    }
    switch (type) {
      case outlook_guardian::kN2kAlertTypeEmergency:
        return n2k_emergency_;
      case outlook_guardian::kN2kAlertTypeAlarm:
        return n2k_alarm_;
      case outlook_guardian::kN2kAlertTypeWarning:
        return n2k_warning_;
      default:
        return n2k_caution_;
    }
  }

 protected:
  String sk_paths_ = "notifications.*";
  bool n2k_emergency_ = true;
  bool n2k_alarm_ = true;
  bool n2k_warning_ = true;
  bool n2k_caution_ = true;
  bool n2k_navigational_ = true;
  bool n2k_technical_ = true;
};

const String ConfigSchema(const SourcesConfig& obj) {
  return R"###({"type":"object","properties":{)###"
         R"###("sk_paths":{"title":"Signal K notification paths (comma separated, * = any)","type":"string"})###"
         R"###(,"n2k_emergency":{"title":"NMEA 2000: emergency alarms","type":"boolean"})###"
         R"###(,"n2k_alarm":{"title":"NMEA 2000: alarms","type":"boolean"})###"
         R"###(,"n2k_warning":{"title":"NMEA 2000: warnings","type":"boolean"})###"
         R"###(,"n2k_caution":{"title":"NMEA 2000: cautions and other alerts","type":"boolean"})###"
         R"###(,"n2k_navigational":{"title":"NMEA 2000: navigational alerts","type":"boolean"})###"
         R"###(,"n2k_technical":{"title":"NMEA 2000: technical alerts","type":"boolean"}}})###";
}

// The language model that translates the alarms. Off until both the server and
// the model are set.
class TranslationConfig : public FileSystemSaveable {
 public:
  struct Settings {
    String server;
    String model;
    String api_key;
    String parameters;
  };

  TranslationConfig(const String& config_path)
      : FileSystemSaveable(config_path) {
    load();
  }

  // The web interface gets a placeholder instead of the API key: only save()
  // writes the key itself.
  bool to_json(JsonObject& root) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    root["server"] = settings_.server;
    root["model"] = settings_.model;
    root["api_key"] = saving_ || settings_.api_key.length() == 0
                          ? settings_.api_key
                          : String(kHiddenKey);
    root["parameters"] = settings_.parameters;
    root["max_wait"] = max_wait_s_;
    root["keep_loaded"] = keep_loaded_.load();
    return true;
  }

  bool from_json(const JsonObject& config) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const String old_server = settings_.server;
    settings_.server = config["server"] | settings_.server;
    settings_.server.trim();
    settings_.model = config["model"] | settings_.model;
    settings_.model.trim();
    String api_key = config["api_key"] | String(kHiddenKey);
    api_key.trim();
    if (api_key != kHiddenKey) {
      settings_.api_key = api_key;
    } else if (settings_.server != old_server) {
      // The key belongs to the old server. Sending it to another one would
      // let anyone who can open the web interface get hold of it.
      settings_.api_key = "";
    }
    settings_.parameters = config["parameters"] | settings_.parameters;
    settings_.parameters.trim();
    max_wait_s_ = constrain(config["max_wait"] | max_wait_s_, 0, 30);
    keep_loaded_ = config["keep_loaded"] | keep_loaded_.load();
    version_++;
    return true;
  }

  bool save() override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    saving_ = true;
    const bool saved = FileSystemSaveable::save();
    saving_ = false;
    return saved;
  }

  Settings settings() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return settings_;
  }
  uint32_t max_wait_ms() const { return max_wait_s_ * 1000UL; }
  bool keep_loaded() const { return keep_loaded_; }
  // Changes whenever the settings do.
  uint32_t version() const { return version_; }

 protected:
  static constexpr char kHiddenKey[] = "********";

  mutable std::recursive_mutex mutex_;
  Settings settings_{"", "", "", "{\"temperature\":0}"};
  int max_wait_s_ = 5;
  // Off by default: a server on the internet may charge for every request.
  std::atomic<bool> keep_loaded_{false};
  bool saving_ = false;
  std::atomic<uint32_t> version_{1};
};

const String ConfigSchema(const TranslationConfig& obj) {
  return R"###({"type":"object","properties":{)###"
         R"###("server":{"title":"Server address (e.g. http://192.168.1.10:11434 for Ollama; empty = no translation)","type":"string"})###"
         R"###(,"model":{"title":"Model (e.g. translategemma:4b)","type":"string"})###"
         R"###(,"api_key":{"title":"API key (if the server needs one; enter it again when you change the server)","type":"string"})###"
         R"###(,"parameters":{"title":"Additional request parameters (JSON)","type":"string"})###"
         R"###(,"max_wait":{"title":"Speak the original if the translation takes longer than (s, 0-30)","type":"integer"})###"
         R"###(,"keep_loaded":{"title":"Keep the model loaded (a short request every 4 minutes; for a server on board)","type":"boolean"}}})###";
}

///////////////////////////////////////////////////////////////////////////////
// RGB LED

// Shows the alarm state instead of the SensESP system status.
class AlarmLed : public BaseSystemStatusLed {
 public:
  AlarmLed(uint8_t pin, uint8_t brightness = 40)
      : BaseSystemStatusLed(), pin_{pin}, brightness_{brightness} {}

  void set_alarm(Severity severity, bool blinking) {
    severity_ = severity;
    blinking_ = blinking;
  }

  // The audio output does not work: flash red whatever the alarm state, and
  // show the color of the alarm, if there is one, in between.
  void set_fault(bool fault) { fault_ = fault; }

 protected:
  // Called every few milliseconds by the base class.
  void show() override {
    uint32_t color = outlook_guardian::severity_color(severity_);
    const uint32_t half_period_ms =
        severity_ == Severity::kEmergency ? 125 : 500;
    if (blinking_ && (millis() / half_period_ms) % 2 == 1) {
      color = 0x000000;
    }
    if (fault_) {
      // Two short flashes a second, unlike any alarm.
      const uint32_t phase = millis() % 1000;
      color = phase < 100 || (phase >= 200 && phase < 300) ? 0xff0000
              : phase >= 500 ? outlook_guardian::severity_color(severity_)
                             : 0;
    }
    if (color == shown_color_) {
      return;
    }
    shown_color_ = color;
    rgbLedWrite(pin_, apply_brightness(color >> 16, brightness_),
                apply_brightness((color >> 8) & 0xff, brightness_),
                apply_brightness(color & 0xff, brightness_));
  }

  void set_brightness(uint8_t brightness) override { brightness_ = brightness; }

  uint8_t pin_;
  uint8_t brightness_;
  Severity severity_ = Severity::kNone;
  bool blinking_ = false;
  bool fault_ = false;
  // Not a color, so that the LED is switched off on the first call.
  uint32_t shown_color_ = 0xffffffff;
};

///////////////////////////////////////////////////////////////////////////////

std::shared_ptr<GuardianConfig> config;
std::shared_ptr<SourcesConfig> sources;
std::shared_ptr<TranslationConfig> translation_config;
std::shared_ptr<AlarmLed> alarm_led;
std::shared_ptr<MAX98357A> amplifier;
std::shared_ptr<PicoTTS> tts;
tNMEA2000* nmea2000;
// When the last NMEA 2000 message of any kind was received
bool n2k_message_received = false;
uint32_t n2k_message_at_ms = 0;
// Whether the spoken setup guide is leading the user through the setup
bool setup_guide_active = false;

// The longest piece of a text spoken in one go. With its markup it must fit
// the 256-byte input queue of PicoTTS, or the event loop would block.
constexpr size_t kMaxMessagePieceBytes = 160;

std::deque<String> speech_pieces(const String& text) {
  std::deque<String> pieces;
  for (const std::string& piece : outlook_guardian::split_speech(
           std::string(text.c_str(), text.length()), kMaxMessagePieceBytes)) {
    pieces.push_back(piece.c_str());
  }
  return pieces;
}

void say(const String& text) {
  if (tts == nullptr) {
    return;  // The audio output failed to start
  }
  for (const String& piece : speech_pieces(text)) {
    tts->say(GuardianConfig::markup(piece, config->voice(), config->speed()),
             config->language());
  }
}

// Whether the alarms can be heard, as far as the device can tell.
bool audio_works() { return tts != nullptr && !tts->is_failing(); }

bool signalk_connected() {
  return sensesp_app->get_ws_client()->is_connected();
}

///////////////////////////////////////////////////////////////////////////////
// Language model client
//
// The requests are made one at a time by a task of their own, so that a slow
// server never holds up the event loop. The jobs go to the task and come back
// through two queues; everything else belongs to the event loop.

struct TranslationJob {
  // Which settings it was made with
  uint32_t settings_id = 0;
  // Only keeps the model loaded: the answer does not matter
  bool wake_only = false;
  // Asks again after an answer that was rejected
  bool retry = false;
  std::string notification;
  std::string language;
  std::string url;
  std::string api_key;
  std::string body;
  // Result
  bool answered = false;
  std::string sentence;
  std::string error;
  uint32_t duration_ms = 0;
};

// How long the server may take. Much longer than an alarm waits for it: a
// local server may have to load the model first.
constexpr int kTranslationTimeoutMs = 30000;
// Pause after a failed request
constexpr uint32_t kTranslationRetryMs = 60000;
// Ollama unloads a model that has not been used for five minutes.
constexpr uint32_t kModelWakeIntervalMs = 4 * 60 * 1000;
// Includes the reasoning of the models that send it along.
constexpr size_t kMaxTranslationResponseBytes = 65536;
constexpr size_t kMaxTranslatedBytes = 1000;
constexpr size_t kMaxTranslations = 32;
// Enough for the TLS handshake
constexpr uint32_t kTranslationTaskStackSize = 10240;

QueueHandle_t translation_jobs = nullptr;
QueueHandle_t translation_results = nullptr;

esp_err_t on_translation_http_event(esp_http_client_event_t* event) {
  if (event->event_id == HTTP_EVENT_ON_DATA) {
    auto* response = static_cast<std::string*>(event->user_data);
    if (response->size() + event->data_len > kMaxTranslationResponseBytes) {
      return ESP_FAIL;
    }
    response->append(static_cast<const char*>(event->data), event->data_len);
  }
  return ESP_OK;
}

void request_translation(TranslationJob& job) {
  std::string response;
  esp_http_client_config_t http = {};
  http.url = job.url.c_str();
  http.method = HTTP_METHOD_POST;
  http.timeout_ms = kTranslationTimeoutMs;
  // A redirect would take the API key and the alarm elsewhere.
  http.disable_auto_redirect = true;
  http.buffer_size_tx = 2048;  // Some API keys are long
  http.crt_bundle_attach = esp_crt_bundle_attach;
  http.event_handler = on_translation_http_event;
  http.user_data = &response;
  esp_http_client_handle_t client = esp_http_client_init(&http);
  if (client == nullptr) {
    job.error = "invalid server address";
    return;
  }
  esp_http_client_set_header(client, "Content-Type", "application/json");
  if (!job.api_key.empty()) {
    esp_http_client_set_header(client, "Authorization",
                               ("Bearer " + job.api_key).c_str());
  }
  esp_http_client_set_post_field(client, job.body.c_str(), job.body.size());
  const esp_err_t result = esp_http_client_perform(client);
  const int status = esp_http_client_get_status_code(client);
  esp_http_client_cleanup(client);

  if (result != ESP_OK) {
    job.error = std::string("no answer (") + esp_err_to_name(result) + ")";
    return;
  }
  job.answered =
      outlook_guardian::llm_parse_response(response, job.sentence, job.error);
  if (status != 200) {
    job.answered = false;
    job.error = "HTTP " + std::to_string(status) + ": " + job.error;
  }
}

void translation_task(void*) {
  while (true) {
    TranslationJob* job = nullptr;
    if (xQueueReceive(translation_jobs, &job, portMAX_DELAY) != pdTRUE) {
      continue;
    }
    const uint32_t started_at_ms = millis();
    request_translation(*job);
    job->duration_ms = millis() - started_at_ms;
    xQueueSend(translation_results, &job, portMAX_DELAY);
  }
}

// What the language model has made of a notification
struct KnownTranslation {
  String message;
  // What to speak: the original if the answer was not acceptable
  String sentence;
  // Why it was not; empty if it was
  String rejection;
};

// The state of the translation, in the event loop
struct Translation {
  bool started = false;     // The task is running
  bool configured = false;  // The settings are complete
  bool busy = false;        // The task has a job
  bool checked = false;     // The server has answered with these settings
  bool failed = false;      // The last request has failed...
  uint32_t failed_at_ms = 0;  // ...at this time
  uint32_t requested_at_ms = 0;  // The latest request
  uint32_t config_version = 0;
  uint32_t settings_id = 0;
  String language;
  TranslationConfig::Settings settings;
  std::string url;
  // Of the latest notifications
  std::deque<KnownTranslation> known;
};
Translation translation;
StatusPageItem<String>* translation_status = nullptr;

// Whether there is a point in waiting for a translation.
bool translation_available() {
  return translation.configured && WiFi.isConnected() &&
         !(translation.failed &&
           millis() - translation.failed_at_ms < kTranslationRetryMs);
}

void remember_translation(const String& message, const String& sentence,
                          const String& rejection = "") {
  if (translation.known.size() >= kMaxTranslations) {
    translation.known.pop_front();
  }
  translation.known.push_back({message, sentence, rejection});
}

const KnownTranslation* known_translation(const String& message) {
  for (const KnownTranslation& known : translation.known) {
    if (known.message == message) {
      return &known;
    }
  }
  return nullptr;
}

void translation_failed(const std::string& error) {
  translation.failed = true;
  translation.failed_at_ms = millis();
  ESP_LOGW(__FILENAME__, "Translation failed: %s", error.c_str());
  translation_status->set(String("Failed: ") + error.c_str());
}

// Ask for the translation of a notification, or, if it is empty, only make
// the server keep the model loaded. Call only if not busy.
// `rejected` is an answer that was not good enough, and why.
void start_translation(const String& notification,
                       const std::string& rejected = "",
                       const std::string& reason = "") {
  auto job = std::make_unique<TranslationJob>();
  job->settings_id = translation.settings_id;
  job->wake_only = notification.length() == 0;
  job->retry = !rejected.empty();
  job->notification = notification.c_str();
  job->language = translation.language.c_str();
  job->url = translation.url;
  job->api_key = translation.settings.api_key.c_str();
  job->body = outlook_guardian::llm_request(
      translation.settings.model.c_str(),
      translation.settings.parameters.c_str(),
      job->wake_only
          ? "Reply with OK."
      : job->retry
          ? outlook_guardian::llm_retry_prompt(job->notification, job->language,
                                               rejected, reason)
          : outlook_guardian::llm_prompt(job->notification, job->language));
  if (job->body.empty()) {
    translation_failed("the additional parameters are not a JSON object");
    return;
  }
  translation.requested_at_ms = millis();
  TranslationJob* pointer = job.get();
  if (xQueueSend(translation_jobs, &pointer, 0) == pdTRUE) {
    job.release();  // The task has it now
    translation.busy = true;
  }
}

void finish_translation(TranslationJob& job) {
  translation.busy = false;
  if (job.settings_id != translation.settings_id) {
    return;  // The settings have changed meanwhile
  }
  if (!job.answered) {
    translation_failed(job.error);
    return;
  }
  const bool recovered = translation.failed;
  translation.failed = false;
  if (job.wake_only) {
    ESP_LOGD(__FILENAME__, "Model kept loaded, answered in %u ms",
             static_cast<unsigned>(job.duration_ms));
    if (recovered) {
      translation_status->set("Working");
    }
    return;
  }
  translation.checked = true;
  const String notification = job.notification.c_str();
  job.sentence = outlook_guardian::llm_complete(job.notification, job.sentence,
                                                job.language);
  std::string reason;
  if (outlook_guardian::llm_accepts(job.notification, job.sentence,
                                    job.language, reason)) {
    ESP_LOGI(__FILENAME__, "Translated in %u ms: %s",
             static_cast<unsigned>(job.duration_ms), job.sentence.c_str());
    remember_translation(notification, job.sentence.c_str());
    translation_status->set("Working (" + String(job.duration_ms / 1000.0f, 1) +
                            " s): " + job.sentence.c_str());
  } else {
    ESP_LOGW(__FILENAME__, "Translation rejected, %s: %s", reason.c_str(),
             job.sentence.c_str());
    if (!job.retry) {
      // Told what is wrong, a model often gets it right.
      start_translation(notification, job.sentence, reason);
      if (translation.busy) {
        return;
      }
    }
    remember_translation(notification, notification, reason.c_str());
    translation_status->set(String("Rejected, ") + reason.c_str() + ": " +
                            job.sentence.c_str());
  }
}

// Take over changed settings. Returns true if there were any.
bool update_translation_settings() {
  const uint32_t version = translation_config->version();
  const String language = config->language();
  if (version == translation.config_version &&
      language == translation.language) {
    return false;
  }
  translation.config_version = version;
  translation.settings_id++;
  translation.language = language;
  translation.settings = translation_config->settings();
  translation.url =
      outlook_guardian::llm_chat_url(translation.settings.server.c_str());
  translation.known.clear();
  translation.checked = false;
  translation.failed = false;
  translation.configured = translation.started && !translation.url.empty() &&
                           translation.settings.model.length() > 0;
  translation_status->set(
      translation.configured                      ? "Not used yet"
      : !translation.started                      ? "Failed to start"
      : translation.settings.server.length() == 0 ? "Off"
      : translation.url.empty()
          ? "The server address must start with http:// or https://"
          : "No model is set");
  return true;
}

void setup_translation() {
  translation_config =
      std::make_shared<TranslationConfig>("/Outlook Guardian/Translation");
  ConfigItem(translation_config)
      ->set_title("Translation")
      ->set_description(
          "A language model that translates the alarms into the language of "
          "the voice and makes them easier to understand. Any server with an "
          "OpenAI-compatible API, on board or on the internet. The result is "
          "shown on the status page.");
  translation_status = new StatusPageItem<String>("Translation", "Off",
                                                  "Outlook Guardian", 1000);
  translation_jobs = xQueueCreate(1, sizeof(TranslationJob*));
  translation_results = xQueueCreate(1, sizeof(TranslationJob*));
  translation.started =
      translation_jobs != nullptr && translation_results != nullptr &&
      xTaskCreate(translation_task, "translation", kTranslationTaskStackSize,
                  nullptr, 1, nullptr) == pdPASS;
  if (!translation.started) {
    ESP_LOGE(__FILENAME__, "Failed to start the translation");
  }
}

///////////////////////////////////////////////////////////////////////////////
// Alarms, from either Signal K or NMEA 2000

constexpr size_t kMaxAlarms = 32;

// What the device has said about an alarm, for the web application
struct SpokenText {
  String text;  // Empty if it has not spoken yet
  String language;
  // See llm_outcome()
  const char* translation = "off";
  // Why the answer of the language model was rejected
  String reason;
};

struct Alarm {
  bool from_signalk = false;
  Severity severity = Severity::kNone;
  String message;
  // The message as it is spoken and translated: without its calculations
  String plain;
  // Whether the source wants the alarm to sound.
  bool audible = true;
  // Whether the server says that somebody has silenced it, and whether it has
  // asked for sound before, at this severity. See speaks_without_sound().
  bool silenced = false;
  bool had_sound = false;
  bool remote_acknowledged = false;
  // Acknowledged with the button
  bool acknowledged = false;
  bool snoozed = false;
  uint32_t snoozed_at_ms = 0;
  uint32_t snooze_ms = 0;
  // Whether the snooze has silenced the notification on the server, and so
  // has to undo that. Not if another device had done so before.
  bool silenced_on_server = false;
  // Signal K `method` of the notification, as JSON, and its value before
  // snoozing, which is restored when the mute time is over.
  String method;
  String method_before_snooze;
  bool spoken = false;
  uint32_t spoken_at_ms = 0;
  // Whether this message has been given to the voice, and not been lost to a
  // failure. Unlike `spoken`, it stays when the alarm is due again.
  bool heard = false;
  // Since when there is something new to speak
  uint32_t raised_at_ms = 0;
  // Whether the language model is done with the message, and what to speak
  // instead of it
  bool translated = false;
  String translation;
  // Why the message is spoken although there is an answer, if it is
  String rejection;
  // The latest announcement of the current message
  SpokenText announced;

  // Whether what is spoken is a sentence of llm_phrase().
  bool phrase = false;

  // What to give to the voice for the language: the state, and the message
  // without abbreviations.
  String speech(const String& language) const {
    const bool original = !translated || rejection.length() > 0;
    const std::string sentence = outlook_guardian::llm_speakable(
        (original ? plain : translation).c_str(), language.c_str(), original);
    // An NMEA 2000 alert has its own words for it, as in "Technical warning".
    return (from_signalk ? outlook_guardian::llm_with_state(severity, sentence,
                                                            language.c_str())
                         : sentence)
        .c_str();
  }
  bool is_audible() const {
    return audible ||
           outlook_guardian::speaks_without_sound(config->speak_silent(),
                                                  silenced, had_sound);
  }
  bool is_acknowledged() const { return acknowledged || remote_acknowledged; }
  bool is_pending() const { return !is_acknowledged() && !snoozed; }
  // Whether a press of a button is meant for this alarm, too
  bool is_answered_by_button() const {
    return outlook_guardian::button_answers(heard || snoozed, is_audible(),
                                            audio_works());
  }
};

// Keyed by the Signal K path, or by "n2k:" and the NMEA 2000 alert identity.
std::map<String, Alarm> alarms;

// The alarm of the device itself: the Signal K server is not connected.
constexpr char kLinkAlarmKey[] = "device:signalk";

// The alarms that have cleared before they were spoken, which are spoken all
// the same, and are listed until some time after that.
struct ClearedAlarm {
  Alarm alarm;
  uint32_t cleared_at_ms = 0;
};
std::map<String, ClearedAlarm> cleared_alarms;

// The alarm being spoken, and what is left to speak of it
String spoken_alarm_key;
std::deque<String> spoken_alarm_pieces;
// Whether a piece of it is being played, and the count of failures before it
bool alarm_in_speech = false;
uint32_t alarm_speech_failures = 0;

// Remove an alarm whose condition is over.
void clear_alarm(const String& key) {
  const auto it = alarms.find(key);
  if (it == alarms.end()) {
    return;
  }
  const Alarm& alarm = it->second;
  if (alarm.plain.length() > 0 &&
      outlook_guardian::speaks_after_clearing(alarm.spoken, alarm.is_pending(),
                                              alarm.is_audible()) &&
      (cleared_alarms.size() < kMaxAlarms || cleared_alarms.count(key) > 0)) {
    ESP_LOGI(__FILENAME__, "%s has cleared before it was spoken", key.c_str());
    cleared_alarms[key] = {alarm, millis()};
  }
  alarms.erase(it);
}

// The latest notification received, kept for the display after it clears.
struct LatestNotification {
  bool received = false;
  String key;
  bool from_signalk = false;
  Severity severity = Severity::kNone;
  String message;
  SpokenText announced;
};
LatestNotification latest_notification;

// The snoozed Signal K alarms while the server is not connected. A snooze
// changes the notification on the server, so it must not be forgotten: the
// notification would stay silent for good.
std::map<String, Alarm> snoozed_offline;

void put_notification_method(const String& path, const String& method);

constexpr char kDefaultMethod[] = "[\"visual\",\"sound\"]";

// The mutes that have taken the sound from a notification on the server, with
// the `method` to give back. They are kept in the flash memory: a restart in
// the middle of a mute would otherwise leave the alarm silent for good.
class SavedMutes : public FileSystemSaveable {
 public:
  struct Mute {
    String method;
    int attempts = 0;  // To restore it
    uint32_t attempted_at_ms = 0;
  };

  SavedMutes(const String& config_path) : FileSystemSaveable(config_path) {
    load();
  }

  bool to_json(JsonObject& root) override {
    JsonObject saved = root["mutes"].to<JsonObject>();
    for (const auto& [path, mute] : mutes_) {
      saved[path] = mute.method;
    }
    return true;
  }

  bool from_json(const JsonObject& config) override {
    for (JsonPair saved : config["mutes"].as<JsonObject>()) {
      mutes_[saved.key().c_str()].method = saved.value() | kDefaultMethod;
    }
    return true;
  }

  void remember(const String& path, const String& method) {
    if (mutes_.size() < 2 * kMaxAlarms || mutes_.count(path) > 0) {
      mutes_[path] = {method.length() > 0 ? method : String(kDefaultMethod)};
      changed_ = true;
    }
  }

  // Restore the sound of the notifications whose mute is over. Call in every
  // round of the event loop.
  void process() {
    const uint32_t now = millis();
    if (!signalk_connected()) {
      connected_ = false;
    } else if (!connected_) {
      connected_ = true;
      connected_at_ms_ = now;
    }
    for (auto it = mutes_.begin(); connected_ && it != mutes_.end();) {
      const String& path = it->first;
      Mute& mute = it->second;
      const auto found = alarms.find(path);
      const bool raised = found != alarms.end();
      using Action = outlook_guardian::SavedMuteAction;
      const Action action = outlook_guardian::saved_mute_action(
          raised, raised && found->second.snoozed,
          raised && (found->second.audible || found->second.is_acknowledged()),
          mute.attempts, now - mute.attempted_at_ms, now - connected_at_ms_);
      if (action == Action::kForget) {
        it = mutes_.erase(it);
        changed_ = true;
        continue;
      }
      if (action == Action::kRestore) {
        ESP_LOGI(__FILENAME__, "Restoring the sound of %s", path.c_str());
        mute.attempts++;
        mute.attempted_at_ms = now;
        put_notification_method(path, mute.method);
      }
      ++it;
    }
    if (changed_) {
      changed_ = false;
      save();
    }
  }

 protected:
  std::map<String, Mute> mutes_;
  bool changed_ = false;
  bool connected_ = false;
  uint32_t connected_at_ms_ = 0;
};
std::shared_ptr<SavedMutes> saved_mutes;

// Undo what a snooze did to the notification on the server, unless another
// device has acknowledged it meanwhile.
void restore_notification_method(const String& path, const Alarm& alarm,
                                 bool remote_acknowledged) {
  if (alarm.snoozed && alarm.silenced_on_server && !remote_acknowledged) {
    put_notification_method(path, alarm.method_before_snooze.length() > 0
                                      ? alarm.method_before_snooze
                                      : kDefaultMethod);
  }
}

// Make room in a full alarm table for an alarm of the given severity by
// dropping the least severe one, if it is less severe. A table full of
// alerts must not keep an emergency out.
bool make_room_for(Severity severity) {
  auto victim = alarms.end();
  for (auto it = alarms.begin(); it != alarms.end(); ++it) {
    if (victim == alarms.end() ||
        it->second.severity < victim->second.severity) {
      victim = it;
    }
  }
  if (victim == alarms.end() || victim->second.severity >= severity) {
    return false;
  }
  ESP_LOGW(__FILENAME__, "Alarm table full: dropping %s",
           victim->first.c_str());
  restore_notification_method(victim->first, victim->second,
                              victim->second.remote_acknowledged);
  alarms.erase(victim);
  return true;
}

void raise_alarm(const String& key, bool from_signalk, Severity severity,
                 const String& message, bool audible, bool remote_acknowledged,
                 const String& method = "", bool silenced = false) {
  auto it = alarms.find(key);
  if (it == alarms.end()) {
    if (alarms.size() >= kMaxAlarms && !make_room_for(severity)) {
      ESP_LOGW(__FILENAME__, "Alarm table full: ignoring %s", key.c_str());
      return;
    }
    it = alarms.emplace(key, Alarm{}).first;
    const auto snoozed = snoozed_offline.find(key);
    if (snoozed != snoozed_offline.end()) {
      it->second = snoozed->second;
      snoozed_offline.erase(snoozed);
    }
    const auto cleared = cleared_alarms.find(key);
    if (cleared != cleared_alarms.end()) {
      // One that comes and goes must not wait for its translation over and
      // over again. If it has been spoken, it is a new one.
      if (!cleared->second.alarm.spoken ||
          (key == spoken_alarm_key && !spoken_alarm_pieces.empty())) {
        it->second = cleared->second.alarm;
      }
      cleared_alarms.erase(cleared);
    }
  }
  Alarm& alarm = it->second;
  bool changed = alarm.severity != severity;
  if (alarm.message != message) {
    alarm.message = message;
    const String plain = outlook_guardian::llm_plain(message.c_str()).c_str();
    // If only the calculation has changed, there is nothing new to say, and
    // an answer to the alarm still holds.
    changed = changed || alarm.plain != plain;
    alarm.plain = plain;
    if (!changed && latest_notification.key == key) {
      latest_notification.message = message;
    }
  }
  if (changed) {
    // New or changed: announce it again, whatever was done about it before.
    ESP_LOGI(__FILENAME__, "Alarm %s%s: %s", key.c_str(),
             remote_acknowledged ? " (acknowledged)"
             : audible           ? ""
             : silenced          ? " (silenced)"
                                 : " (no sound)",
             message.c_str());
    // The snooze told the server to stop sounding the notification. The
    // snooze is over now, so undo that, or the changed alarm would stay
    // silent on every device.
    restore_notification_method(key, alarm, remote_acknowledged);
    // One that keeps changing before it is spoken must not wait for its
    // translation over and over again.
    if (alarm.spoken || alarm.severity == Severity::kNone) {
      alarm.raised_at_ms = millis();
    }
    alarm.translated = false;
    alarm.spoken = false;
    alarm.heard = false;
    alarm.acknowledged = false;
    alarm.snoozed = false;
    alarm.announced = {};
    latest_notification = {true, key, from_signalk, severity, message, {}};
  }
  alarm.from_signalk = from_signalk;
  alarm.had_sound = audible || (alarm.had_sound && alarm.severity == severity);
  alarm.severity = severity;
  alarm.audible = audible;
  alarm.silenced = silenced;
  alarm.remote_acknowledged = remote_acknowledged;
  alarm.method = method;
}

// Drop the Signal K alarms, as the server is no longer connected. Returns the
// severity of the worst one that nobody had acknowledged.
Severity drop_signalk_alarms() {
  Severity lost = Severity::kNone;
  for (auto it = alarms.begin(); it != alarms.end();) {
    const Alarm& alarm = it->second;
    if (!alarm.from_signalk) {
      ++it;
      continue;
    }
    if (!alarm.is_acknowledged()) {
      lost = max(lost, alarm.severity);
    }
    if (alarm.snoozed && snoozed_offline.size() < kMaxAlarms) {
      snoozed_offline[it->first] = alarm;
    }
    it = alarms.erase(it);
  }
  return lost;
}

// Tell the Signal K server how a notification should be indicated from now
// on. `method` is a JSON array, e.g. `["visual"]`.
void put_notification_method(const String& path, const String& method) {
  if (!signalk_connected()) {
    return;
  }
  JsonDocument request;
  request["context"] = "vessels.self";
  request["put"]["path"] = path + ".method";
  request["put"]["value"] = serialized(method);
  SKRequest::send_request(request, [path](JsonDocument& response) {
    const int status = response["statusCode"] | 0;
    if (status != 0 && status != 200 && status != 202) {
      ESP_LOGW(__FILENAME__, "Server refused the update of %s: %d",
               path.c_str(), status);
    }
  });
}

// Forget the alarms that have cleared, but for those yet to be spoken.
void answer_cleared_alarms() {
  for (auto it = cleared_alarms.begin(); it != cleared_alarms.end();) {
    it = it->second.alarm.is_answered_by_button() ? cleared_alarms.erase(it)
                                                  : ++it;
  }
}

// Acknowledge button: the pending alarms stay on the LED but are no longer
// spoken. Not those that nobody has heard yet, which are spoken next.
void acknowledge_alarms() {
  answer_cleared_alarms();
  for (auto& [key, alarm] : alarms) {
    if (alarm.is_acknowledged() || !alarm.is_answered_by_button()) {
      continue;
    }
    ESP_LOGI(__FILENAME__, "Acknowledged %s", key.c_str());
    alarm.acknowledged = true;
    alarm.snoozed = false;
    if (alarm.from_signalk) {
      put_notification_method(key, "[]");
    }
  }
}

// Keep a pending alarm quiet for the mute time set for it. Returns that time,
// in seconds.
uint32_t mute_alarm(const String& key, Alarm& alarm) {
  const uint32_t seconds = config->mute_time_s(key);
  ESP_LOGI(__FILENAME__, "Muted %s for %u s", key.c_str(),
           static_cast<unsigned>(seconds));
  alarm.snoozed = true;
  alarm.snoozed_at_ms = millis();
  alarm.snooze_ms = seconds * 1000;
  alarm.silenced_on_server = alarm.from_signalk && alarm.audible;
  if (alarm.silenced_on_server) {
    alarm.method_before_snooze = alarm.method;
    saved_mutes->remember(key, alarm.method);
    put_notification_method(key, "[\"visual\"]");
  }
  return seconds;
}

// Snooze button: mute the pending alarms, but for those nobody has heard yet.
void snooze_alarms() {
  answer_cleared_alarms();
  for (auto& [key, alarm] : alarms) {
    if (alarm.is_pending() && alarm.is_answered_by_button()) {
      mute_alarm(key, alarm);
    }
  }
}

// Get the alarms translated, the most severe first. Call before
// process_alarms(), which speaks them.
void process_translations() {
  // All that may have to be spoken
  std::vector<Alarm*> candidates;
  for (auto& [key, alarm] : alarms) {
    if (key == kLinkAlarmKey) {
      // In the language of the voice already
      alarm.translation = alarm.plain;
      alarm.rejection = "";
      alarm.phrase = true;
      alarm.translated = true;
      continue;
    }
    candidates.push_back(&alarm);
  }
  for (auto& [key, cleared] : cleared_alarms) {
    if (!cleared.alarm.spoken) {
      candidates.push_back(&cleared.alarm);
    }
  }
  TranslationJob* finished = nullptr;
  if (translation.busy &&
      xQueueReceive(translation_results, &finished, 0) == pdTRUE) {
    const std::unique_ptr<TranslationJob> job(finished);
    finish_translation(*job);
  }
  if (update_translation_settings()) {
    for (Alarm* alarm : candidates) {
      alarm->translated = false;
    }
  }
  // What there are proven words for does not need the language model.
  for (Alarm* candidate : candidates) {
    Alarm& alarm = *candidate;
    if (alarm.translated || !alarm.is_pending() || !alarm.is_audible()) {
      continue;
    }
    const std::string phrase = outlook_guardian::llm_phrase(
        alarm.plain.c_str(), translation.language.c_str());
    alarm.phrase = !phrase.empty();
    if (alarm.phrase) {
      alarm.translation = phrase.c_str();
      alarm.rejection = "";
      alarm.translated = true;
    }
  }
  if (!translation.configured) {
    return;
  }

  const Alarm* next = nullptr;
  for (Alarm* candidate : candidates) {
    Alarm& alarm = *candidate;
    if (alarm.translated || !alarm.is_pending() || !alarm.is_audible() ||
        alarm.plain.length() == 0 ||
        alarm.plain.length() > kMaxTranslatedBytes) {
      continue;
    }
    const KnownTranslation* known = known_translation(alarm.plain);
    if (known != nullptr) {
      alarm.translation = known->sentence;
      alarm.rejection = known->rejection;
      alarm.translated = true;
      if (alarm.translation != alarm.plain) {
        // Too late for the first time: do not wait for the repetition.
        alarm.spoken = false;
      }
    } else if (next == nullptr || alarm.severity > next->severity) {
      next = &alarm;
    }
  }
  if (translation.busy || !translation_available()) {
    return;
  }
  if (next != nullptr) {
    start_translation(next->plain);
  } else if (!translation.checked) {
    // Try new settings right away, rather than with the first alarm. This
    // also makes a local server load the model.
    start_translation("Low oil pressure");
  } else if (outlook_guardian::llm_wakes_model(
                 translation_config->keep_loaded(), translation.failed,
                 translation.requested_at_ms, kModelWakeIntervalMs, millis())) {
    start_translation("");
  }
}

// Speak the next piece of the alarm being spoken, unless it has been answered
// or `next`, the alarm that is due, is more severe. Returns false if there is
// nothing more to speak of it.
bool continue_alarm(const Alarm* next, uint32_t now) {
  if (spoken_alarm_pieces.empty()) {
    return false;
  }
  Alarm* alarm = nullptr;
  const auto it = alarms.find(spoken_alarm_key);
  const auto cleared = cleared_alarms.find(spoken_alarm_key);
  if (it != alarms.end()) {
    alarm = &it->second;
  } else if (cleared != cleared_alarms.end()) {
    alarm = &cleared->second.alarm;
  }
  // A changed alarm is marked as not spoken, to start over.
  const bool due = alarm != nullptr && alarm->spoken && alarm->is_pending() &&
                   alarm->is_audible();
  if (!outlook_guardian::continues_alarm(
          due, due ? alarm->severity : Severity::kNone,
          next != nullptr ? next->severity : Severity::kNone)) {
    if (due) {
      alarm->spoken = false;  // Interrupted: speak it again from the start
    }
    spoken_alarm_pieces.clear();
    return false;
  }
  alarm->spoken_at_ms = now;
  alarm_in_speech = true;
  alarm_speech_failures = tts->failures();
  say(spoken_alarm_pieces.front());
  spoken_alarm_pieces.pop_front();
  return true;
}

// Keep what is about to be spoken of an alarm, to show it.
void record_announcement(const String& key, Alarm& alarm) {
  const char* outcome =
      alarm.translated && alarm.phrase
          ? "phrase"
          : outlook_guardian::llm_outcome(
                translation.configured,
                alarm.plain.length() > kMaxTranslatedBytes, alarm.translated,
                alarm.rejection.length() == 0,
                translation.failed || !translation_available());
  const String language = config->language();
  alarm.announced = {alarm.speech(language), language, outcome,
                     alarm.translated ? alarm.rejection : String()};
  if (latest_notification.key == key) {
    latest_notification.announced = alarm.announced;
  }
}

// If what was being spoken of an alarm has not been played, nobody has heard
// it: try again soon.
void check_alarm_speech() {
  if (!alarm_in_speech || tts->is_speaking()) {
    return;
  }
  alarm_in_speech = false;
  if (tts->failures() == alarm_speech_failures) {
    return;
  }
  ESP_LOGW(__FILENAME__, "%s was not spoken", spoken_alarm_key.c_str());
  spoken_alarm_pieces.clear();
  const auto it = alarms.find(spoken_alarm_key);
  if (it != alarms.end()) {
    it->second.heard = false;
    it->second.announced = {};
  }
}

// Wake up the snoozed alarms, speak the next alarm that is due and update
// the LED.
void process_alarms() {
  check_alarm_speech();
  const uint32_t now = millis();
  const uint32_t repeat_interval_ms = config->repeat_interval_ms();
  // While the server fails it is tried again, but nobody waits for it.
  const bool can_translate = translation_available() && !translation.failed;
  Alarm* next = nullptr;
  const String* next_key = nullptr;
  Severity led_severity = Severity::kNone;
  bool pending = false;

  const auto consider = [&](const String& key, Alarm& alarm) {
    if (!alarm.is_pending() || !alarm.is_audible() ||
        alarm.message.length() == 0 ||
        !outlook_guardian::speech_due(
            alarm.spoken, alarm.spoken_at_ms,
            outlook_guardian::speech_interval(alarm.heard, repeat_interval_ms),
            now) ||
        outlook_guardian::llm_holds_back(
            can_translate && alarm.plain.length() <= kMaxTranslatedBytes,
            alarm.translated, alarm.spoken, alarm.raised_at_ms,
            translation_config->max_wait_ms(), now)) {
      return;
    }
    // The most severe first, then the one that has waited the longest.
    if (next == nullptr ||
        outlook_guardian::speaks_before(
            {alarm.severity, alarm.spoken, alarm.spoken_at_ms},
            {next->severity, next->spoken, next->spoken_at_ms}, now)) {
      next = &alarm;
      next_key = &key;
    }
  };

  for (auto& [key, alarm] : alarms) {
    if (alarm.snoozed && now - alarm.snoozed_at_ms > alarm.snooze_ms) {
      restore_notification_method(key, alarm, alarm.remote_acknowledged);
      alarm.snoozed = false;
      alarm.spoken = false;
    }
    led_severity = max(led_severity, alarm.severity);
    pending = pending || alarm.is_pending();
    consider(key, alarm);
  }
  for (auto it = cleared_alarms.begin(); it != cleared_alarms.end();) {
    const bool speaking =
        it->first == spoken_alarm_key && !spoken_alarm_pieces.empty();
    if (!speaking && outlook_guardian::cleared_alarm_expired(
                         it->second.cleared_at_ms, now)) {
      it = cleared_alarms.erase(it);
      continue;
    }
    if (!it->second.alarm.spoken) {  // Only once
      consider(it->first, it->second.alarm);
    }
    ++it;
  }

  alarm_led->set_alarm(led_severity, pending);
  alarm_led->set_fault(!audio_works());
  if (tts == nullptr || tts->is_speaking() || continue_alarm(next, now)) {
    return;
  }
  if (next != nullptr) {
    next->spoken = true;
    next->heard = true;
    next->spoken_at_ms = now;
    spoken_alarm_key = *next_key;
    spoken_alarm_pieces = speech_pieces(next->speech(config->language()));
    record_announcement(*next_key, *next);
    continue_alarm(nullptr, now);
  }
}

///////////////////////////////////////////////////////////////////////////////
// OLED display

constexpr int kDisplayWidth = 128;
constexpr int kDisplayHeight = 64;
// Characters per line and lines of the notification message, in the 6x8 font
constexpr size_t kDisplayColumns = kDisplayWidth / 6;
constexpr int kDisplayMessageLines = 4;
// The NMEA 2000 stream is taken as lost after this long without a message.
constexpr uint32_t kN2kStreamTimeoutMs = 5000;

Adafruit_SSD1306 display(kDisplayWidth, kDisplayHeight, &Wire, -1);
// The display is optional: false while it does not answer on the I2C bus.
bool display_found = false;
// How often to look for a display that is not there.
constexpr uint32_t kDisplayProbeIntervalMs = 10000;

// Convert UTF-8 to the code page 437 of the display font.
String to_display_text(const String& text) {
  const std::string converted = outlook_guardian::utf8_to_cp437(
      std::string(text.c_str(), text.length()));
  return String(converted.c_str());
}

// Print the text word-wrapped from the cursor position, on at most
// `max_lines` lines.
void print_wrapped(const String& text, int max_lines) {
  const int x = display.getCursorX();
  int y = display.getCursorY();
  for (const std::string& line : outlook_guardian::wrap_lines(
           std::string(text.c_str(), text.length()), kDisplayColumns,
           max_lines)) {
    display.setCursor(x, y);
    display.print(line.c_str());
    y += 8;
  }
}

void print_right_aligned(const String& text, int y) {
  display.setCursor(kDisplayWidth - 6 * text.length(), y);
  display.print(text);
}

const char* severity_label(Severity severity) {
  switch (severity) {
    case Severity::kEmergency:
      return "EMERGENCY";
    case Severity::kAlarm:
      return "ALARM";
    case Severity::kWarn:
      return "WARNING";
    default:
      return "ALERT";
  }
}

// First line: the IP address and whether the device is its own access
// point or a client of an infrastructure network.
void draw_network() {
  display.setCursor(0, 0);
  if (WiFi.isConnected()) {
    display.print(WiFi.localIP().toString());
    print_right_aligned("INFRA", 0);
  } else if (WiFi.getMode() & WIFI_MODE_AP) {
    display.print(WiFi.softAPIP().toString());
    print_right_aligned("AP", 0);
  } else {
    display.print("No WiFi");
  }
}

bool n2k_active() {
  return n2k_message_received &&
         millis() - n2k_message_at_ms < kN2kStreamTimeoutMs;
}

// Second line: whether the Signal K server is connected and whether there
// is traffic on the NMEA 2000 bus.
void draw_streams() {
  display.setCursor(0, 8);
  display.print(signalk_connected() ? "SK:ON" : "SK:--");
  print_right_aligned(n2k_active() ? "N2K:ON" : "N2K:--", 8);
  if (!audio_works()) {
    display.setCursor((kDisplayWidth - 6 * 8) / 2, 8);
    display.print("NO AUDIO");
  }
}

const char* alarm_status(const Alarm& alarm) {
  return alarm.is_acknowledged() ? "ACK"
         : alarm.snoozed         ? "SNOOZED"
         : !alarm.is_audible()   ? "SILENCED"
                                 : "ACTIVE";
}

const char* latest_notification_state() {
  const auto it = alarms.find(latest_notification.key);
  return it == alarms.end() ? "CLEARED" : alarm_status(it->second);
}

// The rest of the screen: source, severity, state and message of the latest
// notification.
void draw_latest_notification() {
  const LatestNotification& latest = latest_notification;
  display.setCursor(0, 21);
  if (!latest.received) {
    display.print("No notifications");
    return;
  }
  if (latest.key != kLinkAlarmKey) {
    display.print(latest.from_signalk ? "SK " : "N2K ");
  }
  display.print(severity_label(latest.severity));
  print_right_aligned(latest_notification_state(), 21);
  display.setCursor(0, 30);
  print_wrapped(to_display_text(latest.message), kDisplayMessageLines);
}

bool display_answers() {
  Wire.beginTransmission(OLED_I2C_ADDRESS);
  return Wire.endTransmission() == 0;
}

bool setup_display() {
  if (!display_answers()) {
    return false;
  }
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDRESS, true, false)) {
    ESP_LOGE(__FILENAME__, "Failed to start the display");
    return false;
  }
  display.cp437(true);
  display.setTextWrap(false);
  display.setTextColor(SSD1306_WHITE);
  display.clearDisplay();
  display.setCursor(0, 0);
  display.print("Outlook Guardian");
  display.display();
  return true;
}

void update_display() {
  static uint32_t shown_hash = 0;
  static bool dimmed = false;
  if (!display_found) {
    // Not connected, or not ready yet at startup: look for it now and then.
    static uint32_t probed_at_ms = 0;
    if (millis() - probed_at_ms < kDisplayProbeIntervalMs) {
      return;
    }
    probed_at_ms = millis();
    display_found = setup_display();
    if (!display_found) {
      return;
    }
    ESP_LOGI(__FILENAME__, "Display found");
    shown_hash = 0;
    dimmed = false;
  }
  display.clearDisplay();
  draw_network();
  draw_streams();
  display.drawFastHLine(0, 18, kDisplayWidth, SSD1306_WHITE);
  draw_latest_notification();

  // Sending a frame takes a few tens of milliseconds: do it only when the
  // picture has changed.
  uint32_t hash = 2166136261UL;
  const uint8_t* buffer = display.getBuffer();
  for (size_t i = 0; i < kDisplayWidth * kDisplayHeight / 8; i++) {
    hash = (hash ^ buffer[i]) * 16777619UL;
  }
  if (hash != shown_hash) {
    if (!display_answers()) {
      ESP_LOGW(__FILENAME__, "Display lost");
      display_found = false;
      return;
    }
    shown_hash = hash;
    display.display();
  }
  // Spare the OLED while no alarm is raised.
  if (dimmed != alarms.empty()) {
    dimmed = alarms.empty();
    if (dimmed) {
      display.ssd1306_command(SSD1306_SETCONTRAST);
      display.ssd1306_command(OLED_DIM_CONTRAST);
    } else {
      display.dim(false);
    }
  }
}

///////////////////////////////////////////////////////////////////////////////
// Signal K notifications

bool json_array_contains(JsonVariantConst array, const char* text) {
  for (JsonVariantConst item : array.as<JsonArrayConst>()) {
    if (item.as<String>() == text) {
      return true;
    }
  }
  return false;
}

String compose_sk_alarm_message(const String& path, Severity severity);

void handle_sk_notification(const String& path, JsonVariantConst value) {
  const Severity severity =
      outlook_guardian::signalk_state_severity(value["state"] | "");
  if (severity == Severity::kNone) {
    // Removed (null value), or back to "normal" or "nominal".
    clear_alarm(path);
    snoozed_offline.erase(path);
    return;
  }
  // `method` says how to indicate the alarm. Other devices acknowledge it
  // by emptying the list, and silence it by removing "sound" from it. Newer
  // servers also report these in `status`.
  const JsonVariantConst method = value["method"];
  const bool has_method = method.is<JsonArrayConst>();
  const bool acknowledged = (has_method && method.size() == 0) ||
                            (value["status"]["acknowledged"] | false);
  const bool silenced = value["status"]["silenced"] | false;
  const bool audible =
      (!has_method || json_array_contains(method, "sound")) && !silenced;
  String method_json;
  if (has_method) {
    serializeJson(method, method_json);
  }
  String message = value["message"] | "";
  message.trim();
  if (message.length() == 0) {
    // The message is optional, but the alarm must be heard all the same.
    message = compose_sk_alarm_message(path, severity);
  }
  raise_alarm(path, true, severity, message, audible, acknowledged,
              method_json, silenced);
}

// Subscribes to one of the configured notification paths, which may contain
// wildcards, and takes the notifications received on it.
class NotificationListener : public SKListener {
 public:
  NotificationListener(const String& path) : SKListener(path, 1000) {}

  bool matches(const String& path) const override {
    return outlook_guardian::glob_match(sk_path.c_str(), path.c_str());
  }

  void parse_value(const JsonObject& json) override {
    handle_sk_notification(json["path"].as<String>(), json["value"]);
  }
};

///////////////////////////////////////////////////////////////////////////////
// NMEA 2000 alerts

constexpr unsigned long kN2kAlertPgn = 126983L;
constexpr unsigned long kN2kAlertTextPgn = 126985L;
using outlook_guardian::kN2kAlertStateAcknowledged;
using outlook_guardian::kN2kAlertStateSilenced;
// How long to wait for the Alert Text of a newly raised alert before
// announcing it without a description.
constexpr uint32_t kN2kAlertTextWaitMs = 2000;
constexpr size_t kN2kMaxAlerts = 32;
// An Alert Text whose Alert has not shown up after this long is dropped, so
// that orphaned texts cannot fill the table and keep real alerts out.
constexpr uint32_t kN2kOrphanTextTimeoutMs = 30000;

struct N2kAlert {
  uint8_t type = 0;
  uint8_t category = 0;
  uint16_t id = 0;
  String text;
  String location;
  // Raised according to an Alert message; the text alone does not raise it.
  bool raised = false;
  uint32_t raised_at_ms = 0;
  // When either message was last received for this alert
  uint32_t updated_at_ms = 0;
  bool silenced = false;
  bool acknowledged = false;
};

std::map<String, N2kAlert> n2k_alerts;

// Whether the Signal K server is connected, as check_alarm_source() has last
// seen it, and since when it is, or is not
bool link_connected = false;
uint32_t link_changed_at_ms = 0;

// Both alert PGNs start with the same fields identifying the alert.
String parse_n2k_alert_header(const tN2kMsg& msg, int& index, uint8_t& type,
                              uint8_t& category, uint16_t& id) {
  const uint8_t type_and_category = msg.GetByte(index);
  type = type_and_category & 0x0f;
  category = type_and_category >> 4;
  const uint8_t system = msg.GetByte(index);
  const uint8_t subsystem = msg.GetByte(index);
  id = msg.Get2ByteUInt(index);
  const uint64_t source_name = msg.GetUInt64(index);
  const uint8_t instance = msg.GetByte(index);
  const uint8_t source_index = msg.GetByte(index);
  const uint8_t occurrence = msg.GetByte(index);
  return outlook_guardian::n2k_alert_key(system, subsystem, id, source_name,
                                        instance, source_index, occurrence)
      .c_str();
}

N2kAlert* find_n2k_alert(const String& key) {
  auto it = n2k_alerts.find(key);
  if (it != n2k_alerts.end()) {
    return &it->second;
  }
  if (n2k_alerts.size() >= kN2kMaxAlerts) {
    // Full: an orphaned text, never raised, gives its place to a new alert.
    auto orphan = n2k_alerts.end();
    for (auto candidate = n2k_alerts.begin(); candidate != n2k_alerts.end();
         ++candidate) {
      if (!candidate->second.raised) {
        orphan = candidate;
        break;
      }
    }
    if (orphan == n2k_alerts.end()) {
      ESP_LOGW(__FILENAME__, "NMEA 2000 alert table full: ignoring %s",
               key.c_str());
      return nullptr;
    }
    n2k_alerts.erase(orphan);
  }
  return &n2k_alerts[key];
}

String read_n2k_string(const tN2kMsg& msg, int& index) {
  char buffer[128] = "";
  size_t size = sizeof(buffer);
  msg.GetVarStr(size, buffer, index);
  String text{buffer};
  text.trim();
  return text;
}

Severity n2k_alert_severity(const N2kAlert& alert) {
  return outlook_guardian::n2k_alert_severity(alert.type);
}

// The words used to compose the NMEA 2000 alert sentences and the startup
// announcement, by language.
struct Phrases {
  const char* language;  // Two-letter prefix of the language code
  const char* emergency_alarm;
  const char* alarm;
  const char* warning;
  const char* caution;
  const char* alert;
  // Category, with the separator that joins it to the alert type.
  const char* navigational;
  const char* technical;
  // The category goes before the type, as in "Technical warning".
  bool category_first;
  const char* number;
  const char* active;
  // The connection to the server is lost, and what to add if alarms were raised
  const char* link_lost;
  const char* alarms_lost;
  const char* self_test;
};

const Phrases kPhrases[] = {
    {"en", "emergency alarm", "alarm", "warning", "caution", "alert",
     "Navigational ", "Technical ", true, "number", "active",
     "Connection to the Signal K server lost. Its alarms are not received.",
     "There were active alarms.", "Outlook Guardian, self-test."},
    {"it", "Allarme di emergenza", "Allarme", "Avviso", "Avviso di cautela",
     "Avviso", " di navigazione", " tecnico", false, "numero", "attivo",
     "Connessione al server Signal K persa. I suoi allarmi non vengono "
     "ricevuti.",
     "C'erano allarmi attivi.", "Outlook Guardian, prova audio."},
    {"de", "Notfallalarm", "Alarm", "Warnung", "Vorsicht", "Meldung",
     "Navigation, ", "Technik, ", true, "Nummer", "aktiv",
     "Verbindung zum Signal K Server verloren. Seine Alarme werden nicht "
     "empfangen.",
     "Es gab aktive Alarme.", "Outlook Guardian, Selbsttest."},
    {"es", "Alarma de emergencia", "Alarma", "Advertencia", "Precaución",
     "Alerta", " de navegación", " técnica", false, "número", "activo",
     "Conexión con el servidor Signal K perdida. No se reciben sus alarmas.",
     "Había alarmas activas.", "Outlook Guardian, prueba de audio."},
    {"fr", "Alarme d'urgence", "Alarme", "Avertissement", "Attention",
     "Alerte", " de navigation", " technique", false, "numéro", "actif",
     "Connexion au serveur Signal K perdue. Ses alarmes ne sont pas reçues.",
     "Des alarmes étaient actives.", "Outlook Guardian, test audio."},
};

// The phrases of the configured language, or the English ones.
const Phrases& phrases() {
  for (const Phrases& candidate : kPhrases) {
    if (config->language().startsWith(candidate.language)) {
      return candidate;
    }
  }
  return kPhrases[0];
}

// Announce a Signal K notification that has no message by its path, e.g.
// "Alarm. propulsion port oil pressure."
String compose_sk_alarm_message(const String& path, Severity severity) {
  const Phrases& words = phrases();
  const char* type = severity == Severity::kEmergency ? words.emergency_alarm
                     : severity == Severity::kAlarm   ? words.alarm
                     : severity == Severity::kWarn    ? words.warning
                                                      : words.alert;
  return String((outlook_guardian::capitalize(type) + ". " +
                 outlook_guardian::notification_words(path.c_str()) + ".")
                    .c_str());
}

// Compose the sentence to speak in the configured language, e.g.
// "Technical warning. Low oil pressure. Engine room."
String compose_n2k_alert_message(const N2kAlert& alert) {
  const Phrases& words = phrases();
  const char* type;
  switch (alert.type) {
    case outlook_guardian::kN2kAlertTypeEmergency:
      type = words.emergency_alarm;
      break;
    case outlook_guardian::kN2kAlertTypeAlarm:
      type = words.alarm;
      break;
    case outlook_guardian::kN2kAlertTypeWarning:
      type = words.warning;
      break;
    case outlook_guardian::kN2kAlertTypeCaution:
      type = words.caution;
      break;
    default:
      type = words.alert;
      break;
  }
  const char* category =
      alert.category == outlook_guardian::kN2kAlertCategoryNavigational
          ? words.navigational
      : alert.category == outlook_guardian::kN2kAlertCategoryTechnical
          ? words.technical
          : "";
  // In English the type word is lower case, to follow the category: give
  // it a capital when there is no category in front of it.
  String message = String(
      outlook_guardian::capitalize(words.category_first
                                       ? std::string(category) + type
                                       : std::string(type) + category)
          .c_str());
  if (alert.text.length() == 0) {
    return message + " " + words.number + " " + String(alert.id) + ".";
  }
  message += ". " + alert.text + ".";
  if (alert.location.length() > 0) {
    message += " " + alert.location + ".";
  }
  return message;
}

void handle_n2k_alert(const tN2kMsg& msg) {
  int index = 0;
  uint8_t type;
  uint8_t category;
  uint16_t id;
  const String key = parse_n2k_alert_header(msg, index, type, category, id);
  // Skip the status flags, the acknowledge source NAME, the trigger
  // condition, the threshold status and the priority.
  index += 11;
  const uint8_t state = msg.GetByte(index);

  if (!outlook_guardian::n2k_alert_state_raised(state)) {
    // Cleared: forget it so that it is announced again the next time.
    n2k_alerts.erase(key);
    clear_alarm(key);
    return;
  }
  N2kAlert* alert = find_n2k_alert(key);
  if (alert == nullptr) {
    return;
  }
  alert->type = type;
  alert->category = category;
  alert->id = id;
  alert->updated_at_ms = millis();
  alert->silenced = state == kN2kAlertStateSilenced;
  alert->acknowledged = state == kN2kAlertStateAcknowledged;
  if (!alert->raised) {
    alert->raised = true;
    alert->raised_at_ms = millis();
  }
}

void handle_n2k_alert_text(const tN2kMsg& msg) {
  int index = 0;
  uint8_t type;
  uint8_t category;
  uint16_t id;
  const String key = parse_n2k_alert_header(msg, index, type, category, id);
  msg.GetByte(index);  // Language ID
  N2kAlert* alert = find_n2k_alert(key);
  if (alert == nullptr) {
    return;
  }
  alert->type = type;
  alert->category = category;
  alert->id = id;
  alert->updated_at_ms = millis();
  alert->text = read_n2k_string(msg, index);
  alert->location = read_n2k_string(msg, index);
}

void handle_n2k_message(const tN2kMsg& msg) {
  n2k_message_received = true;
  n2k_message_at_ms = millis();
  // NMEA 2000 is the fallback: the Signal K server reports the alarms while
  // it is connected.
  if (signalk_connected()) {
    return;
  }
  if (msg.PGN == kN2kAlertPgn) {
    handle_n2k_alert(msg);
  } else if (msg.PGN == kN2kAlertTextPgn) {
    handle_n2k_alert_text(msg);
  }
}

// The alert and its text come in separate messages: raise the alarm once the
// text is known, or without it if the text does not show up in time. A text
// arriving after that changes the message, which is then spoken again.
void raise_n2k_alarms() {
  const uint32_t now = millis();
  for (auto it = n2k_alerts.begin(); it != n2k_alerts.end();) {
    if (!it->second.raised &&
        now - it->second.updated_at_ms > kN2kOrphanTextTimeoutMs) {
      it = n2k_alerts.erase(it);
    } else {
      ++it;
    }
  }
  for (auto& [key, alert] : n2k_alerts) {
    if (!sources->n2k_alert_enabled(alert.type, alert.category)) {
      alarms.erase(key);
      continue;
    }
    if (alert.raised &&
        (alert.text.length() > 0 ||
         now - alert.raised_at_ms > kN2kAlertTextWaitMs)) {
      raise_alarm(key, false, n2k_alert_severity(alert),
                  compose_n2k_alert_message(alert), !alert.silenced,
                  alert.acknowledged, "", alert.silenced);
    }
  }
}

///////////////////////////////////////////////////////////////////////////////

// Follow the Signal K server as it comes and goes. While it is not connected,
// its alarms are dropped, as they are no longer kept up to date, and the alerts
// of the NMEA 2000 bus are taken instead. The LED must not go off as if all
// were well, so this is an alarm of its own, as severe as the worst one lost.
void check_alarm_source() {
  static bool connected_before = false;
  static Severity lost_severity = Severity::kNone;
  static bool announced = false;
  const uint32_t now = millis();
  const bool connected = signalk_connected();
  if (connected != link_connected) {
    link_connected = connected;
    link_changed_at_ms = now;
    ESP_LOGI(__FILENAME__, "Alarms now come from %s",
             connected ? "Signal K" : "NMEA 2000");
    if (connected) {
      connected_before = true;
      announced = false;
      n2k_alerts.clear();
      // Those of the bus, and the one about the connection
      for (auto it = alarms.begin(); it != alarms.end();) {
        it = it->second.from_signalk ? ++it : alarms.erase(it);
      }
    } else {
      lost_severity = drop_signalk_alarms();
    }
  }
  if (connected) {
    // Without the guide, nothing else notes that the device is set up.
    if (!setup_guide_active) {
      config->set_setup_done();
    }
    return;
  }
  // The setup guide talks about the connection itself.
  announced = announced ||
              (!setup_guide_active &&
               outlook_guardian::link_loss_due(
                   connected_before, config->setup_done(),
                   lost_severity != Severity::kNone, now - link_changed_at_ms));
  if (announced) {
    String message = phrases().link_lost;
    if (lost_severity != Severity::kNone) {
      message += String(" ") + phrases().alarms_lost;
    }
    raise_alarm(kLinkAlarmKey, false, max(Severity::kWarn, lost_severity),
                message, true, false);
  }
}

// How long the device may fail to join the WiFi network before it opens its
// own access point, so that the web interface stays within reach.
constexpr uint32_t kAccessPointFallbackMs = 60000;
constexpr char kAccessPointFallbackPassword[] = "thisisfine";

// How long the infrastructure connection must have been back before the
// fallback access point is closed again.
constexpr uint32_t kAccessPointFallbackCloseMs = 60000;

// With the access point disabled in the WiFi settings, a wrong password or a
// network that is gone would lock the user out of the device. The fallback
// access point uses a well-known password, so it is closed again once the
// device has been back on the configured network for a minute and nobody is
// connected to it.
void check_access_point_fallback() {
  static uint32_t last_ok_ms = 0;
  static uint32_t connected_since_ms = 0;
  static bool fallback_open = false;
  const uint32_t now = millis();

  if (fallback_open) {
    if (!WiFi.isConnected()) {
      connected_since_ms = now;
      return;
    }
    if (now - connected_since_ms < kAccessPointFallbackCloseMs ||
        WiFi.softAPgetStationNum() > 0) {
      return;
    }
    ESP_LOGI(__FILENAME__, "WiFi connection is back: closing the access point");
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    fallback_open = false;
    last_ok_ms = now;
    return;
  }

  if (WiFi.isConnected() || (WiFi.getMode() & WIFI_MODE_AP)) {
    last_ok_ms = now;
    return;
  }
  if (now - last_ok_ms < kAccessPointFallbackMs) {
    return;
  }
  const String ssid = SensESPBaseApp::get_hostname();
  ESP_LOGW(__FILENAME__, "No WiFi connection: opening the access point %s",
           ssid.c_str());
  // The client keeps trying to join the configured network.
  WiFi.mode(WIFI_AP_STA);
  if (WiFi.softAP(ssid.c_str(), kAccessPointFallbackPassword)) {
    fallback_open = true;
    connected_since_ms = now;
  } else {
    ESP_LOGE(__FILENAME__, "Failed to start the access point");
    last_ok_ms = now;  // Try again after another full timeout
  }
}

///////////////////////////////////////////////////////////////////////////////
// Companion plugin: status and spoken messages over Signal K
//
// outlookGuardian.<id>.status   Published by the device: its state.
// outlookGuardian.<id>.message  Published by the device: what became of the
//   latest message. A PUT on this path speaks a message. The server routes a
//   PUT to the client that publishes the path, so the device publishes it as
//   soon as it is connected, and again with every status heartbeat.
// outlookGuardian.<id>.mute     Published by the device: the latest alarm muted
//   this way, and for how long. A PUT on this path mutes an alarm.
// outlookGuardian.<id>.alarms   Published by the device: all the raised alarms,
//   in pages.

static_assert(SENSESP_SK_WS_BUFFER_SIZE >= 4096,
              "The status and the messages do not fit the websocket buffer");

constexpr size_t kMaxMessages = 8;
constexpr size_t kMaxMessageBytes = 2000;
constexpr size_t kMaxMessageIdLength = 64;
constexpr uint32_t kStatusCheckIntervalMs = 1000;
// How often the status is sent even though it has not changed. The plugin
// takes a device not heard of for longer as offline.
constexpr uint32_t kStatusHeartbeatMs = 15000;
constexpr size_t kMaxStatusMessageLength = 200;
// What is published at the same time shares one websocket message, which is
// lost if it is larger than the buffer: leave room for the status.
constexpr size_t kMaxAlarmPageBytes = 1200;
constexpr uint32_t kAlarmPageIntervalMs = 1000;
// After a connection the server takes a moment to send the notifications. Until
// then the alarm table is empty, although the alarms are still raised.
constexpr uint32_t kAlarmListDelayMs = 5000;

struct SpokenMessage {
  String id;
  String language;
  String voice;
  int speed;
  float volume;
  // What is left to speak
  std::deque<String> pieces;
  bool started = false;
};

std::deque<SpokenMessage> messages;
SKOutputRawJson* status_output = nullptr;
SKOutputRawJson* message_output = nullptr;
String message_report = "{\"id\":null,\"state\":\"idle\"}";

// Tell what became of a message. The latest report is sent again when the
// server connection comes back.
void report_message(const String& id, const char* state,
                    const char* reason = nullptr) {
  JsonDocument report;
  report["id"] = id;
  report["state"] = state;
  if (reason != nullptr) {
    report["reason"] = reason;
  }
  message_report = "";
  serializeJson(report, message_report);
  ESP_LOGI(__FILENAME__, "Message %s", message_report.c_str());
  if (signalk_connected()) {
    message_output->set(message_report);
  }
}

// Queue a message. `value` is either the text, or an object with the `text`
// and, optionally, `id`, `language`, `voice`, `speed` and `volume`. What is
// left out is taken from the settings.
void receive_message(JsonVariantConst value) {
  String text;
  SpokenMessage message;
  message.language = config->language();
  message.voice = config->voice();
  message.speed = config->speed();
  message.volume = -1.0f;
  if (value.is<const char*>()) {
    text = value.as<String>();
  } else {
    text = value["text"] | "";
    message.id = String(value["id"] | "").substring(0, kMaxMessageIdLength);
    message.language = value["language"] | message.language;
    message.voice = value["voice"] | message.voice;
    message.speed =
        constrain(value["speed"] | message.speed, kMinSpeed, kMaxSpeed);
    if (value["volume"].is<float>()) {
      message.volume = constrain(value["volume"].as<float>(), 0, 100) / 100.0f;
    }
  }

  if (tts == nullptr) {
    report_message(message.id, "rejected", "no audio");
    return;
  }
  if (text.length() > kMaxMessageBytes) {
    report_message(message.id, "rejected", "text too long");
    return;
  }
  if (!picotts_has_language(message.language.c_str())) {
    report_message(message.id, "rejected", "unknown language");
    return;
  }
  if (!is_voice(message.voice)) {
    report_message(message.id, "rejected", "unknown voice");
    return;
  }
  if (messages.size() >= kMaxMessages) {
    report_message(message.id, "rejected", "queue full");
    return;
  }
  message.pieces = speech_pieces(text);
  if (message.pieces.empty()) {
    report_message(message.id, "rejected", "no text");
    return;
  }
  report_message(message.id, "queued");
  messages.push_back(std::move(message));
}

class MessageListener : public SKPutListener {
 public:
  MessageListener(const String& path) : SKPutListener(path) {}
  void parse_value(const JsonObject& put) override {
    receive_message(put["value"]);
  }
};

// Speak the messages, one piece at a time. Call after process_alarms(): an
// alarm that is due goes first, also in the middle of a message.
void process_messages() {
  if (messages.empty() || tts->is_speaking()) {
    return;
  }
  SpokenMessage& message = messages.front();
  if (message.pieces.empty()) {
    report_message(message.id, "spoken");
    messages.pop_front();
    return;
  }
  if (!message.started) {
    message.started = true;
    report_message(message.id, "speaking");
  }
  tts->say(GuardianConfig::markup(message.pieces.front(), message.voice,
                                  message.speed),
           message.language, message.volume);
  message.pieces.pop_front();
}

SKOutputRawJson* mute_output = nullptr;
SKOutputRawJson* alarms_output = nullptr;

const char* severity_state(Severity severity) {
  switch (severity) {
    case Severity::kEmergency:
      return "emergency";
    case Severity::kAlarm:
      return "alarm";
    case Severity::kWarn:
      return "warn";
    case Severity::kAlert:
      return "alert";
    default:
      return "normal";
  }
}

// Mute one alarm. `value` is the path of the notification, or an object with
// the `path` and, optionally, the `state` in which the user has seen it.
void receive_mute(JsonVariantConst value) {
  const bool is_text = value.is<const char*>();
  const String path = is_text ? value.as<String>() : value["path"] | "";
  const String state = is_text ? "" : value["state"] | "";
  JsonDocument report;
  report["path"] = path;
  report["seconds"] = 0;
  const auto it = alarms.find(path);
  if (it == alarms.end()) {
    report["reason"] = "the device has no such alarm";
  } else if (state.length() > 0 &&
             state != severity_state(it->second.severity)) {
    report["reason"] = "the alarm has just changed";
  } else if (!it->second.is_pending()) {
    report["reason"] = "the alarm is already quiet";
  } else {
    report["seconds"] = mute_alarm(it->first, it->second);
  }
  String text;
  serializeJson(report, text);
  ESP_LOGI(__FILENAME__, "Mute %s", text.c_str());
  mute_output->set(text);
}

class MuteListener : public SKPutListener {
 public:
  MuteListener(const String& path) : SKPutListener(path) {}
  void parse_value(const JsonObject& put) override {
    receive_mute(put["value"]);
  }
};

// Shorten a text for the status, between two characters rather than in the
// middle of one.
std::string shorten(const String& text) {
  const auto pieces =
      outlook_guardian::split_speech(text.c_str(), kMaxStatusMessageLength);
  return pieces.empty() ? std::string() : pieces.front();
}

void fill_notification(JsonObject json, bool from_signalk, const String& key,
                       Severity severity, const char* status,
                       const String& message, const SpokenText& announced) {
  json["source"] = from_signalk           ? "signalk"
                   : key == kLinkAlarmKey ? "device"
                                          : "n2k";
  json["key"] = key;
  json["state"] = severity_state(severity);
  json["status"] = status;
  json["message"] = shorten(message);
  // null tells the plugin that nothing has been spoken yet. Older firmware
  // leaves it out.
  json["spoken"] = nullptr;
  if (announced.text.length() > 0) {
    JsonObject spoken = json["spoken"].to<JsonObject>();
    spoken["text"] = shorten(announced.text);
    spoken["language"] = announced.language;
    spoken["translation"] = announced.translation;
    if (announced.reason.length() > 0) {
      spoken["reason"] = announced.reason;
    }
  }
}

void fill_status(JsonDocument& status) {
  status["name"] = SensESPBaseApp::get_hostname();
  status["ip"] = WiFi.localIP().toString();
  status["audio"] = audio_works();
  status["display"] = display_found;
  status["n2k"] = n2k_active();
  status["speaking"] = tts != nullptr && tts->is_speaking();
  status["queued"] = messages.size();

  JsonObject speech = status["speech"].to<JsonObject>();
  speech["language"] = config->language();
  speech["voice"] = config->voice();
  speech["speed"] = config->speed();
  speech["volume"] = config->volume_percent();
  // The error itself stays on the status page of the device: some servers
  // repeat a part of the API key in it.
  status["translation"] = !translation.configured ? "off"
                          : translation.failed    ? "failed"
                                                  : "on";
  JsonArray languages = status["languages"].to<JsonArray>();
  for (const String& language : config->languages()) {
    languages.add(language);
  }
  JsonArray voices = status["voices"].to<JsonArray>();
  for (const Voice& voice : kVoices) {
    voices.add(voice.name);
  }

  Severity severity = Severity::kNone;
  size_t pending = 0;
  for (const auto& [key, alarm] : alarms) {
    severity = max(severity, alarm.severity);
    pending += alarm.is_pending() ? 1 : 0;
  }
  JsonObject summary = status["alarms"].to<JsonObject>();
  summary["state"] = severity_state(severity);
  summary["raised"] = alarms.size();
  summary["pending"] = pending;
  summary["listed"] = true;  // See publish_alarms()

  if (latest_notification.received) {
    fill_notification(status["latest"].to<JsonObject>(),
                      latest_notification.from_signalk,
                      latest_notification.key, latest_notification.severity,
                      latest_notification_state(),
                      latest_notification.message,
                      latest_notification.announced);
  }
}

// Send the status when it has changed, and now and then when it has not.
void publish_status() {
  static bool was_connected = false;
  static uint32_t checked_at_ms = 0;
  static uint32_t sent_at_ms = 0;
  static uint32_t announced_at_ms = 0;
  static String sent;
  const uint32_t now = millis();
  const bool connected = signalk_connected();
  const bool reconnected = connected && !was_connected;
  was_connected = connected;
  if (!connected ||
      (!reconnected && now - checked_at_ms < kStatusCheckIntervalMs)) {
    return;
  }
  checked_at_ms = now;
  // The server routes a PUT to the client that has published the path. Publish
  // them again now and then: what is sent right after a connection may be lost.
  if (reconnected || now - announced_at_ms >= kStatusHeartbeatMs) {
    announced_at_ms = now;
    message_output->set(message_report);
    // Not the latest report: it would look as if the alarm were muted now.
    mute_output->set("{\"path\":null,\"seconds\":0}");
  }

  JsonDocument status;
  fill_status(status);
  String current;
  serializeJson(status, current);
  if (!reconnected && current == sent && now - sent_at_ms < kStatusHeartbeatMs) {
    return;
  }
  sent = current;
  sent_at_ms = now;
  // These change all the time and are only sent along.
  status["uptime"] = now / 1000;
  status["rssi"] = WiFi.RSSI();
  current = "";
  serializeJson(status, current);
  status_output->set(current);
}

// Send the list of the raised alarms when it has changed, and now and then when
// it has not. It may not fit one websocket message, so it goes out in pages,
// one at a time. A list is completed before a newer one is started, or alarms
// that keep changing would never let the last page out.
void publish_alarms() {
  static uint32_t disconnected_at_ms = 0;
  static uint32_t page_at_ms = 0;
  static uint32_t listed_at_ms = 0;
  static bool listed = false;  // Since the connection
  static uint32_t sequence = 0;
  static size_t next_page = 0;
  static std::vector<std::string> pages;
  static std::vector<std::string> sent;
  const uint32_t now = millis();
  if (!signalk_connected()) {
    disconnected_at_ms = now;
    listed = false;
    pages.clear();
    return;
  }
  if (now - disconnected_at_ms < kAlarmListDelayMs ||
      now - page_at_ms < kAlarmPageIntervalMs) {
    return;
  }
  page_at_ms = now;

  if (pages.empty()) {
    std::vector<std::string> items;
    for (const auto& [key, alarm] : alarms) {
      JsonDocument item;
      fill_notification(item.to<JsonObject>(), alarm.from_signalk, key,
                        alarm.severity, alarm_status(alarm), alarm.message,
                        alarm.announced);
      items.emplace_back();
      serializeJson(item, items.back());
    }
    // The web application learns from these what was said after all.
    for (const auto& [key, cleared] : cleared_alarms) {
      if (cleared.alarm.announced.text.length() == 0) {
        continue;
      }
      JsonDocument item;
      fill_notification(item.to<JsonObject>(), cleared.alarm.from_signalk, key,
                        cleared.alarm.severity, "CLEARED",
                        cleared.alarm.message, cleared.alarm.announced);
      items.emplace_back();
      serializeJson(item, items.back());
    }
    if (listed && items == sent && now - listed_at_ms < kStatusHeartbeatMs) {
      return;
    }
    pages = outlook_guardian::join_pages(items, kMaxAlarmPageBytes);
    sent = std::move(items);
    listed = true;
    listed_at_ms = now;
    next_page = 0;
    sequence++;
  }
  alarms_output->set(String("{\"seq\":") + sequence + ",\"page\":" + next_page +
                     ",\"pages\":" + pages.size() + ",\"alarms\":[" +
                     pages[next_page].c_str() + "]}");
  if (++next_page == pages.size()) {
    pages.clear();
  }
}

void setup_companion() {
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  const String base =
      String("outlookGuardian.") + outlook_guardian::device_id(mac).c_str();
  ESP_LOGI(__FILENAME__, "Signal K paths of this device: %s", base.c_str());
  status_output = new SKOutputRawJson(
      base + ".status", "",
      new SKMetadata("", "Outlook Guardian status",
                     "State of an Outlook Guardian device"));
  message_output = new SKOutputRawJson(
      base + ".message", "",
      new SKMetadata("", "Outlook Guardian message",
                     "PUT a text, or an object with a text and voice "
                     "parameters, to speak it",
                     "", -1.0, true));
  new MessageListener(base + ".message");
  mute_output = new SKOutputRawJson(
      base + ".mute", "",
      new SKMetadata("", "Outlook Guardian mute",
                     "PUT the path of a notification to mute it for the time "
                     "set on the device",
                     "", -1.0, true));
  new MuteListener(base + ".mute");
  alarms_output = new SKOutputRawJson(
      base + ".alarms", "",
      new SKMetadata("", "Outlook Guardian alarms",
                     "The alarms raised on an Outlook Guardian device"));
}

///////////////////////////////////////////////////////////////////////////////
// Voice-guided setup

outlook_guardian::SetupGuide setup_guide;
// What is left to speak of the current step, one sentence at a time.
std::deque<String> setup_guide_sentences;
// Version of the WiFi settings in use, i.e. those at startup
uint32_t setup_guide_wifi_version = 0;
// Failed attempts to join the WiFi network in a row, and why the last one
// failed. Set in the WiFi event task.
std::atomic<uint32_t> wifi_failures{0};
std::atomic<uint8_t> wifi_failure_reason{0};

constexpr uint32_t kSetupGuideCheckIntervalMs = 500;

void start_setup_guide() {
  const auto& wifi = sensesp_app->get_wifi_provisioner();
  if (wifi == nullptr || !config->setup_guide_enabled()) {
    return;
  }
  // Once set up, the guide speaks only if the WiFi settings are reset: a
  // network that is down for a while must not start it.
  if (config->setup_done() && wifi->is_client_configured()) {
    return;
  }
  setup_guide_active = true;
  setup_guide_wifi_version = wifi->settings_version();
  WiFi.onEvent(
      [](WiFiEvent_t event, WiFiEventInfo_t info) {
        const uint8_t reason = info.wifi_sta_disconnected.reason;
        if (outlook_guardian::is_wifi_failure(reason)) {
          wifi_failure_reason = reason;
          wifi_failures++;
        }
      },
      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.onEvent([](WiFiEvent_t event,
                  WiFiEventInfo_t info) { wifi_failures = 0; },
               ARDUINO_EVENT_WIFI_STA_GOT_IP);
}

outlook_guardian::SetupFacts setup_facts() {
  const auto& wifi = sensesp_app->get_wifi_provisioner();
  const auto sk_client = sensesp_app->get_ws_client();
  outlook_guardian::SetupFacts facts;
  facts.wifi_configured = wifi->is_client_configured();
  facts.settings_changed = wifi->settings_version() != setup_guide_wifi_version;
  facts.wifi_connected = WiFi.isConnected();
  facts.access_point_active = WiFi.getMode() & WIFI_MODE_AP;
  facts.access_point_joined =
      facts.access_point_active && WiFi.softAPgetStationNum() > 0;
  facts.wifi_problem =
      outlook_guardian::wifi_problem(wifi_failures, wifi_failure_reason);
  facts.server_found = sk_client->is_server_found();
  facts.access_pending = sk_client->is_access_request_pending();
  facts.server_connected = sk_client->is_connected();
  return facts;
}

outlook_guardian::SetupNames setup_names() {
  using Password = outlook_guardian::SetupNames::Password;
  outlook_guardian::SetupNames names;
  names.host = SensESPBaseApp::get_hostname().c_str();
  names.access_point = WiFi.softAPSSID().c_str();
  wifi_config_t access_point = {};
  if (esp_wifi_get_config(WIFI_IF_AP, &access_point) == ESP_OK) {
    const char* password =
        reinterpret_cast<const char*>(access_point.ap.password);
    names.password = access_point.ap.authmode == WIFI_AUTH_OPEN
                         ? Password::kNone
                     : strncmp(password, kAccessPointFallbackPassword,
                               sizeof(access_point.ap.password)) == 0
                         ? Password::kDefault
                         : Password::kOwn;
  }
  return names;
}

// Speak the setup guide while there is no alarm to speak. Call after
// process_alarms() and process_messages(), which go first.
void process_setup_guide() {
  const uint32_t now = millis();
  const bool speaking = tts != nullptr && tts->is_speaking();

  if (setup_guide_active) {
    static uint32_t checked_at_ms = 0;
    if (speaking || !setup_guide_sentences.empty()) {
      setup_guide.speaking(now);
    }
    if (now - checked_at_ms >= kSetupGuideCheckIntervalMs) {
      checked_at_ms = now;
      outlook_guardian::SetupPrompt prompt;
      if (setup_guide.update(setup_facts(), now, prompt)) {
        // What is left of the previous step does not matter any more.
        setup_guide_sentences.clear();
        for (const std::string& sentence : outlook_guardian::setup_sentences(
                 prompt,
                 outlook_guardian::setup_texts_for(config->language().c_str()),
                 setup_names())) {
          setup_guide_sentences.push_back(sentence.c_str());
        }
      }
      if (setup_guide.finished()) {
        ESP_LOGI(__FILENAME__, "The setup is complete");
        setup_guide_active = false;
        config->set_setup_done();
      }
    }
  }

  if (setup_guide_sentences.empty() || speaking) {
    return;
  }
  for (const auto& [key, alarm] : alarms) {
    if (alarm.is_pending()) {
      return;
    }
  }
  ESP_LOGI(__FILENAME__, "Setup guide: %s",
           setup_guide_sentences.front().c_str());
  say(setup_guide_sentences.front());
  setup_guide_sentences.pop_front();
}

uint32_t self_test_at_ms = 0;
bool self_test_requested = false;

// Speak the self-test when it is due or asked for, once there is nothing else
// to say. The device cannot tell whether the speaker works, but the crew can.
void process_self_test() {
  const uint32_t now = millis();
  if (tts == nullptr || tts->is_speaking() ||
      (!self_test_requested && !outlook_guardian::self_test_due(
                                   tts->is_failing(),
                                   config->self_test_interval_ms(),
                                   now - self_test_at_ms))) {
    return;
  }
  if (setup_guide_active || !messages.empty()) {
    return;
  }
  for (const auto& [key, alarm] : alarms) {
    if (alarm.is_pending()) {
      return;
    }
  }
  self_test_requested = false;
  self_test_at_ms = now;
  say(phrases().self_test);
}

// The buttons serve the alarms, if there is one to react to, or else the
// setup guide.
bool buttons_control_setup_guide() {
  if (!setup_guide_active) {
    return false;
  }
  for (const auto& [key, alarm] : alarms) {
    if (!alarm.is_acknowledged()) {
      return false;
    }
  }
  return true;
}

void on_acknowledge_button() {
  if (buttons_control_setup_guide()) {
    setup_guide.repeat();
  } else {
    bool answered = true;
    for (const auto& [key, alarm] : alarms) {
      answered = answered && alarm.is_acknowledged();
    }
    // With nothing to acknowledge, the button tests the voice.
    self_test_requested = answered;
    acknowledge_alarms();
  }
}

void on_snooze_button() {
  if (buttons_control_setup_guide()) {
    ESP_LOGI(__FILENAME__, "Setup guide stopped with the button");
    setup_guide_active = false;
    setup_guide_sentences.clear();
    setup_guide_sentences.push_back(
        outlook_guardian::setup_texts_for(config->language().c_str()).stopped);
  } else {
    snooze_alarms();
  }
}

// Call `on_press` when the push button wired between `pin` and ground is
// pressed.
void setup_button(uint8_t pin, void (*on_press)()) {
  auto* input = new DigitalInputChange(pin, INPUT_PULLUP, CHANGE);
  input->connect_to(new Debounce<bool>(20))
      ->connect_to(new LambdaConsumer<bool>([on_press](bool level) {
        if (level == LOW) {
          on_press();
        }
      }));
}

// How long the event loop may be stuck. Longer than anything it waits for.
constexpr uint32_t kLoopWatchdogMs = 15000;

// A factory reset formats the file system in the event loop, which takes
// longer than the watchdog allows.
class LoopWatchdogPause : public Resettable {
 public:
  LoopWatchdogPause() : Resettable(100) {}  // Before all the others
  void reset() override { disableLoopWDT(); }
};

// Restart the device if the event loop gets stuck: it receives, speaks and
// shows the alarms. The server sends those still raised again after that. By
// default the watchdog looks after the idle task of core 0 only.
void start_loop_watchdog() {
  esp_task_wdt_config_t watchdog = {};
  watchdog.timeout_ms = kLoopWatchdogMs;
  watchdog.idle_core_mask = 1 << 0;
  watchdog.trigger_panic = true;
  if (esp_task_wdt_reconfigure(&watchdog) != ESP_OK) {
    ESP_LOGE(__FILENAME__, "Failed to set up the watchdog");
  }
  new LoopWatchdogPause();
  enableLoopWDT();
}

void setup() {
  SetupLogging();

  // Create the global SensESPApp() object. The on-board RGB LED shows the
  // alarms instead of the system status.
  SensESPAppBuilder builder;
  alarm_led = std::make_shared<AlarmLed>(PIN_RGB_LED);
  sensesp_app = builder.set_hostname("outlook-guardian")
                    ->set_system_status_led(alarm_led)
                    ->get_app();

  // The display is optional: everything else works without it.
  Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN, 400000);
  display_found = setup_display();
  if (!display_found) {
    ESP_LOGW(__FILENAME__, "No display at I2C address 0x%02x",
             OLED_I2C_ADDRESS);
  }

  config = std::make_shared<GuardianConfig>("/Outlook Guardian/Speech");
  ConfigItem(config)
      ->set_title("Speech and alarms")
      ->set_description(
          "Language and voice of the spoken alarms, how they are repeated "
          "and muted, and the welcome message.");

  sources = std::make_shared<SourcesConfig>("/Outlook Guardian/Sources");
  ConfigItem(sources)
      ->set_title("Alarm sources")
      ->set_description(
          "The Signal K notification paths to subscribe to, and the NMEA "
          "2000 alerts to announce while the Signal K server is not "
          "connected. NMEA 2000 is not supported on the current board.")
      ->set_requires_restart(true);

  saved_mutes = std::make_shared<SavedMutes>("/Outlook Guardian/Mutes");

  setup_translation();

  amplifier = std::make_shared<MAX98357A>(
      MAX98357A_BCLK_PIN, MAX98357A_LRC_PIN, MAX98357A_DIN_PIN);
  if (amplifier->begin()) {
    tts = std::make_shared<PicoTTS>(amplifier, config->language(),
                                    config->volume());
    if (!tts->begin()) {
      ESP_LOGE(__FILENAME__, "Failed to start the speech synthesis");
      tts.reset();
    }
  } else {
    ESP_LOGE(__FILENAME__, "Failed to start the I2S output");
  }
  if (tts == nullptr) {
    // Without a voice the alarms still reach the LED and the display, but
    // the fault must not go unnoticed.
    alarm_led->set_fault(true);
  } else {
    config->on_change([]() { tts->set_volume(config->volume()); });
  }
  if (config->welcome_enabled()) {
    say(config->welcome_message().length() > 0
            ? config->welcome_message()
            : String("Signal K Outlook Guardian ") + phrases().active);
  }

  // The listeners live as long as the firmware runs.
  for (const String& path : sources->signalk_paths()) {
    ESP_LOGI(__FILENAME__, "Subscribing to %s", path.c_str());
    new NotificationListener(path);
  }

  nmea2000 = new tNMEA2000_esp32(static_cast<gpio_num_t>(N2K_CAN_TX_PIN),
                                 static_cast<gpio_num_t>(N2K_CAN_RX_PIN));
  nmea2000->SetMode(tNMEA2000::N2km_ListenOnly);
  nmea2000->EnableForward(false);
  nmea2000->SetMsgHandler(handle_n2k_message);
  nmea2000->Open();
  event_loop()->onRepeat(1, []() { nmea2000->ParseMessages(); });

  setup_button(ACK_BUTTON_PIN, on_acknowledge_button);
  setup_button(SNOOZE_BUTTON_PIN, on_snooze_button);
  setup_companion();
  start_setup_guide();

  event_loop()->onRepeat(100, []() {
    check_alarm_source();
    raise_n2k_alarms();
    process_translations();
    process_alarms();
    process_messages();
    saved_mutes->process();
    process_setup_guide();
    process_self_test();
    check_access_point_fallback();
    update_display();
    publish_status();
    publish_alarms();
  });

  start_loop_watchdog();
}

void loop() { event_loop()->tick(); }
