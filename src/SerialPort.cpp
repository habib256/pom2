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

// SerialPort implementation. See SerialPort.h for the three traps this file
// exists to remove (ESP32 auto-reset via DTR/RTS, raw mode, macOS cu.* vs
// tty.*).

#include "SerialPort.h"

#include "Utf8Path.h"

#include <chrono>
#include <thread>

#include <algorithm>
#include <fstream>

#if POM2_HAS_SERIAL

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <cerrno>
#  include <cstring>
#  include <dirent.h>
#  include <fcntl.h>
#  include <poll.h>
#  include <sys/ioctl.h>
#  include <sys/stat.h>
#  include <termios.h>
#  include <unistd.h>
#endif

#endif // POM2_HAS_SERIAL

namespace pom2 {

// ─────────────────────────────────────────────────────────────────────────
// Socketless / device-less build (Emscripten)
// ─────────────────────────────────────────────────────────────────────────
#if !POM2_HAS_SERIAL

SerialPort::~SerialPort() = default;
std::vector<SerialPort::Info> SerialPort::enumerate() { return {}; }
std::vector<SerialPort::Info> SerialPort::enumerateCables() { return {}; }
bool SerialPort::open(const std::string&, int)
{ lastError_ = "serial ports are not available in this build"; return false; }
bool SerialPort::isOpen() const { return false; }
bool SerialPort::isHealthy() { return false; }
void SerialPort::close() {}
bool SerialPort::writeAll(const uint8_t*, std::size_t, int,
                          const std::atomic<bool>*) { return false; }
int  SerialPort::readSome(uint8_t*, std::size_t, int) { return -1; }
bool SerialPort::setDtr(bool) { return false; }
bool SerialPort::setRts(bool) { return false; }
bool SerialPort::getModemLines(bool&, bool&) const { return false; }
bool SerialPort::setBaud(int) { return false; }
bool SerialPort::drain(int, const std::atomic<bool>*) { return false; }
bool SerialPort::discardInput() { return false; }
bool SerialPort::setHardwareFlow(bool) { return false; }
void SerialPort::setError(const std::string& what) { lastError_ = what; }

#endif

bool SerialPort::isCableDeviceName(const std::string& name)
{
    if (name.compare(0, 3, "cu.") != 0) return false;
    std::string n = name;
    std::transform(n.begin(), n.end(), n.begin(),
                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    // The system's own, never a cable: the Bluetooth listener, the kernel's
    // debug consoles.
    return n.find("bluetooth-incoming-port") == std::string::npos &&
           n.find("debug-console") == std::string::npos && n.find("wlan-debug") == std::string::npos;
}

bool SerialPort::isLikelyAdapter(const std::string& path)
{
    std::string n = path.substr(path.find_last_of("/\\") + 1);
    std::transform(n.begin(), n.end(), n.begin(),
                   [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    if (n.compare(0, 3, "cu.") != 0) return true;       // not a macOS name: Linux, Windows
    for (const char* mark : {"usb", "slab_", "pl2303", "keyserial", "ftdi", "serial"})
        if (n.find(mark) != std::string::npos) return true;
    return false;
}

bool SerialPort::sysfsSerialPortPresent(const std::string& sysClassTty, const std::string& name)
{
    // [C] Linux v6.12 drivers/tty/serial/serial_core.c:2910-2917 (type_show
    // prints the port's uart type, :807) and include/uapi/linux/serial.h:51
    // (PORT_UNKNOWN = 0); Documentation/ABI/testing/sysfs-tty:32-39. A ttyS
    // node exists for every port the 8250 driver COULD have; only the ones
    // it found a UART behind have a non-zero type. A driver that is not a
    // serial_core one has no `type` file: such a port is not listed.
    std::ifstream in(pom2::fsPath(sysClassTty + "/" + name + "/type"));
    long type = 0;
    return in && (in >> type) && type != 0;
}

std::string SerialPort::comNameFromRegData(const unsigned char* data, unsigned long len)
{
    // A REG_SZ's data normally ends in a NUL that the length counts, but the
    // registry does not enforce it: cutting the last byte off blindly turned
    // an unterminated "COM3" into "COM". Up to the first NUL, within `len`.
    if (!data) return {};
    const unsigned char* end = std::find(data, data + len, static_cast<unsigned char>(0));
    return std::string(reinterpret_cast<const char*>(data), static_cast<std::size_t>(end - data));
}

#if POM2_HAS_SERIAL

void SerialPort::setError(const std::string& what) { lastError_ = what; }

SerialPort::~SerialPort() { close(); }

// ═════════════════════════════════════════════════════════════════════════
// POSIX (Linux, macOS)
// ═════════════════════════════════════════════════════════════════════════
#ifndef _WIN32

namespace {

/// termios does not take a number, it takes a `speed_t` constant. Anything
/// outside this table is refused rather than silently becoming B9600.
speed_t baudConstant(int baud)
{
    switch (baud) {
    case 300:     return B300;
    case 600:     return B600;
    case 1200:    return B1200;
    case 1800:    return B1800;
    case 2400:    return B2400;
    case 4800:    return B4800;
    case 9600:    return B9600;
    case 19200:   return B19200;
    case 38400:   return B38400;
    case 57600:   return B57600;
    case 115200:  return B115200;
#ifdef B230400
    case 230400:  return B230400;
#endif
#ifdef B460800
    case 460800:  return B460800;
#endif
#ifdef B921600
    case 921600:  return B921600;
#endif
    default:      return 0;
    }
}

/// Directory scan helper — returns entries whose name starts with any of the
/// given prefixes, as full paths, sorted.
std::vector<std::string> scanDir(const char* dir,
                                 const std::vector<std::string>& prefixes)
{
    std::vector<std::string> out;
    DIR* d = ::opendir(dir);
    if (!d) return out;
    while (const dirent* e = ::readdir(d)) {
        const std::string name = e->d_name;
        for (const auto& p : prefixes) {
            if (name.compare(0, p.size(), p) == 0) {
                out.push_back(std::string(dir) + "/" + name);
                break;
            }
        }
    }
    ::closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

std::vector<SerialPort::Info> SerialPort::enumerate()
{
    std::vector<Info> out;

#ifdef __APPLE__
    // cu.* ONLY — see trap 3. Opening the tty.* twin blocks on carrier
    // detect, which a USB CDC device never raises.
    for (const auto& p : scanDir("/dev", { "cu.usbmodem", "cu.usbserial",
                                           "cu.SLAB_USBtoUART", "cu.wchusbserial" }))
        out.push_back({ p, p });
#else
    // Linux. /dev/serial/by-id/* first: those names embed the USB vendor and
    // serial number, so they survive a replug — /dev/ttyACM0 does not, and a
    // user who saved "ttyACM0" in settings would silently target somebody
    // else's device after a reboot.
    for (const auto& link : scanDir("/dev/serial/by-id", { "" })) {
        const std::string base = link.substr(link.find_last_of('/') + 1);
        if (base == "." || base == "..") continue;
        out.push_back({ link, base });
    }
    if (out.empty()) {
        for (const auto& p : scanDir("/dev", { "ttyACM", "ttyUSB" }))
            out.push_back({ p, p });
    }
#endif

    // A FujiNet advertises itself in the by-id string; float it to the top so
    // the panel's default pick is the obvious one.
    std::stable_partition(out.begin(), out.end(), [](const Info& i) {
        std::string d = i.description;
        std::transform(d.begin(), d.end(), d.begin(),
                       [](unsigned char c) { return static_cast<char>(::tolower(c)); });
        return d.find("fujinet") != std::string::npos ||
               d.find("fujiapple") != std::string::npos;
    });
    return out;
}

std::vector<SerialPort::Info> SerialPort::enumerateCables()
{
    std::vector<Info> out;
#ifdef __APPLE__
    // cu.* ONLY (trap 3), and every one of them: an adapter's name is its
    // driver's business (cu.usbserial-*, cu.KeySerial1, cu.PL2303-*, …).
    for (const auto& p : scanDir("/dev", { "cu." }))
        if (isCableDeviceName(p.substr(p.find_last_of('/') + 1)))
            out.push_back({ p, isLikelyAdapter(p) ? p : p + "  (not a USB adapter by its name: Bluetooth?)" });
    // The adapters first: cu.* also names every paired Bluetooth device.
    std::stable_partition(out.begin(), out.end(), [](const Info& i) { return isLikelyAdapter(i.path); });
#else
    const auto have = [&out](const std::string& path) {
        return std::any_of(out.begin(), out.end(), [&path](const Info& i) { return i.path == path; });
    };
    for (const auto& link : scanDir("/dev/serial/by-id", { "" })) {
        const std::string base = link.substr(link.find_last_of('/') + 1);
        if (base == "." || base == "..") continue;
        out.push_back({ link, base });
    }
    // The plain names too when by-id gave nothing (it lists the same USB
    // devices), and the built-in ports that are really there: a ttyS* node
    // exists for every port the kernel COULD have, so sysfs says which have
    // a UART (sysfsSerialPortPresent). Nothing is OPENED to find out: an
    // open raises DTR and RTS on a real port ([C] Linux v6.12
    // drivers/tty/tty_port.c:524-527) — a reset for whatever hangs off
    // them (trap 1) — and the scan used to open every ttyS* it listed. The
    // "(in use)" mark an open's EBUSY gave is gone with it: sysfs does not
    // say whether a port is held exclusive (TIOCEXCL). A port this POM2 or
    // another program holds is still listed, as a built-in port.
    if (out.empty())
        for (const auto& p : scanDir("/dev", { "ttyACM", "ttyUSB" })) out.push_back({ p, p });
    for (const auto& p : scanDir("/dev", { "ttyS" })) {
        if (have(p)) continue;
        if (sysfsSerialPortPresent("/sys/class/tty", p.substr(p.find_last_of('/') + 1)))
            out.push_back({ p, p + " (built-in port)" });
    }
#endif
    // A FujiNet is no serial cable: last.
    std::stable_partition(out.begin(), out.end(), [](const Info& i) {
        std::string d = i.description;
        std::transform(d.begin(), d.end(), d.begin(),
                       [](unsigned char c) { return static_cast<char>(::tolower(c)); });
        return d.find("fujinet") == std::string::npos && d.find("fujiapple") == std::string::npos;
    });
    return out;
}

bool SerialPort::open(const std::string& path, int baud)
{
    close();

    const speed_t speed = baudConstant(baud);
    if (speed == 0) {
        setError("unsupported baud rate " + std::to_string(baud));
        return false;
    }

    // O_NONBLOCK on the open() itself matters even on a device that has no
    // carrier concept: without it the open can block indefinitely on a port
    // whose driver waits for DCD. The flag then STAYS SET for the life of the
    // descriptor — deliberately, and nothing below clears it. It is not what
    // paces a read (poll() does that, in readSome); it is what guarantees
    // read()/write() come back with EAGAIN instead of parking in the driver,
    // which is what lets writeAll() wait on POLLOUT rather than block. The
    // VMIN=0/VTIME=0 pair set below asks the tty layer for the same "return
    // what is there" behaviour, so the two agree either way.
    // O_NOCTTY: never let a serial device become POM2's controlling terminal,
    // or a hangup on the line would deliver SIGHUP to the emulator.
    fd_ = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) {
        const int e = errno;
        if (e == EACCES) {
            // The single most likely first-contact failure on Linux, and the
            // one with the least informative errno text.
            setError(path + ": permission denied — add your user to the "
                     "'dialout' group (sudo usermod -aG dialout $USER) and "
                     "log out and back in");
        } else if (e == EBUSY) {
            setError(path + ": in use by another program");
        } else {
            setError(path + ": " + std::strerror(e));
        }
        return false;
    }
    // A serial port is never shared: without this a second open (the FujiNet
    // relay's auto-detect against the ADTPro Server's adapter, another POM2,
    // pom2_adt) dropped DTR/RTS, flushed both queues and then raced the first
    // owner for every byte. Windows already opens with share mode 0. A later
    // open of the device then fails with EBUSY (not for root). Best effort:
    // a driver that refuses the ioctl keeps the old, shared behaviour.
    (void)::ioctl(fd_, TIOCEXCL);

    termios tio{};
    if (::tcgetattr(fd_, &tio) != 0) {
        setError(path + ": tcgetattr: " + std::strerror(errno));
        close();
        return false;
    }

    // Trap 2 — raw mode. cfmakeraw clears ICANON/ECHO/ISIG, IXON/ICRNL/INLCR,
    // OPOST and the character-size bits, which is exactly what binary SLIP
    // traffic needs. The explicit clears afterwards are the ones that have
    // bitten other projects on one libc or another; belt and braces.
    ::cfmakeraw(&tio);
    tio.c_iflag &= static_cast<tcflag_t>(~(IXON | IXOFF | IXANY | ICRNL | INLCR | IGNCR));
    tio.c_oflag &= static_cast<tcflag_t>(~OPOST);
    tio.c_cflag &= static_cast<tcflag_t>(~(CSIZE | PARENB | CSTOPB | CRTSCTS));
    tio.c_cflag |= static_cast<tcflag_t>(CS8 | CLOCAL | CREAD);

    // Trap 1, half two — HUPCL drops DTR when the last fd closes, which on an
    // ESP32 board is a reset. POM2 must be able to quit without rebooting the
    // FujiNet.
    tio.c_cflag &= static_cast<tcflag_t>(~HUPCL);

    // poll() does the waiting, so the driver should never block on its own:
    // return whatever is available immediately.
    tio.c_cc[VMIN]  = 0;
    tio.c_cc[VTIME] = 0;

    ::cfsetispeed(&tio, speed);
    ::cfsetospeed(&tio, speed);

    if (::tcsetattr(fd_, TCSANOW, &tio) != 0) {
        setError(path + ": tcsetattr: " + std::strerror(errno));
        close();
        return false;
    }

    // Trap 1, half one — de-assert DTR and RTS BEFORE any traffic, both in
    // ONE ioctl. The driver raised both at the open ([C] Linux v6.12
    // drivers/tty/tty_port.c:524-527; [C] IOSerialFamily-93.200.2
    // IOSerialBSDClient.cpp:2400-2408), and on an ESP32 board "DTR off,
    // RTS on" holds EN low: a reset ([D] esptool v4.8.1 esptool/reset.py:
    // 98-99). Clearing DTR first and RTS second, as this did until
    // 2026-12-22, passed through exactly that state between the two calls.
    // Never split this into setDtr(false) + setRts(false) (serial_port_test
    // scans for it). [F] A driver that writes the two lines one at a time
    // may still pass through it; see SerialPort.h, trap 1.
    {
        int bits = TIOCM_DTR | TIOCM_RTS;
        (void)::ioctl(fd_, TIOCMBIC, &bits);   // a pty has no lines: fails, harmless
    }

    // Discard anything the driver buffered before we owned the line — the
    // tail of some other program's session is not our first packet.
    ::tcflush(fd_, TCIOFLUSH);

    path_ = path;
    lastError_.clear();
    return true;
}

bool SerialPort::isOpen() const { return fd_ >= 0; }

bool SerialPort::isHealthy()
{
    if (fd_ < 0) return false;
    pollfd pfd{};
    pfd.fd = fd_;
    // Some BSD poll implementations only report a terminal hangup when an
    // input condition is requested, even though POLLHUP itself is returned
    // independently of the requested event mask.
    pfd.events = POLLIN;
    const int r = ::poll(&pfd, 1, 0);
    if (r < 0) {
        if (errno == EINTR) return true;
        setError(path_ + ": health poll: " + std::strerror(errno));
        return false;
    }
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        setError(path_ + ": device disconnected");
        return false;
    }
    return true;
}

void SerialPort::close()
{
    if (fd_ >= 0) {
        // Give the exclusivity back: Linux clears it only on TIOCNXCL, and a
        // pty slave's tty lives as long as its master — a socat line could be
        // opened once and never again ("in use by another program").
        (void)::ioctl(fd_, TIOCNXCL);
        ::close(fd_);
        fd_ = -1;
    }
    path_.clear();
}

bool SerialPort::writeAll(const uint8_t* p, std::size_t n, int timeoutMs,
                          const std::atomic<bool>* abort)
{
    if (fd_ < 0) return false;
    // ONE deadline for the whole call. The old code armed a fresh 1000 ms
    // poll on every stall, so the bound was per-stall and not per-call: a
    // peer that keeps making a little room re-arms it forever, and this runs
    // on the CPU thread under the emulator's stateMutex. Measured 44 s for a
    // single writeAll against a peer draining 8 KB every 700 ms (bug hunt
    // #11). Sliced like readSome so `abort` lands inside a slice.
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 1);
    constexpr int kSliceMs = 25;
    std::size_t sent = 0;
    while (sent < n) {
        if (abort && abort->load()) { setError(path_ + ": write aborted"); return false; }
        const ssize_t w = ::write(fd_, p + sent, n - sent);
        if (w > 0) { sent += static_cast<std::size_t>(w); continue; }
        if (w < 0 && (errno == EINTR)) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            // The device's output buffer is full. Wait for room rather than
            // spinning — but only up to the call's deadline.
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) { setError(path_ + ": write timed out"); return false; }
            const int left = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            pollfd pfd{};
            pfd.fd     = fd_;
            pfd.events = POLLOUT;
            const int r = ::poll(&pfd, 1, left > kSliceMs ? kSliceMs : (left > 0 ? left : 1));
            if (r > 0) continue;
            if (r == 0) continue;            // slice expired; the deadline decides
            if (errno == EINTR) continue;
            setError(path_ + ": poll(out): " + std::strerror(errno));
            return false;
        }
        setError(path_ + ": write: " + std::strerror(errno));
        return false;
    }
    return true;
}

int SerialPort::readSome(uint8_t* p, std::size_t n, int timeoutMs)
{
    if (fd_ < 0) return -1;

    pollfd pfd{};
    pfd.fd     = fd_;
    pfd.events = POLLIN;
    const int r = ::poll(&pfd, 1, timeoutMs);
    if (r == 0) return 0;                       // timeout, device fine
    if (r < 0) {
        if (errno == EINTR) return 0;           // caller re-checks its deadline
        setError(path_ + ": poll: " + std::strerror(errno));
        return -1;
    }
    // POLLERR/POLLNVAL on a serial fd is an unplug; POLLHUP alone can also
    // mean the far end vanished. Either way the device is gone.
    if (pfd.revents & (POLLERR | POLLNVAL)) {
        setError(path_ + ": device disconnected");
        return -1;
    }

    const ssize_t got = ::read(fd_, p, n);
    if (got > 0) return static_cast<int>(got);
    if (got == 0) {
        // On a POLLHUP'd tty, read() returns 0 forever. Treat it as gone so
        // the link tears down instead of spinning.
        if (pfd.revents & POLLHUP) { setError(path_ + ": device disconnected"); return -1; }
        return 0;
    }
    if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return 0;
    // ENXIO / EIO is what an unplugged USB CDC device reports.
    setError(path_ + ": read: " + std::strerror(errno));
    return -1;
}

bool SerialPort::setDtr(bool on)
{
    if (fd_ < 0) return false;
    int bits = TIOCM_DTR;
    return ::ioctl(fd_, on ? TIOCMBIS : TIOCMBIC, &bits) == 0;
}

bool SerialPort::setRts(bool on)
{
    if (fd_ < 0) return false;
    int bits = TIOCM_RTS;
    return ::ioctl(fd_, on ? TIOCMBIS : TIOCMBIC, &bits) == 0;
}

bool SerialPort::setBaud(int baud)
{
    if (fd_ < 0) return false;
    const speed_t speed = baudConstant(baud);
    if (speed == 0) {
        setError("unsupported baud rate " + std::to_string(baud));
        return false;
    }
    termios tio{};
    if (::tcgetattr(fd_, &tio) != 0) {
        setError(path_ + ": tcgetattr: " + std::strerror(errno));
        return false;
    }
    ::cfsetispeed(&tio, speed);
    ::cfsetospeed(&tio, speed);
    // TCSANOW: the caller drains first (drain(), bounded). TCSADRAIN here
    // waited in the kernel with no bound and no way out when RTS/CTS held
    // the output back — the thread could not be stopped (bug hunt
    // 2026-12-08).
    if (::tcsetattr(fd_, TCSANOW, &tio) != 0) {
        setError(path_ + ": tcsetattr: " + std::strerror(errno));
        return false;
    }
    return true;
}

bool SerialPort::drain(int stallMs, const std::atomic<bool>* abort)
{
    if (fd_ < 0) return false;
    // Not tcdrain(): it sleeps in the kernel until the queue is empty, with
    // no bound, and under RTS/CTS with the peer's line low that is forever.
    // The queue is watched instead, and given up once it stands still.
    using Clock = std::chrono::steady_clock;
    int last = -1;
    auto moved = Clock::now();
    for (;;) {
        int queued = 0;
        if (::ioctl(fd_, TIOCOUTQ, &queued) != 0) return true;   // no queue to ask: nothing to wait on
        if (queued <= 0) return true;
        if (abort && abort->load(std::memory_order_relaxed)) break;
        const auto now = Clock::now();
        if (queued != last) {
            last = queued;
            moved = now;
        } else if (now - moved >= std::chrono::milliseconds(stallMs)) {
            setError(path_ + ": " + std::to_string(queued) +
                     " bytes not sent (is the handshake line held low?)");
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ::tcflush(fd_, TCOFLUSH);   // they must not leave at the next speed
    return false;
}

bool SerialPort::discardInput()
{
    if (fd_ < 0) return false;
    return ::tcflush(fd_, TCIFLUSH) == 0;
}

bool SerialPort::setHardwareFlow(bool on)
{
    if (fd_ < 0) return false;
    termios tio{};
    if (::tcgetattr(fd_, &tio) != 0) {
        setError(path_ + ": tcgetattr: " + std::strerror(errno));
        return false;
    }
    if (on) tio.c_cflag |= static_cast<tcflag_t>(CRTSCTS);
    else    tio.c_cflag &= static_cast<tcflag_t>(~CRTSCTS);
    if (::tcsetattr(fd_, TCSANOW, &tio) != 0) {
        setError(path_ + ": tcsetattr: " + std::strerror(errno));
        return false;
    }
    return true;
}

bool SerialPort::getModemLines(bool& dtrOut, bool& rtsOut) const
{
    if (fd_ < 0) return false;
    int bits = 0;
    // Unsupported on a pseudo-terminal (Linux ptys have no modem-control
    // lines and fail the ioctl), which is why the unit test pins the termios
    // half of trap 1 on a pty and the line order by a scan of open() — see
    // tests/serial_port_test.cpp.
    if (::ioctl(fd_, TIOCMGET, &bits) != 0) return false;
    dtrOut = (bits & TIOCM_DTR) != 0;
    rtsOut = (bits & TIOCM_RTS) != 0;
    return true;
}

bool SerialPort::modemControlSupported() const
{
    if (fd_ < 0) return false;
    int bits = 0;
    return ::ioctl(fd_, TIOCMGET, &bits) == 0;
}

// ═════════════════════════════════════════════════════════════════════════
// Win32
// ═════════════════════════════════════════════════════════════════════════
#else // _WIN32

namespace {
HANDLE H(void* h) { return static_cast<HANDLE>(h); }

std::string win32ErrorText(DWORD e)
{
    char* buf = nullptr;
    const DWORD n = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, e, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<char*>(&buf), 0, nullptr);
    std::string msg = (n && buf) ? std::string(buf, n)
                                 : ("win32 error " + std::to_string(e));
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r'))
        msg.pop_back();
    return msg;
}

/// COM10 and above need the \\.\ prefix — "COM10" on its own resolves to
/// nothing, which is the classic Win32 serial trap. Harmless for COM1-9, so
/// it is applied unconditionally.
std::string win32DevicePath(const std::string& path)
{
    if (path.compare(0, 4, "\\\\.\\") == 0) return path;
    return "\\\\.\\" + path;
}
} // namespace

std::vector<SerialPort::Info> SerialPort::enumerate()
{
    std::vector<Info> out;
    HKEY key = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return out;

    char  nameBuf[256];
    BYTE  dataBuf[256];
    for (DWORD i = 0;; ++i) {
        DWORD nameLen = sizeof(nameBuf);
        DWORD dataLen = sizeof(dataBuf);
        DWORD type    = 0;
        const LONG r = RegEnumValueA(key, i, nameBuf, &nameLen, nullptr,
                                     &type, dataBuf, &dataLen);
        // A name or a value too long for the buffers is that value's
        // problem: skip it, the ports after it are still listed (the scan
        // used to stop there). Anything else, ERROR_NO_MORE_ITEMS included,
        // ends it.
        if (r == ERROR_MORE_DATA) continue;
        if (r != ERROR_SUCCESS) break;
        if (type != REG_SZ) continue;
        const std::string com = comNameFromRegData(dataBuf, dataLen);
        const std::string driver(nameBuf, nameLen);
        if (!com.empty()) out.push_back({ com, com + " (" + driver + ")" });
    }
    RegCloseKey(key);

    // USB CDC devices show up under a usbser/ACM driver path; float them up.
    std::stable_partition(out.begin(), out.end(), [](const Info& i) {
        std::string d = i.description;
        std::transform(d.begin(), d.end(), d.begin(),
                       [](unsigned char c) { return static_cast<char>(::tolower(c)); });
        return d.find("usbser") != std::string::npos ||
               d.find("acm") != std::string::npos;
    });
    return out;
}

std::vector<SerialPort::Info> SerialPort::enumerateCables()
{
    // The registry lists every COM port there is. A FujiNet is not told
    // apart from an adapter there (both are usbser devices).
    return enumerate();
}

bool SerialPort::open(const std::string& path, int baud)
{
    close();

    const std::string dev = win32DevicePath(path);
    HANDLE h = CreateFileA(dev.c_str(), GENERIC_READ | GENERIC_WRITE,
                           0,            // serial ports are never shared
                           nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL,   // synchronous I/O
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        setError(path + ": " + win32ErrorText(GetLastError()));
        return false;
    }

    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) {
        setError(path + ": GetCommState: " + win32ErrorText(GetLastError()));
        CloseHandle(h);
        return false;
    }
    // Trap 1 — RTS down FIRST, alone. The driver opened the port with DTR
    // and RTS on ([C] Windows-driver-samples bc620750 serial/serial/
    // pnp.c:1362-1363), and the reference driver applies a DCB's DTR
    // setting before its RTS one (modmflow.c:240-246, then :354-361): one
    // SetCommState disabling both lowers DTR first and leaves "DTR off, RTS
    // on" — EN low, an ESP32 reset ([D] esptool v4.8.1 esptool/reset.py:
    // 98-99). This pass changes RTS only, DTR as the driver has it; the
    // full DCB below then lowers DTR. Two calls, so the order holds whatever
    // a USB bridge's own driver does inside one.
    {
        DCB rtsFirst = dcb;
        rtsFirst.fRtsControl = RTS_CONTROL_DISABLE;
        if (!SetCommState(h, &rtsFirst)) {
            setError(path + ": SetCommState: " + win32ErrorText(GetLastError()));
            CloseHandle(h);
            return false;
        }
    }
    dcb.BaudRate = static_cast<DWORD>(baud);
    dcb.ByteSize = 8;
    dcb.Parity   = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    // Trap 2 — binary mode, no flow control of any kind. fOutX/fInX are
    // XON/XOFF, which would eat the $11/$13 bytes inside a SLIP frame.
    dcb.fBinary          = TRUE;
    dcb.fParity          = FALSE;
    dcb.fOutxCtsFlow     = FALSE;
    dcb.fOutxDsrFlow     = FALSE;
    dcb.fDsrSensitivity  = FALSE;
    dcb.fOutX            = FALSE;
    dcb.fInX             = FALSE;
    dcb.fErrorChar       = FALSE;
    dcb.fNull            = FALSE;
    dcb.fAbortOnError    = FALSE;
    // Trap 1 — DTR/RTS must be DISABLED, not "handshake". On an ESP32 board
    // these drive EN and IO0; letting Windows assert them reboots the device
    // on every open. RTS is already down (above): this lowers DTR.
    dcb.fDtrControl      = DTR_CONTROL_DISABLE;
    dcb.fRtsControl      = RTS_CONTROL_DISABLE;
    if (!SetCommState(h, &dcb)) {
        setError(path + ": SetCommState: " + win32ErrorText(GetLastError()));
        CloseHandle(h);
        return false;
    }

    // Timeouts are set per read in readSome(); this is the safe baseline.
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout         = MAXDWORD;
    to.ReadTotalTimeoutMultiplier  = 0;
    to.ReadTotalTimeoutConstant    = 0;    // return immediately with what's there
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant   = 1000;
    if (!SetCommTimeouts(h, &to)) {
        setError(path + ": SetCommTimeouts: " +
                 win32ErrorText(GetLastError()));
        CloseHandle(h);
        return false;
    }

    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    // Already low through the DCB; again, in the same order (RTS first).
    EscapeCommFunction(h, CLRRTS);
    EscapeCommFunction(h, CLRDTR);

    handle_ = h;
    path_   = path;
    lastError_.clear();
    return true;
}

bool SerialPort::isOpen() const
{ return handle_ != nullptr && H(handle_) != INVALID_HANDLE_VALUE; }

bool SerialPort::isHealthy()
{
    if (!isOpen()) return false;
    DWORD errors = 0;
    COMSTAT status{};
    if (ClearCommError(H(handle_), &errors, &status)) return true;
    setError(path_ + ": device disconnected: " +
             win32ErrorText(GetLastError()));
    return false;
}

void SerialPort::close()
{
    if (isOpen()) CloseHandle(H(handle_));
    handle_ = nullptr;
    path_.clear();
}

bool SerialPort::writeAll(const uint8_t* p, std::size_t n, int timeoutMs,
                          const std::atomic<bool>* abort)
{
    if (!isOpen()) return false;
    // Same one-deadline-per-call rule as the POSIX half. open() sets a
    // 1000 ms WriteTotalTimeoutConstant baseline and readSome re-programs
    // the timeouts; the call's own deadline is programmed below (bug hunt
    // #11: a write once had no timeout until the first read).
    //
    // The deadline covers the CALL, not each WriteFile: a timeout that
    // expires after a partial write returns TRUE with a short count, and
    // re-arming the full constant for every slice let a board draining a
    // few bytes per period hold the CPU thread (under stateMutex) for
    // bytes/trickle x timeout. The remaining time is re-programmed each pass.
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 1);
    COMMTIMEOUTS to{};
    const bool haveTimeouts = GetCommTimeouts(H(handle_), &to) != 0;
    std::size_t sent = 0;
    while (sent < n) {
        if (abort && abort->load()) { setError(path_ + ": write aborted"); return false; }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) { setError(path_ + ": write timed out"); return false; }
        if (haveTimeouts) {
            to.WriteTotalTimeoutMultiplier = 0;
            // In slices, as the POSIX half: `abort` is read between them.
            to.WriteTotalTimeoutConstant   = static_cast<DWORD>(left < 100 ? left : 100);
            SetCommTimeouts(H(handle_), &to);
        }
        DWORD wrote = 0;
        if (!WriteFile(H(handle_), p + sent,
                       static_cast<DWORD>(n - sent), &wrote, nullptr)) {
            setError(path_ + ": WriteFile: " + win32ErrorText(GetLastError()));
            return false;
        }
        // Nothing in this slice: the deadline above ends it. A driver with no
        // timeouts to set returns at once; do not spin on it.
        if (wrote == 0 && !haveTimeouts) { setError(path_ + ": write timed out"); return false; }
        sent += wrote;
    }
    return true;
}

