/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2019 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_KERNEL_XAM_XAM_PRIVATE_H_
#define XENIA_KERNEL_XAM_XAM_PRIVATE_H_

#include <filesystem>
#include <string>
#include <string_view>

#include "xenia/cpu/export_resolver.h"
#include "xenia/kernel/xam/xam_ordinals.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
class XModule;
namespace xam {

xe::cpu::Export* RegisterExport_xam(xe::cpu::Export* export_entry);

// What XamGetLanguage returns, or XGetLanguage without
// |extended_languages_support|.
XLanguage xeGetLanguage(bool extended_languages_support);

// XamLoaderLaunchTitleEx, which doesn't return.
void LaunchTitle(std::string path, std::string_view d_drive_path,
                 uint32_t flags);
// Launches the title at |host_path| on the host, from its default module.
// Doesn't return.
void LaunchHostTitle(const std::filesystem::path& host_path, uint32_t flags);

// Whether the player's system files hold the Avatar Editor.
bool AvatarEditorInstalled();
// Starts it for the user in place of the running title, as
// XamLaunchAvatarEditor does, from a thread that isn't the title's. False if it
// can't be started.
bool LaunchAvatarEditorFromHost(uint32_t user_index);

// The dashboard's add-ons the console's Kinect Tuner opens:
// dash.NuiTroubleshooter.lex (the background noise test) and
// dash.FieldCalibration.lex (the calibration card). Whether the player's
// system files hold the dashboard and the add-on named.
bool DashboardAddOnInstalled(std::string_view name);
// Opens the add-on the way the console's Tuner does: launch data of kind 0x3F
// naming it, handed to the running dashboard with notification 0x80040016,
// else the dashboard started with it.
void OpenDashboardAddOn(uint32_t user_index, std::string_view name);

// Loads the XUI string table |file_name| names in |module|'s |section|
// package, or the section itself without a name, as XuiLoadStringTableFromFile
// does.
X_HRESULT LoadXuiStringTable(XModule& module, std::string_view section,
                             std::string_view file_name, uint32_t* table_ptr);
// The string at |index| in a table LoadXuiStringTable loaded, or 0.
uint32_t LookupXuiStringTable(uint32_t table, uint32_t index);

// The Kinect Tuner's floor and tilt step (xam_nui.cc), which
// XamShowNuiTroubleshooterUI runs in place of the console's Tuner screens.
enum class TunerStepOutcome {
  kSaved,
  // The title's tilt engine's report said it failed, or the motor couldn't
  // be read.
  kFailed,
  // The title's tilt engine refused the request, as it does while it is
  // tilting by itself.
  kRefused,
  // The camera is less than 0.6 m above the floor.
  kTooLow,
  // No report within 45 s.
  kTimedOut,
};
struct TunerStepResult {
  TunerStepOutcome outcome = TunerStepOutcome::kFailed;
  // The motor's angle saved, in degrees.
  int32_t angle = 0;
};
// Whether the step can run, on a guest thread: a Kinect with its motor, and a
// title whose NUI runtime registered its tilt engine. From any thread.
bool xeXamNuiCanRunTunerStep();
// Runs the step on the calling guest thread and saves console setting 7/9 on
// success; it blocks until the title's engine reports, or for 45 s.
TunerStepResult xeXamNuiRunTunerStep();
// Has xam forget the floor, as it does when it starts the Kinect sensor:
// titles see kNuiTiltFloorForgotten in the tilt status until they remember
// one with reset.
void NuiForgetFloor();

// The flags XamNuiGetDeviceStatus gives: 1 present, 2 ready. With |look|
// the host's Kinect is opened if it hasn't been yet; without it a sensor not
// looked for yet counts as there.
uint32_t NuiDeviceStatusFlags(bool look);
// The Kinect Troubleshooter xam opens by itself when a title starts its
// Kinect runtime with the sensor not ready. The title goes on behind it.
void ShowNuiSensorTroubleshooter();

// Registration functions, one per file.
#define XE_MODULE_EXPORT_GROUP(m, n)                                  \
  void Register##n##Exports(xe::cpu::ExportResolver* export_resolver, \
                            KernelState* kernel_state);
#include "xam_module_export_groups.inc"
#undef XE_MODULE_EXPORT_GROUP

}  // namespace xam
}  // namespace kernel
}  // namespace xe

#endif  // XENIA_KERNEL_XAM_XAM_PRIVATE_H_
