/**
 * @file ws_reassembler_test.cpp
 * @brief Host unit tests for the reassembly of received WebSocket frames
 *        (signalk_ws_reassembler.h).
 *
 * Runs on the `native` env (no Arduino / esp_websocket_client):
 *   pio test -e native -f native/test_ws_reassembler
 */

#include <unity.h>

#include "sensesp/signalk/signalk_ws_reassembler.h"

using namespace sensesp;

void setUp(void) {}
void tearDown(void) {}

void test_whole_frame(void) {
  WSFrameReassembler reassembler(10);
  TEST_ASSERT_TRUE(reassembler.add("{\"a\":1}", 7, 0, 7));
  TEST_ASSERT_EQUAL_STRING("{\"a\":1}", reassembler.frame().c_str());
  // The next one starts afresh.
  TEST_ASSERT_TRUE(reassembler.add("{}", 2, 0, 2));
  TEST_ASSERT_EQUAL_STRING("{}", reassembler.frame().c_str());
}

void test_frame_in_pieces(void) {
  WSFrameReassembler reassembler(10);
  TEST_ASSERT_FALSE(reassembler.add("{\"a", 3, 0, 7));
  TEST_ASSERT_FALSE(reassembler.add("\":", 2, 3, 7));
  TEST_ASSERT_TRUE(reassembler.add("1}", 2, 5, 7));
  TEST_ASSERT_EQUAL_STRING("{\"a\":1}", reassembler.frame().c_str());
}

// The connection was lost in the middle of a frame.
void test_unfinished_frame_is_forgotten(void) {
  WSFrameReassembler reassembler(10);
  TEST_ASSERT_FALSE(reassembler.add("{\"a", 3, 0, 7));
  TEST_ASSERT_TRUE(reassembler.add("{}", 2, 0, 2));
  TEST_ASSERT_EQUAL_STRING("{}", reassembler.frame().c_str());
}

void test_missing_piece(void) {
  WSFrameReassembler reassembler(10);
  TEST_ASSERT_FALSE(reassembler.add("{\"a", 3, 0, 7));
  TEST_ASSERT_FALSE(reassembler.add("1}", 2, 5, 7));
}

void test_size_limit(void) {
  WSFrameReassembler reassembler(4);
  TEST_ASSERT_TRUE(reassembler.add("1234", 4, 0, 4));
  TEST_ASSERT_FALSE(reassembler.add("1234", 4, 0, 5));
  TEST_ASSERT_FALSE(reassembler.add("5", 1, 4, 5));
  TEST_ASSERT_TRUE(reassembler.add("12", 2, 0, 2));
}

void test_more_than_announced(void) {
  WSFrameReassembler reassembler(10);
  TEST_ASSERT_FALSE(reassembler.add("123", 3, 0, 2));
  TEST_ASSERT_FALSE(reassembler.add("", 0, 0, 0));
}

int main(int argc, char** argv) {
  UNITY_BEGIN();
  RUN_TEST(test_whole_frame);
  RUN_TEST(test_frame_in_pieces);
  RUN_TEST(test_unfinished_frame_is_forgotten);
  RUN_TEST(test_missing_piece);
  RUN_TEST(test_size_limit);
  RUN_TEST(test_more_than_announced);
  return UNITY_END();
}
