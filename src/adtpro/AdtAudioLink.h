// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtAudioLink — the ADTPro Server on the host's sound card, for a REAL
// Apple II on its cassette jacks: ADTPro's "audio" transport. The host's
// audio OUTPUT goes to the Apple's cassette IN, the Apple's cassette OUT to a
// host audio INPUT; the signal is AdtAudioCodec.h.
//
// What ADTPro's server does on this transport, and this does
// ([D] ADTPro 2.1.0 `transport/AudioTransport.java` @ 3580637b):
//   * an answer is one tape transmission with a 300-cycle leader
//     (`pushBuffer` -> BytesToWav.encode) — POM2's is 400
//     (adtaudio::kPacketLeaderCycles says why);
//   * what is heard while it plays is thrown away (`pushBuffer`:
//     flushReceiveBuffer, then join the player) — the Apple's reader writes
//     a header tone of its own while it listens, and a loudspeaker next to
//     a microphone hears itself;
//   * a bootstrap file is one transmission with a 7000-cycle leader
//     (`pushBigBuffer`), read by the Monitor (AdtAudioBootstrap.h);
//   * no Speediboot: that is the serial loader.
// What it does not: ADTPro pauses 7 s after a bad CRC so that the client's
// transmission ends before the NAK (`pauseIncorrectCRC`); here no NAK is
// sent, the client cannot act on it (AdtEngine.cpp, refuseDataLocked).
//
// The sound card is behind AdtAudioPort so that everything here runs from
// sample buffers in a test (`adt_audio`); AdtHostAudioPort is the real one
// (AudioCaptureDevice.h, AudioLineOutput.h). NOT verified on a real Apple II,
// nor against a real sound card in any automatic test.

#ifndef POM2_ADT_AUDIO_LINK_H
#define POM2_ADT_AUDIO_LINK_H

#include "adtpro/AdtAudioCodec.h"
#include "adtpro/AdtLink.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pom2 {

/// The sound card as the link uses it. One thread (the server's) calls it.
class AdtAudioPort
{
public:
    virtual ~AdtAudioPort() = default;
    virtual bool open(std::string& error) = 0;
    virtual void close() = 0;
    virtual uint32_t inputRate() const = 0;
    virtual uint32_t outputRate() const = 0;
    virtual std::string inputName() const { return {}; }
    virtual std::string outputName() const { return {}; }
    /// Captured samples, mono; never blocks.
    virtual std::size_t read(float* out, std::size_t max) = 0;
    /// Queue samples to play; returns how many were taken.
    virtual std::size_t write(const float* samples, std::size_t count) = 0;
    /// Queued and not yet played.
    virtual std::size_t pendingOutput() const = 0;
    /// A device went away; `why` says which.
    virtual bool lost(std::string& why) const = 0;
    /// The input delivers nothing but exact zeros (AudioCaptureDevice.h).
    virtual bool inputDigitallySilent() const { return false; }
};

/// The host's devices by name ("" = the system's default).
std::unique_ptr<AdtAudioPort> makeAdtHostAudioPort(const std::string& inputDevice,
                                                   const std::string& outputDevice);

