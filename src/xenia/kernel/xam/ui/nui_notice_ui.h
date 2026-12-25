/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Xenia Canary. All rights reserved.                          *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_UI_NUI_NOTICE_UI_H_
#define XENIA_KERNEL_XAM_UI_NUI_NOTICE_UI_H_

#include "xenia/ui/imgui_notification.h"

namespace xe {
namespace kernel {
namespace xam {
namespace ui {

// A notification in the look of the Kinect screens, as a painter for
// ImGuiNotification. Leaves it to the notification's own look with Kinect
// switched off.
bool DrawNuiNotice(ImGuiIO& io, const xe::ui::NotificationContent& content);

}  // namespace ui
}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_UI_NUI_NOTICE_UI_H_