int SerialPort::readSome(uint8_t* p, std::size_t n, int timeoutMs)
{
    if (!isOpen()) return -1;

    // "Wait up to timeoutMs for the FIRST byte, then return what's there" is
    // exactly the ReadIntervalTimeout=MAXDWORD + ReadTotalTimeoutConstant
    // combination.
    //
    // The constant is clamped to at least 1 ms because that combination is
    // documented only for a constant greater than zero and less than
    // MAXDWORD ([B] Microsoft, COMMTIMEOUTS structure, Remarks); "return at
    // once with what is there" is the other shape, MAXDWORD with a
    // multiplier AND a constant of 0. What MAXDWORD/MAXDWORD/0 does is
    // left to the driver: the reference one takes it as "return on the
    // first byte" with a total timer of 0 ms ([C] Windows-driver-samples
    // bc620750 serial/serial/read.c:309-334 and :359-367), which is not the
    // infinite wait this comment claimed until 2026-12-22. [F] usbser.sys
    // and the vendors' drivers are not published; settled by: a read with
    // a 0 constant on each. Clamped, a caller passing timeoutMs <= 0 (the
    // session layer avoids it, `waitMs > 0 ? waitMs : 1`) stays inside the
    // documented range on every driver.
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout         = MAXDWORD;
    to.ReadTotalTimeoutMultiplier  = MAXDWORD;
    to.ReadTotalTimeoutConstant    = static_cast<DWORD>(timeoutMs < 1 ? 1 : timeoutMs);
    to.WriteTotalTimeoutMultiplier = 0;
    to.WriteTotalTimeoutConstant   = 1000;
    if (!SetCommTimeouts(H(handle_), &to)) {
        setError(path_ + ": SetCommTimeouts: " +
                 win32ErrorText(GetLastError()));
        return -1;
    }

    DWORD got = 0;
    if (!ReadFile(H(handle_), p, static_cast<DWORD>(n), &got, nullptr)) {
        const DWORD e = GetLastError();
        setError(path_ + ": ReadFile: " + win32ErrorText(e));
        return -1;                       // includes ERROR_DEVICE_REMOVED
    }
    return static_cast<int>(got);        // 0 = timeout
}

