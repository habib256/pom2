// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtGuestUdpBackend.h"

#include "Logger.h"
#include "NatPacket.h"

#include <cstring>
#include <utility>

namespace pom2 {

AdtGuestUdpBackend::AdtGuestUdpBackend(std::unique_ptr<NetworkBackend> inner, CycleSource cycles,
                                       double cyclesPerSecond, double secondsPerPoll)
    : inner_(std::move(inner)), cycles_(std::move(cycles)),
      cyclesPerSecond_(cyclesPerSecond > 1.0 ? cyclesPerSecond : 1020484.0),
      secondsPerPoll_(secondsPerPoll)
{
    name_ = std::string("ADTPro Server at ") + serviceAddressText();
    if (inner_) name_ += " + " + std::string(inner_->name());
}

AdtGuestUdpBackend::~AdtGuestUdpBackend() { close(); }

bool AdtGuestUdpBackend::open(const AdtEngine::Config& config, std::string& error)
{
#ifdef __EMSCRIPTEN__
    // No pthreads in the browser: the engine's worker would abort the module.
    (void)config;
    error = "not available in the browser";
    return false;
#else
    // Claim the volumes, then read them (AdtVolumeClaim.h). Lock files and
    // whole-file reads: the caller is off `stateMutex`.
    if (!claim_.claim(config.volumes,
                      "the ADTPro Server (Tools > ADTPro Server), for the Apple II in POM2 (network card)", error)) return false;
    AdtEngine::Config engineConfig = config;
    engineConfig.datagrams = true;
    if (engine_.open(engineConfig, error, [](const std::string& line) { log().info("ADTPro", line); })) return true;
    claim_.release();
    return false;
#endif
}

void AdtGuestUdpBackend::close()
{
    engine_.close();     // every VSDrive write already answered is committed
    claim_.release();    // after the last commit: the files are free again
}

void AdtGuestUdpBackend::queueFrame(std::vector<uint8_t> frame)
{
    if (queue_.size() >= kMaxQueued) { queue_.pop_front(); ++framesDropped_; }
    queue_.push_back(std::move(frame));
}

void AdtGuestUdpBackend::transmit(const uint8_t* frame, int len)
{
    if (len < kMinEthFrame || len > kMaxEthFrame) { ++framesDropped_; return; }
    nat::EthernetFrame eth;
    if (nat::parseEthernet(frame, static_cast<std::size_t>(len), eth)) {
        const nat::Mac serviceMac = kServiceMac;
        if (eth.etherType == nat::kEtherTypeArp) {
            nat::ArpPacket arp;
            if (nat::parseArp(eth.payload, arp) && arp.operation == nat::kArpRequest &&
                arp.targetIp == kServiceIp) {
                nat::ArpPacket reply;
                reply.operation = nat::kArpReply;
                reply.senderMac = serviceMac;
                reply.senderIp = kServiceIp;
                reply.targetMac = arp.senderMac;
                reply.targetIp = arp.senderIp;
                const nat::Bytes out =
                    nat::buildEthernet(arp.senderMac, serviceMac, nat::kEtherTypeArp, nat::buildArp(reply));
                queueFrame(out);
                ++framesSent_;
                return;                       // the virtual host's alone: not passed on
            }
        } else if (eth.etherType == nat::kEtherTypeIpv4) {
            nat::Ipv4Packet ip;
            if (nat::parseIpv4(eth.payload, ip) && ip.destination == kServiceIp) {
                ++framesSent_;
                nat::UdpDatagram udp;
                if (ip.protocol == nat::kProtoUdp && nat::parseUdp(ip, udp) &&
                    udp.destinationPort == adtudp::kPort && engine_.isOpen()) {
                    peerMac_ = eth.source;
                    peerIp_ = ip.source;
                    peerPort_ = udp.sourcePort;
                    havePeer_ = true;
                    ++datagramsIn_;
                    if (udp.payload.size) engine_.feed(udp.payload.data, udp.payload.size);
                }
                return;                       // to the virtual host: never to the world
            }
        }
    }
    if (inner_) inner_->transmit(frame, len);
    else ++framesDropped_;
}

int AdtGuestUdpBackend::receive(uint8_t* buf, int cap)
{
    if (!queue_.empty()) {
        const std::vector<uint8_t>& f = queue_.front();
        const int n = static_cast<int>(f.size());
        if (n > cap) { queue_.pop_front(); ++framesDropped_; return 0; }
        std::memcpy(buf, f.data(), f.size());
        queue_.pop_front();
        ++framesReceived_;
        return n;
    }
    return inner_ ? inner_->receive(buf, cap) : 0;
}

void AdtGuestUdpBackend::poll()
{
    if (inner_) inner_->poll();
    if (!engine_.isOpen()) return;
    double seconds = secondsPerPoll_;
    if (cycles_) {
        const uint64_t now = cycles_();
        // A counter that went back (a session load, a rewind) counts nothing.
        seconds = haveCycle_ && now >= lastCycle_
                      ? static_cast<double>(now - lastCycle_) / cyclesPerSecond_ : 0.0;
        lastCycle_ = now;
        haveCycle_ = true;
    }
    std::vector<uint8_t> out;
    engine_.take(out, 1u << 16, seconds);
    if (out.empty() || !havePeer_) return;
    const std::vector<uint8_t> datagram = adtudp::replyDatagram(number_.next(), out.data(), out.size());
    const nat::Bytes udp = nat::buildUdp(kServiceIp, peerIp_, adtudp::kPort, peerPort_,
                                         datagram.data(), datagram.size());
    const nat::Mac serviceMac = kServiceMac;
    for (const nat::Bytes& packet : nat::fragmentIpv4(kServiceIp, peerIp_, nat::kProtoUdp, ipId_++, udp))
        queueFrame(nat::buildEthernet(peerMac_, serviceMac, nat::kEtherTypeIpv4, packet));
    ++datagramsOut_;
}

void AdtGuestUdpBackend::nicReset()
{
    queue_.clear();
    if (inner_) inner_->nicReset();
}

bool AdtGuestUdpBackend::resolveMac(uint32_t ipv4NetworkOrder, MacAddress& out)
{
    const uint8_t* ip = reinterpret_cast<const uint8_t*>(&ipv4NetworkOrder);
    const uint32_t host = (static_cast<uint32_t>(ip[0]) << 24) | (static_cast<uint32_t>(ip[1]) << 16) |
                          (static_cast<uint32_t>(ip[2]) << 8) | ip[3];
    if (host == kServiceIp) {
        std::memcpy(out.b, kServiceMac.data(), 6);
        return true;
    }
    return inner_ ? inner_->resolveMac(ipv4NetworkOrder, out) : false;
}

} // namespace pom2
