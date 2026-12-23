/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "xenia/base/memory.h"
#include "xenia/kernel/xam/avatar_assets.h"
#include "xenia/kernel/xam/avatar_award.h"
#include "xenia/kernel/xam/xdbf/gpd_info_title.h"

#include "third_party/catch/include/catch.hpp"

namespace {

using namespace xe::kernel::xam;
using namespace xe::kernel::xam::avatar_award;

constexpr uint32_t kTitle = 0x12345678;

// A made-up award: a hat, index 5.
AvatarAwardTableEntry MakeAward(uint8_t body_type, uint32_t flags = 0x8) {
  AvatarAwardTableEntry award = {};
  const uint8_t id[16] = {
      0x00, 0x00, 0x00, 0x40, 0x00, 0x05, 0xC1, uint8_t(0x90 | body_type),
      0xCF, 0x01, 0x02, 0x03, 0x12, 0x34, 0x56, 0x78};
  std::memcpy(award.asset_id, id, sizeof(id));
  award.image_id = 0x77;
  award.flags = flags;
  award.subcategory = 0x1F8;
  return award;
}

std::vector<uint8_t> ToVector(std::span<const uint8_t> data) {
  return {data.begin(), data.end()};
}

std::vector<uint8_t> MakeEntry(uint8_t body_type, bool earned,
                               uint32_t flags = 0x8) {
  GpdInfoTitle gpd(kTitle);
  const auto award = MakeAward(body_type, flags);
  gpd.AddAvatarAward(&award, u"Hat", u"You did it", u"Do it");
  auto* entry = gpd.GetAvatarAwardEntry(GpdKey(award.asset_id));
  if (earned) {
    entry->flags = AwardedFlags(award.flags, false);
    entry->unlock_time = 0x0102030405060708ull;
  }
  return ToVector(gpd.GetAvatarAwardData(GpdKey(award.asset_id)));
}

uint32_t Load(const uint8_t* p) { return xe::load_and_swap<uint32_t>(p); }

std::u16string LoadString(const uint8_t* p) {
  std::u16string string;
  while (const uint16_t c = xe::load_and_swap<uint16_t>(p)) {
    string.push_back(char16_t(c));
    p += 2;
  }
  return string;
}

TEST_CASE("Avatar award asset IDs", "[avatar_award]") {
  const auto award = MakeAward(2);
  REQUIRE(Slots(award.asset_id) == 0x40);
  REQUIRE(AwardIndex(award.asset_id) == 5);
  REQUIRE(Source(award.asset_id) == kSourceAward);
  REQUIRE(BodyType(award.asset_id) == 2);
  REQUIRE(TitleId(award.asset_id) == kTitle);
  REQUIRE(GpdKey(award.asset_id) == 0x1234567800050200ull);
}

TEST_CASE("Avatar awards are earned once", "[avatar_award]") {
  REQUIRE(CanAward(0x8));
  REQUIRE_FALSE(CanAward(AwardedFlags(0x8, false)));
  REQUIRE_FALSE(CanAward(0x40000));
  REQUIRE(AwardedFlags(0x8, false) == 0x120008);
  REQUIRE(AwardedFlags(0x8, true) == 0x130008);
  BodyCounts counts;
  counts.Add(1);
  counts.Add(2);
  counts.Add(3);
  REQUIRE(counts.all == 3);
  REQUIRE(counts.male == 2);
  REQUIRE(counts.female == 2);
}

TEST_CASE("Avatar awards in a title's GPD", "[avatar_award]") {
  GpdInfoTitle gpd(kTitle);
  const auto male = MakeAward(1);
  const auto female = MakeAward(2);
  gpd.AddAvatarAward(&male, u"Hat", u"You did it", u"Do it");
  gpd.AddAvatarAward(&female, u"Hat", u"You did it", u"Do it");
  REQUIRE(gpd.GetAvatarAwardIds().size() == 2);
  auto* entry = gpd.GetAvatarAwardEntry(GpdKey(male.asset_id));
  REQUIRE(entry);
  REQUIRE(entry->struct_size == 0x2C);
  REQUIRE(entry->image_id == 0x77);
  REQUIRE(entry->flags == 0x8);
  entry->flags = AwardedFlags(entry->flags, false);
  // The next start of the title leaves it earned.
  gpd.AddAvatarAward(&male, u"Hat", u"You did it", u"Do it");
  REQUIRE(gpd.GetAvatarAwardIds().size() == 2);
  // Written out and read back.
  GpdInfoTitle loaded(kTitle, gpd.Serialize());
  REQUIRE(loaded.GetAvatarAwardIds().size() == 2);
  entry = loaded.GetAvatarAwardEntry(GpdKey(male.asset_id));
  REQUIRE(entry);
  REQUIRE(entry->flags == 0x120008);
  REQUIRE(loaded.GetAvatarAwardEntry(GpdKey(female.asset_id))->flags == 0x8);
  REQUIRE(ToVector(loaded.GetAvatarAwardData(GpdKey(male.asset_id))) ==
          ToVector(gpd.GetAvatarAwardData(GpdKey(male.asset_id))));
}

TEST_CASE("Avatar award enumerator records", "[avatar_award]") {
  const std::vector<std::vector<uint8_t>> entries = {MakeEntry(1, true),
                                                     MakeEntry(2, false)};
  REQUIRE(RecordsSize(2, 0) == 104);
  REQUIRE(RecordsSize(2, 7) == 1032);

  SECTION("Without strings") {
    std::vector<uint8_t> buffer(104, 0xEE);
    const auto result = WriteRecords(buffer, 0x1000, 2, 0, 0, entries);
    REQUIRE(result.error == 0);
    REQUIRE(result.written == 2);
    REQUIRE(result.consumed == 2);
    REQUIRE(Load(&buffer[0]) == 5);
    REQUIRE(!std::memcmp(&buffer[4], MakeAward(1).asset_id, 16));
    REQUIRE(Load(&buffer[20]) == 0);
    REQUIRE(Load(&buffer[32]) == 0x77);
    // Earned offline: no time.
    REQUIRE(Load(&buffer[36]) == 0);
    REQUIRE(Load(&buffer[44]) == 0x120008);
    REQUIRE(Load(&buffer[48]) == 0x1F8);
    REQUIRE(Load(&buffer[52 + 44]) == 0x8);
  }

  SECTION("With strings") {
    std::vector<uint8_t> buffer(RecordsSize(2, 7), 0xEE);
    const auto result = WriteRecords(buffer, 0x1000, 2, 7, 0, entries);
    REQUIRE(result.written == 2);
    REQUIRE(LoadString(&buffer[Load(&buffer[20]) - 0x1000]) == u"Hat");
    REQUIRE(LoadString(&buffer[Load(&buffer[24]) - 0x1000]) == u"You did it");
    REQUIRE(LoadString(&buffer[Load(&buffer[52 + 28]) - 0x1000]) == u"Do it");
  }

  SECTION("The end and small buffers") {
    std::vector<uint8_t> buffer(104);
    REQUIRE(WriteRecords(buffer, 0, 2, 0, 1, entries).written == 1);
    REQUIRE(WriteRecords(buffer, 0, 2, 0, 2, entries).error == 18);
    REQUIRE(WriteRecords(buffer, 0, 3, 0, 0, entries).error == 122);
    REQUIRE(WriteRecords(buffer, 0, 2, 7, 0, entries).error == 122);
  }
}

TEST_CASE("Avatar awards in the item list", "[avatar_award]") {
  std::vector<uint8_t> record(kAvatarEnumRecordSize, 0xEE);
  InstalledItem item;
  item.installed = true;
  item.skeleton_mask = 3;
  const auto earned = MakeEntry(1, true);

  SECTION("The filter") {
    auto listed = [&](const std::vector<uint8_t>& entry, uint32_t slots,
                      uint8_t gender, uint32_t flags) {
      return WriteAwardEnumRecord(entry, slots, gender, flags, kTitle, u"Game",
                                  item, record.data());
    };
    REQUIRE(listed(earned, 0x1FFFFFF, 1, 1));
    REQUIRE_FALSE(listed(earned, 0x1FFFFFF, 2, 1));
    REQUIRE_FALSE(listed(earned, 0x8, 1, 1));
    REQUIRE(listed(MakeEntry(1, false), 0x40, 1, 1));
    REQUIRE_FALSE(listed(MakeEntry(1, false), 0x40, 1, kListEarnedOnly));
    REQUIRE(listed(earned, 0x40, 1, kListEarnedOnly));
  }

  SECTION("An earned one that is stored") {
    REQUIRE(WriteAwardEnumRecord(earned, 0x40, 1, 1, kTitle, u"Game", item,
                                 record.data()));
    REQUIRE(!std::memcmp(record.data(), MakeAward(1).asset_id, 16));
    REQUIRE(Load(&record[0x10]) == 0x40);
    REQUIRE(record[0x14] == 1);
    REQUIRE(Load(&record[0x18]) == 0x701);
    REQUIRE(Load(&record[0xC0]) == 0x1F8);
    REQUIRE(LoadString(&record[0xE4]) == u"Hat");
    REQUIRE(LoadString(&record[0x16C]) == u"You did it");
    REQUIRE(Load(&record[0x234]) == kTitle);
    REQUIRE(LoadString(&record[0x238]) == u"Game");
    REQUIRE(Load(&record[0x2B8]) == 0x01020304);
    REQUIRE(record[0x2C0] == 3);
  }

  SECTION("Ones still to earn") {
    REQUIRE(WriteAwardEnumRecord(MakeEntry(1, false), 0x40, 1, 1, kTitle,
                                 u"Game", {}, record.data()));
    REQUIRE(Load(&record[0x18]) == 0x101);
    REQUIRE(LoadString(&record[0x16C]) == u"Do it");
    REQUIRE(record[0x2C0] == 0);
    // Without the flag that shows it, it stays a secret.
    REQUIRE(WriteAwardEnumRecord(MakeEntry(1, false, 0), 0x40, 1, 1, kTitle,
                                 u"Game", {}, record.data()));
    REQUIRE(Load(&record[0x18]) == 0x901);
    REQUIRE(LoadString(&record[0x16C]).empty());
  }

  SECTION("Bought items") {
    auto id = MakeAward(3);
    item.subcategory = 0xC8;
    item.name = u"Shirt";
    item.skeleton_mask = 0;
    REQUIRE_FALSE(WriteStoredItemEnumRecord(id.asset_id, 0x40, 1, 1, item,
                                            record.data()));
    id.asset_id[6] = 0xC2;
    REQUIRE(WriteStoredItemEnumRecord(id.asset_id, 0x40, 1, 1, item,
                                      record.data()));
    REQUIRE(Load(&record[0x18]) == 0x401);
    REQUIRE(Load(&record[0xC0]) == 0xC8);
    REQUIRE(LoadString(&record[0xE4]) == u"Shirt");
    REQUIRE(record[0x2C0] == 1);
  }
}

}  // namespace