bool SerialPort::setDtr(bool on)
{
    if (!isOpen()) return false;
    return EscapeCommFunction(H(handle_), on ? SETDTR : CLRDTR) != 0;
}

bool SerialPort::setRts(bool on)
{
    if (!isOpen()) return false;
    return EscapeCommFunction(H(handle_), on ? SETRTS : CLRRTS) != 0;
}

bool SerialPort::setBaud(int baud)
{
    if (!isOpen()) return false;
    // The caller drains first (drain(), bounded): FlushFileBuffers here
    // waited with no bound when RTS/CTS held the output back.
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(H(handle_), &dcb)) {
        setError(path_ + ": GetCommState: " + win32ErrorText(GetLastError()));
        return false;
    }
    dcb.BaudRate = static_cast<DWORD>(baud);
    if (!SetCommState(H(handle_), &dcb)) {
        setError(path_ + ": SetCommState: " + win32ErrorText(GetLastError()));
        return false;
    }
    return true;
}

bool SerialPort::drain(int stallMs, const std::atomic<bool>* abort)
{
    if (!isOpen()) return false;
    // Not FlushFileBuffers: no bound (see the POSIX form).
    using Clock = std::chrono::steady_clock;
    DWORD last = MAXDWORD;
    auto moved = Clock::now();
    for (;;) {
        DWORD errors = 0;
        COMSTAT stat{};
        if (!ClearCommError(H(handle_), &errors, &stat)) {
            setError(path_ + ": ClearCommError: " + win32ErrorText(GetLastError()));
            return false;
        }
        if (stat.cbOutQue == 0) return true;
        if (abort && abort->load(std::memory_order_relaxed)) break;
        const auto now = Clock::now();
        if (stat.cbOutQue != last) {
            last = stat.cbOutQue;
            moved = now;
        } else if (now - moved >= std::chrono::milliseconds(stallMs)) {
            setError(path_ + ": " + std::to_string(stat.cbOutQue) +
                     " bytes not sent (is the handshake line held low?)");
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    PurgeComm(H(handle_), PURGE_TXABORT | PURGE_TXCLEAR);   // not at the next speed
    return false;
}

bool SerialPort::discardInput()
{
    if (!isOpen()) return false;
    return PurgeComm(H(handle_), PURGE_RXCLEAR) != 0;
}

bool SerialPort::setHardwareFlow(bool on)
{
    if (!isOpen()) return false;
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(H(handle_), &dcb)) {
        setError(path_ + ": GetCommState: " + win32ErrorText(GetLastError()));
        return false;
    }
    // SetCommState re-applies the DTR/RTS controls: keep RTS asserted when
    // the handshake is off (the ADTPro server's line is up), DTR enabled.
    dcb.fOutxCtsFlow = on ? TRUE : FALSE;
    dcb.fRtsControl  = on ? RTS_CONTROL_HANDSHAKE : RTS_CONTROL_ENABLE;
    dcb.fDtrControl  = DTR_CONTROL_ENABLE;
    if (!SetCommState(H(handle_), &dcb)) {
        setError(path_ + ": SetCommState: " + win32ErrorText(GetLastError()));
        return false;
    }
    return true;
}

bool SerialPort::getModemLines(bool&, bool&) const
{
    // GetCommModemStatus reports the INPUT lines (CTS/DSR/RI/DCD); Windows
    // gives no way to read back DTR/RTS, which are outputs. The DCB above
    // sets both to *_CONTROL_DISABLE, which is the enforceable half of the
    // contract; the test that reads them back is POSIX-only.
    return false;
}

bool SerialPort::modemControlSupported() const { return false; }

#endif // _WIN32
#endif // POM2_HAS_SERIAL

} // namespace pom2
