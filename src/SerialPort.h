// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// SerialPort — raw host serial port, POSIX termios and Win32 DCB behind one
// API. The serial sibling of SocketCompat.h.
//
// SuperSerialCard emulates a 6551 and bridges it to *TCP*; it never opens a
// host serial device. This class is what does, for two users: the FujiNet
// USB CDC-ACM transport (SpSerialTransport), and POM2's ADTPro Server for a
// real Apple II on a serial cable (adtpro/AdtServer, behind Tools > ADTPro
// Server and the host tool pom2_adt).
//
// ── The three traps this header exists to remove ──────────────────────────
//
//   1. THE ESP32 AUTO-RESET CIRCUIT. FujiNet is an ESP32 board whose USB
//      bridge drives EN (reset) and IO0 (boot select) from DTR and RTS
//      through the two-transistor auto-reset circuit: EN is held low (the
//      chip in reset) while RTS is asserted and DTR is not.
//      [D] esptool v4.8.1 esptool/reset.py:98-99 (ClassicReset: DTR off
//      "IO0=HIGH", then RTS on "EN=LOW, chip in reset").
//      The host's driver raises BOTH lines when the port is opened:
//      [C] Linux v6.12 drivers/tty/tty_port.c:524-527 (a non-blocking open
//      calls tty_port_raise_dtr_rts); [C] IOSerialFamily-93.200.2
//      IOSerialBSDClient.cpp:2400-2408 (open sets RS232_S_ON = RTS|DTR);
//      [C] Windows-driver-samples bc620750 serial/serial/pnp.c:1362-1363
//      (DTR and RTS "control" = on by default). So open() must bring both
//      down WITHOUT passing through "DTR off, RTS on", which is a reset:
//      on POSIX both are cleared in one TIOCMBIC; on Windows RTS goes first
//      (the reference driver applies the DTR setting before the RTS one in
//      one SetCommState, [C] same commit, serial/serial/modmflow.c:240-246
//      then :354-361, so one DCB with both disabled lowers DTR first).
//      open() also clears HUPCL so that CLOSING the port does not drop DTR
//      and reset the board on the way out. Pinned by
//      tests/serial_port_test.cpp (HUPCL on a pty; the order by a scan of
//      this file's source, a pty having no modem lines).
//      [F] Whether a USB bridge's driver changes both lines in ONE transfer
//      when asked for both at once is per driver, and not checked here.
//      Settled by: a scope on EN of a FujiNet while POM2 opens its port.
//
//   2. RAW MODE IS NOT OPTIONAL. SLIP frames carry $11 and $13, which IXON
//      software flow control eats, and $0D/$0A, which ICRNL/ONLCR rewrite.
//      A cooked terminal silently corrupts binary traffic. cfmakeraw() plus
//      an explicit re-clear of the flags that matter.
//
//   3. macOS: /dev/cu.* NOT /dev/tty.*. Opening the tty.* form blocks
//      waiting for carrier detect, which a USB CDC device never asserts, so
//      the open never returns. enumerate() only ever reports cu.* devices.
//
// Two smaller ones worth knowing: on Win32 the `\\.\` prefix is required for
// COM10 and above (plain "COM10" resolves to nothing), and on Linux a user
// outside the `dialout` group gets EACCES with no explanation — `lastError()`
// says so in words rather than leaving the caller with "open failed".
//
// Baud rate is meaningless for a native CDC-ACM device (the USB pipe runs at
// USB speed regardless) but SOME FujiNet boards put a real FTDI/CP210x bridge
// in front of the ESP32, and those do care. The setting is therefore exposed
// and defaults to 115200 rather than being helpfully hidden.
//
// Not available under Emscripten (no devices in a browser): POM2_HAS_SERIAL
// is 0 there and every method fails cleanly.

#ifndef POM2_SERIAL_PORT_H
#define POM2_SERIAL_PORT_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

