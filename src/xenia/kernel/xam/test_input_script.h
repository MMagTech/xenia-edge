/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_TEST_INPUT_SCRIPT_H_
#define XENIA_KERNEL_XAM_TEST_INPUT_SCRIPT_H_

#include <cstdint>
#include <memory>

#include "xenia/hid/input.h"

namespace xe {
namespace kernel {
namespace xam {

// For tests only: a controller played from a file (test_input_script). It
// stands in for user 0's controller in a title's own reads, so a title can be
// walked through its menus with nobody and no controller there. docs/
// kinect-testing.md describes the file.
class TestInputScript {
 public:
  // The scripted controller, if it answers this read: one is set, and the
  // read is a title's, of user 0 or of any user. Null otherwise, and always
  // when test_input_script is empty.
  static TestInputScript* For(uint32_t user_index, uint32_t flags);

  static void GetCapabilities(hid::X_INPUT_CAPABILITIES_EX* caps);
  // Returns false if there's no new keystroke.
  bool GetKeystroke(hid::X_INPUT_KEYSTROKE* keystroke);
  void GetState(hid::X_INPUT_STATE* state);

 private:
  struct Impl;

  TestInputScript();

  std::unique_ptr<Impl> impl_;
};

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_TEST_INPUT_SCRIPT_H_
