#include "aoo/aoo.hpp"
#include "aoo/aoo_pcm.h"
#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>

namespace
{

bool require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        return false;
    }
    return true;
}

void appendPaddedString(std::vector<char>& out, const char* s)
{
    const size_t len = std::strlen(s) + 1;
    out.insert(out.end(), s, s + len);
    while (out.size() % 4 != 0)
        out.push_back('\0');
}

void appendUInt32(std::vector<char>& out, uint32_t value)
{
    out.push_back(static_cast<char>((value >> 24) & 0xFF));
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>(value & 0xFF));
}

std::vector<char> makeBlobMessage(const char* address, const char* typeTags, bool includeSize, uint32_t blobSize)
{
    std::vector<char> out;
    appendPaddedString(out, address);
    appendPaddedString(out, typeTags);
    if (includeSize)
        appendUInt32(out, blobSize);
    return out;
}

bool expectMalformedBlob(const std::vector<char>& bytes, const char* label)
{
    try {
        osc::ReceivedPacket packet(bytes.data(), static_cast<osc::osc_bundle_element_size_t>(bytes.size()));
        osc::ReceivedMessage message(packet);
        std::cerr << "FAIL: " << label << " was accepted\n";
        return false;
    } catch (const osc::MalformedMessageException&) {
        return true;
    } catch (const osc::Exception& e) {
        std::cerr << "FAIL: " << label << " threw unexpected osc exception: " << e.what() << '\n';
        return false;
    }
}

bool testOscBlobBounds()
{
    bool ok = true;

    // Blob size field missing entirely (type tag ",b" present, only 8 bytes total).
    ok &= expectMalformedBlob(makeBlobMessage("/x", ",b", false, 0), "truncated blob must be rejected");

    // Blob size field present but advertised blob extends past end of message.
    ok &= expectMalformedBlob(makeBlobMessage("/x", ",b", true, 100), "oversized blob must be rejected");

    // Blob size that would overflow 32-bit RoundUp4 (wraps to 0 before fix).
    ok &= expectMalformedBlob(makeBlobMessage("/x", ",b", true, 0xFFFFFFFCu), "0xFFFFFFFC blob size overflow rejected");
    ok &= expectMalformedBlob(makeBlobMessage("/x", ",b", true, 0xFFFFFFFDu), "0xFFFFFFFD blob size overflow rejected");
    ok &= expectMalformedBlob(makeBlobMessage("/x", ",b", true, 0xFFFFFFFFu), "0xFFFFFFFF blob size overflow rejected");

    // Blob with a partial payload shorter than advertised.
    auto partial = makeBlobMessage("/x", ",b", true, 8);
    partial.insert(partial.end(), {1, 2, 3, 4});
    ok &= expectMalformedBlob(partial, "partially present blob payload must be rejected");

    // Leading integer argument followed by a malformed blob.
    {
        std::vector<char> bytes;
        appendPaddedString(bytes, "/x");
        appendPaddedString(bytes, ",ib");
        appendUInt32(bytes, 7);
        appendUInt32(bytes, 100);
        ok &= expectMalformedBlob(bytes, "blob after valid int argument must be rejected");
    }

    // A valid blob message must still parse and advance correctly.
    {
        char buf[64];
        osc::OutboundPacketStream stream(buf, sizeof(buf));
        const char payload[] = {1, 2, 3, 4, 5};
        stream << osc::BeginMessage("/x") << osc::Blob(payload, 5) << static_cast<int32_t>(42) << osc::EndMessage;

        osc::ReceivedPacket packet(stream.Data(), static_cast<osc::osc_bundle_element_size_t>(stream.Size()));
        osc::ReceivedMessage message(packet);
        ok &= require(message.ArgumentCount() == 2, "valid blob message argument count");

        auto it = message.ArgumentsBegin();
        const void* data = nullptr;
        osc::osc_bundle_element_size_t size = 0;
        it->AsBlob(data, size);
        ok &= require(size == 5 && data != nullptr && std::memcmp(data, payload, 5) == 0,
                      "valid blob data and size must be preserved");
        ++it;
        ok &= require(it->AsInt32() == 42, "argument after valid blob must still be readable");
    }

    // Malformed blob sent to the real sink entry point must be rejected without crashing.
    {
        aoo::isink::pointer sink(aoo::isink::create(10));
        sink->setup(48000, 64, 1);
        const auto bytes = makeBlobMessage("/aoo/sink/10/data", ",b", true, 0xFFFFFFFDu);
        int dummy = 0;
        const int32_t result = sink->handle_message(bytes.data(), static_cast<int32_t>(bytes.size()), &dummy, nullptr);
        ok &= require(result == 0, "aoo_sink_handle_message must reject malformed blob packet");
    }

    return ok;
}

