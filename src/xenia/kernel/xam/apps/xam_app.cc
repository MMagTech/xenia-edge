/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

// Kinect parts started by dcwestra (https://github.com/dcwestra/xenia-edge).

#include "xenia/kernel/xam/apps/xam_app.h"

#include <atomic>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

#include "xenia/base/cvar.h"
#include "xenia/base/logging.h"
#include "xenia/base/utf8.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/nui.h"
#include "xenia/kernel/nui/nui_data_store.h"
#include "xenia/kernel/nui/nui_hud.h"
#include "xenia/kernel/nui/nui_identity.h"
#include "xenia/kernel/xam/xam_content_device.h"
#include "xenia/kernel/xam/xam_private.h"
#include "xenia/kernel/xam/xam_state.h"
#include "xenia/kernel/xenumerator.h"

DECLARE_bool(allow_nui_initialization);
DECLARE_bool(kinect_guide_gesture);
DECLARE_string(media_type);

DEFINE_bool(kinect_test_match_nobody, false,
            "For tests only: whenever a Kinect title asks who a player's face "
            "is, answer nobody, as for a player the console doesn't know. For "
            "seeing the sign-in with a recording of someone who is known.",
            "Kernel");

/* Notes:
   - Messages ids that start with 0x00021xxx are UI calls
   - Messages ids that start with 0x00023xxx are used for the user profile
   - Messages ids that start with 0x0002Bxxx are used by the Kinect device
   usually for camera related functions
   - Messages ids that start with 0x0002Cxxx are used by the XamNuiIdentity
   functions
*/