/// 1 when the host has serial devices POM2 can open.
#if defined(__EMSCRIPTEN__)
#  define POM2_HAS_SERIAL 0
#else
#  define POM2_HAS_SERIAL 1
#endif

namespace pom2 {

class SerialPort
{
public:
    /// Conventional default. See the note above on why this is exposed at
    /// all for a CDC-ACM device.
    static constexpr int kDefaultBaud = 115200;

    struct Info {
        std::string path;         ///< what to pass to open()
        std::string description;  ///< for the picker ("/dev/ttyACM0 (FujiNet)")
    };

    SerialPort() = default;
    ~SerialPort();

    SerialPort(const SerialPort&)            = delete;
    SerialPort& operator=(const SerialPort&) = delete;

    /// Candidate serial devices, most-likely-first. Linux prefers the stable
    /// /dev/serial/by-id/* names (they survive a replug; ttyACM0 does not),
    /// macOS reports /dev/cu.usbmodem* / cu.usbserial*, Windows reads
    /// HKLM\HARDWARE\DEVICEMAP\SERIALCOMM. Never throws; an empty result just
    /// means nothing is plugged in.
    static std::vector<Info> enumerate();
    /// Every device a serial CABLE could be on, for a user who plugs an
    /// adapter of any make (the ADTPro Server): macOS every /dev/cu.* but the
    /// system's own (Bluetooth-Incoming-Port, debug-console, wlan-debug);
    /// Linux the by-id names (or, when there are none, ttyACM* and
    /// ttyUSB*), then the ttyS* whose sysfs `type` names a UART
    /// (sysfsSerialPortPresent; none is opened to find out); Windows as
    /// enumerate(). A FujiNet goes LAST
    /// here, where enumerate() puts it first: it is not a serial cable.
    /// enumerate() itself is unchanged (the FujiNet panel's list).
    static std::vector<Info> enumerateCables();
    /// The rule of enumerateCables for one macOS /dev/cu.* name ("cu.KeySerial1").
    static bool isCableDeviceName(const std::string& name);
    /// The device's name says it is a USB-to-serial adapter (or, on Linux, a
    /// USB or built-in port; on Windows, any COM port). On macOS /dev/cu.*
    /// also holds every paired Bluetooth device (a headset, a game pad):
    /// those are listed by enumerateCables — after the adapters — and are
    /// not what a window should choose by itself.
    static bool isLikelyAdapter(const std::string& path);
    /// The Linux rule of enumerateCables for one built-in port: `name`
    /// ("ttyS0") is listed when `<sysClassTty>/<name>/type` exists and
    /// holds a number other than 0 (PORT_UNKNOWN: no UART behind the node).
    /// Reads one file, opens no device. Compiled on every OS, so a test can
    /// give it a folder of its own.
    static bool sysfsSerialPortPresent(const std::string& sysClassTty, const std::string& name);
    /// The COM name in one HKLM\HARDWARE\DEVICEMAP\SERIALCOMM value's data
    /// (REG_SZ, `len` bytes as RegEnumValue returned them): up to the first
    /// NUL, or all `len` bytes when the value was stored without one.
    /// Compiled on every OS, for its test.
    static std::string comNameFromRegData(const unsigned char* data, unsigned long len);

    /// Open in raw binary mode with DTR/RTS de-asserted (trap 1). Returns
    /// false and fills lastError() on failure.
    bool open(const std::string& path, int baud = kDefaultBaud);
    bool isOpen() const;
    /// Non-blocking device-presence probe. Does not consume input bytes.
    bool isHealthy();
    void close();

    /// Write everything or fail. false = the device went away, or the whole
    /// write did not fit in `timeoutMs`.
    ///
    /// `timeoutMs` bounds the CALL, not each stall: the poll used to be
    /// re-armed for a fresh 1000 ms every time the device buffer made room,
    /// so a peer draining a trickle held the caller — the CPU thread, under
    /// the emulator's stateMutex — for as long as it liked (measured: 44 s
    /// for one write against a peer taking 8 KB every 700 ms). `abort`, when
    /// given, is re-read on every slice so a stop lands inside a slice
    /// instead of at the end of the budget (readSome already works this way).
    /// Bug hunt #11.
    bool writeAll(const uint8_t* p, std::size_t n, int timeoutMs = 1000,
                  const std::atomic<bool>* abort = nullptr);

