#ifndef SENSESP_SRC_SENSESP_SIGNALK_SIGNALK_WS_REASSEMBLER_H_
#define SENSESP_SRC_SENSESP_SIGNALK_SIGNALK_WS_REASSEMBLER_H_

#include <cstddef>
#include <string>

namespace sensesp {

/**
 * @brief Puts the pieces of a received WebSocket frame back together.
 *
 * esp_websocket_client reports a frame in as many data events as it took to
 * read it from the network: also a frame smaller than its buffer comes in
 * pieces when the frame is spread over two TCP segments, as in the burst of
 * deltas that follows a subscription. A piece on its own is not valid JSON, so
 * without this the whole message would be lost.
 *
 * Pure and dependency-free (no Arduino, no esp_websocket_client) so it can be
 * unit-tested on the host.
 */
class WSFrameReassembler {
 public:
  explicit WSFrameReassembler(size_t max_size) : max_size_{max_size} {}

  /**
   * @brief Add a piece of a frame.
   *
   * @param data The piece
   * @param length Its length
   * @param offset Its position in the frame
   * @param frame_length The length of the whole frame
   * @return true if the frame is complete, and in frame()
   *
   * A frame longer than the maximum size is skipped, and so is what is left of
   * a frame of which a piece is missing.
   */
  bool add(const char* data, size_t length, size_t offset,
           size_t frame_length) {
    if (offset == 0) {
      frame_.clear();
    }
    if (length == 0 || frame_length > max_size_ || offset != frame_.size() ||
        length > frame_length - offset) {
      return false;
    }
    frame_.append(data, length);
    return frame_.size() == frame_length;
  }

  const std::string& frame() const { return frame_; }

 private:
  size_t max_size_;
  std::string frame_;
};

}  // namespace sensesp

#endif  // SENSESP_SRC_SENSESP_SIGNALK_SIGNALK_WS_REASSEMBLER_H_
