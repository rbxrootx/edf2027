#include "net_pad_logic.h"
#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

int main() {
  using namespace edf::net;
  assert(ParseToken("0123456789abcdef") == 0x0123456789abcdefULL);
  assert(!ParseToken("0000000000000000"));
  assert(!ParseToken("wrong"));
  std::array<uint8_t, kPacketBytes> bytes{};
  bytes[0] = 'E'; bytes[1] = 'D'; bytes[2] = 'F'; bytes[3] = 'P';
  bytes[4] = kPadProtocolVersion; bytes[5] = 1;
  bytes[8] = 7;
  bytes[12] = 0xef; bytes[13] = 0xcd; bytes[14] = 0xab; bytes[15] = 0x89;
  bytes[16] = 0x67; bytes[17] = 0x45; bytes[18] = 0x23; bytes[19] = 0x01;
  bytes[20] = 0x00; bytes[21] = 0x10;  // A
  bytes[22] = 128;
  bytes[24] = 0xfe; bytes[25] = 0xff;  // LX = -2
  const auto packet = DecodePacket(bytes, 0x0123456789abcdefULL);
  assert(packet && packet->sequence == 7 && packet->buttons == 0x1000);
  assert(packet->left_trigger == 128 && packet->lx == -2);
  assert(!DecodePacket(bytes, 1));
  assert(!DecodePacket(std::span(bytes.data(), bytes.size() - 1), 0x0123456789abcdefULL));
  bytes[5] = 2;
  assert(!DecodePacket(bytes, 0x0123456789abcdefULL));
  assert(IsNewerSequence(2, 1));
  assert(!IsNewerSequence(1, 1));
  assert(IsNewerSequence(0, 0xffffffffu));
  assert(!IsNewerSequence(1, 2));
}
