// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

namespace pom2 {
// The AT command layer of the Super Serial Card's modem cable
// (SuperSerialTcpTransport.cpp, runModem). One worker owns the parser.
//
// TIME IS THE MACHINE'S. Every time handed in below is in seconds of the
// emulated machine (SuperSerialCard::lineSeconds), never the host's clock:
// the escape guard is a pause in what the GUEST sends, so a guest that
// waits one second of its own time must be recognised whatever the speed
// menu says (CLAUDE.md, the host-pacing law). Until 2026-12-16 the worker
// stamped bytes with the host's steady_clock when it drained them: under MAX
// a one-second guest pause lasted a few host milliseconds and the escape was
// never recognised, and in slow motion or across a pause a guest that typed
// "+++" in one burst got an escape it never waited for.
//
// [B] Hayes 44-012 *Technical Reference for Hayes Modem Users* (1993, OCR
// text of the bitsavers scan): "+++ Escape Sequence" p. 1-53 — a guard time
// must precede and follow the three characters, default 1 second; S2 holds
// the character (43, '+'; above 127 disables the escape) and S12 the guard
// time, "the interval between entry of each of the three characters must be
// of shorter duration than that specified for the guard time. If guard time
// is set to 0, timing is not a factor" (S2 p. 1-34, S12 p. 1-36). S12 counts
// fiftieths of a second (§ D.6.1: "if S12=10, a delay of at least 200
// milliseconds").
//
// THE THREE CHARACTERS ARE HELD, not passed through, while the trailing
// guard runs: [B] U.S. Patent 4,549,302 (Heatherington, Hayes; the
// mechanism the reference cites), claims 4 and 5 (Google Patents text):
// the modem switches to command mode on the guarded sequence, "and
// alternately [...] remain[s] in said transparent mode of operation and
// [...] provide[s] a sequence of said modulated signals to said telephone
// port, corresponding to said predetermined sequence" when other data
// arrives within the guard — the characters reach the line only in the
// branch where the escape fails. [F] No measurement of a real Smartmodem
// says what its firmware does with them; settled by: the Smartmodem 1200's
// Z8 ROM (bitsavers `communications/hayes/Smartmodem_1200/`), read, or a
// scope on the line of a real one.
struct HayesModem {
    // A disk may dial only the endpoint selected by the host. "1" also
    // works with terminal programs that restrict numbers to digits.
    explicit HayesModem(std::string host = "127.0.0.1") : destination(host) {
        for (auto& ch : destination)
            if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
        if (destination == "LOCALHOST") destination = "127.0.0.1";
        factory();
    }
    std::string destination;
    bool validHost() const {
        return !destination.empty() && destination.size() <= 253 &&
               destination.front() != '.' && destination.front() != '-' &&
               destination.back() != '-' && destination.find("..") == std::string::npos &&
               destination.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == std::string::npos;
    }
    /// S0-S12, the Hayes Standard registers this parser accepts (Sr=n, Sr?).
    /// Only S2 and S12 act; the rest are kept so a terminal's init string
    /// (S0=0, S7=45, …) is answered OK and reads back what it wrote. The
    /// factory values of S0-S5 and S12 are the reference's (p. 1-34..1-36);
    /// [B] S6-S11: Smartmodem 300 Hardware Reference (1983) Table 2 p. 7-6
    /// (page image) 2, 30, 2, 6, 7, 70. The V-series 2400 has 14 and 95 for
    /// S10 and S11. [F] The Smartmodem 1200's own.
    static constexpr int kRegisters = 13;
    uint8_t s[kRegisters]{};
    double last = -std::numeric_limits<double>::infinity();   ///< last DTE byte, machine s
    std::string line, previous;     ///< being typed, and the last one run (A/)
    unsigned pointer = 0;           ///< the register `Sr` points at
    unsigned plus = 0;
    bool forceCarrier = true, hangOnDtr = false, extended = false;
    bool data = false, echo = true, verbose = true, quiet = false, overflow = false;