namespace xe {
namespace kernel {
namespace xam {

// The stand-in for the Kinect Guide (xam_ui.cc).
bool xeXamNuiGuideIsOpen();
void xeXamNuiGuideClose();
// Writes the two players the tracker is to follow into the frame (xam_nui.cc).
void xeXamNuiChoosePlayers(uint8_t* frame, uint32_t engaged_id);

namespace apps {

XamApp::XamApp(KernelState* kernel_state) : App(kernel_state, 0xFE) {}

X_HRESULT XamApp::DispatchMessageSync(uint32_t message, uint32_t buffer_ptr,
                                      uint32_t buffer_length) {
  // NOTE: buffer_length may be zero or valid.
  auto buffer = memory_->TranslateVirtual(buffer_ptr);
  switch (message) {
    case 0x0002000E: {
      X_ENUMERATE_PARAM* data_ptr =
          reinterpret_cast<X_ENUMERATE_PARAM*>(buffer);

      XELOGD(
          "XEnumerateCrossTitle({:04X}, {:04X}, {:04X}, {:04X}, {}, {}, "
          "{:04X})",
          data_ptr->user_index.get(), data_ptr->flags.get(),
          data_ptr->private_enum_structure_ptr.get(),
          data_ptr->buffer_ptr.get(), data_ptr->buffer_size.get(),
          data_ptr->items_requested.get(), data_ptr->items_returned_ptr.get());

      if (!data_ptr->buffer_ptr || !data_ptr->private_enum_structure_ptr) {
        return X_E_INVALIDARG;
      }

      auto enum_struct =
          memory_->TranslateVirtual<X_KENUMERATOR_CONTENT_AGGREGATE*>(
              data_ptr->private_enum_structure_ptr);

      auto e = kernel_state_->object_table()->LookupObject<XEnumerator>(
          enum_struct->handle);

      if (!e) {
        return X_E_INVALIDARG;
      }

      assert_true(enum_struct->magic == kXObjSignature);

      // The enumerator writes the items as XCONTENT_DATA_INTERNAL.
      uint8_t* content_data_ptr =
          memory_->TranslateVirtual<uint8_t*>(data_ptr->buffer_ptr);

      assert_true(data_ptr->buffer_size == sizeof(XCONTENT_DATA_INTERNAL));

      std::memset(content_data_ptr, 0, data_ptr->buffer_size);

      uint32_t item_count = 0;
      X_RESULT result = e->WriteItems(content_data_ptr, data_ptr->buffer_size,
                                      &item_count, data_ptr->flags);

      result = X_HRESULT_FROM_WIN32(result);

      xe::be<uint32_t>* items_returned_ptr =
          memory_->TranslateVirtual<xe::be<uint32_t>*>(
              data_ptr->items_returned_ptr);

      *items_returned_ptr = item_count;

      return result;
    }
    case 0x00020021: {
      struct XContentQueryVolumeDeviceType {
        char root_name[64];
        xe::be<uint32_t> is_title_process;
        xe::be<DeviceType> device_type_ptr;
        xe::be<uint32_t> overlapped_ptr;
      }* data = reinterpret_cast<XContentQueryVolumeDeviceType*>(buffer);
      assert_true(buffer_length == sizeof(XContentQueryVolumeDeviceType));

      std::string target;
      if (!kernel_state_->file_system()->FindSymbolicLink(
              std::string(data->root_name) + ':', target)) {
        return X_E_INVALIDARG;
      }

      // The answer is where the volume lives, not the deployment type. A disc
      // rip installed to the HDD runs as a disc title from an HDD volume.
      // media_type picks the drive the launch volume reports.
      const bool on_package =
          xe::utf8::starts_with_case(target, "\\Device\\Package_");
      bool on_hdd = xe::utf8::starts_with_case(target, "\\Device\\Content\\");
      if (on_package ||
          xe::utf8::starts_with_case(target, "\\Device\\Cdrom0")) {
        on_hdd = cvars::media_type == "hdd" ||
                 (cvars::media_type != "odd" && on_package);
      }

      // A disc answers like any other root.
      if (!on_hdd) {
        return X_E_INVALIDARG;
      }

      xe::be<DeviceType>* device_type_ptr =
          memory_->TranslateVirtual<xe::be<DeviceType>*>(
              static_cast<uint32_t>(data->device_type_ptr.get()));
      *device_type_ptr = DeviceType::HDD;

      XELOGD("XContentQueryVolumeDeviceType('{}', {:08X}, {:08X}, {:08X})",
             data->root_name,
             static_cast<uint32_t>(data->is_title_process.get()),
             static_cast<uint32_t>(data->device_type_ptr.get()),
             static_cast<uint32_t>(data->overlapped_ptr.get()));

      return X_E_SUCCESS;
    }
    case 0x00021012: {
      uint32_t enabled = xe::load_and_swap<uint32_t>(buffer);
      XELOGD("XEnableGuestSignin: {}", enabled ? "true" : "false");
      return X_E_SUCCESS;
    }
    case 0x00022005: {
      struct XTITLE_GET_DEPLOYMENT_TYPE {
        xe::be<uint32_t> deployment_type_ptr;
        xe::be<uint32_t> overlapped_ptr;
      }* data = reinterpret_cast<XTITLE_GET_DEPLOYMENT_TYPE*>(buffer);
      assert_true(!buffer_length ||
                  buffer_length == sizeof(XTITLE_GET_DEPLOYMENT_TYPE));
      auto deployment_type = memory_->TranslateVirtual<xe::be<uint32_t>*>(
          data->deployment_type_ptr);
      *deployment_type = static_cast<uint32_t>(kernel_state_->deployment_type_);
      XELOGD("XTitleGetDeploymentType({:08X}, {:08X}",
             data->deployment_type_ptr.get(), data->overlapped_ptr.get());
      return X_E_SUCCESS;
    }
    case 0x0002A004:
    case 0x0002A005:
    case 0x0002A006:
    case 0x0002A007:
    case 0x0002A008:
    case 0x0002A009: {
      // The console's store for Kinect titles' identity (Kinect ID) runtime:
      // a blob and its version by name (0x2A004 writes, 0x2A005 reads,
      // 0x2A006 deletes) or by profile (0x2A007-0x2A009).
      if (!cvars::allow_nui_initialization || !buffer_ptr) {
        break;
      }
      struct X_NUI_DATA_REQUEST {
        // A profile's XUID, or a name's address in the upper half.
        xe::be<uint64_t> key;
        // To read, the address the version goes to.
        xe::be<uint64_t> version;
        xe::be<uint32_t> buffer_ptr;
        // To read, the address of the buffer's size, replaced with the data's.
        xe::be<uint32_t> size;
      };
      const auto* request =
          memory_->TranslateVirtual<const X_NUI_DATA_REQUEST*>(buffer_ptr);
      const bool named = message <= 0x0002A006;
      const nui::NuiDataStore::Kind kind =
          named ? nui::NuiDataStore::Kind::kNamed
                : nui::NuiDataStore::Kind::kProfileCache;
      std::string key;
      if (named) {
        const uint32_t name_ptr = uint32_t(request->key >> 32);
        if (!name_ptr) {
          return X_E_INVALIDARG;
        }
        key = memory_->TranslateVirtual<const char*>(name_ptr);
      } else {
        key = nui::NuiDataStore::ProfileKey(request->key);
      }
      nui::NuiDataStore* store = kernel_state_->nui_data_store();
      switch ((message - 0x0002A004) % 3) {
        case 0: {
          const uint32_t size = request->size;
          const uint8_t* data = request->buffer_ptr
                                    ? memory_->TranslateVirtual<const uint8_t*>(
                                          request->buffer_ptr)
                                    : nullptr;
          XELOGI("XamApp: NUI data {} written, version {:X}, {} bytes", key,
                 request->version.get(), size);
          const bool written =
              store->Write(kind, key, request->version, data, data ? size : 0);
          if (named && key == "NuiIdentity") {
            kernel_state_->nui_identity()->OnFacesSaved();
          }
          return written ? X_E_SUCCESS : X_E_FAIL;
        }
        case 1: {
          uint64_t version = 0;
          std::vector<uint8_t> data;
          store->Read(kind, key, version, data);
          if (const uint32_t version_ptr = uint32_t(request->version)) {
            xe::store_and_swap<uint64_t>(memory_->TranslateVirtual(version_ptr),
                                         version);
          }
          if (!request->size) {
            return X_E_INVALIDARG;
          }
          auto* size_ptr =
              memory_->TranslateVirtual<xe::be<uint32_t>*>(request->size);
          const uint32_t capacity = *size_ptr;
          *size_ptr = uint32_t(data.size());
          // A title's identity runtime reads its database and each profile's
          // face here before it compares a player with them, and says nothing
          // when it gives the player up: these lines show how far it came.
          // The first two hundred, then one in fifty.
          static std::atomic<uint32_t> reads = 0;
          if (const uint32_t count = ++reads; count <= 200 || !(count % 50)) {
            XELOGI(
                "XamApp: NUI data {} read, version {:X}, {} bytes, room for {}",
                key, version, data.size(), capacity);
          }
          if (request->buffer_ptr) {
            if (capacity < data.size()) {
              return X_E_INSUFFICIENT_BUFFER;
            }
            std::memcpy(memory_->TranslateVirtual(request->buffer_ptr),
                        data.data(), data.size());
          }
          return X_E_SUCCESS;
        }
        default:
          XELOGI("XamApp: NUI data {} deleted", key);
          store->Delete(kind, key);
          return X_E_SUCCESS;
      }
    }
    case 0x0002C00C: {
      // A service of Kinect titles' identity runtime: an operation on a
      // buffer. 0 and 1 copy what the NUI data store gave back and change
      // nothing in it: in xam 17559 (0x8180DE18) too they are a plain copy
      // (0x8172D590), with no key and no console ID. 2 looks up a tuning
      // setting by name.
      if (!cvars::allow_nui_initialization || !buffer_ptr) {
        break;
      }
      struct X_NUI_IDENTITY_SERVICE_REQUEST {
        xe::be<uint32_t> operation;
        xe::be<uint32_t> unknown_04;
        xe::be<uint64_t> parameter;
        xe::be<uint32_t> in_ptr;
        xe::be<uint32_t> in_size;
        xe::be<uint32_t> out_ptr;
        xe::be<uint32_t> out_size_ptr;
      };
      const auto* request =
          memory_->TranslateVirtual<const X_NUI_IDENTITY_SERVICE_REQUEST*>(
              buffer_ptr);
      switch (request->operation) {
        case 0:
        case 1: {
          if (!request->out_size_ptr || !request->in_size || !request->in_ptr) {
            return X_E_INVALIDARG;
          }
          auto* out_size = memory_->TranslateVirtual<xe::be<uint32_t>*>(
              request->out_size_ptr);
          const uint32_t capacity = *out_size;
          *out_size = request->in_size;
          // What was read above goes through here on its way to being
          // compared, first for its size and then for the data. The first
          // two hundred get a line, then one in fifty.
          static std::atomic<uint32_t> copies = 0;
          if (const uint32_t count = ++copies; count <= 200 || !(count % 50)) {
            XELOGI("XamApp: NUI identity service operation {}, {} bytes in, {}",
                   request->operation.get(), request->in_size.get(),
                   request->out_ptr ? fmt::format("room for {}", capacity)
                                    : std::string("size only"));
          }
          if (!request->out_ptr) {
            return X_E_SUCCESS;
          }
          if (capacity < request->in_size) {
            return X_E_INSUFFICIENT_BUFFER;
          }
          std::memmove(memory_->TranslateVirtual(request->out_ptr),
                       memory_->TranslateVirtual(request->in_ptr),
                       request->in_size);
          return X_E_SUCCESS;
        }
        case 2: {
          // A setting by name. xam 17559 (0x8180DB88) checks the name
          // ("Nui" and at most 0x13 bytes), empties the output buffer for its
          // whole capacity, then looks the name up in what Xbox Live sent, its
          // saved copy of that, and five face settings of its own
          // (0x8160DB9C). A console not on Live answers its own five as text,
          // and 0x80151802 for any other name (0x81699FD8); titles then use
          // their own defaults. The size word is left as it was either way.
          //
          // The face settings are distances between two face prints, lower
          // meaning more alike: up to which a face is surely, clearly or
          // maybe an enrolled player's, then the one up to which a player is
          // taken for the owner of a face saved with a profile. Only that
          // fourth number differs from what titles have built in (0.037 and
          // 0.038), so a console knows a profile's owner a little sooner.
          static constexpr struct {
            std::string_view name;
            std::string_view text;
          } kSettings[] = {
              {"NuiV1FaceLoRes", "0.0343,0.0397,0.042,0.039,0.037,0.001"},
              {"NuiV1FaceHiRes", "0.038,0.0397,0.042,0.039,0.038,0.001"},
              {"NuiV1UpFaceLoRes", "0.0343,0.0397,0.042,0.039,0.037,0.001"},
              {"NuiV1UpFaceHiRes", "0.038,0.0397,0.042,0.039,0.038,0.001"},
              {"NuiIdCfgVer", "2"},
          };
          if (!request->in_ptr || !request->in_size ||
              request->in_size > 0x13 || !request->out_ptr ||
              !request->out_size_ptr) {
            return X_E_INVALIDARG;
          }
          const char* name =
              memory_->TranslateVirtual<const char*>(request->in_ptr);
          if (std::strncmp(name, "Nui", 3) != 0) {
            return X_E_INVALIDARG;
          }
          const uint32_t capacity = xe::load_and_swap<uint32_t>(
              memory_->TranslateVirtual(request->out_size_ptr));
          uint8_t* out = memory_->TranslateVirtual(request->out_ptr);
          std::memset(out, 0, capacity);
          const std::string_view asked(name, strnlen(name, request->in_size));
          for (const auto& setting : kSettings) {
            if (asked != setting.name) {
              continue;
            }
            // The text and its end must fit.
            if (setting.text.size() >= capacity) {
              return X_E_INSUFFICIENT_BUFFER;
            }
            std::memcpy(out, setting.text.data(), setting.text.size());
            XELOGI("XamApp: NUI setting {} answered with the system's own",
                   setting.name);
            return X_E_SUCCESS;
          }
          return static_cast<X_HRESULT>(0x80151802);
        }
        default:
          XELOGW("XamApp: NUI identity service operation {} ({:X})",
                 request->operation.get(), request->parameter.get());
          return X_E_FAIL;
      }
    }
    case 0x0002C00D: {
      // A Kinect title's identity runtime asking which of its eight enrolled
      // players it sees. For each slot it sends four verdicts from comparing
      // the player with the slot's biometric data (4 where it couldn't tell)
      // and, when it puts 0x80000000 in the answer word, a score for each: a
      // distance, lower meaning more alike, -1 for none. This answers as xam
      // 17559 does (0x8180F3B0): with a slot, with 0xFFFFFFFE for someone it
      // doesn't know, or with 0xFFFFFFFD while it can't tell yet, counting
      // votes for each tracked player until the title says it's done looking.
      if (!cvars::allow_nui_initialization || !buffer_ptr) {
        break;
      }
      struct X_NUI_IDENTITY_MATCH_REQUEST {
        xe::be<uint32_t> buffer_ptr;
        xe::be<uint32_t> unknown_04;
        xe::be<uint64_t> parameter;
        xe::be<uint32_t> result_ptr;
        xe::be<uint32_t> buffer_size;
      };
      const auto* request =
          memory_->TranslateVirtual<const X_NUI_IDENTITY_MATCH_REQUEST*>(
              buffer_ptr);
      // The parameter gives the shape: 8 slots of 4 values each.
      if (request->parameter != 0x111148 || !request->buffer_ptr ||
          !request->result_ptr) {
        XELOGW(
            "XamApp: NUI identity match of parameter {:X}, size {:X} refused",
            request->parameter.get(), request->buffer_size.get());
        return X_E_INVALIDARG;
      }
      const uint8_t* match = memory_->TranslateVirtual(request->buffer_ptr);
      uint8_t* result = memory_->TranslateVirtual(request->result_ptr);
      // Without 0x80000000 in the answer word xam reads only the verdicts:
      // no scores, tracking ID or flags.
      const bool has_scores =
          xe::load_and_swap<uint32_t>(result) == 0x80000000u;
      const uint32_t match_size =
          has_scores ? uint32_t(request->buffer_size) : 0x80u;
      constexpr uint32_t kSlotCount = nui::NuiIdentity::kSlotCount;
      // Verdicts are 0 yes, 1 maybe, 2 no and 4 couldn't tell, and the third
      // one leads. A slot fits strongly when it's 3, or 0 with no other no;
      // it fits plainly when it's 1 and the second is yes with no other no.
      // Of the strong fits, the one at the shortest distance is the
      // closest, for the votes.
      uint32_t candidates = 0, strong = 0, clear = 0;
      uint32_t last_candidate = 0, last_strong = 0, last_clear = 0;
      uint32_t closest = nui::NuiIdentity::kAnswerNobody;
      float best_score = std::numeric_limits<float>::max();
      // Newer titles send the slots' flags too, at +0x108, and the tracking
      // ID at +0x100 whatever the answer word says.
      const bool full_buffer = request->buffer_size >= 0x128;
      std::string summary;
      for (uint32_t slot = 0; slot < kSlotCount; ++slot) {
        const uint8_t* verdicts = match + slot * 16;
        uint32_t a = xe::load_and_swap<uint32_t>(verdicts);
        uint32_t b = xe::load_and_swap<uint32_t>(verdicts + 4);
        const uint32_t c = xe::load_and_swap<uint32_t>(verdicts + 8);
        uint32_t d = xe::load_and_swap<uint32_t>(verdicts + 12);
        float score = -1.0f;
        if (has_scores) {
          score = xe::load_and_swap<float>(match + 0x80 + slot * 16 + 8);
        }
        summary +=
            fmt::format(" {}: {} {} {} {} {:.3f};", slot, a, b, c, d, score);
        // Couldn't tell (4) counts as maybe (1), and a no anywhere but in
        // the third verdict is kept in the second.
        a = a == 4 ? 1 : a;
        b = b == 4 ? 1 : b;
        d = d == 4 ? 1 : d;
        if (a == 2 || b == 2 || d == 2) {
          b = 2;
        }
        bool is_strong;
        if (c == 0 && b != 2) {
          is_strong = true;
        } else if (c == 1 && b == 0) {
          is_strong = false;
        } else if (c == 3) {
          is_strong = true;
        } else {
          continue;
        }
        ++candidates;
        last_candidate = slot;
        if (is_strong) {
          ++strong;
          last_strong = slot;
          if (score >= 0.0f && score < best_score) {
            best_score = score;
            closest = slot;
          }
        }
        if (b == 0) {
          ++clear;
          last_clear = slot;
        }
      }
      // The only fit; else the only strong one; else the only one whose
      // second verdict is yes with no other no.
      uint32_t answer = nui::NuiIdentity::kAnswerUndecided;
      if (!candidates) {
        answer = nui::NuiIdentity::kAnswerNobody;
      } else if (candidates == 1) {
        answer = last_candidate;
      } else if (strong == 1) {
        answer = last_strong;
      } else if (clear == 1) {
        answer = last_clear;
      }
      if (cvars::kinect_test_match_nobody) {
        answer = nui::NuiIdentity::kAnswerNobody;
      }
      const uint32_t tracking_id =
          match_size > 0x100 || full_buffer
              ? xe::load_and_swap<uint32_t>(match + 0x100)
              : 0;
      uint32_t flags = 0;
      bool from_votes = false;
      if (match_size > 0x100) {
        flags = xe::load_and_swap<uint32_t>(match + 0x104);
        answer = kernel_state_->nui_identity()->TallyMatch(
            tracking_id, flags, answer, closest, from_votes);
      }
      static uint32_t logged = 0;
      if (logged < 64 || answer < kSlotCount) {
        ++logged;
        XELOGI(
            "XamApp: NUI identity match for {:08X} (flags {:X}):{} answered "
            "{:X}{}",
            tracking_id, flags, summary, answer,
            from_votes ? " from votes" : "");
      }
      xe::store_and_swap<uint32_t>(result, answer);
      if (tracking_id) {
        kernel_state_->nui_identity()->OnMatchAnswered(tracking_id, answer);
      }
      return X_E_SUCCESS;
    }
    case 0x0002C001: {
      // A Kinect title's identity runtime finding someone it enrolled by
      // itself to have the face saved with a profile: {slot, unknown, u64
      // XUID}.
      if (!cvars::allow_nui_initialization) {
        break;
      }
      if (!buffer_ptr) {
        return X_E_INVALIDARG;
      }
      XELOGI("XamApp: NUI identity recognized slot {} as {:016X}",
             xe::load_and_swap<uint32_t>(buffer),
             xe::load_and_swap<uint64_t>(buffer + 8));
      return kernel_state_->nui_identity()->OnProfileRecognized(
          xe::load_and_swap<uint32_t>(buffer),
          xe::load_and_swap<uint64_t>(buffer + 8));
    }
    case 0x0002C003:
    case 0x0002C004: {
      // A Kinect title's identity runtime answering what the system asked of
      // it: 0x2C003 an enrollment, 0x2C004 an identification. {result,
      // tracking ID, enrollment slot, unknown, u64 unknown}.
      if (!cvars::allow_nui_initialization || !buffer_ptr) {
        break;
      }
      const uint32_t result = xe::load_and_swap<uint32_t>(buffer);
      const uint32_t tracking_id = xe::load_and_swap<uint32_t>(buffer + 4);
      const uint32_t slot = xe::load_and_swap<uint32_t>(buffer + 8);
      XELOGI(
          "XamApp: NUI identity {} result {:08X}, tracking ID {:X}, slot "
          "{}, {:08X} {:016X}",
          message == 0x0002C003 ? "enrollment" : "identification", result,
          tracking_id, slot, xe::load_and_swap<uint32_t>(buffer + 12),
          xe::load_and_swap<uint64_t>(buffer + 16));
      kernel_state_->nui_identity()->OnAnswer(message, result, tracking_id,
                                              slot);
      return X_E_SUCCESS;
    }
    case 0x0002B001: {
      // Games used in:
      // 42560819, 373307D9
      // Holds back the Kinect Guide gesture for that many ms.
      uint32_t ms_delay = xe::load_and_swap<uint32_t>(buffer);
      XELOGD("XNuiDelayUI({})", ms_delay);
      kernel_state_->nui_hud()->HoldBackGuideGesture(ms_delay);
      return X_E_SUCCESS;
    }
    case 0x0002B002: {
      // A Kinect title's skeleton frame, sent each frame (xam 17559
      // 0x816ACC68). xam looks for its Kinect Guide gesture in it, unless a
      // system screen other than a Kinect one is up; when the gesture is
      // held, it tells the title with 0x6001A, or closes the Kinect screen
      // that is up. While a system app is up the answer is 0x8301000B: the
      // system has the players. Every system screen is one, a message box too
      // (0x816C5508 claims the place with 0x816CAC60). On that answer the
      // title gets no frames and stops choosing who is tracked: its library
      // follows the two players xam writes into the frame (0x8198B1E8).
      if (!cvars::allow_nui_initialization) {
        break;
      }
      const bool guide_open = xeXamNuiGuideIsOpen();
      if (buffer_ptr) {
        const bool detect =
            cvars::kinect_guide_gesture &&
            (guide_open || !kernel_state_->xam_state()->IsTitleCovered());
        const auto gesture = kernel_state_->nui_hud()->OnSkeletonFrame(
            buffer, buffer_length, detect,
            (kernel_state_->nui()->GetInitFlags() & 0x200) != 0);
        xeXamNuiChoosePlayers(buffer,
                              kernel_state_->nui_hud()->cursor_tracking_id());
        if (gesture.progress > 0.0f) {
          kernel_state_->BroadcastNotification(
              kXNotificationSystemNUIUIApproach, 0);
        }
        if (gesture.seen) {
          XELOGI("Kinect: Guide gesture seen at frame {}, tracking ID {:X}{}",
                 gesture.frame, gesture.tracking_id,
                 guide_open ? ", closing the Kinect Guide"
                            : ", telling the title (0x6001A)");
          if (guide_open) {
            xeXamNuiGuideClose();
          } else {
            kernel_state_->BroadcastNotification(kXNotificationSystemNUIPause,
                                                 gesture.tracking_id);
          }
        }
      }
      // Not for the sign-in screen: a title can ask for that one while it is
      // still learning the player's face. On a console it keeps its frames
      // until the screen's program is loaded (0x816CD988 sets the flag,
      // 0x816CDD58 only asks for it), a time ours doesn't take.
      const XamState* xam_state = kernel_state_->xam_state();
      // Ours: with the hand put away for a controller the dashboard keeps its
      // frames under a screen of ours too, or it couldn't see the wave that
      // brings the hand back there.
      if (kernel_state_->nui()->AreHandsAway()) {
        return X_E_SUCCESS;
      }
      return guide_open || (xam_state->IsUIActive() &&
                            !xam_state->is_kinect_signin_present_.load())
                 ? X_HRESULT(0x8301000B)
                 : X_E_SUCCESS;
    }
    case 0x0002B003: {
      // Games used in:
      // 4D5309C9
      // It only receives buffer
      X_NUI_TITLE_INITIALIZE_DATA* args =
          reinterpret_cast<X_NUI_TITLE_INITIALIZE_DATA*>(buffer);
      XELOGD("XNuiTitleInitialize({:016X}, {:016X}, flags: 0x{:08X}), Stubbed",
             args->xam_version.get(), args->xtl_version.get(),
             args->flags.get());
      X_HRESULT result = X_E_FAIL;

      if (args->xam_version == 5) {
        kernel_state_->nui()->SetNUIVersion(uint64_t(args->xam_version), 0);
        kernel_state_->nui()->SetNUIVersion(uint64_t(args->xtl_version), 1);
        kernel_state_->nui()->SetInitFlags(uint32_t(args->flags));
        kernel_state_->nui()->BringHandsBack();
        // A title's NUI runtime sends this as it starts, before it streams or
        // reads the tilt; it's when the emulated sensor is started for the
        // title, which is when xam forgets the floor.
        NuiForgetFloor();
        if ((args->flags & 0x80000000) == 0) {
          XELOGD("Todo: write data to two pointers");
          result = X_E_SUCCESS;
        }
      }
      // Unless the title asks not to, xam opens the Troubleshooter when the
      // sensor's status lacks flag 1 or has 4 or 0x40 (xam 17559,
      // 0x816F9D7C). Here a sensor is either ready or not there, and with
      // the Kinect setting off (allow_nui_initialization) nothing is shown,
      // so a player who chose no Kinect isn't told of it at every start.
      if ((args->flags & 0x40000000) == 0 &&
          kernel_state_->nui()->NuiInitialized() &&
          !(NuiDeviceStatusFlags(true) & 0x1)) {
        ShowNuiSensorTroubleshooter();
      }

      return result;
    }
    case 0x0002B004: {
      // Games used in:
      // Emerald Dashboard, Forza Horizon 2
      // Called with no buffer

      kernel_state_->nui()->SetNUIVersion(0, 0);
      kernel_state_->nui()->SetNUIVersion(0, 1);
      kernel_state_->nui()->SetInitFlags(0);
      kernel_state_->nui()->SetTiltCallback(0);
      // As xam 17559 does (0x8180DB68).
      kernel_state_->nui_identity()->SetHandler(0);

      XELOGD("XNuiTitleShutdown stubbed");
      return X_E_SUCCESS;
    }
    case 0x0002C009: {
      // Registers (non-zero) or removes (zero) a Kinect identity callback.
      // TODO(knuckleslee): Invoke the callback for identity notifications.
      if (!buffer_ptr) {
        return X_E_INVALIDARG;
      }
      XELOGD("XamApp: Kinect identity callback {:08X}",
             xe::load_and_swap<uint32_t>(buffer));
      kernel_state_->nui_identity()->SetHandler(
          xe::load_and_swap<uint32_t>(buffer));
      return X_E_SUCCESS;
    }
    // Causes dashboard to correctly process language/region change. It does not
    // contain any buffer.
    case 0x8000000D: {
      const bool is_pc_enabled =
          (kernel_state_->xconfig()->ReadSetting<uint8_t>(
               XCONFIG_USER_CATEGORY, XCONFIG_USER_PC_FLAGS) &
           X_PC_FLAGS::PCEnabled) != 0;

      return is_pc_enabled ? X_E_ACCESS_DENIED : X_E_SUCCESS;
    }
  }
  XELOGE(
      "Unimplemented XAM message app={:08X}, msg={:08X}, arg1={:08X}, "
      "arg2={:08X}",
      app_id(), message, buffer_ptr, buffer_length);
  return X_E_FAIL;
}

}  // namespace apps
}  // namespace xam
}  // namespace kernel
}  // namespace xe
