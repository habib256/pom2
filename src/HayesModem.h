// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <cstdint>
#include <string>

namespace pom2 {
// One worker owns the parser. Guard times follow the external serial line.
struct HayesModem {
    // A disk may dial only the endpoint selected by the host. "1" also
    // works with terminal programs that restrict numbers to digits.
    explicit HayesModem(std::string host = "127.0.0.1") : destination(host) {
        for (auto& ch : destination)
            if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
        if (destination == "LOCALHOST") destination = "127.0.0.1";
    }
    std::string destination;
    bool validHost() const {
        return !destination.empty() && destination.size() <= 253 &&
               destination.front() != '.' && destination.front() != '-' &&
               destination.back() != '-' && destination.find("..") == std::string::npos &&
               destination.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == std::string::npos;
    }
    using Clock = std::chrono::steady_clock;
    Clock::time_point last{};
    std::string line;
    unsigned plus = 0;
    bool forceCarrier = false, hangOnDtr = false, extended = false;
    bool data = false, echo = true, verbose = true, overflow = false;

    template<class Reply>
    void tick(Clock::time_point now, Reply reply) {
        if (plus == 3 && now-last >= std::chrono::seconds(1)) {
            plus = 0;
            data = false;
            reply(verbose ? "\r\nOK\r\n" : "0\r");
        }
    }

    template<class Reply, class Dial, class Hang, class Send>
    void feed(uint8_t b, Clock::time_point now, uint16_t port, bool carrier,
              Reply reply, Dial dial, Hang hang, Send send) {
        tick(now,reply);
        if (data) {
            const bool guard = now-last >= std::chrono::seconds(1);
            last = now;
            if (b == '+' && ((!plus && guard) || (plus && plus<3 && !guard))) { ++plus; return; }
            while (plus) { send('+'); --plus; }
            send(b);
            return;
        }
        last = now;
        b &= 127;
        if (!b || b == 10) return;
        if (echo) reply(std::string(1,char(b)));
        if (b == 8 || b == 127) { if (!line.empty()) line.pop_back(); return; }
        if (b != 13) {
            if (b > 32 && line.size()<264)
                line += char(b >= 'a' && b <= 'z' ? b-32 : b);
            else if (b > 32) overflow = true;
            return;
        }
        std::string cmd;
        line.swap(cmd);
        if (cmd.empty()) return;
        if (overflow || cmd.compare(0,2,"AT")) {
            overflow = false;
            reply(verbose ? "\r\nERROR\r\n" : "4\r");
            return;
        }
        cmd.erase(0,2);
        while (!cmd.empty()) {
            if (cmd[0]=='D' || cmd[0]=='O') {
                const bool resume = cmd == "O" || cmd == "O0";
                auto dest = cmd.substr(1);
                if (!dest.empty() && (dest[0]=='T' || dest[0]=='P')) dest.erase(0,1);
                const auto suffix = ":" + std::to_string(port);
                if (resume) data = carrier;
                else if (cmd[0]=='D' && !carrier && validHost() &&
                         (dest == "1" || dest == destination+suffix ||
                          (destination == "127.0.0.1" && dest == "LOCALHOST"+suffix)))
                    data = dial();
                if (data && extended) reply(verbose ? "\r\nCONNECT 1200\r\n" : "5\r");
                else if (data) reply(verbose ? "\r\nCONNECT\r\n" : "1\r");
                else reply(verbose ? "\r\nNO CARRIER\r\n" : "3\r");
                return;
            }
            // ProTERM 3.1, Hayes Personal Modem 1200: ATX4&C0&D2.
            if (cmd[0]=='X' && cmd.size()>1 && cmd[1]>='0' && cmd[1]<='4') {
                extended = cmd[1]!='0';
                cmd.erase(0,2);
                continue;
            }
            if (cmd[0]=='&' && cmd.size()>=3) {
                if (cmd[1]=='C' && (cmd[2]=='0'||cmd[2]=='1')) forceCarrier = cmd[2]=='0';
                else if (cmd[1]=='D' && (cmd[2]=='0'||cmd[2]=='2')) hangOnDtr = cmd[2]=='2';
                else { reply(verbose ? "\r\nERROR\r\n" : "4\r"); return; }
                cmd.erase(0,3);
                continue;
            }
            const char op = cmd.front();
            cmd.erase(0,1);
            char arg = '0';
            if (!cmd.empty() && (cmd[0]=='1'||cmd[0]=='0')) {
                arg = cmd.front(); cmd.erase(0,1);
            }
            if (op=='E') echo = arg=='1';
            else if (op=='V') verbose = arg=='1';
            else if ((op=='H' || op=='Z') && arg=='0') {
                hang(); carrier = false;
                if (op=='Z') {
                    echo = verbose = true;
                    extended = forceCarrier = hangOnDtr = false;
                }
            } else if (op!='Q' || arg!='0') {
                reply(verbose ? "\r\nERROR\r\n" : "4\r");
                return;
            }
        }
        reply(verbose ? "\r\nOK\r\n" : "0\r");
    }
};
}
