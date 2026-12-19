#include <transport/FrameProtocol.h>

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace nanshe::transport;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void test(const std::string& scenario) {
    FrameBytes bytes{};
    FrameHeader decoded{};

    if (scenario == "round_trip") {
        require(encode_header(FrameType::Prompt, 73, bytes), "encode failed");
        require(decode_header(bytes, FrameType::Prompt, decoded) == FrameStatus::Ok, "decode failed");
        require(decoded.type == FrameType::Prompt && decoded.length == 73, "roundtrip changed data");
    } else if (scenario == "wire_layout") {
        require(encode_header(FrameType::Prompt, 0x00000301U, bytes), "encode failed");
        const FrameBytes expected{{'N','S','H','1',1,0,1,0,1,3,0,0}};
        require(bytes == expected, "wire order or magic changed");
    } else if (scenario == "unknown_type") {
        bytes.fill(0x7f);
        const FrameBytes original = bytes;
        require(!encode_header(static_cast<FrameType>(999), 0, bytes), "unknown type accepted");
        require(bytes == original, "failed encode modified output");
    } else if (scenario == "oversized_request") {
        require(!encode_header(FrameType::Prompt, MaxPromptBytes + 1, bytes), "oversize accepted");
        require(encode_header(FrameType::Prompt, 1, bytes), "baseline encode failed");
        bytes[8] = 0x01;
        bytes[9] = 0x04;
        require(decode_header(bytes, FrameType::Prompt, decoded) == FrameStatus::InvalidLength,
                "oversized request decoded");
    } else if (scenario == "oversized_reply") {
        require(!encode_header(FrameType::Response, MaxResponseBytes + 1, bytes), "oversize accepted");
        require(encode_header(FrameType::Response, 0, bytes), "baseline encode failed");
        bytes[10] = 1;
        bytes[8] = 1;
        require(decode_header(bytes, FrameType::Response, decoded) == FrameStatus::InvalidLength,
                "oversized response decoded");
    } else if (scenario == "boundary_request") {
        require(encode_header(FrameType::Prompt, MaxPromptBytes, bytes), "boundary rejected");
        require(decode_header(bytes, FrameType::Prompt, decoded) == FrameStatus::Ok, "decode boundary failed");
        require(decoded.length == MaxPromptBytes, "bad length");
    } else if (scenario == "boundary_reply") {
        require(encode_header(FrameType::Response, MaxResponseBytes, bytes), "boundary rejected");
        require(decode_header(bytes, FrameType::Response, decoded) == FrameStatus::Ok, "decode boundary failed");
        require(decoded.length == MaxResponseBytes, "bad length");
    } else if (scenario == "version_mismatch") {
        require(encode_header(FrameType::Prompt, 1, bytes), "encode failed");
        bytes[4] = 2;
        require(decode_header(bytes, FrameType::Prompt, decoded) == FrameStatus::UnsupportedVersion,
                "future version accepted");
    } else if (scenario == "magic_mismatch") {
        require(encode_header(FrameType::Prompt, 1, bytes), "encode failed");
        bytes[0] = 'X';
        require(decode_header(bytes, FrameType::Prompt, decoded) == FrameStatus::InvalidMagic,
                "invalid magic accepted");
    } else if (scenario == "type_mismatch") {
        require(encode_header(FrameType::Response, 1, bytes), "encode failed");
        require(decode_header(bytes, FrameType::Prompt, decoded) == FrameStatus::InvalidType,
                "reply accepted as prompt");
    } else if (scenario == "zero_length") {
        require(encode_header(FrameType::Prompt, 0, bytes), "zero frame encode failed");
        require(decode_header(bytes, FrameType::Prompt, decoded) == FrameStatus::Ok,
                "zero frame decode failed");
        require(decoded.length == 0, "zero length mutated");
    } else if (scenario == "output_unchanged_on_error") {
        decoded = {FrameType::Response, 123};
        bytes.fill(0);
        require(decode_header(bytes, FrameType::Prompt, decoded) != FrameStatus::Ok,
                "invalid header accepted");
        require(decoded.type == FrameType::Response && decoded.length == 123,
                "rejected header modified output");
    } else {
        throw std::invalid_argument("unknown test scenario");
    }
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        test(argv[1]);
        std::cout << "PASS: " << argv[1] << '\n';
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "FAIL: " << argv[1] << ": " << ex.what() << '\n';
        return 1;
    }
}