    /// Read up to `n` bytes, waiting at most `timeoutMs` for the first.
    ///   > 0  bytes read
    ///   = 0  timeout, device still healthy
    ///   < 0  device went away (unplugged)
    int readSome(uint8_t* p, std::size_t n, int timeoutMs);

    /// Modem control lines. Exposed because the ESP32 reset circuit hangs off
    /// them: a caller that WANTS to reset the board can, deliberately.
    bool setDtr(bool on);
    bool setRts(bool on);
    /// Current DTR/RTS state as the driver reports it. Returns false when the
    /// device has no modem-control lines to report — a pseudo-terminal (so the
    /// unit test cannot observe trap 1; only real hardware and the manual
    /// checklist can) or Windows, where DTR/RTS are outputs the API gives no
    /// way to read back. A false return means "unknown", never "low".
    bool getModemLines(bool& dtrOut, bool& rtsOut) const;

    /// Whether this device exposes modem-control lines at all. Lets a caller
    /// distinguish "DTR is low" from "there is no DTR here", which matters
    /// because the FujiNet reset circuit only exists on the real thing.
    bool modemControlSupported() const;

    /// Change the speed of an open port, after what was written has left
    /// (tcsetattr TCSANOW; Windows SetCommState — at once: call drain() first
    /// for what is still queued). The ADTPro server types its
    /// Speediboot loader at the bootstrap speed and serves at the run speed
    /// ([B] ADTPro Bootstrapping, "A Note About Speed"). In ADTPro 3580637b
    /// SerialTransport changes the open port's baud and keeps 8N1 in both
    /// phases. False, with lastError(), when refused.
    bool setBaud(int baud);
    /// Wait until every byte written has left the driver's queue. Bounded:
    /// when the queue has not moved for `stallMs` (RTS/CTS on and the
    /// peer's line low, a cable pulled), or `abort` is set, the unsent
    /// bytes are DROPPED and the call returns false with lastError(). The
    /// queue is polled (TIOCOUTQ; ClearCommError) — tcdrain and
    /// FlushFileBuffers have no bound, and a thread asleep in them could
    /// not be stopped (bug hunt 2026-12-08). The last character may still
    /// be in the UART when this returns true, as with tcdrain on a
    /// USB adapter — the ADTPro server's speed changes come after a pause
    /// of the loader's, which covers it.
    bool drain(int stallMs = 3000, const std::atomic<bool>* abort = nullptr);
    /// Drop what the driver received and nobody read ([D] ADTPro's
    /// flushReceiveBuffer before it serves at full speed after Speediboot).
    bool discardInput();
    /// RTS/CTS hardware flow control on or off ([D] ADTPro's "hardware
    /// handshaking" option, `setFlowControlMode(RTSCTS_IN | RTSCTS_OUT)`,
    /// off by default). open() leaves it off. On Windows SetCommState
    /// re-applies the line controls, so this leaves DTR and RTS ASSERTED
    /// (RTS under the handshake when on): an Apple II server's line, never
    /// to be called on a FujiNet port (trap 1).
    bool setHardwareFlow(bool on);

    const std::string& path() const { return path_; }
    const std::string& lastError() const { return lastError_; }

private:
    void setError(const std::string& what);

#if POM2_HAS_SERIAL
#  ifdef _WIN32
    void* handle_ = nullptr;      ///< HANDLE, kept void* so <windows.h> stays
                                  ///  out of this header
#  else
    int   fd_ = -1;
#  endif
#endif
    std::string path_;
    std::string lastError_;
};

} // namespace pom2

#endif // POM2_SERIAL_PORT_H