class AdtAudioLink final : public AdtLink
{
public:
    struct Config {
        std::string inputDevice;     ///< "" = the default input
        std::string outputDevice;    ///< "" = the default output
        /// The square wave's amplitude, 0..1 of full scale. [B] ADTPro's
        /// manual (D. Schmidt) asks for the host's volume at one half:
        /// bootstrapaudio.apt:99 @ v_2_1_0 = 31227fe4, "Make sure your sound
        /// volume is set at 50% of maximum". [B] Apple II Reference Manual
        /// (1979) p. 103 (page image): "The input voltage should be 1 volt
        /// peak-to-peak (nominal). The input impedance is 12K Ohms." [B]
        /// Gayler, The Apple II Circuit Description p. 96 (page image): "The
        /// minimum cassette input that produces good results is about 1 volt
        /// peak-peak" (halved by R17/R30, then a zero-crossing comparator
        /// with about 100 mV of hysteresis). What reaches the jack is a
        /// matter of cable and sound card. [F] 0.8.
        /// Settled by: the p-p voltage measured at a real Apple's TAPE IN.
        float       volume = 0.8f;
        /// Told `true` when POM2 starts playing a transmission and `false`
        /// when it has played out (and when the link closes while one
        /// plays), on the server's thread. For whoever shares the output:
        /// the emulated machine's own sound goes down the same socket when
        /// both use the system's default output, and a beep in the middle
        /// of a tape is an ERR on the Apple II — the window mutes it
        /// meanwhile (MainWindow_AdtPro.cpp).
        std::function<void(bool)> onPlaying;
    };
    /// What the window shows; any thread.
    struct Status {
        bool        open = false;
        std::string input, output;           ///< the devices' names as opened
        uint32_t    inputRate = 0, outputRate = 0;
        float       level = 0.0f;            ///< input envelope now, 0..1
        float       peak = 0.0f;             ///< highest level since open
        bool        carrier = false;         ///< a leader tone is being heard
        bool        receiving = false;       ///< a transmission of the Apple is arriving
        bool        playing = false;         ///< POM2 is sending
        double      playSeconds = 0.0;       ///< of the transmission in hand: left to play
        bool        inputSilent = false;     ///< exact zeros only: no permission, or muted
        uint64_t    packetsIn = 0, packetsOut = 0, checksumErrors = 0;
    };

    AdtAudioLink(const Config& config, std::unique_ptr<AdtAudioPort> port);
    ~AdtAudioLink() override;

    bool open(std::string& error, const AdtEngine::Log& log) override;
    bool pump(AdtEngine& engine, double seconds, const std::atomic<bool>& stop,
              std::string& error) override;
    void close() override;

    /// Play `bytes` as one transmission with a leader of `leaderCycles`
    /// (a bootstrap file: adtaudio::kBootstrapLeaderCycles). Any thread.
    /// False while another one waits.
    bool sendFile(const std::vector<uint8_t>& bytes, int leaderCycles);
    /// Stop what is playing (the user gave up a bootstrap). Any thread.
    void cancelSend();
    Status status() const;

    /// After the last sample is handed to the device, the time before the
    /// input is listened to again: the device's own buffer has to play out.
    /// [F] POM2's: 0.15 s. Settled by: a real sound card — the client's
    /// next request cannot start sooner than its own reading of the answer.
    /// [C] audproto.asm:763, 815-828 @ v_2_1_0: the client waits for the
    /// reply's first edge with no time limit (Esc aborts), and listens a few
    /// dozen cycles after its own send returns: the Apple sets neither a
    /// maximum nor a minimum here, only the host's buffers do.
    static constexpr double kTurnaroundSeconds = 0.15;
    /// While POM2 plays, the output's queue not going down for this long
    /// ends the link with an error: a sound output that stopped calling
    /// back (AudioLineOutput::lost, the same 2 s) would otherwise leave the
    /// link "playing" for ever, deaf to the Apple. Counted on the `seconds`
    /// pump is given (host time: the sound card is outside the machine).
    /// [F] POM2's: 2 s, AudioCaptureDevice's kStallSeconds.
    static constexpr double kOutputStallSeconds = 2.0;

private:
    Config                        config_;
    std::unique_ptr<AdtAudioPort> port_;
    AdtEngine::Log                log_;
    std::unique_ptr<adtaudio::SampleSlicer> slicer_;
    adtaudio::HalfCycleDecoder    decoder_;
    std::vector<float>            tx_;          // the transmission being played
    std::size_t                   txPos_ = 0;
    double                        turnaround_ = 0.0;
    std::size_t                   lastPending_ = 0;       ///< queued after the last pump's writes
    double                        stalled_ = 0.0;         ///< seconds the queue has not gone down
    bool                          playing_ = false;
    bool                          playingFile_ = false;   ///< what plays is a file (cancelSend)
    bool                          toldPlaying_ = false;   ///< what onPlaying was last told
    void tellPlaying(bool playing);
    bool                          saidSilent_ = false;
    // From other threads.
    mutable std::mutex            mutex_;       // status_, file_
    Status                        status_;
    std::vector<uint8_t>          file_;
    int                           fileLeader_ = 0;
    bool                          fileWaiting_ = false;
    std::atomic<bool>             cancel_{false};
};

} // namespace pom2

#endif // POM2_ADT_AUDIO_LINK_H