    void factory() {
        static constexpr uint8_t kFactory[kRegisters] = { 0, 0, 43, 13, 10, 8, 2, 30, 2, 6, 7, 70, 50 };
        for (int i = 0; i < kRegisters; ++i) s[i] = kFactory[i];
        echo = verbose = true;
        // [B] Hayes 44-012 p. 1-21 (text): the V-series factory profile is
        // "&C0 &D0", DCD on at all times; so PR#n, which waits for DCD, can dial.
        // [F] A Smartmodem 1200's DIP switch as shipped. [B] § 1.2.1: X0 is the
        // factory setting up to 1200 bps. This profile mixes the two families.
        forceCarrier = true;
        quiet = extended = hangOnDtr = false;
    }
    double guardSeconds() const { return s[12] / 50.0; }
    bool escapeArmed() const { return s[2] <= 127; }

    /// The result codes this modem sends: Q1 sends none, V0 the number.
    template<class Reply>
    void result(int code, Reply& reply) const {
        if (quiet) return;
        static const char* const kText[] = { "OK", "CONNECT", "RING", "NO CARRIER", "ERROR", "CONNECT 1200" };
        if (verbose) reply(std::string("\r\n") + kText[code] + "\r\n");
        else reply(std::to_string(code) + "\r");
    }

    /// `now`: the machine's time; `next`: the stamp of the next byte the
    /// guest has written and this parser has not seen yet (+infinity when
    /// none) — a byte already on its way inside the guard cancels it even
    /// if the worker has not drained it yet.
    ///
    /// One or two escape characters followed by a guard with no third have
    /// failed as an escape: they go to the line (`send`) then, not when the
    /// guest's next byte comes — a BBS's "+ for the next page" typed after a
    /// pause sat in the modem until the next key (bug hunt 2026-12-16, pass
    /// 4). With S12=0 timing is not a factor, and they wait for that byte.
    template<class Reply, class Send>
    void tick(double now, double next, Reply reply, Send send) {
        const double guard = guardSeconds();
        if (plus == 3 && now - last >= guard && next - last >= guard) {
            plus = 0;
            data = false;
            result(0, reply);
        } else if (data && plus && plus < 3 && guard > 0.0 &&
                   now - last >= guard && next - last >= guard) {
            while (plus) { send(s[2]); --plus; }
        }
    }

