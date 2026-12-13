#ifndef SENSESP_NET_HTTP_STATIC_FILE_HANDLER_H_
#define SENSESP_NET_HTTP_STATIC_FILE_HANDLER_H_

// Arduino.h must come before esp_http_server.h: with newer ESP-IDF
// versions the latter pulls in lwIP, whose INADDR_NONE macro would otherwise
// break Arduino's `extern const IPAddress INADDR_NONE` in IPAddress.h.
#include <Arduino.h>
#include <esp_http_server.h>

#include "ArduinoJson.h"
#include "sensesp/net/http_server.h"
#include "static_file_data.h"

namespace sensesp {

/**
 * @brief Provide handlers for static web content.
 *
 */
void add_static_file_handlers(std::shared_ptr<HTTPServer> server);

}  // namespace sensesp

#endif  // SENSESP_NET_HTTP_STATIC_PAGE_HANDLER_H_