int32_t parseExact(const char* bytes, size_t n, int32_t& type, int32_t& id)
{
    if (n == 0)
        return aoo_parse_pattern(bytes, 0, &type, &id);
    std::unique_ptr<char[]> buf(new char[n]);
    std::memcpy(buf.get(), bytes, n);
    return aoo_parse_pattern(buf.get(), static_cast<int32_t>(n), &type, &id);
}

bool expectParseZero(const char* bytes, size_t n, const char* message)
{
    int32_t type = 123;
    int32_t id = 456;
    const int32_t result = parseExact(bytes, n, type, id);
    if (!require(result == 0, message)) {
        std::cerr << "  (got offset " << result << " for n=" << n << ")\n";
        return false;
    }
    return true;
}

bool testParsePatternBounds()
{
    bool ok = true;

    // Prefixes must not trigger fixed-length memcmp() past the remaining bytes.
    ok &= expectParseZero("/aoo/src", 8, "/aoo/src with no remaining ID must fail safely");
    ok &= expectParseZero("/aoo/sink", 9, "/aoo/sink with no remaining ID must fail safely");
    ok &= expectParseZero("/aoo/src/", 9, "/aoo/src/ with 1 trailing byte must fail safely");
    ok &= expectParseZero("/aoo/sink/", 10, "/aoo/sink/ with 1 trailing byte must fail safely");
    ok &= expectParseZero("/aoo/s", 6, "/aoo/s partial prefix must fail safely");
    ok &= expectParseZero("/aoo", 4, "/aoo alone must fail safely");
    ok &= expectParseZero("/ao", 3, "partial domain must fail safely");

    // IDs must be NUL terminated inside the supplied length before sscanf()/logging.
    ok &= expectParseZero("/aoo/sink/12", 11, "unterminated numeric ID must fail safely");
    ok &= expectParseZero("/aoo/sink/x", 10, "unterminated bad ID must fail safely without log overread");
    ok &= expectParseZero("/aoo/sink/bad", 13, "unterminated longer bad ID must fail safely");
    ok &= expectParseZero("/aoo/src/1", 10, "unterminated source ID must fail safely");
    ok &= expectParseZero("/aoo/sink/12x", 13, "unterminated alphanumeric ID must fail safely");

    // Error logging path with NUL termination present must remain bounded and return 0.
    ok &= expectParseZero("/aoo/sink/bad\0", 14, "NUL terminated bad ID returns 0");

    // Non-AoO and unknown prefixes.
    ok &= expectParseZero("/abc\0", 5, "non-AoO address returns 0");
    ok &= expectParseZero("/aoo/other/1\0", 13, "unknown AoO prefix returns 0");

    // Valid messages must keep working.
    {
        int32_t type = -1;
        int32_t id = -2;
        int32_t result = parseExact("/d", 2, type, id);
        ok &= require(result == 2 && type == AOO_TYPE_SINK && id == AOO_ID_NONE, "compact data prefix parse preserved");
    }
    {
        int32_t type = -1;
        int32_t id = -2;
        int32_t result = parseExact("/aoo/sink/10/data", 18, type, id);
        ok &= require(result == 12 && type == AOO_TYPE_SINK && id == 10, "valid sink ID parse preserved");
    }
    {
        int32_t type = -1;
        int32_t id = -2;
        int32_t result = parseExact("/aoo/src/7/data", 16, type, id);
        ok &= require(result == 10 && type == AOO_TYPE_SOURCE && id == 7, "valid source ID parse preserved");
    }
    {
        int32_t type = -1;
        int32_t id = -2;
        int32_t result = parseExact("/aoo/sink/*/data", 17, type, id);
        ok &= require(result == 11 && type == AOO_TYPE_SINK && id == AOO_ID_WILDCARD, "wildcard sink parse preserved");
    }
    {
        int32_t type = -1;
        int32_t id = -2;
        const char withTrailing[] = "/aoo/sink/10/data\0extra";
        int32_t result = parseExact(withTrailing, 23, type, id);
        ok &= require(result == 12 && type == AOO_TYPE_SINK && id == 10,
                      "NUL inside buffer stops ID scan before trailing bytes");
    }
    {
        int32_t type = -1;
        int32_t id = -2;
        int32_t result = parseExact("/aoo/sink/0/data", 17, type, id);
        ok &= require(result == 11 && type == AOO_TYPE_SINK && id == 0, "zero sink ID parse preserved");
    }

    return ok;
}

} // namespace

int main()
{
    aoo_initialize();
    const bool ok = testOscBlobBounds() && testParsePatternBounds();
    aoo_terminate();
    if (!ok)
        return 1;
    std::cout << "PASS: aoo_osc_bounds_test\n";
    return 0;
}