    /// `at`: the machine time the guest wrote `b` (SuperSerialCard's stamp).
    template<class Reply, class Dial, class Hang, class Send>
    void feed(uint8_t b, double at, uint16_t port, bool carrier,
              Reply reply, Dial dial, Hang hang, Send send) {
        tick(at, at, reply, send);
        if (data) {
            const double guard = guardSeconds();
            const bool idle = at - last >= guard;
            const bool quick = guard == 0.0 || at - last < guard;
            last = at;
            if (escapeArmed() && b == s[2] && ((!plus && idle) || (plus && plus < 3 && quick))) {
                ++plus;
                return;
            }
            while (plus) { send(s[2]); --plus; }
            send(b);
            return;
        }
        last = at;
        b &= 127;
        if (!b || b == 10) return;
        if (echo) reply(std::string(1,char(b)));
        if (b == 8 || b == 127) { if (!line.empty()) line.pop_back(); return; }
        if (b != 13) {
            if (b > 32 && line.size()<264)
                line += char(b >= 'a' && b <= 'z' ? b-32 : b);
            else if (b > 32) overflow = true;
            // [B] Smartmodem 300 reference p. 4-1 (text): A/ repeats the last command
            // line, "no carriage return is required".
            if (line != "A/" || overflow) return;
            line = previous;
        }
        std::string cmd;
        line.swap(cmd);
        if (cmd.empty()) return;
        // [B] Smartmodem 300 reference p. 4-1 (text): only typing AT clears the last
        // command line. [F] What A/ does after a line too long: here, nothing.
        if (overflow) previous.clear();
        else if (!cmd.compare(0,2,"AT")) previous = cmd;
        if (overflow || cmd.compare(0,2,"AT")) {
            overflow = false;
            result(4, reply);
            return;
        }
        cmd.erase(0,2);
        while (!cmd.empty()) {
            if (cmd[0]=='D' || cmd[0]=='O') {
                // O and O1 (O1: return on line after a retrain, which a TCP
                // line has nothing to do for) resume a call still up.
                const bool resume = cmd == "O" || cmd == "O0" || cmd == "O1";
                auto dest = cmd.substr(1);
                if (!dest.empty() && (dest[0]=='T' || dest[0]=='P')) dest.erase(0,1);
                const auto suffix = ":" + std::to_string(port);
                if (resume) data = carrier;
                else if (cmd[0]=='D' && !carrier && validHost() &&
                         (dest == "1" || dest == destination+suffix ||
                          (destination == "127.0.0.1" && dest == "LOCALHOST"+suffix)))
                    data = dial();
                if (data && extended) result(5, reply);
                else if (data) result(1, reply);
                else result(3, reply);
                return;
            }
            // ProTERM 3.1, Hayes Personal Modem 1200: ATX4&C0&D2.
            // [B] Smartmodem 300 reference p. 4-1 (text): "A missing parameter will
            // evaluate to zero".
            if (cmd[0]=='X') {
                const bool digit = cmd.size()>1 && cmd[1]>='0' && cmd[1]<='9';
                if (digit && cmd[1]>'4') { result(4, reply); return; }
                extended = digit && cmd[1]!='0';
                cmd.erase(0, digit ? 2 : 1);
                continue;
            }
            // Speaker, carrier, duplex, dialling mode: accepted, nothing here acts on
            // them. [B] The same reference ch. 7 (text): C0-1, F0-1, M0-2, T, P alone;
            // V-series 2400 reference (text): L0-3.
            if (std::string("CFLMTP").find(cmd[0]) != std::string::npos) {
                const char top = cmd[0]=='M' ? '3' : cmd[0]=='L' ? '3' : cmd[0]=='C'||cmd[0]=='F' ? '1' : '\0';
                const bool digit = top && cmd.size()>1 && cmd[1]>='0' && cmd[1]<='9';
                if (digit && cmd[1]>top) { result(4, reply); return; }
                cmd.erase(0, digit ? 2 : 1);
                continue;
            }
            if (cmd[0]=='&' && cmd.size()>=2 && cmd[1]=='F') {
                factory();               // [B] reference p. 1-19: the ROM profile
                cmd.erase(0,2);
                continue;
            }
            if (cmd[0]=='&' && cmd.size()>=3) {
                if (cmd[1]=='C' && (cmd[2]=='0'||cmd[2]=='1')) forceCarrier = cmd[2]=='0';
                else if (cmd[1]=='D' && (cmd[2]=='0'||cmd[2]=='2')) hangOnDtr = cmd[2]=='2';
                else { result(4, reply); return; }
                cmd.erase(0,3);
                continue;
            }
            if (cmd[0]=='S' || cmd[0]=='=' || cmd[0]=='?') {
                // [B] Smartmodem 300 reference pp. 7-6, 7-7 (text): "The S command
                // actually sets a pointer register", "The ? and = are completely
                // separate commands". Sr? reads as three decimal digits (p. 1-13).
                size_t k = 1;
                unsigned n = 0;
                while (k < cmd.size() && cmd[k]>='0' && cmd[k]<='9' && n < 1000) n = n*10 + unsigned(cmd[k++]-'0');
                if (cmd[0] == 'S') {
                    if (n >= unsigned(kRegisters)) { result(4, reply); return; }
                    pointer = n;
                } else if (cmd[0] == '?') {
                    k = 1;
                    const std::string v = std::to_string(1000 + s[pointer]).substr(1);
                    reply(verbose ? "\r\n" + v + "\r\n" : v + "\r\n");
                } else {
                    if (n > 255) { result(4, reply); return; }
                    s[pointer] = uint8_t(n);
                }
                cmd.erase(0,k);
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
            else if (op=='Q') quiet = arg=='1';
            else if (op=='H' && arg=='1') {}      // off hook: no line to take
            else if (op=='H' && !cmd.empty() && cmd[0]=='2') cmd.erase(0,1);   // special off hook (ch. 7)
            else if (op=='H' && arg=='0') { hang(); carrier = false; }
            else if (op=='Z' && arg=='0') {
                // [B] Smartmodem 300 reference p. 7-5 (text): the commands left on the
                // line "after the Z will not be executed"; Z "will produce an OK
                // result code BEFORE it does the initialization", which "clears the
                // command line buffer".
                hang();
                result(0, reply);
                factory();
                previous.clear();
                return;
            } else {
                result(4, reply);
                return;
            }
        }
        result(0, reply);
    }
};
}
