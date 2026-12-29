/* Builds the upstream esp_picotts.c with run-time voice selection.
 *
 * Upstream embeds exactly one voice and refers to it through two array
 * symbols, ta_bin_start and sg_bin_start. Here those names are redefined to
 * dereference a pointer instead, so that upstream's declarations
 *
 *   extern const char ta_bin_start[] asm("_binary_picotts_ta_bin_start");
 *
 * turn into declarations of pointer variables, which are defined at the end
 * of this file and set by picotts_set_language(). This keeps the upstream
 * sources unmodified.
 *
 * In the same way, upstream's calls of pico_putTextUtf8() are redirected to
 * picotts_put_text(), which makes room in the engine when it is full, and
 * its task ends through picotts_task_ended(), which reports an error.
 */
#include "picotts_lang.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

#define ta_bin_start (*picotts_ta_selected)
#define sg_bin_start (*picotts_sg_selected)

#if defined(__has_include) && !__has_include("esp-picotts/esp_picotts.c")
#error "PicoTTS is missing: the lib/picotts/esp-picotts submodule is empty. Run: git submodule update --init"
#endif

#include "picoapi.h"

static pico_Status picotts_put_text(pico_Engine engine, const pico_Char *text,
  pico_Int16 size, pico_Int16 *processed);

static void picotts_task_ended(bool error, SemaphoreHandle_t lock);

#define pico_putTextUtf8 picotts_put_text
/* Used once upstream, at the end of the task, where `error` is a local. */
#pragma push_macro("xSemaphoreGive")
#undef xSemaphoreGive
#define xSemaphoreGive(lock) picotts_task_ended(error, lock)
#include "esp-picotts/esp_picotts.c"
#pragma pop_macro("xSemaphoreGive")
#undef pico_putTextUtf8

/* Upstream notifies an error after vTaskDelete(NULL), so never, and
 * picotts_shutdown() would then notify a task that is gone. Report the error
 * here and keep the task until the shutdown. Meanwhile discard the text, or
 * picotts_add() would block its caller.
 */
static void picotts_task_ended(bool error, SemaphoreHandle_t lock)
{
  if (error)
  {
    if (errorCb)
      errorCb();
    uint32_t flags = 0;
    while (!(flags & PICOTASK_EXIT))
    {
      uint8_t c;
      while (xQueueReceive(textQ, &c, 0) == pdPASS)
        ;
      if (xTaskNotifyWait(0, ~0, &flags, pdMS_TO_TICKS(20)) != pdPASS)
        flags = 0;
    }
  }
  xSemaphoreGive(lock);
}

#ifdef PICOTTS_FAULT_INJECTION
volatile bool picotts_inject_failure = false;
#endif

/* The engine takes in the text through a buffer of 260 bytes, which only
 * pico_getData() empties. Upstream gets the data after it has put all of the
 * text, so with a longer one it would retry forever, until the task watchdog
 * restarts the device. Synthesize what is in the buffer until there is room.
 */
static pico_Status picotts_put_text(pico_Engine engine, const pico_Char *text,
  pico_Int16 size, pico_Int16 *processed)
{
#ifdef PICOTTS_FAULT_INJECTION
  if (picotts_inject_failure)
  {
    picotts_inject_failure = false;
    return PICO_ERR_OTHER;
  }
#endif
  pico_Status status = pico_putTextUtf8(engine, text, size, processed);
  while (status == PICO_OK && *processed == 0 && size > 0)
  {
    int16_t outbuf[128];
    pico_Int16 bytes = 0, type = 0;
    const pico_Status step =
      pico_getData(engine, outbuf, sizeof(outbuf), &bytes, &type);
    if (bytes > 0)
      outputCb(outbuf, bytes / 2);
    if (step != PICO_STEP_BUSY && step != PICO_STEP_IDLE)
      return step;
    status = pico_putTextUtf8(engine, text, size, processed);
    if (step == PICO_STEP_IDLE && status == PICO_OK && *processed == 0)
      return PICO_ERR_OTHER;  // Nothing left to do, and still no room
  }
  return status;
}

#undef ta_bin_start
#undef sg_bin_start

#define PICOTTS_VOICE_DECL(id) \
  extern const char picotts_##id##_ta[]; \
  extern const char picotts_##id##_sg[];
#define PICOTTS_VOICE(lang, id) \
  { lang, picotts_##id##_ta, picotts_##id##_sg },

#ifdef PICOTTS_LANG_EN_GB
PICOTTS_VOICE_DECL(en_GB)
#endif
#ifdef PICOTTS_LANG_EN_US
PICOTTS_VOICE_DECL(en_US)
#endif
#ifdef PICOTTS_LANG_DE_DE
PICOTTS_VOICE_DECL(de_DE)
#endif
#ifdef PICOTTS_LANG_ES_ES
PICOTTS_VOICE_DECL(es_ES)
#endif
#ifdef PICOTTS_LANG_FR_FR
PICOTTS_VOICE_DECL(fr_FR)
#endif
#ifdef PICOTTS_LANG_IT_IT
PICOTTS_VOICE_DECL(it_IT)
#endif

static const struct {
  const char *language;
  const char *ta;
  const char *sg;
} voices[] = {
#ifdef PICOTTS_LANG_EN_GB
  PICOTTS_VOICE("en-GB", en_GB)
#endif
#ifdef PICOTTS_LANG_EN_US
  PICOTTS_VOICE("en-US", en_US)
#endif
#ifdef PICOTTS_LANG_DE_DE
  PICOTTS_VOICE("de-DE", de_DE)
#endif
#ifdef PICOTTS_LANG_ES_ES
  PICOTTS_VOICE("es-ES", es_ES)
#endif
#ifdef PICOTTS_LANG_FR_FR
  PICOTTS_VOICE("fr-FR", fr_FR)
#endif
#ifdef PICOTTS_LANG_IT_IT
  PICOTTS_VOICE("it-IT", it_IT)
#endif
};

const char (*picotts_ta_selected)[] = NULL;
const char (*picotts_sg_selected)[] = NULL;

bool picotts_has_language(const char *language)
{
  for (unsigned i = 0; i < sizeof(voices) / sizeof(voices[0]); ++i)
  {
    if (strcmp(voices[i].language, language) == 0)
    {
      return true;
    }
  }
  return false;
}

bool picotts_set_language(const char *language)
{
  for (unsigned i = 0; i < sizeof(voices) / sizeof(voices[0]); ++i)
  {
    if (strcmp(voices[i].language, language) == 0)
    {
      picotts_ta_selected = (const void *)voices[i].ta;
      picotts_sg_selected = (const void *)voices[i].sg;
      return true;
    }
  }
  ESP_LOGE(tag, "Language '%s' is not built in", language);
  return false;
}

// Select the default voice before app_main()/setup() runs.
__attribute__((constructor)) static void picotts_select_default(void)
{
  picotts_set_language(PICOTTS_DEFAULT_LANGUAGE);
}
