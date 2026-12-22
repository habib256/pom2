// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtUdpEnvelope — how ADTPro's protocol sits in UDP datagrams. Pure: no
// socket here (AdtUdpLink.h has the host's, AdtGuestUdpBackend.h the one
// inside the emulated network).
//
// [C] ADTPro 2.1.0 client, `src/client/prodos/ethernet/uther.asm:71-86` @
//     3580637b: the client listens on UDP port 6502 and sends from port 6502
//     to port 6502 of the server it was configured with.
// [C] `ethproto.asm` @ 3580637b: a request is ONE datagram whose payload is
//     the serial protocol's bytes as they are (BUFBYTE fills from
//     `udp_outp + udp_data`, e.g. CDREQUEST :46-71, PUTACKBLK :343-375,
//     SENDWIDE :700-773 — a whole data packet, RLE and CRC, in one datagram).
//     The VSDrive drivers send their 5-byte request and, for a write, the
//     513 bytes that follow in a SECOND datagram
//     (`drive2/vuiidriveio.asm:142-182`): the bytes are a stream cut into
//     datagrams, not one message per datagram.
// [C] `ethproto.asm:872-875, 612` (UDPDISPATCH, RECVWIDE_REPLY): a reply is
//     one datagram; its FIRST byte is a packet number, the protocol's bytes
//     follow at offset 1. A datagram whose number equals the previous one's
//     is dropped as a duplicate. `vuiidriveio.asm:48,191` reads the number
//     and ignores it.
// [C] ADTPro 2.1.0 server, `src/org/adtpro/transport/UDPTransport.java` @
//     3580637b: `_packetNum` starts at 1 and is incremented before the first
//     byte of each datagram (:47, :156-161), so the first reply carries 2 and
//     the number wraps modulo 256; the reply goes to the address and port the
//     last datagram came from (:222-225, the one DatagramPacket reused);
//     buffers are 1500 bytes (:60-61) and what does not fit is not sent
//     (:153, :169).

#ifndef POM2_ADT_UDP_ENVELOPE_H
#define POM2_ADT_UDP_ENVELOPE_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2 {
namespace adtudp {

inline constexpr uint16_t    kPort = 6502;
/// The largest reply datagram, packet number included ([C] above).
inline constexpr std::size_t kMaxDatagram = 1500;

/// The reply datagrams' packet numbers: 2, 3, … 255, 0, 1, 2, …
class PacketNumber
{
public:
    uint8_t next() { return ++n_; }
    uint8_t last() const { return n_; }
private:
    uint8_t n_ = 1;
};

/// One reply datagram: `number`, then the bytes — cut at kMaxDatagram
/// (`truncated` then set). ADTPro drops the whole write that would overflow
/// (UDPTransport.java:153, :169); POM2 cuts at the byte — the reply is
/// corrupt either way.
inline std::vector<uint8_t> replyDatagram(uint8_t number, const uint8_t* bytes, std::size_t count,
                                          bool* truncated = nullptr)
{
    const bool cut = count > kMaxDatagram - 1;
    if (truncated) *truncated = cut;
    if (cut) count = kMaxDatagram - 1;
    std::vector<uint8_t> out;
    out.reserve(count + 1);
    out.push_back(number);
    out.insert(out.end(), bytes, bytes + count);
    return out;
}

/// An IPv4 address (host byte order) a server on a home network expects a
/// client from: loopback, RFC 1918, link-local. [B] RFC 1918 § 3, RFC 3927.
inline constexpr bool isPrivateAddress(uint32_t ip)
{
    return (ip >> 24) == 127 || (ip >> 24) == 10 || (ip >> 20) == 0xAC1 ||
           (ip >> 16) == 0xC0A8 || (ip >> 16) == 0xA9FE;
}

} // namespace adtudp
} // namespace pom2

#endif // POM2_ADT_UDP_ENVELOPE_H
