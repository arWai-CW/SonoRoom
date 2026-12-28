// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomTitle.h"

#include <cassert>
#include <iostream>
#include <string>

int main()
{
    using RoomTitle::sanitizeUtf8;
    using RoomTitle::displayTitle;

    assert(sanitizeUtf8("").empty());
    assert(sanitizeUtf8("   \t\r\n  ").empty());
    assert(sanitizeUtf8("  Studio\t\nA  ") == "Studio A");
    assert(sanitizeUtf8("Tonight's\x07 Rehearsal") == "Tonight's Rehearsal");

    // UTF-8 CJK preservation and trimming
    const std::string cjk = "  \xE4\xBB\x8A\xE6\x99\x9A\xE5\x9C\x98\xE7\xB7\xB4\xE5\xAE\xA4  "; // "  今晚團練室  "
    assert(sanitizeUtf8(cjk) == "\xE4\xBB\x8A\xE6\x99\x9A\xE5\x9C\x98\xE7\xB7\xB4\xE5\xAE\xA4");

    // Cap at 64 UTF-8 codepoints without splitting multi-byte sequences
    std::string longCjk;
    for (int i = 0; i < 80; ++i)
        longCjk += "\xE9\x9F\xB3"; // "音" (3 bytes)
    const auto capped = sanitizeUtf8(longCjk);
    assert(capped.size() == 64u * 3u);

    // Display title fallback logic
    assert(displayTitle("", "AB12CD34", "Room") == "Room AB12CD34");
    assert(displayTitle("   ", "AB12CD34", "Room") == "Room AB12CD34");
    assert(displayTitle("Studio B", "AB12CD34", "Room") == "Studio B");
    assert(displayTitle("", "", "SonoRoom") == "SonoRoom");

    std::cout << "test_room_title passed.\n";
    return 0;
}
